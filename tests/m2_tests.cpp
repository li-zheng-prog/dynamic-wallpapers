// ============================================================================
// m2_tests.cpp - Isolated unit & integration tests for M2:
//   1. Task Scheduler 2.0 COM autostart registration, PT0S/battery/args audit,
//      legacy Run cleanup, idempotent update, and clean removal.
//   2. Group-Policy Registry fallback mode.
//   3. Live DynamicWallpapers.exe --autostart --boot-bench timing & exit check.
// All tests use isolated task/registry identifiers and never touch user config,
// real autostart entries, or desktop wallpaper.
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "autostart.h"
#include "core.h"

namespace {

int g_checks = 0;

void Check(bool cond, const char* name) {
    ++g_checks;
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        throw 1;
    }
}

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupApprovedRunKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

void SetRunTestValue(const std::wstring& name, const std::wstring& value) {
    HKEY key = nullptr;
    Check(RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE,
                          nullptr, &key, nullptr) == ERROR_SUCCESS,
          "open Run key for test fixture");
    LSTATUS st = RegSetValueExW(key, name.c_str(), 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(value.c_str()),
                                static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    Check(st == ERROR_SUCCESS, "write Run test value");
}

bool HasRunTestValue(const std::wstring& name) {
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD sz = sizeof(buf);
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, name.c_str(),
                        RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS;
}

void SetStartupApprovedTestValue(const std::wstring& name) {
    HKEY key = nullptr;
    Check(RegCreateKeyExW(HKEY_CURRENT_USER, kStartupApprovedRunKey, 0, nullptr, 0, KEY_SET_VALUE,
                          nullptr, &key, nullptr) == ERROR_SUCCESS,
          "open StartupApproved\\Run key for test fixture");
    const BYTE enabledBlob[12] = {0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    LSTATUS st = RegSetValueExW(key, name.c_str(), 0, REG_BINARY, enabledBlob, sizeof(enabledBlob));
    RegCloseKey(key);
    Check(st == ERROR_SUCCESS, "write StartupApproved\\Run test value");
}

bool HasStartupApprovedTestValue(const std::wstring& name) {
    DWORD sz = 0;
    return RegGetValueW(HKEY_CURRENT_USER, kStartupApprovedRunKey, name.c_str(),
                        RRF_RT_ANY, nullptr, nullptr, &sz) == ERROR_SUCCESS;
}

struct AutoStartCleanupGuard {
    dw::AutoStartOptions opt;
    ~AutoStartCleanupGuard() {
        dw::DisableAutoStart(opt);
    }
};

void TestTaskSchedulerEngine() {
    const DWORD pid = GetCurrentProcessId();
    dw::AutoStartOptions opt;
    opt.taskFolder = L"\\DynamicWallpapers";
    opt.taskName = L"DynamicWallpapers_TestTask_" + std::to_wstring(pid);
    opt.regValueName = L"DynamicWallpapers_TestRun_" + std::to_wstring(pid);
    opt.legacyRegValueName = L"TimeWall_TestRun_" + std::to_wstring(pid);
    opt.allowRegistryFallback = false;
    opt.forceRegistryFallback = false;

    AutoStartCleanupGuard guard{opt};
    dw::DisableAutoStart(opt);

    // Pre-populate legacy HKCU\...\Run and StartupApproved\Run entries to verify automatic cleanup.
    Check(!dw::HasLegacyRegistryAutoStart(opt.regValueName.c_str(), opt.legacyRegValueName.c_str()),
          "HasLegacyRegistryAutoStart is false when no Run fixture exists");
    SetRunTestValue(opt.regValueName, L"\"C:\\Legacy\\DynamicWallpapers.exe\"");
    SetRunTestValue(opt.legacyRegValueName, L"\"C:\\Legacy\\TimeWall.exe\"");
    SetStartupApprovedTestValue(opt.regValueName);
    SetStartupApprovedTestValue(opt.legacyRegValueName);
    Check(HasRunTestValue(opt.regValueName) && HasRunTestValue(opt.legacyRegValueName) &&
              HasStartupApprovedTestValue(opt.regValueName) &&
              HasStartupApprovedTestValue(opt.legacyRegValueName),
          "legacy Run and StartupApproved fixtures created");
    Check(dw::HasLegacyRegistryAutoStart(opt.regValueName.c_str(), opt.legacyRegValueName.c_str()),
          "HasLegacyRegistryAutoStart detects legacy Run entries without COM");

    const std::wstring testExe1 = L"C:\\Program Files\\Dynamic Wallpapers Test\\DynamicWallpapers.exe";
    dw::AutoStartEngine eng = dw::EnableAutoStart(testExe1, L"--autostart", opt);
    Check(eng == dw::AutoStartEngine::TaskScheduler, "EnableAutoStart uses TaskScheduler");

    Check(!HasRunTestValue(opt.regValueName), "current Run fixture cleaned up");
    Check(!HasRunTestValue(opt.legacyRegValueName), "legacy Run fixture cleaned up");
    Check(!HasStartupApprovedTestValue(opt.regValueName), "current StartupApproved fixture cleaned up");
    Check(!HasStartupApprovedTestValue(opt.legacyRegValueName), "legacy StartupApproved fixture cleaned up");
    Check(!dw::HasLegacyRegistryAutoStart(opt.regValueName.c_str(), opt.legacyRegValueName.c_str()),
          "HasLegacyRegistryAutoStart is false after migration cleanup");

    dw::AutoStartStatus st = dw::QueryAutoStartStatus(opt);
    Check(st.enabled, "QueryAutoStartStatus reports enabled");
    Check(st.engine == dw::AutoStartEngine::TaskScheduler, "engine is TaskScheduler");
    Check(st.hasBackgroundFlag, "background flag present");
    Check(_wcsicmp(st.exePath.c_str(), testExe1.c_str()) == 0, "exePath matches");
    Check(st.arguments == L"--autostart", "arguments match --autostart");
    Check(st.executionTimeLimit == L"PT0S", "ExecutionTimeLimit is PT0S");
    Check(st.logonDelay.empty() || st.logonDelay == L"PT0S", "LogonTrigger Delay is immediate (empty or PT0S)");
    Check(st.allowOnBatteries, "battery start/run flags enabled");
    Check(!st.principalUserId.empty() && !st.triggerUserId.empty(),
          "Principal.UserId and LogonTrigger.UserId populated via SID registration");
    Check(st.allowDemandStart && !st.runOnlyIfIdle && !st.stopOnIdleEnd &&
              !st.disallowStartOnRemoteAppSession && st.priority == 4,
          "hardened P0 Task Scheduler settings verified (AllowDemandStart, non-idle, RemoteApp, priority=4)");

    // Verify idempotent update when exe path changes.
    const std::wstring testExe2 = L"D:\\Portable Apps\\DynamicWallpapers.exe";
    eng = dw::EnableAutoStart(testExe2, L"--autostart", opt);
    Check(eng == dw::AutoStartEngine::TaskScheduler, "re-EnableAutoStart succeeds");
    dw::AutoStartStatus st2 = dw::QueryAutoStartStatus(opt);
    Check(st2.enabled && _wcsicmp(st2.exePath.c_str(), testExe2.c_str()) == 0,
          "updated exePath reflected in Task Scheduler");

    // Verify SyncAutoStartWithConfig(false) disables cleanly.
    dw::AutoStartEngine outEng = dw::AutoStartEngine::TaskScheduler;
    Check(dw::SyncAutoStartWithConfig(false, testExe2, &outEng, opt),
          "SyncAutoStartWithConfig(false) succeeds");
    Check(outEng == dw::AutoStartEngine::None, "outEngine is None after disable");
    Check(!dw::IsAutoStartEnabled(opt), "IsAutoStartEnabled false after disable");
    Check(dw::GetAutoStartEngine(opt) == dw::AutoStartEngine::None, "engine None after disable");

    std::puts("PASS: Task Scheduler COM autostart, PT0S/battery/args, cleanup, and removal");
}

void TestRegistryFallbackEngine() {
    const DWORD pid = GetCurrentProcessId();
    dw::AutoStartOptions opt;
    opt.taskFolder = L"\\DynamicWallpapers";
    opt.taskName = L"DynamicWallpapers_TestFallback_" + std::to_wstring(pid);
    opt.regValueName = L"DynamicWallpapers_TestFallbackRun_" + std::to_wstring(pid);
    opt.legacyRegValueName = L"TimeWall_TestFallbackRun_" + std::to_wstring(pid);
    opt.allowRegistryFallback = true;
    opt.forceRegistryFallback = true;

    AutoStartCleanupGuard guard{opt};
    dw::DisableAutoStart(opt);

    SetRunTestValue(opt.legacyRegValueName, L"\"C:\\Old\\TimeWall.exe\"");

    const std::wstring testExe = L"C:\\Users\\Test User\\DynamicWallpapers.exe";
    dw::AutoStartEngine eng = dw::EnableAutoStart(testExe, L"--autostart", opt);
    Check(eng == dw::AutoStartEngine::Registry, "forced fallback uses Registry");
    Check(!HasRunTestValue(opt.legacyRegValueName), "legacy Run value cleaned in fallback mode");

    dw::AutoStartStatus st = dw::QueryAutoStartStatus(opt);
    Check(st.enabled, "Registry status enabled");
    Check(st.engine == dw::AutoStartEngine::Registry, "engine is Registry");
    Check(st.hasBackgroundFlag, "Registry status hasBackgroundFlag");
    Check(_wcsicmp(st.exePath.c_str(), testExe.c_str()) == 0, "Registry exePath matches");
    Check(st.arguments == L"--autostart", "Registry arguments match");

    Check(dw::DisableAutoStart(opt), "DisableAutoStart removes Registry entry");
    Check(!dw::IsAutoStartEnabled(opt), "Registry entry removed");

    std::puts("PASS: Registry fallback autostart and cleanup");
}

void TestDaemonBootBenchExe() {
    const std::wstring daemonExe = JoinPath(ExeDir(), L"DynamicWallpapers.exe");
    Check(FileExists(daemonExe), "build/DynamicWallpapers.exe exists beside test exe");

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    Check(CreatePipe(&readPipe, &writePipe, &sa, 0) != FALSE, "CreatePipe for stdout");
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;

    std::wstring cmd = L"\"" + daemonExe + L"\" --autostart --boot-bench";
    PROCESS_INFORMATION pi{};
    BOOL launched = CreateProcessW(daemonExe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW, nullptr, ExeDir().c_str(), &si, &pi);
    CloseHandle(writePipe);
    Check(launched != FALSE, "launch DynamicWallpapers.exe --autostart --boot-bench");

    std::string output;
    char buf[512];
    DWORD bytesRead = 0;
    while (ReadFile(readPipe, buf, sizeof(buf) - 1, &bytesRead, nullptr) && bytesRead > 0) {
        buf[bytesRead] = '\0';
        output += buf;
    }
    CloseHandle(readPipe);

    DWORD wait = WaitForSingleObject(pi.hProcess, 5000);
    Check(wait == WAIT_OBJECT_0, "boot-bench daemon exited cleanly");
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    Check(exitCode == 0, "boot-bench exit code 0");

    Check(output.find("dpi_mutex_ms=") != std::string::npos, "output has dpi_mutex_ms");
    Check(output.find("config_ms=") != std::string::npos, "output has config_ms");
    Check(output.find("window_ms=") != std::string::npos, "output has window_ms");
    Check(output.find("tray_ms=") != std::string::npos, "output has tray_ms");
    Check(output.find("fastpath_ms=") != std::string::npos, "output has fastpath_ms");
    const size_t totalPos = output.find("total_ms=");
    Check(totalPos != std::string::npos, "output has total_ms");

    const double totalMs = std::strtod(output.c_str() + totalPos + std::strlen("total_ms="), nullptr);
    Check(totalMs > 0.0 && totalMs < 80.0, "boot-bench total_ms < 80ms");
    std::printf("PASS: Live daemon --autostart --boot-bench (total_ms=%.3f)\n", totalMs);
}

void TestDaemonBootTraceExe() {
    const std::wstring daemonExe = JoinPath(ExeDir(), L"DynamicWallpapers.exe");
    Check(FileExists(daemonExe), "DynamicWallpapers.exe exists for boot-trace test");

    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    const std::wstring tracePath = std::wstring(tempDir) + L"dw_boot_trace_" +
                                   std::to_wstring(GetCurrentProcessId()) + L".log";
    DeleteFileW(tracePath.c_str());

    SetEnvironmentVariableW(L"DW_BOOT_TRACE_PATH", tracePath.c_str());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + daemonExe + L"\" --autostart --boot-bench --boot-trace";
    BOOL launched = CreateProcessW(daemonExe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                                   CREATE_NO_WINDOW, nullptr, ExeDir().c_str(), &si, &pi);
    SetEnvironmentVariableW(L"DW_BOOT_TRACE_PATH", nullptr);
    Check(launched != FALSE, "launch DynamicWallpapers.exe --boot-bench --boot-trace");

    DWORD wait = WaitForSingleObject(pi.hProcess, 5000);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    Check(wait == WAIT_OBJECT_0 && exitCode == 0, "boot-trace daemon exited cleanly with code 0");

    HANDLE h = CreateFileW(tracePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(h != INVALID_HANDLE_VALUE, "boot-trace log file created");
    DWORD sz = GetFileSize(h, nullptr);
    std::string content(sz, '\0');
    DWORD rd = 0;
    if (sz > 0) ReadFile(h, content.data(), sz, &rd, nullptr);
    CloseHandle(h);
    DeleteFileW(tracePath.c_str());

    Check(content.find("uptime_ms=") != std::string::npos, "boot-trace records GetTickCount64 uptime_ms");
    Check(content.find("event=process_entry") != std::string::npos, "boot-trace records process_entry");
    Check(content.find("event=config_loaded") != std::string::npos, "boot-trace records config_loaded");
    Check(content.find("event=window_created") != std::string::npos, "boot-trace records window_created");
    Check(content.find("event=fastpath_evaluated") != std::string::npos, "boot-trace records fastpath_evaluated");
    std::puts("PASS: Live daemon --boot-trace writes milestone timeline with uptime_ms");
}

void TestZeroResidentTaskScheduler() {
    const DWORD pid = GetCurrentProcessId();
    dw::AutoStartOptions opt;
    opt.taskFolder = L"\\DynamicWallpapers";
    opt.taskName = L"DynamicWallpapers_ZeroResTest_" + std::to_wstring(pid);
    opt.regValueName = L"DynamicWallpapers_ZeroResRun_" + std::to_wstring(pid);
    opt.legacyRegValueName = L"TimeWall_ZeroResRun_" + std::to_wstring(pid);
    opt.allowRegistryFallback = false;
    opt.forceRegistryFallback = false;

    struct ZeroResCleanupGuard {
        dw::AutoStartOptions o;
        ~ZeroResCleanupGuard() {
            dw::DisableZeroResidentSchedule(o);
            dw::DisableAutoStart(o);
        }
    } guard{opt};

    dw::DisableZeroResidentSchedule(opt);
    dw::DisableAutoStart(opt);

    const std::wstring testExe = L"C:\\Users\\Test\\AppData\\Local\\Programs\\Dynamic Wallpapers\\DynamicWallpapers.exe";
    dw::AutoStartEngine eng = dw::AutoStartEngine::None;

    // 1. Enable zero-resident scheduled mode (06:30 day, 19:15 night, startOnBoot=true).
    Check(dw::SyncZeroResidentTasks(true, true, 0, true, 6 * 60 + 30, 19 * 60 + 15, testExe, &eng, opt),
          "SyncZeroResidentTasks enables daily tasks + logon --apply");
    Check(eng == dw::AutoStartEngine::TaskScheduler, "zero-resident logon uses TaskScheduler");

    const dw::ZeroResidentStatus zst = dw::QueryZeroResidentStatus(opt);
    Check(zst.active && zst.hasDayTask && zst.hasNightTask, "both _Day and _Night daily tasks registered");
    Check(zst.dayStartBoundary.find(L"T06:30:00") != std::wstring::npos, "day task boundary matches 06:30");
    Check(zst.nightStartBoundary.find(L"T19:15:00") != std::wstring::npos, "night task boundary matches 19:15");
    Check(_wcsicmp(zst.exePath.c_str(), testExe.c_str()) == 0, "daily task exePath matches");

    const dw::AutoStartStatus ast = dw::QueryAutoStartStatus(opt);
    Check(ast.enabled && ast.arguments == L"--apply", "zero-resident logon task uses one-shot --apply");

    // 2. Switching to Follow System (switchMode=1) removes daily tasks & restores --autostart logon.
    Check(dw::SyncZeroResidentTasks(true, true, 1, true, 6 * 60 + 30, 19 * 60 + 15, testExe, &eng, opt),
          "SyncZeroResidentTasks falls back to resident when switchMode=1");
    const dw::ZeroResidentStatus zstOff = dw::QueryZeroResidentStatus(opt);
    Check(!zstOff.active && !zstOff.hasDayTask && !zstOff.hasNightTask, "daily tasks cleaned up in switchMode=1");
    const dw::AutoStartStatus astRes = dw::QueryAutoStartStatus(opt);
    Check(astRes.enabled && astRes.arguments == L"--autostart", "logon task restored to --autostart");

    // 3. Clean disable removes everything.
    Check(dw::SyncZeroResidentTasks(false, true, 0, false, 360, 1080, testExe, &eng, opt),
          "SyncZeroResidentTasks clean disable succeeds");
    Check(!dw::IsAutoStartEnabled(opt) && !dw::QueryZeroResidentStatus(opt).active,
          "all tasks cleanly removed");

    std::puts("PASS: P3 Zero-Resident Task Scheduler daily tasks, logon --apply, and cleanup");
}

} // namespace

int main() {
    try {
        TestTaskSchedulerEngine();
        TestRegistryFallbackEngine();
        TestZeroResidentTaskScheduler();
        TestDaemonBootBenchExe();
        TestDaemonBootTraceExe();
        std::printf("ALL M2 TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    } catch (...) {
        return 1;
    }
}
