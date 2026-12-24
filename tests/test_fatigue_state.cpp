#include "test_framework.h"

#include "fatigue_state.h"
#include "logger/logger.h"

#include <windows.h>

#include <cstdio>

TEST_CASE(FatigueState_OfflineDecay)
{
    CHECK_NEAR(FatigueState_ApplyOfflineDecay(240.0f, 1000, 601000, 600.0f),
               0.0f, 1e-6f);
    CHECK_NEAR(FatigueState_ApplyOfflineDecay(50.0f, 1000, 1000, 600.0f),
               50.0f, 1e-6f);
    CHECK_NEAR(FatigueState_ApplyOfflineDecay(50.0f, 1000, 301000, 600.0f),
               0.0f, 1e-6f);
    CHECK_NEAR(FatigueState_ApplyOfflineDecay(50.0f, 1000, 151000, 600.0f),
               25.0f, 1e-6f);
    CHECK_NEAR(FatigueState_ApplyOfflineDecay(50.0f, 999999, 1000, 600.0f),
               50.0f, 1e-6f);
    CHECK_NEAR(FatigueState_ApplyOfflineDecay(-1.0f, 1000, 2000, 600.0f),
               0.0f, 1e-6f);
}

TEST_CASE(FatigueState_SaveLoadRoundTrip)
{
    const uint64_t savedAt = 1700000000000ULL;
    REQUIRE(FatigueState_SaveAt(42.25f, savedAt));

    FatigueState loaded = {};
    REQUIRE(FatigueState_Load(&loaded));
    CHECK_NEAR(loaded.fatigue_score, 42.25f, 1e-5f);
    CHECK_EQ(static_cast<unsigned long long>(loaded.saved_at_unix_ms),
             static_cast<unsigned long long>(savedAt));

    const wchar_t* dir = Log_GetBaseDirectory();
    if (dir != nullptr && dir[0] != L'\0') {
        wchar_t path[MAX_PATH] = {};
        (void)swprintf(path, MAX_PATH, L"%ls\\fatigue-state.bin", dir);
        DeleteFileW(path);
    }
}
