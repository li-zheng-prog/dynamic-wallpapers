#pragma once
// 主题与配色引擎：Material You (OKLCH) 动态调色板生成、系统外观/语言读取及 Config 适配。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../core.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <string>

namespace dw {

// 应用明暗主题模式（对应 Config::appearance: 0=system, 1=light, 2=dark）
enum class ThemeMode : int {
    System = 0,
    Light = 1,
    Dark = 2,
};

// 实际解析后的界面显示语言
enum class UiLanguage : int {
    Chinese = 0,
    English = 1,
};

// 悬浮导航栏停靠位置（对应 Config::railPosition: 0=left, 1=right, 2=bottom）
enum class RailPosition : int {
    Left = 0,
    Right = 1,
    Bottom = 2,
};

// 工作区左/右/底三边外留白（像素）
struct WorkspaceInsets {
    int left = 0;
    int right = 0;
    int bottom = 0;
};

constexpr WorkspaceInsets computeWorkspaceInsets(RailPosition railPos, int panelGap, int railGutter) {
    return WorkspaceInsets{
        (railPos == RailPosition::Left) ? railGutter : panelGap,
        (railPos == RailPosition::Right) ? railGutter : panelGap,
        (railPos == RailPosition::Bottom) ? railGutter : panelGap,
    };
}

inline ThemeMode themeModeFromConfig(int raw) {
    return (raw >= 0 && raw <= 2) ? static_cast<ThemeMode>(raw) : ThemeMode::System;
}

inline RailPosition railPositionFromConfig(int raw) {
    return (raw >= 0 && raw <= 2) ? static_cast<RailPosition>(raw) : RailPosition::Bottom;
}

// 预设强调色方案及其三分区色板预览颜色
struct AccentPreset {
    const wchar_t* name;
    const wchar_t* nameEn;
    COLORREF seed;
    COLORREF swatchTop;
    COLORREF swatchBottomLeft;
    COLORREF swatchBottomRight;
};

inline constexpr size_t kAccentPresetCount = 7; // 0 = Follow System, 1..6 = Material You Presets

// 完整 Material 3 语义调色板（含核心角色、表面层级与壁纸应用语义色）
struct MaterialPalette {
    bool dark = false;
    COLORREF seed = RGB(26, 115, 232);

    // Material 3 Core Roles
    COLORREF primary = 0;
    COLORREF onPrimary = 0;
    COLORREF primaryContainer = 0;
    COLORREF onPrimaryContainer = 0;

    COLORREF secondary = 0;
    COLORREF onSecondary = 0;
    COLORREF secondaryContainer = 0;
    COLORREF onSecondaryContainer = 0;

    COLORREF tertiary = 0;
    COLORREF onTertiary = 0;
    COLORREF tertiaryContainer = 0;
    COLORREF onTertiaryContainer = 0;

    // Surface Hierarchy (dark == true guarantees R == G == B achromatic neutrals)
    COLORREF surface = 0;
    COLORREF surfaceContainerLowest = 0;
    COLORREF surfaceContainerLow = 0;
    COLORREF surfaceContainer = 0;
    COLORREF surfaceContainerHigh = 0;
    COLORREF surfaceContainerHighest = 0;

    COLORREF onSurface = 0;
    COLORREF onSurfaceVariant = 0;
    COLORREF outline = 0;
    COLORREF outlineVariant = 0;

    COLORREF inverseSurface = 0;
    COLORREF inverseOnSurface = 0;
    COLORREF inversePrimary = 0;

    COLORREF error = 0;
    COLORREF onError = 0;
    COLORREF errorContainer = 0;
    COLORREF onErrorContainer = 0;

    // App Surface Layering
    COLORREF canvasBg = 0;
    COLORREF cardBg = 0;
    COLORREF railBg = 0;
    COLORREF toolbarBg = 0;
    COLORREF selectionBg = 0;

    // Dynamic Wallpapers Semantic Roles
    COLORREF dayBadgeBg = 0;
    COLORREF dayBadgeFg = 0;
    COLORREF nightBadgeBg = 0;
    COLORREF nightBadgeFg = 0;
    COLORREF danger = 0;
    COLORREF onDanger = 0;
    COLORREF dangerContainer = 0;
    COLORREF onDangerContainer = 0;
};

// 获取预设强调色列表与本地化名称
const std::array<AccentPreset, kAccentPresetCount>& accentPresets();
const wchar_t* accentPresetName(const AccentPreset& preset, UiLanguage lang);

// 读取 Windows 系统主题、强调色、语言与默认字体/区域设置
COLORREF readSystemAccent();
bool readSystemDarkMode();
UiLanguage readSystemLanguage();
UiLanguage resolveUiLanguage(AppLanguage language);
UiLanguage resolveUiLanguage(const Config& cfg);
bool resolveDarkMode(const Config& cfg);
std::wstring readSystemDefaultFontFamily();
std::wstring readSystemDefaultLocaleName();

// 颜色线性混合与前景对比文字色计算
COLORREF blendColor(COLORREF base, COLORREF overlay, float alpha);
COLORREF contrastTextOn(COLORREF bg);

// 基于种子色与深浅模式生成完整的 Material You 调色板
MaterialPalette buildMaterialPalette(COLORREF seed, bool dark);
MaterialPalette buildPaletteForConfig(const Config& cfg);
MaterialPalette lerpMaterialPalette(const MaterialPalette& from, const MaterialPalette& to, float t);

} // namespace dw
