// Vela - crash guard.
// If Explorer dies within a few seconds of loading Vela twice in a row, Vela
// puts itself into safe mode and stays off until install.cmd is run again.
// Copyright (C) 2026 ashes-remain. Licensed under the GNU GPL v3 (see LICENSE).
#include "vela.h"

namespace vela {

namespace {

constexpr wchar_t kGuardKey[] = L"Software\\Vela\\Guard";
constexpr DWORD kStableSeconds = 30;
constexpr DWORD kStrikesForSafeMode = 2;

DWORD ReadDword(const wchar_t* name) {
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kGuardKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) !=
        ERROR_SUCCESS)
        return 0;
    return value;
}

void WriteDword(const wchar_t* name, DWORD value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kGuardKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                        nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
        RegCloseKey(key);
    }
}

VOID CALLBACK StableTimerCallback(PTP_CALLBACK_INSTANCE, PVOID, PTP_TIMER) {
    WriteDword(L"Pending", 0);
    WriteDword(L"Strikes", 0);
    Log(L"Guard: Explorer stable for %lu s, crash counter cleared", kStableSeconds);
}

}  // namespace

bool GuardAllowsStart() {
    if (ReadDword(L"SafeMode") != 0) {
        Log(L"Guard: safe mode is on (Explorer crashed right after loading Vela). "
            L"Run install.cmd again to re-enable.");
        return false;
    }

    DWORD strikes = ReadDword(L"Strikes");
    if (ReadDword(L"Pending") != 0)
        ++strikes;  // last session never reached the stable mark
    else
        strikes = 0;

    if (strikes >= kStrikesForSafeMode) {
        WriteDword(L"SafeMode", 1);
        WriteDword(L"Pending", 0);
        Log(L"Guard: Explorer stopped early %lu times in a row; switching to safe mode", strikes);
        return false;
    }

    WriteDword(L"Strikes", strikes);
    WriteDword(L"Pending", 1);
    return true;
}

void GuardArmStableTimer() {
    PTP_TIMER timer = CreateThreadpoolTimer(StableTimerCallback, nullptr, nullptr);
    if (!timer) {
        WriteDword(L"Pending", 0);
        return;
    }
    ULARGE_INTEGER due;
    due.QuadPart = static_cast<ULONGLONG>(-static_cast<LONGLONG>(kStableSeconds) * 10000000LL);
    FILETIME ft;
    ft.dwLowDateTime = due.LowPart;
    ft.dwHighDateTime = due.HighPart;
    SetThreadpoolTimer(timer, &ft, 0, 0);
    // The timer object is intentionally never closed: it fires once, and the module is pinned.
}

}  // namespace vela
