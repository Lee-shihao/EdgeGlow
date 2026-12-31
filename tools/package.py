#!/usr/bin/env python3
"""Build the Windows standard EdgeGlow installer (EdgeGlow-Setup-<version>.exe).

Two responsibilities:
  1. Pack the built application payload into dist/payload.bin (EGPK container).
  2. Compile the native Win32 installer/uninstaller (installer/setup_main.cpp +
     setup.rc with embedded RCDATA payload) into a single self-contained EXE.
"""

import argparse
import shutil
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

MAGIC = 0x4B504745  # "EGPK"
VERSION = 1

VC_RUNTIME_DLLS = (
    "msvcp140.dll",
    "msvcp140_1.dll",
    "vcruntime140.dll",
    "vcruntime140_1.dll",
)

README = """EdgeGlow {version} (Windows x64)
================================

Install:
  Double-click EdgeGlow-Setup.exe and follow the wizard. No administrator
  privileges are required. By default EdgeGlow is installed to
  %LOCALAPPDATA%\\Programs\\EdgeGlow, with Start Menu / Desktop shortcuts and
  launch-at-logon enabled. The app opens after installation by default,
  and each launch opens its status panel.

Uninstall:
  Open Settings -> Apps -> Installed apps (or Control Panel ->
  Programs and Features), select EdgeGlow and click Uninstall.

Silent install / uninstall (for automation):
  EdgeGlow-Setup.exe /S
  EdgeGlow-Setup.exe /S --no-autostart --dir="D:\\SomeDir"
  "%LOCALAPPDATA%\\Programs\\EdgeGlow\\Uninstall.exe" /S --uninstall
"""


def read_version(root: Path) -> str:
    header = (root / "src" / "version.h").read_text(encoding="utf-8")
    for line in header.splitlines():
        if line.strip().startswith("#define EDGEGLOW_VERSION_TEXT"):
            return line.split()[-1].strip('"L')
    return "1.3.3"


def find_source_dll(name: str, bin_dir: Path, root: Path) -> Path | None:
    for candidate in (
        bin_dir / name,
        root / "third_party" / "onnxruntime" / "lib" / name,
        Path("C:/Windows/System32") / name,
        Path("D:/Xilinx/.xinstall/2025.1/bin") / name,
    ):
        if candidate.is_file():
            return candidate
    return None


def collect_payload(root: Path, bin_dir: Path) -> dict[str, Path]:
    payload: dict[str, Path] = {"EdgeGlow.exe": bin_dir / "EdgeGlow.exe"}
    onnx_dll = bin_dir / "onnxruntime.dll"
    if not onnx_dll.is_file():
        onnx_dll = root / "third_party" / "onnxruntime" / "lib" / "onnxruntime.dll"
    payload["onnxruntime.dll"] = onnx_dll
    for dll in VC_RUNTIME_DLLS:
        source = find_source_dll(dll, bin_dir, root)
        if source is not None:
            payload[dll] = source
    model = bin_dir / "models" / "movenet_lightning.onnx"
    if not model.is_file():
        model = root / "models" / "movenet_lightning.onnx"
    payload["models/movenet_lightning.onnx"] = model
    donation_qr = root / "assets" / "wechat-donate.jpg"
    if donation_qr.is_file():
        payload["assets/wechat-donate.jpg"] = donation_qr
    license_file = (
        root / "third_party" / "onnxruntime" / "licenses" / "ONNX_RUNTIME_LICENSE.txt"
    )
    if license_file.is_file():
        payload["ONNX_RUNTIME_LICENSE.txt"] = license_file
    for rel, src in payload.items():
        if not src.is_file():
            raise FileNotFoundError(f"Required payload file missing: {rel} -> {src}")
    return payload


def write_payload(payload: dict[str, Path], out: Path) -> None:
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open("wb") as f:
        f.write(struct.pack("<III", MAGIC, VERSION, len(payload)))
        for rel, src in payload.items():
            name = rel.replace("\\", "/").encode("utf-8")
            data = src.read_bytes()
            f.write(struct.pack("<I", len(name)))
            f.write(name)
            f.write(struct.pack("<I", len(data)))
            f.write(data)


def compile_setup(root: Path, payload_bin: Path, out_exe: Path,
                  mingw_bin: Path) -> None:
    gxx = mingw_bin / "g++.exe"
    windres = mingw_bin / "windres.exe"
    obj = root / "dist" / "setup_main.o"
    res = root / "dist" / "setup_res.o"
    obj.parent.mkdir(parents=True, exist_ok=True)

    subprocess.run(
        [str(windres), "--codepage=65001", "-I", str(root / "installer"), "-I", str(root / "src"),
         str(root / "installer" / "setup.rc"), "-O", "coff", "-o", str(res)],
        check=True,
    )
    subprocess.run(
        [str(gxx), "-std=c++17", "-O2", "-Wall", "-Wextra",
         "-Wno-unused-parameter", "-DUNICODE", "-D_UNICODE",
         "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX",
         "-finput-charset=UTF-8", "-fexec-charset=UTF-8",
         "-I", str(root / "installer"), "-I", str(root / "src"),
         "-static", "-static-libgcc", "-static-libstdc++",
         "-c", str(root / "installer" / "setup_main.cpp"), "-o", str(obj)],
        check=True,
    )
    subprocess.run(
        [str(gxx), "-static", "-static-libgcc", "-static-libstdc++",
         "-mwindows", str(obj), str(res), "-o", str(out_exe),
         "-lcomctl32", "-lshlwapi", "-lole32", "-lshell32", "-luuid",
         "-lgdiplus", "-luser32", "-lgdi32", "-ladvapi32"],
        check=True,
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Build the Windows EdgeGlow installer")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--bin-dir", type=Path, default=None)
    parser.add_argument("--payload-only", action="store_true")
    parser.add_argument("--payload-out", type=Path, default=None)
    parser.add_argument("--mingw-bin", type=Path, default=None)
    parser.add_argument("--out", type=Path, default=None)
    args = parser.parse_args()

    root = args.root.resolve()
    version = read_version(root)
    dist = root / "dist"

    bin_dir = args.bin_dir
    if bin_dir is None:
        for candidate in (root / "build-real" / "bin", root / "build" / "bin"):
            if (candidate / "EdgeGlow.exe").is_file():
                bin_dir = candidate
                break
    if bin_dir is None or not (bin_dir / "EdgeGlow.exe").is_file():
        print("ERROR: EdgeGlow.exe not found. Build the application first.", file=sys.stderr)
        return 1
    bin_dir = bin_dir.resolve()

    payload_bin = args.payload_out or (dist / "payload.bin")
    payload = collect_payload(root, bin_dir)
    write_payload(payload, payload_bin)
    print(f"Payload written: {payload_bin} ({payload_bin.stat().st_size} bytes, "
          f"{len(payload)} files)")

    if args.payload_only:
        return 0

    mingw_bin = args.mingw_bin or Path(
        "D:/Xilinx/2025.1/tps/mingw/10.0.0/win64.o/nt/bin")
    out_exe = args.out or (dist / f"EdgeGlow-Setup-{version}.exe")
    out_exe.parent.mkdir(parents=True, exist_ok=True)
    compile_setup(root, payload_bin, out_exe, mingw_bin)
    print(f"Installer created: {out_exe} ({out_exe.stat().st_size} bytes)")

    # Portable edition: same self-contained binary, launched by filename detection.
    portable = out_exe.with_name(f"EdgeGlow-Portable-{version}.exe")
    shutil.copy2(out_exe, portable)
    print(f"Portable created: {portable} ({portable.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
