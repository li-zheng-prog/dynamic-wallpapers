// ============================================================================
// ipc_autostart_tests.cpp - M7 comprehensive integration & regression suite:
//   1. Fast INI parser edge cases (empty, BOMs, comments, malformed lines,
//      [Dynamic Wallpapers] vs [TimeWall] migration, full 18-field roundtrip)
//   2. ResolveFastThemePair cache consistency, invalidation & theme.json rules
//   3. Live bidirectional Daemon <-> UI WM_COPYDATA IPC across worker threads
//   4. Task Scheduler COM registration, PowerToys-parity audit, idempotency
//      & clean removal (isolated PID-scoped task/registry names)
//   5. M5 Settings, Palette/Fonts sub-pages, ThemeNameValid & TextEditState IME
// ============================================================================
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "autostart.h"
#include "core.h"
#include "ipc.h"
#include "ui_app.h"
#include "ui_dialogs.h"
#include "ui_kit/material_theme.h"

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

void PumpMessages(int maxLoops = 25) {
    MSG msg{};
    for (int i = 0; i < maxLoops && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

// ---------------------------------------------------------------------------
// Temp directory & config backup guards (zero side effects on real user state)
// ---------------------------------------------------------------------------
void RemoveTree(const std::wstring& path) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(JoinPath(path, L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            std::wstring child = JoinPath(path, name);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                RemoveTree(child);
            } else {
                SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(child.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(path.c_str());
}

struct TempDirGuard {
    std::wstring path;
    TempDirGuard() {
        wchar_t base[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, base);
        path = std::wstring(base) + L"dw_m7_ipc_test_" +
               std::to_wstring(GetCurrentProcessId()) + L"_" +
               std::to_wstring(GetTickCount64());
        CreateDirectoryW(path.c_str(), nullptr);
    }
    ~TempDirGuard() {
        if (!path.empty()) RemoveTree(path);
    }
};

struct ConfigBackupGuard {
    std::wstring path;
    bool hadFile = false;
    std::string bytes;
    bool hadReg = false;
    DWORD wx = 0, wy = 0, ww = 0, wh = 0, wmax = 0;
    bool hasWx = false, hasWy = false, hasWw = false, hasWh = false, hasWmax = false;

    ConfigBackupGuard() : path(ConfigPath()) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            hadFile = true;
            LARGE_INTEGER sz{};
            if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < 1024 * 1024) {
                bytes.resize(static_cast<size_t>(sz.QuadPart));
                DWORD rd = 0;
                ReadFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &rd, nullptr);
                bytes.resize(rd);
            }
            CloseHandle(h);
        }
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Dynamic Wallpapers", 0, KEY_READ, &key) == ERROR_SUCCESS) {
            hadReg = true;
            DWORD sz = sizeof(DWORD);
            hasWx = RegQueryValueExW(key, L"WindowX", nullptr, nullptr, reinterpret_cast<BYTE*>(&wx), &sz) == ERROR_SUCCESS;
            sz = sizeof(DWORD);
            hasWy = RegQueryValueExW(key, L"WindowY", nullptr, nullptr, reinterpret_cast<BYTE*>(&wy), &sz) == ERROR_SUCCESS;
            sz = sizeof(DWORD);
            hasWw = RegQueryValueExW(key, L"WindowW", nullptr, nullptr, reinterpret_cast<BYTE*>(&ww), &sz) == ERROR_SUCCESS;
            sz = sizeof(DWORD);
            hasWh = RegQueryValueExW(key, L"WindowH", nullptr, nullptr, reinterpret_cast<BYTE*>(&wh), &sz) == ERROR_SUCCESS;
            sz = sizeof(DWORD);
            hasWmax = RegQueryValueExW(key, L"WindowMaximized", nullptr, nullptr, reinterpret_cast<BYTE*>(&wmax), &sz) == ERROR_SUCCESS;
            RegCloseKey(key);
        }
    }

    ~ConfigBackupGuard() {
        if (hadFile) {
            HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                if (!bytes.empty()) {
                    WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
                }
                CloseHandle(h);
            }
        } else {
            DeleteFileW(path.c_str());
        }
        if (hadReg) {
            HKEY key = nullptr;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Dynamic Wallpapers", 0, nullptr, 0,
                                KEY_WRITE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
                auto restoreVal = [&](const wchar_t* name, bool had, DWORD val) {
                    if (had) RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
                    else RegDeleteValueW(key, name);
                };
                restoreVal(L"WindowX", hasWx, wx);
                restoreVal(L"WindowY", hasWy, wy);
                restoreVal(L"WindowW", hasWw, ww);
                restoreVal(L"WindowH", hasWh, wh);
                restoreVal(L"WindowMaximized", hasWmax, wmax);
                RegCloseKey(key);
            }
        } else {
            RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Dynamic Wallpapers");
        }
    }
};

void WriteRawBytes(const std::wstring& path, const void* data, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(h != INVALID_HANDLE_VALUE, "open temp file for write");
    DWORD written = 0;
    if (size > 0) {
        Check(WriteFile(h, data, static_cast<DWORD>(size), &written, nullptr) &&
              written == static_cast<DWORD>(size), "write raw bytes");
    }
    CloseHandle(h);
}

// ---------------------------------------------------------------------------
// 1. Fast INI Edge Cases
// ---------------------------------------------------------------------------
void TestFastIniEdgeCases(const std::wstring& root) {
    // Empty file
    {
        const std::wstring p = JoinPath(root, L"empty.ini");
        WriteRawBytes(p, "", 0);
        const Config c = LoadConfigFromFile(p);
        Check(c.theme.empty() && c.dayStart == 360 && c.nightStart == 1080 &&
              c.wallpaperStyle == 4 && c.accentIndex == 0 && c.railPosition == 2,
              "empty INI yields valid defaults");
    }

    // UTF-16 LE BOM only (2 bytes)
    {
        const std::wstring p = JoinPath(root, L"bom_only.ini");
        const unsigned char bom[] = {0xFF, 0xFE};
        WriteRawBytes(p, bom, sizeof(bom));
        const Config c = LoadConfigFromFile(p);
        Check(c.dayStart == 360 && c.nightStart == 1080 && c.autoSwitch,
              "UTF-16 LE BOM-only INI yields defaults");
    }

    // Comments (# and ;), malformed lines without '=', unrelated section ignored
    {
        const std::wstring p = JoinPath(root, L"comments_malformed.ini");
        const std::string content =
            "# hash comment\r\n"
            "; semicolon comment\r\n"
            "malformed_line_without_equals\r\n"
            "[OtherSection]\r\n"
            "Theme=ShouldNotLoad\r\n"
            "DayStart=123\r\n"
            "[Dynamic Wallpapers]\r\n"
            "=missing_key\r\n"
            "Theme=ValidTheme\r\n"
            "  # indented comment\r\n"
            "DayStart=480\r\n"
            "NightStart=1200\r\n";
        WriteRawBytes(p, content.data(), content.size());
        const Config c = LoadConfigFromFile(p);
        Check(c.theme == L"ValidTheme" && c.dayStart == 480 && c.nightStart == 1200,
              "parser ignores comments, malformed lines, and unrelated sections");
    }

    // UTF-16 BE BOM + [TimeWall] fallback + full 18-field roundtrip
    {
        const std::wstring p = JoinPath(root, L"utf16be_timewall.ini");
        const std::wstring wbody =
            L"[TimeWall]\r\n"
            L"Theme=星辰大海\r\n"
            L"WallpaperStyle=5\r\n"
            L"MinimizeToTray=0\r\n"
            L"[Dynamic Wallpapers]\r\n"
            L"WallpaperStyle=3\r\n";
        std::vector<unsigned char> bytes;
        bytes.push_back(0xFE);
        bytes.push_back(0xFF);
        for (wchar_t ch : wbody) {
            bytes.push_back(static_cast<unsigned char>((static_cast<unsigned int>(ch) >> 8) & 0xFF));
            bytes.push_back(static_cast<unsigned char>(static_cast<unsigned int>(ch) & 0xFF));
        }
        WriteRawBytes(p, bytes.data(), bytes.size());

        const Config loaded = LoadConfigFromFile(p);
        Check(loaded.theme == L"星辰大海" && loaded.wallpaperStyle == 3 && !loaded.minimizeToTray,
              "UTF-16 BE + [Dynamic Wallpapers] override over [TimeWall]");
    }

    // Full 18-field roundtrip
    {
        const std::wstring p = JoinPath(root, L"roundtrip_all.ini");
        Config in{};
        in.theme = L"Aurora_极光";
        in.noTheme = true;
        in.dayStart = 390;
        in.nightStart = 1170;
        in.autoSwitch = false;
        in.switchMode = 1;
        in.startOnBoot = true;
        in.minimizeToTray = false;
        in.wallpaperStyle = 5;
        in.appearance = 2;
        in.language = AppLanguage::English;
        in.chineseFont = L"微软雅黑";
        in.englishFont = L"Cascadia Code";
        in.accentIndex = 6;
        in.railPosition = 0;
        in.cachedThemeName = L"Aurora_极光";
        in.cachedDayImage = JoinPath(root, L"day.png");
        in.cachedNightImage = JoinPath(root, L"night.png");

        Check(SaveConfigToFile(in, p), "SaveConfigToFile succeeds for 18-field roundtrip");
        const Config out = LoadConfigFromFile(p);
        Check(out.theme == in.theme && out.noTheme == in.noTheme &&
                  out.dayStart == in.dayStart && out.nightStart == in.nightStart &&
                  out.autoSwitch == in.autoSwitch && out.switchMode == in.switchMode &&
                  out.startOnBoot == in.startOnBoot && out.minimizeToTray == in.minimizeToTray &&
                  out.wallpaperStyle == in.wallpaperStyle && out.appearance == in.appearance &&
                  out.language == in.language && out.chineseFont == in.chineseFont &&
                  out.englishFont == in.englishFont && out.accentIndex == in.accentIndex &&
                  out.railPosition == in.railPosition && out.cachedThemeName == in.cachedThemeName &&
                  out.cachedDayImage == in.cachedDayImage && out.cachedNightImage == in.cachedNightImage,
              "all 18 Config fields survive SaveConfigToFile -> LoadConfigFromFile");
    }

    std::puts("PASS: Fast INI edge cases (empty, BOMs, comments, malformed lines, 18-field roundtrip)");
}

// ---------------------------------------------------------------------------
// 2. ResolveFastThemePair Cache Consistency
// ---------------------------------------------------------------------------
void TestResolveFastThemePairConsistency(const std::wstring& root) {
    const std::wstring root0 = JoinPath(root, L"themes_user");
    const std::wstring root1 = JoinPath(root, L"themes_builtin");
    CreateDirectoryW(root0.c_str(), nullptr);
    CreateDirectoryW(root1.c_str(), nullptr);

    const std::wstring folder = JoinPath(root0, L"folder_alpha");
    CreateDirectoryW(folder.c_str(), nullptr);
    const std::wstring dayImg = JoinPath(folder, L"pic_1.jpg");
    const std::wstring nightImg = JoinPath(folder, L"pic_2.jpg");
    WriteRawBytes(dayImg, "DAY", 3);
    WriteRawBytes(nightImg, "NIGHT", 5);

    const std::string json =
        "{\n"
        "  \"displayName\": \"Alpine Dawn\",\n"
        "  \"imageFilename\": \"pic_*.jpg\",\n"
        "  \"dayImageList\": [1],\n"
        "  \"nightImageList\": [2]\n"
        "}\n";
    WriteRawBytes(JoinPath(folder, L"theme.json"), json.data(), json.size());

    ThemeInfo info{};
    info.name = L"Alpine Dawn";
    info.folder = folder;
    info.dayImage = dayImg;
    info.nightImage = nightImg;

    Config cfg{};
    cfg.theme = L"Alpine Dawn";
    UpdateThemeCache(cfg, info);

    std::wstring resolvedDay, resolvedNight;
    Check(ResolveFastThemePair(cfg, {}, resolvedDay, resolvedNight) &&
              resolvedDay == dayImg && resolvedNight == nightImg,
          "hot cache resolves with empty roots");

    // Invalidate by removing cached file path -> must fall back to scanning theme.json displayName
    cfg.cachedDayImage = JoinPath(root, L"deleted_day.jpg");
    Check(ResolveFastThemePair(cfg, {root0, root1}, resolvedDay, resolvedNight) &&
              resolvedDay == dayImg && resolvedNight == nightImg,
          "broken cache falls back to theme.json displayName lookup");

    ClearThemeCache(cfg);
    Check(cfg.cachedThemeName.empty() && cfg.cachedDayImage.empty() && cfg.cachedNightImage.empty(),
          "ClearThemeCache clears all 3 cached fields");

    cfg.noTheme = true;
    Check(!ResolveFastThemePair(cfg, {root0, root1}, resolvedDay, resolvedNight),
          "noTheme=true prevents theme resolution");

    std::puts("PASS: ResolveFastThemePair cache hit, invalidation, displayName fallback, and clear");
}

// ---------------------------------------------------------------------------
// 3. Live Bidirectional Daemon <-> UI WM_COPYDATA IPC
// ---------------------------------------------------------------------------
struct IpcPeerContext {
    std::wstring className;
    HANDLE readyEvent = nullptr;
    HWND hwnd = nullptr;
    bool returnAck = true;
    std::vector<dw::IpcMessage> received;
};

LRESULT CALLBACK PeerIpcWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* ctx = reinterpret_cast<IpcPeerContext*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_COPYDATA && ctx) {
        dw::IpcMessage parsed{};
        if (dw::ParseIpcCopyData(reinterpret_cast<const COPYDATASTRUCT*>(lParam), parsed)) {
            if (ctx->returnAck) {
                ctx->received.push_back(std::move(parsed));
                return dw::kIpcAck;
            }
            return 0;
        }
        return 0;
    }
    if (msg == WM_CLOSE) {
        DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

DWORD WINAPI PeerThreadProc(LPVOID param) {
    auto* ctx = static_cast<IpcPeerContext*>(param);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PeerIpcWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = ctx->className.c_str();
    RegisterClassExW(&wc);

    ctx->hwnd = CreateWindowExW(0, ctx->className.c_str(), L"", 0, 0, 0, 0, 0,
                                HWND_MESSAGE, nullptr, wc.hInstance, ctx);
    SetEvent(ctx->readyEvent);

    if (ctx->hwnd) {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    UnregisterClassW(ctx->className.c_str(), wc.hInstance);
    return 0;
}

void TestBidirectionalIpc() {
    const std::wstring suffix = std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());

    IpcPeerContext daemonPeer{};
    daemonPeer.className = L"DW_M7_DaemonPeer_" + suffix;
    daemonPeer.readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    IpcPeerContext uiPeer{};
    uiPeer.className = L"DW_M7_UiPeer_" + suffix;
    uiPeer.readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    HANDLE daemonThread = CreateThread(nullptr, 0, PeerThreadProc, &daemonPeer, 0, nullptr);
    HANDLE uiThread = CreateThread(nullptr, 0, PeerThreadProc, &uiPeer, 0, nullptr);
    Check(daemonThread != nullptr && uiThread != nullptr, "spawn Daemon & UI IPC peer threads");

    WaitForSingleObject(daemonPeer.readyEvent, 5000);
    WaitForSingleObject(uiPeer.readyEvent, 5000);
    CloseHandle(daemonPeer.readyEvent);
    CloseHandle(uiPeer.readyEvent);
    Check(daemonPeer.hwnd != nullptr && uiPeer.hwnd != nullptr, "both IPC peer windows created");

    // UI -> Daemon commands
    Check(dw::SendIpcToWindow(daemonPeer.hwnd, dw::IpcCmd::SetTheme, L"动态壁纸_Café", 3000, false),
          "UI -> Daemon SetTheme acknowledged");
    Check(dw::SendIpcToWindow(daemonPeer.hwnd, dw::IpcCmd::ReloadConfigAndApply, L"", 3000, false),
          "UI -> Daemon ReloadConfigAndApply acknowledged");
    Check(dw::SendIpcToWindow(daemonPeer.hwnd, dw::IpcCmd::ApplyNow, L"", 3000, false),
          "UI -> Daemon ApplyNow acknowledged");
    Check(dw::SendIpcToWindow(daemonPeer.hwnd, dw::IpcCmd::QuitDaemon, L"", 3000, false),
          "UI -> Daemon QuitDaemon acknowledged");

    // Daemon -> UI commands
    Check(dw::SendIpcToWindow(uiPeer.hwnd, dw::IpcCmd::ShowUi, L"--solid", 3000, true),
          "Daemon -> UI ShowUi acknowledged");
    Check(dw::SendIpcToWindow(uiPeer.hwnd, dw::IpcCmd::DaemonStateSync, L"", 3000, false),
          "Daemon -> UI DaemonStateSync acknowledged");
    Check(dw::SendIpcToWindow(uiPeer.hwnd, dw::IpcCmd::QuitUi, L"", 3000, false),
          "Daemon -> UI QuitUi acknowledged");

    // Non-ACK & malformed payload rejection
    uiPeer.returnAck = false;
    Check(!dw::SendIpcToWindow(uiPeer.hwnd, dw::IpcCmd::ShowUi, L"", 3000, false),
          "non-ACK response returns false");

    COPYDATASTRUCT badCds{};
    badCds.dwData = 0x12340001u;
    Check(SendMessageW(daemonPeer.hwnd, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&badCds)) == 0,
          "invalid WM_COPYDATA tag rejected");

    PostMessageW(daemonPeer.hwnd, WM_CLOSE, 0, 0);
    PostMessageW(uiPeer.hwnd, WM_CLOSE, 0, 0);
    WaitForSingleObject(daemonThread, 5000);
    WaitForSingleObject(uiThread, 5000);
    CloseHandle(daemonThread);
    CloseHandle(uiThread);

    Check(daemonPeer.received.size() == 4 &&
              daemonPeer.received[0].cmd == dw::IpcCmd::SetTheme &&
              daemonPeer.received[0].payload == L"动态壁纸_Café" &&
              daemonPeer.received[1].cmd == dw::IpcCmd::ReloadConfigAndApply &&
              daemonPeer.received[2].cmd == dw::IpcCmd::ApplyNow &&
              daemonPeer.received[3].cmd == dw::IpcCmd::QuitDaemon,
          "Daemon peer received all 4 UI -> Daemon IPC messages intact");
    Check(uiPeer.received.size() == 3 &&
              uiPeer.received[0].cmd == dw::IpcCmd::ShowUi &&
              uiPeer.received[0].payload == L"--solid" &&
              uiPeer.received[1].cmd == dw::IpcCmd::DaemonStateSync &&
              uiPeer.received[2].cmd == dw::IpcCmd::QuitUi,
          "UI peer received all 3 Daemon -> UI IPC messages intact");

    std::puts("PASS: Bidirectional Daemon <-> UI WM_COPYDATA IPC across all 7 commands");
}

// ---------------------------------------------------------------------------
// 4. Task Scheduler COM Registration, PowerToys Parity & Idempotent Cleanup
// ---------------------------------------------------------------------------
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

void SetRunFixture(const std::wstring& name, const std::wstring& val) {
    HKEY key = nullptr;
    Check(RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE,
                          nullptr, &key, nullptr) == ERROR_SUCCESS,
          "open Run key for autostart fixture");
    LSTATUS st = RegSetValueExW(key, name.c_str(), 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(val.c_str()),
                                static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    Check(st == ERROR_SUCCESS, "write Run key fixture");
}

bool HasRunFixture(const std::wstring& name) {
    wchar_t buf[MAX_PATH] = {};
    DWORD sz = sizeof(buf);
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, name.c_str(),
                        RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS;
}

struct AutoStartTestGuard {
    dw::AutoStartOptions opt;
    ~AutoStartTestGuard() {
        dw::DisableAutoStart(opt);
    }
};

void TestAutoStartIdempotencyAndParity() {
    const DWORD pid = GetCurrentProcessId();
    dw::AutoStartOptions opt{};
    opt.taskFolder = L"\\DynamicWallpapers";
    opt.taskName = L"DynamicWallpapers_M7TestTask_" + std::to_wstring(pid);
    opt.regValueName = L"DynamicWallpapers_M7TestRun_" + std::to_wstring(pid);
    opt.legacyRegValueName = L"TimeWall_M7TestRun_" + std::to_wstring(pid);
    opt.allowRegistryFallback = false;
    opt.forceRegistryFallback = false;

    AutoStartTestGuard guard{opt};
    dw::DisableAutoStart(opt);

    SetRunFixture(opt.regValueName, L"\"C:\\Old\\DynamicWallpapers.exe\"");
    SetRunFixture(opt.legacyRegValueName, L"\"C:\\Old\\TimeWall.exe\"");

    const std::wstring exeA = L"C:\\Program Files\\Dynamic Wallpapers\\DynamicWallpapers.exe";
    Check(dw::EnableAutoStart(exeA, L"--autostart", opt) == dw::AutoStartEngine::TaskScheduler,
          "first EnableAutoStart registers Task Scheduler task");
    // Idempotent second call with identical path
    Check(dw::EnableAutoStart(exeA, L"--autostart", opt) == dw::AutoStartEngine::TaskScheduler,
          "idempotent repeated EnableAutoStart succeeds");

    dw::AutoStartStatus st = dw::QueryAutoStartStatus(opt);
    Check(st.enabled && st.engine == dw::AutoStartEngine::TaskScheduler &&
              st.hasBackgroundFlag && st.arguments == L"--autostart" &&
              (st.logonDelay.empty() || st.logonDelay == L"PT0S") &&
              st.executionTimeLimit == L"PT0S" && st.allowOnBatteries &&
              !st.principalUserId.empty() && !st.triggerUserId.empty() &&
              st.allowDemandStart && !st.runOnlyIfIdle && !st.stopOnIdleEnd &&
              !st.disallowStartOnRemoteAppSession && st.priority == 4 &&
              _wcsicmp(st.exePath.c_str(), exeA.c_str()) == 0,
          "Task Scheduler registration matches hardened PowerToys SID / 0s-delay / PT0S / battery parity");
    Check(!HasRunFixture(opt.regValueName) && !HasRunFixture(opt.legacyRegValueName),
          "legacy Run keys cleaned on Task Scheduler registration");

    // Idempotent path update
    const std::wstring exeB = L"D:\\Apps\\DynamicWallpapers.exe";
    Check(dw::EnableAutoStart(exeB, L"--autostart", opt) == dw::AutoStartEngine::TaskScheduler,
          "EnableAutoStart updates existing task path");
    st = dw::QueryAutoStartStatus(opt);
    Check(st.enabled && _wcsicmp(st.exePath.c_str(), exeB.c_str()) == 0,
          "updated exePath reflected in Task Scheduler");

    // Repeated disable must remain idempotent
    Check(dw::DisableAutoStart(opt), "first DisableAutoStart succeeds");
    Check(dw::DisableAutoStart(opt), "repeated DisableAutoStart is idempotent");
    Check(!dw::IsAutoStartEnabled(opt) && dw::GetAutoStartEngine(opt) == dw::AutoStartEngine::None,
          "Task Scheduler entry cleanly removed");

    // Registry fallback path & idempotent cleanup
    dw::AutoStartOptions fbOpt = opt;
    fbOpt.allowRegistryFallback = true;
    fbOpt.forceRegistryFallback = true;
    Check(dw::EnableAutoStart(exeB, L"--autostart", fbOpt) == dw::AutoStartEngine::Registry,
          "Registry fallback registers Run entry");
    Check(HasRunFixture(fbOpt.regValueName), "Registry Run entry created");
    Check(dw::DisableAutoStart(fbOpt) && dw::DisableAutoStart(fbOpt),
          "Registry fallback cleanup is idempotent");
    Check(!HasRunFixture(fbOpt.regValueName), "Registry Run entry cleanly removed");

    std::puts("PASS: Task Scheduler COM registration, PowerToys parity, and idempotent cleanup");
}

// ---------------------------------------------------------------------------
// 5. M5 Settings, Palette/Fonts Sub-pages, ThemeNameValid & TextEditState IME
// ---------------------------------------------------------------------------
void TestM5TextEditAndSettingsSubPages(HINSTANCE hInst) {
    // 5A. TextEditState unit checks (no OS clipboard mutation)
    {
        dw::TextEditState edit{};
        edit.insertText(L"Hello");
        Check(edit.text == L"Hello" && edit.caret == 5 && !edit.hasSel(), "TextEditState insertText");
        Check(edit.handleChar(L'!') && edit.text == L"Hello!" && edit.caret == 6, "TextEditState handleChar");
        Check(!edit.handleChar(L'\n'), "TextEditState ignores control chars");

        Check(edit.handleKeyDown(VK_LEFT, true, false, nullptr), "Shift+Left selects");
        Check(edit.hasSel() && edit.caret == 5 && edit.sel == 6, "selection range [5, 6]");
        edit.insertText(L" 世界");
        Check(edit.text == L"Hello 世界" && edit.caret == 8 && !edit.hasSel(),
              "insertText replaces active selection");

        // IME preedit composition displayed inline at caret
        edit.handleKeyDown(VK_HOME, false, false, nullptr);
        edit.handleKeyDown(VK_RIGHT, false, false, nullptr);
        edit.preedit = L"zhong";
        int caretOut = -1;
        const std::wstring disp = edit.displayText(&caretOut);
        Check(disp == L"Hzhongello 世界" && caretOut == 6,
              "TextEditState displayText embeds IME preedit at caret");
        edit.preedit.clear();

        edit.handleKeyDown('A', false, true, nullptr); // Ctrl+A
        Check(edit.hasSel() && edit.sel == 0 && edit.caret == static_cast<int>(edit.text.size()),
              "Ctrl+A selects entire text");
        Check(edit.handleKeyDown(VK_BACK, false, false, nullptr) && edit.text.empty(),
              "Backspace deletes Ctrl+A selection");

        edit.insertText(L"AB");
        edit.handleKeyDown(VK_HOME, false, false, nullptr);
        Check(edit.handleKeyDown(VK_DELETE, false, false, nullptr) && edit.text == L"B",
              "Delete removes character at caret");
    }

    // 5B. ThemeNameValid contract
    {
        std::wstring err;
        Check(!ThemeNameValid(L"", err) && !err.empty(), "ThemeNameValid rejects empty name");
        Check(!ThemeNameValid(L".", err) && !ThemeNameValid(L"..", err), "ThemeNameValid rejects . and ..");
        Check(!ThemeNameValid(std::wstring(61, L'A'), err), "ThemeNameValid rejects > 60 chars");
        for (wchar_t bad : std::wstring(L"\\/:*?\"<>|\n")) {
            std::wstring s = std::wstring(L"Bad") + bad + L"Name";
            Check(!ThemeNameValid(s, err), "ThemeNameValid rejects reserved/control character");
        }
        Check(ThemeNameValid(L"高山雪景 2026", err), "ThemeNameValid accepts valid Chinese/ASCII name");
    }

    // 5C. Material You dark surface neutrality across all 7 presets
    {
        const auto& presets = dw::accentPresets();
        Check(presets.size() == dw::kAccentPresetCount, "7 Material You accent presets defined");
        for (size_t i = 0; i < presets.size(); ++i) {
            const dw::MaterialPalette pal = dw::buildMaterialPalette(presets[i].seed, true);
            auto isNeutral = [](COLORREF c) {
                return GetRValue(c) == GetGValue(c) && GetGValue(c) == GetBValue(c);
            };
            Check(isNeutral(pal.surface) && isNeutral(pal.surfaceContainerLowest) &&
                      isNeutral(pal.surfaceContainerLow) && isNeutral(pal.surfaceContainer) &&
                      isNeutral(pal.surfaceContainerHigh) && isNeutral(pal.surfaceContainerHighest),
                  "dark MaterialPalette surfaces remain achromatic R==G==B across all presets");
        }
    }

    // 5D. Live UiApp Settings -> Palette -> Fonts -> Root -> QuitUi smoke
    {
        ConfigBackupGuard cfgGuard;

        dw::UiLaunchOptions opts{};
        opts.showOnStart = true;
        opts.forceSolidBackdrop = true;
        dw::UiApp app(hInst, opts);
        Check(app.createWindowOnly(SW_SHOWNORMAL), "UiApp created for M5 settings regression");

        HWND hwnd = app.hwnd();
        Check(hwnd != nullptr && IsWindow(hwnd) != FALSE, "UiApp HWND valid");

        app.switchPage(dw::UiPage::Settings);
        Check(app.activePage() == dw::UiPage::Settings &&
                  app.settingsSubPage() == dw::SettingsSubPage::Root,
              "switched to Settings Root");
        InvalidateRect(hwnd, nullptr, FALSE);
        UpdateWindow(hwnd);
        PumpMessages(10);

        app.openSettingsSubPageForTest(dw::SettingsSubPage::Palette);
        Check(app.settingsSubPage() == dw::SettingsSubPage::Palette, "opened Palette sub-page");
        for (int idx = 0; idx < static_cast<int>(dw::kAccentPresetCount); ++idx) {
            app.setAccentIndexForTest(idx);
            const auto& pal = app.palette();
            if (pal.dark) {
                Check(GetRValue(pal.surface) == GetGValue(pal.surface) &&
                          GetGValue(pal.surface) == GetBValue(pal.surface),
                      "live UiApp dark surface neutral across preset switch");
            }
            Check(pal.primary != 0 || idx == 0, "live UiApp primary accent valid");
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        UpdateWindow(hwnd);
        PumpMessages(10);

        app.openSettingsSubPageForTest(dw::SettingsSubPage::Fonts);
        Check(app.settingsSubPage() == dw::SettingsSubPage::Fonts, "opened Fonts sub-page");
        InvalidateRect(hwnd, nullptr, FALSE);
        UpdateWindow(hwnd);
        PumpMessages(10);

        app.openSettingsSubPageForTest(dw::SettingsSubPage::Root);
        Check(app.settingsSubPage() == dw::SettingsSubPage::Root, "returned to Settings Root");
        InvalidateRect(hwnd, nullptr, FALSE);
        UpdateWindow(hwnd);
        PumpMessages(10);

        Check(dw::SendIpcToWindow(hwnd, dw::IpcCmd::QuitUi, L"", 2000, false),
              "QuitUi IPC accepted by M5 UiApp");
        PumpMessages(25);
        Check(IsWindow(hwnd) == FALSE, "UiApp window destroyed after QuitUi");
    }

    std::puts("PASS: M5 TextEditState IME, ThemeNameValid, 7-preset palette neutrality, and Settings sub-pages");
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        std::fprintf(stderr, "CoInitializeEx failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return 1;
    }

    try {
        TempDirGuard root;
        TestFastIniEdgeCases(root.path);
        TestResolveFastThemePairConsistency(root.path);
        TestBidirectionalIpc();
        TestAutoStartIdempotencyAndParity();
        TestM5TextEditAndSettingsSubPages(GetModuleHandleW(nullptr));
        CoUninitialize();
        std::printf("ALL M7 IPC & AUTOSTART TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    } catch (...) {
        CoUninitialize();
        return 1;
    }
}
