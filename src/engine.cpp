// Vela - dark mode engine for classic Win32 dialogs shown by Explorer.
// Copyright (C) 2026 ashes-remain. Licensed under the GNU GPL v3 (see LICENSE).
//
// How it works, in short:
//  * One hook on win32u!NtUserCreateWindowEx sees every window Explorer creates.
//  * Top-level classic dialogs (#32770) are subclassed and marked dark while
//    Windows is in dark mode. Child dialogs (property pages) inside a marked
//    dialog are marked too.
//  * Controls created inside a marked dialog get Windows' own dark themes where
//    they exist, and Vela's painting where they don't (tab strips, list headers,
//    checkbox / radio / group box captions).
//  * Everything is scoped: nothing outside a marked dialog is touched.
#include "vela.h"

#include <atomic>
#include <cwchar>

#include "MinHook.h"

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace vela {

namespace {

// ---------------------------------------------------------------------------
// Undocumented uxtheme exports (stable since Windows 10 1903).
// ---------------------------------------------------------------------------
enum PreferredAppMode { AppModeDefault = 0, AppModeAllowDark = 1 };
using SetPreferredAppMode_t = int(WINAPI*)(int);          // ordinal 135
using AllowDarkModeForWindow_t = BOOL(WINAPI*)(HWND, BOOL);  // ordinal 133
using FlushMenuThemes_t = void(WINAPI*)();                // ordinal 136
using RefreshImmersiveColorPolicyState_t = void(WINAPI*)();  // ordinal 104

SetPreferredAppMode_t pSetPreferredAppMode = nullptr;
AllowDarkModeForWindow_t pAllowDarkModeForWindow = nullptr;
FlushMenuThemes_t pFlushMenuThemes = nullptr;
RefreshImmersiveColorPolicyState_t pRefreshImmersiveColorPolicyState = nullptr;

// ---------------------------------------------------------------------------
// Hooked functions.
// NtUserCreateWindowEx is undocumented; it takes 17 arguments on current
// builds. The hook declares 20 pointer-sized arguments and forwards all of
// them untouched, so it stays correct even if a future build adds a few.
// ---------------------------------------------------------------------------
using P = void*;
using NtUserCreateWindowEx_t = HWND(WINAPI*)(P, P, P, P, P, P, P, P, P, P, P, P, P, P, P, P, P, P, P, P);
NtUserCreateWindowEx_t oNtUserCreateWindowEx = nullptr;

using DrawThemeText_t = HRESULT(WINAPI*)(HTHEME, HDC, int, int, LPCWSTR, int, DWORD, DWORD, LPCRECT);
using DrawThemeTextEx_t = HRESULT(WINAPI*)(HTHEME, HDC, int, int, LPCWSTR, int, DWORD, LPRECT,
                                            const DTTOPTS*);
DrawThemeText_t oDrawThemeText = nullptr;
DrawThemeTextEx_t oDrawThemeTextEx = nullptr;

using GetSysColor_t = DWORD(WINAPI*)(int);
using GetSysColorBrush_t = HBRUSH(WINAPI*)(int);
GetSysColor_t oGetSysColor = nullptr;
GetSysColorBrush_t oGetSysColorBrush = nullptr;

// ---------------------------------------------------------------------------
// State.
// ---------------------------------------------------------------------------
std::atomic<bool> g_startAttempted{false};
std::atomic<bool> g_started{false};
std::atomic<bool> g_faulted{false};

HBRUSH g_brBackground = nullptr;
HBRUSH g_brSurface = nullptr;
HBRUSH g_brControl = nullptr;
HBRUSH g_brBorder = nullptr;
HBRUSH g_brText = nullptr;
HBRUSH g_brDisabledText = nullptr;
HPEN g_penBorder = nullptr;

// Set while a Vela-themed button is processing a message, so the
// DrawThemeText hooks only recolor captions Vela is responsible for.
thread_local int t_buttonDepth = 0;
thread_local HWND t_buttonHwnd = nullptr;

// Set while a custom control inside a marked dialog is processing a message.
// Inside this scope GetSysColor / GetSysColorBrush answer with dark colors,
// which fixes controls that paint straight from the system palette (for
// example the permission list on the Security tab).
thread_local int t_sysColorDepth = 0;

constexpr wchar_t kPropDark[] = L"Vela.Dark";        // on marked dialogs
constexpr wchar_t kPropControl[] = L"Vela.Control";  // on themed controls
constexpr UINT_PTR kDialogSubclassId = 0x56454C41;   // 'VELA'
constexpr UINT_PTR kControlSubclassId = 0x56454C42;

enum Layer : DWORD_PTR { LayerBackground = 0, LayerSurface = 1 };
enum ControlKind : DWORD_PTR { KindButton = 1, KindTab = 2, KindListView = 3, KindGeneric = 4 };

// ---------------------------------------------------------------------------
// Fault isolation: an exception raised by Vela's own code switches Vela off
// for the session instead of taking Explorer down.
// ---------------------------------------------------------------------------
bool AddressInVela(const void* address) {
    const BYTE* base = reinterpret_cast<const BYTE*>(&__ImageBase);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + __ImageBase.e_lfanew);
    const BYTE* p = static_cast<const BYTE*>(address);
    return p >= base && p < base + nt->OptionalHeader.SizeOfImage;
}

int FaultFilter(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord && AddressInVela(ep->ExceptionRecord->ExceptionAddress))
        return EXCEPTION_EXECUTE_HANDLER;
    return EXCEPTION_CONTINUE_SEARCH;
}

void OnFault(const wchar_t* where) {
    if (!g_faulted.exchange(true))
        Log(L"FAULT in %s - Vela switched itself off until Explorer restarts", where);
}

bool Active() { return g_started.load(std::memory_order_acquire) && !g_faulted.load(std::memory_order_relaxed); }

// ---------------------------------------------------------------------------
// Helpers.
// ---------------------------------------------------------------------------
const Colors& C() { return GetConfig().colors; }

bool SystemUsesDarkApps() {
    DWORD value = 1, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return false;
    return value == 0;
}

bool HighContrastOn() {
    HIGHCONTRASTW hc = {sizeof(hc)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

bool DarkWanted() {
    const Config& cfg = GetConfig();
    return cfg.enabled && cfg.darkDialogs && SystemUsesDarkApps() && !HighContrastOn();
}

void AllowDark(HWND hwnd) {
    if (pAllowDarkModeForWindow) pAllowDarkModeForWindow(hwnd, TRUE);
}

HBRUSH LayerBrush(DWORD_PTR layer) { return layer == LayerSurface ? g_brSurface : g_brBackground; }
COLORREF LayerColor(DWORD_PTR layer) { return layer == LayerSurface ? C().surface : C().background; }

bool ClassIs(const wchar_t* cls, const wchar_t* name) { return _wcsicmp(cls, name) == 0; }

int Luma(COLORREF c) { return (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000; }

// The real system palette, even inside a dark system-color scope.
COLORREF RealSysColor(int index) { return oGetSysColor ? oGetSysColor(index) : GetSysColor(index); }
HBRUSH RealSysBrush(int index) { return oGetSysColorBrush ? oGetSysColorBrush(index) : GetSysColorBrush(index); }

// True when a WM_CTLCOLOR* answer is Windows' default (system color or the
// theme's dialog texture) rather than a brush the dialog chose on purpose.
bool IsDefaultBrush(HBRUSH brush) {
    if (!brush) return true;
    if (reinterpret_cast<UINT_PTR>(brush) <= 64) return true;  // (HBRUSH)(COLOR_x + 1)
    if (brush == g_brBackground || brush == g_brSurface || brush == g_brControl) return true;
    if (brush == RealSysBrush(COLOR_BTNFACE) || brush == RealSysBrush(COLOR_WINDOW) ||
        brush == RealSysBrush(COLOR_3DFACE))
        return true;
    LOGBRUSH lb = {};
    if (GetObjectW(brush, sizeof(lb), &lb) == sizeof(lb)) {
        if (lb.lbStyle == BS_PATTERN || lb.lbStyle == BS_DIBPATTERN || lb.lbStyle == BS_DIBPATTERNPT)
            return true;  // tab-page texture from the theme
        if (lb.lbStyle == BS_SOLID &&
            (lb.lbColor == RealSysColor(COLOR_BTNFACE) || lb.lbColor == RealSysColor(COLOR_WINDOW)))
            return true;
    }
    return false;
}

bool IsDefaultTextColor(COLORREF c) {
    return c == RealSysColor(COLOR_WINDOWTEXT) || c == RealSysColor(COLOR_BTNTEXT) || c == RGB(0, 0, 0);
}

// ---------------------------------------------------------------------------
// Tab strip painting (Windows has no dark theme for SysTabControl32).
// ---------------------------------------------------------------------------
void PaintTabs(HWND hwnd, HDC target) {
    RECT client;
    GetClientRect(hwnd, &client);
    const int w = client.right - client.left, h = client.bottom - client.top;
    if (w <= 0 || h <= 0) return;

    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, w, h);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);

    FillRect(dc, &client, g_brBackground);

    const int count = TabCtrl_GetItemCount(hwnd);
    const int sel = TabCtrl_GetCurSel(hwnd);

    // The pane starts right under the lowest row of tabs.
    int paneTop = 0;
    for (int i = 0; i < count; ++i) {
        RECT r;
        if (TabCtrl_GetItemRect(hwnd, i, &r) && r.bottom > paneTop) paneTop = r.bottom;
    }
    RECT pane = client;
    pane.top = paneTop;
    FillRect(dc, &pane, g_brSurface);
    FrameRect(dc, &pane, g_brBorder);

    HFONT font = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
    HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
    HGDIOBJ oldPen = SelectObject(dc, g_penBorder);
    SetBkMode(dc, TRANSPARENT);
    const bool enabled = IsWindowEnabled(hwnd) != FALSE;

    for (int pass = 0; pass < 2; ++pass) {  // selected tab last, on top
        for (int i = 0; i < count; ++i) {
            const bool selected = (i == sel);
            if ((pass == 0) == selected) continue;

            RECT r;
            if (!TabCtrl_GetItemRect(hwnd, i, &r)) continue;
            if (selected) {
                InflateRect(&r, 2, 0);
                r.top -= 2;
                r.bottom = paneTop + 1;  // merge into the pane
                FillRect(dc, &r, g_brSurface);
                MoveToEx(dc, r.left, r.bottom - 1, nullptr);
                LineTo(dc, r.left, r.top);
                LineTo(dc, r.right - 1, r.top);
                LineTo(dc, r.right - 1, r.bottom);
            }

            wchar_t text[256] = {};
            TCITEMW item = {};
            item.mask = TCIF_TEXT;
            item.pszText = text;
            item.cchTextMax = 255;
            TabCtrl_GetItem(hwnd, i, &item);

            SetTextColor(dc, !enabled ? C().disabledText : (selected ? C().text : C().text));
            RECT tr = r;
            if (!selected) {
                // Dim unselected tabs slightly so the active one stands out.
                COLORREF t = C().text, b = C().background;
                SetTextColor(dc, enabled ? RGB((GetRValue(t) * 3 + GetRValue(b)) / 4,
                                                (GetGValue(t) * 3 + GetGValue(b)) / 4,
                                                (GetBValue(t) * 3 + GetBValue(b)) / 4)
                                         : C().disabledText);
            }
            DrawTextW(dc, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_HIDEPREFIX | DT_END_ELLIPSIS);
        }
    }

    SelectObject(dc, oldPen);
    if (font) SelectObject(dc, oldFont);
    BitBlt(target, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

// ---------------------------------------------------------------------------
// Control subclass: buttons (caption scope), tab strips, list views.
// ---------------------------------------------------------------------------
struct ButtonScope {
    int prevDepth;
    HWND prevHwnd;
    explicit ButtonScope(HWND hwnd) : prevDepth(t_buttonDepth), prevHwnd(t_buttonHwnd) {
        ++t_buttonDepth;
        t_buttonHwnd = hwnd;
    }
    ~ButtonScope() {
        t_buttonDepth = prevDepth;
        t_buttonHwnd = prevHwnd;
    }
};

bool DarkSysColor(int index, COLORREF* color, HBRUSH* brush);

// Controls whose window class says "erase with a system color" are erased by
// Windows straight from the system palette, which no hook sees. Do it here.
bool GenericEraseSafe(HWND hwnd, HDC dc) {
    __try {
        HBRUSH classBrush = reinterpret_cast<HBRUSH>(GetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND));
        if (!classBrush || !dc) return false;
        int index = -1;
        const UINT_PTR raw = reinterpret_cast<UINT_PTR>(classBrush);
        if (raw >= 1 && raw <= 31)
            index = static_cast<int>(raw - 1);  // (HBRUSH)(COLOR_x + 1)
        else if (classBrush == RealSysBrush(COLOR_WINDOW))
            index = COLOR_WINDOW;
        else if (classBrush == RealSysBrush(COLOR_BTNFACE))
            index = COLOR_BTNFACE;
        COLORREF color;
        HBRUSH brush = nullptr;
        if (index < 0 || !DarkSysColor(index, &color, &brush) || !brush) return false;
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(dc, &rc, brush);
        return true;
    } __except (FaultFilter(GetExceptionInformation())) {
        OnFault(L"custom control background");
    }
    return false;
}

struct SysColorScope {
    SysColorScope() { ++t_sysColorDepth; }
    ~SysColorScope() { --t_sysColorDepth; }
};

bool TabMessageSafe(HWND hwnd, UINT msg, WPARAM wp, LRESULT* result) {
    __try {
        switch (msg) {
            case WM_ERASEBKGND:
                *result = 1;
                return true;
            case WM_PAINT: {
                PAINTSTRUCT ps;
                HDC dc = BeginPaint(hwnd, &ps);
                if (dc) PaintTabs(hwnd, dc);
                EndPaint(hwnd, &ps);
                *result = 0;
                return true;
            }
            case WM_PRINTCLIENT:
                PaintTabs(hwnd, reinterpret_cast<HDC>(wp));
                *result = 0;
                return true;
        }
    } __except (FaultFilter(GetExceptionInformation())) {
        OnFault(L"tab painting");
    }
    return false;
}

bool ListViewNotifySafe(HWND hwnd, LPARAM lp, LRESULT* result) {
    __try {
        auto* hdr = reinterpret_cast<NMHDR*>(lp);
        if (!hdr || hdr->code != NM_CUSTOMDRAW || hdr->hwndFrom != ListView_GetHeader(hwnd)) return false;
        auto* cd = reinterpret_cast<NMCUSTOMDRAW*>(lp);
        if (cd->dwDrawStage == CDDS_PREPAINT) {
            *result = CDRF_NOTIFYITEMDRAW;
            return true;
        }
        if (cd->dwDrawStage == CDDS_ITEMPREPAINT) {
            SetTextColor(cd->hdc, IsWindowEnabled(hwnd) ? C().text : C().disabledText);
            *result = CDRF_DODEFAULT;
            return true;
        }
    } __except (FaultFilter(GetExceptionInformation())) {
        OnFault(L"list header painting");
    }
    return false;
}

LRESULT CALLBACK ControlSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR kind) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, ControlSubclassProc, id);
        RemovePropW(hwnd, kPropControl);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (!Active()) return DefSubclassProc(hwnd, msg, wp, lp);

    switch (kind) {
        case KindButton: {
            ButtonScope scope(hwnd);
            return DefSubclassProc(hwnd, msg, wp, lp);
        }
        case KindTab: {
            LRESULT r = 0;
            if (TabMessageSafe(hwnd, msg, wp, &r)) return r;
            if (msg == TCM_SETCURSEL || msg == WM_SIZE) InvalidateRect(hwnd, nullptr, FALSE);
            return DefSubclassProc(hwnd, msg, wp, lp);
        }
        case KindListView: {
            LRESULT r = 0;
            if (msg == WM_NOTIFY && ListViewNotifySafe(hwnd, lp, &r)) return r;
            return DefSubclassProc(hwnd, msg, wp, lp);
        }
        case KindGeneric: {
            if (msg == WM_ERASEBKGND && GenericEraseSafe(hwnd, reinterpret_cast<HDC>(wp))) return 1;
            SysColorScope scope;
            return DefSubclassProc(hwnd, msg, wp, lp);
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void SubclassControl(HWND hwnd, ControlKind kind) {
    if (GetPropW(hwnd, kPropControl)) return;
    if (SetWindowSubclass(hwnd, ControlSubclassProc, kControlSubclassId, kind))
        SetPropW(hwnd, kPropControl, reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(kind)));
}

// Controls that already look right (they ask the dialog for colors) or that
// Vela must not touch (DirectUI and hosting windows).
bool IsLeftAloneClass(const wchar_t* cls) {
    static const wchar_t* const kLeaveAlone[] = {
        WC_STATICW, L"SysLink", L"CtrlNotifySink", L"NativeHWNDHost",
        PROGRESS_CLASSW, ANIMATE_CLASSW, L"ToolbarWindow32", L"ReBarWindow32", L"#32770",
    };
    for (const wchar_t* name : kLeaveAlone)
        if (ClassIs(cls, name)) return true;
    // DirectUI surfaces (e.g. the Previous Versions list) build their colors
    // from the system palette; the dark palette scope is an experiment there.
    if (ClassIs(cls, L"DirectUIHWND")) return !GetConfig().experimentalDirectUI;
    return false;
}

// Applies (or re-applies) dark theming to one control inside a marked dialog.
void ApplyControl(HWND hwnd, const wchar_t* cls) {
    const LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    const Colors& c = C();

    if (ClassIs(cls, WC_BUTTONW)) {
        if ((style & BS_TYPEMASK) == BS_OWNERDRAW) return;
        AllowDark(hwnd);
        SetWindowTheme(hwnd, L"Explorer", nullptr);
        SubclassControl(hwnd, KindButton);
    } else if (ClassIs(cls, WC_EDITW)) {
        AllowDark(hwnd);
        SetWindowTheme(hwnd, L"CFD", nullptr);
    } else if (ClassIs(cls, WC_COMBOBOXW) || ClassIs(cls, WC_COMBOBOXEXW)) {
        AllowDark(hwnd);
        SetWindowTheme(hwnd, L"CFD", nullptr);
        COMBOBOXINFO ci = {sizeof(ci)};
        if (GetComboBoxInfo(hwnd, &ci) && ci.hwndList) {
            AllowDark(ci.hwndList);
            SetWindowTheme(ci.hwndList, L"Explorer", nullptr);
        }
    } else if (ClassIs(cls, WC_LISTBOXW)) {
        AllowDark(hwnd);
        SetWindowTheme(hwnd, L"Explorer", nullptr);
    } else if (ClassIs(cls, WC_LISTVIEWW)) {
        AllowDark(hwnd);
        SetWindowTheme(hwnd, L"Explorer", nullptr);
        ListView_SetBkColor(hwnd, c.control);
        ListView_SetTextBkColor(hwnd, c.control);
        ListView_SetTextColor(hwnd, c.text);
        if (HWND header = ListView_GetHeader(hwnd)) {
            AllowDark(header);
            SetWindowTheme(header, L"ItemsView", nullptr);
        }
        SubclassControl(hwnd, KindListView);
        InvalidateRect(hwnd, nullptr, TRUE);
    } else if (ClassIs(cls, WC_HEADERW)) {
        AllowDark(hwnd);
        SetWindowTheme(hwnd, L"ItemsView", nullptr);
    } else if (ClassIs(cls, WC_TREEVIEWW)) {
        AllowDark(hwnd);
        SetWindowTheme(hwnd, L"Explorer", nullptr);
        TreeView_SetBkColor(hwnd, c.control);
        TreeView_SetTextColor(hwnd, c.text);
        InvalidateRect(hwnd, nullptr, TRUE);
    } else if (ClassIs(cls, WC_TABCONTROLW)) {
        SubclassControl(hwnd, KindTab);
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (ClassIs(cls, WC_SCROLLBARW) || ClassIs(cls, UPDOWN_CLASSW) || ClassIs(cls, TRACKBAR_CLASSW)) {
        AllowDark(hwnd);
        SetWindowTheme(hwnd, L"Explorer", nullptr);
    } else if (!IsLeftAloneClass(cls)) {
        // A custom control Vela has no specific recipe for: let it paint with
        // a dark system palette.
        AllowDark(hwnd);
        if (style & (WS_VSCROLL | WS_HSCROLL)) SetWindowTheme(hwnd, L"Explorer", nullptr);  // dark scroll bars
        SubclassControl(hwnd, KindGeneric);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    }
}

// ---------------------------------------------------------------------------
// Dialog subclass.
// ---------------------------------------------------------------------------
BOOL CALLBACK ReapplyChild(HWND child, LPARAM) {
    wchar_t cls[64] = {};
    if (!GetClassNameW(child, cls, 64)) return TRUE;
    if (ClassIs(cls, L"#32770")) {
        EnableThemeDialogTexture(child, ETDT_DISABLE);
        return TRUE;
    }
    ApplyControl(child, cls);
    return TRUE;
}

bool CtlColorSafe(UINT msg, HDC dc, HWND ctl, DWORD_PTR layer, LRESULT original, LRESULT* result) {
    __try {
        if (!IsDefaultBrush(reinterpret_cast<HBRUSH>(original))) return false;  // dialog chose its own
        const Colors& c = C();
        const bool disabled = ctl && !IsWindowEnabled(ctl);
        if (IsDefaultTextColor(GetTextColor(dc)) || disabled) SetTextColor(dc, disabled ? c.disabledText : c.text);
        if (msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX) {
            SetBkColor(dc, c.control);
            *result = reinterpret_cast<LRESULT>(g_brControl);
        } else {
            SetBkColor(dc, LayerColor(layer));
            *result = reinterpret_cast<LRESULT>(LayerBrush(layer));
        }
        return true;
    } __except (FaultFilter(GetExceptionInformation())) {
        OnFault(L"control colors");
    }
    return false;
}

bool EraseSafe(HWND hwnd, HDC dc, DWORD_PTR layer) {
    __try {
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(dc, &rc, LayerBrush(layer));
        return true;
    } __except (FaultFilter(GetExceptionInformation())) {
        OnFault(L"dialog background");
    }
    return false;
}

void AfterInitSafe(HWND hwnd) {
    __try {
        EnableThemeDialogTexture(hwnd, ETDT_DISABLE);
        EnumChildWindows(hwnd, ReapplyChild, 0);
    } __except (FaultFilter(GetExceptionInformation())) {
        OnFault(L"dialog setup");
    }
}

LRESULT CALLBACK DialogSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR layer) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, DialogSubclassProc, id);
        RemovePropW(hwnd, kPropDark);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (!Active()) return DefSubclassProc(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_CTLCOLORDLG:
            return reinterpret_cast<LRESULT>(LayerBrush(layer));
        case WM_ERASEBKGND:
            if (EraseSafe(hwnd, reinterpret_cast<HDC>(wp), layer)) return 1;
            break;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            LRESULT original = DefSubclassProc(hwnd, msg, wp, lp);
            LRESULT result = 0;
            if (CtlColorSafe(msg, reinterpret_cast<HDC>(wp), reinterpret_cast<HWND>(lp), layer, original, &result))
                return result;
            return original;
        }
        case WM_INITDIALOG: {
            // Some dialogs set their own control themes while initializing;
            // re-apply Vela's afterwards. Property pages build DirectUI content
            // here, so they get the dark palette while they do (experimental).
            LRESULT r;
            if (layer == LayerSurface && GetConfig().experimentalDirectUI) {
                SysColorScope scope;
                r = DefSubclassProc(hwnd, msg, wp, lp);
            } else {
                r = DefSubclassProc(hwnd, msg, wp, lp);
            }
            AfterInitSafe(hwnd);
            return r;
        }
        case WM_SHOWWINDOW:
            if (wp) EnableThemeDialogTexture(hwnd, ETDT_DISABLE);
            break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void MarkDialog(HWND hwnd, Layer layer) {
    if (GetPropW(hwnd, kPropDark)) return;
    if (!SetWindowSubclass(hwnd, DialogSubclassProc, kDialogSubclassId, layer)) return;
    SetPropW(hwnd, kPropDark, reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(layer) + 1));
    AllowDark(hwnd);
    EnableThemeDialogTexture(hwnd, ETDT_DISABLE);
    if (!(GetWindowLongW(hwnd, GWL_STYLE) & WS_CHILD)) {
        BOOL on = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &on, sizeof(on));
    }
}

// ---------------------------------------------------------------------------
// Window creation hook.
// ---------------------------------------------------------------------------
void OnWindowCreated(HWND hwnd) {
    wchar_t cls[64] = {};
    if (!GetClassNameW(hwnd, cls, 64)) return;
    const LONG style = GetWindowLongW(hwnd, GWL_STYLE);

    if (ClassIs(cls, L"#32770")) {
        if (!(style & WS_CHILD)) {
            if (DarkWanted()) MarkDialog(hwnd, LayerBackground);
        } else {
            HWND root = GetAncestor(hwnd, GA_ROOT);
            if (root && root != hwnd && GetPropW(root, kPropDark)) MarkDialog(hwnd, LayerSurface);
        }
        return;
    }

    if (style & WS_CHILD) {
        HWND root = GetAncestor(hwnd, GA_ROOT);
        if (root && root != hwnd && GetPropW(root, kPropDark)) ApplyControl(hwnd, cls);
    }
}

void OnWindowCreatedSafe(HWND hwnd) {
    __try {
        OnWindowCreated(hwnd);
    } __except (FaultFilter(GetExceptionInformation())) {
        OnFault(L"window creation");
    }
}

HWND WINAPI Hook_NtUserCreateWindowEx(P a1, P a2, P a3, P a4, P a5, P a6, P a7, P a8, P a9, P a10, P a11,
                                      P a12, P a13, P a14, P a15, P a16, P a17, P a18, P a19, P a20) {
    HWND hwnd = oNtUserCreateWindowEx(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16,
                                      a17, a18, a19, a20);
    if (hwnd && Active()) OnWindowCreatedSafe(hwnd);
    return hwnd;
}

// ---------------------------------------------------------------------------
// Caption color for checkboxes, radio buttons and group boxes. Windows' dark
// button theme still draws these captions black; recolor them, but only while
// a Vela-themed button is painting.
// ---------------------------------------------------------------------------
bool CaptionColorFor(HTHEME theme, int part, int state, COLORREF* out) {
    if (t_buttonDepth <= 0 || !Active()) return false;
    if (part != BP_CHECKBOX && part != BP_RADIOBUTTON && part != BP_GROUPBOX) return false;
    if (t_buttonHwnd && !IsWindowEnabled(t_buttonHwnd)) {
        *out = C().disabledText;
        return true;
    }
    COLORREF themeColor = 0;
    if (SUCCEEDED(GetThemeColor(theme, part, state, TMT_TEXTCOLOR, &themeColor)) && Luma(themeColor) >= 128)
        return false;  // the theme already draws it light
    *out = C().text;
    return true;
}

bool CaptionColorForSafe(HTHEME theme, int part, int state, COLORREF* out) {
    __try {
        return CaptionColorFor(theme, part, state, out);
    } __except (FaultFilter(GetExceptionInformation())) {
        OnFault(L"caption color");
    }
    return false;
}

HRESULT WINAPI Hook_DrawThemeText(HTHEME theme, HDC dc, int part, int state, LPCWSTR text, int cch, DWORD flags,
                                  DWORD flags2, LPCRECT rect) {
    COLORREF color;
    if (rect && oDrawThemeTextEx && CaptionColorForSafe(theme, part, state, &color)) {
        RECT r = *rect;
        DTTOPTS opts = {};
        opts.dwSize = sizeof(opts);
        opts.dwFlags = DTT_TEXTCOLOR;
        opts.crText = color;
        return oDrawThemeTextEx(theme, dc, part, state, text, cch, flags, &r, &opts);
    }
    return oDrawThemeText(theme, dc, part, state, text, cch, flags, flags2, rect);
}

HRESULT WINAPI Hook_DrawThemeTextEx(HTHEME theme, HDC dc, int part, int state, LPCWSTR text, int cch,
                                    DWORD flags, LPRECT rect, const DTTOPTS* options) {
    COLORREF color;
    if ((!options || !(options->dwFlags & DTT_TEXTCOLOR)) && CaptionColorForSafe(theme, part, state, &color)) {
        DTTOPTS opts = {};
        if (options && options->dwSize >= sizeof(DWORD)) {
            const UINT copy = options->dwSize < sizeof(opts) ? options->dwSize : sizeof(opts);
            memcpy(&opts, options, copy);
        }
        opts.dwSize = sizeof(opts);
        opts.dwFlags |= DTT_TEXTCOLOR;
        opts.crText = color;
        return oDrawThemeTextEx(theme, dc, part, state, text, cch, flags, rect, &opts);
    }
    return oDrawThemeTextEx(theme, dc, part, state, text, cch, flags, rect, options);
}

// ---------------------------------------------------------------------------
// Dark system palette, only inside a SysColorScope.
// ---------------------------------------------------------------------------
bool DarkSysColor(int index, COLORREF* color, HBRUSH* brush) {
    const Colors& c = C();
    switch (index) {
        case COLOR_WINDOW:
            *color = c.control; *brush = g_brControl; return true;
        case COLOR_WINDOWTEXT:
        case COLOR_BTNTEXT:
            *color = c.text; *brush = g_brText; return true;
        case COLOR_BTNFACE:
            *color = c.surface; *brush = g_brSurface; return true;
        case COLOR_GRAYTEXT:
            *color = c.disabledText; *brush = g_brDisabledText; return true;
        case COLOR_3DHILIGHT:
        case COLOR_3DLIGHT:
        case COLOR_WINDOWFRAME:
            *color = c.border; *brush = g_brBorder; return true;
    }
    return false;
}

DWORD WINAPI Hook_GetSysColor(int index) {
    if (t_sysColorDepth > 0 && Active()) {
        COLORREF color;
        HBRUSH brush;
        if (DarkSysColor(index, &color, &brush)) return color;
    }
    return oGetSysColor(index);
}

HBRUSH WINAPI Hook_GetSysColorBrush(int index) {
    if (t_sysColorDepth > 0 && Active()) {
        COLORREF color;
        HBRUSH brush;
        if (DarkSysColor(index, &color, &brush) && brush) return brush;
    }
    return oGetSysColorBrush(index);
}

// ---------------------------------------------------------------------------
// Start-up.
// ---------------------------------------------------------------------------
bool CreateHook(void* target, void* detour, void** original, const wchar_t* name) {
    if (!target) {
        Log(L"Hook %s: function not found", name);
        return false;
    }
    MH_STATUS s = MH_CreateHook(target, detour, original);
    if (s != MH_OK) {
        Log(L"Hook %s: MH_CreateHook failed (%d)", name, static_cast<int>(s));
        return false;
    }
    return true;
}

void ResolveUxTheme() {
    HMODULE ux = GetModuleHandleW(L"uxtheme.dll");
    if (!ux) ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    pRefreshImmersiveColorPolicyState =
        reinterpret_cast<RefreshImmersiveColorPolicyState_t>(GetProcAddress(ux, MAKEINTRESOURCEA(104)));
    pAllowDarkModeForWindow = reinterpret_cast<AllowDarkModeForWindow_t>(GetProcAddress(ux, MAKEINTRESOURCEA(133)));
    pSetPreferredAppMode = reinterpret_cast<SetPreferredAppMode_t>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
    pFlushMenuThemes = reinterpret_cast<FlushMenuThemes_t>(GetProcAddress(ux, MAKEINTRESOURCEA(136)));
}

void StartEngine() {
    LoadConfig();
    const Config& cfg = GetConfig();
    Log(L"Vela %s starting in explorer.exe (Windows build %lu)", VELA_VERSION_W, GetBuildNumber());

    if (!cfg.enabled) {
        Log(L"Disabled in config.ini (Enabled=0)");
        return;
    }
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
        Log(L"Esc held while Explorer started - skipping Vela for this session");
        return;
    }
    if (GetBuildNumber() < 18362) {
        Log(L"Windows build too old (needs 18362 or newer)");
        return;
    }
    if (!GuardAllowsStart()) return;

    // Hooks and subclasses point into this DLL: never let COM unload it.
    HMODULE pinned = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&StartEngine), &pinned);

    ResolveUxTheme();
    const Colors& c = cfg.colors;
    g_brBackground = CreateSolidBrush(c.background);
    g_brSurface = CreateSolidBrush(c.surface);
    g_brControl = CreateSolidBrush(c.control);
    g_brBorder = CreateSolidBrush(c.border);
    g_penBorder = CreatePen(PS_SOLID, 1, c.border);
    g_brText = CreateSolidBrush(c.text);
    g_brDisabledText = CreateSolidBrush(c.disabledText);

    if (MH_Initialize() != MH_OK) {
        Log(L"MinHook failed to initialize - is another copy of Vela loaded?");
        return;
    }

    HMODULE win32u = GetModuleHandleW(L"win32u.dll");
    void* createWindow = win32u ? reinterpret_cast<void*>(GetProcAddress(win32u, "NtUserCreateWindowEx")) : nullptr;
    if (!CreateHook(createWindow, reinterpret_cast<void*>(&Hook_NtUserCreateWindowEx),
                    reinterpret_cast<void**>(&oNtUserCreateWindowEx), L"NtUserCreateWindowEx")) {
        MH_Uninitialize();
        Log(L"Cannot watch window creation; Vela stays off");
        return;
    }

    HMODULE ux = GetModuleHandleW(L"uxtheme.dll");
    if (ux) {
        void* dtt = reinterpret_cast<void*>(GetProcAddress(ux, "DrawThemeText"));
        void* dttEx = reinterpret_cast<void*>(GetProcAddress(ux, "DrawThemeTextEx"));
        // DrawThemeText needs DrawThemeTextEx's trampoline, so hook both or neither.
        if (dtt && dttEx &&
            CreateHook(dttEx, reinterpret_cast<void*>(&Hook_DrawThemeTextEx), reinterpret_cast<void**>(&oDrawThemeTextEx),
                       L"DrawThemeTextEx")) {
            if (!CreateHook(dtt, reinterpret_cast<void*>(&Hook_DrawThemeText), reinterpret_cast<void**>(&oDrawThemeText),
                            L"DrawThemeText")) {
                MH_RemoveHook(dttEx);
                oDrawThemeTextEx = nullptr;
            }
        }
    }

    // Dark system palette for custom controls (hook both or neither).
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        void* gsc = reinterpret_cast<void*>(GetProcAddress(user32, "GetSysColor"));
        void* gscb = reinterpret_cast<void*>(GetProcAddress(user32, "GetSysColorBrush"));
        if (gsc && gscb &&
            CreateHook(gsc, reinterpret_cast<void*>(&Hook_GetSysColor), reinterpret_cast<void**>(&oGetSysColor),
                       L"GetSysColor")) {
            if (!CreateHook(gscb, reinterpret_cast<void*>(&Hook_GetSysColorBrush),
                            reinterpret_cast<void**>(&oGetSysColorBrush), L"GetSysColorBrush")) {
                MH_RemoveHook(gsc);
                oGetSysColor = nullptr;
            }
        }
    }

    MH_STATUS enable = MH_EnableHook(MH_ALL_HOOKS);
    if (enable != MH_OK) {
        Log(L"MH_EnableHook failed (%d); Vela stays off", static_cast<int>(enable));
        MH_Uninitialize();
        return;
    }

    if (cfg.darkMenus && pSetPreferredAppMode) {
        pSetPreferredAppMode(AppModeAllowDark);
        if (pRefreshImmersiveColorPolicyState) pRefreshImmersiveColorPolicyState();
        if (pFlushMenuThemes) pFlushMenuThemes();
    }

    g_started.store(true, std::memory_order_release);
    GuardArmStableTimer();
    Log(L"Vela active (dark mode now: %s, caption hooks: %s, palette hooks: %s)", DarkWanted() ? L"on" : L"off",
        oDrawThemeText ? L"yes" : L"no", oGetSysColorBrush ? L"yes" : L"no");
}

void StartEngineSafe() {
    __try {
        StartEngine();
    } __except (FaultFilter(GetExceptionInformation())) {
        OnFault(L"start-up");
    }
}

}  // namespace

void EnsureStarted() {
    if (!IsExplorerProcess()) return;
    if (g_startAttempted.exchange(true)) return;
    StartEngineSafe();
}

bool EngineStarted() { return g_started.load(std::memory_order_acquire); }

}  // namespace vela
