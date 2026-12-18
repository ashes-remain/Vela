// Vela - configuration, logging and small helpers.
// Copyright (C) 2026 ashes-remain. Licensed under the GNU GPL v3 (see LICENSE).
#include "vela.h"

#include <cstdarg>
#include <cstdio>
#include <cwchar>

namespace vela {

namespace {

Config g_config = {
    true,  // enabled
    true,  // darkDialogs
    true,  // darkMenus
    true,  // log
    true,  // experimentalDirectUI
    {
        RGB(0x20, 0x20, 0x20),  // background
        RGB(0x2B, 0x2B, 0x2B),  // surface
        RGB(0x1C, 0x1C, 0x1C),  // control
        RGB(0xFF, 0xFF, 0xFF),  // text
        RGB(0x78, 0x78, 0x78),  // disabledText
        RGB(0x3D, 0x3D, 0x3D),  // border
    },
};

SRWLOCK g_logLock = SRWLOCK_INIT;
wchar_t g_logPath[MAX_PATH] = {};
bool g_logReady = false;

void ModuleDirectory(wchar_t* out, DWORD cch) {
    out[0] = L'\0';
    DWORD n = GetModuleFileNameW(g_module, out, cch);
    if (n == 0 || n >= cch) {
        out[0] = L'\0';
        return;
    }
    wchar_t* slash = wcsrchr(out, L'\\');
    if (slash) *slash = L'\0';
}

bool ReadBool(const wchar_t* ini, const wchar_t* section, const wchar_t* key, bool def) {
    return GetPrivateProfileIntW(section, key, def ? 1 : 0, ini) != 0;
}

// Accepts "RRGGBB" or "#RRGGBB". Anything else keeps the default.
COLORREF ReadColor(const wchar_t* ini, const wchar_t* key, COLORREF def) {
    wchar_t buf[32] = {};
    GetPrivateProfileStringW(L"Colors", key, L"", buf, 32, ini);
    const wchar_t* p = buf;
    while (*p == L' ' || *p == L'\t' || *p == L'#') ++p;
    if (wcslen(p) < 6) return def;
    wchar_t* end = nullptr;
    wchar_t hex[7] = {};
    wcsncpy_s(hex, p, 6);
    unsigned long v = wcstoul(hex, &end, 16);
    if (!end || *end != L'\0') return def;
    return RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
}

void PrepareLog() {
    wchar_t dir[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 16) return;
    wcscat_s(dir, L"\\Vela");
    CreateDirectoryW(dir, nullptr);
    swprintf_s(g_logPath, L"%s\\vela.log", dir);

    // Keep the log small: start over once it passes 1 MB.
    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    if (GetFileAttributesExW(g_logPath, GetFileExInfoStandard, &fad)) {
        if (fad.nFileSizeHigh != 0 || fad.nFileSizeLow > 1024 * 1024) DeleteFileW(g_logPath);
    }
    g_logReady = true;
}

}  // namespace

const Config& GetConfig() { return g_config; }

void LoadConfig() {
    wchar_t ini[MAX_PATH] = {};
    ModuleDirectory(ini, MAX_PATH);
    if (ini[0]) wcscat_s(ini, L"\\config.ini");

    if (ini[0] && GetFileAttributesW(ini) != INVALID_FILE_ATTRIBUTES) {
        Config& c = g_config;
        c.enabled = ReadBool(ini, L"Vela", L"Enabled", c.enabled);
        c.darkDialogs = ReadBool(ini, L"Vela", L"DarkDialogs", c.darkDialogs);
        c.darkMenus = ReadBool(ini, L"Vela", L"DarkMenus", c.darkMenus);
        c.log = ReadBool(ini, L"Vela", L"Log", c.log);
        c.experimentalDirectUI = ReadBool(ini, L"Vela", L"ExperimentalDirectUI", c.experimentalDirectUI);
        c.colors.background = ReadColor(ini, L"Background", c.colors.background);
        c.colors.surface = ReadColor(ini, L"Surface", c.colors.surface);
        c.colors.control = ReadColor(ini, L"Control", c.colors.control);
        c.colors.text = ReadColor(ini, L"Text", c.colors.text);
        c.colors.disabledText = ReadColor(ini, L"DisabledText", c.colors.disabledText);
        c.colors.border = ReadColor(ini, L"Border", c.colors.border);
    }

    if (g_config.log) PrepareLog();
}

void Log(const wchar_t* fmt, ...) {
    if (!g_config.log || !g_logReady) return;

    wchar_t msg[1024];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(msg, _TRUNCATE, fmt, args);
    va_end(args);

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[1200];
    swprintf_s(line, L"%04u-%02u-%02u %02u:%02u:%02u.%03u [%lu:%lu] %s\r\n", st.wYear, st.wMonth,
               st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
               GetCurrentProcessId(), GetCurrentThreadId(), msg);

    char utf8[2400];
    int len = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8), nullptr, nullptr);
    if (len <= 1) return;

    AcquireSRWLockExclusive(&g_logLock);
    HANDLE h = CreateFileW(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, utf8, static_cast<DWORD>(len - 1), &written, nullptr);
        CloseHandle(h);
    }
    ReleaseSRWLockExclusive(&g_logLock);
}

bool IsExplorerProcess() {
    static int cached = -1;
    if (cached < 0) {
        wchar_t path[MAX_PATH] = {};
        DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
        const wchar_t* name = path;
        if (n > 0 && n < MAX_PATH) {
            const wchar_t* slash = wcsrchr(path, L'\\');
            if (slash) name = slash + 1;
        }
        cached = (_wcsicmp(name, L"explorer.exe") == 0) ? 1 : 0;
    }
    return cached == 1;
}

DWORD GetBuildNumber() {
    using RtlGetNtVersionNumbers_t = void(WINAPI*)(DWORD*, DWORD*, DWORD*);
    static DWORD build = 0;
    if (build == 0) {
        auto fn = reinterpret_cast<RtlGetNtVersionNumbers_t>(
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetNtVersionNumbers"));
        if (fn) {
            DWORD major = 0, minor = 0, b = 0;
            fn(&major, &minor, &b);
            build = b & 0x0FFFFFFF;
        }
    }
    return build;
}

}  // namespace vela
