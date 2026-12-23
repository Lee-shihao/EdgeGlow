# EdgeGlow

Windows 原生久坐姿态与疲劳提醒工具：通过本地摄像头与预训练人体关键点模型识别坐姿，结合疲劳状态机，在需要休息时以屏幕边缘柔和红光提示。

- **版本**：1.1.0
- **平台**：Windows 10 / 11（x64）
- **推理**：ONNX Runtime + MoveNet Lightning（本地运行，无需联网、不上传图像）
- **许可**：见 [第三方许可](#依赖与许可)

---

## 目录

- [核心特性](#核心特性)
- [快速开始](#快速开始)
- [工作原理](#工作原理)
- [配置参考](#配置参考)
- [界面与操作](#界面与操作)
- [从源码构建](#从源码构建)
- [测试与质量保障](#测试与质量保障)
- [打包与发布](#打包与发布)
- [项目结构](#项目结构)
- [依赖与许可](#依赖与许可)
- [支持与捐赠](#支持与捐赠)
- [已知限制](#已知限制)
- [相关文档](#相关文档)

---

## 核心特性

- **三层能力解耦**：预训练关键点检测（MoveNet Lightning，17 点）→ 自研姿态几何分析 → 疲劳积分状态机，不训练模型、可解释、易调参。
- **本地隐私优先**：摄像头仅在采样瞬间采集，图像不落盘、不上传；配置与日志保存在用户目录。
- **多显示器边缘红光**：持久化 DIBSection + 预乘 Alpha，支持平滑呼吸动画与纯红诊断模式，并自动规避全屏占用。
- **坐姿校准**：以用户标准坐姿为基准，自适应不同摄像头距离与角度。
- **可观测性**：分级日志（单文件上限 8 MiB，超限自动轮转 `.1`）、实时状态/调试面板、与整体风格统一的 17 关键点骨架预览、诊断包导出。
- **当日工作统计**：按自然日聚合累计工作/休息时长、当前与最长连续在岗时长、提醒次数、不良姿态占比，原子持久化并在状态面板展示。
- **单实例保护**：同一交互桌面会话只允许运行一个实例；重复手动启动会提示并唤起现有实例的状态面板，开机自启重复触发则静默退出。
- **标准 Windows 分发**：单文件安装程序（含「设置 → 应用」标准卸载）与免安装便携版，均免管理员权限。
- **可验证的质量体系**：83 个单元测试覆盖疲劳状态机、采样分级、每日统计、配置、日志与轮转、面积重采样与曝光收敛等核心模块。

---

## 快速开始

### 安装版（推荐）

双击 `dist/EdgeGlow-Setup-1.1.0.exe`，按向导完成安装：

- 默认安装到 `%LOCALAPPDATA%\Programs\EdgeGlow`，无需管理员权限；
- 自动创建开始菜单与桌面快捷方式、注册开机自启动（可取消勾选）；
- 在「设置 → 应用 → 安装的应用」或「控制面板 → 程序和功能」中可正常卸载。

静默安装（自动化部署）：

```powershell
EdgeGlow-Setup-1.1.0.exe /S
EdgeGlow-Setup-1.1.0.exe /S --no-autostart --dir="D:\Apps\EdgeGlow"
```

### 便携版（免安装）

双击 `dist/EdgeGlow-Portable-1.1.0.exe` 即可运行：自动解压到 `%LOCALAPPDATA%\EdgeGlow\Portable` 并启动，不写安装注册表、不创建快捷方式、不设自启动。

> 首次运行需解压约 22 MB 负载；后续同一构建直接复用缓存，负载内容变化时自动刷新（仅覆盖程序文件，保留 `edgeglow.ini`）。连续双击启动时不会重复解压或关闭已运行实例。

### 首次使用建议

1. 在托盘点击「校准标准坐姿」，保持良好坐姿直到提示校准成功；
2. 打开「姿态预览 (关键点/骨架)」确认摄像头画面中的人体与关键点是否准确；
3. 若检测不稳定，可调整摄像头位置或光照后重新校准。

---

## 工作原理

### 数据流水线

```text
摄像头 (Media Foundation)
  → 自适应预热至 AE/AWB 收敛（亮度/色度稳定，有界上限）
  → 面积平均 letterbox 缩放至 192×192 RGB24（抗混叠）
  → MoveNet Lightning ONNX (ONNX Runtime)
  → 17 个关键点 [y, x, score]
  → 映射回原始画面归一化坐标
  → 姿态可信度闸门 → 几何特征提取
  → 疲劳状态机（时间积分 + 暂停/锁屏/恢复协调）
  → 屏幕边缘红光 Overlay
```

### 模型契约（实测）

| 项 | 规格 |
|---|---|
| 模型 | `models/movenet_lightning.onnx`（MoveNet Lightning） |
| 输入 | `input`：`INT32 [1,192,192,3]`（NHWC，像素值 0–255） |
| 输出 | `output_0`：`FLOAT [1,1,17,3]`（`[y, x, score]`，坐标归一化） |
| 推理耗时 | 约 15–32 ms / 帧（本地 CPU） |

推理层按模型元数据自适应 `UINT8 / INT32 / FLOAT` 的 NHWC 输入以及 `FLOAT` 的 NCHW 输入，加载时校验输入输出类型与形状，不匹配则明确报错并清理资源。

### 三层能力

1. **关键点检测**：直接使用预训练模型，不设计网络、不训练。
2. **姿态分析**：从鼻尖、双耳、双肩、双腕等上半身 7 点计算肩宽、颈距、中心点等几何量，结合个人校准基准判定前倾、低头、伸懒腰与长时间静止；可信度闸门仅用这 7 点置信度与几何合理性，不受被桌面遮挡的下半身干扰。
3. **疲劳评估**：以时间积分状态机累计疲劳度（内置固定 50 分钟连续工作达到 100% 阈值；不良姿态或僵硬按 1.5× 加速；伸懒腰减免 15 分），达到阈值触发红光；采样分级将「确认无人」（非近全黑、无可靠人体且上半身 7 点置信度 < 0.20 接近底噪）与「低置信/近全黑/几何不可信」分离——后者按基础速率纯计时、不衰减不加速，避免低置信误判离开；确认离开/锁屏时按内置 10 分钟恢复节律衰减。

### 采样与疲劳参数的设计依据

工效学建议连续坐姿工作 30–60 分钟应休息，静态坐姿负荷在数十分钟内积累；RSI 预防软件（如 Workrave）也长期采用默认 10 分钟休息 / 50 分钟工作的节律。因此将 **50 分钟工作 / 10 分钟有效休息** 的 50/10 节律内置为固定协议值（不开放 ini 覆盖，避免误配置破坏提醒可靠性）：

- 采样周期默认 8 秒：摄像头为脉冲抓拍，占空比低（隐私与功耗友好），且 8 秒 × 38 帧 ≈ 5 分钟恰对应「长时间静止」判定窗口；疲劳积分按 `dt` 时间加权，精度与采样率无关。
- 恢复速率与工作速率为 5:1：离开约 5 分钟恢复一半疲劳，约 10 分钟清零。
- 调试姿态识别时可临时将采样周期设为 1–2 秒（日志会提示该值仅用于调试）。

---

## 配置参考

配置文件优先读取可执行文件同级 `edgeglow.ini`，写入失败时回退到 `%LOCALAPPDATA%\EdgeGlow\edgeglow.ini`。采样、日志与叠加层参数可手工编辑 ini；连续工作/休息节律为内置固定协议值（50 分钟工作 / 10 分钟休息，工作/恢复速率 5:1），不通过配置覆盖，旧版 ini 中的 `WorkDurationSec` / `RestDurationSec` 会被忽略。

`[General]`

| 键 | 默认值 | 范围 | 说明 |
|---|---|---|---|
| `SampleIntervalSec` | `8` | 1–300 | 摄像头采样周期（秒） |
| `LogLevel` | `2` | 0–4 | 0 TRACE / 1 DEBUG / 2 INFO / 3 WARN / 4 ERROR |

`[Overlay]`

| 键 | 默认值 | 说明 |
|---|---|---|
| `GlowColorRGB` | `15412525` | `0x00RRGGBB`，默认 `0xEB2D2D` |
| `MinWidthPx` | `20` | 光晕初始宽度 |
| `MaxWidthPx` | `48` | 光晕最大宽度 |
| `MaxAlpha` | `210` | 呼吸峰值透明度（0–255，谷值不低于峰值的 1/2 且至少 70） |

`[Calibration]`（由「校准标准坐姿」自动写入）

| 键 | 说明 |
|---|---|
| `HasBaseline` | 是否已有基准（0/1） |
| `BaseShoulderWidth` | 校准肩宽 |
| `BaseNeckDy` | 校准鼻尖到肩线垂直距离 |

示例：

```ini
[General]
SampleIntervalSec=8
LogLevel=2

[Overlay]
GlowColorRGB=15412525
MinWidthPx=20
MaxWidthPx=48
MaxAlpha=210
```

当日工作统计保存在 `%LOCALAPPDATA%\EdgeGlow\work-stats.bin`（原子写 + CRC32 校验，跨天自动归档清零）：

- 累计工作时长、累计休息时长、当前连续在岗、当日最长连续在岗、提醒次数、不良姿态占比；
- 按 `dt` 时间加权，与采样率无关；低置信/暗光计入在岗但按基础速率计时，仅「确认无人」计入休息。

运行状态会保存到 `%LOCALAPPDATA%\EdgeGlow\fatigue-state.bin`：

- 保存当前疲劳分数和保存时间；
- 正常退出、重启、崩溃恢复时按离开休息常数衰减；
- 手动重置时立即保存为零；
- 姿态窗口、关键点和摄像头画面不落盘；
- 状态文件损坏、时间异常或格式不兼容时自动忽略并从零开始，不影响应用运行。

---

## 界面与操作

- **托盘图标**：双击左键打开状态面板；右键弹出与面板同风格的深色菜单，提供状态摘要、打开状态面板、暂停/恢复提醒（30 分钟）、校准标准坐姿、重置疲劳值、开机自动启动、支持捐赠和退出。
- **状态面板**：深色卡片式界面，实时显示疲劳度与内置 50/10 节律、姿态、下次采样、摄像头与推理状态、运行诊断、最近日志；快捷操作提供姿态校准、测试红光、重置疲劳、暂停提醒，底部提供纯红测试、导出诊断、打开日志、姿态预览、日志级别、支持捐赠、GitHub Star 和反馈 Bug入口。
- **姿态预览**：深色卡片式无边框窗口，实时绘制摄像头画面与 17 个关键点、COCO-17 骨架，按置信度着色，并显示置信度、亮度、推理耗时、肩宽/颈距与在位/可用/前倾/低头/僵硬判定；由状态面板「姿态预览」或 `--preview` 打开。
- **键盘**：`--preview` 启动参数可在启动时直接打开姿态预览。

日志位置：`%LOCALAPPDATA%\EdgeGlow\logs\edgeglow-YYYYMMDD.log`。诊断包导出到 `%LOCALAPPDATA%\EdgeGlow\diagnostics\`。

---

## 从源码构建

### 前置条件

- CMake ≥ 3.20
- C11 / C++17 编译器（MSVC 或 MinGW-w64）
- 真实推理模式需要 `third_party/onnxruntime/` 下的 ONNX Runtime 1.18.0 头文件与导入库（已随仓库提供），以及 `models/movenet_lightning.onnx`
- 打包目标 `edgeglow-package` 需要 Python 3 与 MinGW 工具链（`g++`、`windres`）

### CMake 选项

| 选项 | 默认 | 说明 |
|---|---|---|
| `ENABLE_ONNX_MOCK` | `OFF` | 以模拟关键点构建（仅供开发验证，不可用于发布） |
| `EDGEGLOW_BUILD_TESTS` | `ON` | 构建 `EdgeGlowTests` 单元测试目标 |
| `EDGEGLOW_ENABLE_COVERAGE` | `OFF` | 为单元测试启用 gcov 覆盖率插桩（非 MSVC） |

### 构建命令（MSVC，推荐用于正式发布）

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DENABLE_ONNX_MOCK=OFF
cmake --build build --config Release
```

产物：`build/bin/Release/EdgeGlow.exe`，以及 `build/tests/Release/EdgeGlowTests.exe`。

### 构建命令（MinGW-w64，本地验证）

```powershell
$mingw = "<mingw-w64>\bin"
cmake -S . -B build-real -G "MinGW Makefiles" `
  "-DCMAKE_MAKE_PROGRAM=$mingw/mingw32-make.exe" `
  "-DCMAKE_C_COMPILER=$mingw/gcc.exe" `
  "-DCMAKE_CXX_COMPILER=$mingw/g++.exe" `
  "-DCMAKE_RC_COMPILER=$mingw/windres.exe" `
  -DENABLE_ONNX_MOCK=OFF
cmake --build build-real
```

开发阶段可追加 `-DENABLE_ONNX_MOCK=ON` 以跳过真实模型推理。

---

## 测试与质量保障

自研轻量 C++17 测试框架位于 `tests/`，覆盖疲劳状态机、视频格式转换、Overlay 数学、配置、日志、诊断文本等核心模块。

```powershell
# 运行单元测试
.\build\tests\EdgeGlowTests.exe

# 覆盖率：使用 -DEDGEGLOW_ENABLE_COVERAGE=ON 构建测试后
python tools/coverage.py --build-dir build-cov --gcov "<mingw-w64>\bin\gcov.exe"

# 变异测试：隔离复制仓库、逐个变异、增量重建并执行全部测试
python tools/mutation_test.py --cmake "<cmake.exe>" --mingw-bin "<mingw-w64>\bin"
```

当前质量指标：

| 指标 | 结果 |
|---|---|
| 单元测试 | 67 / 67 通过（真实与 Mock 两种构建） |
| 行覆盖率（核心 6 模块） | 99.59%（728 / 731） |
| 功能分支覆盖率 | 95.58%（454 / 475） |
| 变异得分（等价排除后） | 100.00%（121 / 121 非等价变异体被杀死） |
| 原始变异得分（等价计为存活） | 83.45% |
| 编译告警 | 0 |

分支覆盖率统计剔除编译器为 C++ 调用生成的异常清理边 `(throw)`；变异测试显式标注等价/不可达变异体并给出理由，循环边界变异因需内存检测工具而排除。

---

## 打包与发布

```powershell
cmake --build build-real --target edgeglow-package
```

或直接运行：

```powershell
python tools/package.py --bin-dir build-real/bin --mingw-bin "<mingw-w64>\bin"
```

在 `dist/` 生成两个自包含单文件程序：

| 文件 | 用途 |
|---|---|
| `EdgeGlow-Setup-1.1.0.exe` | 标准安装程序，含深色向导、ARP 卸载注册与独立 `Uninstall.exe` |
| `EdgeGlow-Portable-1.1.0.exe` | 免安装便携版，点击即解压运行 |

载荷仅包含经动态依赖核实的最小运行集：`EdgeGlow.exe`、`onnxruntime.dll`、4 个 MSVC CRT DLL、`models/movenet_lightning.onnx` 与第三方许可证；Windows 自带 UCRT 不重复打包。

### GitHub 自动发布

仓库包含 `.github/workflows/release.yml`。推送形如 `v1.1.0` 的版本标签时，GitHub Actions 会在 Windows 环境中编译、运行测试、生成安装版与便携版，并创建 GitHub Release 自动附加这两个 EXE：

```powershell
git add .
git commit -m "Release v1.1.0"
git tag v1.1.0
git push origin main
git push origin v1.1.0
```

工作流会核对标签中的版本与 `src/version.h` 中的 `1.1.0` 是否一致；版本不一致时不会发布。

安装程序静默参数：`/S`（静默）、`--dir=<路径>`、`--no-desktop`、`--no-autostart`；卸载程序支持 `--uninstall /S`（亦由「设置 → 应用」调用）。

---

## 项目结构

```text
EdgeGlow/
├── CMakeLists.txt            # 构建、测试与打包目标
├── src/                      # 主程序
│   ├── main.cpp              # 入口、Worker 线程、状态协调
│   ├── camera_mf.cpp/.h      # Media Foundation 采集与格式回退
│   ├── inference.cpp/.h      # ONNX Runtime 推理与元数据校验
│   ├── video_convert.cpp/.h  # RGB24/RGB32/YUY2/NV12 转换
│   ├── fatigue_fsm.c/.h      # 姿态几何、采样分级与疲劳状态机
│   ├── work_stats.c/.h       # 当日工作统计与持久化
│   ├── overlay_*.cpp/.h      # 多显示器边缘红光与数学
│   ├── status_window.cpp/.h  # 状态/调试面板
│   ├── preview_window.cpp/.h # 17 关键点骨架预览
│   ├── tray_win32.cpp/.h     # 托盘、系统事件、开机自启动
│   ├── tray_menu.cpp/.h      # 深色自绘托盘菜单
│   ├── config.c/.h           # 配置持久化
│   ├── diagnostics.cpp/.h    # 诊断文本
│   ├── logger/               # 分级日志与最近日志缓存
│   ├── shared_state.h        # 共享状态与遥测
│   ├── version.h             # 统一版本号
│   └── resource.rc/.h        # 图标与 PE VERSIONINFO
├── installer/                # 原生 Win32 安装/卸载/便携程序
├── tests/                    # 单元测试框架与用例
├── tools/                    # 覆盖率、变异测试、打包、模型探针脚本
├── assets/                   # 品牌图标（ICO/SVG）
├── models/                   # MoveNet Lightning ONNX 模型
├── third_party/              # ONNX Runtime SDK 与许可证
├── docs/                     # 详细设计与项目计划文档
└── dist/                     # 发布产物（.gitignore 忽略）
```

---

## 依赖与许可

EdgeGlow 本体采用 [MIT License](LICENSE)，允许免费使用、修改、分发和私用。捐赠完全自愿，不影响任何功能。

| 组件 | 用途 | 许可 |
|---|---|---|
| ONNX Runtime 1.18.0 | 模型推理运行时 | MIT，见 `third_party/onnxruntime/licenses/ONNX_RUNTIME_LICENSE.txt` |
| MoveNet Lightning（Xenova 转换版） | 17 点人体姿态检测 | 商业发布前需核查原始模型与权重许可 |
| Windows SDK（MF / GDI+ / Shell / COM） | 系统 API | 微软 Windows 平台许可 |

项目使用 Windows 自带系统库与上述第三方组件，未引入其他外部运行时框架。

---

## 支持与捐赠

EdgeGlow 的核心功能永久免费，不需要捐赠即可使用。状态面板底部和托盘右键菜单均提供「支持捐赠」入口。窗口采用与状态面板一致的深色无边框 UI 风格，直接展示微信捐赠二维码，不再调用系统图片查看工具。

<p align="center">
  <img src="assets/wechat-donate.jpg" alt="微信捐赠二维码" width="280">
</p>

捐赠不会解锁任何付费功能，也不会收集捐赠者的账号或支付信息。

---

## 已知限制

- **MSVC 与打包目标**：本机验证基于 MinGW-w64；`edgeglow-package` 目标依赖 MinGW 的 `g++` 与 `windres`，在纯 MSVC 环境下需相应调整打包脚本。
- **全屏抑制时机**：为避免 Overlay 自身触发全屏占用检测，全屏判定只在提醒即将显示前执行；若红光已显示期间再进入全屏应用，需等下一轮状态变化才重新抑制。
- **模型许可**：MoveNet 权重来自第三方转换版本，商业发布前应完成许可核查。
- **检测质量依赖环境**：低光照、侧脸、遮挡会拉低关键点置信度，此时可信度闸门会将姿态降级为纯计时，避免误判；建议在真实办公场景中校准与验证。

---

## 相关文档

- [详细设计](docs/EdgeGlow_Detailed_Design.md)
- [Windows 原生项目计划](docs/EdgeGlow_Windows_Native_Project_Plan.md)
