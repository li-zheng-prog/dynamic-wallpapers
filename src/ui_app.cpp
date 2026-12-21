// ============================================================================
// ui_app.cpp - Frameless zero-stutter window shell, DWM Acrylic, Floating
//              Navigation Rail, Snackbar Toast, Page Transitions & IPC.
// ============================================================================
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <imm.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace Gdiplus {
using std::max;
using std::min;
}
#include <gdiplus.h>

#include "resource.h"
#include "shell_identity.h"
#include "ui_app.h"
#include "ui_internal.h"
#include "ui_kit/apple_corners.h"
#include "ui_kit/font_catalog.h"
#include "ui_kit/pixel_dialog.h"

namespace dw {
using namespace dw::ui_detail;

namespace {

float railPopEase(float p) {
    const float c = std::clamp(p, 0.0f, 1.0f);
    constexpr float c1 = 1.30f;
    constexpr float c3 = c1 + 1.0f;
    const float u = c - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

float railStaggerReveal(float base, float delay) {
    const float span = std::max(0.05f, 1.0f - delay);
    const float raw = std::clamp((base - delay) / span, 0.0f, 1.0f);
    return raw * raw * (3.0f - 2.0f * raw);
}

void parseExtraArgsIntoOptions(const std::wstring& args, UiLaunchOptions& opts) {
    if (args.empty()) return;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW((L"app " + args).c_str(), &argc);
    if (!argv) return;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--solid" || a == L"--opaque" || a == L"--no-acrylic" || a == L"--self-glass") {
            opts.forceSolidBackdrop = true;
            opts.forceMicaBackdrop = false;
            opts.forceAcrylicBackdrop = false;
        } else if (a == L"--mica") {
            opts.forceMicaBackdrop = true;
            opts.forceSolidBackdrop = false;
            opts.forceAcrylicBackdrop = false;
        } else if (a == L"--acrylic") {
            opts.forceAcrylicBackdrop = true;
            opts.forceSolidBackdrop = false;
            opts.forceMicaBackdrop = false;
        } else if (a == L"--win10") {
            opts.simulateWin10 = true;
        } else if (a.rfind(L"--simulate-hour=", 0) == 0) {
            opts.simulateHour = _wtoi(a.substr(16).c_str());
        } else if (a.rfind(L"--hover-card=", 0) == 0) {
            opts.forcedHoverCard = _wtoi(a.substr(13).c_str());
        } else if (a.rfind(L"--add-theme-ui=", 0) == 0) {
            opts.addThemeUiFolder = a.substr(15);
        }
    }
    LocalFree(argv);
}

bool isWindows11OrGreater() {
    static const bool win11 = []() {
        using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (!ntdll) return false;
        auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (!fn) return false;
        OSVERSIONINFOW osvi{};
        osvi.dwOSVersionInfoSize = sizeof(osvi);
        if (fn(&osvi) != 0) return false;
        return osvi.dwMajorVersion > 10 ||
               (osvi.dwMajorVersion == 10 && osvi.dwBuildNumber >= 22000);
    }();
    return win11;
}

} // namespace

// ---------------------------------------------------------------------------
// ComGuard & ThumbImage / UiApp lifecycle
// ---------------------------------------------------------------------------
UiApp::ComGuard::ComGuard() {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    initialized = SUCCEEDED(hr);
}

UiApp::ComGuard::~ComGuard() {
    if (initialized) CoUninitialize();
}

ThumbImage::~ThumbImage() = default;

UiApp::UiApp(HINSTANCE instance, UiLaunchOptions options)
    : instance_(instance), options_(std::move(options)) {
    if (!options_.frameBench) {
        wchar_t envBuf[16] = {};
        if (GetEnvironmentVariableW(L"DW_FRAME_BENCH", envBuf, 16) > 0 && envBuf[0] == L'1') {
            options_.frameBench = true;
        }
    }
    initFontsAndLocale();
    autoStartEngine_ = cfg_.startOnBoot ? AutoStartEngine::TaskScheduler : AutoStartEngine::None;
    reloadThemes(false);
    navSpring_.snap(0.0);
    pageSpring_.snap(0.0);
    railExpandSpring_.snap(0.0);
    railThemesHoverSpring_.snap(0.0);
    railSettingsHoverSpring_.snap(0.0);
    subPageSpring_.snap(0.0);
    syncSettingsSpringsFromConfig(true);
    syncThemeCardSelectFade(true);
}

UiApp::~UiApp() {
    autoStartQueryCancelled_.store(true, std::memory_order_release);
    if (autoStartQueryThread_.joinable()) {
        autoStartQueryThread_.join();
    }
    thumbLoader_.stop();
    clearThumbs();
    logoBitmap_.reset();
    mainBuffer_.reset();
    railOverlayBuf_.reset();
    pageThemesSnap_.reset();
    pageSettingsSnap_.reset();
    settingsRootSnap_.reset();
    settingsSubSnap_.reset();
    destroyFonts();
    if (iconLarge_) { DestroyIcon(iconLarge_); iconLarge_ = nullptr; }
    if (iconSmall_) { DestroyIcon(iconSmall_); iconSmall_ = nullptr; }
    if (toast_ && IsWindow(toast_)) { DestroyWindow(toast_); toast_ = nullptr; }
    if (railOverlay_ && IsWindow(railOverlay_)) { DestroyWindow(railOverlay_); railOverlay_ = nullptr; }
    if (window_ && IsWindow(window_)) { DestroyWindow(window_); window_ = nullptr; }
    shutdownSystemFontPrewarm();
}

void UiApp::initFontsAndLocale() {
    cfg_ = LoadConfig();
    lang_ = resolveUiLanguage(cfg_);
    px::refreshSystemDefaultFont();
    px::setGlobalUiFonts(cfg_.chineseFont, cfg_.englishFont);
    resolvedFonts_ = resolveFontConfig(fontConfigFromConfig(cfg_));
    palette_ = buildPaletteForConfig(cfg_);
    paletteFrom_ = palette_;
    renderPalette_ = palette_;
    paletteFadeSpring_.snap(1.0);
}

void UiApp::createFonts(int dpi) {
    const int d = std::max(96, dpi);
    auto replace = [](HFONT& target, HFONT next) {
        if (target) DeleteObject(target);
        target = next;
    };
    const wchar_t* uiFace = px::uiEnFontFamily();
    replace(displayFont_, px::createUiFont(px::dpiScale(28, d), FW_SEMIBOLD, uiFace));
    replace(titleFont_, px::createUiFont(px::dpiScale(18, d), FW_SEMIBOLD, uiFace));
    replace(uiFont_, px::createUiFont(px::dpiScale(15, d), FW_NORMAL, uiFace));
    replace(uiMediumFont_, px::createUiFont(px::dpiScale(14, d), FW_MEDIUM, uiFace));
    replace(uiSmallFont_, px::createUiFont(px::dpiScale(13, d), FW_NORMAL, uiFace));
    replace(uiSmallBoldFont_, px::createUiFont(px::dpiScale(13, d), FW_SEMIBOLD, uiFace));
    replace(uiCaptionFont_, px::createUiFont(px::dpiScale(12, d), FW_MEDIUM, uiFace));
    replace(uiMicroFont_, px::createUiFont(px::dpiScale(11, d), FW_MEDIUM, uiFace));
    cachedRailLabelDpi_ = 0;
    cachedThemesBtnDpi_ = 0;
}

void UiApp::destroyFonts() {
    auto killFont = [](HFONT& f) {
        if (f) { DeleteObject(f); f = nullptr; }
    };
    killFont(displayFont_);
    killFont(titleFont_);
    killFont(uiFont_);
    killFont(uiMediumFont_);
    killFont(uiSmallFont_);
    killFont(uiSmallBoldFont_);
    killFont(uiCaptionFont_);
    killFont(uiMicroFont_);
}

void UiApp::loadAppIcons(UINT dpi) {
    loadedIconDpi_ = dpi;
    const int bigSz = metricsForDpi(SM_CXICON, dpi);
    const int smallSz = metricsForDpi(SM_CXSMICON, dpi);
    HICON nextBig = static_cast<HICON>(LoadImageW(
        instance_, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
        std::max(16, bigSz), std::max(16, bigSz), LR_DEFAULTCOLOR));
    HICON nextSmall = static_cast<HICON>(LoadImageW(
        instance_, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
        std::max(16, smallSz), std::max(16, smallSz), LR_DEFAULTCOLOR));
    if (iconLarge_) DestroyIcon(iconLarge_);
    if (iconSmall_) DestroyIcon(iconSmall_);
    iconLarge_ = nextBig;
    iconSmall_ = nextSmall;
    if (window_) {
        if (iconLarge_) SendMessageW(window_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(iconLarge_));
        if (iconSmall_) SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconSmall_));
    }
}

void UiApp::loadLogoBitmap() {
    logoBitmap_.reset();
    HRSRC res = FindResourceW(instance_, MAKEINTRESOURCEW(IDR_LOGO_PNG), RT_RCDATA);
    if (!res) return;
    HGLOBAL loaded = LoadResource(instance_, res);
    if (!loaded) return;
    const DWORD size = SizeofResource(instance_, res);
    const void* data = LockResource(loaded);
    if (!data || size == 0) return;

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!hMem) return;
    if (void* dst = GlobalLock(hMem)) {
        std::memcpy(dst, data, size);
        GlobalUnlock(hMem);
    } else {
        GlobalFree(hMem);
        return;
    }

    IStream* stream = nullptr;
    if (SUCCEEDED(CreateStreamOnHGlobal(hMem, TRUE, &stream)) && stream) {
        std::unique_ptr<Gdiplus::Bitmap> raw(Gdiplus::Bitmap::FromStream(stream));
        if (raw && raw->GetLastStatus() == Gdiplus::Ok && raw->GetWidth() > 0 && raw->GetHeight() > 0) {
            auto copy = std::make_unique<Gdiplus::Bitmap>(
                static_cast<INT>(raw->GetWidth()),
                static_cast<INT>(raw->GetHeight()),
                PixelFormat32bppPARGB);
            if (copy && copy->GetLastStatus() == Gdiplus::Ok) {
                Gdiplus::Graphics g(copy.get());
                g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                g.DrawImage(raw.get(), 0, 0,
                    static_cast<INT>(raw->GetWidth()),
                    static_cast<INT>(raw->GetHeight()));
                logoBitmap_ = std::move(copy);
            }
        }
        stream->Release();
    } else {
        GlobalFree(hMem);
    }
}

// ---------------------------------------------------------------------------
// DWM Acrylic & Win10 fallback attributes
// ---------------------------------------------------------------------------
bool UiApp::windowMaterialSupported() const {
    return !options_.simulateWin10 && isWindows11OrGreater();
}

void UiApp::applyDwmAttributes(bool force) {
    if (!window_) return;

    int mode = std::clamp(cfg_.backdropMode, 0, 2); // 0=Solid, 1=Mica, 2=Acrylic (default)
    if (options_.forceSolidBackdrop) mode = 0;
    else if (options_.forceMicaBackdrop) mode = 1;
    else if (options_.forceAcrylicBackdrop) mode = 2;
    if (!windowMaterialSupported()) mode = 0;

    if (!force && dwmApplied_ && appliedDwmDark_ == palette_.dark && appliedDwmBackdrop_ == mode) {
        return;
    }

    const bool prevAcrylic = acrylicBackdrop_;
    const int prevBackdrop = appliedDwmBackdrop_;

    WTA_OPTIONS wta{};
    wta.dwFlags = WTNCA_NODRAWCAPTION | WTNCA_NODRAWICON;
    wta.dwMask = WTNCA_NODRAWCAPTION | WTNCA_NODRAWICON;
    SetWindowThemeAttribute(window_, WTA_NONCLIENT, &wta, sizeof(wta));

    const BOOL useDark = palette_.dark ? TRUE : FALSE;
    DwmSetWindowAttribute(window_, kDwmUseImmersiveDarkMode, &useDark, sizeof(useDark));

    const DWORD corner = kDwmCornerRound;
    const HRESULT cornerHr = !windowMaterialSupported()
        ? E_NOTIMPL
        : DwmSetWindowAttribute(window_, kDwmWindowCornerPreference, &corner, sizeof(corner));

    dwmApplied_ = true;
    appliedDwmDark_ = palette_.dark;
    appliedDwmBackdrop_ = mode;

    auto resetLegacyMica = [&]() {
        if (micaLegacyApplied_) {
            const BOOL disableMica = FALSE;
            DwmSetWindowAttribute(window_, kDwmMicaEffect, &disableMica, sizeof(disableMica));
            micaLegacyApplied_ = false;
        }
    };

    if (!windowMaterialSupported() || FAILED(cornerHr) || mode == 0) {
        if (SUCCEEDED(cornerHr)) {
            const DWORD noneBackdrop = kDwmBackdropNone;
            DwmSetWindowAttribute(window_, kDwmSystemBackdropType, &noneBackdrop, sizeof(noneBackdrop));
        }
        resetLegacyMica();
        acrylicBackdrop_ = false;
        const MARGINS margins{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(window_, &margins);
    } else {
        // Extend the DWM frame across the full client area before applying the system backdrop
        // so Mica and Acrylic compose cleanly on both initial show and runtime mode switches.
        const MARGINS fullMargins{-1, -1, -1, -1};
        DwmExtendFrameIntoClientArea(window_, &fullMargins);

        const COLORREF defColor = kDwmColorDefault;
        DwmSetWindowAttribute(window_, kDwmCaptionColor, &defColor, sizeof(defColor));
        DwmSetWindowAttribute(window_, kDwmTextColor, &defColor, sizeof(defColor));

        const DWORD backdrop = (mode == 1) ? kDwmBackdropMainWindow : kDwmBackdropTransientWindow;
        HRESULT backdropHr = DwmSetWindowAttribute(window_, kDwmSystemBackdropType, &backdrop, sizeof(backdrop));
        if (SUCCEEDED(backdropHr)) {
            resetLegacyMica();
            acrylicBackdrop_ = true;
        } else if (mode == 1) {
            // Windows 11 21H2 (Build 22000..22620) does not implement DWMWA_SYSTEMBACKDROP_TYPE (38);
            // fall back to DWMWA_MICA_EFFECT (1029) so Mica still renders instead of solid fallback.
            const BOOL enableMica = TRUE;
            const HRESULT legacyHr = DwmSetWindowAttribute(window_, kDwmMicaEffect, &enableMica, sizeof(enableMica));
            micaLegacyApplied_ = SUCCEEDED(legacyHr);
            acrylicBackdrop_ = micaLegacyApplied_;
        } else {
            resetLegacyMica();
            acrylicBackdrop_ = false;
        }

        if (!acrylicBackdrop_) {
            const MARGINS margins{0, 0, 1, 0};
            DwmExtendFrameIntoClientArea(window_, &margins);
        }
    }

    const bool backdropChanged = (prevAcrylic != acrylicBackdrop_) || (prevBackdrop != appliedDwmBackdrop_);
    if (backdropChanged) {
        mainBuffer_.reset();
        pageThemesSnap_.reset();
        pageSettingsSnap_.reset();
        pageSnapsValid_ = false;
        settingsRootSnap_.reset();
        settingsSubSnap_.reset();
        settingsSnapsValid_ = false;
        SetWindowPos(window_, nullptr, 0, 0, 0, 0,
            SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (acrylicBackdrop_ && IsWindowVisible(window_) && !IsIconic(window_) && windowActive_) {
        DefWindowProcW(window_, WM_NCACTIVATE, TRUE, 0);
    }
}

void UiApp::refreshThemeAndPalette(bool repaint) {
    lang_ = resolveUiLanguage(cfg_);
    px::refreshSystemDefaultFont();
    px::setGlobalUiFonts(cfg_.chineseFont, cfg_.englishFont);
    const ResolvedFonts prevFonts = resolvedFonts_;
    resolvedFonts_ = resolveFontConfig(fontConfigFromConfig(cfg_));
    const MaterialPalette prevRender = renderPalette_;
    palette_ = buildPaletteForConfig(cfg_);

    const bool paletteChanged =
        prevRender.dark != palette_.dark ||
        prevRender.seed != palette_.seed ||
        prevRender.primary != palette_.primary ||
        prevRender.cardBg != palette_.cardBg ||
        prevRender.canvasBg != palette_.canvasBg;

    const bool animatePalette =
        repaint && paletteChanged && window_ &&
        IsWindowVisible(window_) && !IsIconic(window_) &&
        clientAreaAnimationsEnabled();

    if (animatePalette) {
        paletteFrom_ = prevRender;
        paletteFadeSpring_.snap(0.0);
        paletteFadeSpring_.target = 1.0;
    } else {
        paletteFrom_ = palette_;
        renderPalette_ = palette_;
        paletteFadeSpring_.snap(1.0);
    }

    sysAccentPreviewValid_ = false;
    cachedRailLabelDpi_ = 0;
    cachedThemesBtnDpi_ = 0;
    if (window_) {
        if (prevFonts != resolvedFonts_ || !displayFont_) {
            createFonts(px::windowDpi(window_));
        }
        applyDwmAttributes(false);
        layout();
        repositionRailOverlay();
        if (toastVisible_) repositionToast(true);
        if (repaint) {
            InvalidateRect(window_, nullptr, FALSE);
            if (animatePalette) {
                ensureUiStateAnimTimer(true);
            } else {
                UpdateWindow(window_);
            }
        }
    }
}

void UiApp::ensureUiStateAnimTimer(bool resetTimestamp) {
    if (!window_ || !IsWindowVisible(window_) || IsIconic(window_)) {
        paletteFrom_ = palette_;
        renderPalette_ = palette_;
        paletteFadeSpring_.snap(1.0);
        winBtnHoverFade_.setActiveId(
            (hoveredId_ == static_cast<int>(ID_WIN_MIN) ||
             hoveredId_ == static_cast<int>(ID_WIN_MAX) ||
             hoveredId_ == static_cast<int>(ID_WIN_CLOSE)) ? hoveredId_ : 0, true);
        winBtnPressFade_.setActiveId(
            (pressedId_ == static_cast<int>(ID_WIN_MIN) ||
             pressedId_ == static_cast<int>(ID_WIN_MAX) ||
             pressedId_ == static_cast<int>(ID_WIN_CLOSE)) ? pressedId_ : 0, true);
        mainBtnHoverFade_.setActiveId(0, true);
        mainBtnPressFade_.setActiveId(0, true);
        themeCardHoverFade_.setActiveId(hoveredCardIdx_ >= 0 ? (hoveredCardIdx_ + 1) : 0, true);
        syncThemeCardSelectFade(true);
        if (uiStateAnimActive_) {
            uiStateAnimActive_ = false;
            if (window_) KillTimer(window_, TIMER_UI_STATE_ANIM);
        }
        return;
    }
    if (!uiStateAnimActive_) {
        uiStateAnimActive_ = true;
        uiStateAnimLastQpc_ = qpcNow();
        armAnimTimerIfNeeded(TIMER_UI_STATE_ANIM);
    } else if (resetTimestamp) {
        uiStateAnimLastQpc_ = qpcNow();
    }
}

void UiApp::stepUiStateAnimations() {
    if (!uiStateAnimActive_ || !window_) {
        if (window_) KillTimer(window_, TIMER_UI_STATE_ANIM);
        uiStateAnimActive_ = false;
        return;
    }
    const LONGLONG now = qpcNow();
    const double dt = std::clamp(qpcSeconds(uiStateAnimLastQpc_, now), 0.0005, 0.033);
    uiStateAnimLastQpc_ = now;

    bool moving = false;
    bool fullRepaint = false;
    bool topBarDirty = false;
    std::vector<int> touchedMainBtns;
    std::vector<int> touchedCards;

    if (!paletteFadeSpring_.isSettled(0.003, 0.01)) {
        const double before = paletteFadeSpring_.pos;
        const bool pm = stepSpringRespectingSystem(paletteFadeSpring_, dt, kPaletteFadeSpring, 0.003, 0.01);
        moving |= pm;
        if (pm || std::abs(paletteFadeSpring_.pos - before) > 1e-4) {
            renderPalette_ = lerpMaterialPalette(paletteFrom_, palette_, static_cast<float>(paletteFadeSpring_.pos));
            fullRepaint = true;
        }
    } else if (paletteFadeSpring_.pos < 0.999) {
        paletteFadeSpring_.snap(1.0);
        renderPalette_ = palette_;
        fullRepaint = true;
    }

    std::vector<int> touchedWinBtns;
    moving |= winBtnHoverFade_.step(dt, kHoverFadeSpring, &touchedWinBtns);
    moving |= winBtnPressFade_.step(dt, kHoverFadeSpring, &touchedWinBtns);
    if (!touchedWinBtns.empty()) topBarDirty = true;

    moving |= mainBtnHoverFade_.step(dt, kHoverFadeSpring, &touchedMainBtns);
    moving |= mainBtnPressFade_.step(dt, kHoverFadeSpring, &touchedMainBtns);
    moving |= themeCardHoverFade_.step(dt, kHoverFadeSpring, &touchedCards);
    moving |= themeCardSelectFade_.step(dt, kControlStateSpring, &touchedCards);

    if (!moving) {
        uiStateAnimActive_ = false;
        KillTimer(window_, TIMER_UI_STATE_ANIM);
    }

    bool anyInvalidated = false;
    if (fullRepaint) {
        InvalidateRect(window_, nullptr, FALSE);
        if (railOverlayShown_) renderRailOverlay();
        if (toastVisible_ && toast_) InvalidateRect(toast_, nullptr, FALSE);
        anyInvalidated = true;
    } else {
        if (topBarDirty) {
            for (int id : touchedWinBtns) {
                if (id == static_cast<int>(ID_WIN_MIN)) InvalidateRect(window_, &winMinRect_, FALSE);
                else if (id == static_cast<int>(ID_WIN_MAX)) InvalidateRect(window_, &winMaxRect_, FALSE);
                else if (id == static_cast<int>(ID_WIN_CLOSE)) InvalidateRect(window_, &winCloseRect_, FALSE);
            }
            anyInvalidated = true;
        }
        if (activePage_ == UiPage::Themes) {
            for (int id : touchedMainBtns) {
                invalidateMainItem(id);
                anyInvalidated = true;
            }
            for (int cardKey : touchedCards) {
                const int idx = cardKey - 1;
                if (idx >= 0 && static_cast<size_t>(idx) < cardLayouts_.size()) {
                    RECT rc = cardLayouts_[static_cast<size_t>(idx)].cardRect;
                    InflateRect(&rc, 2, 2);
                    InvalidateRect(window_, &rc, FALSE);
                    anyInvalidated = true;
                }
            }
        }
    }

    if (anyInvalidated && !batchingFrame_ && IsWindowVisible(window_) && !IsIconic(window_)) {
        UpdateWindow(window_);
    }
}

void UiApp::syncThemeCardSelectFade(bool snap) {
    const int activeKey = (!cfg_.noTheme && selectedThemeIdx_ >= 0) ? (selectedThemeIdx_ + 1) : 0;
    themeCardSelectFade_.setActiveId(activeKey, snap);
}

void UiApp::setAccentIndexForTest(int idx) {
    cfg_.accentIndex = std::clamp(idx, 0, static_cast<int>(kAccentPresetCount) - 1);
    refreshThemeAndPalette(false);
}

void UiApp::emitFrameBenchReport() const {
    auto percentile = [](std::vector<double> v, size_t pct) -> double {
        if (v.empty()) return 0.0;
        std::sort(v.begin(), v.end());
        const size_t idx = std::min(v.size() - 1, (v.size() * pct) / 100);
        return v[idx];
    };
    const double paintP50 = percentile(paintFrameMs_, 50);
    const double paintP95 = percentile(paintFrameMs_, 95);
    const double paintMax = paintFrameMs_.empty()
        ? 0.0
        : *std::max_element(paintFrameMs_.begin(), paintFrameMs_.end());
    const double sizeP50 = percentile(sizeIntervalMs_, 50);
    const double sizeP95 = percentile(sizeIntervalMs_, 95);

    char buf[512];
    const int len = std::snprintf(
        buf, sizeof(buf),
        "DW_FRAME_BENCH paint_samples=%zu paint_p50_ms=%.3f paint_p95_ms=%.3f paint_max_ms=%.3f "
        "size_samples=%zu size_p50_ms=%.3f size_p95_ms=%.3f acrylic=%d\n",
        paintFrameMs_.size(), paintP50, paintP95, paintMax,
        sizeIntervalMs_.size(), sizeP50, sizeP95, acrylicBackdrop_ ? 1 : 0);
    if (len <= 0) return;

    OutputDebugStringA(buf);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut && hOut != INVALID_HANDLE_VALUE && GetFileType(hOut) != FILE_TYPE_UNKNOWN) {
        DWORD written = 0;
        WriteFile(hOut, buf, static_cast<DWORD>(len), &written, nullptr);
    }
    wchar_t outPath[MAX_PATH * 2] = {};
    const DWORD pathLen = GetEnvironmentVariableW(L"DW_FRAME_BENCH_OUT", outPath, MAX_PATH * 2);
    if (pathLen > 0 && pathLen < MAX_PATH * 2) {
        HANDLE f = CreateFileW(outPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(f, buf, static_cast<DWORD>(len), &written, nullptr);
            CloseHandle(f);
        }
    }
}

void UiApp::restoreWindowPlacement(int& outX, int& outY, int& outW, int& outH, bool& outMaximized) {
    const int sysDpi = std::max(96, static_cast<int>(GetDpiForSystem()));
    RECT workArea{0, 0, 1440, 900};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    const int waW = static_cast<int>(workArea.right - workArea.left);
    const int waH = static_cast<int>(workArea.bottom - workArea.top);

    outW = std::min(std::max(px::dpiScale(680, sysDpi), waW - px::dpiScale(80, sysDpi)),
                    px::dpiScale(1060, sysDpi));
    outH = std::min(std::max(px::dpiScale(520, sysDpi), waH - px::dpiScale(80, sysDpi)),
                    px::dpiScale(720, sysDpi));
    outX = static_cast<int>(workArea.left) + (waW - outW) / 2;
    outY = static_cast<int>(workArea.top) + (waH - outH) / 2;
    outMaximized = false;

    bool okX = false, okY = false, okW = false, okH = false;
    DWORD x = 0, y = 0, w = 0, h = 0, maxFlag = 0;

    if (IsPortableMode()) {
        const std::wstring winIni = JoinPath(AppDataDir(), L"window.ini");
        constexpr int kMissing = -2147483647;
        const int ix = GetPrivateProfileIntW(L"Window", L"WindowX", kMissing, winIni.c_str());
        const int iy = GetPrivateProfileIntW(L"Window", L"WindowY", kMissing, winIni.c_str());
        const int iw = GetPrivateProfileIntW(L"Window", L"WindowW", kMissing, winIni.c_str());
        const int ih = GetPrivateProfileIntW(L"Window", L"WindowH", kMissing, winIni.c_str());
        const int im = GetPrivateProfileIntW(L"Window", L"WindowMaximized", 0, winIni.c_str());
        okX = (ix != kMissing);
        okY = (iy != kMissing);
        okW = (iw != kMissing);
        okH = (ih != kMissing);
        x = static_cast<DWORD>(ix);
        y = static_cast<DWORD>(iy);
        w = static_cast<DWORD>(iw);
        h = static_cast<DWORD>(ih);
        outMaximized = (im != 0);
    } else {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kPlacementRegKey, 0, KEY_READ, &key) == ERROR_SUCCESS) {
            DWORD sz = sizeof(DWORD);
            okX = RegQueryValueExW(key, L"WindowX", nullptr, nullptr, reinterpret_cast<BYTE*>(&x), &sz) == ERROR_SUCCESS;
            sz = sizeof(DWORD);
            okY = RegQueryValueExW(key, L"WindowY", nullptr, nullptr, reinterpret_cast<BYTE*>(&y), &sz) == ERROR_SUCCESS;
            sz = sizeof(DWORD);
            okW = RegQueryValueExW(key, L"WindowW", nullptr, nullptr, reinterpret_cast<BYTE*>(&w), &sz) == ERROR_SUCCESS;
            sz = sizeof(DWORD);
            okH = RegQueryValueExW(key, L"WindowH", nullptr, nullptr, reinterpret_cast<BYTE*>(&h), &sz) == ERROR_SUCCESS;
            sz = sizeof(DWORD);
            if (RegQueryValueExW(key, L"WindowMaximized", nullptr, nullptr, reinterpret_cast<BYTE*>(&maxFlag), &sz) == ERROR_SUCCESS) {
                outMaximized = (maxFlag != 0);
            }
            RegCloseKey(key);
        }
    }

    if (okX && okY && okW && okH && static_cast<int>(w) >= 480 && static_cast<int>(h) >= 380) {
        RECT r{static_cast<LONG>(x), static_cast<LONG>(y),
               static_cast<LONG>(x) + static_cast<LONG>(w),
               static_cast<LONG>(y) + static_cast<LONG>(h)};
        HMONITOR mon = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (mon && GetMonitorInfoW(mon, &mi)) {
            const int mw = static_cast<int>(mi.rcWork.right - mi.rcWork.left);
            const int mh = static_cast<int>(mi.rcWork.bottom - mi.rcWork.top);
            const int cw = std::clamp(static_cast<int>(w), px::dpiScale(kMinClientWidthDp, sysDpi), mw);
            const int ch = std::clamp(static_cast<int>(h), px::dpiScale(kMinClientHeightDp, sysDpi), mh);
            const int cx = std::clamp(static_cast<int>(x), static_cast<int>(mi.rcWork.left),
                                      static_cast<int>(mi.rcWork.right) - cw);
            const int cy = std::clamp(static_cast<int>(y), static_cast<int>(mi.rcWork.top),
                                      static_cast<int>(mi.rcWork.bottom) - ch);
            outX = cx;
            outY = cy;
            outW = cw;
            outH = ch;
        }
    }
}

void UiApp::saveWindowPlacement() {
    if (!window_ || !IsWindow(window_)) return;
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(window_, &wp)) return;
    const RECT& nr = wp.rcNormalPosition;
    const DWORD x = static_cast<DWORD>(nr.left);
    const DWORD y = static_cast<DWORD>(nr.top);
    const DWORD w = static_cast<DWORD>(std::max<LONG>(480, nr.right - nr.left));
    const DWORD h = static_cast<DWORD>(std::max<LONG>(380, nr.bottom - nr.top));
    const DWORD maxFlag = IsZoomed(window_) ? 1u : 0u;

    if (IsPortableMode()) {
        const std::wstring winIni = JoinPath(AppDataDir(), L"window.ini");
        WritePrivateProfileStringW(L"Window", L"WindowX", std::to_wstring(static_cast<int>(x)).c_str(), winIni.c_str());
        WritePrivateProfileStringW(L"Window", L"WindowY", std::to_wstring(static_cast<int>(y)).c_str(), winIni.c_str());
        WritePrivateProfileStringW(L"Window", L"WindowW", std::to_wstring(static_cast<int>(w)).c_str(), winIni.c_str());
        WritePrivateProfileStringW(L"Window", L"WindowH", std::to_wstring(static_cast<int>(h)).c_str(), winIni.c_str());
        WritePrivateProfileStringW(L"Window", L"WindowMaximized", maxFlag ? L"1" : L"0", winIni.c_str());
        return;
    }

    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kPlacementRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(key, L"WindowX", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&x), sizeof(x));
        RegSetValueExW(key, L"WindowY", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&y), sizeof(y));
        RegSetValueExW(key, L"WindowW", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&w), sizeof(w));
        RegSetValueExW(key, L"WindowH", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&h), sizeof(h));
        RegSetValueExW(key, L"WindowMaximized", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&maxFlag), sizeof(maxFlag));
        RegCloseKey(key);
    }
}

void UiApp::registerWindowClasses() {
    if (!mainClassReg_) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        // Omit CS_HREDRAW | CS_VREDRAW so resizing never triggers redundant full-client erase/redraw.
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = wndProc;
        wc.hInstance = instance_;
        wc.hIcon = iconLarge_;
        wc.hIconSm = iconSmall_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = dw::kUiWindowClass;
        RegisterClassExW(&wc);
        mainClassReg_ = true;
    }
    if (!railClassReg_) {
        WNDCLASSEXW roc{};
        roc.cbSize = sizeof(roc);
        roc.style = CS_HREDRAW | CS_VREDRAW;
        roc.lpfnWndProc = railOverlayProc;
        roc.hInstance = instance_;
        roc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        roc.lpszClassName = kRailOverlayClass;
        RegisterClassExW(&roc);
        railClassReg_ = true;
    }
}

bool UiApp::createWindowOnly(int showCmd) {
    if (window_ && IsWindow(window_)) return true;

    const UINT sysDpi = std::max<UINT>(96, GetDpiForSystem());
    loadAppIcons(sysDpi);
    registerWindowClasses();

    int initX = 0, initY = 0, initW = 0, initH = 0;
    bool startMaximized = false;
    restoreWindowPlacement(initX, initY, initW, initH, startMaximized);

    window_ = CreateWindowExW(
        0,
        dw::kUiWindowClass,
        L"Dynamic Wallpapers",
        (WS_OVERLAPPEDWINDOW & ~WS_SYSMENU) | WS_CLIPCHILDREN,
        initX, initY, initW, initH,
        nullptr, nullptr, instance_, this);
    if (!window_) return false;

    ChangeWindowMessageFilterEx(window_, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    DragAcceptFiles(window_, TRUE);
    savedMainHimc_ = ImmAssociateContext(window_, nullptr);

    const UINT winDpi = static_cast<UINT>(px::windowDpi(window_));
    if (winDpi != loadedIconDpi_) loadAppIcons(winDpi);
    createFonts(static_cast<int>(winDpi));

    const std::wstring exe = ExePath();
    const std::wstring shellIcon = JoinPath(ExeDir(), kShellIconFile);
    const DWORD iconAttr = GetFileAttributesW(shellIcon.c_str());
    SetShellWindowRelaunch(
        window_, exe,
        (iconAttr != INVALID_FILE_ATTRIBUTES && !(iconAttr & FILE_ATTRIBUTE_DIRECTORY))
            ? (shellIcon + L",0")
            : (exe + L",-" + std::to_wstring(IDI_APPICON)),
        L" --show", IDS_SHELL_TITLE, kShellAppId);

    railOverlay_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        kRailOverlayClass, nullptr, WS_POPUP,
        0, 0, 1, 1, window_, nullptr, instance_, this);

    applyDwmAttributes(true);
    SetWindowPos(window_, nullptr, 0, 0, 0, 0,
        SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    layout();

    int effectiveShow = showCmd;
    if (startMaximized && effectiveShow == SW_SHOWNORMAL) {
        effectiveShow = SW_MAXIMIZE;
    }
    if (options_.showOnStart) {
        ShowWindow(window_, effectiveShow);
        if (acrylicBackdrop_ && GetForegroundWindow() == window_) {
            DefWindowProcW(window_, WM_NCACTIVATE, TRUE, 0);
        }
        UpdateWindow(window_);
        if (IsWindowVisible(window_) && !IsIconic(window_)) {
            repositionRailOverlay();
        }
    }

    applyLaunchOptions(options_);
    return true;
}

int UiApp::run(int showCmd) {
    if (!createWindowOnly(showCmd)) return 1;

    struct RunLoopGuard {
        UiApp* app;
        explicit RunLoopGuard(UiApp* a) : app(a) { app->inRunLoop_ = true; }
        ~RunLoopGuard() { app->inRunLoop_ = false; }
    } runGuard(this);

    // High-resolution waitable timer (Win10 1803+) for sub-millisecond 120–240 Hz VBlank pacing.
    using FnCreateWaitableTimerExW = HANDLE(WINAPI*)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
    HANDLE frameTimer = nullptr;
    if (HMODULE k32 = GetModuleHandleW(L"kernel32.dll")) {
        auto fn = reinterpret_cast<FnCreateWaitableTimerExW>(
            reinterpret_cast<void*>(GetProcAddress(k32, "CreateWaitableTimerExW")));
        if (fn) {
            constexpr DWORD kHighResFlag = 0x00000002u; // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
            frameTimer = fn(nullptr, nullptr, kHighResFlag, TIMER_ALL_ACCESS);
        }
    }
    if (!frameTimer) {
        frameTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    }

    const LONGLONG qpcFreq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return std::max<LONGLONG>(1, f.QuadPart);
    }();

    auto scheduleNextVBlank = [&](LONGLONG refQpc) -> LONGLONG {
        LONGLONG vblankQpc = 0;
        LONGLONG periodQpc = 0;
        const bool hasVBlank = queryDisplayVBlankTiming(window_, vblankQpc, periodQpc);
        const LONGLONG safePeriod = std::max<LONGLONG>(1, periodQpc);
        if (hasVBlank) {
            const LONGLONG minTarget = refQpc + safePeriod / 8;
            const LONGLONG diff = minTarget - vblankQpc;
            const LONGLONG k = (diff >= 0) ? ((diff / safePeriod) + 1) : -((-diff) / safePeriod);
            return vblankQpc + k * safePeriod;
        }
        return refQpc + safePeriod;
    };

    LONGLONG nextFrameQpc = 0;
    MSG msg{};
    bool running = true;
    while (running) {
        if (!hasActiveAnimation()) {
            nextFrameQpc = 0;
            const BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
            if (gm <= 0) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }

        // Drain all queued input and window messages with zero latency.
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running || !hasActiveAnimation()) continue;

        const LONGLONG now = qpcNow();
        if (nextFrameQpc == 0) {
            nextFrameQpc = scheduleNextVBlank(now);
        }

        if (now >= nextFrameQpc) {
            stepAllActiveAnimations();
            if (!hasActiveAnimation()) {
                nextFrameQpc = 0;
                continue;
            }
            nextFrameQpc = scheduleNextVBlank(qpcNow());
            continue;
        }

        const LONGLONG remainQpc = nextFrameQpc - now;
        const LONGLONG remain100ns = std::max<LONGLONG>(1000LL, (remainQpc * 10000000LL) / qpcFreq);
        if (frameTimer) {
            LARGE_INTEGER due{};
            due.QuadPart = -remain100ns;
            SetWaitableTimer(frameTimer, &due, 0, nullptr, nullptr, FALSE);
            MsgWaitForMultipleObjectsEx(1, &frameTimer, 25, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        } else {
            const DWORD sleepMs = std::max<DWORD>(1, static_cast<DWORD>(remain100ns / 10000LL));
            MsgWaitForMultipleObjectsEx(0, nullptr, sleepMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    }

    if (frameTimer) CloseHandle(frameTimer);
    return static_cast<int>(msg.wParam);
}

// ---------------------------------------------------------------------------
// Layout & Metrics
// ---------------------------------------------------------------------------
int UiApp::panelGapPx(int dpi) const {
    return px::dpiScale(compactLayout_ ? kCompactPanelGapDp : kPanelGapDp, dpi);
}

int UiApp::railStripThickPx(int dpi) const {
    return std::max(4, px::dpiScale(6, dpi));
}

int UiApp::railBottomPadPx(int dpi) const {
    return px::dpiScale(compactLayout_ ? 4 : 5, dpi);
}

int UiApp::railGutterPx(int dpi) const {
    const int thick = railStripThickPx(dpi);
    const int sidePad = px::dpiScale(compactLayout_ ? 5 : 7, dpi);
    return sidePad + thick + sidePad;
}

int UiApp::railIslandPadPx(int dpi) const {
    return static_cast<int>(std::lround(px::dpiScaleF(4.8f, dpi)));
}

int UiApp::railIconGapPx(int dpi) const {
    return px::dpiScale(5, dpi);
}

int UiApp::topBarHeightPx(int dpi) const {
    return px::dpiScale(compactLayout_ ? kTopBarCompactHeightDp : kTopBarHeightDp, dpi);
}

int UiApp::topBarBtnWidthPx(int dpi) const {
    return px::dpiScale(compactLayout_ ? 40 : 46, dpi);
}

int UiApp::toastTopClientY(int dpi) const {
    int anchorBottom = bodyBottom_ - px::dpiScale(18, dpi);
    if (railPositionFromConfig(cfg_.railPosition) == RailPosition::Bottom &&
        railExpandedRect_.bottom > railExpandedRect_.top) {
        const int expandedTopClient = railOverlayClientPos_.y + static_cast<int>(railExpandedRect_.top);
        anchorBottom = std::min(anchorBottom, expandedTopClient - px::dpiScale(10, dpi));
    }
    return std::max(cardsTop_ + px::dpiScale(8, dpi), anchorBottom - toastH_);
}

UINT UiApp::animationIntervalMs() const {
    return dw::animationIntervalMs(window_);
}

bool UiApp::hasActiveAnimation() const {
    return window_ && IsWindow(window_) && IsWindowVisible(window_) && !IsIconic(window_) &&
           (uiStateAnimActive_ || railExpandAnimActive_ || navAnimActive_ ||
            railHoverAnimActive_ || pageAnimActive_ || wsScrollAnimActive_ ||
            themesSmoothActive_ || settingsSegAnimActive_ ||
            subPageAnimActive_ || settingsSmoothActive_);
}

void UiApp::armAnimTimerIfNeeded(UINT_PTR timerId) {
    if (!inRunLoop_ && window_) {
        SetTimer(window_, timerId, animationIntervalMs(), nullptr);
    }
}

void UiApp::stepAllActiveAnimations() {
    if (!window_ || !IsWindow(window_) || !IsWindowVisible(window_) || IsIconic(window_)) return;

    batchingFrame_ = true;
    if (themesSmoothActive_) stepThemesSmoothScroll();
    if (settingsSmoothActive_) stepSettingsSmoothScroll();
    if (wsScrollAnimActive_) stepWorkspaceScrollAnim();
    if (pageAnimActive_) stepPageAnimation();
    if (subPageAnimActive_) stepSubPageAnimation();
    if (settingsSegAnimActive_) stepSettingsAnimations();
    if (uiStateAnimActive_) stepUiStateAnimations();
    if (railExpandAnimActive_ || navAnimActive_ || railHoverAnimActive_) stepRailAnimations();
    batchingFrame_ = false;

    if (window_ && IsWindow(window_) && IsWindowVisible(window_) && !IsIconic(window_)) {
        UpdateWindow(window_);
    }
}

RECT UiApp::windowControlHitRect(UINT id) const {
    RECT r{};
    if (id == ID_WIN_MIN) r = winMinRect_;
    else if (id == ID_WIN_MAX) r = winMaxRect_;
    else if (id == ID_WIN_CLOSE) r = winCloseRect_;
    else return RECT{0, 0, 0, 0};

    if (r.right <= r.left || r.bottom <= r.top) return RECT{0, 0, 0, 0};
    if (window_ && IsZoomed(window_)) {
        r.top = 0;
        r.bottom = std::max(r.bottom, topBarRect_.bottom);
        if (id == ID_WIN_CLOSE) {
            r.right = std::max(r.right, topBarRect_.right);
        }
    }
    return r;
}

int UiApp::currentMinutes() const {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    if (options_.simulateHour >= 0 && options_.simulateHour <= 23) {
        return options_.simulateHour * 60 + st.wMinute;
    }
    return st.wHour * 60 + st.wMinute;
}

int UiApp::currentStage() const {
    if (cfg_.switchMode == 1) {
        return readSystemDarkMode() ? 1 : 0;
    }
    return StageAt(cfg_, currentMinutes());
}

void UiApp::layout() {
    if (!window_) return;
    RECT client{};
    GetClientRect(window_, &client);
    const int W = static_cast<int>(client.right);
    const int H = static_cast<int>(client.bottom);
    if (W <= 0 || H <= 0) return;

    const int dpi = px::windowDpi(window_);
    const int wDp = MulDiv(W, 96, dpi);
    compactLayout_ = (wDp < 720);

    const int th = topBarHeightPx(dpi);
    const int gap = panelGapPx(dpi);
    const int gutter = railGutterPx(dpi);
    const RailPosition rp = railPositionFromConfig(cfg_.railPosition);
    const WorkspaceInsets insets = computeWorkspaceInsets(rp, gap, gutter);

    const int maxContentW = px::dpiScale(kWorkspaceMaxWidthDp, dpi);
    const int availW = std::max(px::dpiScale(260, dpi), W - insets.left - insets.right);
    const int cardW = std::min(maxContentW, availW);
    workLeft_ = insets.left + std::max(0, (availW - cardW) / 2);
    workRight_ = workLeft_ + cardW;
    cardsTop_ = th;
    bodyBottom_ = std::max(cardsTop_ + px::dpiScale(140, dpi), H - insets.bottom);

    layoutTopBar(W, dpi);
    layoutRail(W, H, th, gap, dpi);

    if (activePage_ == UiPage::Themes) {
        layoutThemesPage(dpi);
    } else {
        layoutSettingsPage(dpi);
    }
    layoutDirty_ = false;
}

void UiApp::layoutTopBar(int W, int dpi) {
    const int th = topBarHeightPx(dpi);
    topBarRect_ = RECT{0, 0, W, th};

    const int btnW = topBarBtnWidthPx(dpi);
    const int winRight = std::max(btnW * 3, W);
    winCloseRect_ = RECT{winRight - btnW, 0, winRight, th};
    winMaxRect_ = RECT{winCloseRect_.left - btnW, 0, winCloseRect_.left, th};
    winMinRect_ = RECT{winMaxRect_.left - btnW, 0, winMaxRect_.left, th};

    // Hide the left title-bar icon and app title while preserving the draggable top bar.
    logoRect_ = RECT{0, 0, 0, 0};
    titleRect_ = RECT{0, 0, 0, 0};
}

void UiApp::paintWindowBackdrop(HDC dc, const RECT& rect) {
    if (acrylicBackdrop_) {
        px::clearTransparent(dc, rect);
    } else {
        px::fillSolid(dc, rect, renderPalette_.canvasBg);
    }
}

void UiApp::paintWindowControls(HDC dc, int dpi) {
    const MaterialPalette& pal = renderPalette_;
    const COLORREF restingFg = acrylicBackdrop_
        ? blendColor(pal.onSurfaceVariant, pal.onSurface, 0.35f)
        : pal.onSurfaceVariant;
    const BYTE restingAlpha = windowActive_ ? static_cast<BYTE>(255) : static_cast<BYTE>(155);
    const int iconSz = px::dpiScale(compactLayout_ ? 16 : 18, dpi);

    auto drawWinBtn = [&](const RECT& r, UINT id, px::Icon icon, bool danger) {
        if (r.right <= r.left || r.bottom <= r.top) return;
        const float hovT = std::max(winBtnHoverFade_.valueFor(static_cast<int>(id)),
            (hoveredId_ == static_cast<int>(id) && !uiStateAnimActive_) ? 1.0f : 0.0f);
        const float preT = std::max(winBtnPressFade_.valueFor(static_cast<int>(id)),
            (pressedId_ == static_cast<int>(id) && !uiStateAnimActive_) ? 1.0f : 0.0f);
        const float stateT = std::max(hovT, preT);
        COLORREF fg = restingFg;
        BYTE fgAlpha = restingAlpha;

        if (danger) {
            if (stateT > 0.01f) {
                const COLORREF bgCol = blendColor(RGB(232, 17, 35), RGB(196, 25, 40), preT);
                const BYTE bgA = static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(255.0f * stateT)), 0, 255));
                if (bgA >= 254) {
                    px::fillSolid(dc, r, bgCol);
                } else {
                    px::fillSolidAlpha(dc, r, bgCol, bgA);
                }
                fg = blendColor(restingFg, RGB(255, 255, 255), stateT);
                fgAlpha = static_cast<BYTE>(std::clamp(
                    static_cast<int>(std::lround(static_cast<float>(restingAlpha) + (255.0f - static_cast<float>(restingAlpha)) * stateT)),
                    0, 255));
            }
        } else if (stateT > 0.01f) {
            if (acrylicBackdrop_) {
                const float maxHov = pal.dark ? 28.0f : 20.0f;
                const float maxPre = pal.dark ? 44.0f : 36.0f;
                const float aF = maxHov * hovT + (maxPre - maxHov) * preT;
                const BYTE bgAlpha = static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(aF)), 0, 255));
                px::fillSolidAlpha(dc, r, pal.onSurface, bgAlpha);
            } else {
                const float blendA = std::max(0.085f * hovT, 0.14f * preT);
                px::fillSolid(dc, r, blendColor(pal.canvasBg, pal.onSurface, blendA));
            }
            fg = blendColor(restingFg, pal.onSurface, stateT);
            fgAlpha = static_cast<BYTE>(std::clamp(
                static_cast<int>(std::lround(static_cast<float>(restingAlpha) + (255.0f - static_cast<float>(restingAlpha)) * stateT)),
                0, 255));
        }
        px::drawIcon(dc, centeredSquareRect(r, iconSz), icon, fg, 1.55f, fgAlpha);
    };

    const bool zoomed = window_ && IsZoomed(window_);
    drawWinBtn(winMinRect_, ID_WIN_MIN, px::Icon::Minimize, false);
    drawWinBtn(winMaxRect_, ID_WIN_MAX, zoomed ? px::Icon::Restore : px::Icon::Maximize, false);
    drawWinBtn(winCloseRect_, ID_WIN_CLOSE, px::Icon::Close, true);
}

void UiApp::paintMain(HDC dc, const RECT& client, const RECT& dirty) {
    const int dpi = px::windowDpi(window_);
    bool backdropPainted = false;
    if (!pageAnimActive_ && activePage_ == UiPage::Themes && workspaceCardRect_.right > workspaceCardRect_.left) {
        const int cornerInset = std::max(4, static_cast<int>(std::ceil(px::dpiScaleF(apple::kWorkspaceCardRadiusDp, dpi) * 1.6f)) + 4);
        const RECT inner{
            workspaceCardRect_.left + cornerInset,
            workspaceCardRect_.top + cornerInset,
            workspaceCardRect_.right - cornerInset,
            workspaceCardRect_.bottom - cornerInset
        };
        if (inner.right > inner.left && inner.bottom > inner.top && rectsIntersect(dirty, inner)) {
            const int midTop = std::max(dirty.top, inner.top);
            const int midBot = std::min(dirty.bottom, inner.bottom);
            const RECT strips[4] = {
                {dirty.left, dirty.top, dirty.right, std::min(dirty.bottom, inner.top)},
                {dirty.left, std::max(dirty.top, inner.bottom), dirty.right, dirty.bottom},
                {dirty.left, midTop, std::min(dirty.right, inner.left), midBot},
                {std::max(dirty.left, inner.right), midTop, dirty.right, midBot},
            };
            for (const RECT& s : strips) {
                if (s.right > s.left && s.bottom > s.top) {
                    paintWindowBackdrop(dc, s);
                }
            }
            backdropPainted = true;
        }
    }
    if (!backdropPainted) {
        paintWindowBackdrop(dc, dirty);
    }

    if (rectsIntersect(dirty, topBarRect_)) {
        paintTopBar(dc, dpi);
        paintWindowControls(dc, dpi);
    }

    if (pageAnimActive_) {
        if (pageSnapClientW_ == client.right && pageSnapClientH_ == client.bottom) {
            if (rectsIntersect(dirty, pageSnapRect_)) {
                paintPageTransition(dc, client, dirty);
            }
            return;
        }
        stopPageAnimation(true);
    }

    if (activePage_ == UiPage::Themes) {
        paintThemesPage(dc, dpi, dirty);
    } else {
        paintSettingsPage(dc, dpi, dirty);
    }
}

void UiApp::invalidateTopBar() {
    if (!window_ || topBarRect_.right <= topBarRect_.left) return;
    InvalidateRect(window_, &topBarRect_, FALSE);
}

void UiApp::invalidateWorkspace() {
    if (!window_) return;
    RECT ws{workLeft_ - 4, cardsTop_ - 4, workRight_ + 4, bodyBottom_ + 4};
    InvalidateRect(window_, &ws, FALSE);
}

void UiApp::invalidateMainItem(int id) {
    if (!window_ || id == 0) return;
    if (id == static_cast<int>(ID_WIN_MIN)) { InvalidateRect(window_, &winMinRect_, FALSE); return; }
    if (id == static_cast<int>(ID_WIN_MAX)) { InvalidateRect(window_, &winMaxRect_, FALSE); return; }
    if (id == static_cast<int>(ID_WIN_CLOSE)) { InvalidateRect(window_, &winCloseRect_, FALSE); return; }
    if (activePage_ == UiPage::Settings) {
        invalidateSettingsItem(id);
        return;
    }
    for (const auto& item : hitItems_) {
        if (static_cast<int>(item.id) == id) {
            InvalidateRect(window_, &item.rect, FALSE);
            return;
        }
    }
    invalidateWorkspace();
}

// ---------------------------------------------------------------------------
// Floating Expandable Navigation Rail (Left / Right / Bottom)
// ---------------------------------------------------------------------------
void UiApp::layoutRail(int W, int H, int th, int gap, int dpi) {
    const RailPosition rp = railPositionFromConfig(cfg_.railPosition);
    const bool isBottom = (rp == RailPosition::Bottom);
    const bool isLeft = (rp == RailPosition::Left);
    const int islandPad = railIslandPadPx(dpi);

    const bool eng = isEnglishUi();
    if (cachedRailLabelDpi_ != dpi || cachedRailLabelEng_ != eng || cachedRailLabelW_ <= 0) {
        int measuredW = px::dpiScale(30, dpi);
        int charW = px::dpiScale(13, dpi);
        int lineH = px::dpiScale(17, dpi);
        int lines = 2;
        if (window_) {
            if (HDC tdc = GetDC(window_)) {
                const std::wstring_view themesLbl = tr(L"\u58C1\u7EB8", L"Themes");
                const std::wstring_view setLbl = tr(L"\u8BBE\u7F6E", L"Settings");
                measuredW = std::max(
                    px::measureTextWidth(tdc, themesLbl, uiSmallFont_),
                    px::measureTextWidth(tdc, setLbl, uiSmallFont_));
                int widestChar = 0;
                int tallest = 0;
                for (const std::wstring_view lbl : {themesLbl, setLbl}) {
                    for (const wchar_t ch : lbl) {
                        const std::wstring one(1, ch);
                        widestChar = std::max(widestChar, px::measureTextWidth(tdc, one, uiSmallFont_));
                    }
                    tallest = std::max(tallest, px::measureTextHeight(tdc, lbl, uiSmallFont_));
                    lines = std::max(lines, static_cast<int>(lbl.size()));
                }
                if (widestChar > 0) charW = widestChar;
                if (tallest > 0) lineH = tallest;
                ReleaseDC(window_, tdc);
            }
        }
        cachedRailLabelDpi_ = dpi;
        cachedRailLabelEng_ = eng;
        cachedRailLabelW_ = measuredW;
        cachedRailLabelCharW_ = charW;
        cachedRailLabelLineH_ = lineH;
        cachedRailLabelLines_ = lines;
    }

    const int maxLabelW = cachedRailLabelW_;
    const int iconPx = px::dpiScale(compactLayout_ ? 17 : 19, dpi);
    int expandedItemW = 0;
    int expandedTileH = 0;
    if (isBottom) {
        const int minExpandedW = px::dpiScale(compactLayout_ ? 72 : 82, dpi);
        const int maxExpandedW = px::dpiScale(108, dpi);
        expandedItemW = std::clamp(std::max(minExpandedW, maxLabelW + px::dpiScale(36, dpi)),
            minExpandedW, maxExpandedW);
        expandedTileH = px::dpiScale(compactLayout_ ? 34 : 38, dpi);
    } else {
        const int iconGapPx = railIconGapPx(dpi);
        const int itemVPadPx = px::dpiScale(9, dpi);
        const int lineHPx = std::max(px::dpiScale(10, dpi), cachedRailLabelLineH_);
        expandedItemW = std::max(iconPx, cachedRailLabelCharW_) + px::dpiScale(18, dpi);
        expandedTileH = iconPx + iconGapPx + cachedRailLabelLines_ * lineHPx + itemVPadPx * 2;
    }
    const int tileGap = px::dpiScale(4, dpi);

    const int expandedW = isBottom
        ? (expandedItemW * 2 + tileGap + islandPad * 2)
        : (expandedItemW + islandPad * 2);
    const int expandedH = isBottom
        ? (expandedTileH + islandPad * 2)
        : (expandedTileH * 2 + tileGap + islandPad * 2);

    const int collapsedThick = railStripThickPx(dpi);
    const int collapsedW = isBottom ? px::dpiScale(compactLayout_ ? 54 : 64, dpi) : collapsedThick;
    const int collapsedH = isBottom ? collapsedThick : px::dpiScale(compactLayout_ ? 50 : 58, dpi);
    const int sidePad = px::dpiScale(compactLayout_ ? 5 : 7, dpi);
    const int hitInnerPad = std::max(1, sidePad - px::dpiScale(1, dpi));
    const int hitCrossPad = px::dpiScale(10, dpi);

    railOverlayShadowL_ = px::dpiScale(12, dpi);
    railOverlayShadowT_ = px::dpiScale(10, dpi);
    railOverlayShadowR_ = px::dpiScale(12, dpi);
    railOverlayShadowB_ = px::dpiScale(14, dpi);
    railOverlayW_ = railOverlayShadowL_ + expandedW + railOverlayShadowR_;
    railOverlayH_ = railOverlayShadowT_ + expandedH + railOverlayShadowB_;

    railExpandedRect_ = RECT{
        railOverlayShadowL_,
        railOverlayShadowT_,
        railOverlayShadowL_ + expandedW,
        railOverlayShadowT_ + expandedH
    };

    const double animT = std::clamp(railExpandSpring_.pos, 0.0, 1.0);
    const int curW = collapsedW + static_cast<int>(std::lround((expandedW - collapsedW) * animT));
    const int curH = collapsedH + static_cast<int>(std::lround((expandedH - collapsedH) * animT));

    if (isBottom) {
        const int bottomPad = railBottomPadPx(dpi);
        const int cardBottomClient = std::max(expandedH, H - bottomPad);
        const int centerXClient = W / 2;
        railOverlayClientPos_.x = centerXClient - expandedW / 2 - railOverlayShadowL_;
        railOverlayClientPos_.y = cardBottomClient - expandedH - railOverlayShadowT_;

        const int colLeft = railExpandedRect_.left + (expandedW - collapsedW) / 2;
        railCollapsedRect_ = RECT{
            colLeft,
            railExpandedRect_.bottom - collapsedH,
            colLeft + collapsedW,
            railExpandedRect_.bottom
        };
        railHitZoneRect_ = RECT{
            std::max(0, colLeft - hitCrossPad),
            std::max(0, static_cast<int>(railCollapsedRect_.top) - hitInnerPad),
            std::min(railOverlayW_, colLeft + collapsedW + hitCrossPad),
            std::min(railOverlayH_, static_cast<int>(railCollapsedRect_.bottom) + bottomPad)
        };
        const int curLeft = railExpandedRect_.left + (expandedW - curW) / 2;
        railCurCardRect_ = RECT{
            curLeft,
            railExpandedRect_.bottom - curH,
            curLeft + curW,
            railExpandedRect_.bottom
        };

        const int ix0 = railExpandedRect_.left + islandPad;
        const int iy0 = railExpandedRect_.top + islandPad;
        const int iy1 = railExpandedRect_.bottom - islandPad;
        navThemesRect_ = RECT{ix0, iy0, ix0 + expandedItemW, iy1};
        navSettingsRect_ = RECT{ix0 + expandedItemW + tileGap, iy0, ix0 + expandedItemW * 2 + tileGap, iy1};
    } else {
        const int railTopBound = th;
        const int railBottomBound = std::max(railTopBound + expandedH, H - gap);
        const int centerYClient = railTopBound + (railBottomBound - railTopBound) / 2;
        const int colTop = railExpandedRect_.top + (expandedH - collapsedH) / 2;
        const int curTop = railExpandedRect_.top + (expandedH - curH) / 2;

        if (isLeft) {
            const int cardLeftClient = sidePad;
            railOverlayClientPos_.x = cardLeftClient - railOverlayShadowL_;
            railOverlayClientPos_.y = std::max(railTopBound - railOverlayShadowT_,
                centerYClient - expandedH / 2 - railOverlayShadowT_);

            railCollapsedRect_ = RECT{
                railExpandedRect_.left,
                colTop,
                railExpandedRect_.left + collapsedW,
                colTop + collapsedH
            };
            railHitZoneRect_ = RECT{
                std::max(0, static_cast<int>(railCollapsedRect_.left) - sidePad),
                std::max(0, colTop - hitCrossPad),
                std::min(railOverlayW_, static_cast<int>(railCollapsedRect_.right) + hitInnerPad),
                std::min(railOverlayH_, colTop + collapsedH + hitCrossPad)
            };
            railCurCardRect_ = RECT{
                railExpandedRect_.left,
                curTop,
                railExpandedRect_.left + curW,
                curTop + curH
            };
        } else {
            const int cardRightClient = std::max(expandedW, W - sidePad);
            railOverlayClientPos_.x = cardRightClient - expandedW - railOverlayShadowL_;
            railOverlayClientPos_.y = std::max(railTopBound - railOverlayShadowT_,
                centerYClient - expandedH / 2 - railOverlayShadowT_);

            railCollapsedRect_ = RECT{
                railExpandedRect_.right - collapsedW,
                colTop,
                railExpandedRect_.right,
                colTop + collapsedH
            };
            railHitZoneRect_ = RECT{
                std::max(0, static_cast<int>(railCollapsedRect_.left) - hitInnerPad),
                std::max(0, colTop - hitCrossPad),
                std::min(railOverlayW_, static_cast<int>(railCollapsedRect_.right) + sidePad),
                std::min(railOverlayH_, colTop + collapsedH + hitCrossPad)
            };
            railCurCardRect_ = RECT{
                railExpandedRect_.right - curW,
                curTop,
                railExpandedRect_.right,
                curTop + curH
            };
        }

        const int ix0 = railExpandedRect_.left + islandPad;
        const int ix1 = railExpandedRect_.right - islandPad;
        const int iy0 = railExpandedRect_.top + islandPad;
        navThemesRect_ = RECT{ix0, iy0, ix1, iy0 + expandedTileH};
        navSettingsRect_ = RECT{ix0, iy0 + expandedTileH + tileGap, ix1, iy0 + expandedTileH * 2 + tileGap};
    }
}

void UiApp::moveRailOverlayOnly() {
    if (!railOverlay_ || !window_ || !railOverlayShown_ || IsIconic(window_) ||
        railOverlayW_ <= 0 || railOverlayH_ <= 0) {
        return;
    }
    POINT screenPt = railOverlayClientPos_;
    ClientToScreen(window_, &screenPt);
    railOverlayScreenPos_ = screenPt;
    SetWindowPos(railOverlay_, nullptr, screenPt.x, screenPt.y, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void UiApp::repositionRailOverlay() {
    if (!railOverlay_ || !window_) return;
    if (!IsWindowVisible(window_) || IsIconic(window_)) {
        if (IsWindowVisible(railOverlay_)) ShowWindow(railOverlay_, SW_HIDE);
        railOverlayShown_ = false;
        return;
    }
    RECT rc{};
    GetClientRect(window_, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;

    const int dpi = px::windowDpi(window_);
    layoutRail(rc.right, rc.bottom, topBarHeightPx(dpi), panelGapPx(dpi), dpi);

    POINT screenPt = railOverlayClientPos_;
    ClientToScreen(window_, &screenPt);
    railOverlayScreenPos_ = screenPt;

    if (!railOverlayShown_) {
        railOverlayShown_ = true;
        renderRailOverlay();
        ShowWindow(railOverlay_, SW_SHOWNOACTIVATE);
        SetWindowPos(railOverlay_, HWND_TOP, screenPt.x, screenPt.y, railOverlayW_, railOverlayH_,
            SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else {
        renderRailOverlay();
    }
}

void UiApp::setRailHoverExpanded(bool expanded) {
    if (window_) KillTimer(window_, TIMER_RAIL_COLLAPSE);
    if (railExpanded_ == expanded) return;
    railExpanded_ = expanded;
    if (!expanded) {
        railOverlayHoverId_ = 0;
        railOverlayPressId_ = 0;
    }
    startRailExpandAnimation(expanded ? 1.0 : 0.0);
    if (!railExpandAnimActive_ && railOverlayShown_) {
        renderRailOverlay();
    }
}

int UiApp::hitTestRailOverlay(int x, int y) const {
    if (railExpandSpring_.pos < 0.35) return 0;
    if (!ptIn(railCurCardRect_, x, y)) return 0;
    if (ptIn(navThemesRect_, x, y)) return static_cast<int>(ID_NAV_THEMES);
    if (ptIn(navSettingsRect_, x, y)) return static_cast<int>(ID_NAV_SETTINGS);
    return 0;
}

void UiApp::renderRailOverlay() {
    if (!railOverlay_ || !window_ || railOverlayW_ <= 0 || railOverlayH_ <= 0) return;
    if (!IsWindowVisible(window_) || IsIconic(window_)) return;

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return;

    const int dpi = px::windowDpi(window_);
    const RECT fullRc{0, 0, railOverlayW_, railOverlayH_};
    HDC dc = railOverlayBuf_.begin(screenDc, railOverlayW_, railOverlayH_, fullRc, true);
    if (!dc) {
        ReleaseDC(nullptr, screenDc);
        return;
    }

    px::clearTransparent(dc, fullRc);

    const MaterialPalette& pal = renderPalette_;
    const RailPosition rp = railPositionFromConfig(cfg_.railPosition);
    const bool isBottom = (rp == RailPosition::Bottom);
    const float expandT = std::clamp(static_cast<float>(railExpandSpring_.pos), 0.0f, 1.0f);

    // Keep alpha=1 invisible trigger pad near collapsed strip or docked edge.
    if (expandT < 0.25f) {
        px::fillSolidAlpha(dc, railHitZoneRect_, pal.cardBg, 1);
    } else {
        const int sidePad = px::dpiScale(compactLayout_ ? 5 : 7, dpi);
        RECT edgeBridge{};
        if (rp == RailPosition::Bottom) {
            edgeBridge = RECT{
                railCurCardRect_.left,
                railCurCardRect_.bottom,
                railCurCardRect_.right,
                std::min(railOverlayH_, static_cast<int>(railCurCardRect_.bottom) + sidePad)
            };
        } else if (rp == RailPosition::Left) {
            edgeBridge = RECT{
                std::max(0, static_cast<int>(railCurCardRect_.left) - sidePad),
                railCurCardRect_.top,
                railCurCardRect_.left,
                railCurCardRect_.bottom
            };
        } else {
            edgeBridge = RECT{
                railCurCardRect_.right,
                railCurCardRect_.top,
                std::min(railOverlayW_, static_cast<int>(railCurCardRect_.right) + sidePad),
                railCurCardRect_.bottom
            };
        }
        px::fillSolidAlpha(dc, edgeBridge, pal.cardBg, 1);
    }

    const float curW = static_cast<float>(railCurCardRect_.right - railCurCardRect_.left);
    const float curH = static_cast<float>(railCurCardRect_.bottom - railCurCardRect_.top);
    const float collapsedR = static_cast<float>(std::min(
        railCollapsedRect_.right - railCollapsedRect_.left,
        railCollapsedRect_.bottom - railCollapsedRect_.top)) * 0.5f;
    const float expandedR = (isBottom
        ? static_cast<float>(railExpandedRect_.bottom - railExpandedRect_.top)
        : static_cast<float>(railExpandedRect_.right - railExpandedRect_.left)) * 0.5f;
    const float cardR = std::min(std::min(curW, curH) * 0.5f,
        collapsedR + (expandedR - collapsedR) * expandT);

    const COLORREF expandedBg = pal.dark ? pal.toolbarBg : pal.cardBg;
    const COLORREF collapsedTint = railHovered_
        ? blendColor(pal.primary, RGB(255, 255, 255), pal.dark ? 0.14f : 0.12f)
        : pal.primary;
    const COLORREF cardFill = blendColor(collapsedTint, expandedBg, expandT);

    const COLORREF collapsedRim = pal.dark
        ? blendColor(pal.primary, RGB(255, 255, 255), 0.24f)
        : blendColor(pal.primary, pal.onPrimaryContainer, 0.22f);
    const COLORREF expandedRim = pal.dark
        ? blendColor(pal.outlineVariant, pal.onSurface, 0.16f)
        : pal.outlineVariant;
    const COLORREF cardRim = blendColor(collapsedRim, expandedRim, expandT);

    px::drawFloatingSurface(dc, railCurCardRect_, cardR, cardFill, cardRim, pal.dark, dpi);

    const float rawContentT = std::clamp((expandT - 0.26f) / 0.74f, 0.0f, 1.0f);
    const float contentT = rawContentT * rawContentT * (3.0f - 2.0f * rawContentT);
    if (contentT > 0.01f) {
        const int islandPad = railIslandPadPx(dpi);
        const float innerR = apple::concentricRadius(expandedR, static_cast<float>(islandPad),
            px::dpiScaleF(apple::kMinNestedRadiusDp, dpi));
        const RECT clipRect{
            railCurCardRect_.left + std::min(islandPad, std::max(1, static_cast<int>(curW / 4))),
            railCurCardRect_.top + std::min(islandPad, std::max(1, static_cast<int>(curH / 4))),
            railCurCardRect_.right - std::min(islandPad, std::max(1, static_cast<int>(curW / 4))),
            railCurCardRect_.bottom - std::min(islandPad, std::max(1, static_cast<int>(curH / 4)))
        };
        if (clipRect.right > clipRect.left + 2 && clipRect.bottom > clipRect.top + 2) {
            px::ScopedClip innerClip(dc, clipRect);
            const int slideDist = static_cast<int>(std::lround((1.0f - contentT) * px::dpiScaleF(8.0f, dpi)));
            const int slideX = (rp == RailPosition::Right)
                ? slideDist
                : ((rp == RailPosition::Left) ? -slideDist : 0);
            const int slideY = (rp == RailPosition::Bottom) ? slideDist : 0;
            RECT themesRc = navThemesRect_;
            RECT setRc = navSettingsRect_;
            OffsetRect(&themesRc, slideX, slideY);
            OffsetRect(&setRc, slideX, slideY);

            const float t = std::clamp(static_cast<float>(navSpring_.pos), 0.0f, 1.0f);
            const float themesWeight = 1.0f - t;
            const float settingsWeight = t;
            const BYTE contentAlpha = static_cast<BYTE>(std::lround(contentT * 255.0f));

            const float themesHovT = std::clamp(static_cast<float>(railThemesHoverSpring_.pos), 0.0f, 1.0f);
            const float settingsHovT = std::clamp(static_cast<float>(railSettingsHoverSpring_.pos), 0.0f, 1.0f);

            const auto drawHoverLayer = [&](const RECT& itemRect, UINT id, float activeWeight, float hovT) {
                const bool pressed = railOverlayPressId_ == static_cast<int>(id);
                const float inactiveFactor = 1.0f - activeWeight;
                const float strength = pressed ? 1.0f : hovT;
                if (strength > 0.01f && inactiveFactor > 0.02f) {
                    const float a = (pressed ? 0.12f : (0.065f * hovT)) * inactiveFactor;
                    const COLORREF hovFill = blendColor(expandedBg, pal.onSurface, a);
                    px::fillRoundRectAlpha(dc, itemRect, innerR, hovFill, contentAlpha);
                }
            };
            drawHoverLayer(themesRc, ID_NAV_THEMES, themesWeight, themesHovT);
            drawHoverLayer(setRc, ID_NAV_SETTINGS, settingsWeight, settingsHovT);

            const int indW = static_cast<int>(themesRc.right - themesRc.left);
            const int indH = static_cast<int>(themesRc.bottom - themesRc.top);
            const int indLeft = static_cast<int>(themesRc.left) +
                static_cast<int>(std::lround(static_cast<double>(setRc.left - themesRc.left) * static_cast<double>(t)));
            const int indTop = static_cast<int>(themesRc.top) +
                static_cast<int>(std::lround(static_cast<double>(setRc.top - themesRc.top) * static_cast<double>(t)));
            const RECT indRect{indLeft, indTop, indLeft + indW, indTop + indH};
            const UINT activeId = (activePage_ == UiPage::Settings) ? ID_NAV_SETTINGS : ID_NAV_THEMES;
            const float activeHovT = !navAnimActive_
                ? ((activeId == ID_NAV_SETTINGS) ? settingsHovT : themesHovT)
                : 0.0f;
            const bool activePre = !navAnimActive_ && railOverlayPressId_ == static_cast<int>(activeId);
            const COLORREF activeFg = pal.onPrimaryContainer;
            COLORREF indFill = pal.primaryContainer;
            if (activePre) indFill = blendColor(indFill, activeFg, 0.12f);
            else if (activeHovT > 0.01f) indFill = blendColor(indFill, activeFg, 0.06f * activeHovT);
            px::fillRoundRectAlpha(dc, indRect, innerR, indFill, contentAlpha);

            const int targetIconDp = compactLayout_ ? 17 : 19;
            const HFONT labelFont = uiSmallFont_;

            const auto drawNavContent = [&](const RECT& itemRect, float activeWeight,
                                            px::Icon icon, std::wstring_view label, float itemReveal) {
                const int itemW = static_cast<int>(itemRect.right - itemRect.left);
                const int itemH = static_cast<int>(itemRect.bottom - itemRect.top);
                if (itemW <= 4 || itemH <= 4) return;
                const COLORREF fg = blendColor(pal.onSurface, activeFg, activeWeight);

                const int maxFit = std::min(itemW, itemH) - px::dpiScale(8, dpi);
                const int iconSz = std::min(px::dpiScale(targetIconDp, dpi), std::max(px::dpiScale(12, dpi), maxFit));
                const int cx = (itemRect.left + itemRect.right) / 2;
                const int cy = (itemRect.top + itemRect.bottom) / 2;
                const BYTE itemAlpha = static_cast<BYTE>(std::lround(static_cast<float>(contentAlpha) * itemReveal));

                const float layoutT = std::min(activeWeight, itemReveal);
                const float slotF = static_cast<float>(iconSz) * layoutT;
                const int glyphSz = static_cast<int>(std::lround(static_cast<float>(iconSz) * railPopEase(layoutT)));
                const BYTE iconAlpha = static_cast<BYTE>(std::lround(
                    static_cast<float>(itemAlpha) * std::clamp(layoutT * 1.6f, 0.0f, 1.0f)));

                if (isBottom) {
                    const int gap = railIconGapPx(dpi);
                    const int labelW = std::min(px::measureTextWidth(dc, label, labelFont),
                        std::max(0, itemW - iconSz - gap - px::dpiScale(10, dpi)));
                    const float gapF = static_cast<float>(gap) * layoutT;
                    const float leftF = static_cast<float>(cx) -
                        (slotF + gapF + static_cast<float>(labelW)) * 0.5f;
                    if (glyphSz >= 2 && slotF > 0.5f) {
                        const int glyphLeft = static_cast<int>(std::lround(
                            leftF + slotF * 0.5f - static_cast<float>(glyphSz) * 0.5f));
                        const int iconTop = itemRect.top + (itemH - glyphSz) / 2;
                        const RECT iconRc{glyphLeft, iconTop, glyphLeft + glyphSz, iconTop + glyphSz};
                        px::drawIcon(dc, iconRc, icon, fg, 1.75f, iconAlpha);
                    }
                    if (labelW > 0) {
                        const int labelLeft = static_cast<int>(std::lround(leftF + slotF + gapF));
                        const RECT labelRc{labelLeft, itemRect.top, labelLeft + labelW, itemRect.bottom};
                        px::drawTextAlpha(dc, labelRc, label, fg, itemAlpha, labelFont,
                            DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                    }
                    return;
                }

                const int lineH = std::max(px::dpiScale(10, dpi), cachedRailLabelLineH_);
                const int lines = static_cast<int>(label.size());
                if (lines <= 0) return;
                const int gap = railIconGapPx(dpi);
                const float gapF = static_cast<float>(gap) * layoutT;
                const float textHF = static_cast<float>(lines * lineH);
                const float topF = static_cast<float>(cy) - (slotF + gapF + textHF) * 0.5f;
                if (glyphSz >= 2 && slotF > 0.5f) {
                    const int glyphTop = static_cast<int>(std::lround(
                        topF + slotF * 0.5f - static_cast<float>(glyphSz) * 0.5f));
                    const RECT iconRc{cx - glyphSz / 2, glyphTop, cx - glyphSz / 2 + glyphSz, glyphTop + glyphSz};
                    px::drawIcon(dc, iconRc, icon, fg, 1.75f, iconAlpha);
                }
                int lineTop = static_cast<int>(std::lround(topF + slotF + gapF));
                for (int i = 0; i < lines; ++i) {
                    const RECT lineRc{itemRect.left, lineTop, itemRect.right, lineTop + lineH};
                    px::drawTextAlpha(dc, lineRc, std::wstring_view(&label[static_cast<size_t>(i)], 1),
                        fg, itemAlpha, labelFont, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                    lineTop += lineH;
                }
            };

            const float themesReveal = railStaggerReveal(contentT, 0.0f);
            const float setReveal = railStaggerReveal(contentT, 0.18f);
            drawNavContent(themesRc, themesWeight, px::Icon::Wallpaper,
                tr(L"\u58C1\u7EB8", L"Themes"), themesReveal);
            drawNavContent(setRc, settingsWeight, px::Icon::Settings,
                tr(L"\u8BBE\u7F6E", L"Settings"), setReveal);
        }
    }

    const SIZE sz{railOverlayW_, railOverlayH_};
    railOverlayBuf_.presentLayered(railOverlay_, railOverlayScreenPos_, sz, 255);
    ReleaseDC(nullptr, screenDc);
}

LRESULT UiApp::handleRailOverlay(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        if (window_) KillTimer(window_, TIMER_RAIL_COLLAPSE);
        if (!railHovered_) {
            railHovered_ = true;
            setRailHoverExpanded(true);
        } else if (!railExpanded_) {
            setRailHoverExpanded(true);
        }
        const int nextHover = hitTestRailOverlay(x, y);
        if (nextHover != railOverlayHoverId_) {
            railOverlayHoverId_ = nextHover;
            railThemesHoverSpring_.target = (nextHover == static_cast<int>(ID_NAV_THEMES)) ? 1.0 : 0.0;
            railSettingsHoverSpring_.target = (nextHover == static_cast<int>(ID_NAV_SETTINGS)) ? 1.0 : 0.0;
            if (!railHoverAnimActive_) {
                railHoverAnimActive_ = true;
                railHoverAnimLastQpc_ = qpcNow();
            }
            ensureRailAnimTimer();
            renderRailOverlay();
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        railHovered_ = false;
        if (railOverlayHoverId_ != 0) {
            railOverlayHoverId_ = 0;
            railThemesHoverSpring_.target = 0.0;
            railSettingsHoverSpring_.target = 0.0;
            if (!railHoverAnimActive_) {
                railHoverAnimActive_ = true;
                railHoverAnimLastQpc_ = qpcNow();
            }
            ensureRailAnimTimer();
            renderRailOverlay();
        }
        if (window_ && railOverlayPressId_ == 0) {
            SetTimer(window_, TIMER_RAIL_COLLAPSE, 180, nullptr);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        if (window_) KillTimer(window_, TIMER_RAIL_COLLAPSE);
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        if (!railExpanded_) setRailHoverExpanded(true);
        const int hit = hitTestRailOverlay(x, y);
        if (hit != 0) {
            railOverlayPressId_ = hit;
            SetCapture(hwnd);
            renderRailOverlay();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const int wasPress = railOverlayPressId_;
        railOverlayPressId_ = 0;
        if (GetCapture() == hwnd) ReleaseCapture();
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        const int hit = hitTestRailOverlay(x, y);
        railOverlayHoverId_ = hit;
        renderRailOverlay();
        if (hit != 0 && hit == wasPress) {
            handleCommand(static_cast<UINT>(hit));
        }
        if (!railHovered_ && window_) {
            SetTimer(window_, TIMER_RAIL_COLLAPSE, 180, nullptr);
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (railOverlayPressId_ != 0) {
            railOverlayPressId_ = 0;
            renderRailOverlay();
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (window_) {
            SendMessageW(window_, WM_MOUSEWHEEL, wParam, lParam);
        }
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

void UiApp::ensureRailAnimTimer() {
    if (!window_ || (!railExpandAnimActive_ && !navAnimActive_ && !railHoverAnimActive_)) return;
    armAnimTimerIfNeeded(TIMER_RAIL_ANIM);
}

void UiApp::startRailExpandAnimation(double targetPos) {
    railExpandSpring_.target = std::clamp(targetPos, 0.0, 1.0);
    if (!window_ || !IsWindowVisible(window_) || IsIconic(window_)) {
        stopRailExpandAnimation(true);
        return;
    }
    if (railExpandSpring_.isSettled(0.002, 0.01)) {
        stopRailExpandAnimation(true);
        return;
    }
    if (!railExpandAnimActive_) {
        railExpandAnimActive_ = true;
        railExpandLastQpc_ = qpcNow();
        ensureRailAnimTimer();
    }
}

void UiApp::startNavAnimation(double targetPos) {
    navSpring_.target = std::clamp(targetPos, 0.0, 1.0);
    if (!window_ || !IsWindowVisible(window_) || IsIconic(window_) || !isRailVisuallyExpanded()) {
        stopNavAnimation(true);
        return;
    }
    if (navSpring_.isSettled(0.002, 0.01)) {
        stopNavAnimation(true);
        return;
    }
    if (!navAnimActive_) {
        navAnimActive_ = true;
        navAnimLastQpc_ = qpcNow();
        ensureRailAnimTimer();
    }
}

void UiApp::stopRailExpandAnimation(bool snapToTarget) {
    if (railExpandAnimActive_) {
        railExpandAnimActive_ = false;
        if (!navAnimActive_ && !railHoverAnimActive_ && window_) KillTimer(window_, TIMER_RAIL_ANIM);
    }
    if (snapToTarget) railExpandSpring_.snap(railExpandSpring_.target);
    else railExpandSpring_.vel = 0.0;
    if (window_ && IsWindowVisible(window_) && !IsIconic(window_)) {
        repositionRailOverlay();
    }
}

void UiApp::stopNavAnimation(bool snapToTarget) {
    if (navAnimActive_) {
        navAnimActive_ = false;
        if (!railExpandAnimActive_ && !railHoverAnimActive_ && window_) KillTimer(window_, TIMER_RAIL_ANIM);
    }
    if (snapToTarget) navSpring_.snap(navSpring_.target);
    else navSpring_.vel = 0.0;
    if (railOverlayShown_) renderRailOverlay();
}

void UiApp::stepRailAnimations() {
    bool anyActive = false;
    const LONGLONG now = qpcNow();

    if (railExpandAnimActive_) {
        const double dt = std::clamp(qpcSeconds(railExpandLastQpc_, now), 0.0005, 0.033);
        railExpandLastQpc_ = now;
        if (!stepSpringRespectingSystem(railExpandSpring_, dt, kRailExpandSpring, 0.002, 0.01)) {
            railExpandAnimActive_ = false;
        } else {
            anyActive = true;
        }
    }

    if (navAnimActive_) {
        const double dt = std::clamp(qpcSeconds(navAnimLastQpc_, now), 0.0005, 0.033);
        navAnimLastQpc_ = now;
        if (!stepSpringRespectingSystem(navSpring_, dt, kSegmentedSpring, 0.002, 0.01)) {
            navAnimActive_ = false;
        } else {
            anyActive = true;
        }
    }

    if (railHoverAnimActive_) {
        const double dt = std::clamp(qpcSeconds(railHoverAnimLastQpc_, now), 0.0005, 0.033);
        railHoverAnimLastQpc_ = now;
        bool hMoving = false;
        hMoving |= stepSpringRespectingSystem(railThemesHoverSpring_, dt, kHoverFadeSpring, 0.004, 0.015);
        hMoving |= stepSpringRespectingSystem(railSettingsHoverSpring_, dt, kHoverFadeSpring, 0.004, 0.015);
        if (!hMoving) {
            railHoverAnimActive_ = false;
        } else {
            anyActive = true;
        }
    }

    if (!anyActive && window_) {
        KillTimer(window_, TIMER_RAIL_ANIM);
    }
    if (window_ && IsWindowVisible(window_) && !IsIconic(window_)) {
        repositionRailOverlay();
    }
}

void UiApp::setRailPosition(RailPosition pos) {
    const int val = std::clamp(static_cast<int>(pos), 0, 2);
    if (cfg_.railPosition == val) return;
    settingsRailSegPrev_ = std::clamp(cfg_.railPosition, 0, 2);
    cfg_.railPosition = val;
    SaveConfig(cfg_);
    settingsRailSegSpring_.target = static_cast<double>(val);
    layout();
    repositionRailOverlay();
    if (toastVisible_) repositionToast(false);
    if (window_ && IsWindowVisible(window_) && !IsIconic(window_)) {
        ensureSettingsAnimTimer(true);
    } else {
        settingsRailSegSpring_.snap(static_cast<double>(val));
    }
    if (window_) InvalidateRect(window_, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// Floating Snackbar (toast_)
// ---------------------------------------------------------------------------
void UiApp::ensureToastWindow() {
    if (toast_ || !window_) return;
    if (!toastClassReg_) {
        WNDCLASSEXW tc{};
        tc.cbSize = sizeof(tc);
        tc.style = CS_HREDRAW | CS_VREDRAW;
        tc.lpfnWndProc = toastProc;
        tc.hInstance = instance_;
        tc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        tc.lpszClassName = kToastClass;
        RegisterClassExW(&tc);
        toastClassReg_ = true;
    }
    toast_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kToastClass, nullptr, WS_POPUP,
        0, 0, 1, 1, window_, nullptr, instance_, this);
    if (toast_) {
        const DWORD corner = kDwmCornerRound;
        const HRESULT cornerHr = DwmSetWindowAttribute(toast_, kDwmWindowCornerPreference, &corner, sizeof(corner));
        toastUsesDwmRound_ = SUCCEEDED(cornerHr);
        if (toastUsesDwmRound_) {
            const COLORREF borderCol = palette_.inverseSurface;
            DwmSetWindowAttribute(toast_, kDwmBorderColor, &borderCol, sizeof(borderCol));
        }
    }
}

void UiApp::repositionToast(bool updateSizeAndRegion) {
    if (!toastVisible_ || !toast_ || !window_ || IsIconic(window_)) return;
    const int dpi = px::windowDpi(window_);
    const int workW = std::max(160, workRight_ - workLeft_);

    if (updateSizeAndRegion || toastW_ <= 0 || toastH_ <= 0) {
        HDC tdc = GetDC(window_);
        const int msgW = tdc ? px::measureTextWidth(tdc, toastMessage_, uiSmallFont_) : px::dpiScale(140, dpi);
        if (tdc) ReleaseDC(window_, tdc);
        toastW_ = std::max(px::dpiScale(120, dpi), std::min(workW - px::dpiScale(24, dpi), msgW + px::dpiScale(64, dpi)));
        toastH_ = px::dpiScale(40, dpi);
        POINT pt{workLeft_ + (workW - toastW_) / 2, toastTopClientY(dpi)};
        ClientToScreen(window_, &pt);
        SetWindowPos(toast_, HWND_TOP, pt.x, pt.y, toastW_, toastH_, SWP_NOACTIVATE);
        if (!toastUsesDwmRound_) {
            const int diam = px::dpiScale(static_cast<int>(apple::kWin11DwmRadiusDp * 2.0f), dpi);
            HRGN rgn = CreateRoundRectRgn(0, 0, toastW_ + 1, toastH_ + 1, diam, diam);
            SetWindowRgn(toast_, rgn, TRUE);
        }
    } else {
        moveToastOnly();
    }
}

void UiApp::moveToastOnly() {
    if (!toastVisible_ || !toast_ || !window_ || IsIconic(window_) || toastW_ <= 0 || toastH_ <= 0) return;
    const int dpi = px::windowDpi(window_);
    const int workW = std::max(160, workRight_ - workLeft_);
    POINT pt{workLeft_ + (workW - toastW_) / 2, toastTopClientY(dpi)};
    ClientToScreen(window_, &pt);
    SetWindowPos(toast_, nullptr, pt.x, pt.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void UiApp::showToast(std::wstring_view message, UINT durationMs) {
    if (!window_) return;
    ensureToastWindow();
    if (!toast_) return;
    toastMessage_ = std::wstring(message);
    toastVisible_ = true;
    repositionToast(true);
    ShowWindow(toast_, SW_SHOWNOACTIVATE);
    InvalidateRect(toast_, nullptr, FALSE);
    UpdateWindow(toast_);
    KillTimer(window_, TIMER_TOAST);
    SetTimer(window_, TIMER_TOAST, std::max<UINT>(800, durationMs), nullptr);
}

void UiApp::hideToast() {
    toastVisible_ = false;
    if (window_) KillTimer(window_, TIMER_TOAST);
    if (toast_) ShowWindow(toast_, SW_HIDE);
}

LRESULT UiApp::handleToast(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC rawDc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        {
            px::DoubleBuffer buf(rawDc, rc);
            HDC dc = buf.dc();
            const int dpi = px::windowDpi(window_);
            const MaterialPalette& pal = renderPalette_;
            px::fillSolid(dc, rc, pal.inverseSurface);
            if (!toastUsesDwmRound_) {
                px::strokeRoundRect(dc, rc, px::dpiScaleF(apple::kWin11DwmRadiusDp, dpi),
                    blendColor(pal.inverseSurface, pal.inverseOnSurface, 0.22f), 1.0f);
            }
            const int padX = px::dpiScale(16, dpi);
            const int iconSz = px::dpiScale(16, dpi);
            const int cy = (rc.top + rc.bottom) / 2;
            RECT ir{rc.left + padX, cy - iconSz / 2, rc.left + padX + iconSz, cy + iconSz / 2};
            px::drawIcon(dc, ir, px::Icon::Check, pal.inversePrimary, 2.1f);
            RECT tr{ir.right + px::dpiScale(10, dpi), rc.top, rc.right - padX, rc.bottom};
            px::drawText(dc, tr, toastMessage_, pal.inverseOnSurface, uiSmallFont_,
                DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

// ---------------------------------------------------------------------------
// Page Transitions (Themes <-> Settings)
// ---------------------------------------------------------------------------
void UiApp::capturePageSnapshots() {
    if (!window_) return;
    RECT client{};
    GetClientRect(window_, &client);
    const int W = static_cast<int>(client.right);
    const int H = static_cast<int>(client.bottom);
    if (W <= 0 || H <= 0) return;

    const int dpi = px::windowDpi(window_);
    pageSnapClientW_ = W;
    pageSnapClientH_ = H;
    pageSnapRect_ = RECT{0, topBarRect_.bottom, W, H};

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return;

    const RECT snapArea = pageSnapRect_;
    const int pageH = snapArea.bottom - snapArea.top;
    if (pageH > 0) {
        capturingPageSnap_ = true;
        if (HDC dc = pageThemesSnap_.begin(screenDc, W, H, snapArea, acrylicBackdrop_)) {
            paintWindowBackdrop(dc, snapArea);
            layoutThemesPage(dpi);
            paintThemesPage(dc, dpi, snapArea);
            pageThemesSnap_.finish();
        }
        if (HDC dc = pageSettingsSnap_.begin(screenDc, W, H, snapArea, acrylicBackdrop_)) {
            paintWindowBackdrop(dc, snapArea);
            layoutSettingsPage(dpi);
            paintSettingsPage(dc, dpi, snapArea);
            pageSettingsSnap_.finish();
        }
        capturingPageSnap_ = false;
        pageSnapsValid_ = true;
    }
    ReleaseDC(nullptr, screenDc);
}

void UiApp::switchPage(UiPage target) {
    if (activePage_ == target) return;
    hoveredId_ = 0;
    pressedId_ = 0;
    hoveredCardIdx_ = -1;
    mainBtnHoverFade_.setActiveId(0, true);
    mainBtnPressFade_.setActiveId(0, true);
    themeCardHoverFade_.setActiveId(0, true);
    settingsHoverFade_.setActiveId(0, true);
    settingsPressFade_.setActiveId(0, true);

    const bool canAnimate = window_ && IsWindowVisible(window_) && !IsIconic(window_) &&
                            clientAreaAnimationsEnabled();
    if (subPageAnimActive_) stopSubPageAnimation(true);
    setFontSearchFocused(false);
    if (target == UiPage::Settings) {
        if (!autoStartStatusLoaded_) {
            refreshAutoStartStatusAsync();
        }
        if (window_) {
            SetTimer(window_, TIMER_EVICT_THUMBS, 3000, nullptr);
        }
    } else {
        if (window_) {
            KillTimer(window_, TIMER_EVICT_THUMBS);
        }
        releaseSystemFontCache();
    }
    if (canAnimate && !pageAnimActive_) {
        capturePageSnapshots();
    }

    activePage_ = target;
    layout();
    startNavAnimation(target == UiPage::Settings ? 1.0 : 0.0);

    if (canAnimate && pageSnapsValid_) {
        startPageAnimation(target == UiPage::Settings ? 1.0 : 0.0);
    } else {
        stopPageAnimation(true);
        if (window_) {
            InvalidateRect(window_, nullptr, FALSE);
            UpdateWindow(window_);
        }
    }
}

void UiApp::startPageAnimation(double targetPos) {
    pageSpring_.target = std::clamp(targetPos, 0.0, 1.0);
    if (!window_ || !IsWindowVisible(window_) || IsIconic(window_)) {
        stopPageAnimation(true);
        return;
    }
    if (pageSpring_.isSettled(0.003, 0.015)) {
        stopPageAnimation(true);
        return;
    }
    if (!pageAnimActive_) {
        pageAnimActive_ = true;
        pageAnimLastQpc_ = qpcNow();
        armAnimTimerIfNeeded(TIMER_PAGE_ANIM);
    }
}

void UiApp::stepPageAnimation() {
    if (!pageAnimActive_ || !window_) {
        stopPageAnimation(true);
        return;
    }
    if (!IsWindowVisible(window_) || IsIconic(window_)) {
        stopPageAnimation(true);
        return;
    }
    const LONGLONG now = qpcNow();
    const double dt = std::clamp(qpcSeconds(pageAnimLastQpc_, now), 0.0005, 0.033);
    pageAnimLastQpc_ = now;

    if (!stepSpringRespectingSystem(pageSpring_, dt, kPageTransitionSpring, 0.003, 0.015)) {
        stopPageAnimation(true);
        return;
    }
    InvalidateRect(window_, &pageSnapRect_, FALSE);
    if (!batchingFrame_) {
        UpdateWindow(window_);
    }
}

void UiApp::stopPageAnimation(bool snapToTarget) {
    if (pageAnimActive_) {
        pageAnimActive_ = false;
        if (window_) KillTimer(window_, TIMER_PAGE_ANIM);
    }
    if (snapToTarget) pageSpring_.snap(pageSpring_.target);
    else pageSpring_.vel = 0.0;
    pageThemesSnap_.reset();
    pageSettingsSnap_.reset();
    pageSnapClientW_ = 0;
    pageSnapClientH_ = 0;
    pageSnapsValid_ = false;
    if (window_ && IsWindow(window_)) {
        layout();
        InvalidateRect(window_, nullptr, FALSE);
    }
}

void UiApp::paintPageTransition(HDC dc, const RECT&, const RECT& dirty) {
    const int dpi = px::windowDpi(window_);
    const int pageW = static_cast<int>(pageSnapRect_.right - pageSnapRect_.left);
    const int pageH = static_cast<int>(pageSnapRect_.bottom - pageSnapRect_.top);
    if (pageW <= 0 || pageH <= 0 || !pageSnapsValid_) return;

    RECT clipRect{};
    if (!IntersectRect(&clipRect, &pageSnapRect_, &dirty)) return;

    const double t = std::clamp(pageSpring_.pos, 0.0, 1.0);
    const double slideY = std::clamp(static_cast<double>(pageH) * 0.045,
        static_cast<double>(px::dpiScale(20, dpi)),
        static_cast<double>(px::dpiScale(36, dpi)));

    const int themesOffsetY = -static_cast<int>(std::lround(slideY * t));
    const int settingsOffsetY = static_cast<int>(std::lround(slideY * (1.0 - t)));

    const double themesAlphaF = std::clamp((0.95 - t) / 0.80, 0.0, 1.0);
    const double settingsAlphaF = std::clamp((t - 0.05) / 0.80, 0.0, 1.0);
    const BYTE themesAlpha = static_cast<BYTE>(std::lround(themesAlphaF * 255.0));
    const BYTE settingsAlpha = static_cast<BYTE>(std::lround(settingsAlphaF * 255.0));

    auto drawThemes = [&]() {
        if (themesAlpha > 0) {
            pageThemesSnap_.compositeSubRectOnto(
                dc, clipRect,
                pageSnapRect_.left, pageSnapRect_.top + themesOffsetY,
                pageSnapRect_.left, pageSnapRect_.top,
                pageW, pageH, themesAlpha);
        }
    };
    auto drawSettings = [&]() {
        if (settingsAlpha > 0) {
            pageSettingsSnap_.compositeSubRectOnto(
                dc, clipRect,
                pageSnapRect_.left, pageSnapRect_.top + settingsOffsetY,
                pageSnapRect_.left, pageSnapRect_.top,
                pageW, pageH, settingsAlpha);
        }
    };

    if (pageSpring_.target > 0.5) {
        drawThemes();
        drawSettings();
    } else {
        drawSettings();
        drawThemes();
    }
}

// ---------------------------------------------------------------------------
// Command routing & IPC
// ---------------------------------------------------------------------------
void UiApp::notifyDaemonConfigChanged() {
    dw::SendIpcToDaemon(dw::IpcCmd::ReloadConfigAndApply, L"", 500);
}

void UiApp::handleCommand(UINT id) {
    if (id == ID_WIN_MIN) {
        if (window_) ShowWindow(window_, SW_MINIMIZE);
        return;
    }
    if (id == ID_WIN_MAX) {
        if (window_) ShowWindow(window_, IsZoomed(window_) ? SW_RESTORE : SW_MAXIMIZE);
        return;
    }
    if (id == ID_WIN_CLOSE) {
        if (window_) PostMessageW(window_, WM_CLOSE, 0, 0);
        return;
    }
    if (id == ID_NAV_THEMES) {
        switchPage(UiPage::Themes);
        return;
    }
    if (id == ID_NAV_SETTINGS) {
        switchPage(UiPage::Settings);
        return;
    }
    if (id == ID_BTN_OPEN_FOLDER) {
        openThemesFolder();
        return;
    }
    if (id == ID_BTN_ADD_THEME || id == ID_BTN_EMPTY_ADD) {
        openAddThemeDialog();
        return;
    }
    if (handleSettingsCommand(id)) {
        return;
    }
    if (id >= ID_CARD_RENAME_BASE && id < ID_CARD_RENAME_BASE + kMaxCardSpan) {
        openRenameThemeDialog(static_cast<int>(id - ID_CARD_RENAME_BASE));
        return;
    }
    if (id >= ID_CARD_DELETE_BASE && id < ID_CARD_DELETE_BASE + kMaxCardSpan) {
        confirmDeleteTheme(static_cast<int>(id - ID_CARD_DELETE_BASE));
        return;
    }
    if (id >= ID_CARD_BASE && id < ID_CARD_BASE + kMaxCardSpan) {
        selectTheme(static_cast<int>(id - ID_CARD_BASE));
        return;
    }
}

void UiApp::applyLaunchOptions(const UiLaunchOptions& opts) {
    if (opts.forcedHoverCard >= 0 && opts.forcedHoverCard < static_cast<int>(themes_.size())) {
        options_.forcedHoverCard = opts.forcedHoverCard;
        hoveredCardIdx_ = opts.forcedHoverCard;
        scrollThemeCardIntoView(opts.forcedHoverCard);
        invalidateWorkspace();
    }
    if (!opts.addThemeUiFolder.empty()) {
        openAddThemeDialog(opts.addThemeUiFolder);
    }
}

void UiApp::handleIpcCommand(const IpcMessage& msg) {
    switch (msg.cmd) {
    case IpcCmd::ShowUi: {
        if (window_) {
            if (IsIconic(window_)) ShowWindow(window_, SW_RESTORE);
            else if (!IsWindowVisible(window_)) ShowWindow(window_, SW_SHOW);
            SetForegroundWindow(window_);
            if (acrylicBackdrop_) {
                DefWindowProcW(window_, WM_NCACTIVATE, TRUE, 0);
            }
            repositionRailOverlay();
            if (!msg.payload.empty()) {
                UiLaunchOptions extra = options_;
                parseExtraArgsIntoOptions(msg.payload, extra);
                applyLaunchOptions(extra);
            }
        }
        break;
    }
    case IpcCmd::DaemonStateSync: {
        const Config prevCfg = cfg_;
        const bool prevNoTheme = cfg_.noTheme;
        cfg_ = LoadConfig();
        if (activePage_ == UiPage::Settings) {
            refreshAutoStartStatusAsync();
        } else {
            autoStartStatusLoaded_ = false;
            autoStartEngine_ = cfg_.startOnBoot ? AutoStartEngine::TaskScheduler : AutoStartEngine::None;
        }

        if (prevCfg.switchMode != cfg_.switchMode) {
            switchModeSegPrev_ = std::clamp(prevCfg.switchMode, 0, 1);
        }
        if (prevCfg.appearance != cfg_.appearance) {
            settingsThemeSegPrev_ = std::clamp(prevCfg.appearance, 0, 2);
        }
        if (prevCfg.backdropMode != cfg_.backdropMode) {
            settingsBackdropSegPrev_ = std::clamp(prevCfg.backdropMode, 0, 2);
        }
        if (prevCfg.language != cfg_.language) {
            langSegPrev_ = (prevCfg.language == AppLanguage::Chinese) ? 1
                         : ((prevCfg.language == AppLanguage::English) ? 2 : 0);
        }
        if (prevCfg.railPosition != cfg_.railPosition) {
            settingsRailSegPrev_ = std::clamp(prevCfg.railPosition, 0, 2);
        }

        const bool canAnimate = window_ && IsWindowVisible(window_) && !IsIconic(window_) &&
                                clientAreaAnimationsEnabled();
        syncSettingsSpringsFromConfig(!canAnimate);
        if (canAnimate) {
            ensureSettingsAnimTimer();
        }

        const int prevSelectedIdx = selectedThemeIdx_;
        reloadThemes(false);
        if (prevSelectedIdx != selectedThemeIdx_ || prevNoTheme != cfg_.noTheme) {
            syncThemeCardSelectFade(!canAnimate);
            if (canAnimate && activePage_ == UiPage::Themes) {
                ensureUiStateAnimTimer();
            }
        }

        const bool visualConfigChanged =
            prevCfg.appearance != cfg_.appearance ||
            prevCfg.backdropMode != cfg_.backdropMode ||
            prevCfg.accentIndex != cfg_.accentIndex ||
            prevCfg.language != cfg_.language ||
            prevCfg.chineseFont != cfg_.chineseFont ||
            prevCfg.englishFont != cfg_.englishFont ||
            prevCfg.railPosition != cfg_.railPosition;

        if (visualConfigChanged) {
            refreshThemeAndPalette(true);
        } else if (window_ && (prevNoTheme != cfg_.noTheme || prevSelectedIdx != selectedThemeIdx_ ||
                               prevCfg.autoSwitch != cfg_.autoSwitch || prevCfg.switchMode != cfg_.switchMode ||
                               prevCfg.startOnBoot != cfg_.startOnBoot || prevCfg.zeroResident != cfg_.zeroResident)) {
            if (activePage_ == UiPage::Settings) {
                layoutSettingsPage(px::windowDpi(window_));
            }
            invalidateWorkspace();
        }
        if (!prevNoTheme && cfg_.noTheme) {
            showToast(tr(L"\u68C0\u6D4B\u5230\u5916\u90E8\u4FEE\u6539\u58C1\u7EB8\uFF0C\u5DF2\u53D6\u6D88\u4E3B\u9898\u9009\u4E2D",
                         L"External wallpaper change detected; theme deselected"));
        }
        break;
    }
    case IpcCmd::QuitUi:
        saveWindowPlacement();
        if (window_) DestroyWindow(window_);
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// Win32 Window Procedures
// ---------------------------------------------------------------------------
LRESULT CALLBACK UiApp::wndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    UiApp* self = nullptr;
    if (message == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<UiApp*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->window_ = hwnd;
    } else {
        self = reinterpret_cast<UiApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    return self->handleMessage(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK UiApp::railOverlayProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    UiApp* self = nullptr;
    if (message == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<UiApp*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<UiApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    return self->handleRailOverlay(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK UiApp::toastProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    UiApp* self = nullptr;
    if (message == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<UiApp*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<UiApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    return self->handleToast(hwnd, message, wParam, lParam);
}

LRESULT UiApp::handleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCCALCSIZE: {
        if (wParam == TRUE) {
            auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            const int origTop = params->rgrc[0].top;
            const LRESULT defRes = DefWindowProcW(hwnd, message, wParam, lParam);
            if (defRes != 0) return defRes;
            if (IsZoomed(hwnd)) {
                const UINT dpi = static_cast<UINT>(px::windowDpi(hwnd));
                const int frameY = metricsForDpi(SM_CYSIZEFRAME, dpi) + metricsForDpi(SM_CXPADDEDBORDER, dpi);
                int top = origTop + frameY;
                HMONITOR mon = MonitorFromRect(&params->rgrc[0], MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (mon && GetMonitorInfoW(mon, &mi)) {
                    top = std::max(top, static_cast<int>(mi.rcWork.top));
                    if (mi.rcWork.left == mi.rcMonitor.left && mi.rcWork.top == mi.rcMonitor.top &&
                        mi.rcWork.right == mi.rcMonitor.right && mi.rcWork.bottom == mi.rcMonitor.bottom) {
                        APPBARDATA abd{};
                        abd.cbSize = sizeof(abd);
                        if ((SHAppBarMessage(ABM_GETSTATE, &abd) & ABS_AUTOHIDE) != 0) {
                            auto hasAutoHideAt = [&](UINT edge) -> bool {
                                APPBARDATA e{};
                                e.cbSize = sizeof(e);
                                e.uEdge = edge;
                                e.rc = mi.rcMonitor;
                                HWND tb = reinterpret_cast<HWND>(SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &e));
                                if (!tb) tb = reinterpret_cast<HWND>(SHAppBarMessage(ABM_GETAUTOHIDEBAR, &e));
                                return tb && MonitorFromWindow(tb, MONITOR_DEFAULTTONEAREST) == mon;
                            };
                            if (hasAutoHideAt(ABE_TOP)) top += 1;
                            else if (hasAutoHideAt(ABE_BOTTOM)) params->rgrc[0].bottom -= 1;
                            else if (hasAutoHideAt(ABE_LEFT)) params->rgrc[0].left += 1;
                            else if (hasAutoHideAt(ABE_RIGHT)) params->rgrc[0].right -= 1;
                        }
                    }
                }
                params->rgrc[0].top = top;
            } else {
                // Keep origTop (remove native caption), preserve native left/right/bottom resize border & shadow.
                params->rgrc[0].top = origTop;
            }
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    case WM_NCHITTEST: {
        const LRESULT defHit = DefWindowProcW(hwnd, message, wParam, lParam);
        const int dpi = px::windowDpi(hwnd);
        const bool zoomed = IsZoomed(hwnd) != FALSE;
        POINT clientPt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &clientPt);

        if (defHit != HTCLIENT) {
            if (!zoomed && (defHit == HTLEFT || defHit == HTRIGHT)) {
                const int cornerH = px::dpiScale(12, dpi);
                if (clientPt.y < cornerH) {
                    return defHit == HTLEFT ? HTTOPLEFT : HTTOPRIGHT;
                }
            }
            return defHit;
        }

        RECT client{};
        GetClientRect(hwnd, &client);
        const int cx = clientPt.x;
        const int cy = clientPt.y;

        if (!zoomed) {
            const bool overWinCtrlX = (winMinRect_.right > winMinRect_.left && cx >= winMinRect_.left);
            const int topResizeH = overWinCtrlX
                ? std::max(1, px::dpiScale(1, dpi))
                : px::dpiScale(5, dpi);
            const int cornerW = px::dpiScale(12, dpi);
            if (cy >= 0 && cy < topResizeH) {
                if (cx < cornerW) return HTTOPLEFT;
                if (cx >= client.right - cornerW) return HTTOPRIGHT;
                return HTTOP;
            }
        }

        if (cy >= 0 && cy < topBarRect_.bottom) {
            if (ptIn(windowControlHitRect(ID_WIN_MAX), cx, cy)) {
                return HTMAXBUTTON; // Win11 Snap Layouts
            }
            if (ptIn(windowControlHitRect(ID_WIN_MIN), cx, cy) ||
                ptIn(windowControlHitRect(ID_WIN_CLOSE), cx, cy)) {
                return HTCLIENT;
            }
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        const UINT dpi = static_cast<UINT>(px::windowDpi(hwnd));
        const int fx = metricsForDpi(SM_CXSIZEFRAME, dpi) + metricsForDpi(SM_CXPADDEDBORDER, dpi);
        const int fy = metricsForDpi(SM_CYSIZEFRAME, dpi) + metricsForDpi(SM_CXPADDEDBORDER, dpi);
        mmi->ptMinTrackSize.x = px::dpiScale(kMinClientWidthDp, static_cast<int>(dpi)) + fx * 2;
        mmi->ptMinTrackSize.y = px::dpiScale(kMinClientHeightDp, static_cast<int>(dpi)) + fy;
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_NCACTIVATE:
        windowActive_ = (wParam != FALSE);
        invalidateTopBar();
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_ACTIVATE:
        windowActive_ = (LOWORD(wParam) != WA_INACTIVE);
        if (!windowActive_) {
            setRailHoverExpanded(false);
            if (hoveredId_ == static_cast<int>(ID_WIN_MIN) ||
                hoveredId_ == static_cast<int>(ID_WIN_MAX) ||
                hoveredId_ == static_cast<int>(ID_WIN_CLOSE)) {
                hoveredId_ = 0;
            }
            if (pressedId_ == static_cast<int>(ID_WIN_MIN) ||
                pressedId_ == static_cast<int>(ID_WIN_MAX) ||
                pressedId_ == static_cast<int>(ID_WIN_CLOSE)) {
                pressedId_ = 0;
            }
            winBtnHoverFade_.setActiveId(0);
            winBtnPressFade_.setActiveId(0);
            ensureUiStateAnimTimer();
        } else if (acrylicBackdrop_) {
            DefWindowProcW(hwnd, WM_NCACTIVATE, TRUE, 0);
        }
        invalidateTopBar();
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_NCMOUSEMOVE: {
        if (wParam == HTMAXBUTTON) {
            if (hoveredId_ != static_cast<int>(ID_WIN_MAX)) {
                const int oldHover = hoveredId_;
                hoveredId_ = static_cast<int>(ID_WIN_MAX);
                winBtnHoverFade_.setActiveId(hoveredId_);
                ensureUiStateAnimTimer();
                invalidateMainItem(oldHover);
                invalidateMainItem(hoveredId_);
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE | TME_NONCLIENT, hwnd, 0};
            TrackMouseEvent(&tme);
            return 0;
        }
        if (hoveredId_ != 0) {
            const int oldHover = hoveredId_;
            hoveredId_ = 0;
            winBtnHoverFade_.setActiveId(0);
            ensureUiStateAnimTimer();
            invalidateMainItem(oldHover);
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    case WM_NCMOUSELEAVE:
        if (hoveredId_ == static_cast<int>(ID_WIN_MAX) || pressedId_ == static_cast<int>(ID_WIN_MAX)) {
            if (hoveredId_ == static_cast<int>(ID_WIN_MAX)) hoveredId_ = 0;
            if (pressedId_ == static_cast<int>(ID_WIN_MAX)) pressedId_ = 0;
            winBtnHoverFade_.setActiveId(0);
            winBtnPressFade_.setActiveId(0);
            ensureUiStateAnimTimer();
            invalidateMainItem(static_cast<int>(ID_WIN_MAX));
        }
        return 0;

    case WM_NCLBUTTONDOWN:
        if (wParam == HTMAXBUTTON) {
            const int prevPress = pressedId_;
            pressedId_ = static_cast<int>(ID_WIN_MAX);
            winBtnPressFade_.setActiveId(pressedId_);
            ensureUiStateAnimTimer();
            invalidateMainItem(prevPress);
            invalidateMainItem(pressedId_);
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_NCLBUTTONUP:
        if (wParam == HTMAXBUTTON) {
            const bool wasPressed = (pressedId_ == static_cast<int>(ID_WIN_MAX));
            pressedId_ = 0;
            winBtnPressFade_.setActiveId(0);
            ensureUiStateAnimTimer();
            invalidateMainItem(static_cast<int>(ID_WIN_MAX));
            if (wasPressed) handleCommand(ID_WIN_MAX);
            return 0;
        }
        if (pressedId_ == static_cast<int>(ID_WIN_MAX)) {
            pressedId_ = 0;
            winBtnPressFade_.setActiveId(0);
            ensureUiStateAnimTimer();
            invalidateMainItem(static_cast<int>(ID_WIN_MAX));
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_NCLBUTTONDBLCLK:
        if (wParam == HTMAXBUTTON) return 0;
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_NCRBUTTONDOWN:
        if (wParam == HTCAPTION) return 0;
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_NCRBUTTONUP:
        if (wParam == HTCAPTION) {
            const bool zoomed = IsZoomed(hwnd) != FALSE;
            const std::vector<PixelMenuItem> items = {
                {ID_WIN_MAX, zoomed ? tr(L"\u8FD8\u539F", L"Restore") : tr(L"\u6700\u5927\u5316", L"Maximize"),
                    {}, true, zoomed ? px::Icon::Restore : px::Icon::Maximize},
                {ID_WIN_MIN, tr(L"\u6700\u5C0F\u5316", L"Minimize"), {}, true, px::Icon::Minimize},
                {0, {}, {}, false, px::Icon::None},
                {ID_WIN_CLOSE, tr(L"\u5173\u95ED", L"Close"), L"Alt+F4", true, px::Icon::Close},
            };
            const UINT cmd = showPixelMenu(hwnd, instance_, palette_,
                GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), items);
            if (cmd != 0) handleCommand(cmd);
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_ENTERSIZEMOVE:
        inSizeMove_ = true;
        lastSizeBenchQpc_ = 0;
        return 0;

    case WM_EXITSIZEMOVE:
        inSizeMove_ = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_SIZE:
        if (pageAnimActive_) stopPageAnimation(true);
        if (subPageAnimActive_) stopSubPageAnimation(true);
        if (railExpandAnimActive_) stopRailExpandAnimation(true);
        if (wParam != SIZE_MINIMIZED && options_.frameBench) {
            const LONGLONG now = qpcNow();
            if (lastSizeBenchQpc_ != 0) {
                const double dtMs = qpcSeconds(lastSizeBenchQpc_, now) * 1000.0;
                if (dtMs > 0.0 && dtMs < 5000.0) {
                    sizeIntervalMs_.push_back(dtMs);
                }
            }
            lastSizeBenchQpc_ = now;
        }
        if (wParam == SIZE_MINIMIZED) {
            wasMinimized_ = true;
            if (toast_ && IsWindowVisible(toast_)) ShowWindow(toast_, SW_HIDE);
            if (railOverlay_ && IsWindowVisible(railOverlay_)) ShowWindow(railOverlay_, SW_HIDE);
            railOverlayShown_ = false;
            mainBuffer_.reset();
            railOverlayBuf_.reset();
            pageThemesSnap_.reset();
            pageSettingsSnap_.reset();
            pageSnapClientW_ = 0;
            pageSnapClientH_ = 0;
            pageSnapsValid_ = false;
            settingsRootSnap_.reset();
            settingsSubSnap_.reset();
            settingsSnapsValid_ = false;
            px::releaseThreadTextScratch();
            clearThumbs();
            releaseSystemFontCache();
            HeapCompact(GetProcessHeap(), 0);
            SetProcessWorkingSetSizeEx(GetCurrentProcess(),
                                       static_cast<SIZE_T>(-1),
                                       static_cast<SIZE_T>(-1),
                                       0);
        } else {
            wasMinimized_ = false;
            layout();
            if (IsWindowVisible(hwnd)) {
                repositionRailOverlay();
                if (toastVisible_) {
                    if (toast_ && !IsWindowVisible(toast_)) ShowWindow(toast_, SW_SHOWNOACTIVATE);
                    repositionToast(false);
                }
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_MOVE: {
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        if (mon != lastMonitor_) {
            lastMonitor_ = mon;
            invalidateDisplayRefreshCache();
        }
        if (toastVisible_) moveToastOnly();
        moveRailOverlayOnly();
        return 0;
    }

    case WM_DPICHANGED: {
        invalidateDisplayRefreshCache();
        if (pageAnimActive_) stopPageAnimation(true);
        if (subPageAnimActive_) stopSubPageAnimation(true);
        if (railExpandAnimActive_) stopRailExpandAnimation(true);
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        createFonts(HIWORD(wParam));
        loadAppIcons(HIWORD(wParam));
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
            suggested->right - suggested->left, suggested->bottom - suggested->top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        layout();
        if (toastVisible_) repositionToast(true);
        repositionRailOverlay();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_PAINT: {
        const LONGLONG t0 = options_.frameBench ? qpcNow() : 0;
        HRGN updateRgn = CreateRectRgn(0, 0, 0, 0);
        const int rgnType = updateRgn ? GetUpdateRgn(hwnd, updateRgn, FALSE) : ERROR;
        PAINTSTRUCT paint{};
        HDC rawDc = BeginPaint(hwnd, &paint);
        RECT client{};
        GetClientRect(hwnd, &client);
        const RECT dirty = paint.rcPaint;
        if (dirty.right > dirty.left && dirty.bottom > dirty.top &&
            client.right > 0 && client.bottom > 0) {
            HDC dc = mainBuffer_.begin(rawDc, client.right, client.bottom, dirty, acrylicBackdrop_,
                rgnType == COMPLEXREGION ? updateRgn : nullptr);
            paintMain(dc, client, dirty);
            mainBuffer_.present(rawDc, dirty, !acrylicBackdrop_);
        }
        if (updateRgn) DeleteObject(updateRgn);
        EndPaint(hwnd, &paint);
        if (options_.frameBench) {
            const double ms = qpcSeconds(t0, qpcNow()) * 1000.0;
            paintFrameMs_.push_back(ms);
        }
        return 0;
    }

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (activePage_ == UiPage::Settings && settingsSubPage_ == SettingsSubPage::Fonts &&
                ptIn(settingsFontSearchRect_, pt.x, pt.y) && !ptIn(settingsFontSearchClearRect_, pt.x, pt.y)) {
                SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                return TRUE;
            }
            bool hand = (hoveredId_ != 0) || (hoveredCardIdx_ >= 0 && activePage_ == UiPage::Themes);
            if (!hand && ptIn(wsScrollThumbRect_, pt.x, pt.y)) {
                hand = true;
            }
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        handleMainMouseMove(x, y);
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }

    case WM_MOUSELEAVE:
        if (hoveredId_ != 0 || hoveredCardIdx_ >= 0 || wsScrollHovered_ || wsScrollThumbHovered_) {
            hoveredId_ = 0;
            if (options_.forcedHoverCard < 0 && hoveredCardIdx_ >= 0) {
                hoveredCardIdx_ = -1;
            }
            wsScrollHovered_ = false;
            wsScrollThumbHovered_ = false;
            winBtnHoverFade_.setActiveId(0);
            mainBtnHoverFade_.setActiveId(0);
            themeCardHoverFade_.setActiveId(options_.forcedHoverCard >= 0 ? (options_.forcedHoverCard + 1) : 0);
            ensureUiStateAnimTimer();
            settingsHoverFade_.setActiveId(0);
            if (activePage_ == UiPage::Settings) {
                ensureSettingsAnimTimer();
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN:
        handleMainLButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_LBUTTONUP:
        handleMainLButtonUp(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_RBUTTONUP: {
        POINT clientPt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        handleMainRButtonUp(clientPt.x, clientPt.y);
        return 0;
    }

    case WM_CAPTURECHANGED:
        draggingWsScroll_ = false;
        fontSearchSelecting_ = false;
        if (pressedId_ != 0) {
            pressedId_ = 0;
            winBtnPressFade_.setActiveId(0);
            mainBtnPressFade_.setActiveId(0);
            ensureUiStateAnimTimer();
            settingsPressFade_.setActiveId(0);
            if (activePage_ == UiPage::Settings) {
                ensureSettingsAnimTimer();
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_XBUTTONUP:
        if (HIWORD(wParam) == XBUTTON1 &&
            activePage_ == UiPage::Settings &&
            settingsSubPage_ != SettingsSubPage::Root) {
            setSettingsSubPage(SettingsSubPage::Root);
            return TRUE;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_IME_STARTCOMPOSITION:
        if (activePage_ == UiPage::Settings && settingsSubPage_ == SettingsSubPage::Fonts && fontSearchFocused_) {
            HDC dc = GetDC(hwnd);
            fontSearchEdit_.updateImePosition(hwnd, settingsFontSearchRect_, dc, uiSmallFont_, px::windowDpi(hwnd));
            if (dc) ReleaseDC(hwnd, dc);
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_IME_COMPOSITION:
        if (activePage_ == UiPage::Settings && settingsSubPage_ == SettingsSubPage::Fonts && fontSearchFocused_) {
            fontSearchEdit_.handleImeComposition(hwnd, lParam);
            fontSearchEdit_.caretOn = true;
            settingsScrollY_ = 0;
            settingsSmoothCurY_ = 0.0;
            settingsSmoothTargetY_ = 0.0;
            layoutSettingsPage(px::windowDpi(hwnd));
            HDC dc = GetDC(hwnd);
            fontSearchEdit_.updateImePosition(hwnd, settingsFontSearchRect_, dc, uiSmallFont_, px::windowDpi(hwnd));
            if (dc) ReleaseDC(hwnd, dc);
            invalidateWorkspace();
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_IME_ENDCOMPOSITION:
        if (activePage_ == UiPage::Settings && settingsSubPage_ == SettingsSubPage::Fonts && fontSearchFocused_) {
            fontSearchEdit_.preedit.clear();
            invalidateWorkspace();
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_CHAR:
        if (activePage_ == UiPage::Settings && settingsSubPage_ == SettingsSubPage::Fonts &&
            fontSearchFocused_ && (GetKeyState(VK_CONTROL) & 0x8000) == 0) {
            if (fontSearchEdit_.handleChar(static_cast<wchar_t>(wParam))) {
                fontSearchEdit_.caretOn = true;
                settingsScrollY_ = 0;
                settingsSmoothCurY_ = 0.0;
                settingsSmoothTargetY_ = 0.0;
                layoutSettingsPage(px::windowDpi(hwnd));
                invalidateWorkspace();
            }
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_KEYDOWN:
        if (activePage_ == UiPage::Settings && settingsSubPage_ == SettingsSubPage::Fonts && fontSearchFocused_) {
            if (wParam == VK_ESCAPE) {
                setFontSearchFocused(false);
                InvalidateRect(hwnd, &settingsFontSearchRect_, FALSE);
                return 0;
            }
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (fontSearchEdit_.handleKeyDown(wParam, shift, ctrl, hwnd)) {
                fontSearchEdit_.caretOn = true;
                settingsScrollY_ = 0;
                settingsSmoothCurY_ = 0.0;
                settingsSmoothTargetY_ = 0.0;
                layoutSettingsPage(px::windowDpi(hwnd));
                HDC dc = GetDC(hwnd);
                fontSearchEdit_.updateImePosition(hwnd, settingsFontSearchRect_, dc, uiSmallFont_, px::windowDpi(hwnd));
                if (dc) ReleaseDC(hwnd, dc);
                invalidateWorkspace();
            } else if (ctrl && (wParam == 'A' || wParam == 'C')) {
                InvalidateRect(hwnd, &settingsFontSearchRect_, FALSE);
            }
            return 0;
        }
        if (wParam == VK_ESCAPE && activePage_ == UiPage::Settings && settingsSubPage_ != SettingsSubPage::Root) {
            setSettingsSubPage(SettingsSubPage::Root);
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);

    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);
        handleMainWheel(GET_WHEEL_DELTA_WPARAM(wParam), pt.x, pt.y);
        return 0;
    }

    case WM_DROPFILES: {
        HDROP drop = reinterpret_cast<HDROP>(wParam);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            const UINT len = DragQueryFileW(drop, i, nullptr, 0);
            if (len == 0) continue;
            std::wstring path(static_cast<size_t>(len) + 1, L'\0');
            DragQueryFileW(drop, i, path.data(), len + 1);
            path.resize(len);
            const DWORD attrs = GetFileAttributesW(path.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
                openAddThemeDialog(path);
                break;
            }
        }
        DragFinish(drop);
        return 0;
    }

    case WM_TIMER:
        switch (wParam) {
        case TIMER_TOAST:
            hideToast();
            return 0;
        case TIMER_RAIL_COLLAPSE:
            KillTimer(hwnd, TIMER_RAIL_COLLAPSE);
            if (!railHovered_ && railOverlayPressId_ == 0) {
                setRailHoverExpanded(false);
            }
            return 0;
        case TIMER_RAIL_ANIM:
            stepRailAnimations();
            return 0;
        case TIMER_PAGE_ANIM:
            stepPageAnimation();
            return 0;
        case TIMER_WS_SCROLL_ANIM:
            stepWorkspaceScrollAnim();
            return 0;
        case TIMER_WS_SCROLL_SMOOTH:
            stepThemesSmoothScroll();
            return 0;
        case TIMER_EVICT_THUMBS:
            KillTimer(hwnd, TIMER_EVICT_THUMBS);
            if (activePage_ != UiPage::Themes) {
                clearThumbs();
            }
            return 0;
        case TIMER_SETTINGS_SEG:
            stepSettingsAnimations();
            return 0;
        case TIMER_SETTINGS_SUBPAGE:
            stepSubPageAnimation();
            return 0;
        case TIMER_SETTINGS_SCROLL_SMOOTH:
            stepSettingsSmoothScroll();
            return 0;
        case TIMER_UI_STATE_ANIM:
            stepUiStateAnimations();
            return 0;
        case TIMER_FONT_SEARCH_CARET:
            if (activePage_ == UiPage::Settings && settingsSubPage_ == SettingsSubPage::Fonts && fontSearchFocused_) {
                fontSearchEdit_.caretOn = !fontSearchEdit_.caretOn;
                InvalidateRect(hwnd, &settingsFontSearchRect_, FALSE);
            } else {
                KillTimer(hwnd, TIMER_FONT_SEARCH_CARET);
            }
            return 0;
        default:
            return 0;
        }

    case WM_THUMB_READY:
        onThumbsReady();
        return 0;

    case WM_AUTOSTART_READY:
        autoStartEngine_ = static_cast<AutoStartEngine>(wParam);
        autoStartStatusLoaded_ = true;
        if (activePage_ == UiPage::Settings && settingsSubPage_ == SettingsSubPage::Root) {
            InvalidateRect(hwnd, &settingsBootRowRect_, FALSE);
        }
        return 0;

    case WM_DISPLAYCHANGE:
        invalidateDisplayRefreshCache();
        return 0;

    case WM_SETTINGCHANGE:
        refreshClientAreaAnimationsCache();
        refreshThemeAndPalette(true);
        return 0;

    case WM_DWMCOMPOSITIONCHANGED:
        applyDwmAttributes(true);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_DWMCOLORIZATIONCOLORCHANGED:
        refreshThemeAndPalette(true);
        return 0;

    case WM_FONTCHANGE:
        invalidateSystemFontCache();
        createFonts(px::windowDpi(hwnd));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_COPYDATA: {
        const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        IpcMessage msg{};
        if (ParseIpcCopyData(cds, msg)) {
            handleIpcCommand(msg);
            return dw::kIpcAck;
        }
        return 0;
    }

    case WM_APP + 1:
        handleIpcCommand(IpcMessage{IpcCmd::ShowUi, L""});
        return 0;

    case WM_APP + 2:
        handleIpcCommand(IpcMessage{IpcCmd::QuitUi, L""});
        return 0;

    case WM_CLOSE:
        saveWindowPlacement();
        if (!cfg_.minimizeToTray) {
            dw::SendIpcToDaemon(dw::IpcCmd::QuitDaemon, L"", 500);
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (options_.frameBench && !paintFrameMs_.empty()) {
            emitFrameBenchReport();
        }
        autoStartQueryCancelled_.store(true, std::memory_order_release);
        if (autoStartQueryThread_.joinable()) {
            autoStartQueryThread_.join();
        }
        thumbLoader_.stop();
        clearThumbs();
        if (railOverlay_ && IsWindow(railOverlay_)) {
            DestroyWindow(railOverlay_);
            railOverlay_ = nullptr;
        }
        if (toast_ && IsWindow(toast_)) {
            DestroyWindow(toast_);
            toast_ = nullptr;
        }
        window_ = nullptr;
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

} // namespace dw
