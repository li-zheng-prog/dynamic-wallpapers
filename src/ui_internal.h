// ============================================================================
// ui_internal.h - Shared UI IDs, messages, timers, and geometry helpers.
// ============================================================================
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace dw::ui_detail {

inline constexpr wchar_t kRailOverlayClass[] = L"DynamicWallpapersRailOverlay";
inline constexpr wchar_t kToastClass[] = L"DynamicWallpapersToast";
inline constexpr wchar_t kPlacementRegKey[] = L"Software\\Dynamic Wallpapers";

// Window & navigation command IDs
inline constexpr UINT ID_WIN_MIN = 2001;
inline constexpr UINT ID_WIN_MAX = 2002;
inline constexpr UINT ID_WIN_CLOSE = 2003;
inline constexpr UINT ID_NAV_THEMES = 2010;
inline constexpr UINT ID_NAV_SETTINGS = 2011;

// Themes page command IDs
inline constexpr UINT ID_BTN_OPEN_FOLDER = 2101;
inline constexpr UINT ID_BTN_ADD_THEME = 2102;
inline constexpr UINT ID_BTN_EMPTY_ADD = 2103;
inline constexpr UINT ID_CARD_BASE = 3000;
inline constexpr UINT ID_CARD_RENAME_BASE = 4000;
inline constexpr UINT ID_CARD_DELETE_BASE = 5000;
inline constexpr int kMaxCardSpan = 900;

// M4/M5 Settings command IDs
inline constexpr UINT ID_SETTINGS_RAIL_LEFT = 6000;
inline constexpr UINT ID_SETTINGS_RAIL_RIGHT = 6001;
inline constexpr UINT ID_SETTINGS_RAIL_BOTTOM = 6002;
inline constexpr UINT ID_SETTINGS_THEME_SYS = 6010;
inline constexpr UINT ID_SETTINGS_THEME_LIGHT = 6011;
inline constexpr UINT ID_SETTINGS_THEME_DARK = 6012;

inline constexpr UINT ID_SETTINGS_BACKDROP_SOLID = 6015;
inline constexpr UINT ID_SETTINGS_BACKDROP_MICA = 6016;
inline constexpr UINT ID_SETTINGS_BACKDROP_ACRYLIC = 6017;

inline constexpr UINT ID_SETTINGS_BACK = 6020;
inline constexpr UINT ID_SETTINGS_OPEN_PALETTE = 6021;
inline constexpr UINT ID_SETTINGS_OPEN_FONTS = 6022;

inline constexpr UINT ID_SETTINGS_SWITCH_SCHEDULE = 6030;
inline constexpr UINT ID_SETTINGS_SWITCH_SYSTEM = 6031;
inline constexpr UINT ID_SETTINGS_DAY_DEC = 6032;
inline constexpr UINT ID_SETTINGS_DAY_INC = 6033;
inline constexpr UINT ID_SETTINGS_NIGHT_DEC = 6034;
inline constexpr UINT ID_SETTINGS_NIGHT_INC = 6035;

inline constexpr UINT ID_SETTINGS_LANG_SYS = 6050;
inline constexpr UINT ID_SETTINGS_LANG_ZH = 6051;
inline constexpr UINT ID_SETTINGS_LANG_EN = 6052;

inline constexpr UINT ID_SETTINGS_AUTO_SWITCH = 6060;
inline constexpr UINT ID_SETTINGS_START_ON_BOOT = 6061;
inline constexpr UINT ID_SETTINGS_MINIMIZE_TO_TRAY = 6062;
inline constexpr UINT ID_SETTINGS_ZERO_RESIDENT = 6063;

inline constexpr UINT ID_SETTINGS_ACCENT_BASE = 6100; // 6100..6106

inline constexpr UINT ID_SETTINGS_FONT_RESET = 6200;
inline constexpr UINT ID_SETTINGS_FONT_SEARCH = 6201;
inline constexpr UINT ID_SETTINGS_FONT_SEARCH_CLEAR = 6202;
inline constexpr UINT ID_SETTINGS_FONT_CAT_BASE = 6210; // 6210..6211
inline constexpr UINT ID_SETTINGS_FONT_ITEM_BASE = 6300; // 6300=System Default, 6301+=catalog items

// Context menu IDs
inline constexpr UINT ID_CTX_APPLY = 7001;
inline constexpr UINT ID_CTX_RENAME = 7002;
inline constexpr UINT ID_CTX_OPEN_FOLDER = 7003;
inline constexpr UINT ID_CTX_DELETE = 7004;

// Custom window messages
inline constexpr UINT WM_THUMB_READY = WM_APP + 20;
inline constexpr UINT WM_AUTOSTART_READY = WM_APP + 21;

// Timers
inline constexpr UINT_PTR TIMER_TOAST = 101;
inline constexpr UINT_PTR TIMER_RAIL_ANIM = 102;
inline constexpr UINT_PTR TIMER_RAIL_COLLAPSE = 103;
inline constexpr UINT_PTR TIMER_PAGE_ANIM = 104;
inline constexpr UINT_PTR TIMER_WS_SCROLL_ANIM = 105;
inline constexpr UINT_PTR TIMER_WS_SCROLL_SMOOTH = 106;
inline constexpr UINT_PTR TIMER_SETTINGS_SEG = 110;
inline constexpr UINT_PTR TIMER_SETTINGS_ANIM = 110;
inline constexpr UINT_PTR TIMER_SETTINGS_SUBPAGE = 111;
inline constexpr UINT_PTR TIMER_SETTINGS_SCROLL_SMOOTH = 112;
inline constexpr UINT_PTR TIMER_FONT_SEARCH_CARET = 113;
inline constexpr UINT_PTR TIMER_EVICT_THUMBS = 114;
inline constexpr UINT_PTR TIMER_UI_STATE_ANIM = 115;

// DWM constants (explicit values so MinGW headers never gate Win11 22H2 attributes)
inline constexpr DWORD kDwmUseImmersiveDarkMode = 20;
inline constexpr DWORD kDwmWindowCornerPreference = 33;
inline constexpr DWORD kDwmBorderColor = 34;
inline constexpr DWORD kDwmCaptionColor = 35;
inline constexpr DWORD kDwmTextColor = 36;
inline constexpr DWORD kDwmSystemBackdropType = 38;
inline constexpr DWORD kDwmMicaEffect = 1029;
inline constexpr DWORD kDwmCornerRound = 2;
inline constexpr DWORD kDwmBackdropNone = 1;
inline constexpr DWORD kDwmBackdropMainWindow = 2;
inline constexpr DWORD kDwmBackdropTransientWindow = 3;
inline constexpr COLORREF kDwmColorDefault = 0xFFFFFFFFu;

// Layout tokens (96 DPI dp)
inline constexpr int kTopBarHeightDp = 32;
inline constexpr int kTopBarCompactHeightDp = 32;
inline constexpr int kPanelGapDp = 12;
inline constexpr int kCompactPanelGapDp = 8;
inline constexpr int kWorkspaceMaxWidthDp = 1060;
inline constexpr int kMinClientWidthDp = 560;
inline constexpr int kMinClientHeightDp = 440;

inline bool ptIn(const RECT& r, int x, int y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

inline bool rectsIntersect(const RECT& a, const RECT& b) {
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

inline RECT centeredSquareRect(const RECT& bounds, int size) {
    const int cx = (bounds.left + bounds.right) / 2;
    const int cy = (bounds.top + bounds.bottom) / 2;
    const int half = size / 2;
    return RECT{cx - half, cy - half, cx - half + size, cy - half + size};
}

inline int metricsForDpi(int index, UINT dpi) {
    using FnGetSystemMetricsForDpi = int (WINAPI*)(int, UINT);
    static FnGetSystemMetricsForDpi fn = []() -> FnGetSystemMetricsForDpi {
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        if (!u32) return nullptr;
        FARPROC raw = GetProcAddress(u32, "GetSystemMetricsForDpi");
        FnGetSystemMetricsForDpi out = nullptr;
        if (raw) std::memcpy(&out, &raw, sizeof(out));
        return out;
    }();
    if (fn) return fn(index, dpi);
    return MulDiv(GetSystemMetrics(index), static_cast<int>(dpi), 96);
}

inline std::wstring trimStr(const std::wstring& s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == L' ' || s[b] == L'\t' || s[b] == L'\r' || s[b] == L'\n')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t' || s[e - 1] == L'\r' || s[e - 1] == L'\n')) --e;
    return s.substr(b, e - b);
}

} // namespace dw::ui_detail
