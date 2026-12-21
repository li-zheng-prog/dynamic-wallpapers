// ============================================================================
// daemon_main.cpp - Pure Win32, zero-STL, single-thread background daemon.
//
// P1 Architecture:
//   - Zero STL / zero libstdc++ / zero libwinpthread (~30-60 KB binary).
//   - Static PE imports: KERNEL32.dll, USER32.dll, ADVAPI32.dll only.
//   - Single-thread MsgWaitForMultipleObjectsEx main loop (0 scheduler thread).
//   - On-demand short-lived 64 KB stack worker for IDesktopWallpaper COM apply.
//   - Lazy shell32/ole32/oleaut32 loading + pure BMP micro tray icon (0 WIC).
//   - ImmDisableIME(-1) at entry (0 MSCTF), no ComCtl manifest (0 uxtheme).
//   - Win11 EcoQoS efficiency mode + automatic idle Working Set trimming.
//   - Fullscreen game/presentation avoidance via SHQueryUserNotificationState.
// ============================================================================
#include "daemon_win32.h"
#include "resource.h"

#ifdef DW_DAEMON_UNIT_TEST
bool TestDaemonSystemUsesDarkMode();
void TestDaemonNotifyUiStateSync();
bool TestDaemonLaunchOrShowUi(const wchar_t* extraArgs);
bool TestDaemonTryAddTrayIcon();
bool TestDaemonIsDesktopShellReady();
DWORD TestDaemonApplyBackoffMs(size_t attempt);
bool TestDaemonIsFullscreenActive();
void TestDaemonLoadConfig(dwd::DwConfig& out);
void TestDaemonSaveConfig(const dwd::DwConfig& cfg);
bool TestDaemonApplyWallpaper(const wchar_t* image, int style);
bool TestDaemonReadWallpaperSnapshot(dwd::DwArray<dwd::DwMonitorWallpaper>& out);
dwd::DwStr TestDaemonCurrentWallpaperPath();
void TestDaemonScanThemes(dwd::DwArray<dwd::DwThemeInfo>& out);
bool TestDaemonResolveFastThemePair(const dwd::DwConfig& cfg, dwd::DwStr& outDay, dwd::DwStr& outNight);
#endif

namespace {

using namespace dwd;

constexpr wchar_t kAppDisplay[] = L"Dynamic Wallpapers";
constexpr wchar_t kLegacyDisplay[] = L"TimeWall";
constexpr wchar_t kLegacyChineseDisplay[] = L"\u58c1\u7eb8\u968f\u65f4\u95f4\u53d8\u5316";
constexpr wchar_t kShellIconFile[] = L"DynamicWallpapers-logo-v5.ico";
constexpr wchar_t kUiExeName[] = L"DynamicWallpapersUI.exe";
constexpr wchar_t kSetupWindowClass[] = L"DynamicWallpapersSetupWindow";
constexpr wchar_t kHelperWindowClass[] = L"DynamicWallpapersHelperWindow";
constexpr wchar_t kPersonalizeSubKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

constexpr UINT kTrayIconId = 1u;
constexpr UINT kTrayCallbackMsg = WM_APP + 2;
constexpr UINT kQuitMsg = WM_APP + 3;
constexpr UINT kApplyAsyncDoneMsg = WM_APP + 20;
constexpr UINT kScheduleFiredMsg = WM_APP + 21;
constexpr UINT kPersonalizeChangedMsg = WM_APP + 22;
constexpr UINT kIpcExecMsg = WM_APP + 23;
constexpr UINT kFullscreenCheckMsg = WM_APP + 24;
constexpr UINT kSnapshotAsyncDoneMsg = WM_APP + 25;

constexpr UINT_PTR kTimerWallpaper = 1;
constexpr UINT_PTR kTimerAutostartMigrate = 2;
constexpr UINT_PTR kTimerTrayRetry = 3;
constexpr UINT_PTR kTimerIdleTrim = 4;
constexpr UINT_PTR kTimerFullscreenCheck = 5;
constexpr UINT_PTR kTimerWarmup = 6;

constexpr DWORD kTrayRetryBackoffMs[] = {100, 250, 500, 1000, 2000, 4000};
constexpr ULONGLONG kTrayRetryMaxWindowMs = 60000;

constexpr DWORD kColdBootApplyBackoffMs[] = {0, 50, 100, 150, 250, 500, 1000, 2000, 3000, 5000, 8000};
constexpr size_t kColdBootApplyAttemptCount =
    sizeof(kColdBootApplyBackoffMs) / sizeof(kColdBootApplyBackoffMs[0]);

constexpr ULONGLONG kBootGracePeriodMs = 45000;
constexpr DWORD kIdleTrimDelayMs = 30000;
constexpr ULONGLONG kComReleaseIdleMs = 60000;
constexpr DWORD kFullscreenPollMs = 5000;
constexpr SIZE_T kApplyWorkerStackBytes = 64u * 1024u;

enum TrayMenuCmd {
    IDM_SHOW_UI = 1,
    IDM_APPLY_NOW = 2,
    IDM_TOGGLE_AUTO_SWITCH = 3,
    IDM_TOGGLE_AUTOSTART = 4,
    IDM_QUIT = 9,
    IDM_APPEARANCE_BASE = 11, // 11=System, 12=Light, 13=Dark
    IDM_SWITCHMODE_BASE = 21, // 21=Schedule, 22=System theme
};

struct DaemonState {
    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    HANDLE daemonMutex = nullptr;
    UINT taskbarCreatedMsg = 0;

    DwConfig cfg;
    bool appChinese = false;
    int simulateHour = -1;

    DwWallpaperTracker wallpaper;
    DwStr activeDayImg;
    DwStr activeNightImg;
    DwStr appliedImage;
    int appliedStyle = -1;
    bool readingWallpaper = false;
    bool applyingWallpaper = false;
    bool recheckAfterApply = false;
    ULONGLONG processStartTick = 0;
    ULONGLONG lastApplyTick = 0;

    // Dual-key Personalize theme cache (AppsUseLightTheme, SystemUsesLightTheme).
    int lastAppsLight = -1;
    int lastSysLight = -1;
    bool hasLastThemePair = false;
    bool lastResolvedDark = false;

    HICON trayIcon = nullptr;
    bool trayAdded = false;
    unsigned trayRetryAttempt = 0;
    ULONGLONG trayRetryStartedMs = 0;
    bool trayRetryTimerActive = false;

    // Opt-in cold-boot diagnostic trace (--boot-trace / DW_BOOT_TRACE=1 / BootTrace=1).
    bool traceEnabled = false;
    HANDLE traceFile = INVALID_HANDLE_VALUE;
    CRITICAL_SECTION traceLock{};
    bool traceLockInit = false;
    LARGE_INTEGER traceFreq{};
    LARGE_INTEGER traceT0{};
    bool traceTrayLogged = false;
    bool traceWallpaperLogged = false;

    // Single-thread event-driven scheduler handles (waited in MsgWaitForMultipleObjectsEx).
    HANDLE waitableTimer = nullptr;
    HKEY personalizeKey = nullptr;
    HANDLE personalizeEvent = nullptr;
    bool personalizeWatchArmed = false;

    // On-demand short-lived wallpaper apply & snapshot worker (0 threads while idle).
    CRITICAL_SECTION applyLock{};
    bool applyLockInit = false;
    HANDLE applyCancelEvent = nullptr;
    HANDLE applyStopEvent = nullptr;
    HANDLE applyWakeEvent = nullptr;
    HANDLE applyThread = nullptr;
    bool applyWorkerRunning = false;
    bool hasPendingApply = false;
    DwStr pendingApplyImage;
    int pendingApplyStyle = 4;
    ULONGLONG pendingApplyGen = 0;
    DwArray<DwMonitorWallpaper> postApplySnapshot;
    bool hasPostApplySnapshot = false;
    ULONGLONG postApplySnapshotGen = 0;
    bool pendingSnapshotRead = false;
    ULONGLONG pendingSnapshotGen = 0;
    bool pendingSnapshotFollowApply = false;
    DwArray<DwMonitorWallpaper> asyncSnapshot;
    bool asyncSnapshotOk = false;
    ULONGLONG asyncSnapshotGen = 0;
    bool asyncSnapshotFollowApply = false;

    // One-shot cold-boot background warmup worker (0 threads while idle).
    bool warmupDone = false;
    HANDLE warmupThread = nullptr;
    DwStr warmupPrefetchImg;

    // Fullscreen game/presentation deferral state.
    bool deferredFullscreenApply = false;
    HWINEVENTHOOK fgEventHook = nullptr;

    // Efficiency mode & idle trim state.
    bool efficiencyModeActive = false;
    bool idleTrimTimerActive = false;

    // Deferred IPC execution queue (keeps WM_COPYDATA return non-blocking).
    CRITICAL_SECTION ipcLock{};
    bool ipcLockInit = false;
    DwArray<DwIpcMessage> pendingIpc;

    DwStr uiLaunchArgs;
};

DaemonState g_daemon;

// ---------------------------------------------------------------------------
// Config / wallpaper hook wrappers (live vs DW_DAEMON_UNIT_TEST)
// ---------------------------------------------------------------------------
void DaemonLoadConfig(DwConfig& out) {
#ifdef DW_DAEMON_UNIT_TEST
    TestDaemonLoadConfig(out);
#else
    LoadConfigFromFile(ConfigPath().c_str(), out);
#endif
}

void DaemonSaveConfig(const DwConfig& c) {
#ifdef DW_DAEMON_UNIT_TEST
    TestDaemonSaveConfig(c);
#else
    SaveConfigToFile(c, ConfigPath().c_str());
#endif
}

bool DaemonApplyWallpaper(const wchar_t* image, int style) {
#ifdef DW_DAEMON_UNIT_TEST
    return TestDaemonApplyWallpaper(image, style);
#else
    return ApplyWallpaperDyn(image, style);
#endif
}

bool DaemonReadWallpaperSnapshot(DwArray<DwMonitorWallpaper>& out) {
#ifdef DW_DAEMON_UNIT_TEST
    return TestDaemonReadWallpaperSnapshot(out);
#else
    return ReadWallpaperSnapshotDyn(out);
#endif
}

DwStr DaemonCurrentWallpaperPath() {
#ifdef DW_DAEMON_UNIT_TEST
    return TestDaemonCurrentWallpaperPath();
#else
    return ReadCurrentWallpaperReg();
#endif
}

void DaemonScanThemes(DwArray<DwThemeInfo>& out) {
#ifdef DW_DAEMON_UNIT_TEST
    TestDaemonScanThemes(out);
#else
    ScanAllThemes(out);
#endif
}

bool DaemonResolveFastThemePair(const DwConfig& cfg, DwStr& outDay, DwStr& outNight) {
#ifdef DW_DAEMON_UNIT_TEST
    return TestDaemonResolveFastThemePair(cfg, outDay, outNight);
#else
    return ResolveFastThemePair(cfg, outDay, outNight);
#endif
}

const wchar_t* AppText(const wchar_t* en, const wchar_t* zh) {
    return g_daemon.appChinese ? zh : en;
}

void RefreshDaemonLanguage() {
    g_daemon.appChinese = ResolveLanguageChinese(g_daemon.cfg.language.c_str(), WindowsPrefersChinese());
}

// ---------------------------------------------------------------------------
// Console / trace output helpers (zero stdio)
// ---------------------------------------------------------------------------
void WriteBootBenchLine(const char* line, size_t len) {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD fileType = hOut ? GetFileType(hOut) : FILE_TYPE_UNKNOWN;
    if (hOut && hOut != INVALID_HANDLE_VALUE && fileType != FILE_TYPE_UNKNOWN) {
        DWORD written = 0;
        WriteFile(hOut, line, static_cast<DWORD>(len), &written, nullptr);
        return;
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        HANDLE con = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr,
                                 OPEN_EXISTING, 0, nullptr);
        if (con != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(con, line, static_cast<DWORD>(len), &written, nullptr);
            CloseHandle(con);
        }
        FreeConsole();
    }
    OutputDebugStringA(line);
}

bool EnvFlagEnabled(const wchar_t* name) {
    wchar_t buf[32] = {};
    DWORD len = GetEnvironmentVariableW(name, buf, 32);
    if (len == 0 || len >= 32) return false;
    return EqualsIW(buf, L"1") || EqualsIW(buf, L"true") ||
           EqualsIW(buf, L"yes") || EqualsIW(buf, L"on");
}

DwStr ResolveBootTracePath() {
    wchar_t overridePath[MAX_PATH * 2] = {};
    DWORD len = GetEnvironmentVariableW(L"DW_BOOT_TRACE_PATH", overridePath, MAX_PATH * 2);
    if (len > 0 && len < MAX_PATH * 2) return DwStr(overridePath, len);
    DwStr ad = AppDataDir();
    return ad.empty() ? DwStr() : JoinPath(ad.c_str(), L"boot-trace.log");
}

void WriteTraceLineRaw(const SYSTEMTIME& st,
                       ULONGLONG uptimeMs,
                       LARGE_INTEGER nowQpc,
                       const char* eventName,
                       const char* details) {
    if (!g_daemon.traceEnabled || g_daemon.traceFile == INVALID_HANDLE_VALUE) return;
    char raw[768];
    AsciiBuf b(raw, sizeof(raw));
    b.u64Pad(st.wYear, 4); b.put('-');
    b.u64Pad(st.wMonth, 2); b.put('-');
    b.u64Pad(st.wDay, 2); b.put('T');
    b.u64Pad(st.wHour, 2); b.put(':');
    b.u64Pad(st.wMinute, 2); b.put(':');
    b.u64Pad(st.wSecond, 2); b.put('.');
    b.u64Pad(st.wMilliseconds, 3);
    b.str(" uptime_ms="); b.u64(uptimeMs);
    b.str(" since_start_ms="); b.qpcMs3(g_daemon.traceT0, nowQpc, g_daemon.traceFreq);
    b.str(" pid="); b.u64(GetCurrentProcessId());
    b.str(" event="); b.str(eventName ? eventName : "unknown");
    if (details && details[0]) {
        b.put(' ');
        b.str(details);
    }
    b.str("\r\n");
    DWORD written = 0;
    if (g_daemon.traceLockInit) EnterCriticalSection(&g_daemon.traceLock);
    if (g_daemon.traceFile != INVALID_HANDLE_VALUE) {
        WriteFile(g_daemon.traceFile, b.data, static_cast<DWORD>(b.len), &written, nullptr);
    }
    if (g_daemon.traceLockInit) LeaveCriticalSection(&g_daemon.traceLock);
}

void InitBootTrace(bool enabled,
                   const SYSTEMTIME& entrySt,
                   ULONGLONG entryTick,
                   LARGE_INTEGER tStart,
                   LARGE_INTEGER freq,
                   const char* entryDetails) {
    if (!enabled) return;
    g_daemon.traceFreq = freq;
    g_daemon.traceT0 = tStart;
    DwStr path = ResolveBootTracePath();
    if (path.empty()) return;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    if (!g_daemon.traceLockInit) {
        InitializeCriticalSection(&g_daemon.traceLock);
        g_daemon.traceLockInit = true;
    }
    g_daemon.traceFile = h;
    g_daemon.traceEnabled = true;
    WriteTraceLineRaw(entrySt, entryTick, tStart, "process_entry", entryDetails);
}

void LogBootTrace(const char* eventName, const char* details = "") {
    if (!g_daemon.traceEnabled || g_daemon.traceFile == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    LARGE_INTEGER nowQpc{};
    QueryPerformanceCounter(&nowQpc);
    WriteTraceLineRaw(st, GetTickCount64(), nowQpc, eventName, details);
}

void CloseBootTrace() {
    g_daemon.traceEnabled = false;
    if (g_daemon.traceFile != INVALID_HANDLE_VALUE) {
        CloseHandle(g_daemon.traceFile);
        g_daemon.traceFile = INVALID_HANDLE_VALUE;
    }
    if (g_daemon.traceLockInit) {
        DeleteCriticalSection(&g_daemon.traceLock);
        g_daemon.traceLockInit = false;
    }
}

// ---------------------------------------------------------------------------
// Efficiency Mode (EcoQoS) & Gentle Idle Trim
// ---------------------------------------------------------------------------
[[maybe_unused]] void ReapFinishedWarmupThread() {
    if (g_daemon.warmupThread &&
        WaitForSingleObject(g_daemon.warmupThread, 0) == WAIT_OBJECT_0) {
        CloseHandle(g_daemon.warmupThread);
        g_daemon.warmupThread = nullptr;
    }
}

void CancelIdleTrimTimer() {
    if (g_daemon.hwnd && g_daemon.idleTrimTimerActive) {
        KillTimer(g_daemon.hwnd, kTimerIdleTrim);
        g_daemon.idleTrimTimerActive = false;
    }
}

void WakeFromEfficiencyMode() {
#ifndef DW_DAEMON_UNIT_TEST
    if (g_daemon.efficiencyModeActive) {
        SetEfficiencyMode(false);
        g_daemon.efficiencyModeActive = false;
    }
    CancelIdleTrimTimer();
#endif
}

void ScheduleIdleTrim() {
#ifndef DW_DAEMON_UNIT_TEST
    if (!g_daemon.hwnd) return;
    DWORD delayMs = kIdleTrimDelayMs;
    if (g_daemon.processStartTick != 0) {
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG elapsed = now - g_daemon.processStartTick;
        if (elapsed < kBootGracePeriodMs) {
            const ULONGLONG remain = kBootGracePeriodMs - elapsed;
            if (remain > delayMs) delayMs = static_cast<DWORD>(remain);
        }
    }
    SetTimer(g_daemon.hwnd, kTimerIdleTrim, delayMs, nullptr);
    g_daemon.idleTrimTimerActive = true;
#endif
}

void PerformIdleTrim() {
#ifndef DW_DAEMON_UNIT_TEST
    CancelIdleTrimTimer();
    ReapFinishedWarmupThread();
    const ULONGLONG now = GetTickCount64();
    if (g_daemon.processStartTick != 0) {
        const ULONGLONG bootElapsed = now - g_daemon.processStartTick;
        if (bootElapsed < kBootGracePeriodMs) {
            const DWORD remain = static_cast<DWORD>(kBootGracePeriodMs - bootElapsed);
            if (g_daemon.hwnd) {
                SetTimer(g_daemon.hwnd, kTimerIdleTrim, remain > 0 ? remain : 1u, nullptr);
                g_daemon.idleTrimTimerActive = true;
            }
            return;
        }
    }
    if (g_daemon.applyingWallpaper || g_daemon.readingWallpaper ||
        g_daemon.trayRetryTimerActive || g_daemon.deferredFullscreenApply) {
        return;
    }
    if (!g_daemon.efficiencyModeActive) {
        SetEfficiencyMode(true);
        g_daemon.efficiencyModeActive = true;
    }
    const ULONGLONG comBaseTick = (g_daemon.lastApplyTick != 0)
                                      ? g_daemon.lastApplyTick
                                      : g_daemon.processStartTick;
    if (comBaseTick == 0 || (now - comBaseTick) >= kComReleaseIdleMs) {
        FreeUnusedComIfLoaded();
    } else if (g_daemon.hwnd) {
        const DWORD comRemain = static_cast<DWORD>(kComReleaseIdleMs - (now - comBaseTick));
        SetTimer(g_daemon.hwnd, kTimerIdleTrim, comRemain > 0 ? comRemain : 1u, nullptr);
        g_daemon.idleTrimTimerActive = true;
    }
    HeapCompact(GetProcessHeap(), 0);
    LogBootTrace("idle_trimmed");
#endif
}

// ---------------------------------------------------------------------------
// System & time helpers
// ---------------------------------------------------------------------------
[[maybe_unused]] bool ResolveDualKeyDarkMode(bool hasApps, DWORD appsLight,
                                             bool hasSys, DWORD sysLight) {
    const int apps = hasApps ? (appsLight ? 1 : 0) : -1;
    const int sys = hasSys ? (sysLight ? 1 : 0) : -1;

    if (!g_daemon.hasLastThemePair) {
        bool dark = false;
        if (apps != -1) dark = (apps == 0);
        else if (sys != -1) dark = (sys == 0);
        g_daemon.lastAppsLight = apps;
        g_daemon.lastSysLight = sys;
        g_daemon.hasLastThemePair = true;
        g_daemon.lastResolvedDark = dark;
        return dark;
    }

    const bool appsChanged = (apps != -1 && apps != g_daemon.lastAppsLight);
    const bool sysChanged = (sys != -1 && sys != g_daemon.lastSysLight);
    g_daemon.lastAppsLight = apps;
    g_daemon.lastSysLight = sys;

    if (!appsChanged && sysChanged) {
        g_daemon.lastResolvedDark = (sys == 0);
        return g_daemon.lastResolvedDark;
    }
    if (appsChanged) {
        g_daemon.lastResolvedDark = (apps == 0);
        return g_daemon.lastResolvedDark;
    }
    if (apps == -1 && sys != -1) {
        g_daemon.lastResolvedDark = (sys == 0);
        return g_daemon.lastResolvedDark;
    }
    return g_daemon.lastResolvedDark;
}

bool SystemUsesDarkMode() {
#ifdef DW_DAEMON_UNIT_TEST
    return TestDaemonSystemUsesDarkMode();
#else
    DWORD appsVal = 1, appsSz = sizeof(appsVal);
    const bool hasApps = (RegGetValueW(HKEY_CURRENT_USER, kPersonalizeSubKey,
                                       L"AppsUseLightTheme", RRF_RT_REG_DWORD,
                                       nullptr, &appsVal, &appsSz) == ERROR_SUCCESS);
    DWORD sysVal = 1, sysSz = sizeof(sysVal);
    const bool hasSys = (RegGetValueW(HKEY_CURRENT_USER, kPersonalizeSubKey,
                                      L"SystemUsesLightTheme", RRF_RT_REG_DWORD,
                                      nullptr, &sysVal, &sysSz) == ERROR_SUCCESS);
    return ResolveDualKeyDarkMode(hasApps, appsVal, hasSys, sysVal);
#endif
}

int CurrentMinutes(int simulateHour) {
    if (simulateHour >= 0) return (simulateHour % 24) * 60;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return st.wHour * 60 + st.wMinute;
}

int CurrentSecondsOfMinute(int simulateHour) {
    if (simulateHour >= 0) return 0;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return st.wSecond;
}

int TargetStage(const DwConfig& cfg, int simulateHour) {
    if (cfg.switchMode == 1) return SystemUsesDarkMode() ? 1 : 0;
    return StageAt(cfg, CurrentMinutes(simulateHour));
}

[[maybe_unused]] bool IsFullscreenNotificationState(DWORD state) {
    // ABI values: QUNS_RUNNING_D3D_FULL_SCREEN=3, QUNS_PRESENTATION_MODE=4.
    // QUNS_BUSY (2) is intentionally excluded to avoid false positives.
    return state == 3u || state == 4u;
}

bool IsFullscreenAppActive() {
#ifdef DW_DAEMON_UNIT_TEST
    return TestDaemonIsFullscreenActive();
#else
    DWORD st = 5u;
    if (FAILED(DynSHQueryUserNotificationState(&st))) return false;
    return IsFullscreenNotificationState(st);
#endif
}

// Forward declarations
void ApplyCurrent(bool force, bool explicitRequest, bool syncMode = false);

void CALLBACK ForegroundWinEventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    if (g_daemon.deferredFullscreenApply && g_daemon.hwnd) {
        PostMessageW(g_daemon.hwnd, kFullscreenCheckMsg, 0, 0);
    }
}

void CancelFullscreenDeferral() {
    g_daemon.deferredFullscreenApply = false;
    if (g_daemon.fgEventHook) {
        UnhookWinEvent(g_daemon.fgEventHook);
        g_daemon.fgEventHook = nullptr;
    }
    if (g_daemon.hwnd) {
        KillTimer(g_daemon.hwnd, kTimerFullscreenCheck);
    }
}

void ArmFullscreenDeferral() {
    g_daemon.deferredFullscreenApply = true;
    if (!g_daemon.fgEventHook) {
        g_daemon.fgEventHook = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
            nullptr, ForegroundWinEventProc, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
    if (g_daemon.hwnd) {
        SetTimer(g_daemon.hwnd, kTimerFullscreenCheck, kFullscreenPollMs, nullptr);
    }
    LogBootTrace("apply_deferred_fullscreen");
}

void CheckFullscreenDeferralAndApply() {
    if (!g_daemon.deferredFullscreenApply) return;
    if (IsFullscreenAppActive()) return;
    CancelFullscreenDeferral();
    LogBootTrace("fullscreen_exited_applying");
    if (g_daemon.cfg.autoSwitch && !g_daemon.cfg.noTheme) {
        ApplyCurrent(true, false);
    }
}

// ---------------------------------------------------------------------------
// Theme pair resolution & caching
// ---------------------------------------------------------------------------
bool ResolveActiveThemePair(bool allowFullScanFallback, DwStr& outDay, DwStr& outNight) {
    outDay.clear();
    outNight.clear();
    if (g_daemon.cfg.noTheme || g_daemon.cfg.theme.empty()) return false;

    if (g_daemon.cfg.cachedThemeName.equals(g_daemon.cfg.theme) &&
        !g_daemon.cfg.cachedDayImage.empty() && !g_daemon.cfg.cachedNightImage.empty() &&
        FileExists(g_daemon.cfg.cachedDayImage.c_str()) &&
        FileExists(g_daemon.cfg.cachedNightImage.c_str())) {
        outDay = g_daemon.cfg.cachedDayImage;
        outNight = g_daemon.cfg.cachedNightImage;
        return true;
    }

    if (!allowFullScanFallback) {
        DwArray<DwStr> roots;
        CollectThemeDirs(roots);
        for (size_t i = 0; i < roots.size(); ++i) {
            DwStr candidate = JoinPath(roots[i].c_str(), g_daemon.cfg.theme.c_str());
            if (DirExists(candidate.c_str())) {
                DwThemeInfo t;
                if (LoadThemeFolder(candidate.c_str(), g_daemon.cfg.theme.c_str(), t)) {
                    outDay.moveFrom(t.dayImage);
                    outNight.moveFrom(t.nightImage);
                    g_daemon.cfg.cachedThemeName = g_daemon.cfg.theme;
                    g_daemon.cfg.cachedDayImage = outDay;
                    g_daemon.cfg.cachedNightImage = outNight;
                    return true;
                }
            }
        }
        return false;
    }

    if (DaemonResolveFastThemePair(g_daemon.cfg, outDay, outNight)) {
        if (!g_daemon.cfg.cachedThemeName.equals(g_daemon.cfg.theme) ||
            !g_daemon.cfg.cachedDayImage.equals(outDay) ||
            !g_daemon.cfg.cachedNightImage.equals(outNight)) {
            g_daemon.cfg.cachedThemeName = g_daemon.cfg.theme;
            g_daemon.cfg.cachedDayImage = outDay;
            g_daemon.cfg.cachedNightImage = outNight;
            DaemonSaveConfig(g_daemon.cfg);
        }
        return true;
    }
    return false;
}

bool SelectFirstAvailableThemeIfMissing() {
    if (g_daemon.cfg.noTheme) return false;
    DwArray<DwThemeInfo> themes;
    DaemonScanThemes(themes);
    if (themes.empty()) return false;

    const DwThemeInfo* chosen = nullptr;
    if (!g_daemon.cfg.theme.empty()) {
        for (size_t i = 0; i < themes.size(); ++i) {
            if (themes[i].name.equals(g_daemon.cfg.theme)) {
                chosen = &themes[i];
                break;
            }
        }
    }
    if (!chosen) chosen = &themes[0];

    g_daemon.cfg.theme = chosen->name;
    g_daemon.cfg.cachedThemeName = chosen->name;
    g_daemon.cfg.cachedDayImage = chosen->dayImage;
    g_daemon.cfg.cachedNightImage = chosen->nightImage;
    DaemonSaveConfig(g_daemon.cfg);
    g_daemon.activeDayImg = chosen->dayImage;
    g_daemon.activeNightImg = chosen->nightImage;
    return true;
}

// ---------------------------------------------------------------------------
// Tray icon management (lazy shell32 + pure BMP micro icon + exponential backoff)
// ---------------------------------------------------------------------------
DWORD TrayRetryDelayMs(unsigned attempt) {
    constexpr size_t count = sizeof(kTrayRetryBackoffMs) / sizeof(kTrayRetryBackoffMs[0]);
    return kTrayRetryBackoffMs[attempt < count ? attempt : (count - 1)];
}

bool TryAddTrayIconOnce() {
#ifdef DW_DAEMON_UNIT_TEST
    return TestDaemonTryAddTrayIcon();
#else
    if (!g_daemon.hwnd) return false;
    HWND trayWnd = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!trayWnd) return false;
    DWORD_PTR probeRes = 0;
    if (SendMessageTimeoutW(trayWnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 30, &probeRes) == 0) {
        return false;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_daemon.hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = kTrayCallbackMsg;

    if (!g_daemon.trayIcon) {
        int cx = GetSystemMetrics(SM_CXSMICON);
        int cy = GetSystemMetrics(SM_CYSMICON);
        if (cx <= 0) cx = 16;
        if (cy <= 0) cy = 16;
        g_daemon.trayIcon = static_cast<HICON>(LoadImageW(
            g_daemon.hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR));
        if (!g_daemon.trayIcon) {
            g_daemon.trayIcon = static_cast<HICON>(LoadImageW(
                g_daemon.hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, 0, 0,
                LR_DEFAULTSIZE | LR_DEFAULTCOLOR));
        }
    }
    nid.hIcon = g_daemon.trayIcon;
    const size_t tipLen = WLen(kAppDisplay);
    MemCopy(nid.szTip, kAppDisplay, (tipLen + 1) * sizeof(wchar_t));
    return DynShellNotifyIconW(NIM_ADD, &nid) != FALSE;
#endif
}

void AddTrayIcon(ULONGLONG now = GetTickCount64(), bool allowRetry = true) {
    if (!g_daemon.hwnd) return;
    if (TryAddTrayIconOnce()) {
        const unsigned attemptsUsed = g_daemon.trayRetryAttempt + 1;
        g_daemon.trayAdded = true;
        g_daemon.trayRetryAttempt = 0;
        g_daemon.trayRetryStartedMs = 0;
        if (g_daemon.trayRetryTimerActive) {
            KillTimer(g_daemon.hwnd, kTimerTrayRetry);
            g_daemon.trayRetryTimerActive = false;
        }
        if (!g_daemon.traceTrayLogged) {
            g_daemon.traceTrayLogged = true;
            char detail[64];
            AsciiBuf b(detail, sizeof(detail));
            b.str("attempts="); b.u64(attemptsUsed);
            LogBootTrace("tray_added", b.data);
        }
        ScheduleIdleTrim();
        return;
    }

    g_daemon.trayAdded = false;
    if (!allowRetry) return;

    if (g_daemon.trayRetryStartedMs == 0) {
        g_daemon.trayRetryStartedMs = now;
    }
    if (now - g_daemon.trayRetryStartedMs < kTrayRetryMaxWindowMs) {
        const DWORD delayMs = TrayRetryDelayMs(g_daemon.trayRetryAttempt);
        ++g_daemon.trayRetryAttempt;
        SetTimer(g_daemon.hwnd, kTimerTrayRetry, delayMs, nullptr);
        g_daemon.trayRetryTimerActive = true;
        char detail[96];
        AsciiBuf b(detail, sizeof(detail));
        b.str("attempt="); b.u64(g_daemon.trayRetryAttempt);
        b.str(" delay_ms="); b.u64(delayMs);
        LogBootTrace("tray_retry_scheduled", b.data);
    } else {
        if (g_daemon.trayRetryTimerActive) {
            KillTimer(g_daemon.hwnd, kTimerTrayRetry);
            g_daemon.trayRetryTimerActive = false;
        }
        LogBootTrace("tray_retry_exhausted", "waiting_for_taskbar_created=1");
        ScheduleIdleTrim();
    }
}

void RemoveTrayIcon() {
    if (g_daemon.hwnd && g_daemon.trayRetryTimerActive) {
        KillTimer(g_daemon.hwnd, kTimerTrayRetry);
        g_daemon.trayRetryTimerActive = false;
    }
#ifdef DW_DAEMON_UNIT_TEST
    g_daemon.trayAdded = false;
#else
    if (!g_daemon.trayAdded || !g_daemon.hwnd) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_daemon.hwnd;
    nid.uID = kTrayIconId;
    DynShellNotifyIconW(NIM_DELETE, &nid);
    g_daemon.trayAdded = false;
#endif
}

// ---------------------------------------------------------------------------
// UI Process launching & IPC helpers
// ---------------------------------------------------------------------------
void NotifyUiStateSync() {
#ifdef DW_DAEMON_UNIT_TEST
    TestDaemonNotifyUiStateSync();
#else
    HWND uiWnd = FindIpcWindow(kUiWindowClass, true);
    if (uiWnd) {
        SendIpcToWindow(uiWnd, IpcCmd::DaemonStateSync, L"", kIpcDefaultTimeoutMs, false);
    }
#endif
}

bool LaunchOrShowUi(const wchar_t* extraArgs) {
#ifdef DW_DAEMON_UNIT_TEST
    return TestDaemonLaunchOrShowUi(extraArgs ? extraArgs : L"");
#else
    HWND uiWnd = FindIpcWindow(kUiWindowClass, true);
    if (uiWnd) {
        return SendIpcToWindow(uiWnd, IpcCmd::ShowUi, extraArgs ? extraArgs : L"",
                               kIpcDefaultTimeoutMs, true);
    }

    DwStr exeD = ExeDir();
    DwStr uiExe = JoinPath(exeD.c_str(), kUiExeName);
    if (!FileExists(uiExe.c_str())) return false;

    DwStr cmdLine(L"\"");
    cmdLine.append(uiExe);
    cmdLine.append(L"\" --show");
    if (extraArgs && extraArgs[0]) {
        cmdLine.appendChar(L' ');
        cmdLine.append(extraArgs);
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(uiExe.c_str(), cmdLine.data(), nullptr, nullptr, FALSE,
                        0, nullptr, exeD.c_str(), &si, &pi)) {
        return false;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
#endif
}

void RequestUiQuitAndWait() {
#ifdef DW_DAEMON_UNIT_TEST
    return;
#else
    HWND uiWnd = FindIpcWindow(kUiWindowClass, true);
    if (!uiWnd) uiWnd = FindIpcWindow(kLegacyUiWindowClass, true);
    if (!uiWnd) return;

    DWORD pid = 0;
    GetWindowThreadProcessId(uiWnd, &pid);
    HANDLE hProc = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    if (!SendIpcToWindow(uiWnd, IpcCmd::QuitUi, L"", 1500, false)) {
        PostMessageW(uiWnd, kQuitMsg, 0, 0);
    }
    if (hProc) {
        WaitForSingleObject(hProc, 2000);
        CloseHandle(hProc);
    }
#endif
}

// ---------------------------------------------------------------------------
// Single-thread event-driven scheduler (zero extra thread, zero-gap watch)
// ---------------------------------------------------------------------------
bool ArmPersonalizeWatchEarly() {
    if (!g_daemon.cfg.autoSwitch || g_daemon.cfg.switchMode != 1) {
        g_daemon.personalizeWatchArmed = false;
        return false;
    }
    if (!g_daemon.personalizeEvent) {
        g_daemon.personalizeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    if (!g_daemon.personalizeKey) {
        RegOpenKeyExW(HKEY_CURRENT_USER, kPersonalizeSubKey, 0, KEY_NOTIFY, &g_daemon.personalizeKey);
    }
    if (!g_daemon.personalizeKey || !g_daemon.personalizeEvent) {
        g_daemon.personalizeWatchArmed = false;
        return false;
    }
    ResetEvent(g_daemon.personalizeEvent);
    const LSTATUS st = RegNotifyChangeKeyValue(
        g_daemon.personalizeKey, FALSE, REG_NOTIFY_CHANGE_LAST_SET,
        g_daemon.personalizeEvent, TRUE);
    g_daemon.personalizeWatchArmed = (st == ERROR_SUCCESS);
    return g_daemon.personalizeWatchArmed;
}

void CloseSchedulerHandles() {
    if (g_daemon.waitableTimer) {
        CancelWaitableTimer(g_daemon.waitableTimer);
        CloseHandle(g_daemon.waitableTimer);
        g_daemon.waitableTimer = nullptr;
    }
    if (g_daemon.personalizeKey) {
        RegCloseKey(g_daemon.personalizeKey);
        g_daemon.personalizeKey = nullptr;
    }
    if (g_daemon.personalizeEvent) {
        CloseHandle(g_daemon.personalizeEvent);
        g_daemon.personalizeEvent = nullptr;
    }
    g_daemon.personalizeWatchArmed = false;
}

void RearmScheduler() {
    // 1. Arm or cancel the single-shot waitable timer for schedule mode.
    if (g_daemon.cfg.autoSwitch && g_daemon.cfg.switchMode == 0 && g_daemon.simulateHour < 0) {
        if (!g_daemon.waitableTimer) {
            g_daemon.waitableTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        }
        if (g_daemon.waitableTimer) {
            const int nowMin = CurrentMinutes(-1);
            const int nowSec = CurrentSecondsOfMinute(-1);
            int deltaMin = MinutesUntilSwitch(g_daemon.cfg, nowMin);
            if (deltaMin <= 0) deltaMin = 1;
            LONGLONG waitMs = static_cast<LONGLONG>(deltaMin) * 60000LL -
                              static_cast<LONGLONG>(nowSec) * 1000LL + 250LL;
            if (waitMs < 250LL) waitMs = 250LL;
            LARGE_INTEGER due{};
            due.QuadPart = -waitMs * 10000LL;
            SetWaitableTimer(g_daemon.waitableTimer, &due, 0, nullptr, nullptr, FALSE);
        }
    } else if (g_daemon.waitableTimer) {
        CancelWaitableTimer(g_daemon.waitableTimer);
    }

    // 2. Preserve already-armed Personalize watch (including pre-signaled events during boot),
    //    or arm it now if mode == 1 and not yet armed.
    if (g_daemon.cfg.autoSwitch && g_daemon.cfg.switchMode == 1) {
        if (!g_daemon.personalizeWatchArmed) {
            ArmPersonalizeWatchEarly();
        }
    } else {
        g_daemon.personalizeWatchArmed = false;
    }
}

// Polls/waits on scheduler kernel handles and message queue on the single main thread.
// Returns true if WM_QUIT was received.
bool PollSingleThreadEvents(DWORD waitTimeoutMs) {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return true;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    HANDLE handles[2];
    DWORD count = 0;
    if (g_daemon.cfg.autoSwitch && g_daemon.cfg.switchMode == 0 &&
        g_daemon.simulateHour < 0 && g_daemon.waitableTimer) {
        handles[count++] = g_daemon.waitableTimer;
    }
    if (g_daemon.cfg.autoSwitch && g_daemon.cfg.switchMode == 1 &&
        g_daemon.personalizeEvent && g_daemon.personalizeWatchArmed) {
        handles[count++] = g_daemon.personalizeEvent;
    }

    const DWORD waitRes = MsgWaitForMultipleObjectsEx(
        count, count ? handles : nullptr,
        waitTimeoutMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);

    if (waitRes >= WAIT_OBJECT_0 && waitRes < WAIT_OBJECT_0 + count) {
        HANDLE signaled = handles[waitRes - WAIT_OBJECT_0];
        if (signaled == g_daemon.waitableTimer && g_daemon.hwnd) {
            WakeFromEfficiencyMode();
            SendMessageW(g_daemon.hwnd, kScheduleFiredMsg, 0, 0);
        } else if (signaled == g_daemon.personalizeEvent && g_daemon.hwnd) {
            // Re-arm BEFORE running handler so rapid changes are never missed.
            g_daemon.personalizeWatchArmed = false;
            ArmPersonalizeWatchEarly();
            WakeFromEfficiencyMode();
            SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// On-demand short-lived 64 KB wallpaper apply & snapshot worker (0 idle threads)
// ---------------------------------------------------------------------------
bool IsDesktopShellReady() {
#ifdef DW_DAEMON_UNIT_TEST
    return TestDaemonIsDesktopShellReady();
#else
    return FindWindowW(L"Progman", nullptr) != nullptr;
#endif
}

DWORD ApplyBackoffDelayMs(size_t attempt) {
#ifdef DW_DAEMON_UNIT_TEST
    return TestDaemonApplyBackoffMs(attempt);
#else
    return (attempt < kColdBootApplyAttemptCount)
               ? kColdBootApplyBackoffMs[attempt]
               : kColdBootApplyBackoffMs[kColdBootApplyAttemptCount - 1];
#endif
}

DWORD WINAPI ShortLivedWarmupWorkerProc(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    LARGE_INTEGER t0{}, t1{};
    if (g_daemon.traceEnabled) QueryPerformanceCounter(&t0);

#ifndef DW_DAEMON_UNIT_TEST
    WarmupDesktopWallpaperCom();
    if (!g_daemon.warmupPrefetchImg.empty()) {
        PrefetchFileToOsCache(g_daemon.warmupPrefetchImg.c_str());
    }
#endif

    if (g_daemon.traceEnabled) {
        QueryPerformanceCounter(&t1);
        char detail[96];
        AsciiBuf b(detail, sizeof(detail));
        b.str("ms="); b.qpcMs3(t0, t1, g_daemon.traceFreq);
        b.str(" prefetch="); b.u64(g_daemon.warmupPrefetchImg.empty() ? 0 : 1);
        LogBootTrace("warmup_done", b.data);
    }
    return 0;
}

DWORD WINAPI ShortLivedApplyWorkerProc(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    auto markStopped = []() {
        EnterCriticalSection(&g_daemon.applyLock);
        g_daemon.applyWorkerRunning = false;
        LeaveCriticalSection(&g_daemon.applyLock);
    };

    for (;;) {
        bool doApply = false;
        bool doSnapshot = false;
        DwStr image;
        int style = 4;
        ULONGLONG gen = 0;
        bool snapFollowApply = false;

        EnterCriticalSection(&g_daemon.applyLock);
        if (g_daemon.hasPendingApply) {
            doApply = true;
            image.moveFrom(g_daemon.pendingApplyImage);
            style = g_daemon.pendingApplyStyle;
            gen = g_daemon.pendingApplyGen;
            g_daemon.hasPendingApply = false;
            ResetEvent(g_daemon.applyCancelEvent);
        } else if (g_daemon.pendingSnapshotRead) {
            doSnapshot = true;
            gen = g_daemon.pendingSnapshotGen;
            snapFollowApply = g_daemon.pendingSnapshotFollowApply;
            g_daemon.pendingSnapshotRead = false;
        } else {
            // Exit immediately so the process drops back to 1 thread while idle.
            g_daemon.applyWorkerRunning = false;
            LeaveCriticalSection(&g_daemon.applyLock);
            break;
        }
        LeaveCriticalSection(&g_daemon.applyLock);

        if (doSnapshot) {
            if (WaitForSingleObject(g_daemon.applyStopEvent, 0) == WAIT_OBJECT_0) {
                markStopped();
                return 0;
            }
            DwArray<DwMonitorWallpaper> snap;
            const bool readOk = DaemonReadWallpaperSnapshot(snap);
            if (WaitForSingleObject(g_daemon.applyStopEvent, 0) == WAIT_OBJECT_0) {
                markStopped();
                return 0;
            }
            EnterCriticalSection(&g_daemon.applyLock);
            g_daemon.asyncSnapshot.moveFrom(snap);
            g_daemon.asyncSnapshotOk = readOk;
            g_daemon.asyncSnapshotGen = gen;
            g_daemon.asyncSnapshotFollowApply = snapFollowApply;
            LeaveCriticalSection(&g_daemon.applyLock);
            if (g_daemon.hwnd) {
                PostMessageW(g_daemon.hwnd, kSnapshotAsyncDoneMsg,
                             readOk ? 1 : 0, static_cast<LPARAM>(gen));
            }
            continue;
        }

        if (!doApply) continue;

        if (g_daemon.traceEnabled) {
            char detail[64];
            AsciiBuf b(detail, sizeof(detail));
            b.str("gen="); b.u64(gen);
            LogBootTrace("apply_worker_start", b.data);
        }

        bool applied = false;
        bool superseded = false;
        DwArray<DwMonitorWallpaper> postSnap;
        for (size_t attempt = 0; attempt < kColdBootApplyAttemptCount; ++attempt) {
            const DWORD delayMs = ApplyBackoffDelayMs(attempt);
            if (delayMs > 0) {
                HANDLE waitHandles[3] = {
                    g_daemon.applyStopEvent,
                    g_daemon.applyCancelEvent,
                    g_daemon.applyWakeEvent
                };
                const DWORD waitCount = g_daemon.applyWakeEvent ? 3u : 2u;
                DWORD sleepWait = WaitForMultipleObjects(waitCount, waitHandles, FALSE, delayMs);
                if (sleepWait == WAIT_OBJECT_0) {
                    markStopped();
                    return 0;
                }
                if (sleepWait == WAIT_OBJECT_0 + 1) {
                    superseded = true;
                    break;
                }
                if (waitCount == 3u && sleepWait == WAIT_OBJECT_0 + 2) {
                    ResetEvent(g_daemon.applyWakeEvent);
                }
            }
            if (WaitForSingleObject(g_daemon.applyStopEvent, 0) == WAIT_OBJECT_0) {
                markStopped();
                return 0;
            }
            if (WaitForSingleObject(g_daemon.applyCancelEvent, 0) == WAIT_OBJECT_0) {
                superseded = true;
                break;
            }
            if (!IsDesktopShellReady() && attempt + 1 < kColdBootApplyAttemptCount) {
                continue;
            }
            LARGE_INTEGER tCom0{}, tCom1{};
            if (g_daemon.traceEnabled) QueryPerformanceCounter(&tCom0);
#ifdef DW_DAEMON_UNIT_TEST
            const bool callOk = DaemonApplyWallpaper(image.c_str(), style);
#else
            postSnap.clear();
            const bool callOk = ApplyWallpaperWithSnapshotDyn(image.c_str(), style, &postSnap, true);
#endif
            if (g_daemon.traceEnabled) {
                QueryPerformanceCounter(&tCom1);
                char comDetail[128];
                AsciiBuf cb(comDetail, sizeof(comDetail));
                cb.str("ms="); cb.qpcMs3(tCom0, tCom1, g_daemon.traceFreq);
                cb.str(" ok="); cb.u64(callOk ? 1 : 0);
                cb.str(" attempt="); cb.u64(attempt);
                cb.str(" gen="); cb.u64(gen);
                LogBootTrace("apply_com_ms", cb.data);
            }
            if (callOk) {
                applied = true;
                break;
            }
        }

        if (!superseded && WaitForSingleObject(g_daemon.applyCancelEvent, 0) == WAIT_OBJECT_0) {
            superseded = true;
        }

        if (!superseded) {
            EnterCriticalSection(&g_daemon.applyLock);
            if (applied && !postSnap.empty()) {
                g_daemon.postApplySnapshot.moveFrom(postSnap);
                g_daemon.hasPostApplySnapshot = true;
                g_daemon.postApplySnapshotGen = gen;
            } else {
                g_daemon.postApplySnapshot.clear();
                g_daemon.hasPostApplySnapshot = false;
                g_daemon.postApplySnapshotGen = 0;
            }
            LeaveCriticalSection(&g_daemon.applyLock);

            if (g_daemon.hwnd) {
                PostMessageW(g_daemon.hwnd, kApplyAsyncDoneMsg,
                             applied ? 1 : 0, static_cast<LPARAM>(gen));
            }
        }
    }
    return 0;
}

void EnsureApplySyncInit() {
    if (!g_daemon.applyLockInit) {
        InitializeCriticalSection(&g_daemon.applyLock);
        g_daemon.applyLockInit = true;
    }
    if (!g_daemon.applyCancelEvent) {
        g_daemon.applyCancelEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    if (!g_daemon.applyStopEvent) {
        g_daemon.applyStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    if (!g_daemon.applyWakeEvent) {
        g_daemon.applyWakeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
}

void ReapFinishedApplyThread() {
    if (!g_daemon.applyLockInit) return;
    HANDLE handleToClose = nullptr;
    EnterCriticalSection(&g_daemon.applyLock);
    if (g_daemon.applyThread && !g_daemon.applyWorkerRunning &&
        WaitForSingleObject(g_daemon.applyThread, 0) == WAIT_OBJECT_0) {
        handleToClose = g_daemon.applyThread;
        g_daemon.applyThread = nullptr;
    }
    LeaveCriticalSection(&g_daemon.applyLock);
    if (handleToClose) CloseHandle(handleToClose);
}

void EnqueueAsyncWallpaperApply(const wchar_t* image, int style, ULONGLONG gen) {
    WakeFromEfficiencyMode();
    EnsureApplySyncInit();
    ResetEvent(g_daemon.applyStopEvent);

    HANDLE prevHandleToClose = nullptr;
    EnterCriticalSection(&g_daemon.applyLock);
    g_daemon.pendingApplyImage.assign(image);
    g_daemon.pendingApplyStyle = style;
    g_daemon.pendingApplyGen = gen;
    g_daemon.hasPendingApply = true;
    if (g_daemon.applyWakeEvent) ResetEvent(g_daemon.applyWakeEvent);
    SetEvent(g_daemon.applyCancelEvent);

    if (!g_daemon.applyWorkerRunning) {
        prevHandleToClose = g_daemon.applyThread;
        g_daemon.applyThread = nullptr;
        g_daemon.applyWorkerRunning = true;
        g_daemon.applyThread = CreateThread(
            nullptr, kApplyWorkerStackBytes, ShortLivedApplyWorkerProc,
            nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (!g_daemon.applyThread) {
            g_daemon.applyWorkerRunning = false;
        }
    }
    LeaveCriticalSection(&g_daemon.applyLock);

    if (prevHandleToClose) {
        WaitForSingleObject(prevHandleToClose, 1000);
        CloseHandle(prevHandleToClose);
    }
}

[[maybe_unused]] void EnqueueAsyncSnapshotRead(bool followApply) {
    if (g_daemon.applyingWallpaper || g_daemon.readingWallpaper || g_daemon.cfg.noTheme) return;
    if (g_daemon.activeDayImg.empty() || g_daemon.activeNightImg.empty()) {
        if (!ResolveActiveThemePair(true, g_daemon.activeDayImg, g_daemon.activeNightImg))
            return;
    }
    EnsureApplySyncInit();
    ResetEvent(g_daemon.applyStopEvent);

    const ULONGLONG gen = g_daemon.wallpaper.generation;
    g_daemon.readingWallpaper = true;

    HANDLE prevHandleToClose = nullptr;
    EnterCriticalSection(&g_daemon.applyLock);
    g_daemon.pendingSnapshotRead = true;
    g_daemon.pendingSnapshotGen = gen;
    g_daemon.pendingSnapshotFollowApply = followApply;

    if (!g_daemon.applyWorkerRunning) {
        prevHandleToClose = g_daemon.applyThread;
        g_daemon.applyThread = nullptr;
        g_daemon.applyWorkerRunning = true;
        g_daemon.applyThread = CreateThread(
            nullptr, kApplyWorkerStackBytes, ShortLivedApplyWorkerProc,
            nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (!g_daemon.applyThread) {
            g_daemon.applyWorkerRunning = false;
            g_daemon.pendingSnapshotRead = false;
            g_daemon.readingWallpaper = false;
        }
    }
    LeaveCriticalSection(&g_daemon.applyLock);

    if (prevHandleToClose) {
        WaitForSingleObject(prevHandleToClose, 1000);
        CloseHandle(prevHandleToClose);
    }
}

void ShutdownWorkersAndSchedulers() {
    CancelFullscreenDeferral();
    CancelIdleTrimTimer();
    if (g_daemon.warmupThread) {
        WaitForSingleObject(g_daemon.warmupThread, 2000);
        CloseHandle(g_daemon.warmupThread);
        g_daemon.warmupThread = nullptr;
    }
    if (g_daemon.applyThread) {
        SetEvent(g_daemon.applyStopEvent);
        SetEvent(g_daemon.applyCancelEvent);
        WaitForSingleObject(g_daemon.applyThread, 3000);
        CloseHandle(g_daemon.applyThread);
        g_daemon.applyThread = nullptr;
    }
    g_daemon.applyWorkerRunning = false;
    g_daemon.pendingSnapshotRead = false;
    g_daemon.readingWallpaper = false;
    g_daemon.postApplySnapshot.clear();
    g_daemon.hasPostApplySnapshot = false;
    g_daemon.postApplySnapshotGen = 0;
    g_daemon.asyncSnapshot.clear();
    if (g_daemon.applyCancelEvent) {
        CloseHandle(g_daemon.applyCancelEvent);
        g_daemon.applyCancelEvent = nullptr;
    }
    if (g_daemon.applyStopEvent) {
        CloseHandle(g_daemon.applyStopEvent);
        g_daemon.applyStopEvent = nullptr;
    }
    if (g_daemon.applyWakeEvent) {
        CloseHandle(g_daemon.applyWakeEvent);
        g_daemon.applyWakeEvent = nullptr;
    }
    if (g_daemon.applyLockInit) {
        DeleteCriticalSection(&g_daemon.applyLock);
        g_daemon.applyLockInit = false;
    }
    CloseSchedulerHandles();
}

// ---------------------------------------------------------------------------
// Wallpaper state machine
// ---------------------------------------------------------------------------
void UpdateWallpaperPollTimer() {
    if (!g_daemon.hwnd) return;
    const DWORD intervalMs = g_daemon.wallpaper.PollIntervalMs();
    if (intervalMs > 0) {
        SetTimer(g_daemon.hwnd, kTimerWallpaper, intervalMs, nullptr);
    } else {
        KillTimer(g_daemon.hwnd, kTimerWallpaper);
    }
}

void ProcessWallpaperSnapshotResult(bool readOk,
                                    const DwArray<DwMonitorWallpaper>& current,
                                    ULONGLONG generation,
                                    ULONGLONG now,
                                    const char* traceSource = "snapshot") {
    if (generation != g_daemon.wallpaper.generation || g_daemon.cfg.noTheme) return;
    if (g_daemon.activeDayImg.empty() || g_daemon.activeNightImg.empty()) {
        if (!ResolveActiveThemePair(true, g_daemon.activeDayImg, g_daemon.activeNightImg))
            return;
    }
    if (!readOk) {
        g_daemon.wallpaper.ReadFailed();
        if (g_daemon.wallpaper.pending && now - g_daemon.wallpaper.started >= DwWallpaperTracker::settleMs) {
            g_daemon.wallpaper.pending = false;
            g_daemon.appliedImage.clear();
            g_daemon.appliedStyle = -1;
        }
        UpdateWallpaperPollTimer();
        return;
    }

    auto result = g_daemon.wallpaper.Observe(
        current, g_daemon.activeDayImg.c_str(), g_daemon.activeNightImg.c_str(), now);
    if (result == DwWallpaperTracker::Result::Confirmed) {
        g_daemon.appliedImage = g_daemon.wallpaper.target;
        g_daemon.appliedStyle = g_daemon.wallpaper.style;
        if (!g_daemon.traceWallpaperLogged) {
            g_daemon.traceWallpaperLogged = true;
            char detail[64];
            AsciiBuf b(detail, sizeof(detail));
            b.str("source=");
            b.str(traceSource ? traceSource : "snapshot");
            LogBootTrace("wallpaper_confirmed", b.data);
        }
        NotifyUiStateSync();
        ScheduleIdleTrim();
    } else if (result == DwWallpaperTracker::Result::TimedOut) {
        g_daemon.appliedImage.clear();
        g_daemon.appliedStyle = -1;
        NotifyUiStateSync();
        ScheduleIdleTrim();
    } else if (result == DwWallpaperTracker::Result::External) {
        CancelFullscreenDeferral();
        g_daemon.cfg.noTheme = true;
        g_daemon.cfg.theme.clear();
        ClearThemeCache(g_daemon.cfg);
        g_daemon.activeDayImg.clear();
        g_daemon.activeNightImg.clear();
        g_daemon.appliedImage.clear();
        g_daemon.appliedStyle = -1;
        g_daemon.wallpaper.ResetSelection();
        DaemonSaveConfig(g_daemon.cfg);
        NotifyUiStateSync();
        ScheduleIdleTrim();
    }
    UpdateWallpaperPollTimer();
}

[[maybe_unused]] void CheckExternalWallpaper(ULONGLONG now = GetTickCount64()) {
    if (g_daemon.applyingWallpaper || g_daemon.readingWallpaper || g_daemon.cfg.noTheme) return;
    if (g_daemon.activeDayImg.empty() || g_daemon.activeNightImg.empty()) {
        if (!ResolveActiveThemePair(true, g_daemon.activeDayImg, g_daemon.activeNightImg))
            return;
    }

    const ULONGLONG generation = g_daemon.wallpaper.generation;
    DwArray<DwMonitorWallpaper> current;
    g_daemon.readingWallpaper = true;
    bool readOk = DaemonReadWallpaperSnapshot(current);
    g_daemon.readingWallpaper = false;

    ProcessWallpaperSnapshotResult(readOk, current, generation, now, "snapshot");
}

bool IsKnownThemeOrRecentWallpaper(const DwStr& path, ULONGLONG now) {
    if (path.empty()) return true;
    if (!g_daemon.activeDayImg.empty() &&
        SameWallpaperPath(path.c_str(), g_daemon.activeDayImg.c_str())) {
        return true;
    }
    if (!g_daemon.activeNightImg.empty() &&
        SameWallpaperPath(path.c_str(), g_daemon.activeNightImg.c_str())) {
        return true;
    }
    g_daemon.wallpaper.PruneRecent(now);
    for (size_t i = 0; i < g_daemon.wallpaper.recentTargets.size(); ++i) {
        if (SameWallpaperPath(path.c_str(), g_daemon.wallpaper.recentTargets[i].image.c_str())) {
            return true;
        }
    }
    return false;
}

void ApplyCurrent(bool force, bool explicitRequest, bool syncMode) {
    if (explicitRequest) {
        CancelFullscreenDeferral();
        g_daemon.wallpaper.ResetSelection();
        g_daemon.appliedImage.clear();
        g_daemon.appliedStyle = -1;
        g_daemon.recheckAfterApply = false;
        if (g_daemon.applyingWallpaper) {
            g_daemon.applyingWallpaper = false;
            if (g_daemon.applyCancelEvent) SetEvent(g_daemon.applyCancelEvent);
        }
    }
    if (syncMode && g_daemon.applyingWallpaper) return;
    if (!explicitRequest && g_daemon.readingWallpaper) {
        g_daemon.recheckAfterApply = true;
        return;
    }
    if (g_daemon.cfg.noTheme || g_daemon.cfg.theme.empty()) return;

    if (g_daemon.activeDayImg.empty() || g_daemon.activeNightImg.empty()) {
        if (!ResolveActiveThemePair(true, g_daemon.activeDayImg, g_daemon.activeNightImg)) {
            if (!SelectFirstAvailableThemeIfMissing()) return;
        }
    }

    const ULONGLONG now = GetTickCount64();
    bool hasCurReg = false;
    DwStr curReg;
    if (!explicitRequest && !syncMode) {
        if (g_daemon.wallpaper.Blocked()) return;
        curReg = DaemonCurrentWallpaperPath();
        hasCurReg = true;
        if (!IsKnownThemeOrRecentWallpaper(curReg, now)) {
            if (g_daemon.applyingWallpaper) {
                g_daemon.recheckAfterApply = true;
                return;
            }
#ifdef DW_DAEMON_UNIT_TEST
            CheckExternalWallpaper(now);
#else
            EnqueueAsyncSnapshotRead(false);
#endif
            return;
        }
    }
    if (g_daemon.cfg.noTheme || (g_daemon.wallpaper.Blocked() && !explicitRequest)) return;

    const int stage = TargetStage(g_daemon.cfg, g_daemon.simulateHour);
    const DwStr img = (stage == 0) ? g_daemon.activeDayImg : g_daemon.activeNightImg;
    const int style = g_daemon.cfg.wallpaperStyle;
    if (!force && !g_daemon.cfg.autoSwitch) return;

    // In-flight deduplication and immediate preemption when target changed.
    if (g_daemon.applyingWallpaper) {
        if (g_daemon.wallpaper.SameRequest(img.c_str(), style)) {
            return;
        }
        if (!explicitRequest && IsFullscreenAppActive()) {
            ArmFullscreenDeferral();
            return;
        }
        const ULONGLONG oldGen = g_daemon.wallpaper.generation;
        const ULONGLONG gen = g_daemon.wallpaper.Begin(img.c_str(), style, now);
        g_daemon.appliedImage.clear();
        g_daemon.appliedStyle = -1;
        g_daemon.applyingWallpaper = true;
        EnqueueAsyncWallpaperApply(img.c_str(), style, gen);
        UpdateWallpaperPollTimer();
        if (g_daemon.traceEnabled) {
            char detail[96];
            AsciiBuf b(detail, sizeof(detail));
            b.str("old_gen="); b.u64(oldGen);
            b.str(" new_gen="); b.u64(gen);
            LogBootTrace("personalize_preempted", b.data);
        }
        return;
    }

    bool matches = true;
    if (g_daemon.wallpaper.HasBaseline()) {
        for (size_t i = 0; i < g_daemon.wallpaper.observed.size(); ++i) {
            const wchar_t* obsImg = g_daemon.wallpaper.observed[i].image.c_str();
            if ((SameWallpaperPath(obsImg, g_daemon.activeDayImg.c_str()) ||
                 SameWallpaperPath(obsImg, g_daemon.activeNightImg.c_str())) &&
                !SameWallpaperPath(obsImg, img.c_str())) {
                matches = false;
            }
        }
    } else {
        if (!hasCurReg) curReg = DaemonCurrentWallpaperPath();
        if (!curReg.empty() && !SameWallpaperPath(curReg.c_str(), img.c_str())) {
            matches = false;
        }
    }
    if (!force && matches && SameWallpaperPath(img.c_str(), g_daemon.appliedImage.c_str()) &&
        style == g_daemon.appliedStyle) {
        return;
    }
    if (!explicitRequest && !g_daemon.wallpaper.CanRequest(img.c_str(), style)) return;

    // P1: Fullscreen game / presentation avoidance for automatic background switches.
    if (!explicitRequest && !syncMode && IsFullscreenAppActive()) {
        ArmFullscreenDeferral();
        return;
    }

    const ULONGLONG gen = g_daemon.wallpaper.Begin(img.c_str(), style, now);
    g_daemon.appliedImage.clear();
    g_daemon.appliedStyle = -1;

    if (syncMode) {
        g_daemon.applyingWallpaper = true;
        bool ok = DaemonApplyWallpaper(img.c_str(), style);
        g_daemon.applyingWallpaper = false;
        g_daemon.wallpaper.Applied(ok);
        if (ok) {
            g_daemon.lastApplyTick = GetTickCount64();
            g_daemon.appliedImage = img;
            g_daemon.appliedStyle = style;
        }
        return;
    }

    g_daemon.applyingWallpaper = true;
    EnqueueAsyncWallpaperApply(img.c_str(), style, gen);
    UpdateWallpaperPollTimer();
}

void ReloadConfigFromDisk(bool applyImmediately, bool explicitSelection) {
    const DwStr prevTheme = g_daemon.cfg.theme;
    const bool prevNoTheme = g_daemon.cfg.noTheme;
    const DwStr prevDayImg = g_daemon.activeDayImg;
    const DwStr prevNightImg = g_daemon.activeNightImg;

    DaemonLoadConfig(g_daemon.cfg);
    RefreshDaemonLanguage();
    g_daemon.activeDayImg.clear();
    g_daemon.activeNightImg.clear();
    if (!g_daemon.cfg.noTheme && !g_daemon.cfg.theme.empty()) {
        if (!ResolveActiveThemePair(true, g_daemon.activeDayImg, g_daemon.activeNightImg)) {
            SelectFirstAvailableThemeIfMissing();
        }
    }
    RearmScheduler();
    if (applyImmediately) {
        const bool themeChanged =
            !g_daemon.cfg.noTheme &&
            (prevNoTheme ||
             !prevTheme.equals(g_daemon.cfg.theme) ||
             (!prevDayImg.empty() && !g_daemon.activeDayImg.empty() &&
              !SameWallpaperPath(prevDayImg.c_str(), g_daemon.activeDayImg.c_str())) ||
             (!prevNightImg.empty() && !g_daemon.activeNightImg.empty() &&
              !SameWallpaperPath(prevNightImg.c_str(), g_daemon.activeNightImg.c_str())));
        ApplyCurrent(true, explicitSelection || themeChanged);
    }
    // P3: If user enabled zero-resident scheduled mode, exit background daemon cleanly (0 MB).
    if (g_daemon.cfg.zeroResident && g_daemon.cfg.autoSwitch && g_daemon.cfg.switchMode == 0 && g_daemon.hwnd) {
        DestroyWindow(g_daemon.hwnd);
    }
}

// ---------------------------------------------------------------------------
// Tray menu
// ---------------------------------------------------------------------------
void ShowTrayMenu() {
    WakeFromEfficiencyMode();
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, IDM_SHOW_UI, AppText(L"Show window", L"\u6253\u5f00\u4e3b\u7a97\u53e3"));
    AppendMenuW(m, MF_STRING, IDM_APPLY_NOW, AppText(L"Apply now", L"\u7acb\u5373\u5e94\u7528"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g_daemon.cfg.autoSwitch ? MF_CHECKED : 0), IDM_TOGGLE_AUTO_SWITCH,
                AppText(L"Switch wallpapers automatically", L"\u81ea\u52a8\u5207\u6362\u58c1\u7eb8"));

    HMENU swmode = CreatePopupMenu();
    AppendMenuW(swmode, MF_STRING | (g_daemon.cfg.switchMode == 0 ? MF_CHECKED : 0),
                IDM_SWITCHMODE_BASE, AppText(L"Schedule", L"\u5b9a\u65f6\u5207\u6362"));
    AppendMenuW(swmode, MF_STRING | (g_daemon.cfg.switchMode == 1 ? MF_CHECKED : 0),
                IDM_SWITCHMODE_BASE + 1, AppText(L"Follow system theme", L"\u8ddf\u968f\u7cfb\u7edf\u5916\u89c2"));
    AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(swmode), AppText(L"Switch mode", L"\u5207\u6362\u6a21\u5f0f"));

    AppendMenuW(m, MF_STRING | (g_daemon.cfg.startOnBoot ? MF_CHECKED : 0), IDM_TOGGLE_AUTOSTART,
                AppText(L"Start with Windows", L"\u968f Windows \u542f\u52a8"));

    HMENU appearance = CreatePopupMenu();
    AppendMenuW(appearance, MF_STRING | (g_daemon.cfg.appearance == 0 ? MF_CHECKED : 0),
                IDM_APPEARANCE_BASE, AppText(L"System", L"\u8ddf\u968f\u7cfb\u7edf"));
    AppendMenuW(appearance, MF_STRING | (g_daemon.cfg.appearance == 1 ? MF_CHECKED : 0),
                IDM_APPEARANCE_BASE + 1, AppText(L"Light", L"\u6d45\u8272"));
    AppendMenuW(appearance, MF_STRING | (g_daemon.cfg.appearance == 2 ? MF_CHECKED : 0),
                IDM_APPEARANCE_BASE + 2, AppText(L"Dark", L"\u6df1\u8272"));
    AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(appearance), AppText(L"Appearance", L"\u5916\u89c2"));

    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_QUIT, AppText(L"Quit", L"\u9000\u51fa"));

    SetForegroundWindow(g_daemon.hwnd);
    POINT pt{};
    GetCursorPos(&pt);
    int cmd = static_cast<int>(
        TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_daemon.hwnd, nullptr));
    DestroyMenu(m);

    switch (cmd) {
    case IDM_SHOW_UI:
        LaunchOrShowUi(g_daemon.uiLaunchArgs.c_str());
        break;
    case IDM_APPLY_NOW:
        ApplyCurrent(true, true);
        break;
    case IDM_TOGGLE_AUTO_SWITCH:
        g_daemon.cfg.autoSwitch = !g_daemon.cfg.autoSwitch;
        DaemonSaveConfig(g_daemon.cfg);
        RearmScheduler();
        if (g_daemon.cfg.autoSwitch) ApplyCurrent(true, false);
        NotifyUiStateSync();
        break;
    case IDM_TOGGLE_AUTOSTART: {
        const bool desired = !g_daemon.cfg.startOnBoot;
        const wchar_t* startArgs =
            (g_daemon.cfg.zeroResident && g_daemon.cfg.autoSwitch && g_daemon.cfg.switchMode == 0)
                ? L"--apply"
                : L"--autostart";
        const bool ok = desired ? DynEnableAutoStart(ExePath(), startArgs) : DynDisableAutoStart();
        g_daemon.cfg.startOnBoot = ok ? desired : DynIsAutoStartEnabled();
        DaemonSaveConfig(g_daemon.cfg);
        NotifyUiStateSync();
        break;
    }
    case IDM_APPEARANCE_BASE:
    case IDM_APPEARANCE_BASE + 1:
    case IDM_APPEARANCE_BASE + 2:
        g_daemon.cfg.appearance = cmd - IDM_APPEARANCE_BASE;
        DaemonSaveConfig(g_daemon.cfg);
        NotifyUiStateSync();
        break;
    case IDM_SWITCHMODE_BASE:
    case IDM_SWITCHMODE_BASE + 1:
        g_daemon.cfg.switchMode = cmd - IDM_SWITCHMODE_BASE;
        DaemonSaveConfig(g_daemon.cfg);
        RearmScheduler();
        if (g_daemon.cfg.autoSwitch) ApplyCurrent(true, false);
        NotifyUiStateSync();
        break;
    case IDM_QUIT:
        RequestUiQuitAndWait();
        DestroyWindow(g_daemon.hwnd);
        return;
    default:
        break;
    }
    ScheduleIdleTrim();
}

// ---------------------------------------------------------------------------
// Deferred IPC command processor
// ---------------------------------------------------------------------------
void ProcessQueuedIpc() {
    WakeFromEfficiencyMode();
    DwArray<DwIpcMessage> batch;
    EnterCriticalSection(&g_daemon.ipcLock);
    batch.swap(g_daemon.pendingIpc);
    LeaveCriticalSection(&g_daemon.ipcLock);

    for (size_t i = 0; i < batch.size(); ++i) {
        const DwIpcMessage& msg = batch[i];
        switch (msg.cmd) {
        case IpcCmd::ShowUi: {
            const wchar_t* args = msg.payload.empty() ? g_daemon.uiLaunchArgs.c_str() : msg.payload.c_str();
            LaunchOrShowUi(args);
            break;
        }
        case IpcCmd::SetTheme:
            if (!msg.payload.empty()) {
                DaemonLoadConfig(g_daemon.cfg);
                RefreshDaemonLanguage();
                const bool cacheMatches = g_daemon.cfg.cachedThemeName.equals(msg.payload);
                g_daemon.cfg.theme = msg.payload;
                g_daemon.cfg.noTheme = false;
                if (!cacheMatches) {
                    ClearThemeCache(g_daemon.cfg);
                }
                g_daemon.activeDayImg.clear();
                g_daemon.activeNightImg.clear();
                ResolveActiveThemePair(true, g_daemon.activeDayImg, g_daemon.activeNightImg);
                DaemonSaveConfig(g_daemon.cfg);
                RearmScheduler();
                ApplyCurrent(true, true);
                NotifyUiStateSync();
            }
            break;
        case IpcCmd::ReloadConfigAndApply:
            ReloadConfigFromDisk(true, false);
            break;
        case IpcCmd::ApplyNow:
            ApplyCurrent(true, true);
            break;
        case IpcCmd::QuitDaemon:
            RequestUiQuitAndWait();
            DestroyWindow(g_daemon.hwnd);
            return;
        case IpcCmd::DaemonStateSync:
        case IpcCmd::QuitUi:
            break;
        }
    }
    ScheduleIdleTrim();
}

// ---------------------------------------------------------------------------
// Uninstall (pure Win32, zero common-controls.manifest dependency)
// ---------------------------------------------------------------------------
DwStr RegisteredInstallDir() {
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kUninstallKey, L"InstallLocation",
                     RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS) {
        return DwStr();
    }
    return DwStr(buf);
}

bool SameDirPath(const DwStr& a, const DwStr& b) {
    if (a.empty() || b.empty()) return false;
    DwStr ta = a, tb = b;
    while (ta.size() > 3 && (ta.back() == L'\\' || ta.back() == L'/')) ta.popBack();
    while (tb.size() > 3 && (tb.back() == L'\\' || tb.back() == L'/')) tb.popBack();
    return ta.equalsI(tb);
}

bool ShouldRemoveInstallDir(const DwStr& exeDir, const DwStr& registeredDir) {
    if (exeDir.empty()) return false;
    if (SameDirPath(exeDir, registeredDir)) return true;
    wchar_t local[MAX_PATH * 2] = {};
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH * 2);
    if (len == 0 || len >= MAX_PATH * 2) {
        if (FAILED(DynSHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local))) return false;
    }
    DwStr defDir = JoinPath(JoinPath(local, L"Programs").c_str(), kAppDisplay);
    return SameDirPath(exeDir, defDir);
}

void TerminateClassWindows(const wchar_t* cls, bool useIpcQuit, IpcCmd cmd) {
    HWND h = nullptr;
    while ((h = FindWindowExW(nullptr, h, cls, nullptr)) != nullptr) {
        if (useIpcQuit) {
            if (!SendIpcToWindow(h, cmd, L"", 1500, false)) {
                PostMessageW(h, kQuitMsg, 0, 0);
            }
        } else {
            PostMessageW(h, kQuitMsg, 0, 0);
        }
    }
}

void DoUninstall() {
    DwStr exeD = ExeDir();
    DwStr regDir = RegisteredInstallDir();
    const bool removeDir = ShouldRemoveInstallDir(exeD, regDir);
    const bool zh = InstalledLanguageIsChinese();
    auto tr = [zh](const wchar_t* en, const wchar_t* cn) { return zh ? cn : en; };
    const wchar_t* title = tr(L"Dynamic Wallpapers Uninstall", L"\u5378\u8f7d Dynamic Wallpapers");

    DwStr prompt(tr(L"Uninstall Dynamic Wallpapers?", L"\u786e\u5b9a\u5378\u8f7d Dynamic Wallpapers \u5417\uff1f"));
    prompt.append(L"\n\n");
    prompt.append(removeDir
        ? tr(L"This will remove the application folder.", L"\u8fd9\u5c06\u5220\u9664\u5e94\u7528\u6587\u4ef6\u5939\u3002")
        : tr(L"This will remove the application files and keep their parent folder.",
             L"\u8fd9\u5c06\u5220\u9664\u5e94\u7528\u6587\u4ef6\uff0c\u4f46\u4fdd\u7559\u5176\u6240\u5728\u6587\u4ef6\u5939\u3002"));
    prompt.append(L"\n\n");
    prompt.append(tr(
        L"Desktop and Start menu shortcuts, startup entries, settings, and user themes will also be removed."
        L" User data is stored in %APPDATA%\\Dynamic Wallpapers.",
        L"\u684c\u9762\u548c\u5f00\u59cb\u83dc\u5355\u5feb\u6377\u65b9\u5f0f\u3001\u542f\u52a8\u9879\u3001\u8bbe\u7f6e\u548c\u7528\u6237\u4e3b\u9898\u4e5f\u5c06\u88ab\u5220\u9664\u3002"
        L"\u7528\u6237\u6570\u636e\u4f4d\u4e8e %APPDATA%\\Dynamic Wallpapers\u3002"));

    if (MessageBoxW(nullptr, prompt.c_str(), title, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
    }

    for (int round = 0; round < 3; ++round) {
        bool any = FindIpcWindow(kUiWindowClass, true) != nullptr ||
                   FindIpcWindow(kLegacyUiWindowClass, true) != nullptr ||
                   FindIpcWindow(kSetupWindowClass, true) != nullptr ||
                   FindIpcWindow(kDaemonWindowClass, true) != nullptr;
        TerminateClassWindows(kUiWindowClass, true, IpcCmd::QuitUi);
        TerminateClassWindows(kLegacyUiWindowClass, false, IpcCmd::QuitUi);
        TerminateClassWindows(kSetupWindowClass, false, IpcCmd::QuitUi);
        TerminateClassWindows(kDaemonWindowClass, true, IpcCmd::QuitDaemon);
        if (!any) break;
        Sleep(600);
    }

    DynDisableZeroResidentSchedule();
    DynDisableAutoStart();
    DeleteLegacyRunEntries();

    DwStr appdata = RoamingAppDataRoot();
    const wchar_t* names[3] = {kAppDisplay, kLegacyDisplay, kLegacyChineseDisplay};
    if (!appdata.empty()) {
        DwStr smBase = JoinPath(appdata.c_str(), L"Microsoft\\Windows\\Start Menu\\Programs");
        for (int i = 0; i < 3; ++i) {
            DwStr smDir = JoinPath(smBase.c_str(), names[i]);
            DwStr lnk = JoinPath(smDir.c_str(), names[i]);
            lnk.append(L".lnk");
            DeleteFileW(lnk.c_str());
            RemoveDirectoryW(smDir.c_str());
        }
    }

    wchar_t desktop[MAX_PATH * 2] = {};
    if (SUCCEEDED(DynSHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktop)) && desktop[0]) {
        for (int i = 0; i < 3; ++i) {
            DwStr lnk = JoinPath(desktop, names[i]);
            lnk.append(L".lnk");
            DeleteFileW(lnk.c_str());
        }
    }

    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallKey);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\TimeWall");

    auto runHiddenCmd = [](DwStr& cmd) {
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
    };

    DwStr ad = AppDataDir();
    if (!ad.empty()) {
        DwStr cmd(L"cmd.exe /c rmdir /s /q \"");
        cmd.append(ad);
        cmd.appendChar(L'"');
        runHiddenCmd(cmd);
    }
    if (!appdata.empty()) {
        DwStr leg = JoinPath(appdata.c_str(), kLegacyDisplay);
        DwStr cmd(L"cmd.exe /c rmdir /s /q \"");
        cmd.append(leg);
        cmd.appendChar(L'"');
        runHiddenCmd(cmd);
    }

    MessageBoxW(nullptr,
                tr(L"The application files will be removed in a few seconds.",
                   L"\u5e94\u7528\u6587\u4ef6\u5c06\u5728\u51e0\u79d2\u540e\u79fb\u9664\u3002"),
                title, MB_OK | MB_ICONINFORMATION);

    DwStr self = ExePath();
    DwStr uiExe = JoinPath(exeD.c_str(), kUiExeName);
    DwStr iconFile = JoinPath(exeD.c_str(), kShellIconFile);
    DwStr bat(L"cmd.exe /c ping 127.0.0.1 -n 3 > nul & del /f /q \"");
    bat.append(self);
    bat.appendChar(L'"');
    if (FileExists(uiExe.c_str())) {
        bat.append(L" & del /f /q \"");
        bat.append(uiExe);
        bat.appendChar(L'"');
    }
    if (!removeDir && FileExists(iconFile.c_str())) {
        bat.append(L" & del /f /q \"");
        bat.append(iconFile);
        bat.appendChar(L'"');
    }
    if (removeDir) {
        bat.append(L" & rmdir /s /q \"");
        bat.append(exeD);
        bat.appendChar(L'"');
    }
    runHiddenCmd(bat);
}

// ---------------------------------------------------------------------------
// Daemon hidden window procedure
// ---------------------------------------------------------------------------
LRESULT CALLBACK DaemonWndProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (g_daemon.taskbarCreatedMsg && msg == g_daemon.taskbarCreatedMsg) {
        WakeFromEfficiencyMode();
        if (g_daemon.applyWakeEvent) {
            SetEvent(g_daemon.applyWakeEvent);
        }
        g_daemon.trayAdded = false;
        g_daemon.trayRetryAttempt = 0;
        g_daemon.trayRetryStartedMs = 0;
        AddTrayIcon();
        return 0;
    }

    switch (msg) {
    case WM_COPYDATA: {
        const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(l);
        DwIpcMessage ipcMsg;
        if (!ParseIpcCopyData(cds, ipcMsg)) return FALSE;

        EnterCriticalSection(&g_daemon.ipcLock);
        g_daemon.pendingIpc.pushBackMove(ipcMsg);
        LeaveCriticalSection(&g_daemon.ipcLock);
        PostMessageW(h, kIpcExecMsg, 0, 0);
        return kIpcAck;
    }

    case kIpcExecMsg:
        ProcessQueuedIpc();
        return 0;

    case kTrayCallbackMsg:
        if (l == WM_LBUTTONUP || l == WM_LBUTTONDBLCLK) {
            WakeFromEfficiencyMode();
            LaunchOrShowUi(g_daemon.uiLaunchArgs.c_str());
            ScheduleIdleTrim();
        } else if (l == WM_RBUTTONUP || l == WM_CONTEXTMENU) {
            ShowTrayMenu();
        }
        return 0;

    case kQuitMsg:
        RequestUiQuitAndWait();
        DestroyWindow(h);
        return 0;

    case kScheduleFiredMsg:
        WakeFromEfficiencyMode();
        if (g_daemon.cfg.autoSwitch && g_daemon.cfg.switchMode == 0) {
            ApplyCurrent(true, false);
        }
        RearmScheduler();
        if (!g_daemon.applyingWallpaper && !g_daemon.readingWallpaper) ScheduleIdleTrim();
        return 0;

    case kPersonalizeChangedMsg:
        WakeFromEfficiencyMode();
        if (g_daemon.cfg.autoSwitch && g_daemon.cfg.switchMode == 1) {
            if (g_daemon.traceEnabled) {
                LogBootTrace("personalize_changed", SystemUsesDarkMode() ? "dark=1" : "dark=0");
            }
            ApplyCurrent(false, false);
        }
        RearmScheduler();
        if (!g_daemon.applyingWallpaper && !g_daemon.readingWallpaper) ScheduleIdleTrim();
        return 0;

    case kFullscreenCheckMsg:
        CheckFullscreenDeferralAndApply();
        return 0;

    case kApplyAsyncDoneMsg: {
        ReapFinishedApplyThread();
        const bool ok = (w != 0);
        const ULONGLONG gen = static_cast<ULONGLONG>(l);
        if (gen == g_daemon.wallpaper.generation) {
            g_daemon.applyingWallpaper = false;
            g_daemon.wallpaper.Applied(ok);
            const ULONGLONG now = GetTickCount64();
            if (ok) {
                g_daemon.lastApplyTick = now;
            }
            if (g_daemon.traceEnabled) {
                char detail[64];
                AsciiBuf b(detail, sizeof(detail));
                b.str("ok="); b.u64(ok ? 1 : 0);
                b.str(" gen="); b.u64(gen);
                LogBootTrace("apply_done", b.data);
            }
            DwArray<DwMonitorWallpaper> postSnap;
            bool hasPostSnap = false;
            if (g_daemon.applyLockInit) {
                EnterCriticalSection(&g_daemon.applyLock);
                if (g_daemon.hasPostApplySnapshot && g_daemon.postApplySnapshotGen == gen) {
                    postSnap.moveFrom(g_daemon.postApplySnapshot);
                    hasPostSnap = !postSnap.empty();
                    g_daemon.hasPostApplySnapshot = false;
                    g_daemon.postApplySnapshotGen = 0;
                }
                LeaveCriticalSection(&g_daemon.applyLock);
            }
            if (ok) {
                if (hasPostSnap) {
                    ProcessWallpaperSnapshotResult(true, postSnap, gen, now, "post_apply_snapshot");
                } else {
#ifdef DW_DAEMON_UNIT_TEST
                    CheckExternalWallpaper(now);
#else
                    EnqueueAsyncSnapshotRead(false);
#endif
                }
            } else {
                g_daemon.appliedImage.clear();
                g_daemon.appliedStyle = -1;
            }
            if (g_daemon.recheckAfterApply && !g_daemon.applyingWallpaper && !g_daemon.readingWallpaper) {
                g_daemon.recheckAfterApply = false;
                if (g_daemon.cfg.autoSwitch && !g_daemon.cfg.noTheme) {
                    ApplyCurrent(false, false);
                }
            }
            UpdateWallpaperPollTimer();
            if (!g_daemon.applyingWallpaper && !g_daemon.readingWallpaper) {
                ScheduleIdleTrim();
            }
        }
        return 0;
    }

    case kSnapshotAsyncDoneMsg: {
        ReapFinishedApplyThread();
        const ULONGLONG gen = static_cast<ULONGLONG>(l);
        DwArray<DwMonitorWallpaper> snap;
        bool readOk = false;
        bool followApply = false;
        if (g_daemon.applyLockInit) {
            EnterCriticalSection(&g_daemon.applyLock);
            if (g_daemon.asyncSnapshotGen == gen) {
                snap.moveFrom(g_daemon.asyncSnapshot);
                readOk = g_daemon.asyncSnapshotOk;
                followApply = g_daemon.asyncSnapshotFollowApply;
            }
            LeaveCriticalSection(&g_daemon.applyLock);
        }
        g_daemon.readingWallpaper = false;

        if (gen == g_daemon.wallpaper.generation && !g_daemon.cfg.noTheme && !g_daemon.applyingWallpaper) {
            ProcessWallpaperSnapshotResult(readOk, snap, gen, GetTickCount64(), "async_snapshot");
        }
        if (g_daemon.recheckAfterApply && !g_daemon.applyingWallpaper && !g_daemon.readingWallpaper) {
            g_daemon.recheckAfterApply = false;
            if (g_daemon.cfg.autoSwitch && !g_daemon.cfg.noTheme) {
                ApplyCurrent(false, false);
            }
        } else if (followApply && !g_daemon.applyingWallpaper && !g_daemon.readingWallpaper &&
                   g_daemon.cfg.autoSwitch && !g_daemon.cfg.noTheme && !g_daemon.wallpaper.NeedsPoll()) {
            ApplyCurrent(false, false);
        }
        UpdateWallpaperPollTimer();
        if (!g_daemon.applyingWallpaper && !g_daemon.readingWallpaper && !g_daemon.wallpaper.NeedsPoll()) {
            ScheduleIdleTrim();
        }
        return 0;
    }

    case WM_TIMER:
        if (w == kTimerWallpaper) {
#ifdef DW_DAEMON_UNIT_TEST
            CheckExternalWallpaper();
            if (g_daemon.cfg.autoSwitch && !g_daemon.cfg.noTheme && !g_daemon.wallpaper.NeedsPoll()) {
                ApplyCurrent(false, false);
            }
            UpdateWallpaperPollTimer();
            if (!g_daemon.applyingWallpaper && !g_daemon.wallpaper.NeedsPoll()) {
                ScheduleIdleTrim();
            }
#else
            if (g_daemon.cfg.noTheme) {
                UpdateWallpaperPollTimer();
            } else {
                EnqueueAsyncSnapshotRead(true);
            }
#endif
            return 0;
        }
        if (w == kTimerWarmup) {
            KillTimer(h, kTimerWarmup);
            if (!g_daemon.warmupDone) {
                g_daemon.warmupDone = true;
                if (!g_daemon.cfg.noTheme &&
                    !g_daemon.activeDayImg.empty() && !g_daemon.activeNightImg.empty()) {
                    const int stage = TargetStage(g_daemon.cfg, g_daemon.simulateHour);
                    g_daemon.warmupPrefetchImg = (stage == 0)
                        ? g_daemon.activeNightImg
                        : g_daemon.activeDayImg;
                } else {
                    g_daemon.warmupPrefetchImg.clear();
                }
                g_daemon.warmupThread = CreateThread(
                    nullptr, kApplyWorkerStackBytes, ShortLivedWarmupWorkerProc,
                    nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
            }
            return 0;
        }
        if (w == kTimerTrayRetry) {
            KillTimer(h, kTimerTrayRetry);
            g_daemon.trayRetryTimerActive = false;
            if (!g_daemon.trayAdded) {
                AddTrayIcon();
            }
            return 0;
        }
        if (w == kTimerIdleTrim) {
            PerformIdleTrim();
            return 0;
        }
        if (w == kTimerFullscreenCheck) {
            CheckFullscreenDeferralAndApply();
            return 0;
        }
        if (w == kTimerAutostartMigrate) {
            KillTimer(h, kTimerAutostartMigrate);
            WakeFromEfficiencyMode();
            const bool en = DynIsAutoStartEnabled();
            if (en != g_daemon.cfg.startOnBoot) {
                g_daemon.cfg.startOnBoot = en;
                DaemonSaveConfig(g_daemon.cfg);
            }
            if (g_daemon.cfg.startOnBoot) {
                DynEnableAutoStart(ExePath(), L"--autostart");
            }
            ScheduleIdleTrim();
            return 0;
        }
        break;

    case WM_TIMECHANGE:
        WakeFromEfficiencyMode();
        RearmScheduler();
        if (g_daemon.cfg.autoSwitch) ApplyCurrent(true, false);
        if (!g_daemon.applyingWallpaper && !g_daemon.readingWallpaper) ScheduleIdleTrim();
        return 0;

    case WM_DISPLAYCHANGE:
#ifdef DW_DAEMON_UNIT_TEST
        CheckExternalWallpaper();
        ScheduleIdleTrim();
#else
        EnqueueAsyncSnapshotRead(false);
        if (!g_daemon.applyingWallpaper && !g_daemon.readingWallpaper) ScheduleIdleTrim();
#endif
        return 0;

    case WM_POWERBROADCAST:
        if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND) {
            WakeFromEfficiencyMode();
            RearmScheduler();
            if (g_daemon.cfg.autoSwitch) ApplyCurrent(true, false);
            if (!g_daemon.applyingWallpaper && !g_daemon.readingWallpaper) ScheduleIdleTrim();
        }
        return TRUE;

    case WM_SETTINGCHANGE:
        if (l && EqualsIW(reinterpret_cast<const wchar_t*>(l), L"ImmersiveColorSet")) {
            if (g_daemon.cfg.autoSwitch && g_daemon.cfg.switchMode == 1) {
                WakeFromEfficiencyMode();
                ApplyCurrent(false, false);
                if (!g_daemon.applyingWallpaper && !g_daemon.readingWallpaper) ScheduleIdleTrim();
            }
        } else if (w == SPI_SETDESKWALLPAPER) {
#ifdef DW_DAEMON_UNIT_TEST
            CheckExternalWallpaper();
            if (!g_daemon.wallpaper.NeedsPoll()) ScheduleIdleTrim();
#else
            EnqueueAsyncSnapshotRead(false);
            if (!g_daemon.applyingWallpaper && !g_daemon.readingWallpaper && !g_daemon.wallpaper.NeedsPoll()) {
                ScheduleIdleTrim();
            }
#endif
        }
        return 0;

    case WM_DESTROY:
        KillTimer(h, kTimerWallpaper);
        KillTimer(h, kTimerAutostartMigrate);
        KillTimer(h, kTimerTrayRetry);
        KillTimer(h, kTimerIdleTrim);
        KillTimer(h, kTimerFullscreenCheck);
        KillTimer(h, kTimerWarmup);
        g_daemon.trayRetryTimerActive = false;
        g_daemon.idleTrimTimerActive = false;
        ShutdownWorkersAndSchedulers();
        RemoveTrayIcon();
        if (g_daemon.trayIcon) {
            DestroyIcon(g_daemon.trayIcon);
            g_daemon.trayIcon = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(h, msg, w, l);
}

void AppendUiArg(DwStr& args, const DwStr& arg) {
    if (!args.empty()) args.appendChar(L' ');
    if (arg.findChar(L' ', 0) != static_cast<size_t>(-1) && arg.front() != L'"') {
        args.appendChar(L'"');
        args.append(arg);
        args.appendChar(L'"');
    } else {
        args.append(arg);
    }
}

bool ForwardIpcWithRetry(IpcCmd cmd, const wchar_t* payload) {
    for (int i = 0; i < 15; ++i) {
        if (SendIpcToDaemon(cmd, payload, 2000)) return true;
        Sleep(40);
    }
    return false;
}

bool AcquireDaemonMutex(const wchar_t* name) {
    if (!name || !name[0]) return false;
    HANDLE h = CreateMutexW(nullptr, FALSE, name);
    if (!h) return false;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        return false;
    }
    g_daemon.daemonMutex = h;
    return true;
}

void ReleaseDaemonMutex() {
    if (g_daemon.daemonMutex) {
        CloseHandle(g_daemon.daemonMutex);
        g_daemon.daemonMutex = nullptr;
    }
}

} // namespace

#ifndef DW_DAEMON_UNIT_TEST
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    // P1: Disable IME before creating any window so MSCTF.dll (1.4 MB) is never loaded.
    DisableImeForProcess();

    SYSTEMTIME entryTime{};
    GetLocalTime(&entryTime);
    const ULONGLONG entryTick = GetTickCount64();
    g_daemon.processStartTick = entryTick;
    LARGE_INTEGER freq{}, tStart{}, tDpiMutex{}, tConfig{}, tWindow{};
    LARGE_INTEGER tFastPathStart{}, tFastPathEnd{}, tTrayStart{}, tTrayEnd{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&tStart);

    SetDpiAwarePerMonitorV2();
    SetProcessShutdownParameters(0x3FF, SHUTDOWN_NORETRY);
    g_daemon.hInst = hInst;

    // Parse CLI arguments without shell32's CommandLineToArgvW.
    DwArray<DwStr> args;
    ParseCommandLine(GetCommandLineW(), args);
    bool wantApplyOnly = false;
    bool wantShow = false;
    bool wantHidden = false;
    bool wantUninstall = false;
    bool wantBootBench = false;
    bool wantBootTrace = false;
    bool wantInstallAutostart = false;
    bool wantRemoveAutostart = false;
    bool wantMigrateAutostart = false;
    DwStr setTheme, addThemeFolder, delThemeName;

    for (size_t i = 1; i < args.size(); ++i) {
        const DwStr& a = args[i];
        if (a.equals(L"--apply")) wantApplyOnly = true;
        else if (a.equals(L"--show")) wantShow = true;
        else if (a.equals(L"--autostart") || a.equals(L"--background") || a.equals(L"--tray")) wantHidden = true;
        else if (a.equals(L"--uninstall")) wantUninstall = true;
        else if (a.equals(L"--boot-bench")) wantBootBench = true;
        else if (a.equals(L"--boot-trace")) wantBootTrace = true;
        else if (a.equals(L"--install-autostart")) wantInstallAutostart = true;
        else if (a.equals(L"--remove-autostart")) wantRemoveAutostart = true;
        else if (a.equals(L"--migrate-autostart")) wantMigrateAutostart = true;
        else if (a.startsWith(L"--simulate-hour=")) {
            g_daemon.simulateHour = ParseIntW(a.c_str() + 16, -1);
            AppendUiArg(g_daemon.uiLaunchArgs, a);
        } else if (a.startsWith(L"--set-theme=")) {
            setTheme = a.substr(12);
        } else if (a.startsWith(L"--add-theme=")) {
            addThemeFolder = a.substr(12);
        } else if (a.startsWith(L"--delete-theme=")) {
            delThemeName = a.substr(15);
        } else if (a.startsWith(L"--add-theme-ui=") ||
                   a.startsWith(L"--hover-card=") ||
                   a.equals(L"--solid") || a.equals(L"--opaque") ||
                   a.equals(L"--self-glass") || a.equals(L"--no-acrylic") ||
                   a.equals(L"--acrylic") || a.equals(L"--mica") ||
                   a.equals(L"--win10")) {
            AppendUiArg(g_daemon.uiLaunchArgs, a);
        }
    }

    // One-shot autostart CLI flags.
    if (wantInstallAutostart) {
        const bool ok = DynEnableAutoStart(ExePath(), L"--autostart");
        if (ok) {
            DwConfig c;
            DaemonLoadConfig(c);
            c.startOnBoot = true;
            DaemonSaveConfig(c);
        }
        return ok ? 0 : 1;
    }
    if (wantRemoveAutostart) {
        const bool ok = DynDisableAutoStart();
        if (ok) {
            DwConfig c;
            DaemonLoadConfig(c);
            c.startOnBoot = false;
            DaemonSaveConfig(c);
        }
        return ok ? 0 : 1;
    }
    if (wantMigrateAutostart) {
        const bool enabled = DynIsAutoStartEnabled();
        DwConfig c;
        DaemonLoadConfig(c);
        if (enabled != c.startOnBoot) {
            c.startOnBoot = enabled;
            DaemonSaveConfig(c);
        }
        bool ok = true;
        if (c.startOnBoot || enabled) {
            ok = DynEnableAutoStart(ExePath(), L"--autostart");
            if (ok && !c.startOnBoot) {
                c.startOnBoot = true;
                DaemonSaveConfig(c);
            }
        }
        return ok ? 0 : 1;
    }
    if (wantUninstall) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = hInst;
        wc.lpszClassName = kHelperWindowClass;
        RegisterClassExW(&wc);
        HWND helper = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1,
                                      nullptr, nullptr, hInst, nullptr);
        DoUninstall();
        if (helper) DestroyWindow(helper);
        return 0;
    }

    // Single-instance check.
    DwStr benchMutexName;
    if (wantBootBench) {
        benchMutexName.assign(L"Local\\DynamicWallpapers_BootBench_");
        benchMutexName.appendU64(GetCurrentProcessId());
    }
    const wchar_t* mutexName = wantBootBench ? benchMutexName.c_str() : kDaemonMutex;
    if (!wantApplyOnly && !AcquireDaemonMutex(mutexName)) {
        if (!addThemeFolder.empty() || !delThemeName.empty()) return 4;
        if (wantBootBench) {
            const char msg[] = "already_running=1\n";
            WriteBootBenchLine(msg, sizeof(msg) - 1);
            return 0;
        }
        if (!setTheme.empty()) {
            DwConfig c;
            DaemonLoadConfig(c);
            c.theme = setTheme;
            c.noTheme = false;
            ClearThemeCache(c);
            DaemonSaveConfig(c);
            ForwardIpcWithRetry(IpcCmd::SetTheme, setTheme.c_str());
            return 0;
        }
        if (wantHidden && !wantShow && g_daemon.uiLaunchArgs.empty()) {
            return 0;
        }
        ForwardIpcWithRetry(IpcCmd::ShowUi, g_daemon.uiLaunchArgs.c_str());
        return 0;
    }
    QueryPerformanceCounter(&tDpiMutex);

    // Load config via single ReadFile.
    DaemonLoadConfig(g_daemon.cfg);
    RefreshDaemonLanguage();
    QueryPerformanceCounter(&tConfig);

    if (!setTheme.empty()) {
        g_daemon.cfg.theme = setTheme;
        g_daemon.cfg.noTheme = false;
        ClearThemeCache(g_daemon.cfg);
        DaemonSaveConfig(g_daemon.cfg);
    }

    // Scripted one-shot theme import.
    if (!addThemeFolder.empty()) {
        DwStr folder = addThemeFolder;
        while (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/')) folder.popBack();
        size_t sl = folder.findLastOf(L"\\/");
        DwStr name = (sl == static_cast<size_t>(-1)) ? folder : folder.substr(sl + 1);
        DwArray<DwStr> imgs;
        ListImagesSorted(folder.c_str(), imgs);
        if (!imgs.empty()) {
            DwThemeInfo probe;
            DwStr dayImg, nightImg;
            if (LoadThemeFolder(folder.c_str(), name.c_str(), probe)) {
                dayImg.moveFrom(probe.dayImage);
                nightImg.moveFrom(probe.nightImage);
            }
            if (dayImg.empty()) dayImg = JoinPath(folder.c_str(), imgs.front().c_str());
            if (nightImg.empty()) nightImg = JoinPath(folder.c_str(), (imgs.size() > 1 ? imgs.back() : imgs.front()).c_str());
            DwStr outName;
            if (!dayImg.equals(nightImg) && DynImportTheme(name.c_str(), dayImg.c_str(), nightImg.c_str(), outName)) {
                g_daemon.cfg.theme = outName;
                g_daemon.cfg.noTheme = false;
                ClearThemeCache(g_daemon.cfg);
                ResolveActiveThemePair(true, g_daemon.activeDayImg, g_daemon.activeNightImg);
                DaemonSaveConfig(g_daemon.cfg);
            }
        }
    }

    // One-shot --delete-theme=<name>.
    if (!delThemeName.empty()) {
        DwArray<DwThemeInfo> themes;
        DaemonScanThemes(themes);
        int rc = 2;
        for (size_t i = 0; i < themes.size(); ++i) {
            if (themes[i].name.equals(delThemeName)) {
                rc = DynDeleteFolderToRecycleBin(themes[i].folder.c_str()) ? 0 : 3;
                break;
            }
        }
        ReleaseDaemonMutex();
        return rc;
    }

    // One-shot --apply (also used by P3 Zero-Resident Task Scheduler triggers).
    if (wantApplyOnly) {
        if (g_daemon.cfg.noTheme) {
            return 0;
        }
        if (!ResolveActiveThemePair(true, g_daemon.activeDayImg, g_daemon.activeNightImg)) {
            SelectFirstAvailableThemeIfMissing();
        }
        if (!g_daemon.activeDayImg.empty() && !g_daemon.activeNightImg.empty()) {
            const int stage = TargetStage(g_daemon.cfg, g_daemon.simulateHour);
            const DwStr target = (stage == 0) ? g_daemon.activeDayImg : g_daemon.activeNightImg;
            if (!target.empty()) {
                // Fast exit when wallpaper already matches and shell is ready.
                DwStr curReg = DaemonCurrentWallpaperPath();
                if (!curReg.empty() && SameWallpaperPath(curReg.c_str(), target.c_str())) {
                    return 0;
                }
                for (size_t attempt = 0; attempt < kColdBootApplyAttemptCount; ++attempt) {
                    const DWORD delayMs = ApplyBackoffDelayMs(attempt);
                    if (delayMs > 0) Sleep(delayMs);
                    if (!IsDesktopShellReady() && attempt + 1 < kColdBootApplyAttemptCount) {
                        continue;
                    }
                    if (DaemonApplyWallpaper(target.c_str(), g_daemon.cfg.wallpaperStyle)) {
                        break;
                    }
                }
            }
        }
        return 0;
    }

    // P3: Zero-Resident Scheduled Mode (SwitchMode=0 + AutoSwitch=1 + ZeroResident=1):
    // Never stay resident in the tray; --autostart applies once and exits (<50ms),
    // while interactive launches open the UI directly and exit (0 background processes).
    if (!wantBootBench && g_daemon.cfg.zeroResident && g_daemon.cfg.autoSwitch && g_daemon.cfg.switchMode == 0) {
        if (!wantHidden || wantShow || !g_daemon.uiLaunchArgs.empty()) {
            LaunchOrShowUi(g_daemon.uiLaunchArgs.c_str());
        } else if (!g_daemon.cfg.noTheme) {
            if (!ResolveActiveThemePair(true, g_daemon.activeDayImg, g_daemon.activeNightImg)) {
                SelectFirstAvailableThemeIfMissing();
            }
            if (!g_daemon.activeDayImg.empty() && !g_daemon.activeNightImg.empty()) {
                const int stage = TargetStage(g_daemon.cfg, g_daemon.simulateHour);
                const DwStr target = (stage == 0) ? g_daemon.activeDayImg : g_daemon.activeNightImg;
                if (!target.empty()) {
                    for (size_t attempt = 0; attempt < kColdBootApplyAttemptCount; ++attempt) {
                        const DWORD delayMs = ApplyBackoffDelayMs(attempt);
                        if (delayMs > 0) Sleep(delayMs);
                        if (!IsDesktopShellReady() && attempt + 1 < kColdBootApplyAttemptCount) continue;
                        if (DaemonApplyWallpaper(target.c_str(), g_daemon.cfg.wallpaperStyle)) break;
                    }
                }
            }
        }
        ReleaseDaemonMutex();
        return 0;
    }

    // Opt-in cold-boot diagnostic trace.
    const bool enableTrace = wantBootTrace || EnvFlagEnabled(L"DW_BOOT_TRACE") || g_daemon.cfg.bootTrace;
    if (enableTrace) {
        char entryInfo[96];
        AsciiBuf eb(entryInfo, sizeof(entryInfo));
        eb.str("hidden="); eb.u64(wantHidden ? 1 : 0);
        eb.str(" bench="); eb.u64(wantBootBench ? 1 : 0);
        InitBootTrace(true, entryTime, entryTick, tStart, freq, eb.data);

        char cfgInfo[128];
        AsciiBuf cb(cfgInfo, sizeof(cfgInfo));
        cb.str("switch_mode="); cb.i32(g_daemon.cfg.switchMode);
        cb.str(" auto_switch="); cb.u64(g_daemon.cfg.autoSwitch ? 1 : 0);
        cb.str(" start_on_boot="); cb.u64(g_daemon.cfg.startOnBoot ? 1 : 0);
        cb.str(" no_theme="); cb.u64(g_daemon.cfg.noTheme ? 1 : 0);
        LogBootTrace("config_loaded", cb.data);
    }

    InitializeCriticalSection(&g_daemon.ipcLock);
    g_daemon.ipcLockInit = true;

    DwStr benchClassName;
    if (wantBootBench) {
        benchClassName.assign(L"DynamicWallpapersBootBenchHidden_");
        benchClassName.appendU64(GetCurrentProcessId());
    }
    const wchar_t* daemonClassName = wantBootBench ? benchClassName.c_str() : kDaemonWindowClass;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DaemonWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = daemonClassName;
    RegisterClassExW(&wc);

    g_daemon.hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        daemonClassName,
        kAppDisplay,
        WS_POPUP,
        0, 0, 0, 0,
        nullptr, nullptr, hInst, nullptr);
    if (!g_daemon.hwnd) {
        CloseBootTrace();
        UnregisterClassW(daemonClassName, hInst);
        DeleteCriticalSection(&g_daemon.ipcLock);
        g_daemon.ipcLockInit = false;
        ReleaseDaemonMutex();
        return 1;
    }
    ChangeWindowMessageFilterEx(g_daemon.hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    QueryPerformanceCounter(&tWindow);
    LogBootTrace("window_created");

    g_daemon.taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    // Step 1 (zero-race ordering): arm Personalize watch BEFORE reading AppsUseLightTheme
    // and BEFORE loading shell32/Shell_NotifyIconW.
    if (!wantBootBench) {
        const bool armed = ArmPersonalizeWatchEarly();
        char watchInfo[64];
        AsciiBuf wb(watchInfo, sizeof(watchInfo));
        wb.str("armed="); wb.u64(armed ? 1 : 0);
        wb.str(" switch_mode="); wb.i32(g_daemon.cfg.switchMode);
        LogBootTrace("personalize_watch_armed", wb.data);
    }

    // Step 2: Fast-path evaluation against HKCU desktop wallpaper registry key.
    QueryPerformanceCounter(&tFastPathStart);
    bool fastHit = false;
    DwStr targetImg;
    if (!g_daemon.cfg.noTheme && !g_daemon.cfg.theme.empty()) {
        if (ResolveActiveThemePair(!wantHidden, g_daemon.activeDayImg, g_daemon.activeNightImg)) {
            const int stage = TargetStage(g_daemon.cfg, g_daemon.simulateHour);
            targetImg = (stage == 0) ? g_daemon.activeDayImg : g_daemon.activeNightImg;
            if (!targetImg.empty()) {
                DwStr curReg = DaemonCurrentWallpaperPath();
                if (!curReg.empty() && SameWallpaperPath(curReg.c_str(), targetImg.c_str())) {
                    fastHit = true;
                    g_daemon.appliedImage = targetImg;
                    g_daemon.appliedStyle = g_daemon.cfg.wallpaperStyle;
                }
            }
        }
    }
    QueryPerformanceCounter(&tFastPathEnd);
    if (g_daemon.traceEnabled) {
        char fpInfo[96];
        AsciiBuf fb(fpInfo, sizeof(fpInfo));
        fb.str("fast_hit="); fb.u64(fastHit ? 1 : 0);
        fb.str(" target_ready="); fb.u64(targetImg.empty() ? 0 : 1);
        fb.str(" dark="); fb.u64(SystemUsesDarkMode() ? 1 : 0);
        LogBootTrace("fastpath_evaluated", fb.data);
    }

    if (wantBootBench) {
        QueryPerformanceCounter(&tTrayStart);
        AddTrayIcon(GetTickCount64(), false);
        QueryPerformanceCounter(&tTrayEnd);

        char raw[512];
        AsciiBuf b(raw, sizeof(raw));
        b.str("dpi_mutex_ms="); b.qpcMs3(tStart, tDpiMutex, freq);
        b.str(" config_ms="); b.qpcMs3(tDpiMutex, tConfig, freq);
        b.str(" window_ms="); b.qpcMs3(tConfig, tWindow, freq);
        b.str(" tray_ms="); b.qpcMs3(tTrayStart, tTrayEnd, freq);
        b.str(" fastpath_ms="); b.qpcMs3(tFastPathStart, tFastPathEnd, freq);
        b.str(" total_ms="); b.qpcMs3(tStart, tTrayEnd, freq);
        b.str(" fast_hit="); b.u64(fastHit ? 1 : 0);
        b.str(" async_apply_queued=");
        b.u64((!fastHit && !targetImg.empty() && g_daemon.cfg.autoSwitch) ? 1 : 0);
        b.put('\n');
        WriteBootBenchLine(b.data, b.len);

        DestroyWindow(g_daemon.hwnd);
        MSG drain{};
        while (GetMessageW(&drain, nullptr, 0, 0) > 0) {
            TranslateMessage(&drain);
            DispatchMessageW(&drain);
        }
        CloseBootTrace();
        UnregisterClassW(daemonClassName, hInst);
        DeleteCriticalSection(&g_daemon.ipcLock);
        g_daemon.ipcLockInit = false;
        ReleaseDaemonMutex();
        return 0;
    }

    // Step 3 (first-frame preemption): enqueue cold-boot apply BEFORE tray registration
    // and auxiliary initialization; skip fullscreen check on cold-boot first frame.
    if (!fastHit && !g_daemon.cfg.noTheme && g_daemon.cfg.autoSwitch) {
        if (targetImg.empty()) {
            if (!ResolveActiveThemePair(true, g_daemon.activeDayImg, g_daemon.activeNightImg)) {
                SelectFirstAvailableThemeIfMissing();
            }
            if (!g_daemon.activeDayImg.empty() && !g_daemon.activeNightImg.empty()) {
                const int stage = TargetStage(g_daemon.cfg, g_daemon.simulateHour);
                targetImg = (stage == 0) ? g_daemon.activeDayImg : g_daemon.activeNightImg;
            }
        }
        if (!targetImg.empty()) {
            const ULONGLONG gen = g_daemon.wallpaper.Begin(
                targetImg.c_str(), g_daemon.cfg.wallpaperStyle, GetTickCount64());
            g_daemon.applyingWallpaper = true;
            EnqueueAsyncWallpaperApply(targetImg.c_str(), g_daemon.cfg.wallpaperStyle, gen);
            UpdateWallpaperPollTimer();
            LogBootTrace("apply_queued", "source=cold_boot");
        }
    } else if (fastHit) {
        if (!g_daemon.traceWallpaperLogged) {
            g_daemon.traceWallpaperLogged = true;
            LogBootTrace("wallpaper_confirmed", "source=fast_hit");
        }
        if (g_daemon.cfg.switchMode == 1) {
            SetTimer(g_daemon.hwnd, kTimerWarmup, 500, nullptr);
        }
    }

    // Arm single-thread waitable timer / registry watch (0 extra threads!).
    RearmScheduler();
    LogBootTrace("scheduler_armed", "threads=1");

    // Step 4: Attach tray icon asynchronously with non-blocking Shell_TrayWnd probe & backoff.
    AddTrayIcon();

    // Zero-COM legacy Run migration check.
    if (HasLegacyRunEntry()) {
        SetTimer(g_daemon.hwnd, kTimerAutostartMigrate, 3000, nullptr);
        LogBootTrace("legacy_run_detected", "migrate_timer_ms=3000");
    }

    // Interactive launch: spawn UI lazily.
    if (!wantHidden || wantShow || !g_daemon.uiLaunchArgs.empty()) {
        LaunchOrShowUi(g_daemon.uiLaunchArgs.c_str());
    }

    ScheduleIdleTrim();

    // Single-thread MsgWaitForMultipleObjectsEx main loop (0 extra idle threads).
    while (!PollSingleThreadEvents(INFINITE)) {
    }

    CloseBootTrace();
    if (g_daemon.ipcLockInit) {
        DeleteCriticalSection(&g_daemon.ipcLock);
        g_daemon.ipcLockInit = false;
    }
    ReleaseDaemonMutex();
    return 0;
}
#endif // !DW_DAEMON_UNIT_TEST
