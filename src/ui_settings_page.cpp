// ============================================================================
// ui_settings_page.cpp - Grouped Settings root view, Palette sub-page (7 presets
//                        + live Material You preview), Fonts sub-page (live mixed
//                        preview, search & catalog), and sub-page transitions.
// ============================================================================
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <imm.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <string>
#include <string_view>
#include <vector>

#include "ui_app.h"
#include "ui_internal.h"
#include "ui_kit/apple_corners.h"
#include "ui_kit/font_catalog.h"
#include "ui_kit/pixel_draw.h"

namespace dw {
using namespace dw::ui_detail;

namespace {

int languageToIndex(AppLanguage lang) {
    if (lang == AppLanguage::Chinese) return 1;
    if (lang == AppLanguage::English) return 2;
    return 0;
}

AppLanguage indexToLanguage(int idx) {
    if (idx == 1) return AppLanguage::Chinese;
    if (idx == 2) return AppLanguage::English;
    return AppLanguage::System;
}

std::wstring toLowerInvariant(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        out.push_back(static_cast<wchar_t>(std::towlower(ch)));
    }
    return out;
}

bool containsCaseInsensitive(std::wstring_view haystack, std::wstring_view needleLower) {
    if (needleLower.empty()) return true;
    return toLowerInvariant(haystack).find(needleLower) != std::wstring::npos;
}

float switchStretchFactor(const SwitchAnimState& anim) {
    const float p = std::clamp(static_cast<float>(anim.press.pos), 0.0f, 1.0f);
    const float v = std::clamp(static_cast<float>(std::abs(anim.pos.vel)) / 7.2f, 0.0f, 1.0f) * 0.55f;
    return std::clamp(1.0f - (1.0f - p) * (1.0f - v), 0.0f, 1.0f);
}

int wrapDayMinutes(int mins) {
    int m = mins % 1440;
    if (m < 0) m += 1440;
    return m;
}

} // namespace

// ---------------------------------------------------------------------------
// Helpers & State Synchronization
// ---------------------------------------------------------------------------
void UiApp::refreshAutoStartStatus() {
    const AutoStartStatus st = dw::QueryAutoStartStatus();
    autoStartEngine_ = st.enabled ? st.engine : AutoStartEngine::None;
    autoStartStatusLoaded_ = true;
}

void UiApp::refreshAutoStartStatusAsync() {
    if (!window_) {
        refreshAutoStartStatus();
        return;
    }
    if (autoStartQueryThread_.joinable()) {
        autoStartQueryThread_.join();
    }
    autoStartQueryCancelled_.store(false, std::memory_order_release);
    HWND targetWnd = window_;
    autoStartQueryThread_ = std::thread([this, targetWnd]() {
        const AutoStartStatus st = dw::QueryAutoStartStatus();
        const AutoStartEngine eng = st.enabled ? st.engine : AutoStartEngine::None;
        if (!autoStartQueryCancelled_.load(std::memory_order_acquire) && IsWindow(targetWnd)) {
            PostMessageW(targetWnd, WM_AUTOSTART_READY, static_cast<WPARAM>(eng), 0);
        }
    });
}

void UiApp::syncFontSelectFadeFromConfig(bool snap) {
    int activeId = 0;
    for (const auto& row : fontRows_) {
        if (row.selected) {
            activeId = static_cast<int>(row.id);
            break;
        }
    }
    fontRowSelectFade_.setActiveId(activeId, snap);
}

void UiApp::syncSettingsSpringsFromConfig(bool snap) {
    const int swIdx = std::clamp(cfg_.switchMode, 0, 1);
    const int thIdx = std::clamp(cfg_.appearance, 0, 2);
    const int bdIdx = std::clamp(cfg_.backdropMode, 0, 2);
    const int lgIdx = languageToIndex(cfg_.language);
    const int rlIdx = std::clamp(cfg_.railPosition, 0, 2);
    const int fcIdx = std::clamp(static_cast<int>(fontCategory_), 0, 1);
    const int acIdx = std::clamp(cfg_.accentIndex, 0, static_cast<int>(kAccentPresetCount) - 1);
    const double zeroResTarget = (cfg_.switchMode == 0 && cfg_.zeroResident) ? 1.0 : 0.0;
    const double schedTarget = (cfg_.switchMode == 0) ? 1.0 : 0.0;

    if (snap) {
        switchModeSegSpring_.snap(static_cast<double>(swIdx));
        settingsThemeSegSpring_.snap(static_cast<double>(thIdx));
        settingsBackdropSegSpring_.snap(static_cast<double>(bdIdx));
        langSegSpring_.snap(static_cast<double>(lgIdx));
        settingsRailSegSpring_.snap(static_cast<double>(rlIdx));
        fontCatSegSpring_.snap(static_cast<double>(fcIdx));

        switchModeSegPrev_ = swIdx;
        settingsThemeSegPrev_ = thIdx;
        settingsBackdropSegPrev_ = bdIdx;
        langSegPrev_ = lgIdx;
        settingsRailSegPrev_ = rlIdx;
        fontCatSegPrev_ = fcIdx;

        autoSwitchAnim_.pos.snap(cfg_.autoSwitch ? 1.0 : 0.0);
        autoSwitchAnim_.press.snap(0.0);
        bootSwitchAnim_.pos.snap(cfg_.startOnBoot ? 1.0 : 0.0);
        bootSwitchAnim_.press.snap(0.0);
        traySwitchAnim_.pos.snap(cfg_.minimizeToTray ? 1.0 : 0.0);
        traySwitchAnim_.press.snap(0.0);
        zeroResSwitchAnim_.pos.snap(zeroResTarget);
        zeroResSwitchAnim_.press.snap(0.0);

        scheduleEnabledSpring_.snap(schedTarget);
        fontSearchFocusSpring_.snap(fontSearchFocused_ ? 1.0 : 0.0);
        for (size_t i = 0; i < kAccentPresetCount; ++i) {
            swatchSelectSprings_[i].snap(static_cast<int>(i) == acIdx ? 1.0 : 0.0);
        }
        settingsHoverFade_.setActiveId(0, true);
        settingsPressFade_.setActiveId(0, true);
        syncFontSelectFadeFromConfig(true);
        return;
    }

    switchModeSegSpring_.target = static_cast<double>(swIdx);
    settingsThemeSegSpring_.target = static_cast<double>(thIdx);
    settingsBackdropSegSpring_.target = static_cast<double>(bdIdx);
    langSegSpring_.target = static_cast<double>(lgIdx);
    settingsRailSegSpring_.target = static_cast<double>(rlIdx);
    fontCatSegSpring_.target = static_cast<double>(fcIdx);

    autoSwitchAnim_.pos.target = cfg_.autoSwitch ? 1.0 : 0.0;
    bootSwitchAnim_.pos.target = cfg_.startOnBoot ? 1.0 : 0.0;
    traySwitchAnim_.pos.target = cfg_.minimizeToTray ? 1.0 : 0.0;
    zeroResSwitchAnim_.pos.target = zeroResTarget;

    scheduleEnabledSpring_.target = schedTarget;
    fontSearchFocusSpring_.target = fontSearchFocused_ ? 1.0 : 0.0;
    for (size_t i = 0; i < kAccentPresetCount; ++i) {
        swatchSelectSprings_[i].target = (static_cast<int>(i) == acIdx) ? 1.0 : 0.0;
    }
    syncFontSelectFadeFromConfig(false);
}

void UiApp::ensureSettingsAnimTimer(bool resetTimestamp) {
    if (!window_ || !IsWindowVisible(window_) || IsIconic(window_)) {
        syncSettingsSpringsFromConfig(true);
        if (settingsSegAnimActive_) {
            settingsSegAnimActive_ = false;
            if (window_) KillTimer(window_, TIMER_SETTINGS_SEG);
        }
        return;
    }
    if (!settingsSegAnimActive_) {
        settingsSegAnimActive_ = true;
        settingsSegLastQpc_ = qpcNow();
        armAnimTimerIfNeeded(TIMER_SETTINGS_SEG);
    } else if (resetTimestamp) {
        settingsSegLastQpc_ = qpcNow();
    }
}

void UiApp::stepSettingsAnimations() {
    if (!settingsSegAnimActive_ || !window_) {
        if (window_) KillTimer(window_, TIMER_SETTINGS_SEG);
        settingsSegAnimActive_ = false;
        return;
    }
    const LONGLONG now = qpcNow();
    const double dt = std::clamp(qpcSeconds(settingsSegLastQpc_, now), 0.0005, 0.033);
    settingsSegLastQpc_ = now;

    bool moving = false;
    bool dirtyAny = false;
    auto markRect = [&](const RECT& rc) {
        if (activePage_ != UiPage::Settings || rc.right <= rc.left || rc.bottom <= rc.top) return;
        RECT r = rc;
        InflateRect(&r, 3, 3);
        InvalidateRect(window_, &r, FALSE);
        dirtyAny = true;
    };
    auto stepAndMark = [&](SpringState& s, const SpringParams& sp, const RECT& rc) {
        const double before = s.pos;
        const bool m = stepSpringRespectingSystem(s, dt, sp);
        moving |= m;
        if (m || std::abs(s.pos - before) > 1e-4) {
            markRect(rc);
        }
        return m;
    };

    stepAndMark(switchModeSegSpring_, kSegmentedSpring, settingsSwitchModeSegRect_);
    stepAndMark(settingsThemeSegSpring_, kSegmentedSpring, settingsThemeSegRect_);
    stepAndMark(settingsBackdropSegSpring_, kSegmentedSpring, settingsBackdropSegRect_);
    stepAndMark(langSegSpring_, kSegmentedSpring, settingsLangSegRect_);
    stepAndMark(settingsRailSegSpring_, kSegmentedSpring, settingsRailSegRect_);
    stepAndMark(fontCatSegSpring_, kSegmentedSpring, settingsFontCatSegRect_);

    stepAndMark(autoSwitchAnim_.pos, kSwitchPosSpring, settingsAutoSwitchRect_);
    stepAndMark(autoSwitchAnim_.press, kSwitchPressSpring, settingsAutoSwitchRect_);
    stepAndMark(bootSwitchAnim_.pos, kSwitchPosSpring, settingsBootSwitchRect_);
    stepAndMark(bootSwitchAnim_.press, kSwitchPressSpring, settingsBootSwitchRect_);
    stepAndMark(traySwitchAnim_.pos, kSwitchPosSpring, settingsTraySwitchRect_);
    stepAndMark(traySwitchAnim_.press, kSwitchPressSpring, settingsTraySwitchRect_);
    stepAndMark(zeroResSwitchAnim_.pos, kSwitchPosSpring, settingsZeroResSwitchRect_);
    stepAndMark(zeroResSwitchAnim_.press, kSwitchPressSpring, settingsZeroResSwitchRect_);

    {
        const double before = scheduleEnabledSpring_.pos;
        const bool m = stepSpringRespectingSystem(scheduleEnabledSpring_, dt, kControlStateSpring);
        moving |= m;
        if (m || std::abs(scheduleEnabledSpring_.pos - before) > 1e-4) {
            markRect(settingsDayRowRect_);
            markRect(settingsNightRowRect_);
            markRect(settingsZeroResRowRect_);
        }
    }

    stepAndMark(fontSearchFocusSpring_, kControlStateSpring, settingsFontSearchRect_);

    for (size_t i = 0; i < kAccentPresetCount; ++i) {
        stepAndMark(swatchSelectSprings_[i], kControlStateSpring, settingsSwatchTileRects_[i]);
    }

    std::vector<int> touchedIds;
    moving |= settingsHoverFade_.step(dt, kHoverFadeSpring, &touchedIds);
    moving |= settingsPressFade_.step(dt, kHoverFadeSpring, &touchedIds);
    moving |= fontRowSelectFade_.step(dt, kControlStateSpring, &touchedIds);
    if (activePage_ == UiPage::Settings) {
        for (int id : touchedIds) {
            invalidateSettingsItem(id);
            dirtyAny = true;
        }
    }

    if (!moving) {
        settingsSegAnimActive_ = false;
        KillTimer(window_, TIMER_SETTINGS_SEG);
    }
    if (dirtyAny && !batchingFrame_ && activePage_ == UiPage::Settings && IsWindowVisible(window_) && !IsIconic(window_)) {
        UpdateWindow(window_);
    }
}

std::wstring UiApp::activeFontSummaryLabel() const {
    if (cfg_.chineseFont.empty() && cfg_.englishFont.empty()) {
        return std::wstring(tr(L"\u8DDF\u968F\u7CFB\u7EDF", L"System Default"));
    }
    const bool eng = isEnglishUi();
    const bool hasCatalog = isSystemFontCatalogLoaded();
    const auto formatSlot = [&](const std::wstring& fam) -> std::wstring {
        if (fam.empty()) return std::wstring(tr(L"\u7CFB\u7EDF", L"System"));
        return hasCatalog ? fontDisplayName(cachedSystemFonts(), fam, eng) : fam;
    };
    const std::wstring zhName = formatSlot(cfg_.chineseFont);
    const std::wstring enName = formatSlot(cfg_.englishFont);
    if (cfg_.chineseFont == cfg_.englishFont && !cfg_.chineseFont.empty()) {
        return zhName;
    }
    return zhName + L" / " + enName;
}

void UiApp::setFontSearchFocused(bool focused) {
    if (fontSearchFocused_ == focused) return;
    fontSearchFocused_ = focused;
    fontSearchEdit_.caretOn = focused;
    fontSearchFocusSpring_.target = focused ? 1.0 : 0.0;
    if (!window_) return;

    if (focused) {
        if (savedMainHimc_) {
            ImmAssociateContext(window_, savedMainHimc_);
        }
        SetTimer(window_, TIMER_FONT_SEARCH_CARET, 500, nullptr);
        HDC dc = GetDC(window_);
        fontSearchEdit_.updateImePosition(window_, settingsFontSearchRect_, dc, uiSmallFont_, px::windowDpi(window_));
        if (dc) ReleaseDC(window_, dc);
    } else {
        KillTimer(window_, TIMER_FONT_SEARCH_CARET);
        if (HIMC himc = ImmGetContext(window_)) {
            ImmNotifyIME(himc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
            ImmReleaseContext(window_, himc);
        }
        fontSearchEdit_.preedit.clear();
        ImmAssociateContext(window_, nullptr);
    }
    ensureSettingsAnimTimer();
}

// ---------------------------------------------------------------------------
// Settings Sub-page Push/Pop Transition (Offscreen Snapshots)
// ---------------------------------------------------------------------------
bool UiApp::captureSettingsSubPageSnapshots(SettingsSubPage subPage, int rootScrollY, int subScrollY) {
    if (!window_ || subPage == SettingsSubPage::Root) return false;
    RECT client{};
    GetClientRect(window_, &client);
    const int W = static_cast<int>(client.right);
    const int H = static_cast<int>(client.bottom);
    if (W <= 0 || H <= 0) return false;

    const int dpi = px::windowDpi(window_);
    HDC refDc = GetDC(window_);
    if (!refDc) return false;

    const SettingsSubPage savedPage = settingsSubPage_;
    const int savedScroll = settingsScrollY_;
    const int savedHover = hoveredId_;
    const int savedPress = pressedId_;

    hoveredId_ = 0;
    pressedId_ = 0;

    const RECT snapArea{0, cardsTop_, W, bodyBottom_};
    if (snapArea.bottom > snapArea.top) {
        // Snapshot 1: Settings Root
        settingsSubPage_ = SettingsSubPage::Root;
        settingsScrollY_ = std::max(0, rootScrollY);
        layoutSettingsPage(dpi);
        settingsScrollY_ = std::clamp(settingsScrollY_, 0, settingsMaxScrollY_);
        layoutSettingsPage(dpi);
        if (HDC rdc = settingsRootSnap_.begin(refDc, W, H, snapArea, acrylicBackdrop_)) {
            paintWindowBackdrop(rdc, snapArea);
            paintSettingsPage(rdc, dpi, snapArea);
            settingsRootSnap_.finish();
        }

        // Snapshot 2: Target Sub-page
        settingsSubPage_ = subPage;
        settingsScrollY_ = std::max(0, subScrollY);
        layoutSettingsPage(dpi);
        settingsScrollY_ = std::clamp(settingsScrollY_, 0, settingsMaxScrollY_);
        layoutSettingsPage(dpi);
        if (HDC sdc = settingsSubSnap_.begin(refDc, W, H, snapArea, acrylicBackdrop_)) {
            paintWindowBackdrop(sdc, snapArea);
            paintSettingsPage(sdc, dpi, snapArea);
            settingsSubSnap_.finish();
        }
        settingsSnapW_ = W;
        settingsSnapH_ = H;
        settingsSnapsValid_ = true;
    }

    ReleaseDC(window_, refDc);
    settingsSubPage_ = savedPage;
    settingsScrollY_ = savedScroll;
    hoveredId_ = savedHover;
    pressedId_ = savedPress;
    return settingsSnapsValid_;
}

void UiApp::setSettingsSubPage(SettingsSubPage subPage) {
    if (settingsSubPage_ == subPage) return;
    setFontSearchFocused(false);
    settingsSmoothActive_ = false;
    if (window_) KillTimer(window_, TIMER_SETTINGS_SCROLL_SMOOTH);

    const SettingsSubPage prevPage = settingsSubPage_;
    const int prevScrollY = settingsScrollY_;
    if (prevPage == SettingsSubPage::Root) {
        settingsRootScrollY_ = prevScrollY;
    }

    const SettingsSubPage animSubPage = (subPage != SettingsSubPage::Root) ? subPage : prevPage;
    const int subScrollForSnap = (prevPage != SettingsSubPage::Root) ? prevScrollY : 0;

    const bool canAnimate = window_ && activePage_ == UiPage::Settings &&
                            IsWindowVisible(window_) && !IsIconic(window_) &&
                            clientAreaAnimationsEnabled() &&
                            animSubPage != SettingsSubPage::Root &&
                            (prevPage == SettingsSubPage::Root || subPage == SettingsSubPage::Root);
    bool snapsReady = false;
    if (canAnimate) {
        RECT client{};
        GetClientRect(window_, &client);
        if (subPageAnimActive_ && settingsTransitionSubPage_ == animSubPage &&
            settingsSnapW_ == client.right && settingsSnapH_ == client.bottom && settingsSnapsValid_) {
            snapsReady = true;
        } else {
            settingsTransitionSubPage_ = animSubPage;
            snapsReady = captureSettingsSubPageSnapshots(animSubPage, settingsRootScrollY_, subScrollForSnap);
        }
    }

    settingsSubPage_ = subPage;
    hoveredId_ = 0;
    pressedId_ = 0;
    settingsHoverFade_.setActiveId(0, true);
    settingsPressFade_.setActiveId(0, true);
    draggingWsScroll_ = false;
    settingsScrollY_ = (subPage == SettingsSubPage::Root) ? settingsRootScrollY_ : 0;
    settingsSmoothCurY_ = static_cast<double>(settingsScrollY_);
    settingsSmoothTargetY_ = static_cast<double>(settingsScrollY_);

    if (settingsSubPage_ == SettingsSubPage::Root) {
        releaseSystemFontCache();
    }
    if (window_) {
        layoutSettingsPage(px::windowDpi(window_));
        if (settingsSubPage_ == SettingsSubPage::Fonts) {
            syncFontSelectFadeFromConfig(true);
        }
    }

    const double targetPos = (subPage != SettingsSubPage::Root) ? 1.0 : 0.0;
    if (snapsReady) {
        startSubPageAnimation(targetPos);
    } else {
        subPageSpring_.target = targetPos;
        stopSubPageAnimation(true);
        if (window_) {
            InvalidateRect(window_, &settingsViewportRect_, FALSE);
            UpdateWindow(window_);
        }
    }
}

void UiApp::startSubPageAnimation(double targetPos) {
    subPageSpring_.target = std::clamp(targetPos, 0.0, 1.0);
    if (!window_ || !IsWindowVisible(window_) || IsIconic(window_)) {
        stopSubPageAnimation(true);
        return;
    }
    if (subPageSpring_.isSettled(0.002, 0.01)) {
        stopSubPageAnimation(true);
        return;
    }
    if (!subPageAnimActive_) {
        subPageAnimActive_ = true;
        subPageAnimLastQpc_ = qpcNow();
        armAnimTimerIfNeeded(TIMER_SETTINGS_SUBPAGE);
    }
}

void UiApp::stepSubPageAnimation() {
    if (!subPageAnimActive_ || !window_ || !IsWindowVisible(window_) || IsIconic(window_)) {
        stopSubPageAnimation(true);
        return;
    }
    const LONGLONG now = qpcNow();
    const double dt = std::clamp(qpcSeconds(subPageAnimLastQpc_, now), 0.0005, 0.033);
    subPageAnimLastQpc_ = now;

    if (!stepSpringRespectingSystem(subPageSpring_, dt, kPageTransitionSpring, 0.002, 0.01)) {
        stopSubPageAnimation(true);
        return;
    }
    InvalidateRect(window_, &settingsViewportRect_, FALSE);
    if (!batchingFrame_) {
        UpdateWindow(window_);
    }
}

void UiApp::stopSubPageAnimation(bool snapToTarget) {
    if (subPageAnimActive_) {
        subPageAnimActive_ = false;
        if (window_) KillTimer(window_, TIMER_SETTINGS_SUBPAGE);
    }
    if (snapToTarget) subPageSpring_.snap(subPageSpring_.target);
    else subPageSpring_.vel = 0.0;
    settingsRootSnap_.reset();
    settingsSubSnap_.reset();
    settingsSnapW_ = 0;
    settingsSnapH_ = 0;
    settingsSnapsValid_ = false;
    if (window_ && IsWindow(window_)) {
        layoutSettingsPage(px::windowDpi(window_));
        InvalidateRect(window_, &settingsViewportRect_, FALSE);
    }
}

void UiApp::paintSettingsSubPageTransition(HDC dc, int dpi, const RECT& dirty) {
    if (!settingsSnapsValid_) return;
    RECT clipRect{};
    if (!IntersectRect(&clipRect, &settingsViewportRect_, &dirty)) return;

    const int vpW = static_cast<int>(settingsViewportRect_.right - settingsViewportRect_.left);
    const int vpH = static_cast<int>(settingsViewportRect_.bottom - settingsViewportRect_.top);
    if (vpW <= 0 || vpH <= 0) return;

    const double t = std::clamp(subPageSpring_.pos, 0.0, 1.0);
    const double rootSlide = std::clamp(static_cast<double>(vpW) * 0.08,
        static_cast<double>(px::dpiScale(36, dpi)), static_cast<double>(px::dpiScale(64, dpi)));
    const double subSlide = std::clamp(static_cast<double>(vpW) * 0.16,
        static_cast<double>(px::dpiScale(68, dpi)), static_cast<double>(px::dpiScale(128, dpi)));

    const int rootOffsetX = -static_cast<int>(std::lround(rootSlide * t));
    const int subOffsetX = static_cast<int>(std::lround(subSlide * (1.0 - t)));

    const double rootAlphaF = std::clamp(1.0 - t * 1.35, 0.0, 1.0);
    const double subAlphaF = std::clamp((t - 0.08) / 0.82, 0.0, 1.0);
    const BYTE rootAlpha = static_cast<BYTE>(std::lround(rootAlphaF * 255.0));
    const BYTE subAlpha = static_cast<BYTE>(std::lround(subAlphaF * 255.0));

    if (rootAlpha > 0) {
        settingsRootSnap_.compositeSubRectOnto(dc, clipRect,
            settingsViewportRect_.left + rootOffsetX, settingsViewportRect_.top,
            settingsViewportRect_.left, settingsViewportRect_.top, vpW, vpH, rootAlpha);
    }
    if (subAlpha > 0) {
        settingsSubSnap_.compositeSubRectOnto(dc, clipRect,
            settingsViewportRect_.left + subOffsetX, settingsViewportRect_.top,
            settingsViewportRect_.left, settingsViewportRect_.top, vpW, vpH, subAlpha);
    }
}

// ---------------------------------------------------------------------------
// Settings Smooth Scrolling
// ---------------------------------------------------------------------------
void UiApp::applySettingsScrollY(int nextY) {
    const int clamped = std::clamp(nextY, 0, settingsMaxScrollY_);
    if (clamped == settingsScrollY_) return;
    const int delta = clamped - settingsScrollY_;
    settingsScrollY_ = clamped;
    if (window_) {
        const int dy = -delta;
        auto shiftRc = [dy](RECT& r) {
            if (r.right > r.left || r.bottom > r.top) OffsetRect(&r, 0, dy);
        };
        auto shiftVec = [&](std::vector<RECT>& v) {
            for (auto& r : v) shiftRc(r);
        };

        if (settingsSubPage_ == SettingsSubPage::Root) {
            shiftRc(settingsCard1Rect_);
            shiftRc(settingsCard2Rect_);
            shiftRc(settingsCard3Rect_);
            shiftRc(settingsSwitchModeSegRect_);
            shiftVec(settingsSwitchModeSegItems_);
            shiftRc(settingsDayRowRect_);
            shiftRc(settingsDayDecRect_);
            shiftRc(settingsDayValueRect_);
            shiftRc(settingsDayIncRect_);
            shiftRc(settingsNightRowRect_);
            shiftRc(settingsNightDecRect_);
            shiftRc(settingsNightValueRect_);
            shiftRc(settingsNightIncRect_);
            shiftRc(settingsThemeSegRect_);
            shiftVec(settingsThemeSegItems_);
            shiftRc(settingsBackdropSegRect_);
            shiftVec(settingsBackdropSegItems_);
            shiftRc(settingsLangSegRect_);
            shiftVec(settingsLangSegItems_);
            shiftRc(settingsPaletteRowRect_);
            shiftRc(settingsFontsRowRect_);
            shiftRc(settingsRailSegRect_);
            shiftVec(settingsRailSegItems_);
            shiftRc(settingsAutoSwitchRowRect_);
            shiftRc(settingsAutoSwitchRect_);
            shiftRc(settingsBootRowRect_);
            shiftRc(settingsBootSwitchRect_);
            shiftRc(settingsTrayRowRect_);
            shiftRc(settingsTraySwitchRect_);
            shiftRc(settingsZeroResRowRect_);
            shiftRc(settingsZeroResSwitchRect_);
            for (auto& h : settingsHits_) shiftRc(h.rect);
        } else if (settingsSubPage_ == SettingsSubPage::Palette) {
            shiftRc(settingsSubBackRect_);
            shiftRc(settingsSubTitleRect_);
            shiftRc(settingsPaletteBadgeRect_);
            shiftRc(settingsPaletteGalleryCardRect_);
            for (size_t i = 0; i < kAccentPresetCount; ++i) {
                shiftRc(settingsSwatchTileRects_[i]);
                shiftRc(settingsSwatchRects_[i]);
            }
            for (auto& h : settingsHits_) shiftRc(h.rect);
        } else {
            shiftRc(settingsSubBackRect_);
            shiftRc(settingsSubTitleRect_);
            shiftRc(settingsFontResetRect_);
            shiftRc(settingsFontListCardRect_);
            shiftRc(settingsFontCatSegRect_);
            shiftVec(settingsFontCatSegItems_);
            shiftRc(settingsFontSearchRect_);
            shiftRc(settingsFontSearchClearRect_);
            for (auto& fr : fontRows_) shiftRc(fr.rowRect);

            settingsHits_.clear();
            settingsHits_.push_back({ID_SETTINGS_BACK, settingsSubBackRect_});
            if (!cfg_.chineseFont.empty() || !cfg_.englishFont.empty()) {
                settingsHits_.push_back({ID_SETTINGS_FONT_RESET, settingsFontResetRect_});
            }
            for (size_t i = 0; i < settingsFontCatSegItems_.size(); ++i) {
                settingsHits_.push_back({static_cast<UINT>(ID_SETTINGS_FONT_CAT_BASE + i), settingsFontCatSegItems_[i]});
            }
            if (settingsFontSearchClearRect_.right > settingsFontSearchClearRect_.left) {
                settingsHits_.push_back({ID_SETTINGS_FONT_SEARCH_CLEAR, settingsFontSearchClearRect_});
            }
            settingsHits_.push_back({ID_SETTINGS_FONT_SEARCH, settingsFontSearchRect_});
            for (const auto& fr : fontRows_) {
                if (fr.rowRect.bottom < settingsViewportRect_.top || fr.rowRect.top > settingsViewportRect_.bottom) {
                    continue;
                }
                settingsHits_.push_back({fr.id, fr.rowRect});
            }
        }
        updateWorkspaceScrollbar(false);
        InvalidateRect(window_, &settingsViewportRect_, FALSE);
    }
}

void UiApp::stepSettingsSmoothScroll() {
    if (!settingsSmoothActive_ || !window_) {
        if (window_) KillTimer(window_, TIMER_SETTINGS_SCROLL_SMOOTH);
        settingsSmoothActive_ = false;
        return;
    }
    const LONGLONG now = qpcNow();
    const double dt = std::clamp(qpcSeconds(settingsSmoothLastQpc_, now), 0.0005, 0.033);
    settingsSmoothLastQpc_ = now;

    const double diff = settingsSmoothTargetY_ - settingsSmoothCurY_;
    if (std::abs(diff) < 0.6) {
        settingsSmoothCurY_ = settingsSmoothTargetY_;
        settingsSmoothActive_ = false;
        KillTimer(window_, TIMER_SETTINGS_SCROLL_SMOOTH);
    } else {
        const double factor = 1.0 - std::exp(-18.0 * dt);
        settingsSmoothCurY_ += diff * factor;
    }
    applySettingsScrollY(static_cast<int>(std::lround(settingsSmoothCurY_)));
}

void UiApp::handleSettingsWheel(int delta) {
    if (settingsMaxScrollY_ <= 0) return;
    const int dpi = window_ ? px::windowDpi(window_) : 96;
    const double step = static_cast<double>(px::dpiScale(96, dpi)) * (-static_cast<double>(delta) / 120.0);
    if (!settingsSmoothActive_) {
        settingsSmoothCurY_ = static_cast<double>(settingsScrollY_);
        settingsSmoothTargetY_ = static_cast<double>(settingsScrollY_);
    }
    settingsSmoothTargetY_ = std::clamp(settingsSmoothTargetY_ + step, 0.0, static_cast<double>(settingsMaxScrollY_));
    settingsSmoothActive_ = true;
    settingsSmoothLastQpc_ = qpcNow();
    armAnimTimerIfNeeded(TIMER_SETTINGS_SCROLL_SMOOTH);
    wakeWorkspaceScrollbar(true);
}

// ---------------------------------------------------------------------------
// Settings Layout
// ---------------------------------------------------------------------------
void UiApp::layoutSettingsPage(int dpi) {
    settingsHits_.clear();

    const int availW = std::max(px::dpiScale(280, dpi), workRight_ - workLeft_);
    const int scrollGutter = px::dpiScale(14, dpi);
    const int innerAvailW = std::max(px::dpiScale(260, dpi), availW - scrollGutter);
    const int colW = std::min(px::dpiScale(760, dpi), innerAvailW);
    const int colL = workLeft_ + std::max(0, (innerAvailW - colW) / 2);
    const int colR = colL + colW;
    const int wDp = MulDiv(colW, 96, dpi);
    const int cardPad = px::dpiScale(wDp < 520 ? 14 : 20, dpi);
    const int rowH = px::dpiScale(50, dpi);
    const int rowGap = px::dpiScale(2, dpi);
    const int rowInset = px::dpiScale(apple::kSettingsRowInsetDp, dpi);
    const int cardGap = panelGapPx(dpi);

    int clientW = workRight_ + px::dpiScale(12, dpi);
    if (window_) {
        RECT cr{};
        GetClientRect(window_, &cr);
        if (cr.right > 0) clientW = static_cast<int>(cr.right);
    }
    settingsViewportRect_ = RECT{0, cardsTop_, clientW, bodyBottom_};
    const int vpH = std::max(100, static_cast<int>(settingsViewportRect_.bottom - settingsViewportRect_.top));

    wsScrollTrackRect_ = RECT{
        std::max(colR + px::dpiScale(2, dpi), clientW - px::dpiScale(14, dpi)),
        settingsViewportRect_.top + px::dpiScale(6, dpi),
        clientW - px::dpiScale(2, dpi),
        std::max(static_cast<int>(settingsViewportRect_.top + px::dpiScale(20, dpi)),
                 static_cast<int>(settingsViewportRect_.bottom - px::dpiScale(8, dpi)))
    };

    // Reset layout rects
    settingsCard1Rect_ = RECT{0, 0, 0, 0};
    settingsCard2Rect_ = RECT{0, 0, 0, 0};
    settingsCard3Rect_ = RECT{0, 0, 0, 0};
    settingsSwitchModeSegRect_ = RECT{0, 0, 0, 0};
    settingsSwitchModeSegItems_.clear();
    settingsDayRowRect_ = RECT{0, 0, 0, 0};
    settingsDayDecRect_ = RECT{0, 0, 0, 0};
    settingsDayValueRect_ = RECT{0, 0, 0, 0};
    settingsDayIncRect_ = RECT{0, 0, 0, 0};
    settingsNightRowRect_ = RECT{0, 0, 0, 0};
    settingsNightDecRect_ = RECT{0, 0, 0, 0};
    settingsNightValueRect_ = RECT{0, 0, 0, 0};
    settingsNightIncRect_ = RECT{0, 0, 0, 0};
    settingsThemeSegRect_ = RECT{0, 0, 0, 0};
    settingsThemeSegItems_.clear();
    settingsBackdropSegRect_ = RECT{0, 0, 0, 0};
    settingsBackdropSegItems_.clear();
    settingsLangSegRect_ = RECT{0, 0, 0, 0};
    settingsLangSegItems_.clear();
    settingsPaletteRowRect_ = RECT{0, 0, 0, 0};
    settingsFontsRowRect_ = RECT{0, 0, 0, 0};
    settingsRailSegRect_ = RECT{0, 0, 0, 0};
    settingsRailSegItems_.clear();
    settingsAutoSwitchRowRect_ = RECT{0, 0, 0, 0};
    settingsAutoSwitchRect_ = RECT{0, 0, 0, 0};
    settingsBootRowRect_ = RECT{0, 0, 0, 0};
    settingsBootSwitchRect_ = RECT{0, 0, 0, 0};
    settingsTrayRowRect_ = RECT{0, 0, 0, 0};
    settingsTraySwitchRect_ = RECT{0, 0, 0, 0};
    settingsZeroResRowRect_ = RECT{0, 0, 0, 0};
    settingsZeroResSwitchRect_ = RECT{0, 0, 0, 0};

    settingsSubBackRect_ = RECT{0, 0, 0, 0};
    settingsSubTitleRect_ = RECT{0, 0, 0, 0};
    settingsPaletteBadgeRect_ = RECT{0, 0, 0, 0};
    settingsPaletteGalleryCardRect_ = RECT{0, 0, 0, 0};
    for (size_t i = 0; i < kAccentPresetCount; ++i) {
        settingsSwatchTileRects_[i] = RECT{0, 0, 0, 0};
        settingsSwatchRects_[i] = RECT{0, 0, 0, 0};
    }
    settingsFontResetRect_ = RECT{0, 0, 0, 0};
    settingsFontListCardRect_ = RECT{0, 0, 0, 0};
    settingsFontCatSegRect_ = RECT{0, 0, 0, 0};
    settingsFontCatSegItems_.clear();
    settingsFontCatSegWeights_.clear();
    settingsFontSearchRect_ = RECT{0, 0, 0, 0};
    settingsFontSearchClearRect_ = RECT{0, 0, 0, 0};
    fontRows_.clear();

    HDC dc = window_ ? GetDC(window_) : nullptr;
    auto measureW = [&](std::wstring_view text, HFONT font, int fallbackDp) -> int {
        if (!dc || text.empty()) return px::dpiScale(fallbackDp, dpi);
        return px::measureTextWidth(dc, text, font);
    };

    const int segH = px::dpiScale(34, dpi);
    int y = settingsViewportRect_.top + px::dpiScale(6, dpi) - settingsScrollY_;
    const int yOrigin = y;

    if (settingsSubPage_ == SettingsSubPage::Root) {
        y += px::dpiScale(40, dpi) + cardGap;

        // --- Card 1: Wallpaper Switching & Schedule ---
        const int card1Top = y;
        const int segW3 = std::min(px::dpiScale(240, dpi), std::max(px::dpiScale(164, dpi), colW - px::dpiScale(150, dpi)));
        const int segW2 = std::min(px::dpiScale(220, dpi), std::max(px::dpiScale(150, dpi), colW - px::dpiScale(150, dpi)));

        // Row 1: Switch mode (Schedule / Follow System)
        const int c1r1Y = card1Top + rowInset;
        settingsSwitchModeSegRect_ = RECT{colR - cardPad - segW2, c1r1Y + (rowH - segH) / 2,
            colR - cardPad, c1r1Y + (rowH - segH) / 2 + segH};
        settingsSwitchModeSegItems_ = px::computeSegmentRects(settingsSwitchModeSegRect_, 2);

        // Row 2: Day start time stepper
        const int c1r2Y = c1r1Y + rowH + rowGap;
        settingsDayRowRect_ = RECT{colL + rowInset, c1r2Y, colR - rowInset, c1r2Y + rowH};
        const int stepSz = px::dpiScale(32, dpi);
        const int valW = px::dpiScale(58, dpi);
        const int stepY2 = c1r2Y + (rowH - stepSz) / 2;
        settingsDayIncRect_ = RECT{colR - cardPad - stepSz, stepY2, colR - cardPad, stepY2 + stepSz};
        settingsDayValueRect_ = RECT{settingsDayIncRect_.left - valW, stepY2, settingsDayIncRect_.left, stepY2 + stepSz};
        settingsDayDecRect_ = RECT{settingsDayValueRect_.left - stepSz, stepY2, settingsDayValueRect_.left, stepY2 + stepSz};

        // Row 3: Night start time stepper
        const int c1r3Y = c1r2Y + rowH + rowGap;
        settingsNightRowRect_ = RECT{colL + rowInset, c1r3Y, colR - rowInset, c1r3Y + rowH};
        const int stepY3 = c1r3Y + (rowH - stepSz) / 2;
        settingsNightIncRect_ = RECT{colR - cardPad - stepSz, stepY3, colR - cardPad, stepY3 + stepSz};
        settingsNightValueRect_ = RECT{settingsNightIncRect_.left - valW, stepY3, settingsNightIncRect_.left, stepY3 + stepSz};
        settingsNightDecRect_ = RECT{settingsNightValueRect_.left - stepSz, stepY3, settingsNightValueRect_.left, stepY3 + stepSz};

        const int card1H = (c1r3Y - card1Top) + rowH + rowInset;
        settingsCard1Rect_ = RECT{colL, card1Top, colR, card1Top + card1H};
        y = card1Top + card1H + cardGap;

        // --- Card 2: Appearance & Personalization ---
        const int card2Top = y;
        const int c2r1Y = card2Top + rowInset;
        settingsThemeSegRect_ = RECT{colR - cardPad - segW3, c2r1Y + (rowH - segH) / 2,
            colR - cardPad, c2r1Y + (rowH - segH) / 2 + segH};
        settingsThemeSegItems_ = px::computeSegmentRects(settingsThemeSegRect_, 3);

        int nextC2Y = c2r1Y + rowH + rowGap;
        if (windowMaterialSupported()) {
            settingsBackdropSegRect_ = RECT{colR - cardPad - segW3, nextC2Y + (rowH - segH) / 2,
                colR - cardPad, nextC2Y + (rowH - segH) / 2 + segH};
            settingsBackdropSegItems_ = px::computeSegmentRects(settingsBackdropSegRect_, 3);
            nextC2Y += rowH + rowGap;
        }

        const int c2LangY = nextC2Y;
        settingsLangSegRect_ = RECT{colR - cardPad - segW3, c2LangY + (rowH - segH) / 2,
            colR - cardPad, c2LangY + (rowH - segH) / 2 + segH};
        settingsLangSegItems_ = px::computeSegmentRects(settingsLangSegRect_, 3);

        const int c2PaletteY = c2LangY + rowH + rowGap;
        settingsPaletteRowRect_ = RECT{colL + rowInset, c2PaletteY, colR - rowInset, c2PaletteY + rowH};

        const int c2FontsY = c2PaletteY + rowH + rowGap;
        settingsFontsRowRect_ = RECT{colL + rowInset, c2FontsY, colR - rowInset, c2FontsY + rowH};

        const int c2RailY = c2FontsY + rowH + rowGap;
        settingsRailSegRect_ = RECT{colR - cardPad - segW3, c2RailY + (rowH - segH) / 2,
            colR - cardPad, c2RailY + (rowH - segH) / 2 + segH};
        settingsRailSegItems_ = px::computeSegmentRects(settingsRailSegRect_, 3);

        const int card2H = (c2RailY - card2Top) + rowH + rowInset;
        settingsCard2Rect_ = RECT{colL, card2Top, colR, card2Top + card2H};
        y = card2Top + card2H + cardGap;

        // --- Card 3: System & Background ---
        const int card3Top = y;
        const int swW = px::dpiScale(52, dpi);
        const int swH = px::dpiScale(32, dpi);

        const int c3r1Y = card3Top + rowInset;
        settingsAutoSwitchRowRect_ = RECT{colL + rowInset, c3r1Y, colR - rowInset, c3r1Y + rowH};
        settingsAutoSwitchRect_ = RECT{colR - cardPad - swW, c3r1Y + (rowH - swH) / 2,
            colR - cardPad, c3r1Y + (rowH + swH) / 2};

        const int c3r2Y = c3r1Y + rowH + rowGap;
        const int bootRowH = px::dpiScale(58, dpi);
        settingsBootRowRect_ = RECT{colL + rowInset, c3r2Y, colR - rowInset, c3r2Y + bootRowH};
        settingsBootSwitchRect_ = RECT{colR - cardPad - swW, c3r2Y + (bootRowH - swH) / 2,
            colR - cardPad, c3r2Y + (bootRowH + swH) / 2};

        const int c3r3Y = c3r2Y + bootRowH + rowGap;
        settingsTrayRowRect_ = RECT{colL + rowInset, c3r3Y, colR - rowInset, c3r3Y + rowH};
        settingsTraySwitchRect_ = RECT{colR - cardPad - swW, c3r3Y + (rowH - swH) / 2,
            colR - cardPad, c3r3Y + (rowH + swH) / 2};

        const int c3r4Y = c3r3Y + rowH + rowGap;
        const int zeroResRowH = px::dpiScale(58, dpi);
        settingsZeroResRowRect_ = RECT{colL + rowInset, c3r4Y, colR - rowInset, c3r4Y + zeroResRowH};
        settingsZeroResSwitchRect_ = RECT{colR - cardPad - swW, c3r4Y + (zeroResRowH - swH) / 2,
            colR - cardPad, c3r4Y + (zeroResRowH + swH) / 2};

        const int card3H = (c3r4Y - card3Top) + zeroResRowH + rowInset;
        settingsCard3Rect_ = RECT{colL, card3Top, colR, card3Top + card3H};
        settingsContentH_ = (card3Top + card3H - yOrigin) + px::dpiScale(18, dpi);

        // Hit regions
        if (settingsSwitchModeSegItems_.size() == 2) {
            settingsHits_.push_back({ID_SETTINGS_SWITCH_SCHEDULE, settingsSwitchModeSegItems_[0]});
            settingsHits_.push_back({ID_SETTINGS_SWITCH_SYSTEM, settingsSwitchModeSegItems_[1]});
        }
        if (cfg_.switchMode == 0) {
            settingsHits_.push_back({ID_SETTINGS_DAY_DEC, settingsDayDecRect_});
            settingsHits_.push_back({ID_SETTINGS_DAY_INC, settingsDayIncRect_});
            settingsHits_.push_back({ID_SETTINGS_NIGHT_DEC, settingsNightDecRect_});
            settingsHits_.push_back({ID_SETTINGS_NIGHT_INC, settingsNightIncRect_});
        }
        if (settingsThemeSegItems_.size() == 3) {
            settingsHits_.push_back({ID_SETTINGS_THEME_SYS, settingsThemeSegItems_[0]});
            settingsHits_.push_back({ID_SETTINGS_THEME_LIGHT, settingsThemeSegItems_[1]});
            settingsHits_.push_back({ID_SETTINGS_THEME_DARK, settingsThemeSegItems_[2]});
        }
        if (windowMaterialSupported() && settingsBackdropSegItems_.size() == 3) {
            settingsHits_.push_back({ID_SETTINGS_BACKDROP_SOLID, settingsBackdropSegItems_[0]});
            settingsHits_.push_back({ID_SETTINGS_BACKDROP_MICA, settingsBackdropSegItems_[1]});
            settingsHits_.push_back({ID_SETTINGS_BACKDROP_ACRYLIC, settingsBackdropSegItems_[2]});
        }
        if (settingsLangSegItems_.size() == 3) {
            settingsHits_.push_back({ID_SETTINGS_LANG_SYS, settingsLangSegItems_[0]});
            settingsHits_.push_back({ID_SETTINGS_LANG_ZH, settingsLangSegItems_[1]});
            settingsHits_.push_back({ID_SETTINGS_LANG_EN, settingsLangSegItems_[2]});
        }
        settingsHits_.push_back({ID_SETTINGS_OPEN_PALETTE, settingsPaletteRowRect_});
        settingsHits_.push_back({ID_SETTINGS_OPEN_FONTS, settingsFontsRowRect_});
        if (settingsRailSegItems_.size() == 3) {
            settingsHits_.push_back({ID_SETTINGS_RAIL_LEFT, settingsRailSegItems_[0]});
            settingsHits_.push_back({ID_SETTINGS_RAIL_RIGHT, settingsRailSegItems_[1]});
            settingsHits_.push_back({ID_SETTINGS_RAIL_BOTTOM, settingsRailSegItems_[2]});
        }
        settingsHits_.push_back({ID_SETTINGS_AUTO_SWITCH, settingsAutoSwitchRowRect_});
        settingsHits_.push_back({ID_SETTINGS_START_ON_BOOT, settingsBootRowRect_});
        settingsHits_.push_back({ID_SETTINGS_MINIMIZE_TO_TRAY, settingsTrayRowRect_});
        if (cfg_.switchMode == 0) {
            settingsHits_.push_back({ID_SETTINGS_ZERO_RESIDENT, settingsZeroResRowRect_});
        }
    } else if (settingsSubPage_ == SettingsSubPage::Palette) {
        // --- Palette Sub-page ---
        const int hdrTop = y;
        const int hdrH = px::dpiScale(38, dpi);
        const int backSz = px::dpiScale(32, dpi);
        settingsSubBackRect_ = RECT{colL, hdrTop + (hdrH - backSz) / 2,
            colL + backSz, hdrTop + (hdrH - backSz) / 2 + backSz};

        const std::wstring_view subTitle = tr(L"\u914D\u8272", L"Color");
        const int titleL = settingsSubBackRect_.right + px::dpiScale(8, dpi);
        const int titleW = measureW(subTitle, titleFont_, 56);
        const auto& presets = accentPresets();
        const size_t activeAccentIdx = std::min(static_cast<size_t>(std::max(0, cfg_.accentIndex)), kAccentPresetCount - 1);
        const std::wstring_view activeAccentLabel = accentPresetName(presets[activeAccentIdx], lang_);
        const int badgeW = measureW(activeAccentLabel, uiCaptionFont_, 54) + px::dpiScale(18, dpi);
        const int badgeH = px::dpiScale(22, dpi);
        const int badgeL = titleL + titleW + px::dpiScale(10, dpi);
        int titleR = colR;
        if (badgeL + badgeW <= colR) {
            const int badgeTop = hdrTop + (hdrH - badgeH) / 2;
            settingsPaletteBadgeRect_ = RECT{badgeL, badgeTop, badgeL + badgeW, badgeTop + badgeH};
            titleR = badgeL - px::dpiScale(6, dpi);
        }
        settingsSubTitleRect_ = RECT{titleL, hdrTop, std::max(titleL, titleR), hdrTop + hdrH};
        y = hdrTop + hdrH + cardGap;

        // Card 1: 7 Preset Swatches
        const int galleryTop = y;
        const int gridPad = px::dpiScale(wDp < 520 ? 12 : 16, dpi);
        const int tileGap = px::dpiScale(wDp < 520 ? 8 : 12, dpi);
        const int innerW = std::max(px::dpiScale(160, dpi), colW - gridPad * 2);
        const int innerDp = MulDiv(innerW, 96, dpi);
        const int cols = (innerDp >= 460) ? 4 : ((innerDp >= 300) ? 3 : 2);
        const int rows = static_cast<int>((kAccentPresetCount + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));
        const int tileW = std::max(px::dpiScale(76, dpi), (innerW - (cols - 1) * tileGap) / cols);
        const int tileH = px::dpiScale(102, dpi);
        const int swatchSz = px::dpiScale(46, dpi);
        const int totalGridW = cols * tileW + (cols - 1) * tileGap;
        const int gridStartX = colL + (colW - totalGridW) / 2;

        for (size_t i = 0; i < kAccentPresetCount; ++i) {
            const int rIdx = static_cast<int>(i) / cols;
            const int cIdx = static_cast<int>(i) % cols;
            const int tx = gridStartX + cIdx * (tileW + tileGap);
            const int ty = galleryTop + gridPad + rIdx * (tileH + tileGap);
            settingsSwatchTileRects_[i] = RECT{tx, ty, tx + tileW, ty + tileH};
            const int sx = tx + (tileW - swatchSz) / 2;
            const int sy = ty + px::dpiScale(14, dpi);
            settingsSwatchRects_[i] = RECT{sx, sy, sx + swatchSz, sy + swatchSz};
        }

        const int galleryH = gridPad * 2 + rows * tileH + std::max(0, rows - 1) * tileGap;
        settingsPaletteGalleryCardRect_ = RECT{colL, galleryTop, colR, galleryTop + galleryH};
        settingsContentH_ = (galleryTop + galleryH - yOrigin) + px::dpiScale(18, dpi);

        settingsHits_.push_back({ID_SETTINGS_BACK, settingsSubBackRect_});
        for (size_t i = 0; i < kAccentPresetCount; ++i) {
            settingsHits_.push_back({static_cast<UINT>(ID_SETTINGS_ACCENT_BASE + i), settingsSwatchTileRects_[i]});
        }
    } else {
        // --- Fonts Sub-page ---
        const auto& catalog = cachedSystemFonts();
        const bool eng = isEnglishUi();
        const int hdrTop = y;
        const int hdrH = px::dpiScale(38, dpi);
        const int backSz = px::dpiScale(32, dpi);
        settingsSubBackRect_ = RECT{colL, hdrTop + (hdrH - backSz) / 2,
            colL + backSz, hdrTop + (hdrH - backSz) / 2 + backSz};

        const std::wstring_view resetLabel = tr(L"\u6062\u590D\u9ED8\u8BA4", L"Reset Defaults");
        const int resetW = measureW(resetLabel, uiCaptionFont_, 58) + px::dpiScale(22, dpi);
        const int resetH = px::dpiScale(28, dpi);
        settingsFontResetRect_ = RECT{colR - resetW, hdrTop + (hdrH - resetH) / 2,
            colR, hdrTop + (hdrH - resetH) / 2 + resetH};

        const int titleL = settingsSubBackRect_.right + px::dpiScale(8, dpi);
        const int titleR = settingsFontResetRect_.left - px::dpiScale(10, dpi);
        settingsSubTitleRect_ = RECT{titleL, hdrTop, std::max(titleL, titleR), hdrTop + hdrH};
        y = hdrTop + hdrH + cardGap;

        // Category Switcher + Search + System Font List
        const int listCardTop = y;
        const int topPad = px::dpiScale(wDp < 520 ? 12 : 16, dpi);
        const int ctrlY = listCardTop + topPad;
        const int catSegH = px::dpiScale(34, dpi);
        const int catSegPad = std::max(2, px::dpiScale(apple::kSegmentedPadDp, dpi));
        const int minSegW = px::dpiScale(84, dpi);

        settingsFontCatSegWeights_.reserve(kFontCategoryCount);
        int desiredCatW = 0;
        for (size_t i = 0; i < kFontCategoryCount; ++i) {
            const wchar_t* lbl = fontCategoryLabel(static_cast<FontCategory>(i), eng);
            const int tw = measureW(lbl, uiCaptionFont_, 52);
            const int sw = std::max(minSegW, tw + px::dpiScale(24, dpi));
            settingsFontCatSegWeights_.push_back(sw);
            desiredCatW += sw;
        }
        const int innerCardW = std::max(px::dpiScale(180, dpi), colW - cardPad * 2);
        const int catSegW = std::min(innerCardW, desiredCatW + catSegPad * 2);
        settingsFontCatSegRect_ = RECT{colL + cardPad, ctrlY, colL + cardPad + catSegW, ctrlY + catSegH};

        const RECT innerCatBounds{
            settingsFontCatSegRect_.left + catSegPad,
            settingsFontCatSegRect_.top + catSegPad,
            std::max(settingsFontCatSegRect_.left + catSegPad + 1, settingsFontCatSegRect_.right - catSegPad),
            std::max(settingsFontCatSegRect_.top + catSegPad + 1, settingsFontCatSegRect_.bottom - catSegPad)
        };
        const auto catRects = px::computeWeightedSegmentRects(innerCatBounds, settingsFontCatSegWeights_);
        settingsFontCatSegItems_.resize(kFontCategoryCount);
        for (size_t i = 0; i < kFontCategoryCount && i < catRects.size(); ++i) {
            const int l = (i == 0) ? static_cast<int>(settingsFontCatSegRect_.left) : static_cast<int>(catRects[i].left);
            const int r = (i + 1 == kFontCategoryCount) ? static_cast<int>(settingsFontCatSegRect_.right) : static_cast<int>(catRects[i].right);
            settingsFontCatSegItems_[i] = RECT{l, settingsFontCatSegRect_.top, r, settingsFontCatSegRect_.bottom};
        }

        // Inline search field (placed right of category switcher if room, else below)
        const int searchGap = px::dpiScale(12, dpi);
        const int remW = (colR - cardPad) - (settingsFontCatSegRect_.right + searchGap);
        int listY = ctrlY + catSegH + px::dpiScale(12, dpi);
        if (remW >= px::dpiScale(150, dpi)) {
            settingsFontSearchRect_ = RECT{settingsFontCatSegRect_.right + searchGap, ctrlY,
                colR - cardPad, ctrlY + catSegH};
        } else {
            const int sy = ctrlY + catSegH + px::dpiScale(10, dpi);
            settingsFontSearchRect_ = RECT{colL + cardPad, sy, colR - cardPad, sy + catSegH};
            listY = sy + catSegH + px::dpiScale(12, dpi);
        }
        if (!fontSearchEdit_.text.empty()) {
            const int clrSz = px::dpiScale(22, dpi);
            const int clrY = (settingsFontSearchRect_.top + settingsFontSearchRect_.bottom - clrSz) / 2;
            settingsFontSearchClearRect_ = RECT{
                settingsFontSearchRect_.right - px::dpiScale(6, dpi) - clrSz, clrY,
                settingsFontSearchRect_.right - px::dpiScale(6, dpi), clrY + clrSz
            };
        }

        const auto catFonts = fontsForCategory(catalog, fontCategory_);
        const std::wstring& selectedFamily = (fontCategory_ == FontCategory::Chinese)
            ? cfg_.chineseFont : cfg_.englishFont;
        const std::wstring queryLower = toLowerInvariant(trimStr(fontSearchEdit_.text));
        const int fRowH = px::dpiScale(46, dpi);
        const int fRowGap = px::dpiScale(2, dpi);
        fontRows_.reserve(catFonts.size() + 1);

        // Row 0: System Default (shown when search empty or matches)
        const std::wstring defName(tr(L"\u8DDF\u968F\u7CFB\u7EDF", L"System Default"));
        const std::wstring resolvedDef = readSystemDefaultFontFamily();
        const std::wstring defSub = fontDisplayName(catalog, resolvedDef, eng);
        if (queryLower.empty() ||
            containsCaseInsensitive(defName, queryLower) ||
            containsCaseInsensitive(defSub, queryLower)) {
            FontRowLayout defRow{};
            defRow.id = ID_SETTINGS_FONT_ITEM_BASE;
            defRow.familyName.clear();
            defRow.displayName = defName;
            defRow.subLabel = defSub;
            defRow.selected = selectedFamily.empty();
            defRow.rowRect = RECT{colL + rowInset, listY, colR - rowInset, listY + fRowH};
            fontRows_.push_back(std::move(defRow));
            listY += fRowH + fRowGap;
        }

        for (size_t i = 0; i < catFonts.size(); ++i) {
            const InstalledFontInfo* info = catFonts[i];
            const std::wstring& disp = eng ? info->displayEn : info->displayZh;
            if (!queryLower.empty() &&
                !containsCaseInsensitive(disp, queryLower) &&
                !containsCaseInsensitive(info->familyName, queryLower) &&
                !containsCaseInsensitive(info->displayZh, queryLower) &&
                !containsCaseInsensitive(info->displayEn, queryLower)) {
                continue;
            }
            FontRowLayout row{};
            row.id = static_cast<UINT>(ID_SETTINGS_FONT_ITEM_BASE + 1 + i);
            row.familyName = info->familyName;
            row.displayName = disp;
            if (!eng && _wcsicmp(info->displayZh.c_str(), info->familyName.c_str()) != 0) {
                row.subLabel = info->familyName;
            }
            row.selected = !selectedFamily.empty() &&
                           (_wcsicmp(selectedFamily.c_str(), info->familyName.c_str()) == 0);
            row.rowRect = RECT{colL + rowInset, listY, colR - rowInset, listY + fRowH};
            fontRows_.push_back(std::move(row));
            listY += fRowH + fRowGap;
        }

        if (fontRows_.empty()) {
            listY += px::dpiScale(44, dpi);
        }

        const int listCardH = (listY - listCardTop) + rowInset;
        settingsFontListCardRect_ = RECT{colL, listCardTop, colR, listCardTop + listCardH};
        settingsContentH_ = (listCardTop + listCardH - yOrigin) + px::dpiScale(18, dpi);

        settingsHits_.push_back({ID_SETTINGS_BACK, settingsSubBackRect_});
        if (!cfg_.chineseFont.empty() || !cfg_.englishFont.empty()) {
            settingsHits_.push_back({ID_SETTINGS_FONT_RESET, settingsFontResetRect_});
        }
        for (size_t i = 0; i < settingsFontCatSegItems_.size(); ++i) {
            settingsHits_.push_back({static_cast<UINT>(ID_SETTINGS_FONT_CAT_BASE + i), settingsFontCatSegItems_[i]});
        }
        if (settingsFontSearchClearRect_.right > settingsFontSearchClearRect_.left) {
            settingsHits_.push_back({ID_SETTINGS_FONT_SEARCH_CLEAR, settingsFontSearchClearRect_});
        }
        settingsHits_.push_back({ID_SETTINGS_FONT_SEARCH, settingsFontSearchRect_});
        for (const auto& fr : fontRows_) {
            if (fr.rowRect.bottom < settingsViewportRect_.top || fr.rowRect.top > settingsViewportRect_.bottom) {
                continue;
            }
            settingsHits_.push_back({fr.id, fr.rowRect});
        }
    }

    settingsMaxScrollY_ = std::max(0, settingsContentH_ - vpH);
    if (settingsScrollY_ > settingsMaxScrollY_) {
        const int excess = settingsScrollY_ - settingsMaxScrollY_;
        settingsScrollY_ = settingsMaxScrollY_;
        // Recompute cleanly if window grew taller while scrolled near bottom
        (void)excess;
        if (dc) {
            ReleaseDC(window_, dc);
            dc = nullptr;
        }
        layoutSettingsPage(dpi);
        return;
    }
    settingsSmoothCurY_ = std::clamp(settingsSmoothCurY_, 0.0, static_cast<double>(settingsMaxScrollY_));
    settingsSmoothTargetY_ = std::clamp(settingsSmoothTargetY_, 0.0, static_cast<double>(settingsMaxScrollY_));

    if (dc) ReleaseDC(window_, dc);
    updateWorkspaceScrollbar(false);
}

// ---------------------------------------------------------------------------
// Settings Painting
// ---------------------------------------------------------------------------
void UiApp::paintSettingsPage(HDC dc, int dpi, const RECT& dirty) {
    if (!rectsIntersect(dirty, settingsViewportRect_)) return;

    if (subPageAnimActive_) {
        paintSettingsSubPageTransition(dc, dpi, dirty);
        return;
    }

    px::ScopedClip vpClip(dc, settingsViewportRect_);
    const MaterialPalette& pal = renderPalette_;

    const RECT& colRef = (settingsSubPage_ == SettingsSubPage::Root)
        ? settingsCard1Rect_
        : ((settingsSubPage_ == SettingsSubPage::Palette) ? settingsPaletteGalleryCardRect_ : settingsFontListCardRect_);
    const int colL = colRef.left;
    const int colR = colRef.right;
    const int colW = colR - colL;
    const int wDp = MulDiv(colW, 96, dpi);
    const int cardPad = px::dpiScale(wDp < 520 ? 14 : 20, dpi);
    const int rowInset = px::dpiScale(apple::kSettingsRowInsetDp, dpi);
    const float cardR = px::dpiScaleF(apple::kSettingsCardRadiusDp, dpi);
    const float chipR = px::dpiScaleF(apple::kChipRadiusDp, dpi);
    const float btnR = px::dpiScaleF(apple::kButtonRadiusDp, dpi);
    const float rowR = apple::concentricRadius(cardR, static_cast<float>(rowInset),
        px::dpiScaleF(apple::kMinNestedRadiusDp, dpi));

    auto hoverWeight = [&](UINT id) -> float {
        const float v = settingsHoverFade_.valueFor(static_cast<int>(id));
        if (v > 0.001f) return v;
        return (!settingsSegAnimActive_ && hoveredId_ == static_cast<int>(id)) ? 1.0f : 0.0f;
    };
    auto pressWeight = [&](UINT id) -> float {
        const float v = settingsPressFade_.valueFor(static_cast<int>(id));
        if (v > 0.001f) return v;
        return (!settingsSegAnimActive_ && pressedId_ == static_cast<int>(id) && hoveredId_ == static_cast<int>(id)) ? 1.0f : 0.0f;
    };

    auto drawRowLabel = [&](int rowTop, int height, int rightBound, std::wstring_view title, float dimOpacity = 1.0f) {
        const int tx = colL + cardPad;
        if (rightBound <= tx + px::dpiScale(20, dpi)) return;
        const COLORREF col = (dimOpacity < 0.99f)
            ? blendColor(pal.cardBg, pal.onSurface, dimOpacity)
            : pal.onSurface;
        px::drawText(dc, RECT{tx, rowTop, rightBound, rowTop + height},
            title, col, uiMediumFont_, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    };

    auto drawRowDivider = [&](int divY) {
        if (divY < settingsViewportRect_.top - 2 || divY > settingsViewportRect_.bottom + 2) return;
        px::fillSolid(dc, RECT{colL + cardPad, divY, colR - cardPad, divY + 1},
            blendColor(pal.cardBg, pal.outlineVariant, 0.55f));
    };

    auto drawSubBackBtn = [&]() {
        const float hovT = hoverWeight(ID_SETTINGS_BACK);
        const float preT = pressWeight(ID_SETTINGS_BACK);
        const float stateT = std::max(hovT, preT);
        if (stateT > 0.01f) {
            if (acrylicBackdrop_) {
                const BYTE a = static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(20.0f * hovT + 16.0f * preT)), 0, 255));
                px::fillRoundRectAlpha(dc, settingsSubBackRect_, btnR, pal.onSurface, a);
            } else {
                const float blendA = std::max(0.07f * hovT, 0.13f * preT);
                px::fillRoundRect(dc, settingsSubBackRect_, btnR,
                    blendColor(pal.canvasBg, pal.onSurface, blendA));
            }
        }
        px::drawIcon(dc, centeredSquareRect(settingsSubBackRect_, px::dpiScale(18, dpi)),
            px::Icon::ChevronLeft, pal.onSurface, 2.0f);
    };

    const int opaquePadX = std::max(2, px::dpiScale(10, dpi));
    auto makeCardOpaqueBounds = [opaquePadX](const RECT& cardRc) -> RECT {
        return RECT{cardRc.left + opaquePadX, cardRc.top + 2, cardRc.right - opaquePadX, cardRc.bottom - 2};
    };

    if (settingsSubPage_ == SettingsSubPage::Root) {
        const int titleY = settingsViewportRect_.top + px::dpiScale(6, dpi) - settingsScrollY_;
        const RECT headRc{colL + px::dpiScale(4, dpi), titleY, colR, titleY + px::dpiScale(38, dpi)};
        if (rectsIntersect(headRc, settingsViewportRect_) && rectsIntersect(headRc, dirty)) {
            px::drawText(dc, headRc, tr(L"\u8BBE\u7F6E", L"Settings"), pal.onSurface, displayFont_,
                DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }

        const float schedT = std::clamp(static_cast<float>(scheduleEnabledSpring_.pos), 0.0f, 1.0f);

        // --- Card 1: Wallpaper Switching & Schedule ---
        if (rectsIntersect(settingsCard1Rect_, settingsViewportRect_) && rectsIntersect(settingsCard1Rect_, dirty)) {
            px::drawCard(dc, settingsCard1Rect_, cardR, pal.cardBg, pal.outlineVariant, pal.dark);
            px::ScopedOpaqueSurface card1Opaque(dc, makeCardOpaqueBounds(settingsCard1Rect_));

            // Row 1: Switch mode
            const int r1Top = settingsSwitchModeSegRect_.top - (px::dpiScale(50, dpi) - (settingsSwitchModeSegRect_.bottom - settingsSwitchModeSegRect_.top)) / 2;
            drawRowLabel(r1Top, px::dpiScale(50, dpi), settingsSwitchModeSegRect_.left - px::dpiScale(12, dpi),
                tr(L"\u5207\u6362\u6A21\u5F0F", L"Switch Mode"));
            {
                const std::vector<px::SegmentedItem> swItems = {
                    {tr(L"\u5B9A\u65F6\u5207\u6362", L"Schedule"), px::Icon::Clock},
                    {tr(L"\u8DDF\u968F\u7CFB\u7EDF", L"System"), px::Icon::Monitor},
                };
                int hov = -1, pre = -1;
                float hovW[2] = {hoverWeight(ID_SETTINGS_SWITCH_SCHEDULE), hoverWeight(ID_SETTINGS_SWITCH_SYSTEM)};
                if (hoveredId_ >= static_cast<int>(ID_SETTINGS_SWITCH_SCHEDULE) &&
                    hoveredId_ <= static_cast<int>(ID_SETTINGS_SWITCH_SYSTEM)) {
                    hov = hoveredId_ - static_cast<int>(ID_SETTINGS_SWITCH_SCHEDULE);
                }
                if (pressedId_ >= static_cast<int>(ID_SETTINGS_SWITCH_SCHEDULE) &&
                    pressedId_ <= static_cast<int>(ID_SETTINGS_SWITCH_SYSTEM)) {
                    pre = pressedId_ - static_cast<int>(ID_SETTINGS_SWITCH_SCHEDULE);
                }
                px::drawSegmentedControl(dc, settingsSwitchModeSegRect_, swItems,
                    std::clamp(cfg_.switchMode, 0, 1), hov, pre, pal, uiCaptionFont_, dpi,
                    -1.0f, -1, static_cast<float>(switchModeSegSpring_.pos), switchModeSegPrev_, nullptr, hovW);
            }

            // Row 2 & 3: Day & Night Start Time Steppers (smoothly dimmed to 0.40 when SwitchMode == 1)
            const float timeAlpha = 0.40f + 0.60f * schedT;

            auto drawTimeStepperRow = [&](const RECT& rowRect, const RECT& decRect, const RECT& valRect,
                                          const RECT& incRect, UINT decId, UINT incId,
                                          std::wstring_view label, int minutesVal) {
                drawRowDivider(rowRect.top - 1);
                const int textLeft = colL + cardPad;
                int labelRight = decRect.left - px::dpiScale(12, dpi);
                const float noteAlpha = (1.0f - schedT) * 0.50f;
                if (noteAlpha > 0.015f) {
                    const std::wstring_view note = tr(L"\u8DDF\u968F\u7CFB\u7EDF\u5916\u89C2", L"Follows system");
                    const int noteW = px::measureTextWidth(dc, note, uiCaptionFont_);
                    if (labelRight - noteW - px::dpiScale(10, dpi) > textLeft + px::dpiScale(60, dpi)) {
                        px::drawText(dc, RECT{labelRight - noteW, rowRect.top, labelRight, rowRect.bottom},
                            note, blendColor(pal.cardBg, pal.onSurfaceVariant, noteAlpha),
                            uiCaptionFont_, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
                        labelRight -= noteW + px::dpiScale(10, dpi);
                    }
                }
                const COLORREF lblCol = (timeAlpha >= 0.99f)
                    ? pal.onSurface
                    : blendColor(pal.cardBg, pal.onSurface, timeAlpha);
                if (labelRight > textLeft + px::dpiScale(20, dpi)) {
                    px::drawText(dc, RECT{textLeft, rowRect.top, labelRight, rowRect.bottom},
                        label, lblCol, uiMediumFont_, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                }

                auto drawStepBtn = [&](const RECT& br, UINT id, px::Icon bIcon) {
                    const float hT = hoverWeight(id) * schedT;
                    const float pT = pressWeight(id) * schedT;
                    COLORREF bg = (timeAlpha >= 0.99f)
                        ? pal.secondaryContainer
                        : blendColor(pal.cardBg, pal.secondaryContainer, timeAlpha);
                    const float stateA = std::max(0.08f * hT, 0.14f * pT);
                    if (stateA > 0.002f) bg = blendColor(bg, pal.onSecondaryContainer, stateA);
                    const COLORREF fg = (timeAlpha >= 0.99f)
                        ? pal.onSecondaryContainer
                        : blendColor(pal.cardBg, pal.onSecondaryContainer, timeAlpha);
                    px::fillRoundRect(dc, br, btnR, bg);
                    px::drawIcon(dc, centeredSquareRect(br, px::dpiScale(14, dpi)), bIcon, fg, 2.0f);
                };
                drawStepBtn(decRect, decId, px::Icon::Minus);
                drawStepBtn(incRect, incId, px::Icon::Plus);

                const COLORREF valCol = (timeAlpha >= 0.99f)
                    ? pal.onSurface
                    : blendColor(pal.cardBg, pal.onSurface, timeAlpha);
                px::drawText(dc, valRect, FormatHM(minutesVal), valCol, uiSmallBoldFont_,
                    DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            };

            drawTimeStepperRow(settingsDayRowRect_, settingsDayDecRect_, settingsDayValueRect_, settingsDayIncRect_,
                ID_SETTINGS_DAY_DEC, ID_SETTINGS_DAY_INC,
                tr(L"\u65E5\u95F4\u5F00\u59CB\u65F6\u95F4", L"Day Start"), cfg_.dayStart);

            drawTimeStepperRow(settingsNightRowRect_, settingsNightDecRect_, settingsNightValueRect_, settingsNightIncRect_,
                ID_SETTINGS_NIGHT_DEC, ID_SETTINGS_NIGHT_INC,
                tr(L"\u591C\u95F4\u5F00\u59CB\u65F6\u95F4", L"Night Start"), cfg_.nightStart);
        }

        // --- Card 2: Appearance & Personalization ---
        if (rectsIntersect(settingsCard2Rect_, settingsViewportRect_) && rectsIntersect(settingsCard2Rect_, dirty)) {
            px::drawCard(dc, settingsCard2Rect_, cardR, pal.cardBg, pal.outlineVariant, pal.dark);
            px::ScopedOpaqueSurface card2Opaque(dc, makeCardOpaqueBounds(settingsCard2Rect_));

            const int segH = settingsThemeSegRect_.bottom - settingsThemeSegRect_.top;
            const int rowH = px::dpiScale(50, dpi);

            // Row 1: App Theme
            const int r1Y = settingsThemeSegRect_.top - (rowH - segH) / 2;
            drawRowLabel(r1Y, rowH, settingsThemeSegRect_.left - px::dpiScale(12, dpi),
                tr(L"\u5E94\u7528\u4E3B\u9898", L"Appearance"));
            {
                const std::vector<px::SegmentedItem> themeItems = {
                    {tr(L"\u8DDF\u968F\u7CFB\u7EDF", L"System"), px::Icon::None},
                    {tr(L"\u6D45\u8272", L"Light"), px::Icon::None},
                    {tr(L"\u6DF1\u8272", L"Dark"), px::Icon::None},
                };
                int hov = -1, pre = -1;
                float hovW[3] = {
                    hoverWeight(ID_SETTINGS_THEME_SYS),
                    hoverWeight(ID_SETTINGS_THEME_LIGHT),
                    hoverWeight(ID_SETTINGS_THEME_DARK),
                };
                if (hoveredId_ >= static_cast<int>(ID_SETTINGS_THEME_SYS) &&
                    hoveredId_ <= static_cast<int>(ID_SETTINGS_THEME_DARK)) {
                    hov = hoveredId_ - static_cast<int>(ID_SETTINGS_THEME_SYS);
                }
                if (pressedId_ >= static_cast<int>(ID_SETTINGS_THEME_SYS) &&
                    pressedId_ <= static_cast<int>(ID_SETTINGS_THEME_DARK)) {
                    pre = pressedId_ - static_cast<int>(ID_SETTINGS_THEME_SYS);
                }
                px::drawSegmentedControl(dc, settingsThemeSegRect_, themeItems,
                    std::clamp(cfg_.appearance, 0, 2), hov, pre, pal, uiCaptionFont_, dpi,
                    -1.0f, -1, static_cast<float>(settingsThemeSegSpring_.pos), settingsThemeSegPrev_, nullptr, hovW);
            }

            // Row 2: Window Material (Solid / Mica / Acrylic; hidden on Windows 10)
            if (windowMaterialSupported() && settingsBackdropSegRect_.right > settingsBackdropSegRect_.left) {
                const int rBdY = settingsBackdropSegRect_.top - (rowH - segH) / 2;
                drawRowDivider(rBdY - 1);
                drawRowLabel(rBdY, rowH, settingsBackdropSegRect_.left - px::dpiScale(12, dpi),
                    tr(L"\u7A97\u53E3\u6750\u8D28", L"Window Material"));
                const std::vector<px::SegmentedItem> bdItems = {
                    {tr(L"\u7EAF\u8272", L"Solid"), px::Icon::None},
                    {L"Mica", px::Icon::None},
                    {tr(L"\u4E9A\u514B\u529B", L"Acrylic"), px::Icon::None},
                };
                int hov = -1, pre = -1;
                float hovW[3] = {
                    hoverWeight(ID_SETTINGS_BACKDROP_SOLID),
                    hoverWeight(ID_SETTINGS_BACKDROP_MICA),
                    hoverWeight(ID_SETTINGS_BACKDROP_ACRYLIC),
                };
                if (hoveredId_ >= static_cast<int>(ID_SETTINGS_BACKDROP_SOLID) &&
                    hoveredId_ <= static_cast<int>(ID_SETTINGS_BACKDROP_ACRYLIC)) {
                    hov = hoveredId_ - static_cast<int>(ID_SETTINGS_BACKDROP_SOLID);
                }
                if (pressedId_ >= static_cast<int>(ID_SETTINGS_BACKDROP_SOLID) &&
                    pressedId_ <= static_cast<int>(ID_SETTINGS_BACKDROP_ACRYLIC)) {
                    pre = pressedId_ - static_cast<int>(ID_SETTINGS_BACKDROP_SOLID);
                }
                px::drawSegmentedControl(dc, settingsBackdropSegRect_, bdItems,
                    std::clamp(cfg_.backdropMode, 0, 2), hov, pre, pal, uiCaptionFont_, dpi,
                    -1.0f, -1, static_cast<float>(settingsBackdropSegSpring_.pos), settingsBackdropSegPrev_,
                    nullptr, hovW, true);
            }

            // Row 3: Language
            const int r2Y = settingsLangSegRect_.top - (rowH - segH) / 2;
            drawRowDivider(r2Y - 1);
            drawRowLabel(r2Y, rowH, settingsLangSegRect_.left - px::dpiScale(12, dpi),
                tr(L"\u754C\u9762\u8BED\u8A00", L"Language"));
            {
                const std::vector<px::SegmentedItem> langItems = {
                    {tr(L"\u8DDF\u968F\u7CFB\u7EDF", L"System"), px::Icon::None},
                    {L"\u4E2D\u6587", px::Icon::None},
                    {L"English", px::Icon::None},
                };
                int hov = -1, pre = -1;
                float hovW[3] = {
                    hoverWeight(ID_SETTINGS_LANG_SYS),
                    hoverWeight(ID_SETTINGS_LANG_ZH),
                    hoverWeight(ID_SETTINGS_LANG_EN),
                };
                if (hoveredId_ >= static_cast<int>(ID_SETTINGS_LANG_SYS) &&
                    hoveredId_ <= static_cast<int>(ID_SETTINGS_LANG_EN)) {
                    hov = hoveredId_ - static_cast<int>(ID_SETTINGS_LANG_SYS);
                }
                if (pressedId_ >= static_cast<int>(ID_SETTINGS_LANG_SYS) &&
                    pressedId_ <= static_cast<int>(ID_SETTINGS_LANG_EN)) {
                    pre = pressedId_ - static_cast<int>(ID_SETTINGS_LANG_SYS);
                }
                px::drawSegmentedControl(dc, settingsLangSegRect_, langItems,
                    languageToIndex(cfg_.language), hov, pre, pal, uiCaptionFont_, dpi,
                    -1.0f, -1, static_cast<float>(langSegSpring_.pos), langSegPrev_, nullptr, hovW);
            }

            // Row 3: Palette Sub-page Entry
            drawRowDivider(settingsPaletteRowRect_.top - 1);
            {
                const float hovT = hoverWeight(ID_SETTINGS_OPEN_PALETTE);
                const float preT = pressWeight(ID_SETTINGS_OPEN_PALETTE);
                const float stateA = std::max(0.045f * hovT, 0.08f * preT);
                if (stateA > 0.002f) {
                    px::fillRoundRect(dc, settingsPaletteRowRect_, rowR,
                        blendColor(pal.cardBg, pal.onSurface, stateA));
                }
                const int chevSz = px::dpiScale(16, dpi);
                const int chevL = colR - cardPad - chevSz;
                const int cy = (settingsPaletteRowRect_.top + settingsPaletteRowRect_.bottom) / 2;
                px::drawIcon(dc, RECT{chevL, cy - chevSz / 2, chevL + chevSz, cy + chevSz / 2},
                    px::Icon::ChevronRight,
                    blendColor(pal.onSurfaceVariant, pal.onSurface, std::max(hovT, preT)), 1.85f);

                const auto& presets = accentPresets();
                const size_t activeIdx = std::min(static_cast<size_t>(std::max(0, cfg_.accentIndex)), kAccentPresetCount - 1);
                const std::wstring_view activeName = accentPresetName(presets[activeIdx], lang_);
                const int nameW = px::measureTextWidth(dc, activeName, uiSmallFont_);
                const int miniSz = px::dpiScale(20, dpi);
                const int gapSmall = px::dpiScale(8, dpi);
                const int nameR = chevL - gapSmall;
                const int nameL = nameR - nameW;
                const int swR = nameL - gapSmall;
                const int swL = swR - miniSz;

                int labelRight = chevL - px::dpiScale(12, dpi);
                if (swL >= colL + cardPad + px::dpiScale(80, dpi)) {
                    if (!sysAccentPreviewValid_) {
                        sysAccentPreview_ = buildMaterialPalette(readSystemAccent(), false);
                        sysAccentPreviewValid_ = true;
                    }
                    const COLORREF topC = (activeIdx == 0) ? sysAccentPreview_.primaryContainer : presets[activeIdx].swatchTop;
                    const COLORREF blC = (activeIdx == 0) ? sysAccentPreview_.secondaryContainer : presets[activeIdx].swatchBottomLeft;
                    const COLORREF brC = (activeIdx == 0) ? sysAccentPreview_.primary : presets[activeIdx].swatchBottomRight;
                    px::drawPixelSwatch(dc, RECT{swL, cy - miniSz / 2, swR, cy + miniSz / 2},
                        topC, blC, brC, false, false, pal, dpi);
                    px::drawText(dc, RECT{nameL, settingsPaletteRowRect_.top, nameR, settingsPaletteRowRect_.bottom},
                        activeName, pal.onSurfaceVariant, uiSmallFont_, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
                    labelRight = swL - px::dpiScale(12, dpi);
                }
                drawRowLabel(settingsPaletteRowRect_.top, rowH, labelRight,
                    tr(L"\u914D\u8272\u65B9\u6848", L"Color Palette"));
            }

            // Row 4: Fonts Sub-page Entry
            drawRowDivider(settingsFontsRowRect_.top - 1);
            {
                const float hovT = hoverWeight(ID_SETTINGS_OPEN_FONTS);
                const float preT = pressWeight(ID_SETTINGS_OPEN_FONTS);
                const float stateA = std::max(0.045f * hovT, 0.08f * preT);
                if (stateA > 0.002f) {
                    px::fillRoundRect(dc, settingsFontsRowRect_, rowR,
                        blendColor(pal.cardBg, pal.onSurface, stateA));
                }
                const int chevSz = px::dpiScale(16, dpi);
                const int chevL = colR - cardPad - chevSz;
                const int cy = (settingsFontsRowRect_.top + settingsFontsRowRect_.bottom) / 2;
                px::drawIcon(dc, RECT{chevL, cy - chevSz / 2, chevL + chevSz, cy + chevSz / 2},
                    px::Icon::ChevronRight,
                    blendColor(pal.onSurfaceVariant, pal.onSurface, std::max(hovT, preT)), 1.85f);

                const std::wstring summary = activeFontSummaryLabel();
                const int maxMetaW = std::max(px::dpiScale(80, dpi), colW / 2 - px::dpiScale(36, dpi));
                const int metaW = std::min(maxMetaW, px::measureTextWidth(dc, summary, uiSmallFont_));
                const int metaR = chevL - px::dpiScale(8, dpi);
                const int metaL = metaR - metaW;
                int labelRight = chevL - px::dpiScale(12, dpi);
                if (metaL >= colL + cardPad + px::dpiScale(80, dpi)) {
                    px::drawText(dc, RECT{metaL, settingsFontsRowRect_.top, metaR, settingsFontsRowRect_.bottom},
                        summary, pal.onSurfaceVariant, uiSmallFont_,
                        DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                    labelRight = metaL - px::dpiScale(12, dpi);
                }
                drawRowLabel(settingsFontsRowRect_.top, rowH, labelRight,
                    tr(L"\u5B57\u4F53\u8BBE\u7F6E", L"Typography"));
            }

            // Row 5: Floating Navigation Rail Position
            const int r5Y = settingsRailSegRect_.top - (rowH - segH) / 2;
            drawRowDivider(r5Y - 1);
            drawRowLabel(r5Y, rowH, settingsRailSegRect_.left - px::dpiScale(12, dpi),
                tr(L"\u5BFC\u822A\u680F\u4F4D\u7F6E", L"Navigation Bar"));
            {
                const std::vector<px::SegmentedItem> railItems = {
                    {tr(L"\u5DE6\u4FA7", L"Left"), px::Icon::None},
                    {tr(L"\u53F3\u4FA7", L"Right"), px::Icon::None},
                    {tr(L"\u5E95\u90E8", L"Bottom"), px::Icon::None},
                };
                int hov = -1, pre = -1;
                float hovW[3] = {
                    hoverWeight(ID_SETTINGS_RAIL_LEFT),
                    hoverWeight(ID_SETTINGS_RAIL_RIGHT),
                    hoverWeight(ID_SETTINGS_RAIL_BOTTOM),
                };
                if (hoveredId_ >= static_cast<int>(ID_SETTINGS_RAIL_LEFT) &&
                    hoveredId_ <= static_cast<int>(ID_SETTINGS_RAIL_BOTTOM)) {
                    hov = hoveredId_ - static_cast<int>(ID_SETTINGS_RAIL_LEFT);
                }
                if (pressedId_ >= static_cast<int>(ID_SETTINGS_RAIL_LEFT) &&
                    pressedId_ <= static_cast<int>(ID_SETTINGS_RAIL_BOTTOM)) {
                    pre = pressedId_ - static_cast<int>(ID_SETTINGS_RAIL_LEFT);
                }
                px::drawSegmentedControl(dc, settingsRailSegRect_, railItems,
                    std::clamp(cfg_.railPosition, 0, 2), hov, pre, pal, uiCaptionFont_, dpi,
                    -1.0f, -1, static_cast<float>(settingsRailSegSpring_.pos), settingsRailSegPrev_, nullptr, hovW);
            }
        }

        // --- Card 3: System & Background ---
        if (rectsIntersect(settingsCard3Rect_, settingsViewportRect_) && rectsIntersect(settingsCard3Rect_, dirty)) {
            px::drawCard(dc, settingsCard3Rect_, cardR, pal.cardBg, pal.outlineVariant, pal.dark);
            px::ScopedOpaqueSurface card3Opaque(dc, makeCardOpaqueBounds(settingsCard3Rect_));

            auto drawSwitchRow = [&](const RECT& rowRect, const RECT& swRect, UINT id,
                                     std::wstring_view title, std::wstring_view sub, bool checked,
                                     const SwitchAnimState& anim) {
                const bool hov = (hoveredId_ == static_cast<int>(id));
                const bool pre = (pressedId_ == static_cast<int>(id)) && hov;
                const float hovT = hoverWeight(id);
                const float preT = pressWeight(id);
                const float stateA = std::max(0.045f * hovT, 0.08f * preT);
                if (stateA > 0.002f) {
                    px::fillRoundRect(dc, rowRect, rowR,
                        blendColor(pal.cardBg, pal.onSurface, stateA));
                }
                const int rightBound = swRect.left - px::dpiScale(12, dpi);
                if (sub.empty()) {
                    drawRowLabel(rowRect.top, rowRect.bottom - rowRect.top, rightBound, title);
                } else {
                    const int tx = colL + cardPad;
                    const int mid = (rowRect.top + rowRect.bottom) / 2;
                    px::drawText(dc, RECT{tx, rowRect.top + px::dpiScale(6, dpi), rightBound, mid + px::dpiScale(2, dpi)},
                        title, pal.onSurface, uiMediumFont_, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                    px::drawText(dc, RECT{tx, mid + px::dpiScale(1, dpi), rightBound, rowRect.bottom - px::dpiScale(6, dpi)},
                        sub, pal.onSurfaceVariant, uiCaptionFont_, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                }
                px::drawSwitch(dc, swRect, checked, hov, pre, pal, dpi,
                    static_cast<float>(anim.pos.pos), switchStretchFactor(anim));
            };

            drawSwitchRow(settingsAutoSwitchRowRect_, settingsAutoSwitchRect_, ID_SETTINGS_AUTO_SWITCH,
                tr(L"\u81EA\u52A8\u5207\u6362\u58C1\u7EB8", L"Auto-switch Wallpaper"),
                {}, cfg_.autoSwitch, autoSwitchAnim_);

            drawRowDivider(settingsBootRowRect_.top - 1);
            if (!pathAdviceCached_) {
                cachedPathAdvice_ = EvaluateDeploymentPath(ExeDir());
                pathAdviceCached_ = true;
            }
            const DeploymentPathAdvice& pathAdvice = cachedPathAdvice_;
            std::wstring bootSub;
            if (cfg_.startOnBoot) {
                if (cfg_.zeroResident && cfg_.autoSwitch && cfg_.switchMode == 0) {
                    bootSub = std::wstring(tr(
                        L"\u5F53\u524D\u5F15\u64CE\uFF1ATask Scheduler \u5355\u6B21 --apply\uFF080 MB \u65E0\u5E38\u9A7B\uFF09",
                        L"Engine: Task Scheduler one-shot --apply (0 MB zero-resident)"));
                } else if (autoStartEngine_ == AutoStartEngine::Registry) {
                    bootSub = std::wstring(tr(
                        L"\u5F53\u524D\u5F15\u64CE\uFF1A\u6CE8\u518C\u8868\u517C\u5BB9\u6A21\u5F0F",
                        L"Engine: Registry compatibility mode"));
                } else {
                    bootSub = std::wstring(tr(
                        L"\u5F53\u524D\u5F15\u64CE\uFF1ATask Scheduler \u6781\u901F\u542F\u52A8\uFF080 \u79D2\u5EF6\u8FDF\uFF09",
                        L"Engine: Task Scheduler instant logon (0s delay)"));
                }
                if (!pathAdvice.recommended) {
                    bootSub += tr(
                        L" \u00B7 \u5EFA\u8BAE\u5B89\u88C5\u81F3\u7CFB\u7EDF\u76D8\u7EAF\u82F1\u6587\u8DEF\u5F84\u4EE5\u63D0\u901F\u51B7\u542F\u52A8",
                        L" \u00B7 Tip: install on system SSD ASCII path for fastest boot");
                }
            } else if (IsPortableMode()) {
                bootSub = std::wstring(tr(
                    L"\u4FBF\u643A\u6A21\u5F0F\uFF1A\u914D\u7F6E\u4E0E\u4E3B\u9898\u4FDD\u5B58\u5728\u672C\u5730\u76EE\u5F55\uFF0C\u4E0D\u5199\u5165 AppData",
                    L"Portable mode: settings & themes stored locally (no AppData writes)"));
            } else {
                bootSub = std::wstring(tr(
                    L"\u5F00\u542F\u540E\u5C06\u901A\u8FC7 Task Scheduler \u9759\u9ED8\u79D2\u542F\u540E\u53F0\u5B88\u62A4\u8FDB\u7A0B",
                    L"Uses Task Scheduler for 0s silent background logon start"));
            }
            drawSwitchRow(settingsBootRowRect_, settingsBootSwitchRect_, ID_SETTINGS_START_ON_BOOT,
                tr(L"\u5F00\u673A\u81EA\u52A8\u542F\u52A8", L"Start with Windows"),
                bootSub, cfg_.startOnBoot, bootSwitchAnim_);

            drawRowDivider(settingsTrayRowRect_.top - 1);
            drawSwitchRow(settingsTrayRowRect_, settingsTraySwitchRect_, ID_SETTINGS_MINIMIZE_TO_TRAY,
                tr(L"\u5173\u95ED\u7A97\u53E3\u9000\u56DE\u6258\u76D8", L"Minimize to Tray on Close"),
                {}, cfg_.minimizeToTray, traySwitchAnim_);

            drawRowDivider(settingsZeroResRowRect_.top - 1);
            {
                const bool canZeroRes = (cfg_.switchMode == 0);
                const bool activeZeroRes = canZeroRes && cfg_.zeroResident && cfg_.autoSwitch;
                std::wstring_view zrSub;
                if (!canZeroRes) {
                    zrSub = tr(
                        L"\u4EC5\u5B9A\u65F6\u5207\u6362\u6A21\u5F0F\u53EF\u7528\uFF08\u8DDF\u968F\u7CFB\u7EDF\u5916\u89C2\u9700\u5E38\u9A7B\u76D1\u542C\uFF09",
                        L"Schedule mode only (Follow System requires background watch)");
                } else if (activeZeroRes) {
                    zrSub = tr(
                        L"\u5DF2\u542F\u7528\uFF1A\u7531 Task Scheduler \u6309\u65E5/\u591C\u65F6\u95F4\u70B9\u89E6\u53D1\u5355\u6B21\u5207\u6362\uFF0C\u540E\u53F0 0 \u8FDB\u7A0B / 0 MB",
                        L"Active: Task Scheduler runs one-shot --apply at day/night (0 processes, 0 MB)");
                } else {
                    zrSub = tr(
                        L"\u5173\u95ED\u540E\u53F0\u5E38\u9A7B\u4E0E\u6258\u76D8\uFF0C\u4EC5\u5728\u65E5/\u591C\u65F6\u95F4\u70B9\u89E6\u53D1\u4E00\u6B21\u5207\u6362\u540E\u7ACB\u5373\u9000\u51FA",
                        L"Zero background daemon or tray; triggers one-shot switch at day/night times");
                }
                const bool hov = canZeroRes && (hoveredId_ == static_cast<int>(ID_SETTINGS_ZERO_RESIDENT));
                const bool pre = canZeroRes && (pressedId_ == static_cast<int>(ID_SETTINGS_ZERO_RESIDENT)) && hov;
                const float hovT = hoverWeight(ID_SETTINGS_ZERO_RESIDENT) * schedT;
                const float preT = pressWeight(ID_SETTINGS_ZERO_RESIDENT) * schedT;
                const float stateA = std::max(0.045f * hovT, 0.08f * preT);
                if (stateA > 0.002f) {
                    px::fillRoundRect(dc, settingsZeroResRowRect_, rowR,
                        blendColor(pal.cardBg, pal.onSurface, stateA));
                }
                const int rightBound = settingsZeroResSwitchRect_.left - px::dpiScale(12, dpi);
                const int tx = colL + cardPad;
                const int mid = (settingsZeroResRowRect_.top + settingsZeroResRowRect_.bottom) / 2;
                const float titleOp = 0.45f + 0.55f * schedT;
                const float subOp = 0.55f + 0.45f * schedT;
                const COLORREF titleCol = (titleOp >= 0.99f)
                    ? pal.onSurface
                    : blendColor(pal.cardBg, pal.onSurface, titleOp);
                const COLORREF subCol = (subOp >= 0.99f)
                    ? pal.onSurfaceVariant
                    : blendColor(pal.cardBg, pal.onSurfaceVariant, subOp);
                px::drawText(dc, RECT{tx, settingsZeroResRowRect_.top + px::dpiScale(6, dpi), rightBound, mid + px::dpiScale(2, dpi)},
                    tr(L"\u8D85\u7701\u7535\u65E0\u5E38\u9A7B\u6A21\u5F0F\uFF080 MB\uFF09", L"Zero-Resident Power Saver (0 MB)"),
                    titleCol, uiMediumFont_, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                px::drawText(dc, RECT{tx, mid + px::dpiScale(1, dpi), rightBound, settingsZeroResRowRect_.bottom - px::dpiScale(6, dpi)},
                    zrSub, subCol, uiCaptionFont_, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                px::drawSwitch(dc, settingsZeroResSwitchRect_, canZeroRes && cfg_.zeroResident, hov, pre, pal, dpi,
                    static_cast<float>(zeroResSwitchAnim_.pos.pos),
                    canZeroRes ? switchStretchFactor(zeroResSwitchAnim_) : 0.0f);
            }
        }
    } else if (settingsSubPage_ == SettingsSubPage::Palette) {
        // --- Palette Sub-page ---
        const auto& presets = accentPresets();
        const size_t activeIdx = std::min(static_cast<size_t>(std::max(0, cfg_.accentIndex)), kAccentPresetCount - 1);
        const std::wstring_view activeName = accentPresetName(presets[activeIdx], lang_);

        if (rectsIntersect(settingsSubTitleRect_, settingsViewportRect_) &&
            (rectsIntersect(settingsSubTitleRect_, dirty) || rectsIntersect(settingsSubBackRect_, dirty) ||
             rectsIntersect(settingsPaletteBadgeRect_, dirty))) {
            drawSubBackBtn();
            px::drawText(dc, settingsSubTitleRect_, tr(L"\u914D\u8272", L"Color"),
                pal.onSurface, titleFont_, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            if (settingsPaletteBadgeRect_.right > settingsPaletteBadgeRect_.left) {
                px::fillRoundRect(dc, settingsPaletteBadgeRect_, chipR, pal.secondaryContainer);
                px::drawText(dc, settingsPaletteBadgeRect_, activeName, pal.onSecondaryContainer,
                    uiCaptionFont_, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            }
        }

        // Card 1: 7 Preset Swatches
        if (rectsIntersect(settingsPaletteGalleryCardRect_, settingsViewportRect_) &&
            rectsIntersect(settingsPaletteGalleryCardRect_, dirty)) {
            px::drawCard(dc, settingsPaletteGalleryCardRect_, cardR, pal.cardBg, pal.outlineVariant, pal.dark);
            px::ScopedOpaqueSurface galleryOpaque(dc, makeCardOpaqueBounds(settingsPaletteGalleryCardRect_));
            if (!sysAccentPreviewValid_) {
                sysAccentPreview_ = buildMaterialPalette(readSystemAccent(), false);
                sysAccentPreviewValid_ = true;
            }
            for (size_t i = 0; i < kAccentPresetCount; ++i) {
                const RECT& trc = settingsSwatchTileRects_[i];
                if (!rectsIntersect(trc, settingsViewportRect_) || !rectsIntersect(trc, dirty)) continue;
                const UINT tileId = static_cast<UINT>(ID_SETTINGS_ACCENT_BASE + i);
                const bool sel = (cfg_.accentIndex == static_cast<int>(i));
                const bool hov = (hoveredId_ == static_cast<int>(tileId));
                const float selT = std::clamp(static_cast<float>(swatchSelectSprings_[i].pos), 0.0f, 1.0f);
                const float hovT = hoverWeight(tileId);
                const float preT = pressWeight(tileId);

                const COLORREF baseFill = blendColor(pal.cardBg, pal.surfaceContainer, pal.dark ? 0.42f : 0.36f);
                const COLORREF selBaseFill = blendColor(pal.cardBg, pal.primaryContainer, pal.dark ? 0.36f : 0.44f);
                COLORREF tileFill = blendColor(baseFill, selBaseFill, selT);
                const float hovPressA = std::max(0.05f * hovT, 0.095f * preT);
                if (hovPressA > 0.002f) {
                    const COLORREF tintTarget = blendColor(pal.onSurface, pal.primary, selT);
                    tileFill = blendColor(tileFill, tintTarget, hovPressA);
                }
                const COLORREF tileStroke = blendColor(pal.outlineVariant, pal.primary, selT);
                const float restA = pal.dark ? 80.0f : 95.0f;
                const float hovA = std::max(restA, 135.0f * hovT + 140.0f * preT);
                const float strokeAF = hovA + (220.0f - hovA) * selT;
                const BYTE strokeAlpha = static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(strokeAF)), 0, 255));
                const float strokeW = 1.0f + 0.5f * selT;
                px::fillStrokeRoundRectAlpha(dc, trc, rowR, tileFill, 255, tileStroke, strokeAlpha, strokeW);

                const COLORREF topC = (i == 0) ? sysAccentPreview_.primaryContainer : presets[i].swatchTop;
                const COLORREF blC = (i == 0) ? sysAccentPreview_.secondaryContainer : presets[i].swatchBottomLeft;
                const COLORREF brC = (i == 0) ? sysAccentPreview_.primary : presets[i].swatchBottomRight;
                px::drawPixelSwatch(dc, settingsSwatchRects_[i], topC, blC, brC, sel, hov, pal, dpi, selT, hovT);

                const RECT cap{trc.left + px::dpiScale(6, dpi), settingsSwatchRects_[i].bottom + px::dpiScale(8, dpi),
                    trc.right - px::dpiScale(6, dpi), trc.bottom - px::dpiScale(6, dpi)};
                const COLORREF baseCapFg = blendColor(pal.onSurfaceVariant, pal.onSurface, hovT);
                const COLORREF capFg = blendColor(baseCapFg, pal.primary, selT);
                px::drawText(dc, cap, accentPresetName(presets[i], lang_), capFg,
                    sel ? uiSmallBoldFont_ : uiSmallFont_, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            }
        }
    } else {
        // --- Fonts Sub-page ---
        const bool eng = isEnglishUi();
        if (rectsIntersect(settingsSubTitleRect_, settingsViewportRect_) &&
            (rectsIntersect(settingsSubTitleRect_, dirty) || rectsIntersect(settingsSubBackRect_, dirty) ||
             rectsIntersect(settingsFontResetRect_, dirty))) {
            drawSubBackBtn();
            px::drawText(dc, settingsSubTitleRect_, tr(L"\u5B57\u4F53", L"Fonts"),
                pal.onSurface, titleFont_, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

            const bool resetEnabled = !cfg_.chineseFont.empty() || !cfg_.englishFont.empty();
            const std::wstring_view resetLbl = tr(L"\u6062\u590D\u9ED8\u8BA4", L"Reset Defaults");
            const float hovT = resetEnabled ? hoverWeight(ID_SETTINGS_FONT_RESET) : 0.0f;
            const float preT = resetEnabled ? pressWeight(ID_SETTINGS_FONT_RESET) : 0.0f;
            if (resetEnabled) {
                const float stateA = std::max(0.09f * hovT, 0.16f * preT);
                const COLORREF bg = (stateA > 0.002f) ? blendColor(pal.cardBg, pal.primary, stateA) : pal.cardBg;
                const COLORREF rim = blendColor(pal.outlineVariant, pal.primary, std::max(hovT, preT));
                px::fillStrokeRoundRect(dc, settingsFontResetRect_, chipR, bg, rim, 1.0f);
                px::drawText(dc, settingsFontResetRect_, resetLbl, pal.primary,
                    uiCaptionFont_, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            } else {
                px::fillStrokeRoundRectAlpha(dc, settingsFontResetRect_, chipR,
                    pal.cardBg, 120, pal.outlineVariant, 95, 1.0f);
                px::drawText(dc, settingsFontResetRect_, resetLbl,
                    blendColor(pal.cardBg, pal.onSurfaceVariant, 0.50f),
                    uiCaptionFont_, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            }
        }

        // Category Switcher, Search & Installed Fonts
        if (rectsIntersect(settingsFontListCardRect_, settingsViewportRect_) &&
            rectsIntersect(settingsFontListCardRect_, dirty)) {
            px::drawCard(dc, settingsFontListCardRect_, cardR, pal.cardBg, pal.outlineVariant, pal.dark);
            px::ScopedOpaqueSurface fontListOpaque(dc, makeCardOpaqueBounds(settingsFontListCardRect_));

            if (rectsIntersect(settingsFontCatSegRect_, settingsViewportRect_) &&
                rectsIntersect(settingsFontCatSegRect_, dirty)) {
                std::vector<px::SegmentedItem> catItems;
                std::vector<float> catHovW;
                catItems.reserve(kFontCategoryCount);
                catHovW.reserve(kFontCategoryCount);
                int hov = -1, pre = -1;
                for (size_t i = 0; i < kFontCategoryCount; ++i) {
                    catItems.push_back({fontCategoryLabel(static_cast<FontCategory>(i), eng), px::Icon::None});
                    catHovW.push_back(hoverWeight(static_cast<UINT>(ID_SETTINGS_FONT_CAT_BASE + i)));
                    if (hoveredId_ == static_cast<int>(ID_SETTINGS_FONT_CAT_BASE + i)) hov = static_cast<int>(i);
                    if (pressedId_ == static_cast<int>(ID_SETTINGS_FONT_CAT_BASE + i)) pre = static_cast<int>(i);
                }
                px::drawSegmentedControl(dc, settingsFontCatSegRect_, catItems,
                    static_cast<int>(fontCategory_), hov, pre, pal, uiCaptionFont_, dpi,
                    -1.0f, -1, static_cast<float>(fontCatSegSpring_.pos), fontCatSegPrev_,
                    &settingsFontCatSegWeights_, catHovW.data());
            }

            if (rectsIntersect(settingsFontSearchRect_, settingsViewportRect_) &&
                rectsIntersect(settingsFontSearchRect_, dirty)) {
                const int clearReserve = (settingsFontSearchClearRect_.right > settingsFontSearchClearRect_.left)
                    ? px::dpiScale(26, dpi) : 0;
                drawTextEditField(dc, settingsFontSearchRect_, fontSearchEdit_,
                    tr(L"\u641C\u7D22\u5B57\u4F53...", L"Search fonts..."),
                    fontSearchFocused_, false, pal, uiSmallFont_, dpi,
                    px::dpiScaleF(apple::kSegmentedRadiusDp, dpi), px::dpiScale(10, dpi), clearReserve,
                    static_cast<float>(fontSearchFocusSpring_.pos));
                if (clearReserve > 0) {
                    const float clrHovT = hoverWeight(ID_SETTINGS_FONT_SEARCH_CLEAR);
                    const float clrPreT = pressWeight(ID_SETTINGS_FONT_SEARCH_CLEAR);
                    const float clrA = std::max(0.08f * clrHovT, 0.14f * clrPreT);
                    if (clrA > 0.002f) {
                        px::fillRoundRect(dc, settingsFontSearchClearRect_, px::dpiScaleF(4.0f, dpi),
                            blendColor(pal.surfaceContainerLow, pal.onSurface, clrA));
                    }
                    px::drawIcon(dc, centeredSquareRect(settingsFontSearchClearRect_, px::dpiScale(12, dpi)),
                        px::Icon::Close, pal.onSurfaceVariant, 1.8f);
                }
            }

            if (fontRows_.empty()) {
                const RECT emptyRc{colL + cardPad, settingsFontSearchRect_.bottom + px::dpiScale(10, dpi),
                    colR - cardPad, settingsFontListCardRect_.bottom - px::dpiScale(10, dpi)};
                if (rectsIntersect(emptyRc, settingsViewportRect_)) {
                    px::drawText(dc, emptyRc, tr(L"\u672A\u627E\u5230\u5339\u914D\u7684\u5B57\u4F53", L"No matching fonts found"),
                        pal.onSurfaceVariant, uiSmallFont_, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                }
            } else {
                const int checkSz = px::dpiScale(15, dpi);
                const int checkSlot = px::dpiScale(22, dpi);
                for (size_t ri = 0; ri < fontRows_.size(); ++ri) {
                    const auto& row = fontRows_[ri];
                    if (row.rowRect.bottom < settingsViewportRect_.top || row.rowRect.top > settingsViewportRect_.bottom ||
                        !rectsIntersect(row.rowRect, dirty)) {
                        continue;
                    }
                    float selT = fontRowSelectFade_.valueFor(static_cast<int>(row.id));
                    if (!fontRowSelectFade_.hasActiveMotion() && selT <= 0.001f && row.selected) {
                        selT = 1.0f;
                    }
                    const float selSmooth = selT * selT * (3.0f - 2.0f * selT);
                    const float hovT = hoverWeight(row.id);
                    const float preT = pressWeight(row.id);
                    const float hovPressA = std::max(0.045f * hovT, 0.08f * preT);
                    if (selSmooth > 0.005f || hovPressA > 0.002f) {
                        COLORREF fill = pal.cardBg;
                        if (selSmooth > 0.005f) {
                            fill = blendColor(fill, pal.primaryContainer, (pal.dark ? 0.36f : 0.48f) * selSmooth);
                        }
                        if (hovPressA > 0.002f) {
                            const COLORREF tint = blendColor(pal.onSurface, pal.primary, selSmooth);
                            fill = blendColor(fill, tint, hovPressA);
                        }
                        px::fillRoundRect(dc, row.rowRect, rowR, fill);
                    }
                    if (ri + 1 < fontRows_.size()) {
                        drawRowDivider(row.rowRect.bottom);
                    }

                    const int cy = (row.rowRect.top + row.rowRect.bottom) / 2;
                    int leftX = colL + cardPad;
                    if (selSmooth > 0.02f) {
                        const float scale = 0.55f + 0.45f * selSmooth;
                        const int drawSz = std::max(6, static_cast<int>(std::lround(static_cast<float>(checkSz) * scale)));
                        const int icx = leftX + checkSz / 2;
                        const BYTE chkAlpha = static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(255.0f * selSmooth)), 0, 255));
                        px::drawIcon(dc, RECT{icx - drawSz / 2, cy - drawSz / 2, icx - drawSz / 2 + drawSz, cy - drawSz / 2 + drawSz},
                            px::Icon::Check, pal.primary, 2.0f, chkAlpha);
                    }
                    leftX += checkSlot;

                    const int rightX = colR - cardPad;
                    const COLORREF nameFg = blendColor(pal.onSurface, pal.primary, selSmooth);
                    if (!row.subLabel.empty() && rightX > leftX + px::dpiScale(80, dpi)) {
                        px::drawText(dc, RECT{leftX, row.rowRect.top + px::dpiScale(5, dpi), rightX, cy + px::dpiScale(2, dpi)},
                            row.displayName, nameFg, row.selected ? uiSmallBoldFont_ : uiMediumFont_,
                            DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                        px::drawText(dc, RECT{leftX, cy + px::dpiScale(1, dpi), rightX, row.rowRect.bottom - px::dpiScale(4, dpi)},
                            row.subLabel, pal.onSurfaceVariant, uiCaptionFont_,
                            DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                    } else if (rightX > leftX + px::dpiScale(20, dpi)) {
                        px::drawText(dc, RECT{leftX, row.rowRect.top, rightX, row.rowRect.bottom},
                            row.displayName, nameFg, row.selected ? uiSmallBoldFont_ : uiMediumFont_,
                            DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                    }
                }
            }
        }
    }

    if (rectsIntersect(dirty, wsScrollTrackRect_)) {
        paintWorkspaceScrollbar(dc, dpi);
    }
}

// ---------------------------------------------------------------------------
// Settings Input & Command Handling
// ---------------------------------------------------------------------------
void UiApp::invalidateSettingsItem(int id) {
    if (!window_ || id == 0) return;
    if (id == static_cast<int>(ID_WIN_MIN)) { InvalidateRect(window_, &winMinRect_, FALSE); return; }
    if (id == static_cast<int>(ID_WIN_MAX)) { InvalidateRect(window_, &winMaxRect_, FALSE); return; }
    if (id == static_cast<int>(ID_WIN_CLOSE)) { InvalidateRect(window_, &winCloseRect_, FALSE); return; }
    if (id >= static_cast<int>(ID_SETTINGS_SWITCH_SCHEDULE) && id <= static_cast<int>(ID_SETTINGS_SWITCH_SYSTEM)) {
        InvalidateRect(window_, &settingsSwitchModeSegRect_, FALSE);
        return;
    }
    if (id >= static_cast<int>(ID_SETTINGS_THEME_SYS) && id <= static_cast<int>(ID_SETTINGS_THEME_DARK)) {
        InvalidateRect(window_, &settingsThemeSegRect_, FALSE);
        return;
    }
    if (id >= static_cast<int>(ID_SETTINGS_BACKDROP_SOLID) && id <= static_cast<int>(ID_SETTINGS_BACKDROP_ACRYLIC)) {
        if (settingsBackdropSegRect_.right > settingsBackdropSegRect_.left) {
            InvalidateRect(window_, &settingsBackdropSegRect_, FALSE);
        }
        return;
    }
    if (id >= static_cast<int>(ID_SETTINGS_LANG_SYS) && id <= static_cast<int>(ID_SETTINGS_LANG_EN)) {
        InvalidateRect(window_, &settingsLangSegRect_, FALSE);
        return;
    }
    if (id >= static_cast<int>(ID_SETTINGS_RAIL_LEFT) && id <= static_cast<int>(ID_SETTINGS_RAIL_BOTTOM)) {
        InvalidateRect(window_, &settingsRailSegRect_, FALSE);
        return;
    }
    if (id >= static_cast<int>(ID_SETTINGS_FONT_CAT_BASE) &&
        id < static_cast<int>(ID_SETTINGS_FONT_CAT_BASE + kFontCategoryCount)) {
        InvalidateRect(window_, &settingsFontCatSegRect_, FALSE);
        return;
    }
    for (const auto& h : settingsHits_) {
        if (static_cast<int>(h.id) == id) {
            RECT r = h.rect;
            InflateRect(&r, 2, 2);
            InvalidateRect(window_, &r, FALSE);
            return;
        }
    }
    InvalidateRect(window_, &settingsViewportRect_, FALSE);
}

bool UiApp::handleSettingsMouseMove(int x, int y) {
    if (fontSearchSelecting_ && settingsSubPage_ == SettingsSubPage::Fonts && fontSearchFocused_) {
        HDC dc = window_ ? GetDC(window_) : nullptr;
        const int dpi = window_ ? px::windowDpi(window_) : 96;
        fontSearchEdit_.setCaretFromX(dc, uiSmallFont_, x - (settingsFontSearchRect_.left + px::dpiScale(10, dpi)), true);
        if (dc) ReleaseDC(window_, dc);
        fontSearchEdit_.caretOn = true;
        InvalidateRect(window_, &settingsFontSearchRect_, FALSE);
        return true;
    }

    int nextHover = 0;
    if (ptIn(settingsViewportRect_, x, y)) {
        for (const auto& h : settingsHits_) {
            if (ptIn(h.rect, x, y)) {
                nextHover = static_cast<int>(h.id);
                break;
            }
        }
    }
    if (nextHover != hoveredId_) {
        const int prevHover = hoveredId_;
        hoveredId_ = nextHover;
        settingsHoverFade_.setActiveId(nextHover);
        if (pressedId_ != 0) {
            settingsPressFade_.setActiveId((nextHover == pressedId_) ? pressedId_ : 0);
        }
        ensureSettingsAnimTimer();
        invalidateSettingsItem(prevHover);
        invalidateSettingsItem(hoveredId_);
    }
    return nextHover != 0;
}

bool UiApp::handleSettingsLButtonDown(int x, int y) {
    if (!ptIn(settingsViewportRect_, x, y)) {
        setFontSearchFocused(false);
        return false;
    }

    int hitId = 0;
    for (const auto& h : settingsHits_) {
        if (ptIn(h.rect, x, y)) {
            hitId = static_cast<int>(h.id);
            break;
        }
    }

    if (hitId == static_cast<int>(ID_SETTINGS_FONT_SEARCH) && settingsSubPage_ == SettingsSubPage::Fonts) {
        setFontSearchFocused(true);
        fontSearchSelecting_ = true;
        pressedId_ = 0;
        if (window_) {
            SetCapture(window_);
            HDC dc = GetDC(window_);
            const int dpi = px::windowDpi(window_);
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            fontSearchEdit_.setCaretFromX(dc, uiSmallFont_, x - (settingsFontSearchRect_.left + px::dpiScale(10, dpi)), shift);
            fontSearchEdit_.updateImePosition(window_, settingsFontSearchRect_, dc, uiSmallFont_, dpi);
            if (dc) ReleaseDC(window_, dc);
            InvalidateRect(window_, &settingsFontSearchRect_, FALSE);
        }
        return true;
    }

    if (fontSearchFocused_ && hitId != static_cast<int>(ID_SETTINGS_FONT_SEARCH_CLEAR)) {
        setFontSearchFocused(false);
        InvalidateRect(window_, &settingsFontSearchRect_, FALSE);
    }

    if (hitId != 0) {
        pressedId_ = hitId;
        settingsPressFade_.setActiveId(hitId);
        if (window_) SetCapture(window_);
        if (hitId == static_cast<int>(ID_SETTINGS_AUTO_SWITCH)) {
            autoSwitchAnim_.press.target = 1.0;
        } else if (hitId == static_cast<int>(ID_SETTINGS_START_ON_BOOT)) {
            bootSwitchAnim_.press.target = 1.0;
        } else if (hitId == static_cast<int>(ID_SETTINGS_MINIMIZE_TO_TRAY)) {
            traySwitchAnim_.press.target = 1.0;
        } else if (hitId == static_cast<int>(ID_SETTINGS_ZERO_RESIDENT)) {
            zeroResSwitchAnim_.press.target = 1.0;
        }
        ensureSettingsAnimTimer();
        invalidateSettingsItem(hitId);
        return true;
    }
    return false;
}

bool UiApp::handleSettingsLButtonUp(int x, int y, int wasPressed) {
    if (fontSearchSelecting_) {
        fontSearchSelecting_ = false;
        if (window_ && GetCapture() == window_) ReleaseCapture();
        return true;
    }
    settingsPressFade_.setActiveId(0);
    if (autoSwitchAnim_.press.target > 0.5 || bootSwitchAnim_.press.target > 0.5 ||
        traySwitchAnim_.press.target > 0.5 || zeroResSwitchAnim_.press.target > 0.5 ||
        settingsPressFade_.hasActiveMotion()) {
        autoSwitchAnim_.press.target = 0.0;
        bootSwitchAnim_.press.target = 0.0;
        traySwitchAnim_.press.target = 0.0;
        zeroResSwitchAnim_.press.target = 0.0;
        ensureSettingsAnimTimer();
    }
    if (wasPressed == 0) return false;
    int hitId = 0;
    if (ptIn(settingsViewportRect_, x, y)) {
        for (const auto& h : settingsHits_) {
            if (ptIn(h.rect, x, y)) {
                hitId = static_cast<int>(h.id);
                break;
            }
        }
    }
    if (hitId != 0 && hitId == wasPressed) {
        return handleSettingsCommand(static_cast<UINT>(hitId));
    }
    return false;
}

bool UiApp::handleSettingsClick(int x, int y) {
    return handleSettingsLButtonUp(x, y, pressedId_);
}

void UiApp::ensureResidentDaemonRunning() {
    if (dw::FindIpcWindow(dw::kDaemonWindowClass, true) != nullptr) return;
    const std::wstring daemonExe = JoinPath(ExeDir(), L"DynamicWallpapers.exe");
    if (!FileExists(daemonExe)) return;
    std::wstring cmd = L"\"" + daemonExe + L"\" --autostart";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(daemonExe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                       0, nullptr, ExeDir().c_str(), &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}

void UiApp::syncBackgroundTaskSchedules() {
    std::wstring daemonExe = JoinPath(ExeDir(), L"DynamicWallpapers.exe");
    if (!FileExists(daemonExe)) daemonExe = ExePath();
    AutoStartEngine eng = AutoStartEngine::None;
    const bool ok = dw::SyncZeroResidentTasks(
        cfg_.zeroResident, cfg_.autoSwitch, cfg_.switchMode, cfg_.startOnBoot,
        cfg_.dayStart, cfg_.nightStart, daemonExe, &eng);
    if (ok) {
        autoStartEngine_ = cfg_.startOnBoot ? eng : AutoStartEngine::None;
    } else if (cfg_.zeroResident && cfg_.autoSwitch && cfg_.switchMode == 0) {
        // Task Scheduler unavailable: fall back gracefully to normal resident mode.
        cfg_.zeroResident = false;
        SaveConfig(cfg_);
        zeroResSwitchAnim_.pos.target = 0.0;
    }
}

bool UiApp::handleSettingsCommand(UINT id) {
    if (id == ID_SETTINGS_BACK) {
        setSettingsSubPage(SettingsSubPage::Root);
        return true;
    }
    if (id == ID_SETTINGS_OPEN_PALETTE) {
        setSettingsSubPage(SettingsSubPage::Palette);
        return true;
    }
    if (id == ID_SETTINGS_OPEN_FONTS) {
        setSettingsSubPage(SettingsSubPage::Fonts);
        return true;
    }
    if (id == ID_SETTINGS_SWITCH_SCHEDULE || id == ID_SETTINGS_SWITCH_SYSTEM) {
        const int nextMode = (id == ID_SETTINGS_SWITCH_SYSTEM) ? 1 : 0;
        if (cfg_.switchMode != nextMode) {
            switchModeSegPrev_ = std::clamp(cfg_.switchMode, 0, 1);
            cfg_.switchMode = nextMode;
            SaveConfig(cfg_);
            if (cfg_.zeroResident) {
                syncBackgroundTaskSchedules();
                if (cfg_.switchMode == 1) {
                    ensureResidentDaemonRunning();
                } else if (cfg_.autoSwitch) {
                    dw::SendIpcToDaemon(dw::IpcCmd::QuitDaemon, L"", 500);
                }
            }
            switchModeSegSpring_.target = static_cast<double>(nextMode);
            scheduleEnabledSpring_.target = (nextMode == 0) ? 1.0 : 0.0;
            zeroResSwitchAnim_.pos.target = (nextMode == 0 && cfg_.zeroResident) ? 1.0 : 0.0;
            if (window_) layoutSettingsPage(px::windowDpi(window_));
            ensureSettingsAnimTimer(true);
            invalidateTopBar();
            invalidateWorkspace();
            notifyDaemonConfigChanged();
        }
        return true;
    }
    if (id == ID_SETTINGS_DAY_DEC || id == ID_SETTINGS_DAY_INC) {
        if (cfg_.switchMode == 0) {
            cfg_.dayStart = wrapDayMinutes(cfg_.dayStart + ((id == ID_SETTINGS_DAY_INC) ? 30 : -30));
            SaveConfig(cfg_);
            if (cfg_.zeroResident && cfg_.autoSwitch) syncBackgroundTaskSchedules();
            notifyDaemonConfigChanged();
            invalidateTopBar();
            invalidateWorkspace();
        }
        return true;
    }
    if (id == ID_SETTINGS_NIGHT_DEC || id == ID_SETTINGS_NIGHT_INC) {
        if (cfg_.switchMode == 0) {
            cfg_.nightStart = wrapDayMinutes(cfg_.nightStart + ((id == ID_SETTINGS_NIGHT_INC) ? 30 : -30));
            SaveConfig(cfg_);
            if (cfg_.zeroResident && cfg_.autoSwitch) syncBackgroundTaskSchedules();
            notifyDaemonConfigChanged();
            invalidateTopBar();
            invalidateWorkspace();
        }
        return true;
    }
    if (id >= ID_SETTINGS_THEME_SYS && id <= ID_SETTINGS_THEME_DARK) {
        const int nextApp = static_cast<int>(id - ID_SETTINGS_THEME_SYS);
        if (cfg_.appearance != nextApp) {
            settingsThemeSegPrev_ = std::clamp(static_cast<int>(std::lround(settingsThemeSegSpring_.pos)), 0, 2);
            cfg_.appearance = nextApp;
            SaveConfig(cfg_);
            settingsThemeSegSpring_.target = static_cast<double>(nextApp);
            refreshThemeAndPalette(true);
            ensureSettingsAnimTimer(true);
            notifyDaemonConfigChanged();
        }
        return true;
    }
    if (id >= ID_SETTINGS_BACKDROP_SOLID && id <= ID_SETTINGS_BACKDROP_ACRYLIC) {
        if (!windowMaterialSupported()) return true;
        const int nextBd = static_cast<int>(id - ID_SETTINGS_BACKDROP_SOLID);
        if (cfg_.backdropMode != nextBd) {
            settingsBackdropSegPrev_ = std::clamp(static_cast<int>(std::lround(settingsBackdropSegSpring_.pos)), 0, 2);
            cfg_.backdropMode = nextBd;
            options_.forceSolidBackdrop = false;
            options_.forceMicaBackdrop = false;
            options_.forceAcrylicBackdrop = false;
            SaveConfig(cfg_);
            settingsBackdropSegSpring_.target = static_cast<double>(nextBd);
            refreshThemeAndPalette(true);
            ensureSettingsAnimTimer(true);
        }
        return true;
    }
    if (id >= ID_SETTINGS_LANG_SYS && id <= ID_SETTINGS_LANG_EN) {
        const int idx = static_cast<int>(id - ID_SETTINGS_LANG_SYS);
        const AppLanguage nextLang = indexToLanguage(idx);
        if (cfg_.language != nextLang) {
            langSegPrev_ = std::clamp(static_cast<int>(std::lround(langSegSpring_.pos)), 0, 2);
            cfg_.language = nextLang;
            SaveConfig(cfg_);
            langSegSpring_.target = static_cast<double>(idx);
            refreshThemeAndPalette(true);
            ensureSettingsAnimTimer(true);
            notifyDaemonConfigChanged();
        }
        return true;
    }
    if (id >= ID_SETTINGS_RAIL_LEFT && id <= ID_SETTINGS_RAIL_BOTTOM) {
        setRailPosition(static_cast<RailPosition>(id - ID_SETTINGS_RAIL_LEFT));
        return true;
    }
    if (id == ID_SETTINGS_AUTO_SWITCH) {
        cfg_.autoSwitch = !cfg_.autoSwitch;
        SaveConfig(cfg_);
        if (cfg_.zeroResident && cfg_.switchMode == 0) {
            syncBackgroundTaskSchedules();
            if (cfg_.autoSwitch) dw::SendIpcToDaemon(dw::IpcCmd::QuitDaemon, L"", 500);
        }
        notifyDaemonConfigChanged();
        autoSwitchAnim_.pos.target = cfg_.autoSwitch ? 1.0 : 0.0;
        ensureSettingsAnimTimer();
        invalidateTopBar();
        invalidateWorkspace();
        return true;
    }
    if (id == ID_SETTINGS_START_ON_BOOT) {
        const bool desired = !cfg_.startOnBoot;
        std::wstring daemonExe = JoinPath(ExeDir(), L"DynamicWallpapers.exe");
        if (!FileExists(daemonExe)) daemonExe = ExePath();
        AutoStartEngine eng = AutoStartEngine::None;
        if (dw::SyncZeroResidentTasks(cfg_.zeroResident, cfg_.autoSwitch, cfg_.switchMode,
                                      desired, cfg_.dayStart, cfg_.nightStart, daemonExe, &eng)) {
            cfg_.startOnBoot = desired;
            autoStartEngine_ = desired ? eng : AutoStartEngine::None;
        } else {
            refreshAutoStartStatus();
            cfg_.startOnBoot = (autoStartEngine_ != AutoStartEngine::None);
        }
        SaveConfig(cfg_);
        notifyDaemonConfigChanged();
        bootSwitchAnim_.pos.target = cfg_.startOnBoot ? 1.0 : 0.0;
        ensureSettingsAnimTimer();
        invalidateWorkspace();
        if (cfg_.startOnBoot) {
            const DeploymentPathAdvice adv = EvaluateDeploymentPath(ExeDir());
            if (!adv.recommended) {
                showToast(tr(
                    L"\u5DF2\u5F00\u542F\u81EA\u542F\uFF08\u5EFA\u8BAE\u5B89\u88C5\u81F3\u7CFB\u7EDF\u76D8 %LOCALAPPDATA%\\Programs \u4EE5\u63D0\u901F\u51B7\u542F\u52A8\uFF09",
                    L"Autostart enabled (install to system SSD ASCII path for fastest boot)"));
            } else {
                showToast(autoStartEngine_ == AutoStartEngine::Registry
                    ? tr(L"\u5DF2\u5F00\u542F\u5F00\u673A\u81EA\u542F\uFF08\u6CE8\u518C\u8868\u517C\u5BB9\u6A21\u5F0F\uFF09",
                         L"Autostart enabled (Registry mode)")
                    : tr(L"\u5DF2\u5F00\u542F Task Scheduler \u6781\u901F\u5F00\u673A\u81EA\u542F",
                         L"Task Scheduler instant autostart enabled"));
            }
        } else {
            showToast(tr(L"\u5DF2\u5173\u95ED\u5F00\u673A\u81EA\u52A8\u542F\u52A8", L"Autostart disabled"));
        }
        return true;
    }
    if (id == ID_SETTINGS_MINIMIZE_TO_TRAY) {
        cfg_.minimizeToTray = !cfg_.minimizeToTray;
        SaveConfig(cfg_);
        notifyDaemonConfigChanged();
        traySwitchAnim_.pos.target = cfg_.minimizeToTray ? 1.0 : 0.0;
        ensureSettingsAnimTimer();
        invalidateWorkspace();
        return true;
    }
    if (id == ID_SETTINGS_ZERO_RESIDENT) {
        if (cfg_.switchMode != 0) return true;
        cfg_.zeroResident = !cfg_.zeroResident;
        SaveConfig(cfg_);
        syncBackgroundTaskSchedules();
        if (cfg_.zeroResident && cfg_.autoSwitch) {
            dw::SendIpcToDaemon(dw::IpcCmd::QuitDaemon, L"", 500);
            showToast(tr(
                L"\u5DF2\u542F\u7528\u5B9A\u65F6\u65E0\u5E38\u9A7B\u6A21\u5F0F\uFF08\u540E\u53F0 0 \u8FDB\u7A0B / 0 MB\uFF09",
                L"Zero-resident scheduled mode enabled (0 processes, 0 MB)"));
        } else {
            ensureResidentDaemonRunning();
            notifyDaemonConfigChanged();
            showToast(tr(
                L"\u5DF2\u6062\u590D\u540E\u53F0\u5B88\u62A4\u5E38\u9A7B\u6A21\u5F0F",
                L"Background daemon mode restored"));
        }
        zeroResSwitchAnim_.pos.target = cfg_.zeroResident ? 1.0 : 0.0;
        ensureSettingsAnimTimer();
        invalidateWorkspace();
        return true;
    }
    if (id >= ID_SETTINGS_ACCENT_BASE && id < ID_SETTINGS_ACCENT_BASE + kAccentPresetCount) {
        const int idx = static_cast<int>(id - ID_SETTINGS_ACCENT_BASE);
        if (cfg_.accentIndex != idx) {
            cfg_.accentIndex = idx;
            SaveConfig(cfg_);
            for (size_t i = 0; i < kAccentPresetCount; ++i) {
                swatchSelectSprings_[i].target = (static_cast<int>(i) == idx) ? 1.0 : 0.0;
            }
            refreshThemeAndPalette(true);
            ensureSettingsAnimTimer(true);
        }
        return true;
    }
    if (id == ID_SETTINGS_FONT_RESET) {
        if (!cfg_.chineseFont.empty() || !cfg_.englishFont.empty()) {
            cfg_.chineseFont.clear();
            cfg_.englishFont.clear();
            SaveConfig(cfg_);
            refreshThemeAndPalette(true);
            syncFontSelectFadeFromConfig(false);
            ensureSettingsAnimTimer(true);
            showToast(tr(L"\u5DF2\u6062\u590D\u7CFB\u7EDF\u9ED8\u8BA4\u5B57\u4F53", L"Restored system default fonts"));
        }
        return true;
    }
    if (id == ID_SETTINGS_FONT_SEARCH_CLEAR) {
        fontSearchEdit_.text.clear();
        fontSearchEdit_.preedit.clear();
        fontSearchEdit_.caret = 0;
        fontSearchEdit_.clearSel();
        settingsScrollY_ = 0;
        settingsSmoothCurY_ = 0.0;
        settingsSmoothTargetY_ = 0.0;
        if (window_) layoutSettingsPage(px::windowDpi(window_));
        syncFontSelectFadeFromConfig(true);
        invalidateWorkspace();
        return true;
    }
    if (id >= ID_SETTINGS_FONT_CAT_BASE && id < ID_SETTINGS_FONT_CAT_BASE + kFontCategoryCount) {
        const int idx = static_cast<int>(id - ID_SETTINGS_FONT_CAT_BASE);
        const FontCategory nextCat = static_cast<FontCategory>(idx);
        if (fontCategory_ != nextCat) {
            fontCatSegPrev_ = std::clamp(static_cast<int>(std::lround(fontCatSegSpring_.pos)), 0, static_cast<int>(kFontCategoryCount) - 1);
            fontCategory_ = nextCat;
            settingsScrollY_ = 0;
            settingsSmoothCurY_ = 0.0;
            settingsSmoothTargetY_ = 0.0;
            fontCatSegSpring_.target = static_cast<double>(idx);
            if (window_) layoutSettingsPage(px::windowDpi(window_));
            syncFontSelectFadeFromConfig(true);
            ensureSettingsAnimTimer(true);
            invalidateWorkspace();
        }
        return true;
    }
    if (id >= ID_SETTINGS_FONT_ITEM_BASE && id < ID_SETTINGS_FONT_ITEM_BASE + 4096) {
        for (const auto& row : fontRows_) {
            if (row.id == id) {
                std::wstring& targetSlot = (fontCategory_ == FontCategory::Chinese)
                    ? cfg_.chineseFont : cfg_.englishFont;
                if (targetSlot != row.familyName) {
                    targetSlot = row.familyName;
                    SaveConfig(cfg_);
                    fontRowSelectFade_.setActiveId(static_cast<int>(row.id));
                    refreshThemeAndPalette(true);
                    ensureSettingsAnimTimer(true);
                }
                return true;
            }
        }
        return true;
    }
    return false;
}

} // namespace dw
