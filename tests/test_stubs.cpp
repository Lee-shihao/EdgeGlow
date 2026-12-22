#include "test_stubs.h"

#include "shared_state.h"
#include "tray_win32.h"

namespace {
bool g_userPaused = false;
bool g_systemSuspended = false;
}

void TestStub_SetUserPaused(bool paused)
{
    g_userPaused = paused;
}

void TestStub_SetSystemSuspended(bool suspended)
{
    g_systemSuspended = suspended;
}

void TestStub_ResetPauseState()
{
    g_userPaused = false;
    g_systemSuspended = false;
}

bool Tray_IsUserPaused()
{
    return g_userPaused;
}

bool Tray_IsSystemSuspended()
{
    return g_systemSuspended;
}
