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
"""Run a command and record its peak resident memory.

CI uses this script as ``CCACHE_PREFIX`` and as the CMake linker launcher, so it wraps every
real compiler and linker invocation. When ``LAGRANGE_BUILD_MEMORY_LOG`` is set, one JSON object
per command is appended to that file. The command's exit status is always preserved.

The recorded peak covers the command and every descendant it waits for, such as ``cc1plus``
under ``g++``. A linker that forks a worker and does not wait for it, such as mold, is not fully
covered; ``memory_capped_run.py`` samples those processes instead.
"""

import json
import os
import resource
import subprocess
import sys
import time

SOURCE_SUFFIXES = (".c", ".cc", ".cpp", ".cxx", ".c++", ".C")


def describe(command):
    """Return the output path (after -o) and the last source file in a compiler command."""
    output = None
    source = None
    for index, arg in enumerate(command):
        if arg == "-o" and index + 1 < len(command):
            output = command[index + 1]
        elif arg.endswith(SOURCE_SUFFIXES) and not arg.startswith("-"):
            source = arg
    return output, source


def append_record(log_path, record):
    line = (json.dumps(record) + "\n").encode()
    # A single O_APPEND write keeps lines from parallel commands intact.
    fd = os.open(log_path, os.O_WRONLY | os.O_APPEND | os.O_CREAT, 0o644)
    try:
        os.write(fd, line)
    finally:
        os.close(fd)


def main():
    command = sys.argv[1:]
    if not command:
        print("usage: record_peak_rss.py <command> [args...]", file=sys.stderr)
        return 2

    start = time.time()
    try:
        status = subprocess.call(command)
    except OSError as error:
        print(f"record_peak_rss.py: {command[0]}: {error}", file=sys.stderr)
        return 127
    end = time.time()

    log_path = os.environ.get("LAGRANGE_BUILD_MEMORY_LOG")
    if log_path:
        output, source = describe(command)
        record = {
            "start": round(start, 3),
            "end": round(end, 3),
            "peak_kib": resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss,
            "status": status,
            "kind": "compile" if "-c" in command else "link",
            "output": output,
            "source": source,
        }
        try:
            append_record(log_path, record)
        except OSError as error:
            print(f"record_peak_rss.py: cannot write {log_path}: {error}", file=sys.stderr)

    # subprocess reports death by signal N as -N; use the shell convention instead.
    return status if status >= 0 else 128 - status


if __name__ == "__main__":
    sys.exit(main())
