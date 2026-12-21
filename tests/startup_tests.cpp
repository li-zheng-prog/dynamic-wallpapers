// ============================================================================
// startup_tests.cpp - Migrated M7 regression suite for dual-process daemon,
// WallpaperTracker, WIC ThumbLoader, Localization, and Shell identity.
//
// All system writes (wallpaper, config.ini, autostart, tray/UI launch) are
// replaced by thread-safe in-memory fakes; real user state is untouched.
// ============================================================================
#define DW_DAEMON_UNIT_TEST
#include "../src/daemon_main.cpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core.h"
#include "install_locale.h"
#include "ipc.h"
#include "shell_identity.h"
#include "thumbs.h"
#include "wallpaper_state.h"

namespace {

int g_checks = 0;
std::mutex g_fakeMutex;

int g_applyCalls = 0;
bool g_applySucceeds = true;
bool g_deferApply = false;
std::function<void()> g_duringApply;
std::function<void()> g_duringRead;
std::wstring g_lastImage;
int g_lastStyle = -1;
bool g_snapshotAvailable = true;
int g_readSnapshotCalls = 0;
bool g_appDark = false;
bool g_useDualKeyFake = false;
bool g_fakeHasApps = true;
DWORD g_fakeAppsLight = 1;
bool g_fakeHasSys = true;
DWORD g_fakeSysLight = 1;
int g_uiSyncCount = 0;
int g_uiLaunchCount = 0;
std::wstring g_lastUiLaunchArgs;
int g_trayAddCalls = 0;
int g_trayFailCount = 0;
bool g_shellReady = true;
int g_shellReadyChecks = 0;
int g_shellReadyAfterChecks = 0;
bool g_fastTestBackoff = true;
DWORD g_customBackoffMs = 0;
bool g_fullscreenActive = false;
Config g_diskConfig{};
Config g_savedConfig{};
std::vector<ThemeInfo> g_fakeThemes;
std::vector<std::pair<std::wstring, std::wstring>> g_wallpaper = {{L"monitor-a", L"initial.jpg"}};
std::wstring g_currentWallpaperReg;

void Check(bool condition, const char* name) {
    ++g_checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        std::fflush(stderr);
        std::exit(1);
    }
}

void ResetFakeEnv() {
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    g_applyCalls = 0;
    g_applySucceeds = true;
    g_deferApply = false;
    g_duringApply = {};
    g_duringRead = {};
    g_lastImage.clear();
    g_lastStyle = -1;
    g_snapshotAvailable = true;
    g_readSnapshotCalls = 0;
    g_appDark = false;
    g_useDualKeyFake = false;
    g_fakeHasApps = true;
    g_fakeAppsLight = 1;
    g_fakeHasSys = true;
    g_fakeSysLight = 1;
    g_uiSyncCount = 0;
    g_uiLaunchCount = 0;
    g_lastUiLaunchArgs.clear();
    g_trayAddCalls = 0;
    g_trayFailCount = 0;
    g_shellReady = true;
    g_shellReadyChecks = 0;
    g_shellReadyAfterChecks = 0;
    g_fastTestBackoff = true;
    g_customBackoffMs = 0;
    g_fullscreenActive = false;
    g_diskConfig = Config{};
    g_savedConfig = Config{};
    g_fakeThemes.clear();
    g_wallpaper = {{L"monitor-a", L"initial.jpg"}};
    g_currentWallpaperReg.clear();
}

void PumpDaemonMessages(int maxLoops = 40) {
    MSG msg{};
    for (int i = 0; i < maxLoops && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void WaitForDaemonApplyDone(ULONGLONG timeoutMs = 3000) {
    PumpDaemonMessages(20);
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (g_daemon.applyingWallpaper && GetTickCount64() < deadline) {
        PumpDaemonMessages(20);
        if (g_daemon.applyingWallpaper) Sleep(5);
    }
    PumpDaemonMessages(20);
    Check(!g_daemon.applyingWallpaper, "async wallpaper apply worker settled within timeout");
}

struct TempDirGuard {
    std::wstring path;
    std::vector<std::wstring> files;

    ~TempDirGuard() {
        for (const auto& f : files) {
            DeleteFileW(f.c_str());
        }
        if (!path.empty()) {
            RemoveDirectoryW(path.c_str());
        }
    }
};

std::wstring CreateTempFixtureDir() {
    wchar_t base[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, base);
    std::wstring dir = std::wstring(base) + L"dw_startup_test_" +
                       std::to_wstring(GetCurrentProcessId()) + L"_" +
                       std::to_wstring(GetTickCount64());
    Check(CreateDirectoryW(dir.c_str(), nullptr) != FALSE, "create startup test temp dir");
    return dir;
}

void TouchDummyFile(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(h != INVALID_HANDLE_VALUE, "create dummy theme image file");
    const char bytes[] = "DW";
    DWORD written = 0;
    WriteFile(h, bytes, 2, &written, nullptr);
    CloseHandle(h);
}

void CopyConfigToDw(const Config& src, dwd::DwConfig& dst) {
    dst.resetDefaults();
    dst.theme.assign(src.theme.c_str());
    dst.noTheme = src.noTheme;
    dst.dayStart = src.dayStart;
    dst.nightStart = src.nightStart;
    dst.autoSwitch = src.autoSwitch;
    dst.switchMode = src.switchMode;
    dst.startOnBoot = src.startOnBoot;
    dst.minimizeToTray = src.minimizeToTray;
    dst.wallpaperStyle = src.wallpaperStyle;
    dst.appearance = src.appearance;
    dst.backdropMode = src.backdropMode;
    dst.language.assign(AppLanguageTag(src.language));
    dst.accentIndex = src.accentIndex;
    dst.railPosition = src.railPosition;
    dst.cachedThemeName.assign(src.cachedThemeName.c_str());
    dst.cachedDayImage.assign(src.cachedDayImage.c_str());
    dst.cachedNightImage.assign(src.cachedNightImage.c_str());
    dst.bootTrace = src.bootTrace;
}

void CopyDwToConfig(const dwd::DwConfig& src, Config& dst) {
    dst.theme = src.theme.c_str();
    dst.noTheme = src.noTheme;
    dst.dayStart = src.dayStart;
    dst.nightStart = src.nightStart;
    dst.autoSwitch = src.autoSwitch;
    dst.switchMode = src.switchMode;
    dst.startOnBoot = src.startOnBoot;
    dst.minimizeToTray = src.minimizeToTray;
    dst.wallpaperStyle = src.wallpaperStyle;
    dst.appearance = src.appearance;
    dst.backdropMode = src.backdropMode;
    dst.language = ParseAppLanguage(src.language.c_str());
    dst.accentIndex = src.accentIndex;
    dst.railPosition = src.railPosition;
    dst.cachedThemeName = src.cachedThemeName.c_str();
    dst.cachedDayImage = src.cachedDayImage.c_str();
    dst.cachedNightImage = src.cachedNightImage.c_str();
    dst.bootTrace = src.bootTrace;
}

void ResetDaemonState(const Config& cfg = Config{}, int simHour = -1) {
    if (g_daemon.applyingWallpaper) {
        WaitForDaemonApplyDone();
    }
    CancelFullscreenDeferral();
    CopyConfigToDw(cfg, g_daemon.cfg);
    g_daemon.simulateHour = simHour;
    g_daemon.wallpaper.ResetSelection();
    g_daemon.activeDayImg.clear();
    g_daemon.activeNightImg.clear();
    g_daemon.appliedImage.clear();
    g_daemon.appliedStyle = -1;
    g_daemon.readingWallpaper = false;
    g_daemon.applyingWallpaper = false;
    g_daemon.recheckAfterApply = false;
    g_daemon.processStartTick = 0;
    g_daemon.lastApplyTick = 0;
    g_daemon.lastAppsLight = -1;
    g_daemon.lastSysLight = -1;
    g_daemon.hasLastThemePair = false;
    g_daemon.lastResolvedDark = false;
    g_daemon.warmupDone = false;
    if (g_daemon.applyLockInit) {
        EnterCriticalSection(&g_daemon.applyLock);
        g_daemon.postApplySnapshot.clear();
        g_daemon.hasPostApplySnapshot = false;
        g_daemon.postApplySnapshotGen = 0;
        g_daemon.pendingSnapshotRead = false;
        g_daemon.asyncSnapshot.clear();
        g_daemon.asyncSnapshotOk = false;
        g_daemon.asyncSnapshotGen = 0;
        g_daemon.asyncSnapshotFollowApply = false;
        LeaveCriticalSection(&g_daemon.applyLock);
    }
    g_daemon.trayAdded = false;
    g_daemon.trayRetryAttempt = 0;
    g_daemon.trayRetryStartedMs = 0;
    if (g_daemon.hwnd && g_daemon.trayRetryTimerActive) {
        KillTimer(g_daemon.hwnd, kTimerTrayRetry);
        g_daemon.trayRetryTimerActive = false;
    }
    EnterCriticalSection(&g_daemon.ipcLock);
    g_daemon.pendingIpc.clear();
    LeaveCriticalSection(&g_daemon.ipcLock);
}

} // namespace

// ---------------------------------------------------------------------------
// Fakes linked into daemon_main.cpp under DW_DAEMON_UNIT_TEST
// ---------------------------------------------------------------------------
bool TestDaemonSystemUsesDarkMode() {
    bool useDual = false;
    bool hasApps = false;
    bool hasSys = false;
    DWORD appsLight = 1;
    DWORD sysLight = 1;
    bool simpleDark = false;
    {
        std::lock_guard<std::mutex> lock(g_fakeMutex);
        useDual = g_useDualKeyFake;
        hasApps = g_fakeHasApps;
        appsLight = g_fakeAppsLight;
        hasSys = g_fakeHasSys;
        sysLight = g_fakeSysLight;
        simpleDark = g_appDark;
    }
    if (useDual) {
        return ResolveDualKeyDarkMode(hasApps, appsLight, hasSys, sysLight);
    }
    return simpleDark;
}

void TestDaemonNotifyUiStateSync() {
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    ++g_uiSyncCount;
}

bool TestDaemonLaunchOrShowUi(const wchar_t* extraArgs) {
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    ++g_uiLaunchCount;
    g_lastUiLaunchArgs = extraArgs ? extraArgs : L"";
    return true;
}

bool TestDaemonTryAddTrayIcon() {
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    ++g_trayAddCalls;
    if (g_trayFailCount > 0) {
        --g_trayFailCount;
        return false;
    }
    return true;
}

bool TestDaemonIsDesktopShellReady() {
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    ++g_shellReadyChecks;
    if (g_shellReadyAfterChecks > 0) {
        return g_shellReadyChecks >= g_shellReadyAfterChecks;
    }
    return g_shellReady;
}

DWORD TestDaemonApplyBackoffMs(size_t attempt) {
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    if (g_customBackoffMs > 0) return attempt == 0 ? 0 : g_customBackoffMs;
    if (g_fastTestBackoff) return attempt == 0 ? 0 : 10;
    return (attempt < kColdBootApplyAttemptCount)
               ? kColdBootApplyBackoffMs[attempt]
               : kColdBootApplyBackoffMs[kColdBootApplyAttemptCount - 1];
}

bool TestDaemonIsFullscreenActive() {
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    return g_fullscreenActive;
}

void TestDaemonLoadConfig(dwd::DwConfig& out) {
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    CopyConfigToDw(g_diskConfig, out);
}

void TestDaemonSaveConfig(const dwd::DwConfig& config) {
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    CopyDwToConfig(config, g_savedConfig);
    g_diskConfig = g_savedConfig;
}

bool TestDaemonApplyWallpaper(const wchar_t* image, int style) {
    std::function<void()> cb;
    bool ok = false;
    const std::wstring imgStr = image ? image : L"";
    {
        std::lock_guard<std::mutex> lock(g_fakeMutex);
        ++g_applyCalls;
        g_lastImage = imgStr;
        g_lastStyle = style;
        cb = g_duringApply;
        ok = g_applySucceeds;
        if (g_applySucceeds && !g_deferApply) {
            for (auto& monitor : g_wallpaper) {
                monitor.second = imgStr;
            }
            g_currentWallpaperReg = imgStr;
        }
    }
    if (cb) cb();
    return ok;
}

bool TestDaemonReadWallpaperSnapshot(dwd::DwArray<dwd::DwMonitorWallpaper>& out) {
    std::function<void()> cb;
    {
        std::lock_guard<std::mutex> lock(g_fakeMutex);
        ++g_readSnapshotCalls;
        cb = g_duringRead;
    }
    if (cb) cb();
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    if (!g_snapshotAvailable) return false;
    out.clear();
    for (const auto& kv : g_wallpaper) {
        dwd::DwMonitorWallpaper item;
        item.monitor.assign(kv.first.c_str());
        item.image.assign(kv.second.c_str());
        out.pushBackMove(item);
    }
    return !out.empty();
}

dwd::DwStr TestDaemonCurrentWallpaperPath() {
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    return dwd::DwStr(g_currentWallpaperReg.c_str());
}

void TestDaemonScanThemes(dwd::DwArray<dwd::DwThemeInfo>& out) {
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    out.clear();
    for (const auto& t : g_fakeThemes) {
        dwd::DwThemeInfo dt;
        dt.name.assign(t.name.c_str());
        dt.folder.assign(t.folder.c_str());
        dt.dayImage.assign(t.dayImage.c_str());
        dt.nightImage.assign(t.nightImage.c_str());
        out.pushBackMove(dt);
    }
}

bool TestDaemonResolveFastThemePair(const dwd::DwConfig& cfg, dwd::DwStr& dayImg, dwd::DwStr& nightImg) {
    dayImg.clear();
    nightImg.clear();
    if (cfg.noTheme || cfg.theme.empty()) return false;
    std::lock_guard<std::mutex> lock(g_fakeMutex);
    for (const auto& t : g_fakeThemes) {
        if (_wcsicmp(t.name.c_str(), cfg.theme.c_str()) == 0) {
            dayImg.assign(t.dayImage.c_str());
            nightImg.assign(t.nightImage.c_str());
            return !dayImg.empty() && !nightImg.empty();
        }
    }
    return false;
}

namespace {

// ---------------------------------------------------------------------------
// 1. WallpaperTracker state machine (all original invariants preserved verbatim)
// ---------------------------------------------------------------------------
void TestWallpaperTracker() {
    using Result = WallpaperTracker::Result;
    const std::wstring day = L"C:\\Themes\\day.jpg", night = L"C:\\Themes\\night.jpg";
    Check(SameWallpaperPath(day, L"c:/Themes/sub/../DAY.jpg"), "canonical full path comparison");
    Check(SameWallpaperPath(day, L"\\\\?\\C:\\Themes\\day.jpg"), "extended path comparison");
    Check(!SameWallpaperPath(day, L"C:\\Other\\day.jpg"), "same filename elsewhere is external");
    Check(!SameWallpaperPath(day, L""), "empty path is distinct from a theme image");

    WallpaperTracker tracker;
    WallpaperSnapshot current = {{L"a", day}, {L"b", day}};
    auto observe = [&](ULONGLONG now) { return tracker.Observe(current, day, night, now); };
    observe(0);
    tracker.Begin(night, 4, 10);
    tracker.Applied(true);
    Check(observe(20) == Result::None && tracker.pending,
          "successful API call with unchanged desktop remains unconfirmed");
    current[0].second = night;
    Check(observe(30) == Result::None && tracker.pending && !tracker.Blocked(),
          "partial monitor completion keeps request pending");
    current[1].second = L"";
    Check(observe(40) == Result::None && tracker.pending && tracker.Blocked(),
          "transient empty monitor during write is inconclusive");
    current[1].second = night;
    Check(observe(50) == Result::Confirmed && !tracker.pending,
          "all monitors must confirm the requested image");
    Check(observe(60) == Result::None && !tracker.Blocked(), "duplicate notification is harmless");

    tracker.Begin(day, 4, 70); tracker.Applied(true);
    const auto oldGeneration = tracker.generation;
    tracker.Begin(night, 4, 80); tracker.Applied(true);
    current[0].second = day;
    Check(observe(90) == Result::None && tracker.generation > oldGeneration && tracker.target == night,
          "rapid reversal cannot confirm a superseded request");
    current[0].second = night;
    Check(observe(100) == Result::Confirmed, "latest request eventually confirms");

    tracker.Begin(day, 4, 200); tracker.Applied(true);
    current[0].second = L"C:\\manual.jpg";
    Check(observe(210) == Result::None && tracker.Blocked(),
          "manual change during outstanding write immediately blocks automatic writes");
    Check(observe(700) == Result::None, "less than one second cannot confirm external change");
    Check(observe(1210) == Result::External, "manual change during transition is not ignored");
    tracker.ResetSelection();
    current = {{L"a", day}, {L"b", day}}; observe(2000);
    current[0].second = L"C:\\manual.jpg"; observe(2010);
    tracker.ReadFailed();
    Check(observe(4000) == Result::None && tracker.Blocked(), "read failure restarts external confirmation");
    current[0].second = night;
    Check(observe(4500) == Result::None && !tracker.Blocked(), "return to theme cancels external candidate");
    current[0].second = L"C:\\manual-a.jpg"; observe(5000);
    current[0].second = L"C:\\manual-b.jpg";
    Check(observe(6000) == Result::None, "changing external candidate restarts confirmation");
    Check(observe(7000) == Result::External, "stable replacement is confirmed");

    tracker.ResetSelection();
    current = {{L"a", day}, {L"b", day}}; observe(8000);
    current.push_back({L"c", L"C:\\other.jpg"});
    Check(observe(8010) == Result::None && !tracker.Blocked(), "new monitor adopts its own baseline");
    std::reverse(current.begin(), current.end());
    current.pop_back();
    Check(observe(8020) == Result::None && !tracker.Blocked(), "monitor reorder and removal preserve theme");
    current[0].second = L"C:\\manual.jpg"; observe(8030);
    current.erase(current.begin());
    Check(observe(9500) == Result::None && !tracker.Blocked(), "removed monitor cancels its external candidate");

    tracker.ResetSelection();
    current = {{L"a", day}}; observe(10000);
    for (unsigned attempt = 0; attempt < WallpaperTracker::maxAttempts; ++attempt) {
        ULONGLONG now = 10100 + attempt * 6000;
        Check(tracker.CanRequest(night, 4), "bounded retry is available");
        tracker.Begin(night, 4, now); tracker.Applied(true);
        Check(observe(now + WallpaperTracker::settleMs) == Result::TimedOut,
              "unchanged desktop times out without leaving theme");
    }
    Check(!tracker.CanRequest(night, 4), "three unconfirmed requests stop automatic retries");
    current[0].second = night;
    Check(observe(30000) == Result::Confirmed, "late successful update is still recognized");
    tracker.Begin(day, 4, 31000); tracker.Applied(true);
    current[0].second = L"";
    observe(31010);
    Check(observe(36000) == Result::TimedOut && tracker.Blocked(),
          "persistent solid color is reconsidered after transition deadline");
    Check(observe(37000) == Result::External, "persistent solid color exits after confirmation");

    tracker.ResetSelection();
    current = {{L"a", day}}; observe(40000);
    for (unsigned attempt = 0; attempt < WallpaperTracker::maxAttempts; ++attempt) {
        tracker.Begin(night, 4, 40010 + attempt); tracker.Applied(false);
    }
    Check(!tracker.CanRequest(night, 4) && tracker.CanRequest(day, 4),
          "API failure retry budget is per target and position");
    tracker.ResetSelection(); observe(41000);
    Check(tracker.CanRequest(night, 4) && !tracker.Blocked(), "explicit selection clears retry and candidate state");
    std::puts("PASS: delayed writes, rapid reversal, stable external confirmation, topology and bounded retries");
}

// ---------------------------------------------------------------------------
// 2. Daemon ApplyCurrent, deduplication, reentrancy, and async generation guard
// ---------------------------------------------------------------------------
void TestDaemonWallpaperState(const std::wstring& tmpDir) {
    ResetFakeEnv();
    const std::wstring dayImg = JoinPath(tmpDir, L"state_day.jpg");
    const std::wstring nightImg = JoinPath(tmpDir, L"state_night.jpg");
    TouchDummyFile(dayImg);
    TouchDummyFile(nightImg);

    ThemeInfo theme;
    theme.name = L"Test";
    theme.folder = tmpDir;
    theme.dayImage = dayImg;
    theme.nightImage = nightImg;
    g_fakeThemes = {theme};

    Config cfg{};
    cfg.theme = L"Test";
    ResetDaemonState(cfg, 12);

    ApplyCurrent(true, false, true);
    Check(g_applyCalls == 1 && g_lastImage == dayImg, "initial wallpaper applied");

    ApplyCurrent(false, false, true);
    Check(g_applyCalls == 1, "unchanged wallpaper deduplicated");

    ApplyCurrent(true, true, true);
    Check(g_applyCalls == 2, "explicit apply bypasses deduplication cache");

    g_applySucceeds = false;
    ApplyCurrent(true, true, true);
    Check(g_applyCalls == 3 && g_daemon.appliedImage.empty(), "failed force clears cache");
    ApplyCurrent(false, false, true);
    Check(g_applyCalls == 4, "failed apply is retried");

    g_applySucceeds = true;
    ApplyCurrent(false, false, true);
    ApplyCurrent(false, false, true);
    Check(g_applyCalls == 5, "retry success restores cache");

    g_daemon.cfg.wallpaperStyle = 3;
    ApplyCurrent(false, false, true);
    Check(g_applyCalls == 6 && g_lastStyle == 3, "style change invalidates cache");

    g_daemon.cfg.autoSwitch = false;
    g_daemon.simulateHour = 23;
    ApplyCurrent(false, false, true);
    Check(g_applyCalls == 6, "disabled auto switch skips schedule");

    ApplyCurrent(true, false, true);
    Check(g_applyCalls == 7 && g_lastImage == nightImg, "manual force applies night while paused");

    g_daemon.cfg.autoSwitch = true;
    g_daemon.simulateHour = 12;
    g_duringApply = [] { ApplyCurrent(false, false, true); };
    ApplyCurrent(false, false, true);
    Check(g_applyCalls == 8 && !g_daemon.applyingWallpaper, "nested call cannot reenter ApplyCurrent");

    g_duringApply = [&]() {
        g_fakeThemes.clear();
        g_daemon.cfg.wallpaperStyle = 2;
    };
    ApplyCurrent(true, true, true);
    Check(g_applyCalls == 9 && g_daemon.wallpaper.target.equals(dayImg.c_str()) && g_daemon.wallpaper.style == 3,
          "request records applied values across nested config changes");

    g_duringApply = {};
    g_fakeThemes.clear();
    g_daemon.activeDayImg.clear();
    g_daemon.activeNightImg.clear();
    dwd::ClearThemeCache(g_daemon.cfg);
    ApplyCurrent(true, true, true);
    Check(g_applyCalls == 9, "empty theme list is safe");

    // Verify kApplyAsyncDoneMsg generation guard (stale completion cannot clear active applyingWallpaper).
    g_fakeThemes = {theme};
    g_daemon.cfg.theme = L"Test";
    g_daemon.cfg.wallpaperStyle = 4;
    const ULONGLONG gen1 = g_daemon.wallpaper.Begin(dayImg.c_str(), 4, GetTickCount64());
    const ULONGLONG gen2 = g_daemon.wallpaper.Begin(nightImg.c_str(), 4, GetTickCount64() + 1);
    g_daemon.applyingWallpaper = true;
    SendMessageW(g_daemon.hwnd, kApplyAsyncDoneMsg, 1, static_cast<LPARAM>(gen1));
    Check(g_daemon.applyingWallpaper && g_daemon.wallpaper.generation == gen2,
          "stale kApplyAsyncDoneMsg does not clear in-flight newer generation");
    g_daemon.applyingWallpaper = false;
    g_daemon.wallpaper.ResetSelection();

    DeleteFileW(dayImg.c_str());
    DeleteFileW(nightImg.c_str());
    std::puts("PASS: daemon wallpaper deduplication, retries, schedule, reentrancy, and async generation guard");
}

// ---------------------------------------------------------------------------
// 3. Delayed confirmation, follow-system mode, external changes & IPC recovery
// ---------------------------------------------------------------------------
void TestDaemonDelayedAndExternalWallpaper(const std::wstring& tmpDir) {
    ResetFakeEnv();
    const std::wstring dayImg = JoinPath(tmpDir, L"delay_day.jpg");
    const std::wstring nightImg = JoinPath(tmpDir, L"delay_night.jpg");
    const std::wstring newDayImg = JoinPath(tmpDir, L"new_day.jpg");
    const std::wstring newNightImg = JoinPath(tmpDir, L"new_night.jpg");
    TouchDummyFile(dayImg);
    TouchDummyFile(nightImg);
    TouchDummyFile(newDayImg);
    TouchDummyFile(newNightImg);

    ThemeInfo theme;
    theme.name = L"Test";
    theme.folder = tmpDir;
    theme.dayImage = dayImg;
    theme.nightImage = nightImg;

    ThemeInfo newTheme;
    newTheme.name = L"New";
    newTheme.folder = tmpDir;
    newTheme.dayImage = newDayImg;
    newTheme.nightImage = newNightImg;

    g_fakeThemes = {theme, newTheme};
    g_wallpaper = {{L"monitor-a", L"initial.jpg"}, {L"monitor-b", L"initial.jpg"}};
    g_appDark = false;

    Config cfg{};
    cfg.theme = L"Test";
    cfg.switchMode = 1;
    g_diskConfig = cfg;
    ResetDaemonState(cfg, -1);

    ApplyCurrent(true, true, true);
    Check(g_daemon.appliedImage.equals(dayImg.c_str()), "initial follow-system day applied");

    // Accent-only ImmersiveColorSet broadcast while stage unchanged must NOT cause redundant write.
    const int beforeAccentCalls = g_applyCalls;
    SendMessageW(g_daemon.hwnd, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"));
    WaitForDaemonApplyDone();
    Check(g_applyCalls == beforeAccentCalls, "ImmersiveColorSet with unchanged stage skips redundant apply");

    // Now flip system dark mode with deferred desktop confirmation.
    g_deferApply = true;
    g_appDark = true;
    SendMessageW(g_daemon.hwnd, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"));
    WaitForDaemonApplyDone();
    Check(g_daemon.appliedImage.empty() && g_daemon.wallpaper.pending,
          "API success does not populate cache before desktop confirmation");

    g_wallpaper[0].second = nightImg;
    CheckExternalWallpaper();
    Check(!g_daemon.cfg.noTheme, "delayed first monitor does not deselect theme");

    g_wallpaper[1].second = nightImg;
    SendMessageW(g_daemon.hwnd, WM_SETTINGCHANGE, SPI_SETDESKWALLPAPER, 0);
    Check(!g_daemon.cfg.noTheme && g_daemon.appliedImage.equals(nightImg.c_str()),
          "delayed wallpaper broadcast confirms multi-monitor theme");

    g_deferApply = false;
    g_appDark = false;
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    WaitForDaemonApplyDone();
    Check(!g_daemon.cfg.noTheme && g_lastImage == dayImg,
          "kPersonalizeChangedMsg switches wallpaper after delayed completion");

    // Paused theme accepts its other image without overwriting.
    g_daemon.cfg.autoSwitch = false;
    g_wallpaper[0].second = nightImg;
    SendMessageW(g_daemon.hwnd, WM_TIMER, kTimerWallpaper, 0);
    Check(!g_daemon.cfg.noTheme && g_wallpaper[0].second == nightImg,
          "paused theme accepts its other image without automatic writing");

    g_daemon.cfg.autoSwitch = true;
    SendMessageW(g_daemon.hwnd, WM_SETTINGCHANGE, SPI_SETDESKWALLPAPER, 0);
    ApplyCurrent(false, false, true);
    Check(!g_daemon.cfg.noTheme && g_wallpaper[0].second == dayImg,
          "resuming follows target even when previously applied cache matches");

    // Real external change during an in-flight write blocks automatic writes & resume events.
    g_deferApply = true;
    g_appDark = true;
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    WaitForDaemonApplyDone();
    g_wallpaper[0].second = L"C:\\manual-during-transition.jpg";
    g_currentWallpaperReg = L"C:\\manual-during-transition.jpg";
    const int callsBeforeBlock = g_applyCalls;
    SendMessageW(g_daemon.hwnd, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"));
    SendMessageW(g_daemon.hwnd, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0);
    SendMessageW(g_daemon.hwnd, WM_TIMECHANGE, 0, 0);
    SendMessageW(g_daemon.hwnd, kScheduleFiredMsg, 0, 0);
    ApplyCurrent(true, false, true);
    WaitForDaemonApplyDone();
    Check(g_applyCalls == callsBeforeBlock && !g_daemon.cfg.noTheme,
          "external candidate blocks automatic writes, resume, and time-change entries");

    CheckExternalWallpaper(GetTickCount64() + WallpaperTracker::confirmMs);
    Check(g_daemon.cfg.noTheme && g_savedConfig.noTheme && g_applyCalls == callsBeforeBlock,
          "external wallpaper during write is preserved and persisted");

    // Re-select theme via real WM_COPYDATA IpcCmd::SetTheme -> kIpcExecMsg.
    g_deferApply = false;
    g_appDark = false;
    const auto payloadBytes = dw::EncodeIpcPayload(L"New");
    COPYDATASTRUCT cds{};
    cds.dwData = dw::PackIpcCopyDataTag(dw::IpcCmd::SetTheme);
    cds.cbData = static_cast<DWORD>(payloadBytes.size());
    cds.lpData = const_cast<uint8_t*>(payloadBytes.data());
    const LRESULT ack = SendMessageW(g_daemon.hwnd, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds));
    Check(ack == dw::kIpcAck, "daemon WM_COPYDATA SetTheme returns kIpcAck");
    WaitForDaemonApplyDone();
    Check(!g_daemon.cfg.noTheme && g_daemon.cfg.theme.equals(L"New") &&
          g_lastImage == newDayImg && !g_daemon.wallpaper.Blocked(),
          "IPC SetTheme clears noTheme/blocked state and applies new theme");

    // Verify ReloadConfigAndApply reloads modified config from disk stub.
    g_diskConfig.theme = L"Test";
    g_diskConfig.noTheme = false;
    ClearThemeCache(g_diskConfig);
    const auto reloadBytes = dw::EncodeIpcPayload(L"");
    COPYDATASTRUCT reloadCds{};
    reloadCds.dwData = dw::PackIpcCopyDataTag(dw::IpcCmd::ReloadConfigAndApply);
    reloadCds.cbData = static_cast<DWORD>(reloadBytes.size());
    reloadCds.lpData = const_cast<uint8_t*>(reloadBytes.data());
    Check(SendMessageW(g_daemon.hwnd, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&reloadCds)) == dw::kIpcAck,
          "daemon WM_COPYDATA ReloadConfigAndApply returns kIpcAck");
    WaitForDaemonApplyDone();
    Check(g_daemon.cfg.theme.equals(L"Test") && g_lastImage == dayImg,
          "ReloadConfigAndApply reloads disk config and applies Test theme");

    // Regression: switching themes after sitting idle in system tray (recentTargets expired / fastHit startup).
    // Current desktop wallpaper is still from previous theme ("Test": dayImg), NOT in recentTargets.
    g_daemon.wallpaper.recentTargets.clear();
    g_daemon.wallpaper.observed.clear();
    g_wallpaper = {{L"monitor-a", dayImg}, {L"monitor-b", dayImg}};
    g_currentWallpaperReg = dayImg;
    g_diskConfig.theme = L"New";
    g_diskConfig.noTheme = false;
    ClearThemeCache(g_diskConfig);
    Check(SendMessageW(g_daemon.hwnd, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&reloadCds)) == dw::kIpcAck,
          "idle-tray ReloadConfigAndApply theme switch returns kIpcAck");
    WaitForDaemonApplyDone();
    Check(!g_daemon.cfg.noTheme && g_daemon.cfg.theme.equals(L"New") && g_lastImage == newDayImg,
          "idle-tray ReloadConfigAndApply switches from previous theme wallpaper without false external block");

    // Regression: SetTheme from UI after idle tray period also switches immediately, even with external wallpaper.
    g_daemon.wallpaper.recentTargets.clear();
    g_wallpaper = {{L"monitor-a", L"C:\\user-custom.jpg"}, {L"monitor-b", L"C:\\user-custom.jpg"}};
    g_currentWallpaperReg = L"C:\\user-custom.jpg";
    const auto setTestBytes = dw::EncodeIpcPayload(L"Test");
    COPYDATASTRUCT setTestCds{};
    setTestCds.dwData = dw::PackIpcCopyDataTag(dw::IpcCmd::SetTheme);
    setTestCds.cbData = static_cast<DWORD>(setTestBytes.size());
    setTestCds.lpData = const_cast<uint8_t*>(setTestBytes.data());
    Check(SendMessageW(g_daemon.hwnd, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&setTestCds)) == dw::kIpcAck,
          "idle-tray SetTheme returns kIpcAck");
    WaitForDaemonApplyDone();
    Check(!g_daemon.cfg.noTheme && g_daemon.cfg.theme.equals(L"Test") && g_lastImage == dayImg,
          "idle-tray SetTheme applies selected theme even when desktop holds another wallpaper");

    // Non-theme config reload must still respect external wallpaper protection.
    g_daemon.wallpaper.recentTargets.clear();
    g_wallpaper = {{L"monitor-a", L"C:\\external-keep.jpg"}, {L"monitor-b", L"C:\\external-keep.jpg"}};
    g_currentWallpaperReg = L"C:\\external-keep.jpg";
    g_diskConfig.theme = L"Test";
    g_diskConfig.noTheme = false;
    g_diskConfig.appearance = 2;
    const int callsBeforeNonThemeReload = g_applyCalls;
    Check(SendMessageW(g_daemon.hwnd, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&reloadCds)) == dw::kIpcAck,
          "non-theme ReloadConfigAndApply returns kIpcAck");
    WaitForDaemonApplyDone();
    Check(g_applyCalls == callsBeforeNonThemeReload,
          "non-theme ReloadConfigAndApply does not overwrite external wallpaper");

    DeleteFileW(dayImg.c_str());
    DeleteFileW(nightImg.c_str());
    DeleteFileW(newDayImg.c_str());
    DeleteFileW(newNightImg.c_str());
    std::puts("PASS: delayed system following, external change protection, resume events, and IPC SetTheme/Reload");
}

// ---------------------------------------------------------------------------
// 3B. P0 Cold-boot race & recovery tests (tray backoff, readFailed recovery,
//     20s apply backoff + shell readiness, and early-armed Personalize watch)
// ---------------------------------------------------------------------------
void TestColdBootP0Fixes(const std::wstring& tmpDir) {
    ResetFakeEnv();
    const std::wstring dayImg = JoinPath(tmpDir, L"p0_day.jpg");
    const std::wstring nightImg = JoinPath(tmpDir, L"p0_night.jpg");
    TouchDummyFile(dayImg);
    TouchDummyFile(nightImg);

    ThemeInfo theme;
    theme.name = L"ColdBoot";
    theme.folder = tmpDir;
    theme.dayImage = dayImg;
    theme.nightImage = nightImg;
    g_fakeThemes = {theme};

    // 1. Cold-boot readFailed (observed.empty()) must NOT deadlock PowerToys Personalize switch.
    Config cfg{};
    cfg.theme = L"ColdBoot";
    cfg.switchMode = 1;
    cfg.autoSwitch = true;
    g_diskConfig = cfg;
    g_appDark = true;
    g_snapshotAvailable = false; // Explorer IDesktopWallpaper COM unavailable on cold boot.
    g_currentWallpaperReg = dayImg;
    ResetDaemonState(cfg, -1);

    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    WaitForDaemonApplyDone();
    Check(!g_daemon.wallpaper.Blocked() && g_applyCalls == 1 && g_lastImage == nightImg,
          "cold-boot COM read failure with no baseline does not block Personalize wallpaper switch");

    // 2. Post-baseline transient readFailed retries with backoff and recovers (never permanently deadlocks).
    g_snapshotAvailable = true;
    g_wallpaper = {{L"monitor-a", nightImg}};
    CheckExternalWallpaper();
    Check(g_daemon.wallpaper.HasBaseline() && !g_daemon.wallpaper.Blocked(),
          "baseline established once Explorer COM responds");

    g_snapshotAvailable = false;
    g_appDark = false;
    const int callsBeforeTransientFail = g_applyCalls;
    SendMessageW(g_daemon.hwnd, WM_SETTINGCHANGE, SPI_SETDESKWALLPAPER, 0);
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    Check(g_daemon.wallpaper.Blocked() && g_daemon.wallpaper.NeedsReadRetry() &&
              g_daemon.wallpaper.NeedsPoll() && g_daemon.wallpaper.PollIntervalMs() == 300 &&
              g_applyCalls == callsBeforeTransientFail,
          "post-baseline COM failure enters bounded backoff retry instead of dropping silently");

    // Verify backoff progression across retries 2..5 (600, 1200, 2400, 4000).
    CheckExternalWallpaper();
    Check(g_daemon.wallpaper.PollIntervalMs() == 600, "read retry #2 backoff is 600ms");
    CheckExternalWallpaper();
    Check(g_daemon.wallpaper.PollIntervalMs() == 1200, "read retry #3 backoff is 1200ms");
    CheckExternalWallpaper();
    Check(g_daemon.wallpaper.PollIntervalMs() == 2400, "read retry #4 backoff is 2400ms");
    CheckExternalWallpaper();
    Check(g_daemon.wallpaper.PollIntervalMs() == 4000, "read retry #5 backoff is 4000ms");

    // Recovery on retry immediately catches up the deferred light-mode switch.
    g_snapshotAvailable = true;
    SendMessageW(g_daemon.hwnd, WM_TIMER, kTimerWallpaper, 0);
    WaitForDaemonApplyDone();
    Check(!g_daemon.wallpaper.Blocked() && g_lastImage == dayImg,
          "COM recovery during retry catches up deferred Personalize switch");

    // Exhausting all 5 retries clears stale readFailed deadlock state.
    g_snapshotAvailable = false;
    for (unsigned i = 0; i < WallpaperTracker::maxReadRetries; ++i) {
        CheckExternalWallpaper();
        Check(g_daemon.wallpaper.Blocked(), "blocked during bounded retry window");
    }
    CheckExternalWallpaper(); // Retry #5 failed -> exhausted -> cleared.
    Check(!g_daemon.wallpaper.Blocked() && !g_daemon.wallpaper.NeedsReadRetry(),
          "exhausting 5 read retries clears stale readFailed deadlock");
    g_snapshotAvailable = true;

    // 3. Tray exponential backoff retry, recovery, 60s cap, and TaskbarCreated reset.
    ResetFakeEnv();
    g_trayFailCount = 3;
    const ULONGLONG t0 = 10000;
    Check(TrayRetryDelayMs(0) == 100 && TrayRetryDelayMs(1) == 250 &&
              TrayRetryDelayMs(2) == 500 && TrayRetryDelayMs(3) == 1000 &&
              TrayRetryDelayMs(4) == 2000 && TrayRetryDelayMs(5) == 4000 &&
              TrayRetryDelayMs(9) == 4000,
          "tray retry backoff table is 100->250->500->1000->2000->4000ms");
    AddTrayIcon(t0);
    Check(!g_daemon.trayAdded && g_daemon.trayRetryTimerActive && g_daemon.trayRetryAttempt == 1,
          "first tray failure schedules retry attempt 1");
    AddTrayIcon(t0 + 100);
    Check(!g_daemon.trayAdded && g_daemon.trayRetryAttempt == 2, "second tray failure advances attempt");
    AddTrayIcon(t0 + 350);
    Check(!g_daemon.trayAdded && g_daemon.trayRetryAttempt == 3, "third tray failure advances attempt");
    AddTrayIcon(t0 + 850);
    Check(g_daemon.trayAdded && !g_daemon.trayRetryTimerActive && g_daemon.trayRetryAttempt == 0,
          "tray retry succeeds and clears retry timer");

    // 60s cap stops retries; TaskbarCreated resets and succeeds.
    g_daemon.trayAdded = false;
    g_trayFailCount = 10;
    AddTrayIcon(t0);
    Check(g_daemon.trayRetryTimerActive, "retry active within 60s window");
    AddTrayIcon(t0 + kTrayRetryMaxWindowMs);
    Check(!g_daemon.trayAdded && !g_daemon.trayRetryTimerActive,
          "tray retry stops after 60s window while TaskbarCreated remains active");
    g_trayFailCount = 0;
    g_daemon.taskbarCreatedMsg = WM_APP + 99;
    SendMessageW(g_daemon.hwnd, g_daemon.taskbarCreatedMsg, 0, 0);
    Check(g_daemon.trayAdded, "TaskbarCreated restores tray icon after retry cap");

    // 4. Cold-boot apply backoff table (~20s) + shell readiness gating.
    DWORD totalBackoff = 0;
    for (size_t i = 0; i < kColdBootApplyAttemptCount; ++i) {
        totalBackoff += kColdBootApplyBackoffMs[i];
    }
    Check(kColdBootApplyAttemptCount == 11 && totalBackoff == 20050,
          "cold-boot apply backoff covers ~20s across 11 attempts");

    ResetFakeEnv();
    g_fakeThemes = {theme};
    g_wallpaper = {{L"monitor-a", dayImg}};
    g_currentWallpaperReg = dayImg;
    g_appDark = true;
    g_shellReadyAfterChecks = 3; // Shell unready for attempts 0 and 1, ready on attempt 2.
    ResetDaemonState(cfg, -1);
    ApplyCurrent(true, true, false);
    WaitForDaemonApplyDone();
    Check(g_shellReadyChecks >= 3 && g_applyCalls == 1 && g_lastImage == nightImg,
          "ApplyWorker waits for Progman+Shell_TrayWnd readiness before calling ApplyWallpaper");

    // 5. Early-armed Personalize watch catches changes signaled BEFORE single-thread loop starts.
    ShutdownWorkersAndSchedulers();
    ResetFakeEnv();
    g_fakeThemes = {theme};
    g_wallpaper = {{L"monitor-a", dayImg}};
    g_currentWallpaperReg = dayImg;
    g_appDark = true;
    ResetDaemonState(cfg, -1);

    Check(ArmPersonalizeWatchEarly() && g_daemon.personalizeWatchArmed && g_daemon.personalizeEvent != nullptr,
          "ArmPersonalizeWatchEarly arms Personalize key before loop startup");
    // Simulate a PowerToys Personalize registry write arriving in the startup window before loop entry.
    SetEvent(g_daemon.personalizeEvent);
    RearmScheduler();
    const ULONGLONG watchDeadline = GetTickCount64() + 2000;
    while (g_applyCalls == 0 && GetTickCount64() < watchDeadline) {
        PollSingleThreadEvents(10);
        PumpDaemonMessages(20);
    }
    WaitForDaemonApplyDone();
    Check(g_applyCalls >= 1 && g_lastImage == nightImg,
          "pre-signaled Personalize event during startup window is never dropped");

    DeleteFileW(dayImg.c_str());
    DeleteFileW(nightImg.c_str());
    std::puts("PASS: P0 cold-boot readFailed recovery, tray retry backoff, 20s shell-ready apply, and zero-gap Personalize watch");
}

// ---------------------------------------------------------------------------
// 3C. Wallpaper switch latency optimizations regression suite
// ---------------------------------------------------------------------------
void TestSwitchLatencyOptimizations(const std::wstring& tmpDir) {
    const std::wstring dayImg = JoinPath(tmpDir, L"lat_day.jpg");
    const std::wstring nightImg = JoinPath(tmpDir, L"lat_night.jpg");
    TouchDummyFile(dayImg);
    TouchDummyFile(nightImg);

    ThemeInfo theme;
    theme.name = L"Latency";
    theme.folder = tmpDir;
    theme.dayImage = dayImg;
    theme.nightImage = nightImg;

    Config cfg{};
    cfg.theme = L"Latency";
    cfg.switchMode = 1;
    cfg.autoSwitch = true;

    // 1. Double-trigger deduplication: 2x kPersonalizeChangedMsg + 1x ImmersiveColorSet -> 1 apply.
    ResetFakeEnv();
    g_fakeThemes = {theme};
    g_wallpaper = {{L"monitor-a", dayImg}};
    g_currentWallpaperReg = dayImg;
    g_appDark = true;
    g_diskConfig = cfg;
    ResetDaemonState(cfg, -1);

    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    SendMessageW(g_daemon.hwnd, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"));
    WaitForDaemonApplyDone();
    Check(g_applyCalls == 1 && g_lastImage == nightImg,
          "2x kPersonalizeChangedMsg + ImmersiveColorSet for same target deduplicates to 1 apply");
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    SendMessageW(g_daemon.hwnd, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"));
    WaitForDaemonApplyDone();
    Check(g_applyCalls == 1,
          "post-confirmation duplicate Personalize/ImmersiveColorSet does not re-apply");

    // 2. In-flight different-target preemption via applyCancelEvent (no 500ms polling wait).
    ResetFakeEnv();
    g_fakeThemes = {theme};
    g_wallpaper = {{L"monitor-a", dayImg}};
    g_currentWallpaperReg = dayImg;
    g_appDark = true;
    g_diskConfig = cfg;
    ResetDaemonState(cfg, -1);

    HANDLE workerEntered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Check(workerEntered != nullptr, "create workerEntered event for preemption test");
    bool cancelObserved = false;
    g_duringApply = [&]() {
        SetEvent(workerEntered);
        HANDLE cancelEv = g_daemon.applyCancelEvent;
        if (cancelEv && WaitForSingleObject(cancelEv, 2000) == WAIT_OBJECT_0) {
            std::lock_guard<std::mutex> lock(g_fakeMutex);
            cancelObserved = true;
        }
    };

    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    Check(WaitForSingleObject(workerEntered, 2000) == WAIT_OBJECT_0,
          "old apply worker entered ApplyWallpaper before preemption");
    Check(g_daemon.applyingWallpaper, "daemon is applying old target when new Personalize event arrives");
    const ULONGLONG oldGen = g_daemon.wallpaper.generation;
    {
        std::lock_guard<std::mutex> lock(g_fakeMutex);
        g_duringApply = {};
        g_appDark = false;
    }
    const ULONGLONG tPreempt = GetTickCount64();
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    WaitForDaemonApplyDone(2000);
    const ULONGLONG preemptMs = GetTickCount64() - tPreempt;
    bool observedCancel = false;
    {
        std::lock_guard<std::mutex> lock(g_fakeMutex);
        observedCancel = cancelObserved;
    }
    CloseHandle(workerEntered);
    Check(observedCancel && g_daemon.wallpaper.generation > oldGen &&
              g_lastImage == dayImg && g_daemon.appliedImage.equals(dayImg.c_str()) &&
              preemptMs < 450,
          "in-flight different target preempts via applyCancelEvent and switches immediately");

    // 3. Hot path zero main-thread COM: g_snapshotAvailable=false + matching registry switches directly.
    ResetFakeEnv();
    g_fakeThemes = {theme};
    g_wallpaper = {{L"monitor-a", dayImg}};
    g_currentWallpaperReg = dayImg;
    g_snapshotAvailable = false;
    g_appDark = true;
    g_diskConfig = cfg;
    ResetDaemonState(cfg, -1);

    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    Check(g_readSnapshotCalls == 0 && !g_daemon.wallpaper.readFailed &&
              !g_daemon.wallpaper.Blocked() && g_daemon.applyingWallpaper,
          "hot path Personalize switch avoids main-thread COM snapshot read");
    WaitForDaemonApplyDone();
    Check(g_applyCalls == 1 && g_lastImage == nightImg &&
              !g_daemon.wallpaper.readFailed && !g_daemon.wallpaper.Blocked(),
          "hot path completes switch without entering readFailed block");

    // Also verify hot path bypasses main-thread COM even after baseline is established.
    g_snapshotAvailable = true;
    g_wallpaper = {{L"monitor-a", nightImg}};
    CheckExternalWallpaper();
    Check(g_daemon.wallpaper.HasBaseline() && !g_daemon.wallpaper.Blocked(),
          "baseline established before post-baseline hot-path check");
    g_snapshotAvailable = false;
    g_currentWallpaperReg = nightImg;
    g_appDark = false;
    const int readsBeforeHotPath = g_readSnapshotCalls;
    const int callsBeforeHotPath = g_applyCalls;
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    Check(g_readSnapshotCalls == readsBeforeHotPath && !g_daemon.wallpaper.readFailed &&
              !g_daemon.wallpaper.Blocked() && g_daemon.applyingWallpaper,
          "post-baseline hot path with matching registry skips main-thread COM read");
    WaitForDaemonApplyDone();
    Check(g_applyCalls == callsBeforeHotPath + 1 && g_lastImage == dayImg,
          "post-baseline hot path switches wallpaper immediately despite unavailable COM snapshot");

    // 4. External wallpaper protection does not regress when registry points to C:\manual.jpg.
    ResetFakeEnv();
    g_fakeThemes = {theme};
    g_wallpaper = {{L"monitor-a", dayImg}};
    g_currentWallpaperReg = dayImg;
    g_appDark = false;
    g_diskConfig = cfg;
    ResetDaemonState(cfg, -1);

    ApplyCurrent(true, true, true);
    CheckExternalWallpaper();
    Check(g_daemon.wallpaper.HasBaseline() && !g_daemon.cfg.noTheme,
          "theme baseline established before manual external wallpaper change");

    g_wallpaper = {{L"monitor-a", L"C:\\manual.jpg"}};
    g_currentWallpaperReg = L"C:\\manual.jpg";
    g_appDark = true;
    const int callsBeforeManual = g_applyCalls;
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    WaitForDaemonApplyDone();
    Check(g_applyCalls == callsBeforeManual && g_daemon.wallpaper.Blocked() && !g_daemon.cfg.noTheme,
          "external wallpaper in registry prevents Personalize overwrite and enters confirmation");
    CheckExternalWallpaper(GetTickCount64() + WallpaperTracker::confirmMs + 10);
    Check(g_daemon.cfg.noTheme && g_savedConfig.noTheme && g_applyCalls == callsBeforeManual,
          "confirmed external wallpaper exits theme cleanly without overwriting");

    // 5. Cold-boot backoff + TaskbarCreated wakeup via applyWakeEvent.
    ResetFakeEnv();
    g_fakeThemes = {theme};
    g_wallpaper = {{L"monitor-a", dayImg}};
    g_currentWallpaperReg = dayImg;
    g_appDark = true;
    g_shellReady = false;
    g_customBackoffMs = 5000;
    g_diskConfig = cfg;
    ResetDaemonState(cfg, -1);

    ApplyCurrent(true, true, false);
    const ULONGLONG waitShellDeadline = GetTickCount64() + 2000;
    int shellChecksSeen = 0;
    while (GetTickCount64() < waitShellDeadline) {
        {
            std::lock_guard<std::mutex> lock(g_fakeMutex);
            shellChecksSeen = g_shellReadyChecks;
        }
        if (shellChecksSeen >= 1) break;
        Sleep(2);
    }
    Check(shellChecksSeen >= 1 && g_daemon.applyingWallpaper && g_applyCalls == 0,
          "cold-boot worker checked unready shell and entered backoff sleep");
    {
        std::lock_guard<std::mutex> lock(g_fakeMutex);
        g_shellReady = true;
    }
    const ULONGLONG tWake = GetTickCount64();
    g_daemon.taskbarCreatedMsg = WM_APP + 99;
    SendMessageW(g_daemon.hwnd, g_daemon.taskbarCreatedMsg, 0, 0);
    WaitForDaemonApplyDone(2000);
    const ULONGLONG wakeElapsed = GetTickCount64() - tWake;
    Check(g_applyCalls == 1 && g_lastImage == nightImg && wakeElapsed < 1500,
          "TaskbarCreated wakes sleeping apply worker via applyWakeEvent and applies immediately");

    // 6. Dual-key SystemUsesLightTheme-only detection & QUNS_BUSY non-blocking fullscreen check.
    ResetFakeEnv();
    g_fakeThemes = {theme};
    g_wallpaper = {{L"monitor-a", dayImg}};
    g_currentWallpaperReg = dayImg;
    g_useDualKeyFake = true;
    g_fakeHasApps = true;
    g_fakeAppsLight = 1;
    g_fakeHasSys = true;
    g_fakeSysLight = 1;
    g_diskConfig = cfg;
    ResetDaemonState(cfg, -1);

    ApplyCurrent(true, true, true);
    CheckExternalWallpaper();
    Check(g_lastImage == dayImg, "dual-key initial light state applies day image");

    // Flip only SystemUsesLightTheme -> dark (AppsUseLightTheme remains light).
    g_fakeSysLight = 0;
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    WaitForDaemonApplyDone();
    Check(g_lastImage == nightImg,
          "SystemUsesLightTheme-only change to dark immediately switches to night image");

    // Flip only SystemUsesLightTheme back -> light.
    g_fakeSysLight = 1;
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    WaitForDaemonApplyDone();
    Check(g_lastImage == dayImg,
          "SystemUsesLightTheme-only change to light immediately switches to day image");

    // Synchronized two-key switch: AppsUseLightTheme flips first, then SystemUsesLightTheme follows -> 1 apply.
    const int callsBeforeSyncPair = g_applyCalls;
    g_fakeAppsLight = 0;
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    g_fakeSysLight = 0;
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    WaitForDaemonApplyDone();
    Check(g_applyCalls == callsBeforeSyncPair + 1 && g_lastImage == nightImg,
          "synchronized AppsUseLightTheme + SystemUsesLightTheme pair deduplicates to 1 apply");

    // QUNS_BUSY (2) must NOT block automatic switches; only D3D fullscreen (3) and presentation (4) block.
    Check(!IsFullscreenNotificationState(1u) && !IsFullscreenNotificationState(2u) &&
              IsFullscreenNotificationState(3u) && IsFullscreenNotificationState(4u) &&
              !IsFullscreenNotificationState(5u) && kFullscreenPollMs == 5000,
          "QUNS_BUSY is excluded from fullscreen detection and poll interval is 5000ms");

    g_useDualKeyFake = false;
    g_fullscreenActive = IsFullscreenNotificationState(2u); // QUNS_BUSY -> false
    g_appDark = false;
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    WaitForDaemonApplyDone();
    Check(!g_daemon.deferredFullscreenApply && g_lastImage == dayImg,
          "QUNS_BUSY does not defer automatic Personalize wallpaper switch");

    const int callsBeforeD3d = g_applyCalls;
    g_fullscreenActive = IsFullscreenNotificationState(3u); // QUNS_RUNNING_D3D_FULL_SCREEN -> true
    g_appDark = true;
    SendMessageW(g_daemon.hwnd, kPersonalizeChangedMsg, 0, 0);
    Check(g_daemon.deferredFullscreenApply && g_applyCalls == callsBeforeD3d,
          "QUNS_RUNNING_D3D_FULL_SCREEN still defers automatic switch");
    g_fullscreenActive = false;
    SendMessageW(g_daemon.hwnd, kFullscreenCheckMsg, 0, 0);
    WaitForDaemonApplyDone();
    Check(!g_daemon.deferredFullscreenApply && g_lastImage == nightImg,
          "exiting D3D fullscreen applies deferred wallpaper switch");

    DeleteFileW(dayImg.c_str());
    DeleteFileW(nightImg.c_str());
    std::puts("PASS: switch latency regressions (dedup, preemption, zero-COM hot path, external guard, TaskbarCreated wake, dual-key & QUNS_BUSY)");
}

// ---------------------------------------------------------------------------
// 4. Async WIC Thumbnail decoding, bounded aspect, cancellation & shutdown
// ---------------------------------------------------------------------------
std::wstring MakeTestBitmap(const std::wstring& path, LONG width, LONG height) {
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = width;
    info.biHeight = -height;
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    std::vector<DWORD> pixels(static_cast<size_t>(width) * static_cast<size_t>(height), 0xFF3070B0);
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + static_cast<DWORD>(pixels.size() * sizeof(DWORD));
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(handle != INVALID_HANDLE_VALUE, "create isolated image fixture");
    DWORD written = 0;
    const bool ok =
        WriteFile(handle, &file, sizeof(file), &written, nullptr) &&
        WriteFile(handle, &info, sizeof(info), &written, nullptr) &&
        WriteFile(handle, pixels.data(), static_cast<DWORD>(pixels.size() * 4), &written, nullptr);
    CloseHandle(handle);
    Check(ok, "write isolated image fixture");
    return path;
}

std::vector<ThumbResult> WaitThumbResults(ThumbLoader& loader, size_t count) {
    std::vector<ThumbResult> results;
    const ULONGLONG until = GetTickCount64() + 5000;
    while (results.size() < count && GetTickCount64() < until) {
        auto ready = loader.takeResults();
        for (auto& result : ready) results.push_back(std::move(result));
        if (results.size() < count) Sleep(1);
    }
    Check(results.size() == count, "background decode finishes within timeout");
    return results;
}

void TestThumbnails(const std::wstring& tmpDir) {
    const std::wstring normal = MakeTestBitmap(JoinPath(tmpDir, L"thumbnail-fixture.bmp"), 900, 600);
    const std::wstring tall = MakeTestBitmap(JoinPath(tmpDir, L"thumbnail-tall.bmp"), 1, 8192);

    ThumbLoader loader;
    constexpr UINT message = WM_APP + 20;
    loader.submit(g_daemon.hwnd, message, 1, {
        {1, 0, normal, 0},
        {1, 1, tall, 1},
        {1, 2, normal + L".missing", 0},
    });
    auto decoded = WaitThumbResults(loader, 3);
    Check(decoded[0].width == 420 && decoded[0].height == 280 &&
              decoded[0].pixels.size() == 420 * 280 * 4 && decoded[0].request.slot == 0,
          "thumbnail is scaled PBGRA");
    Check(decoded[1].width == 1 && decoded[1].height == 4096 && decoded[1].request.slot == 1,
          "extreme aspect ratio is bounded");
    Check(decoded[2].pixels.empty(), "missing file returns a failure result");

    for (size_t gen = 2; gen <= 60; ++gen) {
        loader.cancel(gen);
        loader.submit(g_daemon.hwnd, message, gen, {{gen, 0, normal, 0}, {gen, 1, normal, 1}});
    }
    auto latest = WaitThumbResults(loader, 2);
    Check(latest[0].request.generation == 60 && latest[1].request.generation == 60,
          "rapid viewport replacement discards obsolete generations");

    loader.submit(g_daemon.hwnd, message, 60, {{60, 2, normal, 0}, {60, 3, normal, 1}});
    loader.stop();
    loader.stop();
    Check(loader.takeResults().empty(), "shutdown joins worker and discards queued pixels");

    DeleteFileW(normal.c_str());
    DeleteFileW(tall.c_str());
    std::puts("PASS: WIC decoding, missing images, dual-slot requests, cancellation, shutdown");
}

// ---------------------------------------------------------------------------
// 5. Localization handoff & Shell AUMID / Relaunch identity
// ---------------------------------------------------------------------------
void TestLocalizationAndShellIdentity() {
    GUID id{};
    wchar_t name[64] = {};
    Check(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, name, 64), "create unique locale test key name");
    const std::wstring keyPath = std::wstring(L"Software\\DynamicWallpapersLocaleTest-") + name;
    HKEY key = nullptr;
    Check(RegCreateKeyExW(HKEY_CURRENT_USER, keyPath.c_str(), 0, nullptr, REG_OPTION_VOLATILE,
                          KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS,
          "create isolated volatile locale test key");
    const bool fallback = ReadInstallLanguage(key, true) && !ReadInstallLanguage(key, false);
    const bool chinese = WriteInstallLanguage(key, true) == ERROR_SUCCESS && ReadInstallLanguage(key, false);
    const bool english = WriteInstallLanguage(key, false) == ERROR_SUCCESS && !ReadInstallLanguage(key, true);
    RegCloseKey(key);
    RegDeleteKeyW(HKEY_CURRENT_USER, keyPath.c_str());

    Check(fallback, "missing install language follows Windows");
    Check(chinese, "Chinese choice survives registry handoff on an English system");
    Check(english, "English choice survives registry handoff on a Chinese system");

    g_appChinese = true;
    Check(std::wstring(::AppText(L"Themes", L"主题")) == L"主题" && FormatDuration(65) == L"1 小时 5 分钟",
          "Chinese localized strings and duration formatting");
    g_appChinese = false;
    Check(std::wstring(::AppText(L"Themes", L"主题")) == L"Themes" && FormatDuration(65) == L"1 hr 5 min",
          "English localized strings and duration formatting");

    Check(ResolveAppLanguage(AppLanguage::System, true) && !ResolveAppLanguage(AppLanguage::System, false) &&
              ResolveAppLanguage(AppLanguage::Chinese, false) && !ResolveAppLanguage(AppLanguage::English, true) &&
              ParseAppLanguage(AppLanguageTag(AppLanguage::Chinese)) == AppLanguage::Chinese &&
              ParseAppLanguage(L"invalid") == AppLanguage::System,
          "default, forced and saved application languages");
    Check(DecodeFontPreference(EncodeFontPreference(L"\u5fae\u8f6f\u96c5\u9ed1 2")) == L"\u5fae\u8f6f\u96c5\u9ed1 2" &&
              DecodeFontPreference(L"Tahoma") == L"Tahoma" &&
              DecodeFontPreference(L"u16:broken").empty() &&
              DecodeFontPreference(EncodeFontPreference(L"")).empty(),
          "new, legacy, invalid and default font preference values");

    const std::wstring exe = ::ExePath();
    const std::wstring icon = ::JoinPath(::ExeDir(), kShellIconFile) + L",0";
    SetShellWindowRelaunch(g_daemon.hwnd, exe, icon, L" --show", IDS_SHELL_TITLE, kShellAppId);
    IPropertyStore* store = nullptr;
    Check(SUCCEEDED(SHGetPropertyStoreForWindow(g_daemon.hwnd, IID_IPropertyStore,
                                                reinterpret_cast<void**>(&store))),
          "read window Shell property store");
    auto expect = [&](REFPROPERTYKEY pkey, const std::wstring& expected, const char* msg) {
        PROPVARIANT value{};
        Check(SUCCEEDED(store->GetValue(pkey, &value)) && value.vt == VT_LPWSTR &&
                  value.pwszVal && expected == value.pwszVal,
              msg);
        PropVariantClear(&value);
    };
    expect(PKEY_AppUserModel_ID, kShellAppId, "window uses explicit Shell AUMID");
    expect(PKEY_AppUserModel_RelaunchIconResource, icon, "Shell uses versioned icon resource");
    expect(PKEY_AppUserModel_RelaunchCommand, L"\"" + exe + L"\" --show", "Shell relaunch opens UI");
    expect(PKEY_AppUserModel_RelaunchDisplayNameResource,
           L"@" + exe + L",-" + std::to_wstring(IDS_SHELL_TITLE),
           "Shell relaunch uses embedded app title");
    store->Release();

    std::puts("PASS: install/app localization, font preference codec, and Shell AUMID relaunch identity");
}

} // namespace

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize COM");

    TempDirGuard tmpDir;
    tmpDir.path = CreateTempFixtureDir();

    InitializeCriticalSection(&g_daemon.ipcLock);
    g_daemon.hInst = GetModuleHandleW(nullptr);
    const std::wstring clsName = L"DW_StartupTestDaemonWnd_" + std::to_wstring(GetCurrentProcessId());
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DaemonWndProc;
    wc.hInstance = g_daemon.hInst;
    wc.lpszClassName = clsName.c_str();
    Check(RegisterClassExW(&wc) != 0, "register isolated daemon test window class");

    g_daemon.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, clsName.c_str(),
                                    L"DW Startup Test Daemon", WS_POPUP, 0, 0, 1, 1,
                                    nullptr, nullptr, g_daemon.hInst, nullptr);
    Check(g_daemon.hwnd != nullptr, "create isolated daemon test window");

    TestWallpaperTracker();
    TestDaemonWallpaperState(tmpDir.path);
    TestDaemonDelayedAndExternalWallpaper(tmpDir.path);
    TestColdBootP0Fixes(tmpDir.path);
    TestSwitchLatencyOptimizations(tmpDir.path);
    TestThumbnails(tmpDir.path);
    TestLocalizationAndShellIdentity();

    DestroyWindow(g_daemon.hwnd);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    UnregisterClassW(clsName.c_str(), g_daemon.hInst);
    DeleteCriticalSection(&g_daemon.ipcLock);
    CoUninitialize();

    std::printf("ALL M7 STARTUP TESTS PASSED (%d checks, zero real wallpaper/config/autostart writes)\n", g_checks);
    return 0;
}
