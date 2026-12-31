# EdgeGlow 详细设计（当前实现）

- 目标平台：Windows 10 / 11 x64
- 语言/技术栈：C11 / C++17，Win32 API，Media Foundation，GDI+，ONNX Runtime C API，WinHTTP（更新检查与后台下载）
- 版本对应：v1.3.3 + 二值在位判定 + 后台自动更新 + 可配置节律（2026-12-31）
- 说明：本文描述**当前代码行为**，与源码不一致时以源码为准；历史版本变更见 `docs/EdgeGlow_v1.2.1_changes.md`、`docs/EdgeGlow_v1.2.2_changes.md`、`docs/EdgeGlow_v1.3.0_changes.md`、`docs/EdgeGlow_v1.3.1_changes.md`、`docs/EdgeGlow_v1.3.2_changes.md`、`docs/EdgeGlow_v1.3.3_changes.md`。

---

## 1. 总体架构与线程模型

单进程双线程：

```text
Worker Thread（数据面）                       Main UI Thread（控制面）
摄像头采集 → 192×192 预处理 → MoveNet 推理       Win32 消息循环 / 托盘 / 状态面板
  → 在位判定 → 姿态分析 → 工作负荷状态机          系统事件：锁屏、休眠、显示器变化
  → 工作统计 / 遥测 / 光晕提醒                   多显示器 Layered Window 边缘光晕
                 ↘  SharedState（原子变量 + SRWLOCK） ↙
```

- `SharedState`（`src/shared_state.h`）：高频字段用 `std::atomic`（工作负荷、状态、请求标志、遥测），校准基准与诊断快照用 `SRWLOCK` 保护。
- 单实例：`Local\EdgeGlow.SingleInstance` 互斥量；重复启动激活已有实例并打开状态面板（`--autostart` 静默退出）。
- 命令行：`--autostart`（自启）、`--uninstall-autostart`（清理自启注册表）、`--preview`（启动时打开骨架预览）。

## 2. 主采样链路

1. **调度**（`src/sample_policy.h`）：
   - 基础周期 `SampleIntervalSec`（默认 5 秒）；
   - 已确认离位：30 秒；在位且连续 5 分钟无键鼠输入：15 秒；输入恢复立即回到基础周期；
   - 校准会话期间固定 1 秒采样；暂停/锁屏/系统挂起/会议室占用时不采样。
2. **采集**（`src/camera_mf.cpp`、`src/camera_warmup.h`）：
   - 每次采样打开 Media Foundation `IMFSourceReader`，读取单帧后立即释放，摄像头指示灯随即熄灭；
   - 冷启动 AE/AWB 预热：至少 3 帧、连续 2 次帧签名稳定（Δluma ≤ 2.0、ΔRGB ≤ 2.5）、上限 1200 ms；过曝（luma ≥ 235）不算收敛；
   - RGB24 协商失败时回退到原生媒体类型并转换；输出等比例 192×192（letterbox）；原始帧与中间缓冲 `SecureZeroMemory` 清零；
   - `E_ACCESSDENIED` / `MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED` 等归为 `DEVICE_BUSY` → 会议占用 `PAUSED_MEETING`，冻结计时不打扰。
3. **推理**（`src/inference.cpp`）：
   - ONNX Runtime C API，`models/movenet_lightning.onnx`，输入 `[1,192,192,3]`（自动适配 uint8 NHWC / float NHWC / NCHW），输出 17 个关键点 `[y, x, score]`；
   - `ENABLE_ONNX_MOCK=ON` 时使用模拟关键点（仅开发/测试）。
4. **在位判定**（`src/presence.c`，详见 `docs/EdgeGlow_Binary_Presence.md`）：
   - 仅用 5 个头肩点；`H=max(N,EL,ER)`，`S=0.6*max(SL,SR)+0.4*min(SL,SR)`，`P=0.45*H+0.55*S`；
   - 几何门控：至少 2 点头肩置信度 > 0.35；双肩有效时肩宽 ∈ [0.10, 0.95]；有效点离散度 ≥ 0.04；
   - 二值证据：`geometry_ok && P >= 0.38` → `EV_PRESENT`，否则 `EV_ABSENT`（含空椅幻觉、暗光、遮挡、非有限/越界输入）；不再存在 UNKNOWN/NONE。
5. **姿态分析**（`src/posture.c`）：
   - 特征：肩宽 `shoulder_width`、颈距 `neck_dy = 肩中心y - 鼻尖y`、人体中心、鼻尖位置；
   - 可用性：双肩置信度 ≥ 0.35、肩宽 ∈ [0.06, 0.95]、中心在画面内；低头还要求鼻尖置信度 ≥ 0.35、鼻尖在画面内且颈距 ∈ [-0.15, 0.60]；
   - 需先校准基准：前倾 `shoulder_width/base > 1.15`（保持 1.08），低头 `(neck_dy/shoulder_width)/基准比值 < 0.78`（保持 0.86），均含 5 秒进入 / 3 秒解除迟滞；
   - 低活动：最近 300 秒按时间加权的关键点方差，静止判定阈值（中心 σ<0.008、头 σ<0.012、肩宽 σ<0.010）；低活动独立于不良姿态；
   - 校准会话（`src/calibration.h`）：点击启动 30 秒内收集 5 个稳定样本且跨度 ≥ 4 秒，样本间宽度/比值偏差 > 10% 则重新累计；成功取中位数写入 `GeometryVersion=2` 基准；画面宽高比变化时自动失效并要求重新校准。
6. **工作负荷状态机**（`src/fatigue_fsm.c`）：
   - 证据二值；连续性要求 `dt>0 && dt<=45s`；同一证据连续 2 帧且跨度 ≥ 3 秒才 `settled=true` 结算本区间（首帧/切换帧/长缺口不结算，`interval_sec=0`）；
   - 工作/休息节律可在状态面板配置（默认 50 分钟工作 / 10 分钟休息；`WorkDurationMin` 5–240、`RestDurationMin` 5–120）；配置变化在下一采样周期生效（`FatigueFSM_SetDurations`）；
   - `PRESENT`：`work_load += (100/work_sec)*dt`；`ABSENT`：`work_load -= (100/rest_sec)*dt`，离席累计 ≥ `rest_sec` 清零；`fatigue_score = work_load`；
   - 提醒迟滞：`>=100` 触发 `reminder_active`，`<=60` 解除；`reminder_fired` 仅上升沿；
   - 姿态附加负荷独立累计/恢复（`50/work_sec` 增长、`100/rest_sec` 恢复），姿态不可用不影响基础负荷；
   - 未结算帧展示状态沿用已确认 `presence`（`NORMAL_WORK` / `AWAY_RESTING`），不产生 UNKNOWN 展示态。
7. **统计与遥测**（`src/work_stats.c`、`src/diagnostics.cpp`）：
   - `WorkStats` 按 `work_sec/rest_sec/poor_posture_sec/unknown_sec/streak/reminder_count/sample_count/last_score` 记录当日数据，约每 30 秒和重要事件保存；`unknown_sec` 字段保留兼容旧数据，新逻辑下不再产生；
   - 遥测快照含摄像头状态、亮度、采集/推理耗时、关键点、在位置信度、姿态标志、光晕状态与错误信息。

## 3. 提醒与渲染

- **工作休息提醒**：`work_load >= 100` 且未暂停、在位且非离席/系统挂起/全屏时显示。采用波次包络：每 20 秒一波，前 6 秒为 3 次 2 秒脉冲（0.45→1.0 基线/峰值），随后维持弱光并在最后 2 秒淡出；波间隔 100 秒（周期 120 秒），连续未解除时波次强度逐级提升 0.8/0.9/1.0。只保留这一种默认识别/提醒策略，不弹托盘气泡、不提供静态/动态切换。
- **姿态短提示**：不良姿态持续 30 秒或检测到低活动时触发，显示 8 秒（2 秒平滑淡入/淡出），冷却 10 分钟（`src/reminder_policy.h`）。
- **渲染**（`src/overlay_win32.cpp`、`src/overlay_math.cpp`）：
  - 每台显示器按 `rcWork`（排除任务栏/停靠栏）拆成上/下/左/右四个条带窗口，`WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`，`UpdateLayeredWindow` 仅提交条带区域；左右条带避开上下条带高度防止角落叠加；
  - 窗口位于 topmost 层中任务栏之下（`SetWindowPos(..., trayHwnd, ...)`），显示时不重复置顶到任务栏/其他弹出窗口之上；工作区变化（`WM_SETTINGCHANGE` 的 `SPI_SETWORKAREA`）或 `WM_DISPLAYCHANGE` 时重建条带；
  - 默认颜色 `#E88977`（可选 `#D9AD65`、`#6BBDB4`），宽度 16–36 DIP（按每台显示器 `GetDpiForMonitor` 换算为物理像素），峰值透明度 170；边缘带线性衰减；相同渲染参数不重复上传像素；
  - 覆盖层可见期间也每 500ms 检查全屏：`SHQueryUserNotificationState` 返回 D3D 全屏/演示模式，或 `QUNS_BUSY` 且前台窗口覆盖整块显示器时立即抑制；`QUNS_BUSY` 不再盲信，避免覆盖层自抑制。
- **暂停/抑制**：托盘手动暂停（30 分钟，`EG_CMD_PAUSE_30/60` 保留）；会议占用 `PAUSED_MEETING`；锁屏/休眠期间挂起采样；全屏抑制。
- **锁屏/唤醒恢复**：`WM_WTSSESSION_CHANGE` / `WM_POWERBROADCAST` 记录起止时间；若时长 ≥ 600 秒，调用 `RequestFatigueReset` 同步清零展示负荷/提醒并请求 FSM 重置，避免解锁瞬间用旧 `reminder_active` 闪光晕；否则仅恢复采样。

## 4. 界面、托盘与配置

- **状态面板**（`src/status_window.cpp`）：680×860 基准布局，1 秒刷新；显示估计剩余时间/状态/采样信息、操作按钮、今日统计、节律设置（工作/休息分钟数 +/− 步进，默认 50/10）、提醒设置（颜色）和最近记录（16 条，只读多行编辑框，内容不变不重绘；自绘深色滚动条替代系统滚动条，支持滚轮、拖动、翻页）。
- **托盘菜单**（`src/tray_win32.cpp`、`src/tray_menu.cpp`）：打开面板、暂停/恢复、校准、重置负荷、开机自启、自动检查更新（开关）、检查更新 / 正在下载更新 / 安装更新并重启 / 重试下载、打开发布页面、支持捐赠、关注项目、退出；深色自绘菜单，失败回退系统菜单。托盘气泡通知更新状态（发现→下载中→已就绪可点击安装）。
- **配置**（`src/config.c`）：优先 exe 同级 `edgeglow.ini`，写入失败回退 `%LOCALAPPDATA%\EdgeGlow\edgeglow.ini`。
  - `[General]`：`SampleIntervalSec=5`（1–30）、`LogLevel=2`（0 TRACE–4 ERROR）、`WorkDurationMin=50`（5–240）、`RestDurationMin=10`（5–120）、`AutoCheckUpdate=0`
  - `[Overlay]`：`GlowColorRGB=15239543`（0xE88977）、`MinWidthPx=16`、`MaxWidthPx=36`、`MaxAlpha=170`（宽度单位为 96 DPI 逻辑像素/DIP）
  - `[Calibration]`：`HasBaseline`、`BaseShoulderWidth`、`BaseNeckDy`、`AspectRatio`、`GeometryVersion=2`
- **持久化**：`%LOCALAPPDATA%\EdgeGlow\fatigue-state.bin`（魔术字 + CRC32，记录保存时间，启动时按离线时长做恢复衰减）与 `work-stats.bin`（v2，CRC32，兼容 v1）；原子写入（临时文件替换）。
- **日志**：`%LOCALAPPDATA%\EdgeGlow\logs\edgeglow-YYYYMMDD.log` 按日滚动，单文件默认 8 MiB 轮转；DEBUG/TRACE 级别额外把 192×192 判定帧以 PPM 保存到 `logs\presence\`（滚动最多 200 帧），切回 INFO 停止。

## 5. 更新检查与后台下载（可选）

- 仅在用户开启自动检查后自动联网，或手动点「检查更新」：`src/update_check.cpp` 通过 WinHTTP（`WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY`，自动使用系统/IE 代理设置）HTTPS GET `https://api.github.com/repos/Lee-shihao/EdgeGlow/releases/latest`，5 秒超时、64KB 上限、仅解析 `tag_name`，与本地 `version.h` 做 4 段版本比较；
- 后台线程：启动后延迟 15 秒首次检查，之后每 24 小时一次；默认关闭（`AutoCheckUpdate=0`），托盘菜单可开关或手动检查；
- 发现新版本：后台线程自动下载对应 Release 资产（`EdgeGlow-Setup-<ver>.exe`，便携版为 `EdgeGlow-Portable-<ver>.exe`）到 `%LOCALAPPDATA%\EdgeGlow\updates\`：HTTPS 自动跟随 GitHub 重定向、写 `.part` 临时文件、校验 HTTP 200 / 大小 / PE 头（MZ）后原子替换；失败时提示并可在菜单重试或打开下载页；
- 下载完成后托盘气泡提示「已就绪」，点击气泡或菜单「安装更新并重启」即可：标准版以 `/S --dir=<当前目录> --no-desktop --run`（自启关闭时附 `--no-autostart`）静默升级并自动重启；便携版启动下载的 Portable 包完成覆盖与重启。请求不含摄像头画面、使用数据或设备标识。

## 6. 安装与交付

- 安装版/便携版为自打包的可执行载荷（`installer/setup_main.cpp`、`tools/package.py`）：
  - 安装默认路径 `%LOCALAPPDATA%\Programs\EdgeGlow`，创建开始菜单/桌面快捷方式与 `Run` 自启项，写入卸载注册表项；支持 `/S`（或 `--silent`）静默安装/卸载、`--no-autostart`、`--no-desktop`、`--portable`、`--run`（静默安装成功后自动启动新版本，用于应用内更新）；
  - 静默安装前会尝试优雅关闭已安装的旧版进程（超时后强制结束）；
  - 便携版按文件名 `Portable` 或 `--portable` 走免安装解压启动流程。
- 构建：`CMakeLists.txt`（CMake ≥ 3.20，MSVC `/MT` 或 MinGW-w64，C++17）；`edgeglow-package` 目标调用 `tools/package.py` 产出 `dist/EdgeGlow-Setup-<version>.exe` 与便携版。
- 依赖：`third_party/onnxruntime/`（头文件、导入库、DLL）、`models/movenet_lightning.onnx`、`assets/`（图标、捐赠二维码）。

## 7. 测试与验证

- 单元测试：`EdgeGlowTests`（`tests/`），覆盖在位二值判定、姿态几何、校准会话、状态机确认/边界/长缺口、提醒迟滞、统计持久化、配置回退、日志、诊断、图像转换、光晕参数、更新版本解析等；当前 90/90 通过。
- 构建与测试命令（MinGW 示例）：

```powershell
cmake -S . -B build-real -G "MinGW Makefiles" `
  -DCMAKE_C_COMPILER="<mingw-w64>\bin\gcc.exe" `
  -DCMAKE_CXX_COMPILER="<mingw-w64>\bin\g++.exe"
cmake --build build-real
cmake --build build-real --target test
```

- 真实摄像头/模型探针：`tools/perception_probe.cpp`（本地验证工具，不在默认测试目标内）。
- 实测证据与日志样例见 `docs/EdgeGlow_Binary_Presence.md`。

## 8. 已知边界与产品约束

- 工作负荷是产品提醒进度，不是医学意义上的疲劳或脊柱角度测量；“前倾/低头”是基于二维关键点相对校准基准的代理指标。
- 识别受取景、光照、遮挡、相机角度与个人校准影响；暗光/遮挡按二值设计归入离席恢复，用户可接受该噪声或用「暂停提醒」手动控制。
- 系统锁屏/休眠不采样；摄像头被会议软件占用时静默冻结计时；全屏独占时抑制可见提醒。
- 自动更新检查默认关闭，开启后访问 GitHub Releases 接口并在后台下载安装包到本地更新目录；安装由用户点击气泡/菜单触发（标准版静默升级并自动重启，便携版运行下载的 Portable 包）。

## 9. 文档索引

- `docs/EdgeGlow_Binary_Presence.md`：在位判定二值化的实测证据、根因与实现记录
- `docs/EdgeGlow_v1.2.1_changes.md`：v1.2.1 变更与验证记录
- `docs/EdgeGlow_v1.2.2_changes.md`：v1.2.2 界面、启动与提醒变更记录
- `docs/EdgeGlow_v1.3.0_changes.md`：v1.3.0 二值在位判定、区间结算与可选更新检查变更记录
- `docs/EdgeGlow_v1.3.1_changes.md`：v1.3.1 后台自动更新、可配置节律与日志自绘滚动条变更记录
- `docs/EdgeGlow_v1.3.2_changes.md`：v1.3.2 边缘提醒渲染重构与波次提醒变更记录
- `docs/EdgeGlow_v1.3.3_changes.md`：v1.3.3 版本资源中文描述乱码修复记录
