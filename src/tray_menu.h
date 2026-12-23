#pragma once

#include <windows.h>

#include <string>
#include <vector>

enum class TrayMenuBadgeLevel : int {
    Ok = 0,
    Warn,
    Error,
    Muted
};

struct TrayMenuItem {
    enum class Kind {
        Command,
        Separator
    };

    Kind kind = Kind::Command;
    UINT command = 0;
    std::wstring label;
    std::wstring detail;
    bool enabled = true;
    bool checked = false;
};

struct TrayMenuModel {
    std::wstring title;
    std::wstring subtitle;
    std::wstring badge;
    TrayMenuBadgeLevel badgeLevel = TrayMenuBadgeLevel::Muted;
    std::vector<TrayMenuItem> items;
};

// 在 anchor 附近弹出自绘深色菜单，阻塞直到用户选择、取消或点击外部。
// 返回选中的命令 ID；取消返回 0。自绘失败时自动回退到系统原生菜单。
UINT TrayMenu_Popup(HWND owner, const TrayMenuModel& model, POINT anchor);

// 释放菜单缓存的图标资源（进程退出时调用）。
void TrayMenu_Shutdown();
