#include "test_framework.h"

#include "test_helpers.h"
#include "work_stats.h"

#include <windows.h>

namespace {

void ClearStatsFile()
{
    wchar_t base[MAX_PATH] = {};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return;
    }
    const std::wstring path = std::wstring(base) + L"\\EdgeGlow\\work-stats.bin";
    DeleteFileW(path.c_str());
}

} // namespace

TEST_CASE(WorkStats_OnSampleAccumulatesByDt)
{
    WorkStats stats;
    WorkStats_Init(&stats);
    CHECK_TRUE(stats.day_key > 20000000u);
    CHECK_EQ((int)stats.version, (int)EG_WORK_STATS_VERSION);

    WorkStats_OnSample(&stats, 8.0f, PRESENCE_PRESENT, false, 10.0f, false);
    WorkStats_OnSample(&stats, 8.0f, PRESENCE_PRESENT, true, 20.0f, false);
    WorkStats_OnSample(&stats, 8.0f, PRESENCE_UNKNOWN, false, 30.0f, false);

    CHECK_NEAR(stats.work_sec, 16.0f, 1e-5f);
    CHECK_NEAR(stats.poor_posture_sec, 8.0f, 1e-5f);
    CHECK_NEAR(stats.current_streak_sec, 16.0f, 1e-5f);
    CHECK_NEAR(stats.longest_streak_sec, 16.0f, 1e-5f);
    CHECK_NEAR(stats.rest_sec, 0.0f, 1e-5f);
    CHECK_EQ((int)stats.sample_count, 3);
    CHECK_EQ((int)stats.reminder_count, 0);
    CHECK_NEAR(stats.unknown_sec, 8.0f, 1e-5f);

    // PRESENCE_ABSENT 打断连续在岗，计入休息。
    WorkStats_OnSample(&stats, 16.0f, PRESENCE_ABSENT, false, 0.0f, false);
    CHECK_NEAR(stats.rest_sec, 16.0f, 1e-5f);
    CHECK_NEAR(stats.current_streak_sec, 0.0f, 1e-5f);
    CHECK_NEAR(stats.longest_streak_sec, 16.0f, 1e-5f);
    CHECK_NEAR(stats.unknown_sec, 0.0f, 1e-5f);
}

TEST_CASE(WorkStats_UnknownNeverCountsAsWorkOrRest)
{
    WorkStats stats;
    WorkStats_Init(&stats);

    // 长时间 UNKNOWN（>5 分钟）不计入工作/休息，并中断连续在岗段。
    for (int i = 0; i < 4; ++i) {
        WorkStats_OnSample(&stats, 8.0f, PRESENCE_PRESENT, false, 1.0f, false);
    }
    const float streakBefore = stats.current_streak_sec;
    CHECK_NEAR(streakBefore, 32.0f, 1e-5f);

    // 短 UNKNOWN 保留连续工作段，但 UNKNOWN 本身不累计时长。
    WorkStats_OnSample(&stats, 8.0f, PRESENCE_UNKNOWN, false, 1.0f, false);
    CHECK_NEAR(stats.current_streak_sec, streakBefore, 1e-5f);
    CHECK_NEAR(stats.work_sec, streakBefore, 1e-5f);
    CHECK_NEAR(stats.rest_sec, 0.0f, 1e-5f);

    // 长 UNKNOWN 超过上限：连续工作段中断。
    for (int i = 0; i < 40; ++i) {
        WorkStats_OnSample(&stats, 8.0f, PRESENCE_UNKNOWN, false, 1.0f, false);
    }
    CHECK_NEAR(stats.current_streak_sec, 0.0f, 1e-5f);
    CHECK_NEAR(stats.work_sec, streakBefore, 1e-5f);
    CHECK_NEAR(stats.rest_sec, 0.0f, 1e-5f);
    CHECK_NEAR(stats.longest_streak_sec, streakBefore, 1e-5f);
}

TEST_CASE(WorkStats_ReminderRisingEdgeAndReset)
{
    WorkStats stats;
    WorkStats_Init(&stats);

    WorkStats_OnSample(&stats, 8.0f, PRESENCE_PRESENT, false, 99.0f, false);
    CHECK_EQ((int)stats.reminder_count, 0);

    // 由 WorkLoadEngine 的提醒上升沿驱动（真正触发一次）。
    WorkStats_OnSample(&stats, 8.0f, PRESENCE_PRESENT, false, 100.0f, true);
    CHECK_EQ((int)stats.reminder_count, 1);

    // 持续超过 100 不重复计数。
    WorkStats_OnSample(&stats, 8.0f, PRESENCE_PRESENT, false, 130.0f, false);
    CHECK_EQ((int)stats.reminder_count, 1);

    // 唤醒/UNKNOWN 不会凭空触发新提醒。
    WorkStats_OnSample(&stats, 8.0f, PRESENCE_UNKNOWN, false, 130.0f, false);
    CHECK_EQ((int)stats.reminder_count, 1);

    // 衰减后再次跨过 100 才再计一次。
    WorkStats_OnSample(&stats, 8.0f, PRESENCE_PRESENT, false, 80.0f, false);
    WorkStats_OnSample(&stats, 8.0f, PRESENCE_PRESENT, false, 105.0f, true);
    CHECK_EQ((int)stats.reminder_count, 2);

    WorkStats_OnReset(&stats);
    CHECK_NEAR(stats.last_score, 0.0f, 1e-6f);
    CHECK_NEAR(stats.current_streak_sec, 0.0f, 1e-6f);
    CHECK_EQ((int)stats.reminder_count, 2);
}

TEST_CASE(WorkStats_RollDayResetsToday)
{
    WorkStats stats;
    WorkStats_Init(&stats);
    const uint32_t today = stats.day_key;
    WorkStats_OnSample(&stats, 3600.0f, PRESENCE_PRESENT, false, 50.0f, false);

    CHECK_FALSE(WorkStats_RollDay(&stats, today));
    CHECK_NEAR(stats.work_sec, 3600.0f, 1e-4f);

    CHECK_TRUE(WorkStats_RollDay(&stats, today + 1));
    CHECK_EQ((int)stats.day_key, (int)(today + 1));
    CHECK_NEAR(stats.work_sec, 0.0f, 1e-6f);
    CHECK_NEAR(stats.current_streak_sec, 0.0f, 1e-6f);
    CHECK_EQ((int)stats.reminder_count, 0);
    CHECK_EQ((int)stats.sample_count, 0);
}

TEST_CASE(WorkStats_SaveLoadRoundTripAndCorruption)
{
    ClearStatsFile();
    WorkStats stats;
    WorkStats_Init(&stats);
    WorkStats_OnSample(&stats, 8.0f, PRESENCE_PRESENT, true, 120.0f, true);
    WorkStats_OnSample(&stats, 8.0f, PRESENCE_ABSENT, false, 60.0f, false);
    CHECK_TRUE(WorkStats_Save(&stats));

    WorkStats loaded;
    CHECK_TRUE(WorkStats_Load(&loaded));
    CHECK_EQ((int)loaded.day_key, (int)stats.day_key);
    CHECK_NEAR(loaded.work_sec, stats.work_sec, 1e-4f);
    CHECK_NEAR(loaded.rest_sec, stats.rest_sec, 1e-4f);
    CHECK_NEAR(loaded.poor_posture_sec, stats.poor_posture_sec, 1e-4f);
    CHECK_EQ((int)loaded.reminder_count, 1);
    CHECK_EQ((int)loaded.sample_count, 2);

    // 损坏文件应安全忽略并归零。
    wchar_t base[MAX_PATH] = {};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    REQUIRE(len > 0 && len < MAX_PATH);
    const std::wstring path = std::wstring(base) + L"\\EdgeGlow\\work-stats.bin";
    CHECK_TRUE(WriteFileText(path, "corrupted-payload"));
    WorkStats broken;
    CHECK_FALSE(WorkStats_Load(&broken));
    CHECK_NEAR(broken.work_sec, 0.0f, 1e-6f);
    ClearStatsFile();
}
