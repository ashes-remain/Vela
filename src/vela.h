// Vela - dark mode for the parts of Windows that stayed white.
// Copyright (C) 2026 ashes-remain. Licensed under the GNU GPL v3 (see LICENSE).
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <vssym32.h>
#include <dwmapi.h>

#define VELA_VERSION_W L"0.1.3-beta"

namespace vela {

extern HMODULE g_module;

struct Colors {
    COLORREF background;
    COLORREF surface;
    COLORREF control;
    COLORREF text;
    COLORREF disabledText;
    COLORREF border;
};

struct Config {
    bool enabled;
    bool darkDialogs;
    bool darkMenus;
    bool log;
    bool experimentalDirectUI;
    Colors colors;
};

// util.cpp
void LoadConfig();
const Config& GetConfig();
void Log(const wchar_t* fmt, ...);
bool IsExplorerProcess();
DWORD GetBuildNumber();

// guard.cpp
bool GuardAllowsStart();
void GuardArmStableTimer();

// engine.cpp
void EnsureStarted();
bool EngineStarted();

}  // namespace vela
