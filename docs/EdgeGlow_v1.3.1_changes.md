# EdgeGlow 1.3.1：后台自动更新、可配置节律与日志自绘滚动条

## 目标与判断

- 更新流程应尽量低摩擦：检测到新版本后由应用后台完成下载，用户只需一次点击即可安装并重启，不再需要手动打开网页下载。
- 工作/休息节律属于个人节奏偏好：默认保留建议的 50 分钟 / 10 分钟，但允许用户在状态面板内直接调整并即时生效。
- 日志浏览框的系统滚动条与深色面板风格不一致：改为与面板视觉一致的自绘深色滚动条。

## 实现

- **后台自动更新与一键安装**
  - `src/update_check.cpp`：新增 `BuildInstallerUrl`、`LocalInstallerFileName`、`UpdatesDirectory`、`DownloadInstaller`、`CleanupOldDownloads`；通过 WinHTTP（`WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY`，自动使用系统代理）下载对应 Release 资产到 `%LOCALAPPDATA%\EdgeGlow\updates\`，自动跟随 GitHub 重定向，写入 `.part` 后校验 HTTP 200 / 大小 / PE 头（MZ）再原子替换。
  - `src/tray_win32.cpp`：状态流转为 发现新版本 → 后台下载中（气泡提示）→ 已就绪（气泡/菜单「安装更新 vX 并重启」）。标准版以 `/S --dir=<当前目录> --no-desktop --run`（未开启自启时附 `--no-autostart`）静默升级并自动重启；便携版运行下载的 Portable 包完成覆盖与重启；失败可重试下载或打开发布页面。
  - `installer/setup_main.cpp`：新增 `--run`（静默安装成功后自动启动新版本）。
- **可配置工作/休息节律**
  - `src/config.c/.h`：新增 `WorkDurationMin`（默认 50，范围 5–240）、`RestDurationMin`（默认 10，范围 5–120）与 `Config_SaveRhythm`。
  - `src/fatigue_fsm.c/.h`：新增 `FatigueFSM_SetDurations`；`src/main.cpp` 每个采样周期检测配置变化并即时应用，离线恢复衰减按配置休息时长计算。
  - `src/status_window.cpp`：新增「节律」设置行（工作/休息分钟数 +/− 步进，提示「建议 50 / 10」）；`src/preview_window.cpp` 与锁屏/休眠恢复阈值同步使用配置节律。
- **日志自绘滚动条**：去掉编辑框系统滚动条，改为与深色面板一致的自绘圆角滚动条（支持滚轮、拖动、点击翻页与键盘滚动同步）。

## 验证与边界

- Release / REAL ONNX 构建（MinGW-w64）：零警告；88/88 单元测试通过（新增节律配置夹取/持久化、FSM 调速、更新资源命名与 URL 用例）。
- 实测：向真实 Release 资产运行下载探针成功（自动跟随重定向、校验通过）；`FetchLatestVersion` 经系统代理正确返回最新版本；窗口消息模拟点击节律步进器成功写入 `WorkDurationMin` / `RestDurationMin` 并落盘。
- 自动更新仅下载官方 GitHub Release 资产；请求不含摄像头画面、使用数据或设备标识。更新安装由用户点击气泡/菜单触发，不会静默替换正在运行的程序。
