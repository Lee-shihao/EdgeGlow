# EdgeGlow

[简体中文](README.zh-CN.md) | English

EdgeGlow is a Windows desktop app that helps users reduce prolonged sitting and poor posture. It uses a local camera and ONNX Runtime to detect posture, then provides gentle reminders through a screen-edge glow.

**Platform:** Windows 10 / 11 x64  
**Current release:** 1.3.3

**License:** [MIT](LICENSE)

## Features

- Local posture detection with MoveNet Lightning
- 50-minute work / 10-minute rest reminder cycle
- Multi-monitor edge glow with three colors and fullscreen protection
- Posture calibration and live pose preview
- Dark native Windows interface
- Daily work and rest statistics
- Local-only processing: camera frames are not uploaded
- Optional version update check (off by default, GitHub Releases only)
- Installer and portable editions

## Download

Download the latest Windows release from [GitHub Releases](https://github.com/Lee-shihao/EdgeGlow/releases).

- `EdgeGlow-Setup-1.3.3.exe`: standard installation
- `EdgeGlow-Portable-1.3.3.exe`: no-install portable edition

## Quick start

1. Finish installation or launch EdgeGlow from its shortcut.
2. The status panel opens automatically. Closing it keeps the app in the tray.
3. Complete a posture calibration with a comfortable, upright sitting position.
4. Adjust camera position or lighting if posture detection is unstable.

The app automatically uses English or Simplified Chinese based on the Windows user interface language.

## Privacy

EdgeGlow processes camera samples locally. Images are never uploaded. By default frames are not saved. When the log level is set to DEBUG or TRACE for troubleshooting, the 192x192 analysis frames are saved locally as PPM files (up to 200 rolling files) under `%LOCALAPPDATA%\EdgeGlow\logs\presence\`; returning the log level to INFO stops saving. Logs remain under the current user's local application data directory. Configuration is stored beside the executable, falling back to local application data when that directory is not writable.

Automatic update checks are off by default. When enabled from the tray menu, EdgeGlow makes one HTTPS request to the GitHub Releases API every 24 hours to read only the latest version tag; no camera frames, usage data, or device identifiers are sent. New versions are downloaded and installed by you from the official GitHub Release page.

## Build

Requirements:

- CMake 3.20+
- C++17 compiler
- Windows SDK
- ONNX Runtime files already included in `third_party/onnxruntime`
- MoveNet Lightning model at `models/movenet_lightning.onnx`

```powershell
cmake -S . -B build-real -G "MinGW Makefiles" `
  -DCMAKE_C_COMPILER="<mingw-w64>\bin\gcc.exe" `
  -DCMAKE_CXX_COMPILER="<mingw-w64>\bin\g++.exe"
cmake --build build-real
```

Build the installer and portable package:

```powershell
cmake --build build-real --target edgeglow-package
```

## Contributing

Bug reports and feature requests are welcome:

- [Report a bug](https://github.com/Lee-shihao/EdgeGlow/issues/new/choose)
- [Star the project](https://github.com/Lee-shihao/EdgeGlow)

## Support

EdgeGlow is free and open source. Donations are optional:

<p align="center">
  <img src="assets/wechat-donate.jpg" alt="WeChat donation QR code" width="280">
</p>

## Documentation

- [Chinese README](README.zh-CN.md)
- [Detailed design](docs/EdgeGlow_Detailed_Design.md)
- [Binary presence decision and evidence](docs/EdgeGlow_Binary_Presence.md)
- [v1.2.1 changes](docs/EdgeGlow_v1.2.1_changes.md)
- [v1.2.2 changes](docs/EdgeGlow_v1.2.2_changes.md)
- [v1.3.0 changes](docs/EdgeGlow_v1.3.0_changes.md)
- [v1.3.1 changes](docs/EdgeGlow_v1.3.1_changes.md)
- [v1.3.2 changes](docs/EdgeGlow_v1.3.2_changes.md)
- [v1.3.3 changes](docs/EdgeGlow_v1.3.3_changes.md)
