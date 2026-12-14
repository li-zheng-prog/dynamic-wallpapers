// ============================================================================
// setup_logic.h - Pure Win32/Core installer & uninstaller helpers.
//
// Decoupled from Direct2D/UI so both setup.cpp and automated unit tests can
// validate manifest parsing, dual-EXE payload checks, process shutdown,
// Task Scheduler autostart wiring, and delayed uninstall cleanup.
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
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "autostart.h"
#include "core.h"
#include "install_locale.h"
#include "ipc.h"
#include "shell_identity.h"

namespace dw::setup {

inline constexpr wchar_t kAppDisplay[] = L"Dynamic Wallpapers";
inline constexpr wchar_t kAppExe[] = L"DynamicWallpapers.exe";
inline constexpr wchar_t kUiExe[] = L"DynamicWallpapersUI.exe";
inline constexpr wchar_t kLegacyDisplay[] = L"\u58c1\u7eb8\u968f\u65f4\u95f4\u53d8\u5316";
inline constexpr wchar_t kLegacyAppName[] = L"TimeWall";
inline constexpr wchar_t kSetupWindowClass[] = L"DynamicWallpapersSetupWindow";
inline constexpr UINT kSetupQuitMsg = WM_APP + 3;

struct PayloadItem {
    int id = 0;
    std::wstring kind;    // "app" / "theme"
    std::wstring rel;     // Path relative to the installation directory.
    std::wstring theme;   // Theme name when kind == "theme".
    unsigned long long size = 0;
};

struct ThemeGroup {
    std::wstring name;
    unsigned long long size = 0;
    int imageCount = 0;
    bool include = true;
};

inline bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) return false;
    }
    return true;
}

inline bool HasImageExtension(std::wstring_view path) {
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring_view::npos) return false;
    const std::wstring_view ext = path.substr(dot);
    return EqualsIgnoreCase(ext, L".jpg") ||
           EqualsIgnoreCase(ext, L".jpeg") ||
           EqualsIgnoreCase(ext, L".png") ||
           EqualsIgnoreCase(ext, L".bmp") ||
           EqualsIgnoreCase(ext, L".webp");
}

inline bool ParsePayloadManifest(std::string_view utf8Bytes,
                                 std::vector<PayloadItem>& outItems,
                                 std::vector<ThemeGroup>& outThemes) {
    outItems.clear();
    outThemes.clear();
    if (utf8Bytes.empty()) return false;

    if (utf8Bytes.size() >= 3 &&
        static_cast<unsigned char>(utf8Bytes[0]) == 0xEF &&
        static_cast<unsigned char>(utf8Bytes[1]) == 0xBB &&
        static_cast<unsigned char>(utf8Bytes[2]) == 0xBF) {
        utf8Bytes.remove_prefix(3);
    }
    if (utf8Bytes.empty()) return false;

    const int wlen = MultiByteToWideChar(
        CP_UTF8, 0, utf8Bytes.data(), static_cast<int>(utf8Bytes.size()), nullptr, 0);
    if (wlen <= 0) return false;

    std::wstring wide(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8Bytes.data(), static_cast<int>(utf8Bytes.size()), wide.data(), wlen);

    std::wstringstream ss(wide);
    std::wstring line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (line.empty()) continue;

        PayloadItem it;
        std::wstringstream ls(line);
        std::wstring part;
        int idx = 0;
        while (std::getline(ls, part, L'|')) {
            switch (idx++) {
            case 0: it.id = std::wcstol(part.c_str(), nullptr, 10); break;
            case 1: it.kind = part; break;
            case 2: it.rel = part; break;
            case 3: it.theme = part; break;
            case 4: it.size = std::wcstoull(part.c_str(), nullptr, 10); break;
            default: break;
            }
        }
        if (it.id > 0 && !it.rel.empty()) {
            outItems.push_back(std::move(it));
        }
    }

    for (const auto& it : outItems) {
        if (it.kind != L"theme") continue;
        ThemeGroup* group = nullptr;
        for (auto& existing : outThemes) {
            if (existing.name == it.theme) {
                group = &existing;
                break;
            }
        }
        if (!group) {
            ThemeGroup next;
            next.name = it.theme;
            outThemes.push_back(std::move(next));
            group = &outThemes.back();
        }
        group->size += it.size;
        if (HasImageExtension(it.rel)) {
            group->imageCount++;
        }
    }

    return !outItems.empty();
}

inline bool HasRequiredAppPayloads(const std::vector<PayloadItem>& items) {
    bool hasDaemon = false;
    bool hasUi = false;
    for (const auto& it : items) {
        if (!EqualsIgnoreCase(it.kind, L"app")) continue;
        if (EqualsIgnoreCase(it.rel, kAppExe)) hasDaemon = true;
        else if (EqualsIgnoreCase(it.rel, kUiExe)) hasUi = true;
    }
    return hasDaemon && hasUi;
}

inline std::vector<PayloadItem> FilterSelectedPayloads(const std::vector<PayloadItem>& items,
                                                       const std::vector<ThemeGroup>& themes) {
    std::vector<PayloadItem> selected;
    selected.reserve(items.size());
    for (const auto& it : items) {
        if (it.kind == L"theme") {
            bool include = false;
            for (const auto& t : themes) {
                if (t.name == it.theme && t.include) {
                    include = true;
                    break;
                }
            }
            if (!include) continue;
        }
        selected.push_back(it);
    }
    return selected;
}

inline DWORD EstimatedInstallSizeKB(const std::vector<PayloadItem>& selectedItems) {
    unsigned long long totalBytes = 0;
    for (const auto& it : selectedItems) {
        totalBytes += it.size;
    }
    return static_cast<DWORD>(totalBytes / 1024ULL);
}

inline bool HasExistingInstallAt(const std::wstring& installDir, bool checkRegistry = true) {
    if (checkRegistry) {
        for (const wchar_t* key : {
                kUninstallKey,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\TimeWall" }) {
            HKEY opened = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_READ, &opened) == ERROR_SUCCESS) {
                RegCloseKey(opened);
                return true;
            }
        }
    }
    if (installDir.empty()) return false;
    for (const wchar_t* exeName : { kAppExe, kUiExe }) {
        const DWORD attrs = GetFileAttributesW(JoinPath(installDir, exeName).c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            return true;
        }
    }
    return false;
}

inline bool StopRunningAppInstances(DWORD waitBudgetMs,
                                    const std::function<void()>& pumpFn,
                                    const std::vector<std::wstring>& extraClasses = {}) {
    struct TargetClass {
        std::wstring cls;
        bool useIpc = false;
        dw::IpcCmd cmd = dw::IpcCmd::QuitUi;
    };

    std::vector<TargetClass> targets;
    if (extraClasses.empty()) {
        targets.push_back({dw::kUiWindowClass, true, dw::IpcCmd::QuitUi});
        targets.push_back({dw::kLegacyUiWindowClass, false, dw::IpcCmd::QuitUi});
        targets.push_back({dw::kDaemonWindowClass, true, dw::IpcCmd::QuitDaemon});
    } else {
        for (const auto& cls : extraClasses) {
            if (cls == dw::kUiWindowClass) {
                targets.push_back({cls, true, dw::IpcCmd::QuitUi});
            } else if (cls == dw::kDaemonWindowClass) {
                targets.push_back({cls, true, dw::IpcCmd::QuitDaemon});
            } else {
                targets.push_back({cls, false, dw::IpcCmd::QuitUi});
            }
        }
    }

    const DWORD selfPid = GetCurrentProcessId();
    const ULONGLONG deadline = GetTickCount64() + waitBudgetMs;

    for (int round = 0; round < 3; ++round) {
        std::vector<HANDLE> procHandles;
        std::vector<DWORD> seenPids;
        bool anyWindowFound = false;

        for (const auto& target : targets) {
            HWND h = nullptr;
            while ((h = FindWindowExW(nullptr, h, target.cls.c_str(), nullptr)) != nullptr) {
                DWORD pid = 0;
                GetWindowThreadProcessId(h, &pid);
                if (pid == 0 || pid == selfPid) continue;
                anyWindowFound = true;

                if (std::find(seenPids.begin(), seenPids.end(), pid) == seenPids.end()) {
                    seenPids.push_back(pid);
                    if (HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
                        procHandles.push_back(proc);
                    }
                }

                if (target.useIpc) {
                    if (!dw::SendIpcToWindow(h, target.cmd, L"", 1200, false)) {
                        PostMessageW(h, kSetupQuitMsg, 0, 0);
                    }
                } else {
                    PostMessageW(h, kSetupQuitMsg, 0, 0);
                }
            }
        }

        if (!anyWindowFound) {
            for (HANDLE p : procHandles) CloseHandle(p);
            return true;
        }

        while (!procHandles.empty()) {
            const ULONGLONG now = GetTickCount64();
            if (now >= deadline) break;
            const DWORD slice = static_cast<DWORD>(std::min<ULONGLONG>(50ULL, deadline - now));
            const DWORD waitCount = static_cast<DWORD>(
                std::min<size_t>(procHandles.size(), MAXIMUM_WAIT_OBJECTS));
            WaitForMultipleObjects(waitCount, procHandles.data(), TRUE, slice);
            if (pumpFn) pumpFn();

            auto it = procHandles.begin();
            while (it != procHandles.end()) {
                if (WaitForSingleObject(*it, 0) == WAIT_OBJECT_0) {
                    CloseHandle(*it);
                    it = procHandles.erase(it);
                } else {
                    ++it;
                }
            }
        }

        for (HANDLE p : procHandles) CloseHandle(p);
        if (GetTickCount64() >= deadline) break;
    }

    for (const auto& target : targets) {
        HWND h = nullptr;
        while ((h = FindWindowExW(nullptr, h, target.cls.c_str(), nullptr)) != nullptr) {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (pid != 0 && pid != selfPid) {
                return false;
            }
        }
    }
    return true;
}

inline dw::AutoStartEngine ApplySetupAutoStart(
    bool wantAutoStart,
    const std::wstring& daemonExe,
    const dw::AutoStartOptions& opt = dw::DefaultAutoStartOptions()) {
    if (wantAutoStart) {
        return dw::EnableAutoStart(daemonExe, L"--autostart", opt);
    }
    dw::DisableAutoStart(opt);
    return dw::AutoStartEngine::None;
}

inline std::wstring BuildUninstallCleanupCommand(const std::wstring& selfExe,
                                                 const std::wstring& exeDir,
                                                 bool removeDir,
                                                 bool uiExists,
                                                 bool iconExists) {
    std::wstring bat = L"cmd.exe /c ping 127.0.0.1 -n 3 > nul & del /f /q \"" + selfExe + L"\"";
    if (uiExists && !exeDir.empty()) {
        bat += L" & del /f /q \"" + JoinPath(exeDir, kUiExe) + L"\"";
    }
    if (!removeDir && iconExists && !exeDir.empty()) {
        bat += L" & del /f /q \"" + JoinPath(exeDir, kShellIconFile) + L"\"";
    }
    if (removeDir && !exeDir.empty()) {
        bat += L" & rmdir /s /q \"" + exeDir + L"\"";
    }
    return bat;
}

} // namespace dw::setup
