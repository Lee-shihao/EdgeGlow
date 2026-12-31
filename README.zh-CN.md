# EdgeGlow

简体中文 | [English](README.md)

EdgeGlow 是一款 Windows 桌面久坐与姿态提醒工具。它在本地读取摄像头画面并结合 ONNX Runtime 姿态检测，在连续工作或姿态不良时通过屏幕边缘柔和提示提醒休息。

**平台：** Windows 10 / 11 x64  
**当前版本：** 1.3.3

**许可证：** [MIT](LICENSE)

## 特性

- 本地 MoveNet Lightning 姿态检测
- 50 分钟工作 / 10 分钟休息提醒节律
- 多显示器柔和边缘提醒、三种颜色与全屏应用保护
- 姿态校准与实时姿态预览
- 原生深色 Windows 界面
- 当日工作与休息统计
- 摄像头画面仅在本地处理，不上传
- 可选的版本更新检查（默认关闭，仅查询 GitHub Releases）
- 提供安装版与便携版

## 下载

从 [GitHub Releases](https://github.com/Lee-shihao/EdgeGlow/releases) 下载最新 Windows 版本：

- `EdgeGlow-Setup-1.3.3.exe`：标准安装版
- `EdgeGlow-Portable-1.3.3.exe`：免安装便携版

## 快速开始

1. 安装完成后默认启动 EdgeGlow，也可以双击快捷方式启动。
2. 状态面板自动显示；关闭面板后程序继续在托盘运行。
3. 点击一次姿态校准，保持舒适坐姿约 8 秒，等待校准成功。
   从 1.2.0 或更早版本升级后需要重新校准；未校准时仍正常累计工作和休息，暂不判断前倾/低头。
4. 如果姿态识别不稳定，调整摄像头位置或环境光照。

应用会根据 Windows 用户界面语言自动使用简体中文或英语。

## 隐私

EdgeGlow 在本地处理摄像头采样，不上传画面。默认不保存画面；仅当为排查问题将日志级别切到 DEBUG 或 TRACE 时，会把 192×192 的判定输入帧以 PPM 文件保存在 `%LOCALAPPDATA%\EdgeGlow\logs\presence\`（滚动保留最多 200 帧），切回 INFO 即停止保存。日志保存在当前 Windows 用户的本地应用数据目录；配置优先保存在程序目录，无法写入时回退到本地应用数据目录。

自动检查更新默认关闭。在托盘菜单开启后，EdgeGlow 每 24 小时仅向 GitHub Releases API 发起一次 HTTPS 请求读取最新版本号，不发送任何摄像头画面、使用数据或设备标识；新版本由你从官方 GitHub Release 页面下载安装。

## 源码构建

环境要求：

- CMake 3.20+
- C++17 编译器
- Windows SDK
- 仓库已包含 ONNX Runtime 文件
- 模型文件位于 `models/movenet_lightning.onnx`

```powershell
cmake -S . -B build-real -G "MinGW Makefiles" `
  -DCMAKE_C_COMPILER="<mingw-w64>\bin\gcc.exe" `
  -DCMAKE_CXX_COMPILER="<mingw-w64>\bin\g++.exe"
cmake --build build-real
```

生成安装版和便携版：

```powershell
cmake --build build-real --target edgeglow-package
```

## 参与贡献

欢迎反馈问题与功能建议：

- [提交 Bug](https://github.com/Lee-shihao/EdgeGlow/issues/new/choose)
- [在 GitHub 上关注项目](https://github.com/Lee-shihao/EdgeGlow)

## 支持

EdgeGlow 免费开源，捐赠完全自愿：

<p align="center">
  <img src="assets/wechat-donate.jpg" alt="微信捐赠二维码" width="280">
</p>

## 文档

- [English README](README.md)
- [详细设计](docs/EdgeGlow_Detailed_Design.md)
- [在位判定二值化：证据与逻辑](docs/EdgeGlow_Binary_Presence.md)
- [v1.2.1 变更](docs/EdgeGlow_v1.2.1_changes.md)
- [v1.2.2 变更](docs/EdgeGlow_v1.2.2_changes.md)
- [v1.3.0 变更](docs/EdgeGlow_v1.3.0_changes.md)
- [v1.3.1 变更](docs/EdgeGlow_v1.3.1_changes.md)
- [v1.3.2 变更](docs/EdgeGlow_v1.3.2_changes.md)
- [v1.3.3 变更](docs/EdgeGlow_v1.3.3_changes.md)
