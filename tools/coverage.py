#!/usr/bin/env python3
"""Aggregate gcov line/branch coverage for the EdgeGlow unit-test target."""

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

SOURCE_FILES = [
    "src/presence.c",
    "src/posture.c",
    "src/work_stats.c",
    "src/fatigue_fsm.c",
    "src/video_convert.cpp",
    "src/overlay_math.cpp",
    "src/config.c",
    "src/logger/logger.cpp",
    "src/diagnostics.cpp",
]

OBJECT_SUBDIR = "CMakeFiles/EdgeGlowTests.dir"


def parse_gcov_file(path: Path):
    line_total = 0
    line_hit = 0
    branch_total = 0
    branch_hit = 0
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        stripped = raw.strip()
        if stripped.startswith("branch"):
            # Exception-unwind edges generated for potentially throwing calls are
            # not functional branches and are excluded from the metric.
            if "(throw)" in stripped:
                continue
            branch_total += 1
            if "never executed" not in stripped and "taken" in stripped:
                try:
                    taken_text = stripped.split("taken", 1)[1].strip().split()[0]
                    if int(taken_text) > 0:
                        branch_hit += 1
                except (ValueError, IndexError):
                    pass
            continue
        if not raw:
            continue
        parts = raw.split(":", 2)
        if len(parts) < 3:
            continue
        count_field = parts[0].strip()
        try:
            line_number = int(parts[1].strip())
        except ValueError:
            continue
        if line_number <= 0:
            continue
        if count_field == "-":
            continue
        line_total += 1
        if "#" not in count_field:
            line_hit += 1
    return line_hit, line_total, branch_hit, branch_total


def percent(hit: int, total: int) -> float:
    return (100.0 * hit / total) if total else 100.0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", default="build-cov")
    parser.add_argument("--gcov", default="gcov")
    parser.add_argument("--output", default=None)
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    build_dir = Path(args.build_dir)
    if not build_dir.is_absolute():
        build_dir = repo_root / build_dir
    output_dir = Path(args.output) if args.output else build_dir / "gcov"
    output_dir.mkdir(parents=True, exist_ok=True)

    gcov_exe = shutil.which(args.gcov) or args.gcov
    objects_dir = build_dir / OBJECT_SUBDIR

    totals = [0, 0, 0, 0]
    print(f"{'File':<28} {'Lines':>13} {'Line %':>8} {'Branches':>13} {'Branch %':>9}")
    print("-" * 76)
    missing = 0
    for source in SOURCE_FILES:
        gcno = objects_dir / (source + ".gcno")
        if not gcno.exists():
            print(f"{source:<28} {'MISSING':>13}")
            missing += 1
            continue
        result = subprocess.run([gcov_exe, "-b", "-c", str(gcno)],
                                cwd=str(output_dir), capture_output=True, text=True)
        gcov_file = output_dir / (Path(source).name + ".gcov")
        if not gcov_file.exists():
            print(f"{source:<28} {'PARSE ERROR':>13}")
            if result.stderr.strip():
                print(result.stderr.strip())
            missing += 1
            continue
        line_hit, line_total, branch_hit, branch_total = parse_gcov_file(gcov_file)
        totals[0] += line_hit
        totals[1] += line_total
        totals[2] += branch_hit
        totals[3] += branch_total
        print(f"{source:<28} {line_hit:>6}/{line_total:<6} {percent(line_hit, line_total):>7.2f}% "
              f"{branch_hit:>6}/{branch_total:<6} {percent(branch_hit, branch_total):>8.2f}%")

    print("-" * 76)
    print(f"{'TOTAL':<28} {totals[0]:>6}/{totals[1]:<6} {percent(totals[0], totals[1]):>7.2f}% "
          f"{totals[2]:>6}/{totals[3]:<6} {percent(totals[2], totals[3]):>8.2f}%")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
