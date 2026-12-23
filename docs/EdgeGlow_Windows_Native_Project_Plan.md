# 项目书：EdgeGlow —— 基于 Windows 原生视觉感知的屏幕边缘光防久坐开源系统

## 1. 项目概述与定位
* **项目名称**：EdgeGlow（桌面边缘光健康守护助手）
* **核心理念**：**Zero-Hardware（零额外硬件）、Native-Lightweight（纯原生极致轻量）、Privacy-First（纯本地内存推理）、Non-Intrusive（无打扰沉浸式提醒）**。
* **技术定位**：专为 **Windows 10 / 11** 打造的 **C / C++17 原生单进程后台工具**。无需任何跨平台框架重型运行时，直接调用 Win32 原生图形/系统接口与 ONNX Runtime C API，实现安装包 < 10MB、常驻内存 < 20MB、CPU 均值占用 < 0.5% 的极客级软件体验。
* **解决痛点**：
  1. 传统防久坐软件仅依赖死板的固定倒计时，人离开座位仍在计时，或正在全神贯注写代码/打游戏时突然弹出全屏遮挡窗口，严重打断心流（Flow）。
  2. 外接桌面硬件（如智能灯带、毫米波雷达传感器）需要额外购买成本与桌面布线。
  3. 普通用户对后台调用摄像头存在强烈的隐私担忧，闭源商业软件难以获得信任。

---

## 2. 技术栈选型（Windows 原生 C / C++17 极简路线）

放弃跨平台兼容包袱，全面拥抱 Windows 原生 API 与纯 C 推理生态，实现零冗余依赖：

| 核心模块 | 选型方案 | 选型理由（工程收益） |
| :--- | :--- | :--- |
| **开发语言** | **C11 / C++17**（务实 C 风格为主） | 无缝复用 C 语言指针、静态内存缓冲区与有限状态机（FSM）经验，零学习成本。 |
| **摄像头采集** | **Windows Media Foundation (MF)** | Windows 原生底层多媒体框架，支持精确的按需开启、单帧抓拍与彻底释放，可准确捕获设备占用状态。 |
| **图像预处理** | **`stb_image_resize2.h` + 手写 SIMD/C** | 纯单头文件 C 库，零外部依赖，直接完成 NV12/YUY2 到模型输入尺寸（192x192 RGB）的转换与归一化。 |
| **本地 AI 推理** | **ONNX Runtime C API (`onnxruntime_c_api.h`)** | 官方一等公民级纯 C 接口，搭配 **MoveNet Lightning (INT8 量化模型, ~2.5MB)**，CPU 单帧推理仅需 **10~15ms**。 |
| **边缘光晕渲染** | **Win32 Layered Window + Direct2D / GDI+** | 利用 `WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW` 与 `UpdateLayeredWindow`，实现硬件级抗锯齿透明渐变光晕与彻底鼠标穿透。 |
| **后台驻留与交互** | **Win32 系统托盘 (`Shell_NotifyIconW`)** | 纯原生托盘图标与右键菜单，无需引入任何第三方 GUI 库（不依赖 Qt/Electron/WebView2）。 |
| **构建工具** | **CMake + MSVC (Visual Studio / Ninja)** | 标准 Windows C/C++ 构建链，轻松集成 GitHub Actions 自动化编译与打包。 |

---

## 3. 系统架构与单进程线程模型

整个软件编译为单一的 `EdgeGlow.exe` 进程，内部采用**双线程协同架构**，通过无锁原子变量或轻量临界区（`CRITICAL_SECTION`）通信：

```text
+-------------------------------------------------------------------------+
|                        EdgeGlow.exe (Windows 原生单进程)                 |
|                                                                         |
|  [后台工作线程: Worker Thread]             [主线程: UI & Message Loop]    |
|  +-------------------------------+        +--------------------------+  |
|  | 1. 定时唤醒 (在岗默认每 5 秒)   |        | 1. Win32 消息循环         |  |
|  | 2. Media Foundation 抓拍 1 帧  |        | 2. 托盘菜单与热键响应     |  |
|  |    (若摄像头被占用则静默跳过)   |        | 3. 系统电源/休眠事件监听  |  |
|  | 3. 静态缓冲区缩放 & 归一化     |        | 4. 多显示器坐标枚举       |  |
|  | 4. ONNX Runtime C API 推理    |        | 5. Layered Window 渲染   |  |
|  | 5. 立即 memset 清零图像内存    |        |    (60fps 呼吸渐变动画)   |  |
|  | 6. 更新疲劳状态机 (FSM)        |------->|    * 仅在红光激活时开启   |  |
|  +-------------------------------+ 原子状态 +--------------------------+  |
+-------------------------------------------------------------------------+
```

### 内存与功耗控制细节
* **零动态内存碎片**：图像采集缓冲区、缩放缓冲区及推理 Tensor 缓冲区在程序启动时静态分配一次，后续每个采样周期复用同一块内存；每次推理结束立即调用 `SecureZeroMemory` 清空图像数据。
* **按需帧率渲染**：当 `fatigue_score < 100.0f`（未触发提醒）时，边缘光晕窗口处于 `SW_HIDE` 隐藏状态，主线程完全休眠（`GetMessage` 阻塞），**GPU 占用为 0%**；仅当触发红光提醒时，才启动 `SetTimer` 以 30~60fps 刷新呼吸光晕 Alpha 透明度。

---

## 4. 核心功能与算法设计

### 4.1 工作负荷状态机（WorkLoad / Fatigue FSM）
系统维护基础工作负荷 `work_load`（`100.0` = 提醒阈值，不是医学意义上的疲劳百分比），内置节律 `T_work = 3000` 秒（50 分钟）、`T_rest = 600` 秒（10 分钟），基础速率 `V_base = 100.0 / 3000.0 ≈ 0.03333/秒`。

1. **在位确认（Presence）**
   * 单次会话抓拍两帧，每帧按头肩联合评分 `H/S/P` + 几何合理性门控给出证据（在位 / 不在位 / 中间区间）。
   * 连续 2 次同类证据确认在/不在位；中间区间清零切换计数并保持原状态；摄像头/推理异常保持原状态，不判定离席。
2. **状态 A：正常坐姿在位（NORMAL_WORK）**
   * 判定：确认在位且姿态正常（或姿态暂不可用）。
   * 计算：`work_load += V_base * dt`
3. **状态 B：不良姿态（SLOUCHING）**
   * 判定（满足任一）：前倾（肩宽较基准放大 > 15%）、低头（头肩垂距较基准缩短 > 20%）、静态（38 帧中心坐标标准差 < 0.008）。
   * 计算：基础工作负荷仍按 `V_base * dt` 累计；姿态附加负荷独立累计（`posture_load`）。
4. **状态 C：离开座位（AWAY_RESTING）**
   * 判定：连续 2 次不在位证据确认离位。
   * 恢复机制：按 `work_load -= (100.0 / 600.0) * dt` 线性恢复，累计离位满 600 秒恢复到 0；确认返回后清空恢复进度。
   * 已移除旧的“伸懒腰奖励扣减”机制。

### 4.2 Win32 鼠标穿透透明边缘光实现
* **窗口样式配置**：
  * 创建窗口时指定扩展样式：`WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`。
  * 作用：确保窗口永远置顶（覆盖普通办公软件）、不抢占当前输入法焦点、不在任务栏与 `Alt+Tab` 切换器中显示，且所有鼠标点击、滚轮事件 100% 穿透至底层应用。
* **边缘渐变光晕绘制**：
  * 使用 Direct2D 或 GDI+ 在一块 32 位 ARGB 内存位图（`DIBSection`）上绘制四周向中心透明衰减的红色线性渐变（`LinearGradientBrush`），中心区域 Alpha 严格为 `0`。
  * 通过 `UpdateLayeredWindow` 将位图提交给 Windows 桌面窗口管理器（DWM）合成，实现丝滑无锯齿的边缘光效，并随超时时间增加动态调节光晕宽度（15px -> 35px）与呼吸频率。
* **多显示器协同**：
  * 调用 `EnumDisplayMonitors` 获取所有连接显示器的虚拟桌面坐标（`RECT`），为每个显示器创建独立的透明光晕覆盖窗口，支持热插拔外接显示器（响应 `WM_DISPLAYCHANGE` 消息）。

---

## 5. Windows 边缘场景与健壮性设计

| Windows 典型场景 | 应对策略（Win32 原生机制） |
| :--- | :--- |
| **视频会议占用摄像头** | 调用 Media Foundation 创建 `IMFMediaSource` 时，若返回 `MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED` 或 `E_ACCESSDENIED`（被腾讯会议、Zoom、Teams 独占），捕获错误码并静默跳过本次采样，维持现有计时，绝不弹窗报错。 |
| **夜间暗光/过曝环境** | 计算缩放后图像有效区域平均亮度；低于 10（近全黑/遮挡）或高于 235（过曝瞬态）时按“中间区间”处理（保持原状态、不积分不恢复）。正常亮度下由头肩评分 + 几何门控判定在位。 |
| **锁屏 / 系统休眠** | 注册 `WTSRegisterSessionNotification` 监听 `WM_WTSSESSION_CHANGE`（检测 `Win+L` 锁屏）以及监听 `WM_POWERBROADCAST`（检测休眠/睡眠）。锁屏或休眠期间冻结计时；解锁/唤醒时按离席恢复速率（600 秒）折算离线恢复量。 |
| **全屏游戏 / PPT 演示** | 每次触发红光前调用 `SHQueryUserNotificationState()`；若返回 `QUNS_BUSY`、`QUNS_RUNNING_D3D_FULL_SCREEN` 或 `QUNS_PRESENTATION_MODE`，自动推迟提醒或切换为极微弱提示，避免干扰全屏游戏或会议投屏。 |
| **开机自启与配置存储** | 在同级目录生成轻量 `edgeglow.ini`（使用 Win32 原生 `GetPrivateProfileIntW` / `WritePrivateProfileStringW` 读写），开机自启通过写入注册表 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` 实现。 |

---

## 6. 开源项目工程结构与开发路线图

### 6.1 仓库目录结构（纯正 C/C++17 工程规范）
```text
EdgeGlow/
├── CMakeLists.txt               # MSVC / Ninja 构建脚本
├── third_party/
│   ├── stb_image_resize2.h      # 单头文件图像缩放库
│   └── onnxruntime/             # ONNX Runtime Windows x64 C SDK (头文件与 .lib/.dll)
├── models/
│   └── movenet_lightning.onnx   # 量化轻量级姿态模型 (~2.5MB)
├── src/
│   ├── main.cpp                 # WinMain 入口、全局状态初始化与消息循环
│   ├── camera_mf.cpp / .h       # Media Foundation 摄像头单帧抓拍与占用检测
│   ├── inference.cpp / .h       # ONNX Runtime C API 封装与 17 关键点输出
│   ├── fatigue_fsm.c / .h       # 纯 C 编写的疲劳度状态机与姿态几何判定
│   ├── overlay_win32.cpp / .h   # 多显示器鼠标穿透透明红光渲染与呼吸动画
│   ├── tray_win32.cpp / .h      # 系统托盘图标、右键菜单与开机自启管理
│   └── config.c / .h            # INI 配置文件读写与基准坐姿校准参数
├── docs/
│   ├── PRIVACY_AUDIT.md         # 隐私自证与内存安全审计指南
│   └── ARCHITECTURE.md          # Windows 原生架构说明
├── LICENSE                      # MIT 开源协议
└── README.md                    # 中英文双语项目介绍与 GIF 演示
```

### 6.2 分阶段实施计划（预计 3 周业余时间完成 V1.0）
* **第 1 周：底层视觉通路与透明光晕原型**
  * 完成 `camera_mf.cpp`：实现按周期打开摄像头（默认在岗 5 秒，单会话抓两帧间隔 3 秒）、自适应预热、缩放至 `192x192` 并立即释放设备。
  * 完成 `inference.cpp`：集成 ONNX Runtime C API 加载 MoveNet 模型，打印输出鼻尖、双耳、双肩坐标与置信度。
  * 完成 `overlay_win32.cpp`：跑通单屏全屏鼠标穿透透明窗口，绘制边缘红色呼吸渐变光晕。
* **第 2 周：核心状态机与 Windows 系统深度集成**
  * 完成 `fatigue_fsm.c` 与 `config.c`：实现坐姿基准校准（支持托盘一键“校准当前为标准坐姿”）、前倾/低头判定、离开重置与 INI 参数持久化。
  * 完成 `tray_win32.cpp`：实现托盘右键菜单（立即校准、暂停 1 小时、修改提醒时长、开机自启、退出）、锁屏/休眠监听（`WM_WTSSESSION_CHANGE`）以及多显示器支持。
* **第 3 周：打磨细节、打包与开源发布**
  * 完善暗光降级、摄像头被会议软件占用时的静默避让测试。
  * 配置 GitHub Actions 自动编译 Release 压缩包（内含 `EdgeGlow.exe`、`onnxruntime.dll` 与 `movenet_lightning.onnx`，总大小控制在 10MB 左右）。
  * 录制 15 秒实拍/录屏 GIF 动图（展示低头触发边缘红光 -> 起身离开红光消散），发布至 GitHub 与 V2EX 等开发者社区。

---

## 7. 开源运营与差异化亮点（吸引 Star 核心卖点）
1. **极致硬核的性能指标**：在 README 顶部直接展示 Windows 任务管理器截图——**总体积 ~10MB、常驻内存 < 20MB、CPU 均值 < 0.5%、GPU 闲时 0%**，直接碾压动辄占用几百兆内存的 Electron/WebView 类防久坐软件。
2. **代码级透明隐私审计**：全项目无任何 `winsock2.h` 或 `winhttp.h` 网络库链接；视觉采样与内存销毁逻辑集中在不到 250 行的 `camera_mf.cpp` 中，并调用 `SecureZeroMemory` 覆写图像缓冲区，提供极其硬核的隐私安全感。
3. **极客硬件联动扩展（Named Pipe / CLI Hook）**：预留轻量外部触发接口（当红光亮起或熄灭时，允许通过配置执行指定命令行或向 Windows 命名管道 `\.\pipe\EdgeGlow` 广播状态），方便硬件玩家后续联动桌面智能灯带或机械臂进行物理提醒。

---
*This is for informational purposes only. For medical advice or diagnosis, consult a professional. AI responses may include mistakes.*
