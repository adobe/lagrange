#!/usr/bin/env python3
#
# Copyright 2026 Adobe. All rights reserved.
# This file is licensed to you under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License. You may obtain a copy
# of the License at http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software distributed under
# the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
# OF ANY KIND, either express or implied. See the License for the specific language
# governing permissions and limitations under the License.
#
"""Run a command in a memory-capped cgroup (v2) and record its memory use.

Keeping a build below physical RAM leaves memory for the GitHub runner process. When the build
needs more than the cap, it swaps or gets OOM-killed inside its own cgroup instead of stalling the
whole VM until GitHub reports that the runner lost communication.

Example:
    memory_capped_run.py --report-dir "$RUNNER_TEMP/build-memory" -- cmake --build build -j 4

The report directory receives:
    samples.csv   periodic cgroup memory, swap, pressure and the largest processes
    cgroup.json   final memory.peak, memory.swap.peak, memory.events, pressure and memory.stat

Creating a cgroup under /sys/fs/cgroup needs root; the script uses ``sudo -n`` when a direct
write is not permitted.
"""

import argparse
import json
import os
import signal
import subprocess
import sys
import threading
import time
from pathlib import Path

MIB = 1024 * 1024
GIB = 1024 * MIB
SIZE_UNITS = {"": 1, "K": 1024, "M": MIB, "G": GIB}
PROCESS_THRESHOLD = 256 * MIB  # Only track processes at least this large.
SOURCE_SUFFIXES = (".c", ".cc", ".cpp", ".cxx", ".c++", ".C")
# cc1plus options whose value can end in a source suffix (e.g. -dumpbase-ext .cpp).
VALUE_OPTIONS = {"-o", "-dumpbase", "-dumpbase-ext", "-dumpdir", "-auxbase", "-auxbase-strip"}


def parse_size(text):
    """Parse sizes such as 13G, 12500M or 2.5G (binary units) into bytes."""
    value = text.strip().upper().removesuffix("B").removesuffix("I")
    unit = value[-1] if value and value[-1] in "KMG" else ""
    number = value[: -1 if unit else None]
    return int(float(number) * SIZE_UNITS[unit])


def mem_total_bytes():
    with open("/proc/meminfo") as handle:
        for line in handle:
            if line.startswith("MemTotal:"):
                return int(line.split()[1]) * 1024
    raise RuntimeError("MemTotal not found in /proc/meminfo")


def write_file(path, value):
    """Write a cgroup control file, escalating with sudo when needed."""
    try:
        with open(path, "w") as handle:
            handle.write(value)
    except PermissionError:
        subprocess.run(
            ["sudo", "-n", "tee", str(path)],
            input=value.encode(),
            stdout=subprocess.DEVNULL,
            check=True,
        )


def make_dir(path):
    try:
        path.mkdir()
    except PermissionError:
        subprocess.run(["sudo", "-n", "mkdir", str(path)], check=True)


def read_text(path):
    try:
        return Path(path).read_text()
    except OSError:
        return None


def read_int(path):
    text = read_text(path)
    if text is None:
        return None
    text = text.strip()
    return None if text == "max" else int(text)


def read_keyed(path):
    """Parse flat-keyed files such as memory.events and memory.stat."""
    text = read_text(path)
    if text is None:
        return None
    return {key: int(value) for key, value in (line.split() for line in text.splitlines())}


def read_pressure(path):
    """Parse a PSI file into {"some": {...}, "full": {...}}."""
    text = read_text(path)
    if text is None:
        return None
    result = {}
    for line in text.splitlines():
        kind, *fields = line.split()
        result[kind] = {k: float(v) for k, v in (field.split("=") for field in fields)}
    return result


def describe_process(pid):
    """Return (rss_bytes, comm, target) for a process, or None if it disappeared."""
    try:
        resident_pages = int(Path(f"/proc/{pid}/statm").read_text().split()[1])
        rss = resident_pages * os.sysconf("SC_PAGE_SIZE")
        if rss < PROCESS_THRESHOLD:
            return rss, None, None
        comm = Path(f"/proc/{pid}/comm").read_text().strip()
        args = Path(f"/proc/{pid}/cmdline").read_bytes().split(b"\0")
    except (OSError, ValueError, IndexError):
        return None
    args = [arg.decode(errors="replace") for arg in args if arg]
    return rss, comm, process_target(comm, args)


def process_target(comm, args):
    """Name what a compiler or linker process is working on."""
    if comm in ("cc1plus", "cc1"):
        # cc1plus writes a temporary assembly file; the source file identifies the TU.
        sources = [
            arg
            for previous, arg in zip([""] + args, args)
            if arg.endswith(SOURCE_SUFFIXES) and arg[:1] != "-" and previous not in VALUE_OPTIONS
        ]
        return sources[0] if sources else None
    if "-o" in args[:-1]:
        return args[args.index("-o") + 1]
    return None


class Sampler(threading.Thread):
    def __init__(self, cgroup, report_dir, interval, log_every, memory_max):
        super().__init__(daemon=True)
        self.cgroup = cgroup
        self.interval = interval
        self.log_every = log_every
        self.memory_max = memory_max
        self.stop_event = threading.Event()
        self.started = time.time()
        self.csv_path = report_dir / "samples.csv"
        self.process_peaks = {}
        self.max_total = (0, 0.0, [])  # (bytes, elapsed_s, largest processes)
        self.max_current = 0
        self.max_swap = 0

    def stop(self):
        self.stop_event.set()
        self.join()

    def run(self):
        with open(self.csv_path, "w") as csv:
            csv.write(
                "elapsed_s,memory_current_mib,swap_current_mib,"
                "pressure_some_avg10,pressure_full_avg10,processes,largest_processes\n"
            )
            last_log = 0.0
            while True:
                try:
                    elapsed = time.time() - self.started
                    row, line = self.sample(elapsed)
                    csv.write(row)
                    csv.flush()
                    if self.log_every and elapsed - last_log >= self.log_every:
                        print(line, flush=True)
                        last_log = elapsed
                except Exception as error:  # noqa: BLE001 - monitoring must never break the build
                    print(f"memory_capped_run.py: sampling failed: {error}", file=sys.stderr)
                # Take one last sample after stop() so short commands are still covered.
                if self.stop_event.is_set():
                    break
                self.stop_event.wait(self.interval)

    def sample(self, elapsed):
        current = read_int(self.cgroup / "memory.current") or 0
        swap = read_int(self.cgroup / "memory.swap.current") or 0
        pressure = read_pressure(self.cgroup / "memory.pressure") or {}
        some = pressure.get("some", {}).get("avg10", 0.0)
        full = pressure.get("full", {}).get("avg10", 0.0)

        pids = (read_text(self.cgroup / "cgroup.procs") or "").split()
        large = []
        for pid in pids:
            info = describe_process(pid)
            if info and info[1]:
                rss, comm, target = info
                large.append((rss, comm, target))
                key = (pid, comm, target)
                self.process_peaks[key] = max(self.process_peaks.get(key, 0), rss)
        large.sort(reverse=True)

        self.max_current = max(self.max_current, current)
        self.max_swap = max(self.max_swap, swap)
        if current + swap > self.max_total[0]:
            self.max_total = (current + swap, elapsed, large[:6])

        top = ";".join(
            f"{rss // MIB}:{comm}:{os.path.basename(target or '')}"
            for rss, comm, target in large[:3]
        )
        row = f"{elapsed:.0f},{current // MIB},{swap // MIB},{some},{full},{len(pids)},{top}\n"
        largest = ", ".join(
            f"{comm} {os.path.basename(target or '?')} {rss / GIB:.1f} GiB"
            for rss, comm, target in large[:3]
        )
        return row, (
            f"[memory +{elapsed / 60:.0f} min] {current / GIB:.1f} GiB RAM + {swap / GIB:.1f} GiB "
            f"swap (cap {self.memory_max / GIB:.1f} GiB), pressure some {some:.0f}% full "
            f"{full:.0f}%; largest: {largest or 'none'}"
        )

    def summary(self):
        peaks = sorted(
            (
                {"pid": int(pid), "comm": comm, "target": target, "rss_bytes": rss}
                for (pid, comm, target), rss in self.process_peaks.items()
            ),
            key=lambda item: item["rss_bytes"],
            reverse=True,
        )
        total, at, largest = self.max_total
        return {
            "max_memory_current_bytes": self.max_current,
            "max_swap_current_bytes": self.max_swap,
            "max_total_bytes": total,
            "max_total_elapsed_s": round(at),
            "largest_processes_at_max_total": [
                {"comm": comm, "target": target, "rss_bytes": rss} for rss, comm, target in largest
            ],
            "largest_processes": peaks[:40],
        }


def setup_cgroup(parent, memory_max, swap_max):
    controllers = (read_text(parent / "cgroup.subtree_control") or "").split()
    if "memory" not in controllers:
        write_file(parent / "cgroup.subtree_control", "+memory")
    cgroup = parent / f"lagrange-build-{os.getpid()}"
    make_dir(cgroup)
    write_file(cgroup / "memory.max", str(memory_max))
    if swap_max is not None:
        write_file(cgroup / "memory.swap.max", swap_max)
    write_file(cgroup / "cgroup.procs", str(os.getpid()))
    own = Path("/proc/self/cgroup").read_text().strip()
    if not own.endswith("/" + cgroup.name):
        raise RuntimeError(f"process is in {own}, expected a cgroup named {cgroup.name}")
    return cgroup


def final_stats(cgroup):
    return {
        "memory_peak_bytes": read_int(cgroup / "memory.peak"),
        "memory_swap_peak_bytes": read_int(cgroup / "memory.swap.peak"),
        "memory_events": read_keyed(cgroup / "memory.events"),
        "memory_swap_events": read_keyed(cgroup / "memory.swap.events"),
        "memory_pressure": read_pressure(cgroup / "memory.pressure"),
        "memory_stat": read_keyed(cgroup / "memory.stat"),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--report-dir", required=True, type=Path)
    parser.add_argument(
        "--memory-max",
        default="auto",
        help="cgroup memory.max (e.g. 13G), or 'auto' for MemTotal minus --reserve",
    )
    parser.add_argument("--reserve", default="2.5G", help="memory kept outside the build")
    parser.add_argument("--swap-max", help="cgroup memory.swap.max (default: unchanged)")
    parser.add_argument("--cgroup-parent", default="/sys/fs/cgroup", type=Path)
    parser.add_argument("--interval", default=2.0, type=float, help="sampling period (s)")
    parser.add_argument("--log-every", default=300.0, type=float, help="log period (s)")
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if not command:
        parser.error("missing command")

    total = mem_total_bytes()
    if args.memory_max == "auto":
        memory_max = total - parse_size(args.reserve)
    else:
        memory_max = parse_size(args.memory_max)
    memory_max = memory_max // MIB * MIB
    if memory_max < GIB:
        parser.error(f"memory cap {memory_max} bytes is too small")

    args.report_dir.mkdir(parents=True, exist_ok=True)
    cgroup = setup_cgroup(args.cgroup_parent, memory_max, args.swap_max)
    print(
        f"memory_capped_run.py: running in {cgroup} with memory.max "
        f"{memory_max / GIB:.2f} GiB of {total / GIB:.2f} GiB RAM",
        flush=True,
    )

    sampler = Sampler(cgroup, args.report_dir, args.interval, args.log_every, memory_max)
    sampler.start()
    started = time.time()
    process = subprocess.Popen(command)
    try:
        status = process.wait()
    except KeyboardInterrupt:
        process.send_signal(signal.SIGINT)
        status = process.wait()
    finally:
        sampler.stop()
        report = {
            "command": command,
            "exit_status": process.returncode,
            "elapsed_s": round(time.time() - started),
            "cgroup": str(cgroup),
            "mem_total_bytes": total,
            "memory_max_bytes": memory_max,
            "swap_max": args.swap_max,
            **final_stats(cgroup),
            "sampled": sampler.summary(),
        }
        (args.report_dir / "cgroup.json").write_text(json.dumps(report, indent=2) + "\n")

    peak = report["memory_peak_bytes"]
    swap_peak = report["memory_swap_peak_bytes"]
    events = report["memory_events"] or {}
    print(
        "memory_capped_run.py: "
        f"memory.peak {peak / GIB if peak is not None else float('nan'):.2f} GiB, "
        f"memory.swap.peak {swap_peak / GIB if swap_peak is not None else float('nan'):.2f} GiB, "
        f"oom_kill {events.get('oom_kill', 0)}, exit status {status}",
        flush=True,
    )
    return status if status >= 0 else 128 - status


if __name__ == "__main__":
    sys.exit(main())
