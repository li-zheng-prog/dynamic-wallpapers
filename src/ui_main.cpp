// ============================================================================
// ui_main.cpp - Entry point for DynamicWallpapersUI.exe (lazy-loaded frontend).
// ============================================================================
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <cstdlib>
#include <string>

#include "ipc.h"
#include "shell_identity.h"
#include "ui_app.h"
#include "ui_kit/font_catalog.h"

namespace {

std::wstring quoteArg(const std::wstring& arg) {
    if (arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    for (wchar_t ch : arg) {
        if (ch == L'"') out += L'\\';
        out += ch;
    }
    out += L'"';
    return out;
}

void parseCommandLine(dw::UiLaunchOptions& opts, std::wstring& outForwardArgs) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return;

    auto appendForward = [&](const std::wstring& a) {
        if (!outForwardArgs.empty()) outForwardArgs += L' ';
        outForwardArgs += quoteArg(a);
    };

    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--solid" || a == L"--opaque" || a == L"--no-acrylic" || a == L"--self-glass") {
            opts.forceSolidBackdrop = true;
            opts.forceMicaBackdrop = false;
            opts.forceAcrylicBackdrop = false;
            appendForward(a);
        } else if (a == L"--mica") {
            opts.forceMicaBackdrop = true;
            opts.forceSolidBackdrop = false;
            opts.forceAcrylicBackdrop = false;
            appendForward(a);
        } else if (a == L"--acrylic") {
            opts.forceAcrylicBackdrop = true;
            opts.forceSolidBackdrop = false;
            opts.forceMicaBackdrop = false;
            appendForward(a);
        } else if (a == L"--win10") {
            opts.simulateWin10 = true;
            appendForward(a);
        } else if (a.rfind(L"--simulate-hour=", 0) == 0) {
            opts.simulateHour = std::wcstol(a.substr(16).c_str(), nullptr, 10);
            appendForward(a);
        } else if (a.rfind(L"--hover-card=", 0) == 0) {
            opts.forcedHoverCard = std::wcstol(a.substr(13).c_str(), nullptr, 10);
            appendForward(a);
        } else if (a.rfind(L"--add-theme-ui=", 0) == 0) {
            opts.addThemeUiFolder = a.substr(15);
            appendForward(a);
        } else if (a == L"--show") {
            opts.showOnStart = true;
        }
    }
    LocalFree(argv);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetCurrentProcessExplicitAppUserModelID(kShellAppId);

    dw::UiLaunchOptions opts{};
    std::wstring forwardArgs;
    parseCommandLine(opts, forwardArgs);

    if (!dw::SingleInstanceAcquireUi()) {
        for (int attempt = 0; attempt < 15; ++attempt) {
            if (dw::SendIpcToUi(dw::IpcCmd::ShowUi, forwardArgs)) break;
            Sleep(50);
        }
        return 0;
    }

    int rc = 0;
    {
        dw::UiApp app(hInst, opts);
        rc = app.run(nCmdShow);
    }

    dw::shutdownSystemFontPrewarm();
    dw::SingleInstanceReleaseUi();
    return rc;
}
