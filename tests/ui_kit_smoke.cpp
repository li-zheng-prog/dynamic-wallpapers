// ============================================================================
// ui_kit_smoke.cpp - Automated unit & rendering smoke tests for dw_ui_kit (M3):
//   1. OKLCH Material You palette invariants (dark mode R == G == B achromatic surfaces,
//      monotonic surface hierarchy, 7 presets + extreme seeds, day/night/danger roles, Config adapters).
//   2. Apple continuous-corner geometry (concentricRadius, CornerSpec, emitContinuousRoundRect*).
//   3. QPC spring physics (convergence without NaN/Inf across 60/120/240 Hz, NaN/dt resilience).
//   4. Font catalog & mixed-script splitting (CJK/Latin/surrogate Ext B, async prewarm, resolveFontConfig).
//   5. GDI+ offscreen rendering smoke (GraphicsSession, CachedBuffer alphaAware, all Icon glyphs,
//      controls, Gaussian blur, drawBitmapCover fast/high-quality + alpha).
// ============================================================================
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objidl.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <vector>

namespace Gdiplus {
using std::max;
using std::min;
}
#include <gdiplus.h>

#include "ui_kit/apple_corners.h"
#include "ui_kit/material_theme.h"
#include "ui_kit/font_catalog.h"
#include "ui_kit/spring_anim.h"
#include "ui_kit/pixel_draw.h"
#include "ui_kit/pixel_dialog.h"

namespace {

int g_checks = 0;

void Check(bool cond, const char* name) {
    ++g_checks;
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        throw 1;
    }
}

bool IsGray(COLORREF c) {
    return GetRValue(c) == GetGValue(c) && GetGValue(c) == GetBValue(c);
}

int LumaApprox(COLORREF c) {
    return static_cast<int>(GetRValue(c)) * 299 +
           static_cast<int>(GetGValue(c)) * 587 +
           static_cast<int>(GetBValue(c)) * 114;
}

void TestMaterialPalette() {
    const auto& presets = dw::accentPresets();
    Check(presets.size() == dw::kAccentPresetCount && dw::kAccentPresetCount == 7,
          "7 accent presets present");

    std::vector<COLORREF> seeds;
    for (const auto& pr : presets) seeds.push_back(pr.seed);
    seeds.push_back(RGB(0, 0, 0));
    seeds.push_back(RGB(255, 255, 255));
    seeds.push_back(RGB(128, 128, 128));
    seeds.push_back(RGB(255, 0, 0));
    seeds.push_back(RGB(0, 255, 0));
    seeds.push_back(RGB(0, 0, 255));

    for (COLORREF seed : seeds) {
        const dw::MaterialPalette dark = dw::buildMaterialPalette(seed, true);
        Check(dark.dark, "dark palette flag");
        Check(IsGray(dark.surface), "dark surface is R==G==B");
        Check(IsGray(dark.surfaceContainerLowest), "dark surfaceContainerLowest is R==G==B");
        Check(IsGray(dark.surfaceContainerLow), "dark surfaceContainerLow is R==G==B");
        Check(IsGray(dark.surfaceContainer), "dark surfaceContainer is R==G==B");
        Check(IsGray(dark.surfaceContainerHigh), "dark surfaceContainerHigh is R==G==B");
        Check(IsGray(dark.surfaceContainerHighest), "dark surfaceContainerHighest is R==G==B");
        Check(IsGray(dark.onSurface), "dark onSurface is R==G==B");
        Check(IsGray(dark.onSurfaceVariant), "dark onSurfaceVariant is R==G==B");
        Check(IsGray(dark.outline), "dark outline is R==G==B");
        Check(IsGray(dark.outlineVariant), "dark outlineVariant is R==G==B");
        Check(IsGray(dark.inverseSurface), "dark inverseSurface is R==G==B");
        Check(IsGray(dark.inverseOnSurface), "dark inverseOnSurface is R==G==B");
        Check(IsGray(dark.canvasBg), "dark canvasBg is R==G==B");
        Check(IsGray(dark.cardBg), "dark cardBg is R==G==B");
        Check(IsGray(dark.railBg), "dark railBg is R==G==B");
        Check(IsGray(dark.toolbarBg), "dark toolbarBg is R==G==B");

        Check(GetRValue(dark.surfaceContainerLowest) < GetRValue(dark.surface) &&
              GetRValue(dark.surface) < GetRValue(dark.surfaceContainerLow) &&
              GetRValue(dark.surfaceContainerLow) < GetRValue(dark.surfaceContainer) &&
              GetRValue(dark.surfaceContainer) < GetRValue(dark.surfaceContainerHigh) &&
              GetRValue(dark.surfaceContainerHigh) < GetRValue(dark.surfaceContainerHighest),
              "dark surface container brightness strictly increasing");

        Check(dark.dayBadgeBg != dark.dayBadgeFg, "dark dayBadge contrast colors distinct");
        Check(dark.nightBadgeBg != dark.nightBadgeFg, "dark nightBadge contrast colors distinct");
        Check(dark.dayBadgeBg != dark.nightBadgeBg, "dark dayBadgeBg != nightBadgeBg");
        Check(dark.danger == dark.error && dark.onDanger == dark.onError &&
              dark.dangerContainer == dark.errorContainer &&
              dark.onDangerContainer == dark.onErrorContainer,
              "dark danger aliases match error roles");

        const dw::MaterialPalette light = dw::buildMaterialPalette(seed, false);
        Check(!light.dark, "light palette flag");
        Check(LumaApprox(light.surfaceContainerLowest) >= LumaApprox(light.surface) &&
              LumaApprox(light.surface) > LumaApprox(light.surfaceContainerLow) &&
              LumaApprox(light.surfaceContainerLow) > LumaApprox(light.surfaceContainer) &&
              LumaApprox(light.surfaceContainer) > LumaApprox(light.surfaceContainerHigh) &&
              LumaApprox(light.surfaceContainerHigh) > LumaApprox(light.surfaceContainerHighest),
              "light surface container brightness decreasing");
        Check(light.dayBadgeBg != light.dayBadgeFg, "light dayBadge contrast colors distinct");
        Check(light.nightBadgeBg != light.nightBadgeFg, "light nightBadge contrast colors distinct");
        Check(light.danger == light.error && light.dangerContainer == light.errorContainer,
              "light danger aliases match error roles");
    }

    // Config adapters
    Config cfg{};
    cfg.appearance = 2; // Dark
    cfg.accentIndex = 3; // Terracotta
    cfg.language = AppLanguage::English;
    cfg.railPosition = 0; // Left
    const dw::MaterialPalette cfgPal = dw::buildPaletteForConfig(cfg);
    Check(cfgPal.dark && cfgPal.seed == presets[3].seed, "buildPaletteForConfig uses appearance & accentIndex");
    Check(IsGray(cfgPal.surface), "buildPaletteForConfig dark surface is R==G==B");
    Check(dw::resolveUiLanguage(cfg) == dw::UiLanguage::English, "resolveUiLanguage respects English");
    const auto insets = dw::computeWorkspaceInsets(dw::railPositionFromConfig(cfg.railPosition), 12, 48);
    Check(insets.left == 48 && insets.right == 12 && insets.bottom == 12, "computeWorkspaceInsets left rail");
    Check(dw::railPositionFromConfig(99) == dw::RailPosition::Bottom, "invalid railPosition falls back to Bottom");

    std::puts("PASS: OKLCH Material palette & Config adapters");
}

void TestAppleCorners() {
    using namespace dw::apple;

    Check(std::abs(concentricRadius(16.0f, 8.0f) - 8.0f) < 1e-4f, "16 - 8 = 8 concentric");
    Check(std::abs(concentricRadius(12.0f, 4.0f) - 8.0f) < 1e-4f, "12 - 4 = 8 concentric");
    Check(std::abs(concentricRadius(9.0f, 3.0f) - 6.0f) < 1e-4f, "9 - 3 = 6 concentric");
    Check(std::abs(concentricRadius(6.0f, 5.0f) - kMinNestedRadiusDp) < 1e-4f, "concentric floor clamp");

    const CornerSpec normal = computeCornerSpec(14.0f, 100.0f, 100.0f);
    Check(normal.active && normal.hasTransition && normal.reach > normal.radius,
          "normal squircle corner has transition");

    const CornerSpec capsule = computeCornerSpec(14.0f, 14.0f, 14.0f);
    Check(capsule.active && !capsule.hasTransition && std::abs(capsule.reach - capsule.radius) < 1e-4f,
          "capsule corner degenerates cleanly to circular arc");

    const CornerSpec tiny = computeCornerSpec(0.2f, 10.0f, 10.0f);
    Check(!tiny.active, "sub-half-pixel corner inactive");

    int moves = 0, lines = 0, cubics = 0, closes = 0;
    bool allFinite = true;
    auto checkPt = [&](Point2F pt) {
        if (!std::isfinite(pt.x) || !std::isfinite(pt.y)) allFinite = false;
    };
    emitContinuousRoundRect(
        10.0f, 20.0f, 200.0f, 120.0f, kWorkspaceCardRadiusDp,
        true, true, true, true,
        [&](Point2F p) { ++moves; checkPt(p); },
        [&](Point2F p) { ++lines; checkPt(p); },
        [&](Point2F c1, Point2F c2, Point2F e) { ++cubics; checkPt(c1); checkPt(c2); checkPt(e); },
        [&]() { ++closes; });
    Check(moves == 1 && closes == 1 && cubics == 12 && lines == 4 && allFinite,
          "emitContinuousRoundRect emits 4 corners * 3 cubics + 4 lines");

    int asymCubics = 0, asymCloses = 0;
    emitContinuousRoundRectRadii(
        0.0f, 0.0f, 100.0f, 40.0f, 12.0f, 4.0f, 4.0f, 12.0f,
        [&](Point2F p) { checkPt(p); },
        [&](Point2F p) { checkPt(p); },
        [&](Point2F c1, Point2F c2, Point2F e) { ++asymCubics; checkPt(c1); checkPt(c2); checkPt(e); },
        [&]() { ++asymCloses; });
    Check(asymCloses == 1 && asymCubics > 0 && allFinite, "emitContinuousRoundRectRadii asymmetric closes cleanly");

    std::puts("PASS: Apple Squircle corners & concentricity");
}

void TestSpringPhysics() {
    const dw::SpringParams springs[] = {
        dw::kSwitchPosSpring,
        dw::kSwitchPressSpring,
        dw::kSegmentedSpring,
        dw::kControlStateSpring,
        dw::kHoverFadeSpring,
        dw::kPaletteFadeSpring,
        dw::kPageTransitionSpring,
        dw::kRailExpandSpring,
    };
    const double dts[] = {1.0 / 60.0, 1.0 / 120.0, 1.0 / 240.0};

    for (const auto& sp : springs) {
        for (double dt : dts) {
            dw::SpringState s{};
            s.pos = 0.0;
            s.target = 1.0;
            s.vel = 0.0;
            bool running = true;
            int ticks = 0;
            double maxPos = 0.0;
            while (running && ticks < 2000) {
                running = dw::stepSpring(s, dt, sp);
                Check(std::isfinite(s.pos) && std::isfinite(s.vel), "spring finite during step");
                maxPos = std::max(maxPos, s.pos);
                ++ticks;
            }
            Check(!running && s.pos == 1.0 && s.vel == 0.0, "spring converges to target");
            Check(ticks < 1000, "spring settles in reasonable frame count");
            Check(maxPos <= 1.04, "spring overshoot bounded");
        }
    }

    // NaN / extreme dt resilience
    dw::SpringState bad{};
    bad.pos = std::nan("");
    bad.target = 2.0;
    bad.vel = std::numeric_limits<double>::infinity();
    Check(!dw::stepSpring(bad, 1.0 / 60.0, dw::kSegmentedSpring), "NaN state snaps cleanly");
    Check(bad.pos == 2.0 && bad.vel == 0.0, "NaN state recovered to target");

    dw::SpringState clampTest{0.0, 1.0, 0.0};
    Check(dw::stepSpring(clampTest, -1.0, dw::kSegmentedSpring), "negative dt clamped safely");
    Check(std::isfinite(clampTest.pos) && std::isfinite(clampTest.vel), "negative dt finite");

    const UINT interval = dw::animationIntervalMs(nullptr);
    Check(interval >= 4u && interval <= 16u, "animationIntervalMs within 60-240 Hz bounds");
    const LONGLONG t0 = dw::qpcNow();
    const LONGLONG t1 = dw::qpcNow();
    Check(dw::qpcSeconds(t0, t1) >= 0.0, "qpcSeconds non-negative");

    std::puts("PASS: QPC spring physics & refresh-rate interval");
}

void TestFontCatalog() {
    Check(dw::isCjkCodePoint(0x4E2D), "isCjkCodePoint recognizes Han");
    Check(!dw::isCjkCodePoint('A'), "isCjkCodePoint rejects Latin");
    Check(dw::isCjkCodePoint(0x20000u), "isCjkCodePoint recognizes CJK Ext B");

    // Mixed string including surrogate pair U+20000 (\xD840\xDC00) and smart quotes
    const std::wstring mixed = L"Hello \u201C\u4E2D\u6587\u201D \xD840\xDC00 World";
    const auto runs = dw::splitScriptFontRuns(mixed);
    Check(runs.size() >= 3, "splitScriptFontRuns segments Latin and CJK runs");
    uint32_t totalUnits = 0;
    for (const auto& r : runs) {
        Check(r.start == totalUnits, "runs contiguous");
        totalUnits += r.length;
    }
    Check(totalUnits == mixed.size(), "runs cover entire UTF-16 length");

    dw::prewarmSystemFontsAsync();
    const auto& catalog = dw::cachedSystemFonts();
    Check(!catalog.empty(), "cachedSystemFonts returns installed fonts");

    const auto zhFonts = dw::fontsForCategory(catalog, dw::FontCategory::Chinese);
    const auto enFonts = dw::fontsForCategory(catalog, dw::FontCategory::English);
    Check(!enFonts.empty(), "fontsForCategory(English) non-empty");
    (void)zhFonts;

    Config cfg{};
    const dw::FontConfig fc = dw::fontConfigFromConfig(cfg);
    const dw::ResolvedFonts rf = dw::resolveFontConfig(fc);
    Check(!rf.zh.empty() && !rf.en.empty(), "resolveFontConfig resolves defaults");

    dw::FontConfig missing{};
    missing.zh = L"NonExistentFont_XYZ_12345";
    missing.en = L"NonExistentFont_ABC_67890";
    const dw::ResolvedFonts rfFallback = dw::resolveFontConfig(missing, catalog);
    Check(!rfFallback.zh.empty() && !rfFallback.en.empty(), "missing fonts fall back safely");

    dw::shutdownSystemFontPrewarm();
    std::puts("PASS: Font catalog, mixed-script splitting & prewarm");
}

void TestPixelDrawAndBitmapCover() {
    dw::px::GraphicsSession session;

    const dw::MaterialPalette dark = dw::buildMaterialPalette(dw::accentPresets()[1].seed, true);
    const dw::MaterialPalette light = dw::buildMaterialPalette(dw::accentPresets()[2].seed, false);

    HDC screenDc = GetDC(nullptr);
    Check(screenDc != nullptr, "acquire screen DC");

    const int W = 320;
    const int H = 220;
    dw::px::CachedBuffer buf;
    HDC dc = buf.begin(screenDc, W, H, RECT{0, 0, W, H}, true);
    Check(dc != nullptr, "CachedBuffer::begin alphaAware");

    buf.clearTransparentFast(RECT{0, 0, W, H});
    dw::px::drawCard(dc, RECT{8, 8, 312, 212}, dw::apple::kWorkspaceCardRadiusDp,
        dark.cardBg, dark.outlineVariant, dark.dark);

    HFONT font = dw::px::createUiFont(14, FW_SEMIBOLD, dw::px::uiEnFontFamily());
    Check(font != nullptr, "createUiFont");

    dw::px::drawPillButton(dc, RECT{20, 20, 140, 52}, L"Apply", dw::px::Icon::Wallpaper,
        dw::px::ButtonVariant::Filled, true, false, false, dark, font, 96);
    dw::px::drawFab(dc, RECT{152, 20, 192, 60}, dw::px::Icon::Plus, false, false, dark, 96, 8.0f);
    dw::px::drawSwitch(dc, RECT{204, 24, 260, 56}, true, false, false, dark, 96, 0.85f, 0.4f);

    const dw::MaterialPalette midPal = dw::lerpMaterialPalette(dark, light, 0.5f);
    Check(midPal.primary != dark.primary || dark.primary == light.primary, "lerpMaterialPalette interpolates mid colors");
    Check(dw::lerpMaterialPalette(dark, light, 0.0f).cardBg == dark.cardBg, "lerpMaterialPalette(0) returns from");
    Check(dw::lerpMaterialPalette(dark, light, 1.0f).cardBg == light.cardBg, "lerpMaterialPalette(1) returns to");

    const std::vector<dw::px::SegmentedItem> segItems = {
        {L"Schedule", dw::px::Icon::Clock},
        {L"System", dw::px::Icon::Monitor},
    };
    const float segHoverWeights[2] = {0.25f, 0.75f};
    dw::px::drawSegmentedControl(dc, RECT{20, 68, 220, 100}, segItems, 0, 1, -1, dark, font, 96,
        -1.0f, -1, 0.25f, 1, nullptr, segHoverWeights);
    dw::px::drawPixelSwatch(dc, RECT{232, 66, 268, 102}, RGB(168, 199, 250), RGB(211, 227, 253), RGB(26, 115, 232),
        true, false, dark, 96, 0.65f, 0.35f);
    dw::px::drawSnackbar(dc, RECT{20, 170, 300, 202}, L"Wallpaper applied", light, font, 96);
    dw::px::drawTextAlpha(dc, RECT{20, 110, 200, 134}, L"\u52A8\u6001\u58C1\u7EB8 Dynamic",
        dark.onSurface, 200, font);

    // Exercise every new and ported icon enum
    const dw::px::Icon icons[] = {
        dw::px::Icon::Sun, dw::px::Icon::Moon, dw::px::Icon::Wallpaper, dw::px::Icon::Trash,
        dw::px::Icon::TrashOutline, dw::px::Icon::Refresh, dw::px::Icon::Monitor, dw::px::Icon::Clock,
        dw::px::Icon::LayoutFill, dw::px::Icon::FolderOpen, dw::px::Icon::Plus, dw::px::Icon::Minus,
        dw::px::Icon::Edit, dw::px::Icon::Palette, dw::px::Icon::TextSize, dw::px::Icon::Settings,
        dw::px::Icon::Check, dw::px::Icon::Close, dw::px::Icon::Minimize, dw::px::Icon::Maximize,
        dw::px::Icon::Restore, dw::px::Icon::ChevronLeft, dw::px::Icon::ChevronRight,
        dw::px::Icon::ChevronDown, dw::px::Icon::ChevronUp, dw::px::Icon::MoreHoriz,
        dw::px::Icon::Reset, dw::px::Icon::Info,
    };
    for (size_t i = 0; i < sizeof(icons) / sizeof(icons[0]); ++i) {
        const int ix = 20 + static_cast<int>(i % 12) * 20;
        const int iy = 136 + static_cast<int>(i / 12) * 16;
        dw::px::drawIcon(dc, RECT{ix, iy, ix + 16, iy + 16}, icons[i], dark.onSurface, 1.75f, 255);
    }

    // Exercise drawBitmapCover with both fastResizeMode=true and false
    Gdiplus::Bitmap srcBmp(64, 32, PixelFormat32bppPARGB);
    {
        Gdiplus::Graphics g(&srcBmp);
        Gdiplus::SolidBrush fill(Gdiplus::Color(255, 40, 140, 220));
        g.FillRectangle(&fill, 0, 0, 64, 32);
    }
    dw::px::drawBitmapCover(dc, &srcBmp, RECT{200, 110, 260, 150}, 6.0f, true, 255);
    dw::px::drawBitmapCover(dc, &srcBmp, RECT{264, 110, 304, 150}, 6.0f, false, 200);

    // Exercise drawBitmapSplitCover (left red half + right blue half, plus null fallback)
    Gdiplus::Bitmap leftBmp(64, 32, PixelFormat32bppPARGB);
    Gdiplus::Bitmap rightBmp(64, 32, PixelFormat32bppPARGB);
    {
        Gdiplus::Graphics gL(&leftBmp);
        Gdiplus::SolidBrush redBrush(Gdiplus::Color(255, 230, 40, 40));
        gL.FillRectangle(&redBrush, 0, 0, 64, 32);

        Gdiplus::Graphics gR(&rightBmp);
        Gdiplus::SolidBrush blueBrush(Gdiplus::Color(255, 40, 80, 230));
        gR.FillRectangle(&blueBrush, 0, 0, 64, 32);
    }
    dw::px::drawBitmapSplitCover(dc, &leftBmp, &rightBmp, RECT{200, 156, 280, 196}, 6.0f, false, 255);
    dw::px::drawBitmapSplitCover(dc, &leftBmp, nullptr, RECT{120, 156, 190, 196}, 6.0f, true, 255);

    buf.finish();
    buf.applyGaussianBlur(W, H, 4.0f, 1.15f);

    // Composite onto second buffer to verify SSE2/SWAR path
    dw::px::CachedBuffer dstBuf;
    HDC dstDc = dstBuf.begin(screenDc, W, H, RECT{0, 0, W, H}, true);
    dstBuf.clearTransparentFast(RECT{0, 0, W, H});
    buf.compositeOnto(dstDc, W, H, 0, 0, W, H, 255);
    dstBuf.finish();

    const COLORREF centerPx = GetPixel(dstDc, 160, 110);
    Check(centerPx != CLR_INVALID, "offscreen composited center pixel valid");

    // Note: applyGaussianBlur ran on buf, so sample well inside each half (blurred slightly, still strongly red/blue)
    const COLORREF splitLeftPx = GetPixel(dstDc, 220, 176);
    const COLORREF splitRightPx = GetPixel(dstDc, 260, 176);
    Check(splitLeftPx != CLR_INVALID && GetRValue(splitLeftPx) > 180 && GetBValue(splitLeftPx) < 90,
          "drawBitmapSplitCover left half renders left bitmap");
    Check(splitRightPx != CLR_INVALID && GetBValue(splitRightPx) > 180 && GetRValue(splitRightPx) < 90,
          "drawBitmapSplitCover right half renders right bitmap");

    DeleteObject(font);
    ReleaseDC(nullptr, screenDc);

    std::puts("PASS: GDI+ offscreen rendering, icons & drawBitmapCover smoke");
}

} // namespace

int main() {
    try {
        TestMaterialPalette();
        TestAppleCorners();
        TestSpringPhysics();
        TestFontCatalog();
        TestPixelDrawAndBitmapCover();
    } catch (...) {
        return 1;
    }
    std::printf("ALL M3 UI_KIT SMOKE CHECKS PASSED (%d checks)\n", g_checks);
    return 0;
}
