# EdgeGlow 1.3.2：边缘提醒渲染重构与波次提醒

## 目标与判断

- 边缘提醒不应遮挡任务栏，也不应抢在系统通知、菜单等其他顶层弹窗之上；覆盖层应只在桌面工作区内渲染，并位于任务栏下方。
- 旧版每分钟固定 16 秒的低强度提示过于微弱且机械重复，容易被忽略；改为「少而强、逐波升级」的单一默认提醒策略。
- 只保留一种默认提醒方式：不提供静态/动态切换，也不在提醒触发时弹托盘气泡。

## 实现

- **渲染重构（`src/overlay_win32.cpp/.h`、`src/overlay_math.cpp/.h`）**
  - 按每台显示器的 `rcWork`（排除任务栏/停靠栏）拆成上/下/左/右 4 个条带窗口，`WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`；左右条带避开上下条带高度。
  - 覆盖窗口插入 `Shell_TrayWnd` 之下，显示时不反复置顶到任务栏/弹窗之上；工作区变化（`SPI_SETWORKAREA`）与 `WM_DISPLAYCHANGE` 时重建条带。
  - 覆盖层可见期间每 500ms 检查全屏：`SHQueryUserNotificationState` 返回 D3D 全屏/演示，或 `QUNS_BUSY` 且前台窗口覆盖整块显示器时立即隐藏；`QUNS_BUSY` 不再直接等同于全屏，避免覆盖层自抑制。
  - 宽度按每台显示器 `GetDpiForMonitor` 从 DIP 换算为物理像素；边缘带改为线性透明度衰减；默认 `MinWidthPx=16`、`MaxWidthPx=36`、`MaxAlpha=170`。
  - `UpdateLayeredWindow` 仅提交四个条带区域，替代整屏 DIB 刷新。
- **波次提醒（`src/overlay_math.cpp/.h`、`src/main.cpp`）**
  - 新增 `OverlayWorkReminderEnvelope`：每波 20 秒，前 6 秒为 3 次 2 秒脉冲（基线 0.45 → 峰值 1.0），随后维持弱光并在最后 2 秒淡出；波间隔 100 秒（周期 120 秒），连续未解除时强度逐级提升 `0.8 → 0.9 → 1.0`。
  - 测试预览与姿态短提示使用 `OverlayShortReminderEnvelope`（8 秒，2 秒平滑淡入/淡出）。
  - 移除静态/动态切换：状态面板删除「缓慢呼吸 · 点击切换」按钮，`config` 移除 `glow_motion`/`Motion` 与 `Config_SaveGlow` 的 `motion` 参数，旧 ini 残留 `Motion` 键会被忽略。
- **去掉提醒托盘气泡**：删除 `reminder_notify_pending`、Worker 置位与 UI 通知调用、`Tray_ShowNotification`；更新检查原有的气泡通知保持不变。
- **状态面板任务栏收起修复**：`src/status_window.cpp` 为状态窗口补充 `WS_MINIMIZEBOX`，处理 `WM_SYSCOMMAND` 的 `SC_MINIMIZE`/`SC_RESTORE`；`StatusWindow_Show` 在窗口最小化时先 `SW_RESTORE`，保证点击任务栏图标可收起/恢复，托盘或重复启动唤起也能正确还原。

## 验证与边界

- Release / REAL ONNX 构建（MinGW-w64）：零警告；90/90 单元测试通过（新增条带渲染方向/线性衰减、短包络、工作波次包络与升级周期用例，更新配置默认值与持久化用例）。
- 安装版实测：3 台显示器按工作区创建条带窗口（如 `(0,0)-(2560,1392)`，任务栏自 y=1392 起，band=36）；触发预览后 12 个条带窗口全部可见，矩形全部落在工作区内，z-order 全部位于 `Shell_TrayWnd` 之下。
- 状态面板实测：窗口含 `WS_MINIMIZEBOX`；`SC_MINIMIZE` 后 `IsIconic=1`，`SC_RESTORE` 后恢复 `IsIconic=0`。
- 未改动识别模型、在位二值判定与工作/休息节律；暂停、会议占用、系统挂起与全屏抑制规则保持不变。提醒强度参数仍可通过 `edgeglow.ini` 的 `MaxAlpha` / `MinWidthPx` / `MaxWidthPx`（DIP）调整。
