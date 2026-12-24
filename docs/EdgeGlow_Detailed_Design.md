# 详细设计说明书：EdgeGlow —— Windows 原生视觉感知屏幕边缘光防久坐系统

> 本文保留历史设计背景。v1.2.1 的观测、校准、采样与时间结算以 [v1.2.1 实现说明](EdgeGlow_v1.2.1_changes.md) 和当前代码为准；下文的双帧、二值在位及旧模型类型描述不再适用。

**文档版本**：V1.0  
**目标平台**：Windows 10 / Windows 11 (x64)  
**核心技术栈**：C11 / C++17、Win32 API、Windows Media Foundation、GDI+、ONNX Runtime C API  

---

## 1. 总体架构与模块划分

整个系统编译为单一可执行文件 `EdgeGlow.exe`，外部仅依赖 `onnxruntime.dll` 与 `movenet_lightning.onnx` 量化模型文件。内部严格遵循**控制面（UI / 系统事件）与数据面（采集 / 推理 / 状态机）分离**的设计原则，采用单进程双线程架构：

```text
+-----------------------------------------------------------------------------------+
|                            EdgeGlow.exe (单进程双线程架构)                         |
|                                                                                   |
|  [数据面：后台采集与推理线程 Worker Thread]        [控制面：主线程 Main UI Thread]    |
|  +---------------------------------------+      +------------------------------+  |
|  | 1. 调度器 (WaitableTimer, 8s 周期)     |      | 1. Win32 消息循环 (GetMessage)|  |
|  |    └─ 检查暂停/锁屏/全屏/会议占用标志   |      | 2. 系统托盘 (Shell_NotifyIcon)|  |
|  | 2. 采集器 (Media Foundation)           |      |    └─ 校准/暂停/配置/退出菜单  |  |
|  |    └─ 按需打开 -> 抓1帧 -> 立即释放    |      | 3. 系统事件监听               |  |
|  | 3. 预处理器 (RGB24 + 面积平均缩放)     |      |    ├─ WM_WTSSESSION_CHANGE   |  |
|  |    └─ 复用静态内存池 (192x192x3)      |      |    ├─ WM_POWERBROADCAST      |  |
|  | 4. 推理引擎 (ONNX Runtime C API)      |      |    └─ WM_DISPLAYCHANGE       |  |
|  |    └─ 输出 17 关键点 [y, x, score]     |      | 4. 多屏透明光晕渲染器         |  |
|  | 5. 安全擦除 (SecureZeroMemory)         |      |    ├─ Layered Window (鼠标穿透)|  |
|  | 6. 疲劳状态机 (Fatigue FSM)            |=====>|    └─ GDI+ 渐变边缘光晕绘制   |  |
|  +---------------------------------------+ 原子状态 +------------------------------+  |
|                                            (SharedState)                          |
+-----------------------------------------------------------------------------------+
```

### 1.1 仓库目录结构规范
```text
EdgeGlow/
├── CMakeLists.txt               # MSVC / Ninja 构建脚本
├── third_party/
│   ├── stb_image_resize2.h      # 单头文件图像缩放库
│   └── onnxruntime/             # ONNX Runtime Windows x64 C SDK (include / lib / dll)
├── models/
│   └── movenet_lightning.onnx   # MoveNet SinglePose Lightning INT8 模型 (~2.5MB)
├── src/
│   ├── main.cpp                 # WinMain 入口、全局状态初始化与主消息循环
│   ├── shared_state.h           # 跨线程原子状态结构体与常量定义
│   ├── camera_mf.cpp / .h       # Media Foundation 摄像头单帧抓拍与占用检测
│   ├── inference.cpp / .h       # ONNX Runtime C API 封装与 17 关键点输出
│   ├── fatigue_fsm.c / .h       # 纯 C 编写的疲劳度状态机与姿态几何判定
│   ├── overlay_win32.cpp / .h   # 多显示器鼠标穿透透明红光渲染与呼吸动画
│   ├── tray_win32.cpp / .h      # 系统托盘图标、右键菜单与开机自启管理
│   └── config.c / .h            # INI 配置文件读写与基准坐姿校准参数
├── docs/
│   ├── PRIVACY_AUDIT.md         # 隐私自证与内存安全审计指南
│   └── DETAILED_DESIGN.md       # 本详细设计文档
├── LICENSE                      # MIT 开源协议
└── README.md                    # 中英文双语项目介绍与 GIF 演示
```

---

## 2. 核心数据结构与跨线程同步设计

为了避免复杂的锁竞争与死锁风险，主线程（UI Thread）与后台工作线程（Worker Thread）之间通过一块**全局共享状态结构体 `SharedState`** 进行通信，高频状态字段采用 `std::atomic` 实现无锁读取，低频校准参数采用 Win32 轻量级读写锁 `SRWLOCK` 保护。

```cpp
// src/shared_state.h
#pragma once
#include <windows.h>
#include <atomic>
#include <stdint.h>

enum class AppState : uint8_t {
    NORMAL_WORK = 0,    // 正常在位工作
    SLOUCHING,          // 检测到低头/前倾/僵硬
    AWAY_RESTING,       // 离开座位恢复中
    PAUSED_MANUAL,      // 用户手动暂停
    PAUSED_MEETING,     // 摄像头被会议软件占用，静默挂起
    PAUSED_SYSTEM       // 锁屏 / 休眠 / 全屏独占挂起
};

struct PoseMetrics {
    float shoulder_width_px;   // 双肩像素间距（衡量前倾距离）
    float nose_to_shoulder_dy; // 鼻尖到双肩中点的垂直距离（衡量低头程度）
    float center_x;            // 人体中心 X 坐标（衡量静止僵硬程度）
    float center_y;            // 人体中心 Y 坐标
    float avg_confidence;      // 关键点平均置信度
};

struct SharedState {
    std::atomic<AppState> current_state{AppState::NORMAL_WORK};
    std::atomic<float>    fatigue_score{0.0f};      // 0.0 ~ 100.0 (超过100继续累加用于增强光晕)
    std::atomic<bool>     calibrate_request{false}; // UI线程置位，Worker线程执行基准坐姿校准
    std::atomic<bool>     reset_request{false};     // UI线程置位，手动清零疲劳值
    std::atomic<bool>     test_glow_active{false};  // UI线程预览3秒红光标志
    std::atomic<bool>     is_running{true};         // 进程退出标志

    // 校准基准值（受 SRWLOCK 保护）
    SRWLOCK               calib_lock = SRWLOCK_INIT;
    PoseMetrics           baseline_pose{0};
    bool                  has_baseline = false;
};
```

---

## 3. 五大核心模块详细技术设计

### 3.1 摄像头单会话双帧抓拍与防冲突模块 (`camera_mf.cpp`)

笔记本摄像头长期开启会导致硬件指示灯常亮，持续视频流也会增加功耗；同时每次冷启动存在 0.5~0.9 秒的首帧延迟。本模块采用**“按需打开 + 单次会话抓两帧”**策略：

* 默认在岗采样周期 `5 秒`（`SampleIntervalSec`，可在 `edgeglow.ini` 调整）。
* 每个周期只打开一次摄像头：打开 → 自适应预热 → 抓第 1 帧 → **保持会话 3000ms**（不关闭、不重开）→ 抓第 2 帧 → 关闭设备。两帧作为“连续两次证据”直接交给状态机确认，无需两次重新打开设备。
* 自适应降频：已确认离位时周期降为 `30 秒`；在位但连续 5 分钟无键盘/鼠标输入时降为 `15 秒`；用户暂停/锁屏/系统挂起/会议占用时不采样。

1. **设备枚举与初始化**：
   * 在 Worker Thread 启动时调用 `MFStartup(MF_VERSION)` 初始化 Media Foundation。
   * 每次采样周期到达时，调用 `MFCreateAttributes` 设置 `MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID`，通过 `MFEnumDeviceSources` 获取默认视频采集设备并实例化 `IMFSourceReader`。
2. **视频会议独占避让机制**：
   * 若在 `ActivateObject` 或首次 `ReadSample` 时返回 `E_ACCESSDENIED` 或 `MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED`，说明腾讯会议、Zoom、Teams 或 OBS 正在独占摄像头。
   * 此时立即释放 COM 接口，将 `current_state` 置为 `AppState::PAUSED_MEETING` 并结束本次采样周期（维持当前工作负荷不变），**绝不弹出错误提示打断会议**。
3. **自适应预热与快速释放**：
   * 摄像头刚通电时处于 AE/AWB 调整期，画面可能偏暗或过曝。
   * 循环调用同步 `ReadSample` 读取帧并计算 16×16 网格亮度/色彩签名，直到连续 2 帧稳定（Δluma ≤ 2、ΔRGB ≤ 2.5）才认为收敛；过曝帧（平均亮度 ≥ 235）不视为收敛，继续等待；预热计时从首帧到达起算，有界上限 `1200ms`。
   * 第 2 帧在保持会话 `hold_ms` 后读取，并按 Media Foundation 样本时间戳丢弃保持期间缓存的旧帧。采样完成后立即 `SafeRelease` 销毁 `IMFSourceReader` 与 `IMFMediaSource` 并 `Shutdown`，摄像头指示灯随即熄灭。
4. **隐私与内存零残留**：
   * 抓拍到的原始图像经转换后缩放至 192×192，随后立即调用 `SecureZeroMemory` 彻底覆写清零原始帧与输出帧，确保内存转储中亦无图像残留。

---

### 3.2 图像预处理与本地 AI 推理模块 (`inference.cpp`)

1. **格式转换与静态缓冲缩放**：
   * 创建 `IMFSourceReader` 时，通过 `IMFMediaType` 请求输出 `MFVideoFormat_RGB24`（Media Foundation 底层会自动利用硬件/SIMD 完成 YUY2/NV12 到 RGB24 的色彩空间转换）。
   * 冷启动后按 16×16 网格采样帧签名（亮度与 RGB 均值），等待 AE/AWB 收敛（连续稳定）或达到有界上限，避免固定跳帧抓到未收敛画面。
   * 使用 `stb_image_resize2.h` 的 `stbir_resize_uint8_area`（可分离面积平均 / 缩小无混叠）将 RGB24 等比例缩放至 `192 x 192 x 3` letterbox 缓冲区。
2. **画面质量处理**：
   * 在缩放后的 `192 x 192` 图像的有效区域上计算平均亮度。
   * 平均亮度低于 10（近全黑/遮挡）或高于 235（AE 过曝瞬态）时，该帧按“中间区间”处理：保持原状态、不积分也不恢复，避免画面异常被误判为离席。
   * 在位判定由头肩联合评分 + 几何合理性门控完成（见 3.3），连续两帧同类证据才确认状态切换。

3. **ONNX Runtime C API 推理配置**：
   * 模型选用 **MoveNet SinglePose Lightning (INT8 量化版，约 2.5MB)**。
   * 输入张量形状：`[1, 192, 192, 3]`，数据类型为 `ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8`（直接喂入原始像素值，省去浮点归一化计算）。
   * 输出张量形状：`[1, 1, 17, 3]`，包含 17 个 COCO 关键点的归一化坐标 `[y, x, score]`。
   * 初始化 `OrtSessionOptions` 时显式限制计算线程数：`SetIntraOpNumThreads(options, 1)`，防止单次推理瞬间抢占多核 CPU 资源影响前台代码编译或游戏帧率。

---

### 3.3 疲劳度有限状态机与几何判定算法 (`fatigue_fsm.c`)

系统仅提取与桌面办公姿态强相关的 **7 个上半身关键点**：`0:鼻尖(Nose)`、`3:左耳(LEar)`、`4:右耳(REar)`、`5:左肩(LShoulder)`、`6:右肩(RShoulder)`、`9:左手腕(LWrist)`、`10:右手腕(RWrist)`。

#### 1. 在位判定（Presence）
仅使用 MoveNet 的 5 个头肩关键点（鼻尖 0、左耳 3、右耳 4、左肩 5、右肩 6），不使用手腕，也不使用 7 点平均置信度：

* 头部置信度 $H = \max(N, EL, ER)$；肩部置信度 $S = 0.6\max(SL, SR) + 0.4\min(SL, SR)$；综合评分 $P = 0.45H + 0.55S$。
* 双阈值：$P \ge 0.38$ 为在位证据；$P \le 0.15$ 为不在位证据；中间区间为空证据（保持原状态）。
* 几何合理性门控（排除背景误识别）：头肩 5 点中至少 2 点置信度 $> 0.35$；双肩有效时肩宽 $W \in [0.10, 0.95]$；有效点离散度（到质心平均距离）$\ge 0.04$。几何不合理时不构成在位证据。
* 状态确认：连续 2 次同类证据确认在/不在位（由单次会话抓拍的两帧提供）；中间区间清零切换计数、保持原状态；摄像头或推理异常时保持原状态，不判定离席。
* 状态只有 PRESENT / ABSENT 两种，不存在 UNKNOWN。

#### 2. 姿态几何特征与不良姿态判定
* **肩宽距离（前倾指标）**：$W_{shoulder} = \sqrt{(x_5 - x_6)^2 + (y_5 - y_6)^2}$
* **头肩垂距（低头指标）**：$D_{neck} = (y_5 + y_6)/2 - y_0$（图像坐标系 y 轴向下；低头伏案时 $D_{neck}$ 显著减小）
* 用户通过“校准标准坐姿”记录基准 $(W_{base}, D_{base})$ 后启用相对判定（未校准时使用内置经验比例阈值）：
  * **前倾靠近屏幕**：$W_{shoulder} > 1.15 W_{base}$
  * **低头压迫颈椎**：$D_{neck} < 0.78 D_{base}$
  * **长时间僵硬静止**：38 帧环形缓冲区中人体中心坐标标准差 $\sigma < 0.008$

#### 3. 工作负荷积分与状态转移规则
基础工作负荷只由在位状态驱动，与姿态可用性无关；姿态结果仅决定 `NORMAL_WORK` / `SLOUCHING` 与独立的姿态附加负荷。内置节律 $T_{work} = 3000$ 秒（50 分钟）、$T_{rest} = 600$ 秒（10 分钟），基础速率 $V_{base} = 100.0 / 3000.0 \approx 0.03333/\text{s}$；提醒阈值 100、解除阈值 60（带迟滞）。

| 当前判定状态 | 触发条件 | 基础负荷变化 (`work_load`) | 说明 |
| :--- | :--- | :--- | :--- |
| **NORMAL_WORK** | 确认在位且姿态正常 | `work_load += V_base * dt` | 达到 `100.0` 触发边缘红光提醒，降到 `60.0` 以下解除 |
| **SLOUCHING** | 确认在位且前倾/低头/静态任一成立 | `work_load += V_base * dt` | 基础速率不变；姿态附加负荷单独累计 |
| **AWAY_RESTING** | 连续 2 次不在位证据确认离位 | `work_load -= (100.0 / 600.0) * dt` | 累计离席满 600 秒恢复到 0；确认返回后清空恢复进度 |

已移除旧的“伸懒腰奖励扣减”机制。

---

### 3.4 多显示器鼠标穿透边缘红光渲染 (`overlay_win32.cpp`)

为确保提醒足够醒目但完全不打断用户的鼠标操作与视野中央工作区，渲染层采用 Win32 分层窗口（Layered Window）与 GDI+ 离线内存位图合成：

1. **窗口样式与穿透属性**：
   ```cpp
   DWORD ex_style = WS_EX_LAYERED      // 支持 Per-Pixel Alpha 透明通道
                  | WS_EX_TRANSPARENT  // 鼠标点击、滚轮、拖拽事件 100% 穿透至底层窗口
                  | WS_EX_TOPMOST      // 置顶显示（覆盖普通办公软件）
                  | WS_EX_TOOLWINDOW   // 不在任务栏与 Alt+Tab 窗口列表中显示
                  | WS_EX_NOACTIVATE;  // 永不抢占当前活动窗口的键盘焦点
   ```
2. **渐进式边缘光晕绘制**：
   * 为每个显示器创建一块与显示器物理分辨率一致的 32 位 ARGB `DIBSection` 内存画布。
   * 光晕宽度 $B$ 随超时程度动态扩张：$B = 	ext{clamp}(16 + (	ext{score} - 100) 	imes 0.6, 16, 42)$ 像素。
   * 使用 GDI+ `LinearGradientBrush` 仅在屏幕**上、下、左、右四条边缘带**绘制从边缘红色 `ARGB(alpha, 235, 45, 45)` 向内侧完全透明 `ARGB(0, 235, 45, 45)` 衰减的渐变带，屏幕中央区域像素保持严格 `0x00000000`（完全透明）。
3. **呼吸动画与零闲时开销**：
   * 当 `fatigue_score < 100.0f` 且未开启测试预览时，所有光晕窗口保持 `SW_HIDE` 隐藏状态，主线程阻塞在 `GetMessage`，**GPU 与渲染 CPU 占用严格为 0%**。
   * 当 `fatigue_score >= 100.0f` 时，调用 `ShowWindow(hwnd, SW_SHOWNOACTIVATE)` 显示窗口，并启动 `SetTimer(hwnd, TIMER_ANIM, 33, NULL)`（约 30fps）按正弦波计算呼吸透明度：
     $$lpha(t) = lpha_{min} + (lpha_{max} - lpha_{min}) \cdot rac{1 + \sin(2\pi f t)}{2}$$
     （默认 $lpha_{min} = 105, lpha_{max} = 210$，谷值不低于峰值的 1/2 且至少 70，呼吸频率 $f = 0.4	ext{Hz}$），通过 `UpdateLayeredWindow` 提交给桌面窗口管理器（DWM）无闪烁合成。
4. **多显示器热插拔支持**：
   * 初始化及收到 `WM_DISPLAYCHANGE` 消息时，调用 `EnumDisplayMonitors` 遍历所有活跃显示器的虚拟桌面坐标矩形（`MONITORINFO::rcMonitor`），动态创建或销毁对应显示器的覆盖窗口。

---

### 3.5 系统事件监听与托盘交互 (`tray_win32.cpp`)

1. **系统级挂起与免打扰监听**：
   * **锁屏监听**：调用 `WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION)` 监听 `WM_WTSSESSION_CHANGE`。收到 `WTS_SESSION_LOCK`（用户按 `Win+L` 离开）时立即记录时间戳并挂起采集；收到 `WTS_SESSION_UNLOCK` 时，若锁屏时长达到内置休息时长（10 分钟）则直接重置 `fatigue_score = 0.0f`。
   * **休眠/睡眠监听**：监听 `WM_POWERBROADCAST` 中的 `PBT_APMSUSPEND` 与 `PBT_APMRESUMEAUTOMATIC`，休眠期间冻结状态机，唤醒后按实际休眠时长结算恢复。
   * **全屏独占免打扰**：每次准备显示红光前调用 `SHQueryUserNotificationState(&state)`，若返回 `QUNS_RUNNING_D3D_FULL_SCREEN`（全屏游戏）或 `QUNS_PRESENTATION_MODE`（PPT 全屏放映），自动推迟视觉提醒至退出全屏后触发。
2. **系统托盘右键菜单设计（`tray_menu.cpp` 深色自绘弹窗）**：
   * 视觉与状态面板统一：深色渐变背景、圆角描边、悬停高亮、状态徽标；支持键盘方向键/回车/Esc、点击外部关闭、多显示器工作区自动定位；自绘失败时回退原生菜单。
   * **状态摘要（不可点击）**：标题、疲劳度与姿态/暂停摘要、运行状态徽标。
   * **打开状态面板**：显示完整面板（双击托盘图标等效）。
   * **暂停提醒 / 恢复提醒**：单行切换，暂停固定 30 分钟并显示剩余时间。
   * **校准标准坐姿**：点击后 2 秒采集当前坐姿作为基准 $W_{base}, D_{base}$ 并写入配置文件。
   * **重置当前疲劳值**：手动清零 `fatigue_score`。
   * **开机自动启动**：勾选切换，读写注册表 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`。
   * **退出**：安全置位 `is_running = false`，等待 Worker Thread 退出并清理资源后结束进程。
   * 调试/诊断类入口（姿态预览、测试红光与纯红边框、导出诊断包、打开日志目录、日志级别）统一收敛到状态面板；支持捐赠同时出现在状态面板和托盘右键菜单中，并使用统一的深色无边框窗口展示二维码。

---

## 4. 配置文件与构建集成规范

### 4.1 轻量 INI 配置规范 (`edgeglow.ini`)
使用 Win32 原生 `GetPrivateProfileIntW` / `WritePrivateProfileStringW` 读写同级目录下的 `edgeglow.ini`，零 JSON/YAML 解析库依赖：

```ini
[General]
SampleIntervalSec=5         ; 摄像头间歇采样周期（默认 5 秒，离位/空闲自动降频）
LogLevel=2                  ; 0 TRACE ~ 4 ERROR

[Overlay]
GlowColorRGB=15412525       ; 边缘光晕颜色 (0x00EB2D2D 柔和红)
MinWidthPx=20               ; 初始光晕宽度（像素）
MaxWidthPx=48               ; 最大光晕宽度（像素）
MaxAlpha=210                ; 呼吸峰值透明度 (0~255)

[Calibration]
HasBaseline=0
BaseShoulderWidth=0.0
BaseNeckDy=0.0
```

> 连续工作/休息节律为内置固定协议值：`EG_WORK_DURATION_SEC = 3000`（50 分钟）、`EG_REST_DURATION_SEC = 600`（10 分钟），不读取 ini 覆盖。

### 4.2 构建与链接配置 (`CMakeLists.txt`)
* **编译器与运行时**：采用 MSVC（Visual Studio 2022）或 Clang-CL，开启 `/O2 /MT`（多线程静态链接 C/C++ 运行库），确保最终用户无需安装 VC++ Redistributable 即可运行。
* **系统链接库**：`mf.lib`、`mfplat.lib`、`mfreadwrite.lib`、`mfuuid.lib`、`gdiplus.lib`、`wtsapi32.lib`、`shell32.lib`、`user32.lib`、`gdi32.lib`。
* **第三方依赖**：`third_party/onnxruntime/`（官方 Windows x64 C SDK）与单头文件 `third_party/stb_image_resize2.h`。
