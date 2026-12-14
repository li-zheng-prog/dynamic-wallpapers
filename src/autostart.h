// ============================================================================
// autostart.h - PowerToys-grade Task Scheduler COM autostart engine with
//               automatic legacy Run cleanup and Registry fallback.
// ============================================================================
#pragma once
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

namespace dw {

enum class AutoStartEngine {
    None = 0,
    TaskScheduler = 1,
    Registry = 2,
};

struct AutoStartStatus {
    bool enabled = false;
    AutoStartEngine engine = AutoStartEngine::None;
    bool hasBackgroundFlag = false;
    std::wstring exePath;
    std::wstring arguments;
    std::wstring taskFolder;
    std::wstring executionTimeLimit;
    std::wstring logonDelay;
    bool allowOnBatteries = false;
    std::wstring principalUserId;
    std::wstring triggerUserId;
    bool allowDemandStart = false;
    bool runOnlyIfIdle = true;
    bool stopOnIdleEnd = true;
    bool disallowStartOnRemoteAppSession = true;
    int priority = -1;
};

struct AutoStartOptions {
    std::wstring taskFolder = L"\\DynamicWallpapers";
    std::wstring taskName;
    std::wstring regValueName = L"Dynamic Wallpapers";
    std::wstring legacyRegValueName = L"TimeWall";
    bool allowRegistryFallback = true;
    bool forceRegistryFallback = false;
};

AutoStartOptions DefaultAutoStartOptions();

// Fast registry-only probe (advapi32 only; never initializes COM or loads taskschd.dll).
bool HasLegacyRegistryAutoStart(const wchar_t* regValueName = L"Dynamic Wallpapers",
                                const wchar_t* legacyRegValueName = L"TimeWall");

AutoStartStatus QueryAutoStartStatus(const AutoStartOptions& opt = DefaultAutoStartOptions());
AutoStartEngine GetAutoStartEngine(const AutoStartOptions& opt = DefaultAutoStartOptions());
bool IsAutoStartEnabled(const AutoStartOptions& opt = DefaultAutoStartOptions());

AutoStartEngine EnableAutoStart(const std::wstring& exePath,
                                const std::wstring& args = L"--autostart",
                                const AutoStartOptions& opt = DefaultAutoStartOptions());

bool DisableAutoStart(const AutoStartOptions& opt = DefaultAutoStartOptions());

bool SyncAutoStartWithConfig(bool desiredEnabled,
                             const std::wstring& exePath,
                             AutoStartEngine* outEngine = nullptr,
                             const AutoStartOptions& opt = DefaultAutoStartOptions());

struct ZeroResidentStatus {
    bool active = false;
    bool hasDayTask = false;
    bool hasNightTask = false;
    std::wstring dayStartBoundary;
    std::wstring nightStartBoundary;
    std::wstring exePath;
    std::wstring taskFolder;
};

// P3: Register/remove daily Task Scheduler triggers running `exePath --apply`
// at dayStartMinutes and nightStartMinutes (0 background processes, 0 MB RAM).
bool EnableZeroResidentSchedule(const std::wstring& exePath,
                                int dayStartMinutes,
                                int nightStartMinutes,
                                const AutoStartOptions& opt = DefaultAutoStartOptions());

bool DisableZeroResidentSchedule(const AutoStartOptions& opt = DefaultAutoStartOptions());

ZeroResidentStatus QueryZeroResidentStatus(const AutoStartOptions& opt = DefaultAutoStartOptions());

// Reconcile logon task (--autostart vs --apply) and daily schedule tasks with config.
bool SyncZeroResidentTasks(bool zeroResidentDesired,
                           bool autoSwitch,
                           int switchMode,
                           bool startOnBoot,
                           int dayStartMinutes,
                           int nightStartMinutes,
                           const std::wstring& exePath,
                           AutoStartEngine* outEngine = nullptr,
                           const AutoStartOptions& opt = DefaultAutoStartOptions());

} // namespace dw
