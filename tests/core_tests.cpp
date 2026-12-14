// ============================================================================
// core_tests.cpp - Isolated unit tests for M1 (dw_core + IPC protocol).
// All file and window tests run in temporary paths under %TEMP% and clean up.
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "core.h"
#include "ipc.h"

namespace {

int g_checks = 0;

void Check(bool cond, const char* name) {
    ++g_checks;
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        std::exit(1);
    }
}

std::wstring CreateTempRoot() {
    wchar_t tempBase[MAX_PATH] = {};
    DWORD len = GetTempPathW(MAX_PATH, tempBase);
    Check(len > 0 && len < MAX_PATH, "GetTempPathW");
    std::wstring dir = std::wstring(tempBase) + L"dw_m1_test_" +
                       std::to_wstring(GetCurrentProcessId()) + L"_" +
                       std::to_wstring(GetTickCount64());
    Check(CreateDirectoryW(dir.c_str(), nullptr) != FALSE, "create temp root");
    return dir;
}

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
    explicit TempDirGuard(std::wstring p) : path(std::move(p)) {}
    ~TempDirGuard() {
        if (!path.empty()) RemoveTree(path);
    }
};

std::vector<unsigned char> ReadRawBytes(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(h != INVALID_HANDLE_VALUE, "open file for raw read");
    DWORD sz = GetFileSize(h, nullptr);
    std::vector<unsigned char> out(sz);
    DWORD read = 0;
    if (sz > 0) Check(ReadFile(h, out.data(), sz, &read, nullptr) && read == sz, "read raw bytes");
    CloseHandle(h);
    return out;
}

void WriteRawBytes(const std::wstring& path, const void* data, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(h != INVALID_HANDLE_VALUE, "open file for raw write");
    DWORD written = 0;
    if (size > 0) {
        Check(WriteFile(h, data, static_cast<DWORD>(size), &written, nullptr) &&
              written == static_cast<DWORD>(size), "write raw bytes");
    }
    CloseHandle(h);
}

void WriteTextFile(const std::wstring& path, const std::string& content) {
    WriteRawBytes(path, content.data(), content.size());
}

void TouchDummyImage(const std::wstring& path) {
    const char dummy[] = "IMG";
    WriteRawBytes(path, dummy, sizeof(dummy));
}

void TestIniRoundTripAndCompat(const std::wstring& root) {
    const std::wstring iniPath = JoinPath(root, L"sub\\config.ini");

    Config in;
    in.theme = L"动态沙漠壁纸";
    in.noTheme = false;
    in.dayStart = 420;
    in.nightStart = 1140;
    in.autoSwitch = false;
    in.switchMode = 1;
    in.startOnBoot = true;
    in.minimizeToTray = false;
    in.wallpaperStyle = 2;
    in.appearance = 2;
    in.language = AppLanguage::Chinese;
    in.chineseFont = L"微软雅黑 2";
    in.englishFont = L"Segoe UI Variable";
    in.accentIndex = 4;
    in.railPosition = 1;
    in.cachedThemeName = L"动态沙漠壁纸";
    in.cachedDayImage = JoinPath(root, L"themes\\动态沙漠壁纸\\day.jpg");
    in.cachedNightImage = JoinPath(root, L"themes\\动态沙漠壁纸\\night.jpg");
    in.bootTrace = true;
    in.zeroResident = true;

    Check(SaveConfigToFile(in, iniPath), "SaveConfigToFile succeeds and creates parent dir");

    const auto raw = ReadRawBytes(iniPath);
    Check(raw.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE, "SaveConfigToFile writes UTF-16 LE BOM");

    // Verify Win32 GetPrivateProfileStringW reads our UTF-16 LE INI cleanly.
    wchar_t winTheme[256] = {};
    GetPrivateProfileStringW(L"Dynamic Wallpapers", L"Theme", L"", winTheme, 256, iniPath.c_str());
    Check(std::wstring(winTheme) == in.theme, "GetPrivateProfileStringW reads Unicode theme");
    Check(GetPrivateProfileIntW(L"Dynamic Wallpapers", L"AccentIndex", -1, iniPath.c_str()) == 4,
          "GetPrivateProfileIntW reads AccentIndex");
    Check(GetPrivateProfileIntW(L"Dynamic Wallpapers", L"RailPosition", -1, iniPath.c_str()) == 1,
          "GetPrivateProfileIntW reads RailPosition");

    const Config out = LoadConfigFromFile(iniPath);
    Check(out.theme == in.theme, "roundtrip theme");
    Check(out.noTheme == in.noTheme, "roundtrip noTheme");
    Check(out.dayStart == in.dayStart, "roundtrip dayStart");
    Check(out.nightStart == in.nightStart, "roundtrip nightStart");
    Check(out.autoSwitch == in.autoSwitch, "roundtrip autoSwitch");
    Check(out.switchMode == in.switchMode, "roundtrip switchMode");
    Check(out.startOnBoot == in.startOnBoot, "roundtrip startOnBoot");
    Check(out.minimizeToTray == in.minimizeToTray, "roundtrip minimizeToTray");
    Check(out.wallpaperStyle == in.wallpaperStyle, "roundtrip wallpaperStyle");
    Check(out.appearance == in.appearance, "roundtrip appearance");
    Check(out.language == in.language, "roundtrip language");
    Check(out.chineseFont == in.chineseFont, "roundtrip chineseFont");
    Check(out.englishFont == in.englishFont, "roundtrip englishFont");
    Check(out.accentIndex == in.accentIndex, "roundtrip accentIndex");
    Check(out.railPosition == in.railPosition, "roundtrip railPosition");
    Check(out.cachedThemeName == in.cachedThemeName, "roundtrip cachedThemeName");
    Check(out.cachedDayImage == in.cachedDayImage, "roundtrip cachedDayImage");
    Check(out.cachedNightImage == in.cachedNightImage, "roundtrip cachedNightImage");
    Check(out.bootTrace == in.bootTrace, "roundtrip bootTrace");
    Check(out.zeroResident == in.zeroResident, "roundtrip zeroResident");

    std::puts("PASS: INI UTF-16 LE roundtrip and Win32 API compatibility");
}

void TestIniEncodingsAndMigration(const std::wstring& root) {
    // 1. Missing file returns valid defaults.
    Config def = LoadConfigFromFile(JoinPath(root, L"missing.ini"));
    Check(def.theme.empty() && def.dayStart == 360 && def.nightStart == 1080 &&
          def.wallpaperStyle == 4 && def.accentIndex == 0 && def.railPosition == 2 &&
          !def.bootTrace,
          "missing INI returns defaults");

    // 2. UTF-8 BOM + comments + quotes + whitespace + clamping.
    {
        const std::wstring p = JoinPath(root, L"utf8_bom.ini");
        const std::wstring text =
            L"; comment line\r\n"
            L"  [Dynamic Wallpapers]  \r\n"
            L"  Theme = \"高山雪景\" \r\n"
            L"DayStart = -50\r\n"
            L"NightStart = 5000\r\n"
            L"SwitchMode = 99\r\n"
            L"WallpaperStyle = 8\r\n"
            L"Appearance = -1\r\n"
            L"AccentIndex = 9\r\n"
            L"RailPosition = -2\r\n"
            L"Language = 'en-US'\r\n";
        int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                    nullptr, 0, nullptr, nullptr);
        std::vector<unsigned char> bytes(3 + static_cast<size_t>(n));
        bytes[0] = 0xEF; bytes[1] = 0xBB; bytes[2] = 0xBF;
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                            reinterpret_cast<char*>(bytes.data() + 3), n, nullptr, nullptr);
        WriteRawBytes(p, bytes.data(), bytes.size());

        Config c = LoadConfigFromFile(p);
        Check(c.theme == L"高山雪景", "UTF-8 BOM + quoted value");
        Check(c.dayStart == 0 && c.nightStart == 1439, "clamped dayStart and nightStart");
        Check(c.switchMode == 0 && c.wallpaperStyle == 4 && c.appearance == 0 &&
              c.accentIndex == 0 && c.railPosition == 2, "out-of-range enums reset to defaults");
        Check(c.language == AppLanguage::English, "single-quoted value stripped");
    }

    // 3. UTF-8 without BOM + LF line endings + equal day/night deduplication.
    {
        const std::wstring p = JoinPath(root, L"utf8_nobom.ini");
        const std::wstring text =
            L"[Dynamic Wallpapers]\n"
            L"Theme=极光之夜\n"
            L"DayStart=300\n"
            L"NightStart=300\n"
            L"AccentIndex=6\n"
            L"RailPosition=0\n";
        int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                    nullptr, 0, nullptr, nullptr);
        std::string utf8(static_cast<size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                            utf8.data(), n, nullptr, nullptr);
        WriteRawBytes(p, utf8.data(), utf8.size());

        Config c = LoadConfigFromFile(p);
        Check(c.theme == L"极光之夜" && c.dayStart == 300 && c.nightStart == 1020 &&
              c.accentIndex == 6 && c.railPosition == 0, "UTF-8 without BOM and distinct day/night");
    }

    // 4. UTF-16 BE BOM.
    {
        const std::wstring p = JoinPath(root, L"utf16_be.ini");
        const std::wstring text = L"[Dynamic Wallpapers]\r\nTheme=月夜星河\r\nAccentIndex=3\r\n";
        std::vector<unsigned char> bytes;
        bytes.reserve(2 + text.size() * 2);
        bytes.push_back(0xFE);
        bytes.push_back(0xFF);
        for (wchar_t ch : text) {
            bytes.push_back(static_cast<unsigned char>((static_cast<unsigned int>(ch) >> 8) & 0xFF));
            bytes.push_back(static_cast<unsigned char>(static_cast<unsigned int>(ch) & 0xFF));
        }
        WriteRawBytes(p, bytes.data(), bytes.size());

        Config c = LoadConfigFromFile(p);
        Check(c.theme == L"月夜星河" && c.accentIndex == 3, "UTF-16 BE BOM decode");
    }

    // 5. ANSI (CP_ACP) fallback when bytes are not valid UTF-8.
    {
        const std::wstring p = JoinPath(root, L"ansi.ini");
        const wchar_t* candidates[] = {L"经典主题", L"Café", L"AnsiTheme"};
        std::wstring chosen;
        std::string acpBytes;
        for (const wchar_t* cand : candidates) {
            BOOL usedDefault = FALSE;
            int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, cand, -1,
                                        nullptr, 0, nullptr, &usedDefault);
            if (n > 1 && !usedDefault) {
                std::string buf(static_cast<size_t>(n - 1), '\0');
                WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, cand, -1,
                                    buf.data(), n, nullptr, nullptr);
                // Ensure it is not accidentally valid UTF-8 if it contains non-ASCII.
                if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, buf.data(),
                                        static_cast<int>(buf.size()), nullptr, 0) == 0 ||
                    std::wstring(cand) == L"AnsiTheme") {
                    chosen = cand;
                    acpBytes = std::move(buf);
                    break;
                }
            }
        }
        Check(!chosen.empty(), "pick CP_ACP test string");
        const std::string body = "[Dynamic Wallpapers]\r\nTheme=" + acpBytes + "\r\nWallpaperStyle=1\r\n";
        WriteRawBytes(p, body.data(), body.size());
        Config c = LoadConfigFromFile(p);
        Check(c.theme == chosen && c.wallpaperStyle == 1, "ANSI CP_ACP fallback decode");
    }

    // 6. Legacy [TimeWall] migration & removal on save.
    {
        const std::wstring p = JoinPath(root, L"legacy_migrate.ini");
        const std::string body =
            "[Dynamic Wallpapers]\r\n"
            "AccentIndex=2\r\n"
            "[TimeWall]\r\n"
            "Theme=LegacyDesert\r\n"
            "AccentIndex=5\r\n"
            "DayStart=400\r\n"
            "AutoSwitch=0\r\n";
        WriteRawBytes(p, body.data(), body.size());

        Config c = LoadConfigFromFile(p);
        Check(c.theme == L"LegacyDesert", "[TimeWall] fallback fills missing Theme");
        Check(c.accentIndex == 2, "[Dynamic Wallpapers] takes priority over [TimeWall]");
        Check(c.dayStart == 400 && !c.autoSwitch, "[TimeWall] legacy settings loaded");

        Check(SaveConfigToFile(c, p), "save migrated config");
        const auto raw = ReadRawBytes(p);
        std::wstring saved(reinterpret_cast<const wchar_t*>(raw.data() + 2), (raw.size() - 2) / 2);
        Check(saved.find(L"[TimeWall]") == std::wstring::npos, "SaveConfigToFile removes [TimeWall]");
        Config reloaded = LoadConfigFromFile(p);
        Check(reloaded.theme == L"LegacyDesert" && reloaded.accentIndex == 2 &&
              reloaded.dayStart == 400 && !reloaded.autoSwitch,
              "migrated settings persist after [TimeWall] removal");
    }

    std::puts("PASS: INI encodings (UTF-16 LE/BE, UTF-8, ANSI) and [TimeWall] migration");
}

void TestResolveFastThemePair(const std::wstring& root) {
    const std::wstring root0 = JoinPath(root, L"roots0");
    const std::wstring root1 = JoinPath(root, L"roots1");
    CreateDirectoryW(root0.c_str(), nullptr);
    CreateDirectoryW(root1.c_str(), nullptr);

    // Theme A in root1 with folder name == display name ("Desert").
    const std::wstring desertDir = JoinPath(root1, L"Desert");
    CreateDirectoryW(desertDir.c_str(), nullptr);
    const std::wstring desertDay = JoinPath(desertDir, L"Desert_1.jpg");
    const std::wstring desertNight = JoinPath(desertDir, L"Desert_2.jpg");
    TouchDummyImage(desertDay);
    TouchDummyImage(desertNight);

    // Theme B in root0 with folder name != displayName ("folder_b" -> "Mountain Peak").
    const std::wstring bDir = JoinPath(root0, L"folder_b");
    CreateDirectoryW(bDir.c_str(), nullptr);
    const std::wstring bDay = JoinPath(bDir, L"pic_1.png");
    const std::wstring bNight = JoinPath(bDir, L"pic_2.png");
    TouchDummyImage(bDay);
    TouchDummyImage(bNight);
    WriteTextFile(JoinPath(bDir, L"theme.json"),
                  "{\n"
                  "  \"displayName\": \"Mountain Peak\",\n"
                  "  \"imageFilename\": \"pic_*.png\",\n"
                  "  \"dayImageList\": [1],\n"
                  "  \"nightImageList\": [2]\n"
                  "}\n");

    // Duplicate displayName "Desert" in root0 (priority over root1).
    const std::wstring desert0Dir = JoinPath(root0, L"Desert");
    CreateDirectoryW(desert0Dir.c_str(), nullptr);
    const std::wstring desert0Day = JoinPath(desert0Dir, L"Desert_1.jpg");
    const std::wstring desert0Night = JoinPath(desert0Dir, L"Desert_2.jpg");
    TouchDummyImage(desert0Day);
    TouchDummyImage(desert0Night);

    std::vector<std::wstring> roots = {root0, root1};
    std::wstring dayImg, nightImg;

    // 1. Hot cache hit works even with empty roots (0 directory scans).
    Config cfg;
    cfg.theme = L"CachedTheme";
    cfg.cachedThemeName = L"CachedTheme";
    cfg.cachedDayImage = desertDay;
    cfg.cachedNightImage = desertNight;
    Check(ResolveFastThemePair(cfg, {}, dayImg, nightImg) &&
          dayImg == desertDay && nightImg == desertNight,
          "hot cache resolves with zero directory scans");

    // 2. Cache mismatch invalidates cache and falls back to roots.
    cfg.theme = L"Desert";
    Check(ResolveFastThemePair(cfg, roots, dayImg, nightImg) &&
          dayImg == desert0Day && nightImg == desert0Night,
          "theme name mismatch bypasses stale cache and respects root priority");

    // 3. Missing cached file invalidates cache.
    cfg.theme = L"Desert";
    cfg.cachedThemeName = L"Desert";
    cfg.cachedDayImage = JoinPath(root, L"does_not_exist.jpg");
    cfg.cachedNightImage = desertNight;
    Check(ResolveFastThemePair(cfg, roots, dayImg, nightImg) &&
          dayImg == desert0Day && nightImg == desert0Night,
          "missing cached file falls back to folder probe");

    // 4. DisplayName != folderName resolves via fallback scan.
    cfg.theme = L"Mountain Peak";
    ClearThemeCache(cfg);
    Check(ResolveFastThemePair(cfg, roots, dayImg, nightImg) &&
          dayImg == bDay && nightImg == bNight,
          "displayName differing from folder name resolves via fallback scan");

    // 5. UpdateThemeCache + noTheme rejection.
    ThemeInfo info;
    info.name = L"Mountain Peak";
    info.dayImage = bDay;
    info.nightImage = bNight;
    UpdateThemeCache(cfg, info);
    Check(cfg.cachedThemeName == L"Mountain Peak" && cfg.cachedDayImage == bDay &&
          cfg.cachedNightImage == bNight, "UpdateThemeCache populates fields");

    cfg.noTheme = true;
    Check(!ResolveFastThemePair(cfg, roots, dayImg, nightImg) && dayImg.empty() && nightImg.empty(),
          "noTheme=true rejects resolution");

    cfg.noTheme = false;
    cfg.theme = L"NonExistentTheme";
    Check(!ResolveFastThemePair(cfg, roots, dayImg, nightImg), "missing theme returns false");

    std::puts("PASS: ResolveFastThemePair cache hit, invalidation, priority, and fallback");
}

struct ReceiverContext {
    std::wstring className;
    HANDLE readyEvent = nullptr;
    HWND hwnd = nullptr;
    bool returnAck = true;
    std::vector<dw::IpcMessage> received;
};

LRESULT CALLBACK TestIpcWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* ctx = reinterpret_cast<ReceiverContext*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_COPYDATA && ctx) {
        dw::IpcMessage parsed;
        if (dw::ParseIpcCopyData(reinterpret_cast<const COPYDATASTRUCT*>(lParam), parsed)) {
            ctx->received.push_back(std::move(parsed));
            return ctx->returnAck ? dw::kIpcAck : 0;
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

DWORD WINAPI ReceiverThreadProc(LPVOID param) {
    auto* ctx = static_cast<ReceiverContext*>(param);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = TestIpcWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = ctx->className.c_str();
    RegisterClassExW(&wc);

    ctx->hwnd = CreateWindowExW(0, ctx->className.c_str(), L"", 0, 0, 0, 0, 0,
                                HWND_MESSAGE, nullptr, wc.hInstance, ctx);
    SetEvent(ctx->readyEvent);

    if (ctx->hwnd) {
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    UnregisterClassW(ctx->className.c_str(), wc.hInstance);
    return 0;
}

void TestIpcProtocol() {
    using namespace dw;

    // 1. Tag pack/unpack for all commands + rejection of invalid tags.
    const IpcCmd allCmds[] = {
        IpcCmd::ShowUi, IpcCmd::SetTheme, IpcCmd::ReloadConfigAndApply,
        IpcCmd::ApplyNow, IpcCmd::DaemonStateSync, IpcCmd::QuitDaemon, IpcCmd::QuitUi
    };
    for (IpcCmd cmd : allCmds) {
        IpcCmd decoded = IpcCmd::ShowUi;
        Check(UnpackIpcCopyDataTag(PackIpcCopyDataTag(cmd), decoded) && decoded == cmd,
              "tag pack/unpack roundtrip");
    }
    IpcCmd untouched = IpcCmd::QuitDaemon;
    Check(!UnpackIpcCopyDataTag(0, untouched) && untouched == IpcCmd::QuitDaemon, "reject 0 tag");
    Check(!UnpackIpcCopyDataTag(0x12340001u, untouched) && untouched == IpcCmd::QuitDaemon, "reject bad magic");
    Check(!UnpackIpcCopyDataTag(kIpcMagicPrefix | 99u, untouched) && untouched == IpcCmd::QuitDaemon,
          "reject unknown cmd");
#ifdef _WIN64
    Check(!UnpackIpcCopyDataTag(static_cast<ULONG_PTR>(0x100000000ULL) | PackIpcCopyDataTag(IpcCmd::ShowUi),
                                untouched),
          "reject high 32-bit garbage on Win64");
#endif

    // 2. Payload encode/decode + malformed rejection.
    const std::wstring samples[] = {
        L"",
        L"Desert",
        L"动态沙漠壁纸_\U00020000_Preview"
    };
    for (const auto& s : samples) {
        auto bytes = EncodeIpcPayload(s);
        std::wstring decoded = L"sentinel";
        Check(DecodeIpcPayload(bytes.data(), bytes.size(), decoded) && decoded == s,
              "payload encode/decode roundtrip");
    }

    std::wstring keep = L"untouched";
    Check(!DecodeIpcPayload(nullptr, 8, keep) && keep == L"untouched", "reject nullptr payload");
    auto badBytes = EncodeIpcPayload(L"abc");
    badBytes[0] ^= 0xFF; // corrupt version
    Check(!DecodeIpcPayload(badBytes.data(), badBytes.size(), keep) && keep == L"untouched",
          "reject bad protocol version");
    badBytes = EncodeIpcPayload(L"abc");
    badBytes.push_back(0); // trailing byte
    Check(!DecodeIpcPayload(badBytes.data(), badBytes.size(), keep) && keep == L"untouched",
          "reject trailing bytes");
    badBytes = EncodeIpcPayload(L"abc");
    badBytes.pop_back(); // truncated
    Check(!DecodeIpcPayload(badBytes.data(), badBytes.size(), keep) && keep == L"untouched",
          "reject truncated payload");

    // 3. ProcessMutex exclusivity and release.
    const std::wstring mtxName = L"Local\\DW_M1_TestMutex_" + std::to_wstring(GetCurrentProcessId()) +
                                 L"_" + std::to_wstring(GetTickCount64());
    ProcessMutex m1, m2;
    Check(m1.Acquire(mtxName.c_str()) && m1.IsOwned(), "first mutex acquire succeeds");
    Check(!m2.Acquire(mtxName.c_str()) && !m2.IsOwned(), "duplicate mutex acquire fails");
    m1.Release();
    Check(!m1.IsOwned() && m2.Acquire(mtxName.c_str()) && m2.IsOwned(),
          "mutex can be re-acquired after release");
    m2.Release();

    // 4. Live WM_COPYDATA roundtrip against an HWND_MESSAGE receiver thread.
    ReceiverContext ctx;
    ctx.className = L"DW_M1_TestIpcWnd_" + std::to_wstring(GetCurrentProcessId()) +
                    L"_" + std::to_wstring(GetTickCount64());
    ctx.readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Check(ctx.readyEvent != nullptr, "create ready event");

    HANDLE thread = CreateThread(nullptr, 0, ReceiverThreadProc, &ctx, 0, nullptr);
    Check(thread != nullptr, "start receiver thread");
    WaitForSingleObject(ctx.readyEvent, 5000);
    CloseHandle(ctx.readyEvent);
    Check(ctx.hwnd != nullptr, "message-only window created");

    Check(FindIpcWindow(ctx.className.c_str(), false) == ctx.hwnd,
          "FindIpcWindow locates HWND_MESSAGE window");
    Check(FindIpcWindow(ctx.className.c_str(), true) == nullptr,
          "FindIpcWindow skips current process when excludeSelfProcess=true");

    Check(SendIpcToWindow(ctx.hwnd, IpcCmd::SetTheme, L"动态测试主题", 3000, false),
          "SendIpcToWindow receives kIpcAck");
    Check(SendIpcToWindow(ctx.hwnd, IpcCmd::ReloadConfigAndApply, {}, 3000, false),
          "SendIpcToWindow with empty payload succeeds");

    ctx.returnAck = false;
    Check(!SendIpcToWindow(ctx.hwnd, IpcCmd::ApplyNow, {}, 3000, false),
          "SendIpcToWindow returns false when receiver does not return kIpcAck");

    PostMessageW(ctx.hwnd, WM_CLOSE, 0, 0);
    WaitForSingleObject(thread, 5000);
    CloseHandle(thread);

    Check(ctx.received.size() == 3, "receiver captured 3 valid IPC messages");
    Check(ctx.received[0].cmd == IpcCmd::SetTheme && ctx.received[0].payload == L"动态测试主题",
          "received SetTheme payload");
    Check(ctx.received[1].cmd == IpcCmd::ReloadConfigAndApply && ctx.received[1].payload.empty(),
          "received ReloadConfigAndApply");
    Check(ctx.received[2].cmd == IpcCmd::ApplyNow && ctx.received[2].payload.empty(),
          "received ApplyNow");

    std::puts("PASS: IPC tags, binary payload codec, ProcessMutex, and live HWND_MESSAGE WM_COPYDATA");
}

void TestPortableModeAndDeploymentAdvice(const std::wstring& root) {
    // 1. portable.mode with empty contents -> exeDir itself.
    const std::wstring pDir1 = JoinPath(root, L"portable_flat");
    CreateDirectoryW(pDir1.c_str(), nullptr);
    WriteTextFile(JoinPath(pDir1, L"portable.mode"), "");
    SetEnvironmentVariableW(L"DW_PORTABLE_DIR", nullptr);
    Check(_wcsicmp(ResolvePortableDataDirForExeDir(pDir1).c_str(), pDir1.c_str()) == 0,
          "empty portable.mode resolves to exeDir");

    // 2. portable.mode with relative ".." (single-file bundle layout: data/bin/portable.mode).
    const std::wstring pData = JoinPath(root, L"portable_bundle");
    const std::wstring pBin = JoinPath(pData, L"bin");
    CreateDirectoryW(pData.c_str(), nullptr);
    CreateDirectoryW(pBin.c_str(), nullptr);
    WriteTextFile(JoinPath(pBin, L"portable.mode"), "..\r\n");
    Check(_wcsicmp(ResolvePortableDataDirForExeDir(pBin).c_str(), pData.c_str()) == 0,
          "relative '..' portable.mode resolves to parent data dir");

    // 3. DW_PORTABLE_DIR overrides AppDataDir/ConfigPath/ThemeDirs/UserThemeDir with zero AppData access.
    const std::wstring envDir = JoinPath(root, L"portable_env");
    SetEnvironmentVariableW(L"DW_PORTABLE_DIR", envDir.c_str());
    Check(IsPortableMode(), "DW_PORTABLE_DIR activates portable mode");
    Check(_wcsicmp(AppDataDir().c_str(), envDir.c_str()) == 0, "AppDataDir redirects to portable dir");
    Check(_wcsicmp(ConfigPath().c_str(), JoinPath(envDir, L"config.ini").c_str()) == 0,
          "ConfigPath redirects to portable config.ini");
    Check(_wcsicmp(UserThemeDir().c_str(), JoinPath(envDir, L"themes").c_str()) == 0,
          "UserThemeDir redirects to portable themes dir");
    const auto dirs = ThemeDirs();
    Check(!dirs.empty() && _wcsicmp(dirs[0].c_str(), JoinPath(envDir, L"themes").c_str()) == 0,
          "ThemeDirs prioritizes portable themes and excludes AppData");
    SetEnvironmentVariableW(L"DW_PORTABLE_DIR", nullptr);

    // 4. P3 deployment path evaluation (system SSD pure ASCII vs non-system/Chinese).
    wchar_t sysDrive[16] = L"C:";
    if (GetEnvironmentVariableW(L"SystemDrive", sysDrive, 16) < 2) wcscpy_s(sysDrive, L"C:");
    const std::wstring goodPath = std::wstring(sysDrive) + L"\\Users\\Test\\AppData\\Local\\Programs\\Dynamic Wallpapers";
    const DeploymentPathAdvice goodAdv = EvaluateDeploymentPath(goodPath);
    Check(goodAdv.onSystemDrive && goodAdv.pureAscii && goodAdv.recommended,
          "system drive ASCII path marked recommended");

    const std::wstring cnPath = std::wstring(sysDrive) + L"\\项目\\DynamicWallpapers";
    const DeploymentPathAdvice cnAdv = EvaluateDeploymentPath(cnPath);
    Check(cnAdv.onSystemDrive && !cnAdv.pureAscii && !cnAdv.recommended,
          "non-ASCII path flagged as not recommended");

    const wchar_t altLetter = (sysDrive[0] == L'C' || sysDrive[0] == L'c') ? L'E' : L'C';
    const std::wstring altPath = std::wstring(1, altLetter) + L":\\Tools\\DynamicWallpapers";
    const DeploymentPathAdvice altAdv = EvaluateDeploymentPath(altPath);
    Check(!altAdv.onSystemDrive && altAdv.pureAscii && !altAdv.recommended,
          "non-system drive flagged as not recommended");

    std::puts("PASS: True portable mode resolution and P3 deployment path evaluation");
}

} // namespace

int main() {
    TempDirGuard root(CreateTempRoot());
    TestIniRoundTripAndCompat(root.path);
    TestIniEncodingsAndMigration(root.path);
    TestResolveFastThemePair(root.path);
    TestIpcProtocol();
    TestPortableModeAndDeploymentAdvice(root.path);
    std::printf("ALL M1 CORE TESTS PASSED (%d checks)\n", g_checks);
    return 0;
}
