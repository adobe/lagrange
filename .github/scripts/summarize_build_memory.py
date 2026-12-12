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
"""Summarize build memory reports as Markdown (for $GITHUB_STEP_SUMMARY).

Reads the files written by memory_capped_run.py (cgroup.json) and record_peak_rss.py
(commands.jsonl) from a report directory. Missing files are reported, not treated as errors.
"""

import argparse
import json
import sys
from pathlib import Path

GIB = 1024**3
LINKER_NAMES = {"ld", "mold", "ld.mold", "ld.bfd", "ld.gold", "ld.lld", "collect2"}


def gib(value):
    return "n/a" if value is None else f"{value / GIB:.2f}"


def short_path(path):
    """Drop leading ./ and ../ components that ccache's base_dir rewriting adds."""
    if not path:
        return "?"
    parts = [part for part in Path(path).parts if part not in (".", "..")]
    if Path(path).is_absolute() and len(parts) > 4:
        parts = parts[-4:]
    return "/".join(parts).lstrip("/")


def load_commands(path):
    commands = []
    if not path.exists():
        return commands
    for line in path.read_text().splitlines():
        try:
            record = json.loads(line)
        except json.JSONDecodeError:
            continue
        if record["kind"] == "compile":
            record["label"] = short_path(record.get("source") or record.get("output"))
        else:
            record["label"] = short_path(record.get("output"))
        commands.append(record)
    return commands


def worst_overlap(commands):
    """Return (sum of peaks, commands) at the moment the most peak memory overlapped.

    The sum of each command's own peak is an upper bound on what they used together.
    """
    events = []
    for index, command in enumerate(commands):
        events.append((command["start"], 1, index))
        events.append((command["end"], 0, index))
    events.sort()  # At equal times, ends (0) sort before starts (1).
    running = set()
    total = best = 0
    best_set = set()
    for _, is_start, index in events:
        if is_start:
            running.add(index)
            total += commands[index]["peak_kib"]
            if total > best:
                best, best_set = total, set(running)
        else:
            running.discard(index)
            total -= commands[index]["peak_kib"]
    return best * 1024, sorted((commands[i] for i in best_set), key=lambda c: -c["peak_kib"])


def summarize_cgroup(report, out):
    events = report.get("memory_events") or {}
    pressure = report.get("memory_pressure") or {}
    sampled = report.get("sampled") or {}
    stat = report.get("memory_stat") or {}

    def stall(kind):
        total_us = pressure.get(kind, {}).get("total")
        return "n/a" if total_us is None else f"{total_us / 1e6 / 60:.1f} min"

    out.append("### Build cgroup\n")
    out.append("| Metric | Value |\n|---|---|")
    rows = [
        ("Build command exit status", report.get("exit_status")),
        ("Build time", f"{report.get('elapsed_s', 0) / 60:.0f} min"),
        ("Runner RAM (MemTotal)", f"{gib(report.get('mem_total_bytes'))} GiB"),
        ("Cap (memory.max)", f"{gib(report.get('memory_max_bytes'))} GiB"),
        ("Peak RAM in cgroup (memory.peak)", f"{gib(report.get('memory_peak_bytes'))} GiB"),
        (
            "Peak swap in cgroup (memory.swap.peak)",
            f"{gib(report.get('memory_swap_peak_bytes'))} GiB",
        ),
        (
            "Peak RAM + swap (sampled)",
            (
                f"{gib(sampled.get('max_total_bytes'))} GiB at "
                f"+{sampled.get('max_total_elapsed_s', 0) / 60:.0f} min"
            ),
        ),
        ("Times the cap was hit (memory.events max)", events.get("max", "n/a")),
        ("OOM kills (memory.events oom_kill)", events.get("oom_kill", "n/a")),
        ("Time any build task stalled on memory (PSI some)", stall("some")),
        ("Time all build tasks stalled on memory (PSI full)", stall("full")),
        ("Major page faults", stat.get("pgmajfault", "n/a")),
        (
            "Swapped pages read back (workingset_refault_anon)",
            stat.get("workingset_refault_anon", "n/a"),
        ),
        ("Pages swapped out (pswpout)", stat.get("pswpout", "n/a")),
    ]
    out.extend(f"| {name} | {value} |" for name, value in rows)
    out.append("")

    at_peak = sampled.get("largest_processes_at_max_total") or []
    if at_peak:
        out.append("Largest processes when RAM + swap peaked (sampled):\n")
        out.extend(
            f"- `{item['comm']}` {short_path(item.get('target'))}: {gib(item['rss_bytes'])} GiB"
            for item in at_peak
        )
        out.append("")

    links = [
        item
        for item in sampled.get("largest_processes") or []
        if item["comm"] in LINKER_NAMES or item["comm"].startswith("ld")
    ]
    if links:
        out.append("Largest sampled linker processes (mold workers are not seen by the wrapper):\n")
        out.extend(
            f"- `{item['comm']}` {short_path(item.get('target'))}: {gib(item['rss_bytes'])} GiB"
            for item in links[:8]
        )
        out.append("")


def summarize_commands(commands, top, out):
    out.append(f"### Commands by peak memory ({len(commands)} recorded)\n")
    out.append("| # | Peak GiB | Minutes | Kind | Target |\n|---|---|---|---|---|")
    ranked = sorted(commands, key=lambda c: -c["peak_kib"])[:top]
    for rank, command in enumerate(ranked, 1):
        minutes = (command["end"] - command["start"]) / 60
        out.append(
            f"| {rank} | {command['peak_kib'] * 1024 / GIB:.2f} | {minutes:.1f} | "
            f"{command['kind']} | `{command['label']}` |"
        )
    out.append("")

    total, running = worst_overlap(commands)
    if running:
        out.append(
            f"Worst overlap: {len(running)} commands running together whose individual peaks add up "
            f"to {total / GIB:.2f} GiB (an upper bound on their combined use):\n"
        )
        out.extend(
            f"- {c['peak_kib'] * 1024 / GIB:.2f} GiB `{c['label']}` ({c['kind']})" for c in running
        )
        out.append("")

    failed = [c for c in commands if c["status"] != 0]
    if failed:
        out.append("Commands that failed (exit 137 or -9 usually means an OOM kill):\n")
        out.extend(f"- exit {c['status']}: `{c['label']}`" for c in failed[:20])
        out.append("")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("report_dir", type=Path)
    parser.add_argument("--title", default="Build memory")
    parser.add_argument("--top", type=int, default=25)
    args = parser.parse_args()

    out = [f"## {args.title}\n"]
    cgroup_json = args.report_dir / "cgroup.json"
    if cgroup_json.exists():
        summarize_cgroup(json.loads(cgroup_json.read_text()), out)
    else:
        out.append(f"No cgroup report at `{cgroup_json}`.\n")

    commands = load_commands(args.report_dir / "commands.jsonl")
    if commands:
        summarize_commands(commands, args.top, out)
    else:
        out.append("No per-command memory records.\n")

    print("\n".join(out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
