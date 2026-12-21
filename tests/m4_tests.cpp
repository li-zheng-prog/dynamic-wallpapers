// ============================================================================
// m4_tests.cpp - Automated verification & frame-latency benchmark for M4:
//   1. Window class & style invariants (no CS_HREDRAW|VREDRAW, no NOREDIRECTIONBITMAP, min track size)
//   2. WM_NCCALCSIZE & WM_NCHITTEST (HTMAXBUTTON, HTCAPTION, HTTOP)
//   3. WM_ENTERSIZEMOVE / WM_EXITSIZEMOVE state transitions
//   4. 60-step live resize + 10x maximize/restore WM_PAINT P50/P95 latency benchmark
//   5. Dual-slot ThumbLoader (slot 0 day / slot 1 night), zero-copy ThumbImage, generation cancel
//   6. Floating Rail (Left/Right/Bottom), expand/collapse, Themes <-> Settings page switch
//   7. Floating Snackbar showToast / hideToast
//   8. WM_COPYDATA IPC (ShowUi, DaemonStateSync, QuitUi)
//   9. Real DynamicWallpapersUI.exe --solid launch & graceful QuitUi smoke test
// ============================================================================
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core.h"
#include "ipc.h"
#include "thumbs.h"
#include "ui_app.h"
#include "ui_internal.h"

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

void PumpMessages(int maxLoops = 20) {
    MSG msg{};
    for (int i = 0; i < maxLoops && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

// Preserve user's real config.ini if present so tests leave zero side effects.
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
                DWORD read = 0;
                ReadFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
                bytes.resize(read);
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
            if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Dynamic Wallpapers", 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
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

std::wstring MakeTempBmp(const wchar_t* name, int w, int h, BYTE r, BYTE g, BYTE b) {
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring path = std::wstring(tmp) + name;

    const int rowBytes = ((w * 3 + 3) / 4) * 4;
    const int pixelBytes = rowBytes * h;
    BITMAPFILEHEADER bfh{};
    bfh.bfType = 0x4D42;
    bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize = static_cast<DWORD>(bfh.bfOffBits + pixelBytes);

    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = w;
    bih.biHeight = h;
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    bih.biCompression = BI_RGB;

    std::vector<BYTE> buf(static_cast<size_t>(pixelBytes), 0);
    for (int y = 0; y < h; ++y) {
        BYTE* row = buf.data() + static_cast<size_t>(y) * static_cast<size_t>(rowBytes);
        for (int x = 0; x < w; ++x) {
            row[x * 3 + 0] = b;
            row[x * 3 + 1] = g;
            row[x * 3 + 2] = r;
        }
    }

    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD w1 = 0, w2 = 0, w3 = 0;
        WriteFile(f, &bfh, sizeof(bfh), &w1, nullptr);
        WriteFile(f, &bih, sizeof(bih), &w2, nullptr);
        WriteFile(f, buf.data(), static_cast<DWORD>(buf.size()), &w3, nullptr);
        CloseHandle(f);
    }
    return path;
}

void TestUiShellAndBench(HINSTANCE hInst) {
    dw::UiLaunchOptions opts{};
    opts.showOnStart = true;
    opts.frameBench = true;

    dw::UiApp app(hInst, opts);
    Check(app.createWindowOnly(SW_SHOWNORMAL), "UiApp::createWindowOnly succeeds");

    HWND hwnd = app.hwnd();
    Check(hwnd != nullptr && IsWindow(hwnd) != FALSE, "Main HWND is valid");

    // 1. Class & style invariants
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    Check(GetClassInfoExW(hInst, dw::kUiWindowClass, &wc) != FALSE, "GetClassInfoExW succeeds");
    Check((wc.style & (CS_HREDRAW | CS_VREDRAW)) == 0, "Window class omits CS_HREDRAW | CS_VREDRAW");
    Check((GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) == 0,
          "Main window omits WS_EX_NOREDIRECTIONBITMAP");

    MINMAXINFO mmi{};
    SendMessageW(hwnd, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&mmi));
    const int dpi = dw::px::windowDpi(hwnd);
    Check(mmi.ptMinTrackSize.x >= dw::px::dpiScale(560, dpi), "Min track width >= 560dp");
    Check(mmi.ptMinTrackSize.y >= dw::px::dpiScale(440, dpi), "Min track height >= 440dp");

    // 2. WM_NCCALCSIZE & WM_NCHITTEST
    NCCALCSIZE_PARAMS ncp{};
    ncp.rgrc[0] = RECT{100, 100, 1100, 800};
    const LONG origTop = ncp.rgrc[0].top;
    if (IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    SendMessageW(hwnd, WM_NCCALCSIZE, TRUE, reinterpret_cast<LPARAM>(&ncp));
    Check(ncp.rgrc[0].top == origTop, "WM_NCCALCSIZE preserves origTop when non-maximized");

    const RECT maxRc = app.winMaxRect();
    Check(maxRc.right > maxRc.left && maxRc.bottom > maxRc.top, "Maximize button rect is valid");
    POINT maxPt{(maxRc.left + maxRc.right) / 2, (maxRc.top + maxRc.bottom) / 2};
    ClientToScreen(hwnd, &maxPt);
    const LRESULT htMax = SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(maxPt.x, maxPt.y));
    Check(htMax == HTMAXBUTTON, "WM_NCHITTEST returns HTMAXBUTTON on maximize button");

    const RECT topRc = app.topBarRect();
    const RECT minRc = app.winMinRect();
    Check((topRc.bottom - topRc.top) == dw::px::dpiScale(32, dpi),
          "Top bar height matches 32dp");
    Check(minRc.bottom == topRc.bottom &&
          maxRc.bottom == topRc.bottom &&
          app.winCloseRect().bottom == topRc.bottom,
          "Window control buttons reach top bar bottom");
    Check(app.cardsTop() == topRc.bottom &&
          app.workspaceCardRect().top == minRc.bottom,
          "Workspace container sits flush below top window control buttons");
    POINT capPt{std::max<LONG>(topRc.left + 20, minRc.left - 40), (topRc.top + topRc.bottom) / 2};
    ClientToScreen(hwnd, &capPt);
    const LRESULT htCap = SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(capPt.x, capPt.y));
    if (htCap != HTCAPTION) {
        std::fprintf(stderr, "DEBUG htCap=%lld minL=%ld maxL=%ld capX=%ld capY=%ld\n",
            static_cast<long long>(htCap), minRc.left, maxRc.left, capPt.x, capPt.y);
    }
    Check(htCap == HTCAPTION, "WM_NCHITTEST returns HTCAPTION on top bar drag area");

    POINT topEdgePt{(topRc.left + topRc.right) / 2, 1};
    ClientToScreen(hwnd, &topEdgePt);
    const LRESULT htTop = SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(topEdgePt.x, topEdgePt.y));
    Check(htTop == HTTOP, "WM_NCHITTEST returns HTTOP on top resize band");

    // 3. WM_ENTERSIZEMOVE / WM_EXITSIZEMOVE
    SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
    Check(app.inSizeMove(), "WM_ENTERSIZEMOVE sets inSizeMove");
    SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
    Check(!app.inSizeMove(), "WM_EXITSIZEMOVE clears inSizeMove");

    // 4. Resize (120 steps) + Maximize/Restore (10 cycles) WM_PAINT latency benchmark
    app.clearFrameBenchStats();
    SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
    for (int i = 0; i < 120; ++i) {
        const double t = static_cast<double>(i) / 119.0;
        const int w = 640 + static_cast<int>(std::lround(800.0 * std::abs(std::sin(t * 3.14159265 * 4.0))));
        const int h = 480 + static_cast<int>(std::lround(420.0 * std::abs(std::cos(t * 3.14159265 * 4.0))));
        SetWindowPos(hwnd, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, nullptr, FALSE);
        UpdateWindow(hwnd);
        PumpMessages(5);
    }
    SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);

    for (int cycle = 0; cycle < 10; ++cycle) {
        ShowWindow(hwnd, SW_MAXIMIZE);
        UpdateWindow(hwnd);
        PumpMessages(5);
        ShowWindow(hwnd, SW_RESTORE);
        UpdateWindow(hwnd);
        PumpMessages(5);
    }

    std::vector<double> samples = app.paintFrameMs();
    Check(samples.size() >= 20, "Collected >= 20 WM_PAINT benchmark samples");
    std::sort(samples.begin(), samples.end());
    const double p50 = samples[samples.size() / 2];
    const size_t p95Idx = std::min(samples.size() - 1, (samples.size() * 95) / 100);
    const double p95 = samples[p95Idx];
    const double maxMs = samples.back();

    std::vector<double> sizeSamples = app.sizeIntervalMs();
    Check(sizeSamples.size() >= 20, "Collected >= 20 WM_SIZE interval samples");
    std::sort(sizeSamples.begin(), sizeSamples.end());
    const double sizeP50 = sizeSamples[sizeSamples.size() / 2];
    const size_t sizeP95Idx = std::min(sizeSamples.size() - 1, (sizeSamples.size() * 95) / 100);
    const double sizeP95 = sizeSamples[sizeP95Idx];

    std::printf("BENCH: WM_PAINT samples=%zu P50=%.2f ms P95=%.2f ms Max=%.2f ms | WM_SIZE interval samples=%zu P50=%.2f ms P95=%.2f ms (acrylic=%d)\n",
        samples.size(), p50, p95, maxMs, sizeSamples.size(), sizeP50, sizeP95, app.acrylicBackdrop() ? 1 : 0);
    Check(p95 < 6.0, "Resize/Maximize WM_PAINT P95 < 6.0 ms");

    // 5. Floating Rail positions & Page switching
    for (dw::RailPosition pos : {dw::RailPosition::Left, dw::RailPosition::Right, dw::RailPosition::Bottom}) {
        app.setRailPosition(pos);
        PumpMessages(5);
        Check(app.railOverlayHwnd() != nullptr && IsWindow(app.railOverlayHwnd()), "Rail overlay window valid");
    }
    app.setRailHoverExpanded(true);
    PumpMessages(5);
    app.setRailHoverExpanded(false);
    PumpMessages(5);

    app.switchPage(dw::UiPage::Settings);
    Check(app.activePage() == dw::UiPage::Settings, "Switched to Settings page");
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);

    // 5b. Smooth Settings control animations & DaemonStateSync non-snapping guarantee
    if (dw::clientAreaAnimationsEnabled()) {
        const int targetApp = (app.config().appearance == 2) ? 1 : 2;
        const double startAppPos = app.settingsThemeSegPos();
        app.triggerCommandForTest(dw::ui_detail::ID_SETTINGS_THEME_SYS + static_cast<UINT>(targetApp));
        Check(app.settingsAnimActive(), "Appearance segmented click starts smooth animation timer");
        Check(std::abs(app.settingsThemeSegPos() - startAppPos) < 0.5,
              "Appearance segmented position does not teleport on click");

        const int origBd = app.config().backdropMode;
        const int targetBd = (origBd == 1) ? 0 : 1;
        const double startBdPos = app.settingsBackdropSegPos();
        app.triggerCommandForTest(dw::ui_detail::ID_SETTINGS_BACKDROP_SOLID + static_cast<UINT>(targetBd));
        if (app.windowMaterialSupported()) {
            Check(std::abs(app.settingsBackdropSegPos() - startBdPos) < 0.5,
                  "Backdrop segmented position does not teleport on click");
        } else {
            Check(app.config().backdropMode == origBd,
                  "Backdrop mode stays unchanged on Windows 10 when disabled");
        }

        const int targetLang = (app.config().language == AppLanguage::English) ? 1 : 2;
        const double startLangPos = app.langSegPos();
        app.triggerCommandForTest(dw::ui_detail::ID_SETTINGS_LANG_SYS + static_cast<UINT>(targetLang));
        Check(std::abs(app.langSegPos() - startLangPos) < 0.5,
              "Language segmented position does not teleport on click");

        // Mid-animation DaemonStateSync must NOT snap active springs!
        Check(dw::SendIpcToWindow(hwnd, dw::IpcCmd::DaemonStateSync, L"", 2000, false),
              "Mid-animation DaemonStateSync acknowledged");
        Check(std::abs(app.settingsThemeSegPos() - static_cast<double>(targetApp)) > 0.1,
              "DaemonStateSync does not snap in-progress segmented animation");

        // Advance timer frames and verify smooth motion to target
        bool sawMidFrame = false;
        const ULONGLONG animDeadline = GetTickCount64() + 900;
        while (GetTickCount64() < animDeadline && (app.settingsAnimActive() || app.uiStateAnimActive())) {
            Sleep(16);
            PumpMessages(30);
            const double p = app.settingsThemeSegPos();
            if (std::abs(p - startAppPos) > 0.05 && std::abs(p - static_cast<double>(targetApp)) > 0.05) {
                sawMidFrame = true;
            }
        }
        Check(sawMidFrame, "Segmented control rendered intermediate smooth animation frames");
        Check(std::abs(app.settingsThemeSegPos() - static_cast<double>(targetApp)) < 0.02,
              "Appearance segmented animation settled cleanly at target");
        if (app.windowMaterialSupported()) {
            Check(std::abs(app.settingsBackdropSegPos() - static_cast<double>(targetBd)) < 0.02,
                  "Backdrop segmented animation settled cleanly at target");
        }
        Check(std::abs(app.langSegPos() - static_cast<double>(targetLang)) < 0.02,
              "Language segmented animation settled cleanly at target");

        // Swatch selection + palette fade animation in Palette sub-page
        app.openSettingsSubPageForTest(dw::SettingsSubPage::Palette);
        const int targetAccent = (app.config().accentIndex == 2) ? 3 : 2;
        app.triggerCommandForTest(dw::ui_detail::ID_SETTINGS_ACCENT_BASE + static_cast<UINT>(targetAccent));
        Check(app.settingsAnimActive(), "Accent swatch click starts selection animation");
        Check(app.swatchSelectPosForTest(static_cast<size_t>(targetAccent)) < 0.5,
              "Accent swatch selection does not snap immediately");
        const ULONGLONG swDeadline = GetTickCount64() + 900;
        while (GetTickCount64() < swDeadline && (app.settingsAnimActive() || app.uiStateAnimActive())) {
            Sleep(16);
            PumpMessages(30);
        }
        Check(app.swatchSelectPosForTest(static_cast<size_t>(targetAccent)) > 0.98,
              "Accent swatch selection settled at 1.0");
        Check(app.paletteFadePosForTest() > 0.98, "Palette cross-fade settled at 1.0");
        app.openSettingsSubPageForTest(dw::SettingsSubPage::Root);
    }

    app.switchPage(dw::UiPage::Themes);
    Check(app.activePage() == dw::UiPage::Themes, "Switched back to Themes page");
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);

    // 6. Floating Snackbar toast
    app.showToast(L"M4 Toast Verification", 1500);
    Check(app.toastHwnd() != nullptr && IsWindowVisible(app.toastHwnd()) != FALSE, "Toast visible on showToast");
    app.hideToast();
    Check(IsWindowVisible(app.toastHwnd()) == FALSE, "Toast hidden on hideToast");

    // 7. WM_COPYDATA IPC commands
    Check(dw::SendIpcToWindow(hwnd, dw::IpcCmd::ShowUi, L"", 2000, false), "IPC ShowUi acknowledged");
    Check(dw::SendIpcToWindow(hwnd, dw::IpcCmd::DaemonStateSync, L"", 2000, false), "IPC DaemonStateSync acknowledged");
    Check(dw::SendIpcToWindow(hwnd, dw::IpcCmd::QuitUi, L"", 2000, false), "IPC QuitUi acknowledged");
    PumpMessages(20);
    Check(IsWindow(hwnd) == FALSE, "Main window destroyed on QuitUi");
}

void TestDualSlotThumbLoader() {
    dw::px::GraphicsSession graphics;
    const std::wstring dayBmp = MakeTempBmp(L"dw_m4_day.bmp", 800, 500, 230, 180, 90);
    const std::wstring nightBmp = MakeTempBmp(L"dw_m4_night.bmp", 800, 500, 30, 50, 120);

    HWND msgHwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    Check(msgHwnd != nullptr, "Message-only HWND created for ThumbLoader test");

    ThumbLoader loader;
    constexpr UINT kMsg = WM_APP + 20;
    loader.submit(msgHwnd, kMsg, 1, {
        ThumbRequest{1, 0, dayBmp, 0},
        ThumbRequest{1, 0, nightBmp, 1},
    });

    std::vector<ThumbResult> results;
    const ULONGLONG deadline = GetTickCount64() + 5000;
    while (results.size() < 2 && GetTickCount64() < deadline) {
        auto batch = loader.takeResults();
        for (auto& r : batch) results.push_back(std::move(r));
        if (results.size() < 2) Sleep(15);
    }
    Check(results.size() == 2, "Dual-slot ThumbLoader decoded both day and night slots");

    bool gotDay = false, gotNight = false;
    for (auto& r : results) {
        Check(r.request.generation == 1, "Result generation matches");
        Check(r.width > 0 && r.height > 0 && !r.pixels.empty(), "Decoded PBGRA buffer non-empty");
        if (r.request.slot == 0) gotDay = true;
        if (r.request.slot == 1) gotNight = true;
        auto img = dw::ThumbImage::fromResult(std::move(r));
        Check(img != nullptr && img->bitmap != nullptr, "Zero-copy ThumbImage::fromResult succeeded");
    }
    Check(gotDay && gotNight, "Both slot 0 and slot 1 returned");

    loader.cancel(2);
    Check(loader.takeResults().empty(), "Cancelled queue is empty");
    loader.stop();

    DestroyWindow(msgHwnd);
    DeleteFileW(dayBmp.c_str());
    DeleteFileW(nightBmp.c_str());
}

HWND FindWindowForPid(DWORD targetPid, const wchar_t* cls) {
    HWND prev = nullptr;
    for (;;) {
        HWND hwnd = FindWindowExW(nullptr, prev, cls, nullptr);
        if (!hwnd) break;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == targetPid) return hwnd;
        prev = hwnd;
    }
    return nullptr;
}

void TestRealExecutableSmoke() {
    const std::wstring exePath = JoinPath(ExeDir(), L"DynamicWallpapersUI.exe");
    if (!FileExists(exePath)) {
        std::fprintf(stderr, "FAIL: missing executable %ls\n", exePath.c_str());
        throw 1;
    }

    wchar_t tmpDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);
    const std::wstring benchOutPath = std::wstring(tmpDir) + L"dw_frame_bench_" +
                                      std::to_wstring(GetCurrentProcessId()) + L".log";
    DeleteFileW(benchOutPath.c_str());

    SetEnvironmentVariableW(L"DW_FRAME_BENCH", L"1");
    SetEnvironmentVariableW(L"DW_FRAME_BENCH_OUT", benchOutPath.c_str());

    std::wstring cmd = L"\"" + exePath + L"\" --solid";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const BOOL launched = CreateProcessW(exePath.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                                         ExeDir().c_str(), &si, &pi);
    SetEnvironmentVariableW(L"DW_FRAME_BENCH", nullptr);
    SetEnvironmentVariableW(L"DW_FRAME_BENCH_OUT", nullptr);
    Check(launched != FALSE, "Launch build/DynamicWallpapersUI.exe --solid");

    HWND uiWnd = nullptr;
    const ULONGLONG deadline = GetTickCount64() + 4000;
    while (GetTickCount64() < deadline) {
        uiWnd = FindWindowForPid(pi.dwProcessId, dw::kUiWindowClass);
        if (uiWnd) break;
        Sleep(25);
    }
    Check(uiWnd != nullptr, "DynamicWallpapersUI.exe created main window");
    const bool sentOk = dw::SendIpcToWindow(uiWnd, dw::IpcCmd::QuitUi, L"", 2000, false);
    Check(sentOk, "Sent QuitUi IPC to DynamicWallpapersUI.exe");

    const DWORD waitRes = WaitForSingleObject(pi.hProcess, 4000);
    DWORD exitCode = 999;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    Check(waitRes == WAIT_OBJECT_0, "DynamicWallpapersUI.exe exited within timeout");
    Check(exitCode == 0, "DynamicWallpapersUI.exe exited with code 0");

    std::string benchText;
    HANDLE hf = CreateFileW(benchOutPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD sz = GetFileSize(hf, nullptr);
        if (sz > 0 && sz < 4096) {
            benchText.resize(sz);
            DWORD rd = 0;
            ReadFile(hf, benchText.data(), sz, &rd, nullptr);
            benchText.resize(rd);
        }
        CloseHandle(hf);
    }
    DeleteFileW(benchOutPath.c_str());
    Check(benchText.find("DW_FRAME_BENCH paint_samples=") != std::string::npos,
          "DW_FRAME_BENCH=1 emitted frame benchmark report");
}

void TestWin10DisabledBackdrop(HINSTANCE hInst) {
    dw::UiLaunchOptions win10Opts{};
    win10Opts.showOnStart = false;
    win10Opts.simulateWin10 = true;

    dw::UiApp app(hInst, win10Opts);
    Check(app.createWindowOnly(SW_HIDE), "Win10 simulated UiApp window created");
    Check(!app.windowMaterialSupported(), "Window material option hidden on Windows 10");
    Check(!app.acrylicBackdrop(), "Acrylic/Mica backdrop disabled on Windows 10");
    Check(app.logoRect().right == app.logoRect().left && app.titleRect().right == app.titleRect().left,
          "Top bar hides left logo and title text");

    app.switchPage(dw::UiPage::Settings);
    PumpMessages(20);
    if (app.hwnd()) {
        InvalidateRect(app.hwnd(), nullptr, FALSE);
        UpdateWindow(app.hwnd());
    }
    const RECT bdRect = app.settingsBackdropSegRect();
    Check(bdRect.right == bdRect.left && bdRect.bottom == bdRect.top,
          "Window material control rect is empty (hidden) on Windows 10");

    const int beforeBd = app.config().backdropMode;
    const int altBd = (beforeBd == 0) ? 1 : 0;
    app.triggerCommandForTest(dw::ui_detail::ID_SETTINGS_BACKDROP_SOLID + static_cast<UINT>(altBd));
    Check(app.config().backdropMode == beforeBd,
          "Windows 10 branch ignores backdrop selection commands");
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ConfigBackupGuard backup;
    try {
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        std::puts("Step 1: TestUiShellAndBench");
        TestUiShellAndBench(hInst);
        std::puts("Step 2: TestDualSlotThumbLoader");
        TestDualSlotThumbLoader();
        std::puts("Step 3: TestRealExecutableSmoke");
        TestRealExecutableSmoke();
        std::puts("Step 4: TestWin10DisabledBackdrop");
        TestWin10DisabledBackdrop(hInst);
        std::printf("ALL M4 TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    } catch (...) {
        return 1;
    }
}
