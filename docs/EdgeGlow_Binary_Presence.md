# EdgeGlow 在位判定二值化：实测证据、逻辑与实现记录

- 记录日期：2026-12-25
- 适用范围：当前 `v1.2.2` + 二值在位判定实现（`src/presence.c`、`src/fatigue_fsm.c`、`src/main.cpp` 等）
- 用途：后续修改判定阈值、状态机或恢复逻辑时，作为行为基线与实测证据。

---

## 1. 结论

1. 旧实现中的“三态证据 + UNKNOWN 冻结”是“离席不恢复 / 偶尔光晕反复亮”的根因，不是光晕或提醒逻辑问题。
2. 本应用场景容忍少量视觉噪声，已取消 `UNKNOWN` 与 `PRESENCE_EVIDENCE_NONE`：每次采样仅产出 `PRESENT` / `ABSENT` 二值证据，由状态机用「连续 2 帧 + 3 秒确认」与提醒迟滞吸收噪声。
3. 判定判据：`geometry_ok && P >= 0.38` → `PRESENT`；其余（空椅幻觉、几何塌缩、暗光、遮挡、图像异常）→ `ABSENT`。
4. 验证结果：编译零警告，85/85 单元测试通过；实测空椅场景进入「离开恢复」，工作负荷下降，光晕关闭。

---

## 2. 问题现象与实测证据

证据位置（本机运行数据，不随仓库提交）：

- 全量日志：`%LOCALAPPDATA%\EdgeGlow\logs\edgeglow-YYYYMMDD.log`
- 判定帧：`%LOCALAPPDATA%\EdgeGlow\logs\presence\sample-*.ppm`（192×192 P6 RGB，仅日志级别为 DEBUG/TRACE 时保存）
- 采样日志行格式（DEBUG）：
  `Sample: presence=<确认态> evidence=<当帧证据> P=<头肩评分> geometry=<0/1> usable=<姿态可用> dt=<真实间隔秒> accounted=<PRESENT/ABSENT/NONE> load=<工作负荷> ...`

### 2.1 第一次现象（2026-12-24 17:45–17:56，INFO 级别，无逐帧 Sample）

用户离开休息，但边缘光晕反复闪烁、工作负荷持续增长。日志时间线：

```text
17:46:54  状态：暂无法判断
17:48:05  状态：离开恢复        ← 唯一一次确认离席
17:48:35  状态：暂无法判断
17:49:31  状态：正常            ← 判回在位
17:54:26  状态：正常
17:54:31  Overlay activated (mode=Normal score=131.8)
17:55:31  Overlay activated (mode=Normal score=133.6)
17:56:31  Overlay activated (mode=Normal score=135.6)
```

结论：离开期间状态在 UNKNOWN 与 PRESENT 之间抖动，工作负荷持续累加，光晕按每 60 秒亮 16 秒的节律反复亮。

### 2.2 第二次现象（2026-12-24 18:01–18:03，DEBUG 级别，逐帧 Sample）

开启 DEBUG 后复现 1 分钟离席，关键样本如下：

| 时间 | presence | evidence | P | geometry | usable | load | 说明 |
|---|---|---|---:|---:|---:|---:|---|
| 18:02:13.841 | PRESENT | EV_PRESENT | 0.705 | 1 | 1 | 146.36 | 真人在位 |
| 18:02:18.944 | UNKNOWN | EV_NONE | 0.144 | 0 | 0 | 146.36 | 刚离开，光晕关闭 |
| 18:02:23.972 | UNKNOWN | EV_NONE | 0.419 | 0 | 0 | 146.36 | 空椅子，冻结 |
| 18:02:44.207 | UNKNOWN | EV_NONE | 0.441 | 0 | 0 | 146.36 | 空椅子 |
| 18:03:09.413 | UNKNOWN | EV_NONE | 0.473 | 0 | 0 | 146.36 | 空椅子 |
| 18:03:14.512 | UNKNOWN | EV_ABSENT | 0.000 | 0 | 0 | 146.36 | 唯一 1 帧 ABSENT，未达确认 |
| 18:03:19.612 | UNKNOWN | EV_PRESENT | 0.763 | 1 | 1 | 146.36 | 人回来 |
| 18:03:24.660 | PRESENT | EV_PRESENT | 0.688 | 1 | 1 | 146.53 | 恢复确认并增长 |

18:02:23–18:03:09 连续 11 帧 `evidence=EV_NONE`、`accounted=2`（当时日志把未知 disposition 记作 2）、`load=146.36` 冻结，未进入「离开恢复」。

将关键帧由 PPM 转 PNG 后核对：

- `sample-0011.ppm`（18:02:13）：真人在电脑前，判 PRESENT 正确。
- `sample-0015.ppm`（18:02:34）：**空椅子，画面明显无人**，平均亮度约 122（正常），却被判 UNKNOWN。
- `sample-0023.ppm`（18:03:14）：起身返回过程，产生唯一一帧 EV_ABSENT。

相机预热日志显示各帧 `luma=87.3~137.5`，全部落在可用亮度区间 `[10, 235]`，排除“暗光导致不可观测”。

### 2.3 根因（对应旧代码）

旧 `Presence_Evaluate` 为双阈值 + 几何门控：

```c
if (score <= EG_PRESENCE_ABSENT_THRESHOLD && strongest < EG_PRESENCE_CONF)   // P <= 0.15 且最强点 < 0.35
    evidence = PRESENCE_EVIDENCE_ABSENT;
else if (result.geometry_ok && score >= EG_PRESENCE_PRESENT_THRESHOLD)       // geometry_ok 且 P >= 0.38
    evidence = PRESENCE_EVIDENCE_PRESENT;
// 其余 -> EV_NONE
```

空椅子时 MoveNet 仍输出一组“幻觉头肩”关键点，产生：

- `P ≈ 0.42`，远高于 0.15 无人阈值，无法产出 `EV_ABSENT`；
- `geometry_ok = 0`（肩宽/离散度塌缩，被 `has_plausible_geometry` 正确挡住），也够不到 `EV_PRESENT`；
- 落入 `(0.15, 0.38)` 灰区 → `EV_NONE`。

旧 `main.cpp` 又把几何或亮度不合格的样本强制置为 `PRESENCE_EVIDENCE_NONE`；`FatigueFSM` 见到 `EV_NONE` 时清零确认计数并保持 `PRESENCE_UNKNOWN`，因此：

- 空椅子 → 持续 `UNKNOWN` 冻结，工作负荷不增长也不恢复；
- 幻觉点偶尔恰好通过几何门控 → 误判 `PRESENT`，持续累加并反复触发光晕（对应 2.1 现象）；
- 唯一一帧 `EV_ABSENT` 因不满足“连续 2 帧 + 3 秒”无法确认离席。

### 2.4 修改后实测（2026-12-25）

**解锁恢复（09:47）**：整晚锁屏，进程按设计挂起采样：

```text
09:47:27.820 Session unlocked after 43520 seconds
09:47:27.823 Lock duration reached built-in rest duration: fatigue reset requested
09:47:29.367 状态：离开恢复  Sample presence=ABSENT evidence=EV_PRESENT P=0.655 geometry=1 usable=1 dt=0.00 load=0.00
09:47:36.704 状态：正常      Sample presence=PRESENT evidence=EV_PRESENT P=0.578 geometry=1 usable=1 dt=5.06 load=0.17
```

锁屏 12 小时后解锁触发疲劳重置：首帧未确认（`accounted` 当时仍为旧数值日志），第三帧确认 PRESENT 后从 0 开始累计。

**短暂离席（10:13，二值逻辑生效）**：

| 时间 | evidence | P | geometry | usable | presence | load | 结算 |
|---|---|---|---:|---:|---|---:|---|
| 10:13:33.963 | EV_ABSENT | 0.671 | 0 | 1 | PRESENT（未确认） | 37.34 | 边界帧不结算 |
| 10:13:38.825 | EV_ABSENT | 0.544 | 0 | 1 | ABSENT | 36.53 | 确认离席，开始恢复 |
| 10:13:43.868 | EV_ABSENT | 0.538 | 0 | 0 | ABSENT | 35.69 | 恢复中 |
| 10:13:49.354 | EV_PRESENT | 0.609 | 1 | 1 | ABSENT（未确认） | 35.69 | 返回边界不结算 |
| 10:13:54.411 | EV_PRESENT | 0.634 | 1 | 1 | PRESENT | 35.86 | 恢复工作累计 |

空椅/侧身导致 `geometry=0` 时稳定产出 `EV_ABSENT`，连续确认后进入「离开恢复」、负荷下降、光晕关闭；返回时同样经过确认才恢复累计。

**日志字段修正后（10:45）**：未结算帧明确显示 `accounted=NONE`：

```text
Sample: presence=ABSENT evidence=EV_PRESENT P=0.535 geometry=1 usable=1 dt=0.00 accounted=NONE load=95.94
```

---

## 3. 设计判断（第一性原理）

1. **目标**：管理在岗工作节律与休息提醒，不是医学疲劳测量，不需要向用户暴露“观测可信度”中间态。
2. **错误代价不对称**：把“不在位误判为在位”会虚增负荷、骚扰提醒（用户实际抱怨的问题）；把“在位误判为不在位”最多少提醒一次，可手动重置。`UNKNOWN` 冻结两头都不占，既不计工作也不恢复，与光晕/提醒语义脱节。
3. **噪声已由下游吸收**：状态机有连续 2 帧 + 3 秒确认和 100/60 提醒迟滞，5 秒采样周期足以吸收单帧抖动，无需 UNKNOWN 再做一层保险。
4. **保留的“不计时”语义**：手动暂停、摄像头被会议软件占用（`PAUSED_MEETING`）、系统锁屏/挂起、全屏抑制与设备采集/推理失败仍不结算，但它们属于明确暂停或无观测，不是本次二值证据。

---

## 4. 最终判定与状态机逻辑

### 4.1 证据层（`src/presence.h`、`src/presence.c`）

- 枚举：`PresenceState { PRESENCE_PRESENT, PRESENCE_ABSENT }`；`PresenceEvidence { PRESENCE_EVIDENCE_PRESENT, PRESENCE_EVIDENCE_ABSENT }`。已删除 `PRESENCE_UNKNOWN`、`PRESENCE_EVIDENCE_NONE`、`EG_PRESENCE_ABSENT_THRESHOLD`。
- 头肩评分（只用 5 点：鼻尖 0、左耳 3、右耳 4、左肩 5、右肩 6）：
  - `H = max(N, EL, ER)`，`S = 0.6*max(SL, SR) + 0.4*min(SL, SR)`，`P = 0.45*H + 0.55*S`。
- 几何门控（`has_plausible_geometry`）：头肩 5 点中至少 2 点置信度 `> 0.35`；双肩都有效时肩宽 `∈ [0.10, 0.95]`；有效证据点到质心的平均离散度 `≥ 0.04`。
- 判据：`geometry_ok && P >= 0.38` → `PRESENT`，否则 `ABSENT`（含非有限/越界/无效输入）。
- `src/main.cpp`：`!geometryValid || !imageUsable` 时强制 `ABSENT`（不进入 PRESENT）。

### 4.2 状态机层（`src/fatigue_fsm.h`、`src/fatigue_fsm.c`）

- `FatigueFSM_Update(fsm, evidence, posture, dt, out_state)` 只接受二值证据。
- 连续性：`continuous = has_observation && dt > 0 && dt <= 45s`；`same = continuous && evidence == last_evidence`。
- 确认门控：同类证据连续 2 帧且 `candidate_elapsed_sec >= 3s` 才置 `settled=true` 并结算该区间；否则本区间 `interval_sec=0`、`settled=false`，不产生工作或休息时长（防首帧/切换帧/长缺口发明时间）。
- `settled=false` 时展示状态沿用已确认的 `presence`（`PRESENT→NORMAL_WORK`，`ABSENT→AWAY_RESTING`），不再输出 UNKNOWN；`interval_presence` 默认 `ABSENT` 但仅 `settled` 时有效。
- 负荷：`settled && interval_presence==PRESENT` → `work_load += (100/3000)*dt`（50 分钟工作）；`settled && ABSENT` → `work_load -= (100/600)*dt`（10 分钟恢复），离席累计 ≥ 600 秒清零；`fatigue_score = work_load`。
- 提醒迟滞：`work_load >= 100` 触发 `reminder_active`，`<= 60` 解除；`reminder_fired` 仅上升沿为真。
- 姿态附加负荷独立累计/恢复，姿态不可用时不改变基础负荷累计。
- `src/sample_policy.h`：删除 `PRESENCE_UNKNOWN` 分支；默认 5 秒，离位确认后 30 秒，在位且无键鼠输入 ≥ 5 分钟后 15 秒，输入恢复立即回到基础周期。

### 4.3 展示与统计

- `src/work_stats.h/.c`：`WorkStats_OnSample` 只消费已确认区间（`dt<=0` 直接返回），`unknown_sec` 字段保留用于旧数据兼容但不再由判定产生；`PRESENT` 计工作与连续在岗，`ABSENT` 计休息并中断连续在岗。
- `src/shared_state.h`：`telemetry.presence_state` 初值改为 `ABSENT`（值 1）。
- `src/status_window.cpp`：面板提示由 `runtime_status != RUNNING` 驱动“摄像头暂不可用”，不再依赖 `AppState::UNKNOWN`；`AppState::UNKNOWN` 枚举与文案保留为兼容/防御映射，运行时不再产生。
- 采集/推理失败时 `src/main.cpp` 将 `current_state` 设为 `AWAY_RESTING`（会议占用仍为 `PAUSED_MEETING`），并 `invalidate()` 清空观测，光晕因 `awayResting` 关闭。
- 解锁/唤醒时若锁屏或挂起时长达标：`tray_win32.cpp` 的 `RequestFatigueReset` 同步清零 `fatigue_score`、`reminder_active`、`posture_reminder_until_ms` 并置 `reset_request`，避免 worker 处理 reset 前用旧提醒状态闪一下光晕。

### 4.4 日志语义（`src/main.cpp`）

- `presence=`：已确认在位状态（PRESENT/ABSENT）。
- `evidence=`：本帧证据（EV_PRESENT/EV_ABSENT）。
- `accounted=`：本帧结算去向，`NONE` 表示未结算，`PRESENT`/`ABSENT` 表示已结算。

---

## 5. 验证记录与后续检查方法

- 编译：MinGW GCC（`build-real`），零警告；`ctest` / `EdgeGlowTests` 85/85 通过。
- 新增/调整用例（`tests/test_fatigue_fsm.cpp`、`tests/test_work_stats.cpp`、`tests/test_camera_quality.cpp`）：
  - `Presence_BinaryPresentOrAbsent`：真人在位、低分、塌缩几何、空输入均二值化。
  - `Presence_OcclusionToleratedAndInvalidInputAbsent`：单侧遮挡仍 PRESENT，NaN/越界输入归 ABSENT。
  - `Fatigue_SwitchAndLongGapDoNotInventTimeAndRecovery`：证据切换打断确认、边界/长缺口不结算、离席恢复。
  - `Fatigue_TimeBasedConfirmationPreventsRapidDuplicateEvidence`：时间确认防抖。
  - `WorkStats_UnsettledIntervalDoesNotCreateWorkOrRest`：未结算区间不计工作/休息。
- 实测：见 2.4；12/24 的两段日志与 12/25 验证日志已核对。
- 复现/复查方法：
  1. 托盘菜单「循环日志级别」切到 DEBUG（或 `edgeglow.ini` 设 `LogLevel=1` 后重启）。
  2. 离席 1–2 分钟再返回。
  3. 在日志中检查 `Sample:` 行的 `evidence` / `P` / `geometry` / `accounted` / `load`，以及状态切换与 `Overlay activated/hidden`。

---

## 6. 边界与已知限制

- 暗光/镜头遮挡/几何不合格按设计归 `ABSENT`（视为离席恢复），用户接受该噪声；不再产生 UNKNOWN 冻结。
- 摄像头被会议软件占用仍走 `PAUSED_MEETING`（冻结计时）；系统锁屏/挂起不采样，恢复时若时长 ≥ 10 分钟触发重置。
- 单帧采样 + MoveNet 启发式评分；不宣称准确率或医学疲劳测量。
- `EdgeGlow_next_version_implementation_plan.md`（根目录）是改造前的方案稿，其中 `PRESENCE_UNKNOWN` 设计已过时；以后续代码与本记录为准。
