# EdgeGlow 1.3.0：二值在位判定、区间结算与更新检查

## 目标与判断

- 在位判定不应依赖“不确定/冻结”第三态：本应用场景容忍少量视觉噪声，需要每次采样都给出明确的在/不在结论，由状态机用连续确认与时间门控吸收抖动。
- 工作负荷与统计只应对已经完成确认结算的时间区间计时；首帧、切换确认帧与长缺口（暂停/锁屏/恢复）不计入工作或休息，避免边界帧造成负荷跳变或“解锁/恢复瞬间闪一下”的观感问题。
- 版本更新检查是可选能力，默认关闭；只读取 GitHub Releases 的版本号，不下载载荷、不携带摄像头画面或设备标识。

## 实现

- **二值在位判定**：移除 `PRESENCE_UNKNOWN` 与 `PRESENCE_EVIDENCE_NONE`。`Presence_Evaluate` 仅当几何合理且 `P >= 0.38` 时判 `PRESENT`，其余（空椅幻觉、几何塌缩、暗光、遮挡、图像异常）判 `ABSENT`。
- **状态机与结算**：`FatigueFSM` 增加 `settled` 标记，只有已完成确认结算的区间才计入工作/休息时长与负荷；首帧、状态切换确认帧及长缺口（暂停/锁屏/恢复）不计时。`FatigueFSM` 与 `WorkStats` 共同消费同一结算结果，避免统计与负荷不一致。
- **解锁/恢复闪动修正**：锁屏/恢复时通过 `RequestFatigueReset` 走同一结算路径，避免恢复瞬间出现一次错误计时的提醒闪动。
- **可选更新检查**：设置项 `AutoCheckUpdate` 默认关闭；开启后每 24 小时通过 WinHTTP 访问 GitHub Releases API 读取最新版本号，仅在发现新版本时提示并可打开 Release 页面。配置项与持久化接口新增 `Config_SaveAutoCheckUpdate`。
- **日志与文档**：采样日志增加 `accounted` 字段说明本帧是否计入时长；刷新 `docs/EdgeGlow_Detailed_Design.md` 与二值在位判定记录；移除已过期的项目计划与 v1.2.0 评审文档。

## 验证与边界

- Release / REAL ONNX 构建（MinGW-w64）：零警告；85/85 单元测试通过（含新增的 `test_update.cpp` 与更新后的感知/状态机/统计测试）。
- 打包校验：`dist/EdgeGlow-Setup-1.3.0.exe`、`dist/EdgeGlow-Portable-1.3.0.exe` 内 `payload.bin` 的 `EdgeGlow.exe` 与 `build-real/bin/EdgeGlow.exe` 字节一致，安装版与便携版逐字节一致。
- 二进制兼容：更新检查与界面设置沿用现有 INI 配置；已有校准基准、统计与疲劳状态文件格式未变，升级后继续生效。
- 识别效果仍受取景、光照、遮挡、相机角度与个人校准影响；暗光/遮挡按二值设计归入离席恢复，用户可通过“暂停提醒”手动控制。
