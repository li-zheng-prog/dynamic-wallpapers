// ============================================================================
// ui_app.h - Main window shell, Material You state, theme library & navigation.
// ============================================================================
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "autostart.h"
#include "core.h"
#include "ipc.h"
#include "thumbs.h"
#include "ui_dialogs.h"
#include "ui_kit/font_catalog.h"
#include "ui_kit/material_theme.h"
#include "ui_kit/pixel_draw.h"
#include "ui_kit/spring_anim.h"

namespace Gdiplus {
class Bitmap;
}

namespace dw {

// Command-line launch and diagnostic options for DynamicWallpapersUI.exe.
struct UiLaunchOptions {
    bool showOnStart = true;
    bool forceSolidBackdrop = false;   // --solid, --opaque, --no-acrylic
    bool forceMicaBackdrop = false;    // --mica
    bool forceAcrylicBackdrop = false; // --acrylic
    bool simulateWin10 = false;        // --win10 (test/override: force Windows 10 behavior)
    int simulateHour = -1;             // --simulate-hour=N
    int forcedHoverCard = -1;          // --hover-card=N
    std::wstring addThemeUiFolder;     // --add-theme-ui=<folder>
    bool frameBench = false;           // DW_FRAME_BENCH=1
};

// Primary workspace views reachable from the floating navigation rail.
enum class UiPage : int {
    Themes = 0,
    Settings = 1,
};

// Sub-views inside the Settings page.
enum class SettingsSubPage : int {
    Root = 0,
    Palette = 1,
    Fonts = 2,
};

// Switch spring animation state (position + kinetic press stretch).
struct SwitchAnimState {
    SpringState pos{};
    SpringState press{};
};

// Zero-allocation tracker for smooth hover/press/selection fade-in & fade-out across control IDs.
struct ControlFadeGroup {
    struct Slot {
        int id = 0;
        SpringState spring{};
    };
    static constexpr size_t kMaxSlots = 6;
    std::array<Slot, kMaxSlots> slots{};

    void setActiveId(int id, bool snap = false) {
        if (snap) {
            for (auto& s : slots) {
                s.id = 0;
                s.spring.snap(0.0);
            }
            if (id != 0) {
                slots[0].id = id;
                slots[0].spring.snap(1.0);
            }
            return;
        }
        bool found = (id == 0);
        for (auto& s : slots) {
            if (s.id == id && id != 0) {
                s.spring.target = 1.0;
                found = true;
            } else if (s.id != 0) {
                s.spring.target = 0.0;
            }
        }
        if (!found) {
            size_t pick = 0;
            double minPos = 2.0;
            for (size_t i = 0; i < kMaxSlots; ++i) {
                if (slots[i].id == 0) {
                    pick = i;
                    break;
                }
                if (slots[i].spring.pos < minPos) {
                    minPos = slots[i].spring.pos;
                    pick = i;
                }
            }
            slots[pick].id = id;
            slots[pick].spring.snap(0.0);
            slots[pick].spring.target = 1.0;
        }
    }

    float valueFor(int id) const {
        if (id == 0) return 0.0f;
        for (const auto& s : slots) {
            if (s.id == id) {
                return std::clamp(static_cast<float>(s.spring.pos), 0.0f, 1.0f);
            }
        }
        return 0.0f;
    }

    bool hasActiveMotion() const {
        for (const auto& s : slots) {
            if (s.id != 0 && !s.spring.isSettled(0.004, 0.015)) return true;
        }
        return false;
    }

    bool step(double dt, const SpringParams& params, std::vector<int>* touchedIds = nullptr) {
        bool moving = false;
        for (auto& s : slots) {
            if (s.id == 0) continue;
            const double before = s.spring.pos;
            const bool m = stepSpringRespectingSystem(s.spring, dt, params, 0.004, 0.015);
            if (m || std::abs(s.spring.pos - before) > 1e-4) {
                if (touchedIds) touchedIds->push_back(s.id);
            }
            if (m) {
                moving = true;
            } else if (s.spring.target <= 0.0 && s.spring.pos <= 0.004) {
                s.id = 0;
                s.spring.snap(0.0);
            }
        }
        return moving;
    }
};

// Cached hit-testing and paint geometry for a single font list row.
struct FontRowLayout {
    UINT id = 0;
    std::wstring familyName;
    std::wstring displayName;
    std::wstring subLabel;
    bool selected = false;
    RECT rowRect{};
};

// Owns decoded PBGRA pixels and a zero-copy Gdiplus::Bitmap wrapper.
// Member declaration order ensures bitmap is destroyed before pixels.
struct ThumbImage {
    UINT width = 0;
    UINT height = 0;
    std::vector<BYTE> pixels;
    std::unique_ptr<Gdiplus::Bitmap> bitmap;

    ThumbImage() = default;
    ~ThumbImage();
    ThumbImage(const ThumbImage&) = delete;
    ThumbImage& operator=(const ThumbImage&) = delete;

    static std::unique_ptr<ThumbImage> fromResult(ThumbResult&& result);
};

// Per-theme thumbnail state (single pre-composited card bitmap + viewport LRU eviction).
struct ThemeCardSlot {
    std::unique_ptr<ThumbImage> compositeImg;
    UINT targetW = 0;
    UINT targetH = 0;
    UINT requestedW = 0;
    UINT requestedH = 0;
    bool requested = false;
    bool failed = false;
};

// Cached hit-testing and paint geometry for a single theme grid card.
struct ThemeCardLayout {
    int themeIndex = -1;
    RECT cardRect{};
    RECT thumbRect{};
    RECT titleRect{};
    RECT renameBtnRect{};
    RECT deleteBtnRect{};
};

// Main frameless window controller for DynamicWallpapersUI.exe.
class UiApp {
public:
    UiApp(HINSTANCE instance, UiLaunchOptions options = {});
    ~UiApp();
    UiApp(const UiApp&) = delete;
    UiApp& operator=(const UiApp&) = delete;

    // Create window, show, and run the Win32 message loop.
    int run(int showCmd = SW_SHOWNORMAL);

    // Deterministic creation hook for automated tests without entering GetMessage loop.
    bool createWindowOnly(int showCmd = SW_SHOWNORMAL);

    // Public inspection & benchmark hooks (used by M4 automated tests).
    HWND hwnd() const { return window_; }
    HWND railOverlayHwnd() const { return railOverlay_; }
    HWND toastHwnd() const { return toast_; }
    bool inSizeMove() const { return inSizeMove_; }
    bool acrylicBackdrop() const { return acrylicBackdrop_; }
    bool windowMaterialSupported() const;
    UiPage activePage() const { return activePage_; }
    const Config& config() const { return cfg_; }
    const MaterialPalette& palette() const { return palette_; }
    const std::vector<ThemeInfo>& themes() const { return themes_; }

    void switchPage(UiPage target);
    void setRailPosition(RailPosition pos);
    void setRailHoverExpanded(bool expanded);
    void showToast(std::wstring_view message, UINT durationMs = 2400);
    void hideToast();

    const std::vector<double>& paintFrameMs() const { return paintFrameMs_; }
    const std::vector<double>& sizeIntervalMs() const { return sizeIntervalMs_; }
    void clearFrameBenchStats() {
        paintFrameMs_.clear();
        sizeIntervalMs_.clear();
        lastSizeBenchQpc_ = 0;
    }
    void clearPaintFrameStats() { clearFrameBenchStats(); }
    void setFrameBenchEnabled(bool on) { options_.frameBench = on; }
    SettingsSubPage settingsSubPage() const { return settingsSubPage_; }
    void openSettingsSubPageForTest(SettingsSubPage subPage) { setSettingsSubPage(subPage); }
    void setAccentIndexForTest(int idx);
    void triggerCommandForTest(UINT id) { handleCommand(id); }
    bool settingsAnimActive() const { return settingsSegAnimActive_; }
    bool uiStateAnimActive() const { return uiStateAnimActive_; }
    double settingsThemeSegPos() const { return settingsThemeSegSpring_.pos; }
    double settingsBackdropSegPos() const { return settingsBackdropSegSpring_.pos; }
    double langSegPos() const { return langSegSpring_.pos; }
    double switchModeSegPos() const { return switchModeSegSpring_.pos; }
    double swatchSelectPosForTest(size_t idx) const {
        return (idx < kAccentPresetCount) ? swatchSelectSprings_[idx].pos : 0.0;
    }
    double paletteFadePosForTest() const { return paletteFadeSpring_.pos; }

    RECT winMinRect() const { return winMinRect_; }
    RECT winMaxRect() const { return winMaxRect_; }
    RECT winCloseRect() const { return winCloseRect_; }
    RECT topBarRect() const { return topBarRect_; }
    RECT logoRect() const { return logoRect_; }
    RECT titleRect() const { return titleRect_; }
    RECT settingsBackdropSegRect() const { return settingsBackdropSegRect_; }
    RECT workspaceCardRect() const { return workspaceCardRect_; }
    int cardsTop() const { return cardsTop_; }
    RECT railCurCardRect() const { return railCurCardRect_; }
    RECT railExpandedRect() const { return railExpandedRect_; }

private:
    struct ComGuard {
        ComGuard();
        ~ComGuard();
        ComGuard(const ComGuard&) = delete;
        ComGuard& operator=(const ComGuard&) = delete;
        bool initialized = false;
    };

    struct HitItem {
        UINT id = 0;
        RECT rect{};
    };

    // Destruction order is critical: ComGuard -> GraphicsSession -> GDI+ Bitmaps -> ThumbLoader stopped first.
    ComGuard com_;
    px::GraphicsSession graphics_;
    HINSTANCE instance_ = nullptr;
    UiLaunchOptions options_;

    HWND window_ = nullptr;
    HWND railOverlay_ = nullptr;
    HWND toast_ = nullptr;
    bool mainClassReg_ = false;
    bool railClassReg_ = false;
    bool toastClassReg_ = false;

    HFONT displayFont_ = nullptr;
    HFONT titleFont_ = nullptr;
    HFONT uiFont_ = nullptr;
    HFONT uiMediumFont_ = nullptr;
    HFONT uiSmallFont_ = nullptr;
    HFONT uiSmallBoldFont_ = nullptr;
    HFONT uiCaptionFont_ = nullptr;
    HFONT uiMicroFont_ = nullptr;

    HICON iconLarge_ = nullptr;
    HICON iconSmall_ = nullptr;
    UINT loadedIconDpi_ = 0;
    std::unique_ptr<Gdiplus::Bitmap> logoBitmap_;

    Config cfg_{};
    ResolvedFonts resolvedFonts_{};
    MaterialPalette palette_{};
    MaterialPalette paletteFrom_{};
    MaterialPalette renderPalette_{};
    SpringState paletteFadeSpring_{};
    UiLanguage lang_ = UiLanguage::English;

    std::vector<ThemeInfo> themes_;
    std::vector<ThemeCardSlot> thumbSlots_;
    std::vector<ThemeCardLayout> cardLayouts_;
    ThumbLoader thumbLoader_;
    size_t thumbGeneration_ = 1;
    int selectedThemeIdx_ = -1;

    bool acrylicBackdrop_ = false;
    bool micaLegacyApplied_ = false;
    bool dwmApplied_ = false;
    bool appliedDwmDark_ = false;
    int appliedDwmBackdrop_ = -1;
    bool inSizeMove_ = false;
    bool windowActive_ = true;
    bool wasMinimized_ = false;
    bool compactLayout_ = false;
    bool layoutDirty_ = true;
    bool inRunLoop_ = false;
    bool batchingFrame_ = false;
    HMONITOR lastMonitor_ = nullptr;
    int cachedThemesBtnDpi_ = 0;
    bool cachedThemesBtnEng_ = false;
    int cachedAddBtnW_ = 0;
    int cachedFolderBtnW_ = 0;
    DeploymentPathAdvice cachedPathAdvice_{};
    bool pathAdviceCached_ = false;
    UiPage activePage_ = UiPage::Themes;

    px::CachedBuffer mainBuffer_;
    px::CachedBuffer railOverlayBuf_;
    px::CachedBuffer pageThemesSnap_;
    px::CachedBuffer pageSettingsSnap_;
    bool pageSnapsValid_ = false;
    int pageSnapClientW_ = 0;
    int pageSnapClientH_ = 0;
    RECT pageSnapRect_{};

    // Top bar geometry
    RECT topBarRect_{};
    RECT logoRect_{};
    RECT titleRect_{};
    RECT winMinRect_{};
    RECT winMaxRect_{};
    RECT winCloseRect_{};

    // Workspace geometry (shared by Themes page & Settings host)
    int workLeft_ = 0;
    int workRight_ = 0;
    int cardsTop_ = 0;
    int bodyBottom_ = 0;
    RECT workspaceCardRect_{};
    RECT workspaceHeaderRect_{};
    RECT workspaceBodyRect_{};
    RECT openFolderBtnRect_{};
    RECT addThemeBtnRect_{};
    RECT emptyAddBtnRect_{};

    // Themes page scroll & scrollbar state
    int themesScrollY_ = 0;
    int themesContentH_ = 0;
    int themesMaxScrollY_ = 0;
    double themesSmoothCurY_ = 0.0;
    double themesSmoothTargetY_ = 0.0;
    bool themesSmoothActive_ = false;
    LONGLONG themesSmoothLastQpc_ = 0;

    RECT wsScrollTrackRect_{};
    RECT wsScrollThumbRect_{};
    bool wsScrollCanScroll_ = false;
    bool wsScrollHovered_ = false;
    bool wsScrollThumbHovered_ = false;
    bool draggingWsScroll_ = false;
    int wsScrollDragOffset_ = 0;
    double wsScrollRatio_ = 0.0;
    double wsScrollThumbFrac_ = 1.0;
    float wsScrollAlpha_ = 0.0f;
    float wsScrollHoverT_ = 0.0f;
    LONGLONG wsScrollHoldUntilQpc_ = 0;
    LONGLONG wsScrollAnimLastQpc_ = 0;
    bool wsScrollAnimActive_ = false;

    // Interactive state on main window
    int hoveredId_ = 0;
    int pressedId_ = 0;
    int hoveredCardIdx_ = -1;
    std::vector<HitItem> hitItems_;

    // Shared UI control state animations (palette fade, top bar, themes cards & buttons)
    ControlFadeGroup winBtnHoverFade_{};
    ControlFadeGroup winBtnPressFade_{};
    ControlFadeGroup mainBtnHoverFade_{};
    ControlFadeGroup mainBtnPressFade_{};
    ControlFadeGroup themeCardHoverFade_{};
    ControlFadeGroup themeCardSelectFade_{};
    bool uiStateAnimActive_ = false;
    LONGLONG uiStateAnimLastQpc_ = 0;

    // Floating navigation rail state
    bool railExpanded_ = false;
    bool railOverlayShown_ = false;
    bool railHovered_ = false;
    SpringState railExpandSpring_{};
    SpringState navSpring_{}; // 0.0 = Themes, 1.0 = Settings
    SpringState railThemesHoverSpring_{};
    SpringState railSettingsHoverSpring_{};
    bool railExpandAnimActive_ = false;
    LONGLONG railExpandLastQpc_ = 0;
    bool navAnimActive_ = false;
    LONGLONG navAnimLastQpc_ = 0;
    bool railHoverAnimActive_ = false;
    LONGLONG railHoverAnimLastQpc_ = 0;
    int railOverlayHoverId_ = 0;
    int railOverlayPressId_ = 0;
    int railOverlayW_ = 0;
    int railOverlayH_ = 0;
    int railOverlayShadowL_ = 0;
    int railOverlayShadowT_ = 0;
    int railOverlayShadowR_ = 0;
    int railOverlayShadowB_ = 0;
    POINT railOverlayClientPos_{};
    POINT railOverlayScreenPos_{};
    RECT railCollapsedRect_{};
    RECT railExpandedRect_{};
    RECT railHitZoneRect_{};
    RECT railCurCardRect_{};
    RECT navThemesRect_{};
    RECT navSettingsRect_{};
    int cachedRailLabelDpi_ = 0;
    bool cachedRailLabelEng_ = false;
    int cachedRailLabelW_ = 0;
    int cachedRailLabelCharW_ = 0;
    int cachedRailLabelLineH_ = 0;
    int cachedRailLabelLines_ = 0;

    // Page transition spring (0.0 = Themes, 1.0 = Settings)
    SpringState pageSpring_{};
    bool pageAnimActive_ = false;
    bool capturingPageSnap_ = false;
    LONGLONG pageAnimLastQpc_ = 0;

    // Floating Snackbar (toast_) state
    std::wstring toastMessage_;
    bool toastVisible_ = false;
    bool toastUsesDwmRound_ = false;
    int toastW_ = 0;
    int toastH_ = 0;

    // M5 Settings & sub-page state
    AutoStartEngine autoStartEngine_ = AutoStartEngine::None;
    bool autoStartStatusLoaded_ = false;
    std::atomic<bool> autoStartQueryCancelled_{false};
    std::thread autoStartQueryThread_;
    SettingsSubPage settingsSubPage_ = SettingsSubPage::Root;
    SettingsSubPage settingsTransitionSubPage_ = SettingsSubPage::Palette;
    SpringState subPageSpring_{}; // 0.0 = Root, 1.0 = active sub-page
    bool subPageAnimActive_ = false;
    LONGLONG subPageAnimLastQpc_ = 0;
    px::CachedBuffer settingsRootSnap_;
    px::CachedBuffer settingsSubSnap_;
    int settingsSnapW_ = 0;
    int settingsSnapH_ = 0;
    bool settingsSnapsValid_ = false;

    RECT settingsViewportRect_{};
    int settingsScrollY_ = 0;
    int settingsRootScrollY_ = 0;
    int settingsContentH_ = 0;
    int settingsMaxScrollY_ = 0;
    double settingsSmoothCurY_ = 0.0;
    double settingsSmoothTargetY_ = 0.0;
    bool settingsSmoothActive_ = false;
    LONGLONG settingsSmoothLastQpc_ = 0;

    MaterialPalette sysAccentPreview_{};
    bool sysAccentPreviewValid_ = false;

    // Settings Root Cards & Control Rects
    RECT settingsCard1Rect_{}; // Wallpaper & Schedule
    RECT settingsCard2Rect_{}; // Appearance & Personalization
    RECT settingsCard3Rect_{}; // System & Background
    RECT settingsSwitchModeSegRect_{};
    std::vector<RECT> settingsSwitchModeSegItems_;
    RECT settingsDayRowRect_{};
    RECT settingsDayDecRect_{};
    RECT settingsDayValueRect_{};
    RECT settingsDayIncRect_{};
    RECT settingsNightRowRect_{};
    RECT settingsNightDecRect_{};
    RECT settingsNightValueRect_{};
    RECT settingsNightIncRect_{};

    RECT settingsThemeSegRect_{};
    std::vector<RECT> settingsThemeSegItems_;
    RECT settingsBackdropSegRect_{};
    std::vector<RECT> settingsBackdropSegItems_;
    RECT settingsLangSegRect_{};
    std::vector<RECT> settingsLangSegItems_;
    RECT settingsPaletteRowRect_{};
    RECT settingsFontsRowRect_{};
    RECT settingsRailSegRect_{};
    std::vector<RECT> settingsRailSegItems_;

    RECT settingsAutoSwitchRowRect_{};
    RECT settingsAutoSwitchRect_{};
    RECT settingsBootRowRect_{};
    RECT settingsBootSwitchRect_{};
    RECT settingsTrayRowRect_{};
    RECT settingsTraySwitchRect_{};
    RECT settingsZeroResRowRect_{};
    RECT settingsZeroResSwitchRect_{};

    // Palette Sub-page Rects
    RECT settingsSubBackRect_{};
    RECT settingsSubTitleRect_{};
    RECT settingsPaletteBadgeRect_{};
    RECT settingsPaletteGalleryCardRect_{};
    std::array<RECT, kAccentPresetCount> settingsSwatchTileRects_{};
    std::array<RECT, kAccentPresetCount> settingsSwatchRects_{};

    // Fonts Sub-page State & Rects
    FontCategory fontCategory_ = FontCategory::Chinese;
    RECT settingsFontResetRect_{};
    RECT settingsFontListCardRect_{};
    RECT settingsFontCatSegRect_{};
    std::vector<RECT> settingsFontCatSegItems_;
    std::vector<int> settingsFontCatSegWeights_;
    RECT settingsFontSearchRect_{};
    RECT settingsFontSearchClearRect_{};
    std::vector<FontRowLayout> fontRows_;
    TextEditState fontSearchEdit_{};
    bool fontSearchFocused_ = false;
    bool fontSearchSelecting_ = false;
    HIMC savedMainHimc_ = nullptr;

    // Settings Animations
    SpringState switchModeSegSpring_{};
    SpringState settingsThemeSegSpring_{};
    SpringState settingsBackdropSegSpring_{};
    SpringState langSegSpring_{};
    SpringState settingsRailSegSpring_{};
    SpringState fontCatSegSpring_{};
    int switchModeSegPrev_ = 0;
    int settingsThemeSegPrev_ = 0;
    int settingsBackdropSegPrev_ = 2;
    int langSegPrev_ = 0;
    int settingsRailSegPrev_ = 2;
    int fontCatSegPrev_ = 0;

    SwitchAnimState autoSwitchAnim_{};
    SwitchAnimState bootSwitchAnim_{};
    SwitchAnimState traySwitchAnim_{};
    SwitchAnimState zeroResSwitchAnim_{};

    SpringState scheduleEnabledSpring_{};
    SpringState fontSearchFocusSpring_{};
    std::array<SpringState, kAccentPresetCount> swatchSelectSprings_{};
    ControlFadeGroup settingsHoverFade_{};
    ControlFadeGroup settingsPressFade_{};
    ControlFadeGroup fontRowSelectFade_{};

    bool settingsSegAnimActive_ = false;
    LONGLONG settingsSegLastQpc_ = 0;
    std::vector<HitItem> settingsHits_;

    // Frame benchmark samples
    std::vector<double> paintFrameMs_;
    std::vector<double> sizeIntervalMs_;
    LONGLONG lastSizeBenchQpc_ = 0;

    // --- Window callbacks ---
    static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK railOverlayProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK toastProc(HWND, UINT, WPARAM, LPARAM);

    LRESULT handleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handleRailOverlay(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handleToast(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    // --- Initialization, styling, DWM & fonts ---
    void initFontsAndLocale();
    void createFonts(int dpi);
    void destroyFonts();
    void loadAppIcons(UINT dpi);
    void loadLogoBitmap();
    void refreshThemeAndPalette(bool repaint);
    void applyDwmAttributes(bool force = false);
    void ensureUiStateAnimTimer(bool resetTimestamp = false);
    void stepUiStateAnimations();
    void syncThemeCardSelectFade(bool snap);
    void syncFontSelectFadeFromConfig(bool snap);
    void restoreWindowPlacement(int& outX, int& outY, int& outW, int& outH, bool& outMaximized);
    void saveWindowPlacement();
    void registerWindowClasses();

    // --- Localization & time helpers ---
    bool isEnglishUi() const { return lang_ == UiLanguage::English; }
    std::wstring_view tr(std::wstring_view zh, std::wstring_view en) const {
        return isEnglishUi() ? en : zh;
    }
    int currentMinutes() const;
    int currentStage() const;

    // --- Metrics & layout ---
    int panelGapPx(int dpi) const;
    int railGutterPx(int dpi) const;
    int railIslandPadPx(int dpi) const;
    int railStripThickPx(int dpi) const;
    int railBottomPadPx(int dpi) const;
    int railIconGapPx(int dpi) const;
    int topBarHeightPx(int dpi) const;
    int topBarBtnWidthPx(int dpi) const;
    int toastTopClientY(int dpi) const;
    UINT animationIntervalMs() const;
    bool hasActiveAnimation() const;
    void armAnimTimerIfNeeded(UINT_PTR timerId);
    void stepAllActiveAnimations();
    RECT windowControlHitRect(UINT id) const;
    bool isRailVisuallyExpanded() const { return railExpanded_ || railExpandSpring_.pos > 0.01; }

    void layout();
    void layoutTopBar(int W, int dpi);
    void layoutThemesPage(int dpi);
    void layoutSettingsPage(int dpi);
    void layoutRail(int W, int H, int th, int gap, int dpi);

    // --- Painting ---
    void paintWindowBackdrop(HDC dc, const RECT& rect);
    void paintMain(HDC dc, const RECT& client, const RECT& dirty);
    void paintTopBar(HDC dc, int dpi);
    void paintWindowControls(HDC dc, int dpi);
    void paintThemesPage(HDC dc, int dpi, const RECT& dirty);
    void paintSettingsPage(HDC dc, int dpi, const RECT& dirty);
    void paintPageTransition(HDC dc, const RECT& client, const RECT& dirty);
    void paintWorkspaceScrollbar(HDC dc, int dpi);
    void invalidateTopBar();
    void invalidateMainItem(int id);
    void invalidateWorkspace();

    // --- Floating rail ---
    void repositionRailOverlay();
    void moveRailOverlayOnly();
    void renderRailOverlay();
    int hitTestRailOverlay(int x, int y) const;
    void ensureRailAnimTimer();
    void startRailExpandAnimation(double targetPos);
    void startNavAnimation(double targetPos);
    void stepRailAnimations();
    void stopRailExpandAnimation(bool snapToTarget);
    void stopNavAnimation(bool snapToTarget);

    // --- Toast / Snackbar ---
    void ensureToastWindow();
    void repositionToast(bool updateSizeAndRegion = true);
    void moveToastOnly();

    // --- Page transition ---
    void capturePageSnapshots();
    void startPageAnimation(double targetPos);
    void stepPageAnimation();
    void stopPageAnimation(bool snapToTarget);

    // --- Scrollbar & smooth scrolling ---
    void updateWorkspaceScrollbar(bool wake);
    void applyThemesScrollY(int nextY);
    void wakeWorkspaceScrollbar(bool extendHold);
    void stepWorkspaceScrollAnim();
    void stopWorkspaceScrollAnim();
    void stepThemesSmoothScroll();
    void scrollThemeCardIntoView(int idx);

    // --- Theme library & thumbnail pipeline ---
    void reloadThemes(bool resetThumbs);
    void clearThumbs();
    void syncThumbRequests();
    void onThumbsReady();
    void selectTheme(int idx);
    void openThemesFolder();
    void openAddThemeDialog(const std::wstring& initialFolder = {});
    void openRenameThemeDialog(int themeIdx);
    void confirmDeleteTheme(int themeIdx);
    void showCardContextMenu(int themeIdx, int screenX, int screenY);
    void notifyDaemonConfigChanged();
    void handleCommand(UINT id);
    void handleMainMouseMove(int x, int y);
    void handleMainLButtonDown(int x, int y);
    void handleMainLButtonUp(int x, int y);
    void handleMainRButtonUp(int x, int y);
    void handleMainWheel(int delta, int x, int y);
    bool handleSettingsMouseMove(int x, int y);
    bool handleSettingsClick(int x, int y);
    bool handleSettingsLButtonDown(int x, int y);
    bool handleSettingsLButtonUp(int x, int y, int wasPressed);
    bool handleSettingsCommand(UINT id);
    void handleSettingsWheel(int delta);
    void setSettingsSubPage(SettingsSubPage subPage);
    bool captureSettingsSubPageSnapshots(SettingsSubPage subPage, int rootScrollY, int subScrollY);
    void startSubPageAnimation(double targetPos);
    void stepSubPageAnimation();
    void stopSubPageAnimation(bool snapToTarget);
    void paintSettingsSubPageTransition(HDC dc, int dpi, const RECT& dirty);
    void ensureSettingsAnimTimer(bool resetTimestamp = false);
    void stepSettingsAnimations();
    void syncSettingsSpringsFromConfig(bool snap);
    void applySettingsScrollY(int nextY);
    void stepSettingsSmoothScroll();
    void setFontSearchFocused(bool focused);
    void refreshAutoStartStatus();
    void refreshAutoStartStatusAsync();
    void syncBackgroundTaskSchedules();
    void ensureResidentDaemonRunning();
    void invalidateSettingsItem(int id);
    std::wstring activeFontSummaryLabel() const;
    void applyLaunchOptions(const UiLaunchOptions& opts);
    void handleIpcCommand(const IpcMessage& msg);
    void emitFrameBenchReport() const;
};

} // namespace dw
