// ============================================================================
// m6_tests.cpp - Isolated unit & integration tests for M6:
//   1. Dual-process payload manifest parsing, theme grouping & completeness checks
//   2. Existing installation detection (DynamicWallpapers.exe / DynamicWallpapersUI.exe)
//   3. Setup Task Scheduler autostart registration & legacy Run cleanup
//   4. Dual-process IPC & legacy window shutdown orchestration (isolated test classes)
//   5. Delayed uninstall cleanup command generation
//
// All tests use isolated temp directories, PID-scoped Task Scheduler names, and
// temporary test window classes so real user settings and apps are untouched.
// ============================================================================
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "autostart.h"
#include "core.h"
#include "ipc.h"
#include "setup_logic.h"

namespace {

int g_checks = 0;

void Check(bool cond, const char* msg) {
    ++g_checks;
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        std::fflush(stderr);
        throw 1;
    }
}

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

void SetRunTestValue(const std::wstring& name, const std::wstring& value) {
    HKEY key = nullptr;
    Check(RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE,
                          nullptr, &key, nullptr) == ERROR_SUCCESS,
          "open Run key for M6 fixture");
    LSTATUS st = RegSetValueExW(key, name.c_str(), 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(value.c_str()),
                                static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    Check(st == ERROR_SUCCESS, "write Run test fixture");
}

bool HasRunTestValue(const std::wstring& name) {
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD sz = sizeof(buf);
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, name.c_str(),
                        RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS;
}

struct AutoStartCleanupGuard {
    dw::AutoStartOptions opt;
    ~AutoStartCleanupGuard() {
        dw::DisableAutoStart(opt);
    }
};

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

void WriteEmptyFile(const std::wstring& p) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(h != INVALID_HANDLE_VALUE, "create temp file");
    CloseHandle(h);
}

void TestManifestParsingAndDualExeValidation() {
    const std::string manifest =
        "\xEF\xBB\xBF"
        "1001|app|DynamicWallpapers.exe||352256\r\n"
        "1002|app|DynamicWallpapersUI.exe||1064960\r\n"
        "1003|app|DynamicWallpapers-logo-v5.ico||52220\r\n"
        "1004|theme|themes\\Big Sur Graphic\\Big Sur Graphic_1.jpg|Big Sur Graphic|1024000\r\n"
        "1005|theme|themes\\Big Sur Graphic\\Big Sur Graphic_2.png|Big Sur Graphic|2048000\r\n"
        "1006|theme|themes\\Big Sur Graphic\\theme.json|Big Sur Graphic|152\r\n"
        "1007|theme|themes\\Alpine\\Alpine_1.jpg|Alpine|512000\r\n"
        "1008|theme|themes\\Alpine\\Alpine_2.JPG|Alpine|512000\r\n";

    std::vector<dw::setup::PayloadItem> items;
    std::vector<dw::setup::ThemeGroup> themes;
    Check(dw::setup::ParsePayloadManifest(manifest, items, themes), "ParsePayloadManifest succeeds");
    Check(items.size() == 8, "parsed 8 payload entries");
    Check(themes.size() == 2, "grouped into 2 themes");
    Check(themes[0].name == L"Big Sur Graphic" && themes[0].imageCount == 2 &&
              themes[0].size == 1024000ULL + 2048000ULL + 152ULL,
          "Big Sur Graphic theme metadata aggregated");
    Check(themes[1].name == L"Alpine" && themes[1].imageCount == 2 &&
              themes[1].size == 1024000ULL,
          "Alpine case-insensitive image extension counted");
    Check(dw::setup::HasRequiredAppPayloads(items), "dual-process EXEs verified");

    themes[1].include = false;
    const auto selected = dw::setup::FilterSelectedPayloads(items, themes);
    Check(selected.size() == 6, "deselected theme filtered out");
    const DWORD expectedKb = static_cast<DWORD>(
        (352256ULL + 1064960ULL + 52220ULL + 1024000ULL + 2048000ULL + 152ULL) / 1024ULL);
    Check(dw::setup::EstimatedInstallSizeKB(selected) == expectedKb,
          "EstimatedInstallSizeKB matches selected files");

    // Single-EXE manifests must be rejected.
    std::vector<dw::setup::PayloadItem> missingUi;
    std::vector<dw::setup::ThemeGroup> unusedThemes;
    Check(dw::setup::ParsePayloadManifest("1001|app|DynamicWallpapers.exe||352256\n",
                                          missingUi, unusedThemes),
          "partial manifest parses");
    Check(!dw::setup::HasRequiredAppPayloads(missingUi),
          "HasRequiredAppPayloads rejects missing DynamicWallpapersUI.exe");

    std::vector<dw::setup::PayloadItem> missingDaemon;
    Check(dw::setup::ParsePayloadManifest("1001|app|DynamicWallpapersUI.exe||1064960\n",
                                          missingDaemon, unusedThemes),
          "UI-only manifest parses");
    Check(!dw::setup::HasRequiredAppPayloads(missingDaemon),
          "HasRequiredAppPayloads rejects missing DynamicWallpapers.exe");
}

void TestHasExistingInstallDetection() {
    wchar_t tmpRoot[MAX_PATH] = {};
    Check(GetTempPathW(MAX_PATH, tmpRoot) > 0, "GetTempPathW succeeds");

    TempDirGuard dir;
    dir.path = JoinPath(tmpRoot, L"dw_m6_install_" + std::to_wstring(GetCurrentProcessId()));
    CreateDirectoryW(dir.path.c_str(), nullptr);

    Check(!dw::setup::HasExistingInstallAt(dir.path, false),
          "empty directory has no existing install");

    const std::wstring daemonExe = JoinPath(dir.path, dw::setup::kAppExe);
    WriteEmptyFile(daemonExe);
    dir.files.push_back(daemonExe);
    Check(dw::setup::HasExistingInstallAt(dir.path, false),
          "detects existing daemon executable");

    DeleteFileW(daemonExe.c_str());
    Check(!dw::setup::HasExistingInstallAt(dir.path, false),
          "empty again after removing daemon executable");

    const std::wstring uiExe = JoinPath(dir.path, dw::setup::kUiExe);
    WriteEmptyFile(uiExe);
    dir.files.push_back(uiExe);
    Check(dw::setup::HasExistingInstallAt(dir.path, false),
          "detects existing UI executable");
}

void TestSetupAutoStartTaskSchedulerAndCleanup() {
    const DWORD pid = GetCurrentProcessId();
    dw::AutoStartOptions opt;
    opt.taskFolder = L"\\DynamicWallpapers";
    opt.taskName = L"DynamicWallpapers_M6TestTask_" + std::to_wstring(pid);
    opt.regValueName = L"DynamicWallpapers_M6Run_" + std::to_wstring(pid);
    opt.legacyRegValueName = L"TimeWall_M6Run_" + std::to_wstring(pid);
    opt.allowRegistryFallback = false;
    opt.forceRegistryFallback = false;

    AutoStartCleanupGuard guard{opt};
    dw::DisableAutoStart(opt);

    SetRunTestValue(opt.regValueName, L"\"C:\\Legacy\\DynamicWallpapers.exe\"");
    SetRunTestValue(opt.legacyRegValueName, L"\"C:\\Legacy\\TimeWall.exe\"");
    Check(HasRunTestValue(opt.regValueName) && HasRunTestValue(opt.legacyRegValueName),
          "legacy Run values created");

    const std::wstring targetExe = L"C:\\Users\\Test\\AppData\\Local\\Programs\\Dynamic Wallpapers\\DynamicWallpapers.exe";
    const dw::AutoStartEngine eng = dw::setup::ApplySetupAutoStart(true, targetExe, opt);
    Check(eng == dw::AutoStartEngine::TaskScheduler, "setup uses TaskScheduler autostart");

    const dw::AutoStartStatus st = dw::QueryAutoStartStatus(opt);
    Check(st.enabled && st.engine == dw::AutoStartEngine::TaskScheduler, "status enabled via TaskScheduler");
    Check(st.hasBackgroundFlag && st.arguments == L"--autostart", "task uses --autostart");
    Check(st.logonDelay.empty() || st.logonDelay == L"PT0S", "task has immediate zero logon delay (empty or PT0S)");
    Check(st.executionTimeLimit == L"PT0S", "task has PT0S unlimited runtime");
    Check(st.allowOnBatteries, "task allows battery startup");
    Check(!HasRunTestValue(opt.regValueName) && !HasRunTestValue(opt.legacyRegValueName),
          "legacy Run keys cleaned up");

    const dw::AutoStartEngine offEng = dw::setup::ApplySetupAutoStart(false, targetExe, opt);
    Check(offEng == dw::AutoStartEngine::None, "ApplySetupAutoStart(false) returns None");
    Check(!dw::IsAutoStartEnabled(opt), "task removed after ApplySetupAutoStart(false)");

    dw::AutoStartOptions regOpt = opt;
    regOpt.allowRegistryFallback = true;
    regOpt.forceRegistryFallback = true;
    const dw::AutoStartEngine regEng = dw::setup::ApplySetupAutoStart(true, targetExe, regOpt);
    Check(regEng == dw::AutoStartEngine::Registry, "registry fallback mode works");
    Check(HasRunTestValue(regOpt.regValueName), "registry fallback value written");
    dw::setup::ApplySetupAutoStart(false, targetExe, regOpt);
    Check(!HasRunTestValue(regOpt.regValueName), "registry fallback value cleaned");
}

LRESULT CALLBACK TestStopWndProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == dw::setup::kSetupQuitMsg) {
        DestroyWindow(h);
        return 0;
    }
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

void TestStopRunningAppInstancesIsolated() {
    // Note: StopRunningAppInstances skips windows owned by GetCurrentProcessId() so
    // an installer cannot terminate itself. Verify both the self-skip invariant and
    // clean handling when no foreign target windows exist.
    const std::wstring testClass = L"DW_M6_IsolatedTestWnd_" + std::to_wstring(GetCurrentProcessId());
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = TestStopWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = testClass.c_str();
    Check(RegisterClassExW(&wc) != 0, "register isolated test window class");

    HWND selfWnd = CreateWindowExW(0, testClass.c_str(), L"", WS_POPUP,
                                   0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
    Check(selfWnd != nullptr, "create isolated test window");

    int pumpCalls = 0;
    const bool stopped = dw::setup::StopRunningAppInstances(
        200,
        [&pumpCalls]() {
            ++pumpCalls;
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        },
        {testClass});
    Check(stopped, "StopRunningAppInstances completes cleanly for self-owned test class");
    Check(IsWindow(selfWnd) != FALSE, "self-owned window is not closed by StopRunningAppInstances");

    DestroyWindow(selfWnd);
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    UnregisterClassW(testClass.c_str(), wc.hInstance);
}

void TestUninstallCleanupCommand() {
    const std::wstring exeDir = L"C:\\Users\\Test\\AppData\\Local\\Programs\\Dynamic Wallpapers";
    const std::wstring selfExe = JoinPath(exeDir, L"DynamicWallpapers.exe");

    const std::wstring fullRm = dw::setup::BuildUninstallCleanupCommand(
        selfExe, exeDir, true, true, true);
    Check(fullRm.find(L"DynamicWallpapers.exe") != std::wstring::npos, "removes daemon exe");
    Check(fullRm.find(L"DynamicWallpapersUI.exe") != std::wstring::npos, "removes UI exe");
    Check(fullRm.find(L"rmdir /s /q") != std::wstring::npos, "removes install dir when removeDir=true");

    const std::wstring keepParent = dw::setup::BuildUninstallCleanupCommand(
        selfExe, exeDir, false, true, true);
    Check(keepParent.find(L"DynamicWallpapers-logo-v5.ico") != std::wstring::npos,
          "removes shell icon when parent dir is kept");
    Check(keepParent.find(L"rmdir /s /q") == std::wstring::npos,
          "does not remove parent dir when removeDir=false");
}

} // namespace

int main() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        std::fprintf(stderr, "CoInitializeEx failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return 1;
    }

    try {
        TestManifestParsingAndDualExeValidation();
        TestHasExistingInstallDetection();
        TestSetupAutoStartTaskSchedulerAndCleanup();
        TestStopRunningAppInstancesIsolated();
        TestUninstallCleanupCommand();
    } catch (...) {
        CoUninitialize();
        return 1;
    }

    CoUninitialize();
    std::printf("m6_tests: %d checks passed.\n", g_checks);
    return 0;
}
