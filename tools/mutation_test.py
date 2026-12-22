#!/usr/bin/env python3
"""Lightweight mutation testing harness for EdgeGlow core logic modules.

Mutations are generated from source operators plus a curated set of threshold
constants, applied one at a time in an isolated copy of the repository, rebuilt
incrementally and executed against the unit-test binary.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

TARGET_FILES = [
    "src/fatigue_fsm.c",
    "src/video_convert.cpp",
    "src/overlay_math.cpp",
    "src/config.c",
]

CURATED = {
    "src/fatigue_fsm.c": [
        ("#define PRESENCE_CONF      0.35f", "#define PRESENCE_CONF      0.36f", "presence threshold 0.35->0.36"),
        ("#define STRETCH_CONF       0.50f", "#define STRETCH_CONF       0.55f", "stretch threshold 0.50->0.55"),
        ("#define DEFAULT_BASE_W     0.20f", "#define DEFAULT_BASE_W     0.22f", "default base width 0.20->0.22"),
        ("#define DEFAULT_BASE_D     0.12f", "#define DEFAULT_BASE_D     0.10f", "default base depth 0.12->0.10"),
        ("#define LEAN_RATIO         1.15f", "#define LEAN_RATIO         1.20f", "lean ratio 1.15->1.20"),
        ("#define HEAD_DOWN_RATIO    0.78f", "#define HEAD_DOWN_RATIO    0.72f", "head-down ratio 0.78->0.72"),
        ("#define STIFFNESS_CENTER   0.008f", "#define STIFFNESS_CENTER   0.020f", "stiffness center 0.008->0.020"),
        ("#define STIFFNESS_NOSE     0.012f", "#define STIFFNESS_NOSE     0.040f", "stiffness nose 0.012->0.040"),
        ("#define STIFFNESS_SHOULDER 0.010f", "#define STIFFNESS_SHOULDER 0.040f", "stiffness shoulder 0.010->0.040"),
        ("#define BASE_RATE_TOTAL    100.0f", "#define BASE_RATE_TOTAL    90.0f", "base rate 100->90"),
        ("#define STRETCH_BONUS      15.0f", "#define STRETCH_BONUS      10.0f", "stretch bonus 15->10"),
        ("#define AWAY_SAMPLES       2", "#define AWAY_SAMPLES       3", "away samples 2->3"),
    ],
    "src/video_convert.cpp": [
        ("const int c = y - 16;", "const int c = y - 17;", "luma offset -16 -> -17"),
        ("const int d = u - 128;", "const int d = u - 127;", "chroma U offset -128 -> -127"),
        ("const int e = v - 128;", "const int e = v - 127;", "chroma V offset -128 -> -127"),
        ("const int b = (298 * c + 516 * d + 128) >> 8;",
         "const int b = (298 * c + 515 * d + 128) >> 8;", "blue YUV coefficient 516->515"),
    ],
    "src/overlay_math.cpp": [
        ("(score - 100.0f) / 30.0f", "(score - 100.0f) / 20.0f", "scale range 30 -> 20"),
        ("std::max(35, max_alpha / 4)", "std::max(30, max_alpha / 4)", "min alpha floor 35 -> 30"),
        ("const uint32_t pr = (static_cast<uint32_t>(r) * a + 127u) / 255u;",
         "const uint32_t pr = (static_cast<uint32_t>(r) * a + 127u) / 256u;",
         "premultiply red divisor 255 -> 256"),
    ],
    "src/config.c": [
        ("60, 86400", "61, 86400", "work duration lower clamp 60 -> 61"),
        ("30, 86400", "31, 86400", "rest duration lower clamp 30 -> 31"),
        ("1, 300", "2, 300", "sample interval lower clamp 1 -> 2"),
        ("\"WorkDurationSec\", 2700, s_ini_path", "\"WorkDurationSec\", 2600, s_ini_path",
         "default work duration 2700 -> 2600"),
        ("\"RestDurationSec\", 180, s_ini_path", "\"RestDurationSec\", 170, s_ini_path",
         "default rest duration 180 -> 170"),
        ("\"SampleIntervalSec\", 8, s_ini_path", "\"SampleIntervalSec\", 9, s_ini_path",
         "default sample interval 8 -> 9"),
        ("\"MaxAlpha\", 175, s_ini_path", "\"MaxAlpha\", 170, s_ini_path",
         "default max alpha 175 -> 170"),
    ],
}

# Equivalent mutants: identical observable behavior for every reachable input,
# or differing only at exact floating-point equality boundaries that cannot be
# produced by representable float inputs. Reported separately and excluded from
# the equivalent-excluded mutation score; raw score is printed as well.
EQUIVALENT_MUTANTS = {
    ("src/fatigue_fsm.c", 32, "operator '>' -> '>='"): "value == 0 returns 0 in both branches",
    ("src/fatigue_fsm.c", 157, "operator '<' -> '<='"): "variance == 0 resets to 0 in both branches",
    ("src/fatigue_fsm.c", 243, "operator '>' -> '>='"): "shoulder_width == 1e-4 with base_w > 1e-4 makes ratio >= threshold, so head_down cannot flip",
    ("src/video_convert.cpp", 11, "operator '<' -> '<='"): "value == 0 clamps to 0 in both branches",
    ("src/video_convert.cpp", 14, "operator '<' -> '<='"): "value == 255 clamps to 255 in both branches",
    ("src/video_convert.cpp", 43, "operator '>=' -> '>'"): "stride == 0 yields abs_stride 0 in both branches",
    ("src/video_convert.cpp", 45, "operator '<=' -> '<'"): "abs_stride == 0 is rejected by every format stride check",
    ("src/video_convert.cpp", 54, "operator '<' -> '<='"): "stride == 0 never reaches row_ptr because validation rejects it",
    ("src/video_convert.cpp", 125, "operator '<' -> '<='"): "stride == 0 never reaches NV12 row indexing",
    ("src/overlay_math.cpp", 9, "operator '<' -> '<='"): "equal widths assign the same value",
    ("src/overlay_math.cpp", 12, "operator '<' -> '<='"): "max_alpha == 0 assigns 0",
    ("src/overlay_math.cpp", 14, "operator '>' -> '>='"): "max_alpha == 255 assigns 255",
    ("src/overlay_math.cpp", 21, "operator '<' -> '<='"): "border == 1 assigns 1",
    ("src/overlay_math.cpp", 26, "operator '>' -> '>='"): "equal alphas assign the same value",
    ("src/overlay_math.cpp", 58, "operator '<' -> '<='"): "border_width == 1 assigns 1",
    ("src/overlay_math.cpp", 62, "operator '<=' -> '<'"): "max_band == 0 performs no iterations either way",
    ("src/config.c", 19, "operator '<' -> '<='"): "value == low assigns low in both branches",
    ("src/config.c", 22, "operator '>' -> '>='"): "value == high assigns high in both branches",
    ("src/config.c", 47, "operator '&&' -> '||'"): "empty fallback path write fails identically",
    ("src/config.c", 49, "operator '!=' -> '=='"): "Log_EnsureDirectory(empty) is a failing no-op that does not affect write outcome",
    ("src/config.c", 112, "operator '>' -> '>='"): "successful GetModuleFileName length is always > 0",
    ("src/config.c", 112, "operator '&&' -> '||'"): "length >= MAX_PATH path is unreachable for the test executable",
    ("src/config.c", 112, "operator '<' -> '<='"): "length == MAX_PATH truncation boundary is unreachable here",
    ("src/config.c", 167, "operator '<' -> '<='"): "equal max/min widths assign the same value",
}

# Two mutants on the same line/operator exist for fatigue_fsm.c:243; only the
# shoulder-width guard is equivalent. The base_w guard boundary is killable and
# must stay evaluated.
EQUIVALENT_EXCEPTIONS = {
    ("src/fatigue_fsm.c", 243, "operator '>' -> '>='"):
        lambda new_line: "base_w > 1.0e-4f" in new_line,
}

OPERATOR_REPLACEMENTS = [
    ("<=", "<"),
    (">=", ">"),
    ("==", "!="),
    ("!=", "=="),
    ("&&", "||"),
    ("||", "&&"),
    ("<", "<="),
    (">", ">="),
]


def mask_non_code(text: str) -> str:
    """Return a same-length string with comments and literals replaced by spaces."""
    out = []
    i = 0
    in_line_comment = False
    in_block_comment = False
    in_string = None
    while i < len(text):
        ch = text[i]
        nxt = text[i + 1] if i + 1 < len(text) else ""
        if in_line_comment:
            out.append("\n" if ch == "\n" else " ")
            if ch == "\n":
                in_line_comment = False
            i += 1
            continue
        if in_block_comment:
            if ch == "*" and nxt == "/":
                out.extend([" ", " "])
                in_block_comment = False
                i += 2
            else:
                out.append("\n" if ch == "\n" else " ")
                i += 1
            continue
        if in_string is not None:
            out.append(" ")
            if ch == "\\" and nxt:
                out.append(" ")
                i += 2
                continue
            if ch == in_string:
                in_string = None
            i += 1
            continue
        if ch == "/" and nxt == "/":
            out.extend([" ", " "])
            in_line_comment = True
            i += 2
            continue
        if ch == "/" and nxt == "*":
            out.extend([" ", " "])
            in_block_comment = True
            i += 2
            continue
        if ch in ('"', "'"):
            in_string = ch
            out.append(" ")
            i += 1
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def build_mutants(work_root: Path):
    mutants = []
    seen = set()

    def add_mutant(rel, line_index, lines, new_line, desc):
        key = (rel, line_index, new_line)
        if key in seen:
            return
        seen.add(key)
        mutant = {
            "file": rel,
            "line": line_index + 1,
            "lines": list(lines),
            "new_line": new_line,
            "desc": desc,
            "orig_line": lines[line_index].rstrip("\r\n"),
        }
        reason = EQUIVALENT_MUTANTS.get((rel, line_index + 1, desc))
        if reason is not None:
            predicate = EQUIVALENT_EXCEPTIONS.get((rel, line_index + 1, desc))
            if predicate is not None and not predicate(new_line):
                reason = None
        if reason is not None:
            mutant["equivalent"] = reason
        mutants.append(mutant)

    for rel in TARGET_FILES:
        src_path = work_root / rel
        text = src_path.read_text(encoding="utf-8")

        # Curated constant/arithmetic mutations.
        for needle, replacement, desc in CURATED.get(rel, []):
            if needle not in text:
                print(f"WARN curated mutation not found in {rel}: {needle[:50]!r}")
                continue
            idx = text.index(needle)
            start_line = text.count("\n", 0, idx)
            lines = text.splitlines(keepends=True)
            if needle in lines[start_line]:
                new_line = lines[start_line].replace(needle, replacement, 1)
                add_mutant(rel, start_line, lines, new_line, desc)

        # Automated relational/logical operator mutations.
        lines = text.splitlines(keepends=True)
        masked_lines = mask_non_code(text).splitlines(keepends=True)
        if len(masked_lines) < len(lines):
            masked_lines.extend([""] * (len(lines) - len(masked_lines)))
        for idx, (line, masked) in enumerate(zip(lines, masked_lines)):
            stripped = line.lstrip()
            # Preprocessor directives and loop-bound mutations are skipped:
            # loop-bound changes manifest as out-of-bounds memory access rather
            # than functional behavior and require sanitizers to detect.
            if stripped.startswith("#") or re.match(r"for\s*\(", stripped):
                continue
            for match in re.finditer(r"<=|>=|==|!=|&&|\|\||<|>", masked):
                token = match.group(0)
                start, end = match.span()
                if token in ("<", ">"):
                    prev = line[start - 1] if start > 0 else " "
                    nxt = line[end] if end < len(line) else " "
                    if prev in "-<>" or nxt in "<>=":
                        continue
                    if prev.isalnum() or prev == "_" or nxt.isalnum() or nxt == "_":
                        continue
                replacement = None
                for old, new in OPERATOR_REPLACEMENTS:
                    if token == old:
                        replacement = new
                        break
                if replacement is None:
                    continue
                new_line = line[:start] + replacement + line[end:]
                add_mutant(rel, idx, lines, new_line,
                           f"operator '{token}' -> '{replacement}'")
    return mutants


def run(cmd, cwd=None, timeout=None):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                          timeout=timeout, errors="replace")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--cmake", required=True)
    parser.add_argument("--mingw-bin", required=True)
    parser.add_argument("--list", action="store_true", help="Only list mutants")
    parser.add_argument("--keep", action="store_true", help="Keep temporary workspace")
    parser.add_argument("--build-timeout", type=int, default=180)
    parser.add_argument("--test-timeout", type=int, default=60)
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    temp_root = Path(tempfile.mkdtemp(prefix="edgeglow_mutation_"))
    work_root = temp_root / "repo"
    ignore = shutil.ignore_patterns(".git", "build*", "*.zip", "__pycache__")
    shutil.copytree(repo_root, work_root, ignore=ignore)

    all_mutants = build_mutants(work_root)
    equivalent = [mutant for mutant in all_mutants if "equivalent" in mutant]
    mutants = [mutant for mutant in all_mutants if "equivalent" not in mutant]
    if args.list:
        for index, mutant in enumerate(all_mutants, 1):
            tag = " [EQUIVALENT]" if "equivalent" in mutant else ""
            print(f"{index:03d} {mutant['file']}:{mutant['line']} {mutant['desc']}{tag}")
        print(f"Total mutants: {len(all_mutants)} "
              f"(equivalent: {len(equivalent)}, active: {len(mutants)})")
        if not args.keep:
            shutil.rmtree(temp_root, ignore_errors=True)
        return 0

    build_dir = work_root / "build"
    mingw_bin = Path(args.mingw_bin).as_posix()
    cmake = args.cmake
    configure_cmd = [
        cmake, "-S", str(work_root), "-B", str(build_dir), "-G", "MinGW Makefiles",
        f"-DCMAKE_MAKE_PROGRAM={mingw_bin}/mingw32-make.exe",
        f"-DCMAKE_C_COMPILER={mingw_bin}/gcc.exe",
        f"-DCMAKE_CXX_COMPILER={mingw_bin}/g++.exe",
        f"-DCMAKE_RC_COMPILER={mingw_bin}/windres.exe",
        "-DENABLE_ONNX_MOCK=ON",
        "-DEDGEGLOW_BUILD_TESTS=ON",
        "-DEDGEGLOW_ENABLE_COVERAGE=OFF",
    ]
    configure_result = run(configure_cmd, timeout=args.build_timeout)
    if configure_result.returncode != 0:
        print("CMake configure failed:\n" + configure_result.stdout + configure_result.stderr)
        return 2

    def build_tests():
        return run([cmake, "--build", str(build_dir), "--target", "EdgeGlowTests",
                    "--parallel", "1"], timeout=args.build_timeout)

    test_exe = build_dir / "tests" / "EdgeGlowTests.exe"
    baseline_build = build_tests()
    if baseline_build.returncode != 0:
        print("Baseline build failed:\n" + baseline_build.stdout + baseline_build.stderr)
        return 2
    baseline_run = run([str(test_exe)], timeout=args.test_timeout)
    if baseline_run.returncode != 0:
        print("Baseline tests failed:\n" + baseline_run.stdout[-4000:])
        return 2
    print(f"Baseline tests passed; {len(mutants)} mutants to evaluate.\n")

    killed = 0
    survived = []
    compile_errors = []

    try:
        for index, mutant in enumerate(mutants, 1):
            rel = mutant["file"]
            target = work_root / rel
            lines = list(mutant["lines"])
            lines[mutant["line"] - 1] = mutant["new_line"]
            mutated_text = "".join(lines)
            target.write_text(mutated_text, encoding="utf-8", newline="")

            status = "SURVIVED"
            try:
                build_result = build_tests()
                if build_result.returncode != 0:
                    status = "COMPILE_ERROR"
                    compile_errors.append(mutant)
                else:
                    test_result = run([str(test_exe)], timeout=args.test_timeout)
                    if test_result.returncode != 0:
                        status = "KILLED"
                        killed += 1
                    else:
                        survived.append(mutant)
            except subprocess.TimeoutExpired:
                status = "KILLED(timeout)"
                killed += 1
            finally:
                original_text = "".join(mutant["lines"])
                target.write_text(original_text, encoding="utf-8", newline="")

            marker = "+" if status.startswith("KILLED") else "-"
            print(f"[{index:03d}/{len(mutants):03d}] {marker} {status:<15} "
                  f"{rel}:{mutant['line']}  {mutant['desc']}")

        total_valid = killed + len(survived)
        score = (100.0 * killed / total_valid) if total_valid else 100.0
        raw_score = (100.0 * killed / len(all_mutants)) if all_mutants else 100.0
        print("\n=== Mutation Summary ===")
        print(f"Total generated           : {len(all_mutants)}")
        print(f"Equivalent (excluded)     : {len(equivalent)}")
        print(f"Evaluated (non-equivalent): {len(mutants)}")
        print(f"Killed                    : {killed}")
        print(f"Survived                  : {len(survived)}")
        print(f"Compile errors            : {len(compile_errors)}")
        print(f"Mutation score (eq-excl.) : {score:.2f}% (killed / evaluated)")
        print(f"Raw score (eq as survived): {raw_score:.2f}%")
        if survived:
            print("\nSurvived mutants:")
            for mutant in survived:
                print(f"  {mutant['file']}:{mutant['line']}  {mutant['desc']}")
                print(f"    {mutant['orig_line'].strip()}")
                print(f"    -> {mutant['new_line'].strip()}")
        if compile_errors:
            print("\nCompile-error mutants (excluded from score):")
            for mutant in compile_errors:
                print(f"  {mutant['file']}:{mutant['line']}  {mutant['desc']}")
        if equivalent:
            print("\nEquivalent mutants (excluded with justified reasons):")
            for mutant in equivalent:
                print(f"  {mutant['file']}:{mutant['line']}  {mutant['desc']}")
                print(f"    reason: {mutant['equivalent']}")
        return 0
    finally:
        if not args.keep:
            shutil.rmtree(temp_root, ignore_errors=True)
        else:
            print("Kept temporary workspace:", temp_root)


if __name__ == "__main__":
    sys.exit(main())
