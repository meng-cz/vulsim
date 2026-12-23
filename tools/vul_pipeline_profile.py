#!/usr/bin/env python3
"""Summarize selected STAGED_PIPELINE signals from a VUL SIM VCD."""
import argparse
import collections
import csv
from pathlib import Path
import re
import sys


def sources(log):
    sites = {}
    if log:
        for line in log.read_text().splitlines():
            match = re.match(r"stall_site (\S+) (\d+) at (.*)", line)
            if match:
                path, index, location = match.groups()
                sites[path.replace("::", "."), int(index)] = location
    return sites


def profile(vcd):
    # Time is sparse. Account for the entire interval while a signal holds,
    # even when some unrelated stage produced a timestamp in the middle.
    rows, pins, state = {}, {}, {}
    scopes = []
    stamp = None
    counts = collections.Counter()

    def sample(span):
        if not span:
            return
        for (path, kind), val in state.items():
            if not val:
                continue
            if kind == "blocked" and not state.get((path, "eval")):
                continue
            key = (path, kind, val)
            if key not in rows:
                rows[key] = [stamp, 0, 0]
            if rows[key][1] != stamp:
                counts[key] = 0
            counts[key] += span
            rows[key][1] = stamp + span
            rows[key][2] = max(rows[key][2], counts[key])
            counts[path, kind, val, "total"] += span

    for line in vcd:
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "$scope":
            scopes.append(parts[2])
        elif parts[0] == "$upscope":
            scopes.pop()
        elif parts[0] == "$var" and parts[4] in ("stall_site", "fire", "blocked", "eval", "flush"):
            pins[parts[3]] = (".".join(scopes[1:]), parts[4])
        elif line.startswith("#"):
            now = int(line[1:])
            if stamp is not None:
                sample(now - stamp)
            stamp = now
        elif stamp is not None and line[0] in "01bxz":
            bits, pin = (parts[0][1:], parts[1]) if line[0] == "b" else (line[0], parts[0][1:])
            if pin in pins:
                state[pins[pin]] = int(bits, 2)
    if stamp is None or not any(kind == "stall_site" for _, kind in pins.values()):
        raise ValueError("no stall_site samples, select a pipeline with --trace top.<pipeline>")
    sample(1)
    for (path, kind, index), (first, _, longest) in sorted(rows.items()):
        yield (path, kind, index if kind == "stall_site" else 0, first,
               counts[path, kind, index, "total"], longest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vcd", type=Path)
    parser.add_argument("--explain", type=Path, help="generator output with --explain")
    args = parser.parse_args()
    try:
        sites = sources(args.explain)
        writer = csv.writer(sys.stdout, delimiter="\t", lineterminator="\n")
        writer.writerow(["stage", "event", "site", "first", "cycles", "longest", "source"])
        with args.vcd.open() as vcd:
            for row in profile(vcd):
                writer.writerow([*row, sites.get((row[0], row[2]), "")])
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
