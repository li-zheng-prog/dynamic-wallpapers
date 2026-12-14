// ============================================================================
// ui_themes_page.cpp - Integrated top bar, responsive theme library grid,
//                      async PBGRA thumbnails, smooth scroll & overlay bar.
// ============================================================================
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>

namespace Gdiplus {
using std::max;
using std::min;
}
#include <gdiplus.h>

#include "ui_app.h"
#include "ui_dialogs.h"
#include "ui_internal.h"
#include "ui_kit/apple_corners.h"
#include "ui_kit/pixel_dialog.h"

namespace dw {
using namespace dw::ui_detail;

namespace {

// RAII guard to hide the floating navigation overlay while a modal overlay is open.
struct ScopedHideRailOverlay {
    HWND rail = nullptr;
    bool wasVisible = false;
    explicit ScopedHideRailOverlay(HWND r) : rail(r), wasVisible(r && IsWindowVisible(r)) {
        if (wasVisible) ShowWindow(rail, SW_HIDE);
    }
    ~ScopedHideRailOverlay() {
        if (wasVisible && rail && IsWindow(rail)) ShowWindow(rail, SW_SHOWNOACTIVATE);
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Zero-copy ThumbImage wrapper
// ---------------------------------------------------------------------------
std::unique_ptr<ThumbImage> ThumbImage::fromResult(ThumbResult&& result) {
    if (result.width == 0 || result.height == 0 || result.pixels.empty()) return nullptr;
    const size_t expected = static_cast<size_t>(result.width) * static_cast<size_t>(result.height) * 4u;
    if (result.pixels.size() < expected) return nullptr;

    auto img = std::make_unique<ThumbImage>();
    img->width = result.width;
    img->height = result.height;
    img->pixels = std::move(result.pixels);
    auto bmp = std::make_unique<Gdiplus::Bitmap>(
        static_cast<INT>(img->width),
        static_cast<INT>(img->height),
        static_cast<INT>(img->width * 4u),
        PixelFormat32bppPARGB,
        img->pixels.data());
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) return nullptr;
    img->bitmap = std::move(bmp);
    return img;
}

// ---------------------------------------------------------------------------
// Top Bar Rendering
// ---------------------------------------------------------------------------
void UiApp::paintTopBar(HDC dc, int dpi) {
    const MaterialPalette& pal = renderPalette_;
    // Logo (20 dp continuous squircle)
    if (logoRect_.right > logoRect_.left && logoRect_.bottom > logoRect_.top) {
        const float logoR = px::dpiScaleF(5.0f, dpi);
        if (logoBitmap_) {
            px::drawBitmapCover(dc, logoBitmap_.get(), logoRect_, logoR, inSizeMove_, 255);
        } else {
            px::fillRoundRect(dc, logoRect_, logoR, pal.primaryContainer);
            px::drawIcon(dc, centeredSquareRect(logoRect_, px::dpiScale(13, dpi)),
                px::Icon::Wallpaper, pal.onPrimaryContainer, 1.6f);
        }
    }

    // Application Title
    if (titleRect_.right > titleRect_.left) {
        px::drawText(dc, titleRect_, L"Dynamic Wallpapers", pal.onSurface, uiSmallFont_,
            DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }
}

// ---------------------------------------------------------------------------
// Theme Library Layout & Painting
// ---------------------------------------------------------------------------
void UiApp::layoutThemesPage(int dpi) {
    hitItems_.clear();
    cardLayouts_.clear();

    const int cardW = std::max(px::dpiScale(260, dpi), workRight_ - workLeft_);
    const int cardH = std::max(px::dpiScale(140, dpi), bodyBottom_ - cardsTop_);
    workspaceCardRect_ = RECT{workLeft_, cardsTop_, workLeft_ + cardW, cardsTop_ + cardH};

    const int headerH = px::dpiScale(compactLayout_ ? 50 : 56, dpi);
    workspaceHeaderRect_ = RECT{
        workspaceCardRect_.left,
        workspaceCardRect_.top,
        workspaceCardRect_.right,
        workspaceCardRect_.top + headerH
    };

    const int padX = px::dpiScale(compactLayout_ ? 14 : 20, dpi);
    const int btnH = px::dpiScale(32, dpi);
    const int btnY = workspaceHeaderRect_.top + (headerH - btnH) / 2;
    const int btnGap = px::dpiScale(8, dpi);

    const bool eng = isEnglishUi();
    if (cachedThemesBtnDpi_ != dpi || cachedThemesBtnEng_ != eng || cachedAddBtnW_ <= 0) {
        int addW = px::dpiScale(106, dpi);
        int folderW = px::dpiScale(132, dpi);
        if (window_) {
            if (HDC tdc = GetDC(window_)) {
                const int addTextW = px::measureTextWidth(tdc, tr(L"\u6DFB\u52A0\u4E3B\u9898", L"Add Theme"), uiSmallBoldFont_);
                const int folderTextW = px::measureTextWidth(tdc, tr(L"\u6253\u5F00\u4E3B\u9898\u6587\u4EF6\u5939", L"Open Folder"), uiSmallFont_);
                addW = std::max(px::dpiScale(90, dpi), addTextW + px::dpiScale(36, dpi));
                folderW = std::max(px::dpiScale(100, dpi), folderTextW + px::dpiScale(36, dpi));
                ReleaseDC(window_, tdc);
            }
        }
        cachedThemesBtnDpi_ = dpi;
        cachedThemesBtnEng_ = eng;
        cachedAddBtnW_ = addW;
        cachedFolderBtnW_ = folderW;
    }
    const int addW = cachedAddBtnW_;
    const int folderW = cachedFolderBtnW_;

    const int addRight = workspaceHeaderRect_.right - padX;
    addThemeBtnRect_ = RECT{addRight - addW, btnY, addRight, btnY + btnH};
    openFolderBtnRect_ = RECT{addThemeBtnRect_.left - btnGap - folderW, btnY,
                              addThemeBtnRect_.left - btnGap, btnY + btnH};
    if (openFolderBtnRect_.left < workspaceHeaderRect_.left + px::dpiScale(150, dpi)) {
        openFolderBtnRect_ = RECT{0, 0, 0, 0};
    } else {
        hitItems_.push_back({ID_BTN_OPEN_FOLDER, openFolderBtnRect_});
    }
    hitItems_.push_back({ID_BTN_ADD_THEME, addThemeBtnRect_});

    const int scrollGutterW = px::dpiScale(12, dpi);
    workspaceBodyRect_ = RECT{
        workspaceCardRect_.left + px::dpiScale(2, dpi),
        workspaceHeaderRect_.bottom + 1,
        workspaceCardRect_.right - scrollGutterW,
        workspaceCardRect_.bottom - px::dpiScale(2, dpi)
    };
    wsScrollTrackRect_ = RECT{
        workspaceCardRect_.right - scrollGutterW,
        workspaceHeaderRect_.bottom + px::dpiScale(6, dpi),
        workspaceCardRect_.right - px::dpiScale(1, dpi),
        std::max(static_cast<int>(workspaceHeaderRect_.bottom + px::dpiScale(20, dpi)),
                 static_cast<int>(workspaceCardRect_.bottom - px::dpiScale(8, dpi)))
    };

    if (themes_.empty()) {
        themesContentH_ = 0;
        themesMaxScrollY_ = 0;
        themesScrollY_ = 0;
        themesSmoothCurY_ = 0.0;
        themesSmoothTargetY_ = 0.0;

        const int ctaW = px::dpiScale(176, dpi);
        const int ctaH = px::dpiScale(38, dpi);
        const int cx = (workspaceBodyRect_.left + workspaceBodyRect_.right) / 2;
        const int cy = (workspaceBodyRect_.top + workspaceBodyRect_.bottom) / 2 + px::dpiScale(44, dpi);
        emptyAddBtnRect_ = RECT{cx - ctaW / 2, cy, cx + ctaW / 2, cy + ctaH};
        hitItems_.push_back({ID_BTN_EMPTY_ADD, emptyAddBtnRect_});
        updateWorkspaceScrollbar(false);
        return;
    }

    emptyAddBtnRect_ = RECT{0, 0, 0, 0};
    const int bodyW = std::max(120, static_cast<int>(workspaceBodyRect_.right - workspaceBodyRect_.left));
    const int bodyH = std::max(100, static_cast<int>(workspaceBodyRect_.bottom - workspaceBodyRect_.top));
    const int gridPadX = padX;
    const int gridPadTop = px::dpiScale(14, dpi);
    const int gridPadBottom = px::dpiScale(18, dpi);
    const int availGridW = std::max(100, bodyW - gridPadX * 2 + scrollGutterW);

    int cols = 1;
    if (availGridW >= px::dpiScale(840, dpi)) cols = 4;
    else if (availGridW >= px::dpiScale(560, dpi)) cols = 3;
    else if (availGridW >= px::dpiScale(340, dpi)) cols = 2;

    const int colGap = px::dpiScale(14, dpi);
    const int rowGap = px::dpiScale(14, dpi);
    const int itemW = std::max(px::dpiScale(140, dpi), (availGridW - colGap * (cols - 1)) / cols);
    const int thumbPad = px::dpiScale(6, dpi);
    const int thumbW = std::max(40, itemW - thumbPad * 2);
    const int thumbH = std::max(px::dpiScale(68, dpi), MulDiv(thumbW, 10, 16));
    const int footerH = px::dpiScale(36, dpi);
    const int itemH = thumbPad + thumbH + footerH;

    const int nThemes = static_cast<int>(themes_.size());
    const int rows = (nThemes + cols - 1) / cols;
    themesContentH_ = gridPadTop + rows * itemH + std::max(0, rows - 1) * rowGap + gridPadBottom;
    themesMaxScrollY_ = std::max(0, themesContentH_ - bodyH);
    themesScrollY_ = std::clamp(themesScrollY_, 0, themesMaxScrollY_);
    themesSmoothCurY_ = std::clamp(themesSmoothCurY_, 0.0, static_cast<double>(themesMaxScrollY_));
    themesSmoothTargetY_ = std::clamp(themesSmoothTargetY_, 0.0, static_cast<double>(themesMaxScrollY_));

    const int actBtnSz = px::dpiScale(26, dpi);
    const int actBtnGap = px::dpiScale(6, dpi);
    const int actPad = px::dpiScale(8, dpi);

    cardLayouts_.reserve(themes_.size());
    for (int i = 0; i < nThemes; ++i) {
        const int r = i / cols;
        const int c = i % cols;
        const int x = workspaceBodyRect_.left + gridPadX + c * (itemW + colGap);
        const int y = workspaceBodyRect_.top + gridPadTop + r * (itemH + rowGap) - themesScrollY_;

        ThemeCardLayout cl{};
        cl.themeIndex = i;
        cl.cardRect = RECT{x, y, x + itemW, y + itemH};
        cl.thumbRect = RECT{x + thumbPad, y + thumbPad, x + itemW - thumbPad, y + thumbPad + thumbH};
        cl.titleRect = RECT{
            x + px::dpiScale(10, dpi),
            cl.thumbRect.bottom,
            x + itemW - px::dpiScale(10, dpi),
            cl.cardRect.bottom
        };
        cl.deleteBtnRect = RECT{
            cl.thumbRect.right - actPad - actBtnSz,
            cl.thumbRect.top + actPad,
            cl.thumbRect.right - actPad,
            cl.thumbRect.top + actPad + actBtnSz
        };
        cl.renameBtnRect = RECT{
            cl.deleteBtnRect.left - actBtnGap - actBtnSz,
            cl.thumbRect.top + actPad,
            cl.deleteBtnRect.left - actBtnGap,
            cl.thumbRect.top + actPad + actBtnSz
        };
        cardLayouts_.push_back(cl);

        if (rectsIntersect(cl.cardRect, workspaceBodyRect_)) {
            hitItems_.push_back({static_cast<UINT>(ID_CARD_RENAME_BASE + i), cl.renameBtnRect});
            hitItems_.push_back({static_cast<UINT>(ID_CARD_DELETE_BASE + i), cl.deleteBtnRect});
            hitItems_.push_back({static_cast<UINT>(ID_CARD_BASE + i), cl.cardRect});
        }
    }

    updateWorkspaceScrollbar(false);
    syncThumbRequests();
}

void UiApp::paintThemesPage(HDC dc, int dpi, const RECT& dirty) {
    if (!rectsIntersect(dirty, workspaceCardRect_)) return;

    const MaterialPalette& pal = renderPalette_;
    const float wsR = px::dpiScaleF(apple::kWorkspaceCardRadiusDp, dpi);
    px::drawCard(dc, workspaceCardRect_, wsR, pal.cardBg, pal.outlineVariant, pal.dark);

    const int opaquePadX = std::max(2, px::dpiScale(10, dpi));
    const RECT wsOpaqueBounds{
        workspaceCardRect_.left + opaquePadX,
        workspaceCardRect_.top + 2,
        workspaceCardRect_.right - opaquePadX,
        workspaceCardRect_.bottom - 2
    };
    px::ScopedOpaqueSurface wsOpaque(dc, wsOpaqueBounds);

    auto btnHoverT = [&](UINT id) -> float {
        const float v = mainBtnHoverFade_.valueFor(static_cast<int>(id));
        if (v > 0.001f) return v;
        return (!uiStateAnimActive_ && hoveredId_ == static_cast<int>(id)) ? 1.0f : 0.0f;
    };
    auto btnPressT = [&](UINT id) -> float {
        const float v = mainBtnPressFade_.valueFor(static_cast<int>(id));
        if (v > 0.001f) return v;
        return (!uiStateAnimActive_ && pressedId_ == static_cast<int>(id)) ? 1.0f : 0.0f;
    };

    // Header
    if (rectsIntersect(dirty, workspaceHeaderRect_)) {
        const int padX = px::dpiScale(compactLayout_ ? 14 : 20, dpi);
        const std::wstring_view heading = tr(L"\u58C1\u7EB8\u4E3B\u9898", L"Wallpaper Themes");
        const int headingW = px::measureTextWidth(dc, heading, titleFont_);
        const int titleLeft = workspaceHeaderRect_.left + padX;
        const RECT titleRc{
            titleLeft,
            workspaceHeaderRect_.top,
            std::min(static_cast<int>(workspaceHeaderRect_.right) - padX, titleLeft + headingW + px::dpiScale(6, dpi)),
            workspaceHeaderRect_.bottom
        };
        px::drawText(dc, titleRc, heading, pal.onSurface, titleFont_,
            DT_LEFT | DT_SINGLELINE | DT_VCENTER);

        const std::wstring countStr = std::to_wstring(themes_.size());
        const int badgePad = px::dpiScale(8, dpi);
        const int badgeW = std::max(px::dpiScale(24, dpi), px::measureTextWidth(dc, countStr, uiCaptionFont_) + badgePad * 2);
        const int badgeH = px::dpiScale(22, dpi);
        const int badgeY = (workspaceHeaderRect_.top + workspaceHeaderRect_.bottom - badgeH) / 2;
        const RECT badgeRc{titleRc.right + px::dpiScale(6, dpi), badgeY,
                           titleRc.right + px::dpiScale(6, dpi) + badgeW, badgeY + badgeH};
        if (badgeRc.right < (openFolderBtnRect_.right > 0 ? openFolderBtnRect_.left : addThemeBtnRect_.left) - px::dpiScale(8, dpi)) {
            px::fillRoundRect(dc, badgeRc, px::dpiScaleF(apple::kChipRadiusDp, dpi), pal.surfaceContainerHigh);
            px::drawText(dc, badgeRc, countStr, pal.onSurfaceVariant, uiCaptionFont_,
                DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        }

        const float btnR = px::dpiScaleF(apple::kButtonRadiusDp, dpi);
        if (openFolderBtnRect_.right > openFolderBtnRect_.left) {
            px::drawPillButton(dc, openFolderBtnRect_,
                tr(L"\u6253\u5F00\u4E3B\u9898\u6587\u4EF6\u5939", L"Open Folder"),
                px::Icon::FolderOpen, px::ButtonVariant::Text,
                hoveredId_ == static_cast<int>(ID_BTN_OPEN_FOLDER),
                pressedId_ == static_cast<int>(ID_BTN_OPEN_FOLDER),
                false, pal, uiSmallFont_, dpi, btnR,
                btnHoverT(ID_BTN_OPEN_FOLDER), btnPressT(ID_BTN_OPEN_FOLDER));
        }
        px::drawPillButton(dc, addThemeBtnRect_,
            tr(L"\u6DFB\u52A0\u4E3B\u9898", L"Add Theme"),
            px::Icon::Plus, px::ButtonVariant::Tonal,
            hoveredId_ == static_cast<int>(ID_BTN_ADD_THEME),
            pressedId_ == static_cast<int>(ID_BTN_ADD_THEME),
            false, pal, uiSmallBoldFont_, dpi, btnR,
            btnHoverT(ID_BTN_ADD_THEME), btnPressT(ID_BTN_ADD_THEME));

        const RECT divRc{
            workspaceHeaderRect_.left + padX,
            workspaceHeaderRect_.bottom,
            workspaceHeaderRect_.right - padX,
            workspaceHeaderRect_.bottom + 1
        };
        px::fillSolid(dc, divRc, blendColor(pal.cardBg, pal.outlineVariant, 0.55f));
    }

    // Body
    if (rectsIntersect(dirty, workspaceBodyRect_)) {
        px::ScopedClip bodyClip(dc, workspaceBodyRect_);

        if (themes_.empty()) {
            const int cx = (workspaceBodyRect_.left + workspaceBodyRect_.right) / 2;
            const int cy = (workspaceBodyRect_.top + workspaceBodyRect_.bottom) / 2;
            const int iconBox = px::dpiScale(56, dpi);
            const RECT badgeRc{cx - iconBox / 2, cy - px::dpiScale(68, dpi),
                               cx + iconBox / 2, cy - px::dpiScale(68, dpi) + iconBox};
            px::fillRoundRect(dc, badgeRc, px::dpiScaleF(apple::kThemeCardRadiusDp, dpi), pal.primaryContainer);
            px::drawIcon(dc, centeredSquareRect(badgeRc, px::dpiScale(28, dpi)),
                px::Icon::Wallpaper, pal.onPrimaryContainer, 1.8f);

            const RECT msgRc{workspaceBodyRect_.left + px::dpiScale(24, dpi), cy - px::dpiScale(2, dpi),
                             workspaceBodyRect_.right - px::dpiScale(24, dpi), cy + px::dpiScale(28, dpi)};
            px::drawText(dc, msgRc,
                tr(L"\u6682\u65E0\u52A8\u6001\u58C1\u7EB8\u4E3B\u9898\uFF0C\u62D6\u5165\u6587\u4EF6\u5939\u6216\u70B9\u51FB\u4E0B\u65B9\u6309\u94AE\u5BFC\u5165",
                   L"No wallpaper themes yet. Drop a folder or add your first theme below."),
                pal.onSurfaceVariant, uiFont_, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

            px::drawPillButton(dc, emptyAddBtnRect_,
                tr(L"\u6DFB\u52A0\u7B2C\u4E00\u5957\u4E3B\u9898", L"Add First Theme"),
                px::Icon::Plus, px::ButtonVariant::Filled,
                hoveredId_ == static_cast<int>(ID_BTN_EMPTY_ADD),
                pressedId_ == static_cast<int>(ID_BTN_EMPTY_ADD),
                false, pal, uiSmallBoldFont_, dpi,
                px::dpiScaleF(apple::kButtonRadiusDp, dpi),
                btnHoverT(ID_BTN_EMPTY_ADD), btnPressT(ID_BTN_EMPTY_ADD));
        } else {
            const float cardR = px::dpiScaleF(apple::kThemeCardRadiusDp, dpi);
            const float thumbR = apple::concentricRadius(cardR, px::dpiScaleF(6.0f, dpi),
                px::dpiScaleF(apple::kMinNestedRadiusDp, dpi));
            const float selStroke = px::dpiScaleF(2.0f, dpi);

            for (const auto& cl : cardLayouts_) {
                if (!rectsIntersect(cl.cardRect, workspaceBodyRect_) || !rectsIntersect(cl.cardRect, dirty)) {
                    continue;
                }
                const int idx = cl.themeIndex;
                const ThemeInfo& info = themes_[static_cast<size_t>(idx)];
                const bool isSelected = (!cfg_.noTheme && idx == selectedThemeIdx_);
                const bool isForcedHover = (options_.forcedHoverCard == idx);
                const bool isCardPressed = (pressedId_ == static_cast<int>(ID_CARD_BASE + idx));

                float selT = themeCardSelectFade_.valueFor(idx + 1);
                if (!themeCardSelectFade_.hasActiveMotion() && selT <= 0.001f && isSelected) {
                    selT = 1.0f;
                }
                const float selSmooth = selT * selT * (3.0f - 2.0f * selT);

                float hovT = inSizeMove_ ? 0.0f : themeCardHoverFade_.valueFor(idx + 1);
                if (!inSizeMove_ && isForcedHover) hovT = 1.0f;
                else if (!inSizeMove_ && !themeCardHoverFade_.hasActiveMotion() && hoveredCardIdx_ == idx && hovT <= 0.001f) {
                    hovT = 1.0f;
                }
                const float hovSmooth = hovT * hovT * (3.0f - 2.0f * hovT);

                const COLORREF baseBg = pal.dark ? pal.surfaceContainer : pal.surfaceContainerLow;
                COLORREF bg = blendColor(baseBg, pal.selectionBg, selSmooth);
                const float stateA = isCardPressed ? 0.08f : (0.04f * hovSmooth);
                if (stateA > 0.002f) bg = blendColor(bg, pal.onSurface, stateA);

                const COLORREF hovBorder = blendColor(pal.outlineVariant, pal.primary, 0.45f * hovSmooth);
                const COLORREF border = blendColor(hovBorder, pal.primary, selSmooth);
                const float strokeW = 1.0f + (selStroke - 1.0f) * selSmooth;
                px::fillStrokeRoundRect(dc, cl.cardRect, cardR, bg, border, strokeW);

                // Thumbnail backdrop
                px::fillRoundRect(dc, cl.thumbRect, thumbR,
                    pal.dark ? pal.surfaceContainerHighest : pal.surfaceContainerHigh);

                if (static_cast<size_t>(idx) < thumbSlots_.size()) {
                    const ThemeCardSlot& slot = thumbSlots_[static_cast<size_t>(idx)];
                    Gdiplus::Bitmap* bmp = (slot.compositeImg && slot.compositeImg->bitmap)
                        ? slot.compositeImg->bitmap.get() : nullptr;
                    if (bmp) {
                        const bool fastThumb = inSizeMove_ || themesSmoothActive_ || draggingWsScroll_;
                        px::drawBitmapCover(dc, bmp, cl.thumbRect, thumbR, fastThumb, 255);
                    } else {
                        px::drawIcon(dc, centeredSquareRect(cl.thumbRect, px::dpiScale(24, dpi)),
                            px::Icon::Wallpaper, pal.onSurfaceVariant, 1.5f);
                    }
                }

                // Selected check badge (top-left, smooth scale & fade)
                if (selSmooth > 0.02f) {
                    const int pad = px::dpiScale(8, dpi);
                    const int fullSz = px::dpiScale(22, dpi);
                    const float scale = 0.55f + 0.45f * selSmooth;
                    const int badgeSz = std::max(8, static_cast<int>(std::lround(static_cast<float>(fullSz) * scale)));
                    const int bcx = cl.thumbRect.left + pad + fullSz / 2;
                    const int bcy = cl.thumbRect.top + pad + fullSz / 2;
                    const RECT chkRc{bcx - badgeSz / 2, bcy - badgeSz / 2,
                                     bcx - badgeSz / 2 + badgeSz, bcy - badgeSz / 2 + badgeSz};
                    const BYTE badgeAlpha = static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(255.0f * selSmooth)), 0, 255));
                    px::fillRoundRectAlpha(dc, chkRc, px::dpiScaleF(apple::kChipRadiusDp, dpi) * scale, pal.primary, badgeAlpha);
                    const int icoSz = std::max(6, static_cast<int>(std::lround(static_cast<float>(px::dpiScale(13, dpi)) * scale)));
                    px::drawIcon(dc, centeredSquareRect(chkRc, icoSz),
                        px::Icon::Check, pal.onPrimary, 2.0f, badgeAlpha);
                }

                // Hover action pills (top-right: Rename + Delete, smooth fade & subtle lift)
                if (hovSmooth > 0.02f) {
                    const float actR = px::dpiScaleF(apple::kChipRadiusDp, dpi);
                    const int liftY = static_cast<int>(std::lround((1.0f - hovSmooth) * px::dpiScaleF(4.0f, dpi)));
                    const auto drawActBtn = [&](const RECT& baseR, UINT cmdId, px::Icon icon, bool danger) {
                        RECT r = baseR;
                        OffsetRect(&r, 0, liftY);
                        const float hT = btnHoverT(cmdId);
                        const float pT = btnPressT(cmdId);
                        const float sT = std::max(hT, pT);
                        COLORREF btnBg = pal.dark
                            ? blendColor(pal.surfaceContainerLowest, pal.surfaceContainerHigh, 0.45f)
                            : RGB(255, 255, 255);
                        COLORREF btnFg = pal.onSurface;
                        if (danger && sT > 0.01f) {
                            btnBg = blendColor(btnBg, pal.errorContainer, sT);
                            btnFg = blendColor(btnFg, pal.onErrorContainer, sT);
                        } else if (sT > 0.01f) {
                            btnBg = blendColor(btnBg, pal.primary, std::max(0.14f * hT, 0.24f * pT));
                        }
                        const COLORREF btnRim = (danger && sT > 0.01f)
                            ? blendColor(pal.outlineVariant, pal.errorContainer, sT)
                            : pal.outlineVariant;
                        const BYTE fillA = static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(232.0f * hovSmooth)), 0, 255));
                        const BYTE rimA = static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(150.0f * hovSmooth)), 0, 255));
                        const BYTE icoA = static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(255.0f * hovSmooth)), 0, 255));
                        px::fillStrokeRoundRectAlpha(dc, r, actR, btnBg, fillA, btnRim, rimA, 1.0f);
                        const int icoSz = px::dpiScale(danger ? 14 : 13, dpi);
                        const float icoStroke = danger ? 1.6f : 1.7f;
                        px::drawIcon(dc, centeredSquareRect(r, icoSz), icon, btnFg, icoStroke, icoA);
                    };
                    drawActBtn(cl.renameBtnRect, static_cast<UINT>(ID_CARD_RENAME_BASE + idx), px::Icon::Edit, false);
                    drawActBtn(cl.deleteBtnRect, static_cast<UINT>(ID_CARD_DELETE_BASE + idx), px::Icon::TrashOutline, true);
                }

                // Card footer text
                px::drawText(dc, cl.titleRect, info.name, pal.onSurface, uiSmallBoldFont_,
                    DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            }
        }
    }

    if (rectsIntersect(dirty, wsScrollTrackRect_)) {
        paintWorkspaceScrollbar(dc, dpi);
    }
}

// ---------------------------------------------------------------------------
// Frameless Auto-Fading Proportional Overlay Scrollbar
// ---------------------------------------------------------------------------
void UiApp::updateWorkspaceScrollbar(bool wake) {
    const bool isThemes = (activePage_ == UiPage::Themes);
    const int bodyH = isThemes
        ? std::max(0, static_cast<int>(workspaceBodyRect_.bottom - workspaceBodyRect_.top))
        : std::max(0, static_cast<int>(settingsViewportRect_.bottom - settingsViewportRect_.top));
    const int contentH = isThemes ? themesContentH_ : settingsContentH_;
    const int maxScrollY = isThemes ? themesMaxScrollY_ : settingsMaxScrollY_;
    const int scrollY = isThemes ? themesScrollY_ : settingsScrollY_;

    wsScrollCanScroll_ = (maxScrollY > 0 && bodyH > 0 && contentH > bodyH);
    if (!wsScrollCanScroll_) {
        wsScrollRatio_ = 0.0;
        wsScrollThumbFrac_ = 1.0;
        wsScrollThumbRect_ = RECT{0, 0, 0, 0};
        if (wsScrollAlpha_ > 0.001f) {
            wsScrollAlpha_ = 0.0f;
            wsScrollAnimActive_ = false;
            if (window_) KillTimer(window_, TIMER_WS_SCROLL_ANIM);
        }
        return;
    }

    wsScrollRatio_ = std::clamp(static_cast<double>(scrollY) / static_cast<double>(maxScrollY), 0.0, 1.0);
    wsScrollThumbFrac_ = std::clamp(static_cast<double>(bodyH) / static_cast<double>(contentH), 0.08, 1.0);

    const int trackH = std::max(1, static_cast<int>(wsScrollTrackRect_.bottom - wsScrollTrackRect_.top));
    const int dpi = window_ ? px::windowDpi(window_) : 96;
    const int minThumbH = px::dpiScale(28, dpi);
    const int thumbH = std::clamp(static_cast<int>(std::lround(trackH * wsScrollThumbFrac_)), minThumbH, trackH);
    const int maxTop = std::max(0, trackH - thumbH);
    const int thumbTop = wsScrollTrackRect_.top + static_cast<int>(std::lround(maxTop * wsScrollRatio_));
    wsScrollThumbRect_ = RECT{wsScrollTrackRect_.left, thumbTop, wsScrollTrackRect_.right, thumbTop + thumbH};

    if (wake) wakeWorkspaceScrollbar(true);
}

void UiApp::applyThemesScrollY(int nextY) {
    const int clamped = std::clamp(nextY, 0, themesMaxScrollY_);
    if (clamped == themesScrollY_) return;
    const int delta = clamped - themesScrollY_;
    themesScrollY_ = clamped;
    if (window_) {
        if (!themes_.empty() && cardLayouts_.size() == themes_.size()) {
            for (auto& cl : cardLayouts_) {
                OffsetRect(&cl.cardRect, 0, -delta);
                OffsetRect(&cl.thumbRect, 0, -delta);
                OffsetRect(&cl.titleRect, 0, -delta);
                OffsetRect(&cl.renameBtnRect, 0, -delta);
                OffsetRect(&cl.deleteBtnRect, 0, -delta);
            }
            hitItems_.clear();
            if (openFolderBtnRect_.right > openFolderBtnRect_.left) {
                hitItems_.push_back({ID_BTN_OPEN_FOLDER, openFolderBtnRect_});
            }
            hitItems_.push_back({ID_BTN_ADD_THEME, addThemeBtnRect_});
            for (const auto& cl : cardLayouts_) {
                if (rectsIntersect(cl.cardRect, workspaceBodyRect_)) {
                    hitItems_.push_back({static_cast<UINT>(ID_CARD_RENAME_BASE + cl.themeIndex), cl.renameBtnRect});
                    hitItems_.push_back({static_cast<UINT>(ID_CARD_DELETE_BASE + cl.themeIndex), cl.deleteBtnRect});
                    hitItems_.push_back({static_cast<UINT>(ID_CARD_BASE + cl.themeIndex), cl.cardRect});
                }
            }
            updateWorkspaceScrollbar(false);
            syncThumbRequests();
        } else {
            layoutThemesPage(px::windowDpi(window_));
        }
        InvalidateRect(window_, &workspaceBodyRect_, FALSE);
        InvalidateRect(window_, &wsScrollTrackRect_, FALSE);
    }
}

void UiApp::wakeWorkspaceScrollbar(bool extendHold) {
    if (!wsScrollCanScroll_) return;
    if (extendHold) {
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        wsScrollHoldUntilQpc_ = qpcNow() + (freq.QuadPart * 900) / 1000; // Hold 900 ms
    }
    if (!wsScrollAnimActive_ && window_) {
        wsScrollAnimActive_ = true;
        wsScrollAnimLastQpc_ = qpcNow();
        armAnimTimerIfNeeded(TIMER_WS_SCROLL_ANIM);
    }
}

void UiApp::stopWorkspaceScrollAnim() {
    wsScrollAnimActive_ = false;
    if (window_) KillTimer(window_, TIMER_WS_SCROLL_ANIM);
}

void UiApp::stepWorkspaceScrollAnim() {
    if (!wsScrollCanScroll_ || !window_) {
        stopWorkspaceScrollAnim();
        return;
    }
    const LONGLONG now = qpcNow();
    const double dt = std::clamp(qpcSeconds(wsScrollAnimLastQpc_, now), 0.0005, 0.033);
    wsScrollAnimLastQpc_ = now;

    const bool hold = draggingWsScroll_ || wsScrollHovered_ || wsScrollThumbHovered_ || (now < wsScrollHoldUntilQpc_);
    const float targetAlpha = hold ? 1.0f : 0.0f;
    const float targetHover = (draggingWsScroll_ || wsScrollThumbHovered_) ? 1.0f : 0.0f;

    const float rate = hold ? 16.0f : 6.0f;
    const float k = 1.0f - std::exp(-rate * static_cast<float>(dt));
    wsScrollAlpha_ += (targetAlpha - wsScrollAlpha_) * k;
    wsScrollHoverT_ += (targetHover - wsScrollHoverT_) * k;

    if (std::abs(targetAlpha - wsScrollAlpha_) < 0.008f && std::abs(targetHover - wsScrollHoverT_) < 0.008f) {
        wsScrollAlpha_ = targetAlpha;
        wsScrollHoverT_ = targetHover;
        if (targetAlpha <= 0.0f) stopWorkspaceScrollAnim();
    }
    InvalidateRect(window_, &wsScrollTrackRect_, FALSE);
}

void UiApp::stepThemesSmoothScroll() {
    if (!themesSmoothActive_ || !window_) {
        if (window_) KillTimer(window_, TIMER_WS_SCROLL_SMOOTH);
        themesSmoothActive_ = false;
        return;
    }
    const LONGLONG now = qpcNow();
    const double dt = std::clamp(qpcSeconds(themesSmoothLastQpc_, now), 0.0005, 0.033);
    themesSmoothLastQpc_ = now;

    const double diff = themesSmoothTargetY_ - themesSmoothCurY_;
    if (std::abs(diff) < 0.6) {
        themesSmoothCurY_ = themesSmoothTargetY_;
        themesSmoothActive_ = false;
        KillTimer(window_, TIMER_WS_SCROLL_SMOOTH);
    } else {
        const double factor = 1.0 - std::exp(-18.0 * dt);
        themesSmoothCurY_ += diff * factor;
    }
    applyThemesScrollY(static_cast<int>(std::lround(themesSmoothCurY_)));
}

void UiApp::scrollThemeCardIntoView(int idx) {
    if (idx < 0 || idx >= static_cast<int>(cardLayouts_.size())) return;
    const RECT& cr = cardLayouts_[static_cast<size_t>(idx)].cardRect;
    const int dpi = window_ ? px::windowDpi(window_) : 96;
    const int pad = px::dpiScale(12, dpi);
    int delta = 0;
    if (cr.top < workspaceBodyRect_.top + pad) {
        delta = cr.top - (workspaceBodyRect_.top + pad);
    } else if (cr.bottom > workspaceBodyRect_.bottom - pad) {
        delta = cr.bottom - (workspaceBodyRect_.bottom - pad);
    }
    if (delta != 0) {
        applyThemesScrollY(themesScrollY_ + delta);
        themesSmoothCurY_ = themesScrollY_;
        themesSmoothTargetY_ = themesScrollY_;
    }
}

void UiApp::paintWorkspaceScrollbar(HDC dc, int dpi) {
    if (!wsScrollCanScroll_ || wsScrollAlpha_ <= 0.005f) return;
    if (wsScrollThumbRect_.bottom <= wsScrollThumbRect_.top) return;

    const float baseW = px::dpiScaleF(4.0f, dpi);
    const float expandedW = px::dpiScaleF(6.0f, dpi);
    const float hoverT = std::clamp(wsScrollHoverT_, 0.0f, 1.0f);
    const int drawW = std::max(2, static_cast<int>(std::lround(baseW + (expandedW - baseW) * hoverT)));
    const int rightEdge = static_cast<int>(wsScrollTrackRect_.right) - px::dpiScale(2, dpi);
    const RECT pill{rightEdge - drawW, wsScrollThumbRect_.top, rightEdge, wsScrollThumbRect_.bottom};
    if (pill.right <= pill.left || pill.bottom <= pill.top) return;

    const MaterialPalette& pal = renderPalette_;
    const float baseAlpha = pal.dark ? 0.30f : 0.25f;
    const float hoverAlpha = pal.dark ? 0.46f : 0.42f;
    const float dragAlpha = pal.dark ? 0.62f : 0.56f;
    const float targetTint = draggingWsScroll_
        ? dragAlpha
        : (baseAlpha + (hoverAlpha - baseAlpha) * hoverT);
    const float finalBlend = std::clamp(targetTint * wsScrollAlpha_, 0.0f, 0.72f);
    if (finalBlend <= 0.004f) return;

    const COLORREF baseTint = (activePage_ == UiPage::Themes) ? pal.cardBg : pal.canvasBg;
    const COLORREF thumbCol = blendColor(baseTint, pal.onSurface, finalBlend);
    px::fillRoundRect(dc, pill, static_cast<float>(drawW) * 0.5f, thumbCol);
}

// ---------------------------------------------------------------------------
// Theme Scanning, Async Viewport Thumbnails & Hover Crossfade
// ---------------------------------------------------------------------------
void UiApp::clearThumbs() {
    ++thumbGeneration_;
    thumbLoader_.cancel(thumbGeneration_);
    thumbSlots_.clear();
}

void UiApp::reloadThemes(bool resetThumbs) {
    if (resetThumbs) clearThumbs();
    themes_ = ScanThemes();
    selectedThemeIdx_ = -1;
    if (!cfg_.noTheme && !cfg_.theme.empty()) {
        for (size_t i = 0; i < themes_.size(); ++i) {
            if (themes_[i].name == cfg_.theme) {
                selectedThemeIdx_ = static_cast<int>(i);
                break;
            }
        }
    }
    thumbSlots_.resize(themes_.size());
}

void UiApp::syncThumbRequests() {
    if (!window_ || activePage_ != UiPage::Themes || themes_.empty()) return;
    if (thumbSlots_.size() != themes_.size()) {
        thumbSlots_.resize(themes_.size());
    }

    const int bodyH = std::max(100, static_cast<int>(workspaceBodyRect_.bottom - workspaceBodyRect_.top));
    const int prefetchTop = workspaceBodyRect_.top - bodyH / 2;
    const int prefetchBottom = workspaceBodyRect_.bottom + bodyH / 2;
    const int evictTop = prefetchTop - bodyH;
    const int evictBottom = prefetchBottom + bodyH;

    std::vector<ThumbRequest> pending;
    for (const auto& cl : cardLayouts_) {
        const int idx = cl.themeIndex;
        if (idx < 0 || static_cast<size_t>(idx) >= themes_.size()) continue;
        ThemeCardSlot& slot = thumbSlots_[static_cast<size_t>(idx)];

        // Strict off-viewport LRU eviction: release bitmaps well outside the prefetch band.
        if (cl.cardRect.bottom < evictTop || cl.cardRect.top > evictBottom) {
            if (slot.compositeImg || slot.requested) {
                slot.compositeImg.reset();
                slot.targetW = 0;
                slot.targetH = 0;
                slot.requestedW = 0;
                slot.requestedH = 0;
                slot.requested = false;
            }
            continue;
        }

        if (cl.cardRect.bottom < prefetchTop || cl.cardRect.top > prefetchBottom) continue;

        const int rawW = std::max(1, static_cast<int>(cl.thumbRect.right - cl.thumbRect.left));
        const int rawH = std::max(1, static_cast<int>(cl.thumbRect.bottom - cl.thumbRect.top));
        const UINT targetW = static_cast<UINT>(std::clamp(rawW, 160, 640));
        const UINT targetH = static_cast<UINT>(std::max(1, MulDiv(static_cast<int>(targetW), rawH, rawW)));

        const bool sizeChanged = slot.compositeImg &&
            (std::abs(static_cast<int>(slot.targetW) - static_cast<int>(targetW)) > 32 ||
             std::abs(static_cast<int>(slot.targetH) - static_cast<int>(targetH)) > 24);
        const bool alreadyRequestedAtSize = slot.requested &&
            slot.requestedW == targetW && slot.requestedH == targetH;

        if ((!slot.compositeImg && !slot.failed) || sizeChanged) {
            if (!alreadyRequestedAtSize) {
                const ThemeInfo& info = themes_[static_cast<size_t>(idx)];
                if (!info.dayImage.empty() || !info.nightImage.empty()) {
                    const bool hasDistinctNight = !info.nightImage.empty() &&
                        _wcsicmp(info.dayImage.c_str(), info.nightImage.c_str()) != 0;
                    slot.requested = true;
                    slot.requestedW = targetW;
                    slot.requestedH = targetH;
                    ThumbRequest req{};
                    req.generation = thumbGeneration_;
                    req.index = idx;
                    req.path = !info.dayImage.empty() ? info.dayImage : info.nightImage;
                    req.slot = 2;
                    req.maxWidth = targetW;
                    req.secondaryPath = hasDistinctNight ? info.nightImage : std::wstring();
                    req.targetWidth = targetW;
                    req.targetHeight = targetH;
                    pending.push_back(std::move(req));
                }
            }
        }
    }
    if (!pending.empty()) {
        thumbLoader_.submit(window_, WM_THUMB_READY, thumbGeneration_, std::move(pending));
    }
}

void UiApp::onThumbsReady() {
    std::vector<ThumbResult> ready = thumbLoader_.takeResults();
    if (ready.empty()) return;

    bool anyPainted = false;
    for (auto& res : ready) {
        if (res.request.generation != thumbGeneration_) continue;
        const int idx = res.request.index;
        if (idx < 0 || static_cast<size_t>(idx) >= thumbSlots_.size()) continue;
        ThemeCardSlot& slot = thumbSlots_[static_cast<size_t>(idx)];
        const UINT reqW = res.request.targetWidth;
        const UINT reqH = res.request.targetHeight;
        std::unique_ptr<ThumbImage> img = ThumbImage::fromResult(std::move(res));
        slot.requested = false;
        if (img) {
            slot.compositeImg = std::move(img);
            slot.targetW = reqW ? reqW : slot.compositeImg->width;
            slot.targetH = reqH ? reqH : slot.compositeImg->height;
            slot.failed = false;
        } else if (!slot.compositeImg) {
            slot.failed = true;
        }
        if (window_ && activePage_ == UiPage::Themes && static_cast<size_t>(idx) < cardLayouts_.size()) {
            InvalidateRect(window_, &cardLayouts_[static_cast<size_t>(idx)].cardRect, FALSE);
            anyPainted = true;
        }
    }
    if (anyPainted && window_) {
        UpdateWindow(window_);
    }
}

// ---------------------------------------------------------------------------
// Theme Actions & Mouse Interaction
// ---------------------------------------------------------------------------
void UiApp::selectTheme(int idx) {
    if (idx < 0 || idx >= static_cast<int>(themes_.size())) return;
    const ThemeInfo& info = themes_[static_cast<size_t>(idx)];
    selectedThemeIdx_ = idx;
    cfg_.theme = info.name;
    cfg_.noTheme = false;
    UpdateThemeCache(cfg_, info);
    SaveConfig(cfg_);
    syncThemeCardSelectFade(false);
    ensureUiStateAnimTimer(true);

    if (!dw::SendIpcToDaemon(dw::IpcCmd::ReloadConfigAndApply, L"", 800)) {
        const std::wstring& targetImg = (currentStage() == 1) ? info.nightImage : info.dayImage;
        if (!targetImg.empty()) {
            ApplyWallpaper(targetImg, cfg_.wallpaperStyle);
        }
    }

    const std::wstring msg = (currentStage() == 1)
        ? (std::wstring(tr(L"\u5DF2\u5E94\u7528\u6DF1\u8272\u58C1\u7EB8\uFF1A", L"Applied dark wallpaper: ")) + info.name)
        : (std::wstring(tr(L"\u5DF2\u5E94\u7528\u6D45\u8272\u58C1\u7EB8\uFF1A", L"Applied light wallpaper: ")) + info.name);
    showToast(msg);
    if (window_) {
        invalidateTopBar();
        invalidateWorkspace();
    }
}

void UiApp::openThemesFolder() {
    const std::wstring dir = UserThemeDir();
    if (!dir.empty()) {
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        ShellExecuteW(window_, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void UiApp::openAddThemeDialog(const std::wstring& initialFolder) {
    AddThemeDialogResult res{};
    {
        ScopedHideRailOverlay railGuard(railOverlay_);
        if (!dw::showAddThemeDialog(window_, instance_, palette_, lang_, initialFolder, res)) {
            repositionRailOverlay();
            return;
        }
    }
    repositionRailOverlay();

    std::wstring outName;
    std::wstring err;
    if (!ImportTheme(res.name, res.dayImage, res.nightImage, outName, &err)) {
        showPixelDialog(window_, instance_, palette_, {
            tr(L"\u5BFC\u5165\u5931\u8D25", L"Import Failed"),
            err.empty() ? tr(L"\u65E0\u6CD5\u590D\u5236\u4E3B\u9898\u6587\u4EF6\u3002", L"Could not copy theme files.") : err,
            px::Icon::Info,
            tr(L"\u786E\u5B9A", L"OK"),
            {}, {}, false
        });
        return;
    }

    cfg_.theme = outName;
    cfg_.noTheme = false;
    ClearThemeCache(cfg_);
    reloadThemes(true);
    syncThemeCardSelectFade(false);
    ensureUiStateAnimTimer(true);
    if (selectedThemeIdx_ >= 0 && selectedThemeIdx_ < static_cast<int>(themes_.size())) {
        UpdateThemeCache(cfg_, themes_[static_cast<size_t>(selectedThemeIdx_)]);
    }
    SaveConfig(cfg_);
    layout();
    if (selectedThemeIdx_ >= 0) scrollThemeCardIntoView(selectedThemeIdx_);
    notifyDaemonConfigChanged();
    if (window_) InvalidateRect(window_, nullptr, FALSE);
    showToast(std::wstring(tr(L"\u5DF2\u6DFB\u52A0\u4E3B\u9898\uFF1A", L"Theme added: ")) + outName);
}

void UiApp::openRenameThemeDialog(int themeIdx) {
    if (themeIdx < 0 || themeIdx >= static_cast<int>(themes_.size())) return;
    const ThemeInfo target = themes_[static_cast<size_t>(themeIdx)];
    const bool wasSelected = (!cfg_.noTheme && cfg_.theme == target.name);

    std::wstring newName;
    {
        ScopedHideRailOverlay railGuard(railOverlay_);
        if (!dw::showRenameThemeDialog(window_, instance_, palette_, lang_, target.name, target.folder, newName)) {
            repositionRailOverlay();
            return;
        }
    }
    repositionRailOverlay();

    if (newName.empty() || newName == target.name) return;

    std::wstring err;
    if (!RenameTheme(target.folder, newName, err)) {
        showPixelDialog(window_, instance_, palette_, {
            tr(L"\u91CD\u547D\u540D\u5931\u8D25", L"Rename Failed"),
            err.empty() ? tr(L"\u65E0\u6CD5\u91CD\u547D\u540D\u8BE5\u4E3B\u9898\u3002", L"Could not rename this theme.") : err,
            px::Icon::Info,
            tr(L"\u786E\u5B9A", L"OK"),
            {}, {}, false
        });
        return;
    }

    if (wasSelected) {
        cfg_.theme = newName;
    }
    ClearThemeCache(cfg_);
    reloadThemes(true);
    if (wasSelected) {
        for (size_t i = 0; i < themes_.size(); ++i) {
            if (themes_[i].name == newName) {
                selectedThemeIdx_ = static_cast<int>(i);
                UpdateThemeCache(cfg_, themes_[i]);
                break;
            }
        }
    }
    SaveConfig(cfg_);
    layout();
    notifyDaemonConfigChanged();
    if (window_) InvalidateRect(window_, nullptr, FALSE);
    showToast(std::wstring(tr(L"\u5DF2\u91CD\u547D\u540D\u4E3A\uFF1A", L"Renamed to: ")) + newName);
}

void UiApp::confirmDeleteTheme(int themeIdx) {
    if (themeIdx < 0 || themeIdx >= static_cast<int>(themes_.size())) return;
    const ThemeInfo target = themes_[static_cast<size_t>(themeIdx)];
    const bool wasSelected = (themeIdx == selectedThemeIdx_);

    bool confirmed = false;
    {
        ScopedHideRailOverlay railGuard(railOverlay_);
        confirmed = dw::showDeleteThemeDialog(window_, instance_, palette_, lang_, target.name);
    }
    repositionRailOverlay();
    if (!confirmed) return;

    std::wstring err;
    if (!DeleteThemeFolder(target.folder, err)) {
        showPixelDialog(window_, instance_, palette_, {
            tr(L"\u5220\u9664\u5931\u8D25", L"Delete Failed"),
            err.empty() ? tr(L"\u65E0\u6CD5\u79FB\u81F3\u56DE\u6536\u7AD9\u3002", L"Could not move folder to Recycle Bin.") : err,
            px::Icon::Info,
            tr(L"\u786E\u5B9A", L"OK"),
            {}, {}, false
        });
        return;
    }

    ClearThemeCache(cfg_);
    reloadThemes(true);
    if (wasSelected) {
        if (!themes_.empty() && !cfg_.noTheme) {
            const int nextIdx = std::clamp(themeIdx, 0, static_cast<int>(themes_.size()) - 1);
            selectedThemeIdx_ = nextIdx;
            cfg_.theme = themes_[static_cast<size_t>(nextIdx)].name;
            UpdateThemeCache(cfg_, themes_[static_cast<size_t>(nextIdx)]);
        } else {
            selectedThemeIdx_ = -1;
            cfg_.theme.clear();
        }
    }
    SaveConfig(cfg_);
    syncThemeCardSelectFade(true);
    layout();
    notifyDaemonConfigChanged();
    if (window_) InvalidateRect(window_, nullptr, FALSE);
    showToast(std::wstring(tr(L"\u4E3B\u9898\u5DF2\u79FB\u81F3\u56DE\u6536\u7AD9\uFF1A", L"Moved to Recycle Bin: ")) + target.name);
}

void UiApp::showCardContextMenu(int themeIdx, int screenX, int screenY) {
    if (themeIdx < 0 || themeIdx >= static_cast<int>(themes_.size())) return;
    const std::vector<PixelMenuItem> items = {
        {ID_CTX_APPLY, tr(L"\u5E94\u7528\u4E3B\u9898", L"Apply Theme"), {}, true, px::Icon::Check},
        {ID_CTX_RENAME, tr(L"\u91CD\u547D\u540D", L"Rename"), {}, true, px::Icon::Edit},
        {ID_CTX_OPEN_FOLDER, tr(L"\u6253\u5F00\u6240\u5728\u6587\u4EF6\u5939", L"Open Folder"), {}, true, px::Icon::FolderOpen},
        {0, {}, {}, false, px::Icon::None},
        {ID_CTX_DELETE, tr(L"\u79FB\u81F3\u56DE\u6536\u7AD9", L"Move to Bin"), {}, true, px::Icon::TrashOutline},
    };
    const UINT cmd = showPixelMenu(window_, instance_, palette_, screenX, screenY, items);
    if (cmd == ID_CTX_APPLY) selectTheme(themeIdx);
    else if (cmd == ID_CTX_RENAME) openRenameThemeDialog(themeIdx);
    else if (cmd == ID_CTX_OPEN_FOLDER) {
        ShellExecuteW(window_, L"open", themes_[static_cast<size_t>(themeIdx)].folder.c_str(),
                      nullptr, nullptr, SW_SHOWNORMAL);
    } else if (cmd == ID_CTX_DELETE) confirmDeleteTheme(themeIdx);
}

void UiApp::handleMainMouseMove(int x, int y) {
    if (draggingWsScroll_) {
        const int trackH = std::max(1, static_cast<int>(wsScrollTrackRect_.bottom - wsScrollTrackRect_.top));
        const int thumbH = std::max(1, static_cast<int>(wsScrollThumbRect_.bottom - wsScrollThumbRect_.top));
        const int travel = std::max(1, trackH - thumbH);
        const int nextThumbTop = std::clamp(y - wsScrollDragOffset_,
            static_cast<int>(wsScrollTrackRect_.top),
            static_cast<int>(wsScrollTrackRect_.top) + travel);
        const double ratio = static_cast<double>(nextThumbTop - wsScrollTrackRect_.top) / static_cast<double>(travel);
        if (activePage_ == UiPage::Themes) {
            const int nextY = static_cast<int>(std::lround(ratio * themesMaxScrollY_));
            applyThemesScrollY(nextY);
            themesSmoothCurY_ = themesScrollY_;
            themesSmoothTargetY_ = themesScrollY_;
        } else {
            const int nextY = static_cast<int>(std::lround(ratio * settingsMaxScrollY_));
            applySettingsScrollY(nextY);
            settingsSmoothCurY_ = settingsScrollY_;
            settingsSmoothTargetY_ = settingsScrollY_;
        }
        return;
    }

    int nextHoverId = 0;
    if (ptIn(winMinRect_, x, y)) nextHoverId = static_cast<int>(ID_WIN_MIN);
    else if (ptIn(winMaxRect_, x, y)) nextHoverId = static_cast<int>(ID_WIN_MAX);
    else if (ptIn(winCloseRect_, x, y)) nextHoverId = static_cast<int>(ID_WIN_CLOSE);

    const bool overTrack = wsScrollCanScroll_ && ptIn(wsScrollTrackRect_, x, y);
    const bool overThumb = wsScrollCanScroll_ && ptIn(wsScrollThumbRect_, x, y);
    if (overTrack != wsScrollHovered_ || overThumb != wsScrollThumbHovered_) {
        wsScrollHovered_ = overTrack;
        wsScrollThumbHovered_ = overThumb;
        wakeWorkspaceScrollbar(overTrack || overThumb);
    }

    if (activePage_ == UiPage::Settings && nextHoverId == 0) {
        winBtnHoverFade_.setActiveId(0);
        if (winBtnHoverFade_.hasActiveMotion()) ensureUiStateAnimTimer();
        if (handleSettingsMouseMove(x, y)) return;
    }

    int nextHoverCard = -1;
    if (activePage_ == UiPage::Themes && nextHoverId == 0) {
        for (const auto& item : hitItems_) {
            if (ptIn(item.rect, x, y)) {
                nextHoverId = static_cast<int>(item.id);
                if (item.id >= ID_CARD_BASE && item.id < ID_CARD_BASE + kMaxCardSpan) {
                    nextHoverCard = static_cast<int>(item.id - ID_CARD_BASE);
                } else if (item.id >= ID_CARD_RENAME_BASE && item.id < ID_CARD_RENAME_BASE + kMaxCardSpan) {
                    nextHoverCard = static_cast<int>(item.id - ID_CARD_RENAME_BASE);
                } else if (item.id >= ID_CARD_DELETE_BASE && item.id < ID_CARD_DELETE_BASE + kMaxCardSpan) {
                    nextHoverCard = static_cast<int>(item.id - ID_CARD_DELETE_BASE);
                }
                break;
            }
        }
    }

    if (nextHoverId != hoveredId_) {
        const int prev = hoveredId_;
        hoveredId_ = nextHoverId;
        const bool isWinBtn =
            nextHoverId == static_cast<int>(ID_WIN_MIN) ||
            nextHoverId == static_cast<int>(ID_WIN_MAX) ||
            nextHoverId == static_cast<int>(ID_WIN_CLOSE);
        winBtnHoverFade_.setActiveId(isWinBtn ? nextHoverId : 0);
        if (activePage_ == UiPage::Themes) {
            const bool isThemeBtn =
                nextHoverId == static_cast<int>(ID_BTN_OPEN_FOLDER) ||
                nextHoverId == static_cast<int>(ID_BTN_ADD_THEME) ||
                nextHoverId == static_cast<int>(ID_BTN_EMPTY_ADD) ||
                (nextHoverId >= static_cast<int>(ID_CARD_RENAME_BASE) && nextHoverId < static_cast<int>(ID_CARD_RENAME_BASE + kMaxCardSpan)) ||
                (nextHoverId >= static_cast<int>(ID_CARD_DELETE_BASE) && nextHoverId < static_cast<int>(ID_CARD_DELETE_BASE + kMaxCardSpan));
            mainBtnHoverFade_.setActiveId(isThemeBtn ? nextHoverId : 0);
        } else if (isWinBtn) {
            settingsHoverFade_.setActiveId(0);
            ensureSettingsAnimTimer();
        }
        ensureUiStateAnimTimer();
        invalidateMainItem(prev);
        invalidateMainItem(hoveredId_);
    }

    if (options_.forcedHoverCard < 0 && nextHoverCard != hoveredCardIdx_) {
        const int prevCard = hoveredCardIdx_;
        hoveredCardIdx_ = nextHoverCard;
        themeCardHoverFade_.setActiveId(hoveredCardIdx_ >= 0 ? (hoveredCardIdx_ + 1) : 0);
        ensureUiStateAnimTimer();
        if (window_) {
            if (prevCard >= 0 && static_cast<size_t>(prevCard) < cardLayouts_.size()) {
                InvalidateRect(window_, &cardLayouts_[static_cast<size_t>(prevCard)].cardRect, FALSE);
            }
            if (hoveredCardIdx_ >= 0 && static_cast<size_t>(hoveredCardIdx_) < cardLayouts_.size()) {
                InvalidateRect(window_, &cardLayouts_[static_cast<size_t>(hoveredCardIdx_)].cardRect, FALSE);
            }
        }
    }
}

void UiApp::handleMainLButtonDown(int x, int y) {
    if (wsScrollCanScroll_ && ptIn(wsScrollTrackRect_, x, y)) {
        if (ptIn(wsScrollThumbRect_, x, y)) {
            draggingWsScroll_ = true;
            wsScrollDragOffset_ = y - static_cast<int>(wsScrollThumbRect_.top);
            if (window_) SetCapture(window_);
            wakeWorkspaceScrollbar(true);
        } else if (activePage_ == UiPage::Themes) {
            const int bodyH = std::max(60, static_cast<int>(workspaceBodyRect_.bottom - workspaceBodyRect_.top));
            const int step = std::max(80, bodyH - 40);
            const int dir = (y < wsScrollThumbRect_.top) ? -1 : 1;
            applyThemesScrollY(themesScrollY_ + dir * step);
            themesSmoothCurY_ = themesScrollY_;
            themesSmoothTargetY_ = themesScrollY_;
            wakeWorkspaceScrollbar(true);
        } else {
            const int bodyH = std::max(60, static_cast<int>(settingsViewportRect_.bottom - settingsViewportRect_.top));
            const int step = std::max(80, bodyH - 40);
            const int dir = (y < wsScrollThumbRect_.top) ? -1 : 1;
            applySettingsScrollY(settingsScrollY_ + dir * step);
            settingsSmoothCurY_ = settingsScrollY_;
            settingsSmoothTargetY_ = settingsScrollY_;
            wakeWorkspaceScrollbar(true);
        }
        return;
    }

    int hitId = 0;
    if (ptIn(winMinRect_, x, y)) hitId = static_cast<int>(ID_WIN_MIN);
    else if (ptIn(winMaxRect_, x, y)) hitId = static_cast<int>(ID_WIN_MAX);
    else if (ptIn(winCloseRect_, x, y)) hitId = static_cast<int>(ID_WIN_CLOSE);
    else if (activePage_ == UiPage::Themes) {
        for (const auto& item : hitItems_) {
            if (ptIn(item.rect, x, y)) {
                hitId = static_cast<int>(item.id);
                break;
            }
        }
    } else if (activePage_ == UiPage::Settings) {
        if (handleSettingsLButtonDown(x, y)) return;
    }

    if (hitId != 0) {
        pressedId_ = hitId;
        if (window_) SetCapture(window_);
        if (hitId == static_cast<int>(ID_WIN_MIN) || hitId == static_cast<int>(ID_WIN_MAX) ||
            hitId == static_cast<int>(ID_WIN_CLOSE)) {
            winBtnPressFade_.setActiveId(hitId);
        } else {
            mainBtnPressFade_.setActiveId(hitId);
        }
        ensureUiStateAnimTimer();
        invalidateMainItem(hitId);
    }
}

void UiApp::handleMainLButtonUp(int x, int y) {
    if (draggingWsScroll_) {
        draggingWsScroll_ = false;
        if (window_ && GetCapture() == window_) ReleaseCapture();
        wakeWorkspaceScrollbar(true);
        return;
    }

    const int wasPressed = pressedId_;
    pressedId_ = 0;
    if (window_ && GetCapture() == window_) ReleaseCapture();
    winBtnPressFade_.setActiveId(0);
    mainBtnPressFade_.setActiveId(0);
    if (winBtnPressFade_.hasActiveMotion() || mainBtnPressFade_.hasActiveMotion()) {
        ensureUiStateAnimTimer();
    }
    if (wasPressed != 0) invalidateMainItem(wasPressed);

    if (activePage_ == UiPage::Settings) {
        if (handleSettingsLButtonUp(x, y, wasPressed)) return;
    }
    if (wasPressed == 0) return;

    int hitId = 0;
    if (ptIn(winMinRect_, x, y)) hitId = static_cast<int>(ID_WIN_MIN);
    else if (ptIn(winMaxRect_, x, y)) hitId = static_cast<int>(ID_WIN_MAX);
    else if (ptIn(winCloseRect_, x, y)) hitId = static_cast<int>(ID_WIN_CLOSE);
    else if (activePage_ == UiPage::Themes) {
        for (const auto& item : hitItems_) {
            if (ptIn(item.rect, x, y)) {
                hitId = static_cast<int>(item.id);
                break;
            }
        }
    }

    if (hitId != 0 && hitId == wasPressed) {
        handleCommand(static_cast<UINT>(hitId));
    }
}

void UiApp::handleMainRButtonUp(int x, int y) {
    if (activePage_ != UiPage::Themes || !ptIn(workspaceBodyRect_, x, y)) return;
    for (const auto& cl : cardLayouts_) {
        if (ptIn(cl.cardRect, x, y)) {
            POINT screenPt{x, y};
            ClientToScreen(window_, &screenPt);
            showCardContextMenu(cl.themeIndex, screenPt.x, screenPt.y);
            return;
        }
    }
}

void UiApp::handleMainWheel(int delta, int x, int y) {
    (void)x;
    (void)y;
    if (activePage_ == UiPage::Settings) {
        handleSettingsWheel(delta);
        return;
    }
    if (activePage_ != UiPage::Themes || themesMaxScrollY_ <= 0) return;
    const int dpi = window_ ? px::windowDpi(window_) : 96;
    const double step = static_cast<double>(px::dpiScale(96, dpi)) * (-static_cast<double>(delta) / 120.0);
    if (!themesSmoothActive_) {
        themesSmoothCurY_ = static_cast<double>(themesScrollY_);
        themesSmoothTargetY_ = static_cast<double>(themesScrollY_);
    }
    themesSmoothTargetY_ = std::clamp(themesSmoothTargetY_ + step, 0.0, static_cast<double>(themesMaxScrollY_));
    themesSmoothActive_ = true;
    themesSmoothLastQpc_ = qpcNow();
    armAnimTimerIfNeeded(TIMER_WS_SCROLL_SMOOTH);
    wakeWorkspaceScrollbar(true);
}

} // namespace dw
