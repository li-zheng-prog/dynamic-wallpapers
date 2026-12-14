// 主题与配色模块：基于 OKLCH 感知色彩空间生成 Material You 动态色板，
// 读取 Windows 系统外观/语言/默认字体，并与共享 Config 配置无缝对接。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "material_theme.h"
#include <algorithm>
#include <cmath>

namespace dw {
namespace {

float clamp01(float v) {
    return std::clamp(v, 0.0f, 1.0f);
}

// sRGB 与线性光空间之间的标准伽马编解码（IEC 61966-2-1 分段曲线）。
float srgbToLinear(float c) {
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float linearToSrgb(float c) {
    c = clamp01(c);
    return (c <= 0.0031308f) ? (12.92f * c) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
}

// OKLCH 感知均匀色彩空间坐标：L 为亮度 [0,1]，C 为彩度，H 为色相角（弧度）。
struct Oklch {
    float L;
    float C;
    float H; // radians
};

// 将 sRGB COLORREF 经线性 RGB 与 LMS 锥体响应矩阵转换到 OKLCH 空间。
Oklch rgbToOklch(COLORREF color) {
    const float r = srgbToLinear(GetRValue(color) / 255.0f);
    const float g = srgbToLinear(GetGValue(color) / 255.0f);
    const float b = srgbToLinear(GetBValue(color) / 255.0f);

    const float l = std::cbrt(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    const float m = std::cbrt(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    const float s = std::cbrt(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);

    const float L = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
    const float a = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
    const float bk = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;

    const float C = std::sqrt(a * a + bk * bk);
    const float H = std::atan2(bk, a);
    return {L, C, H};
}

// 将 OKLCH 逆变换到线性 sRGB，并以微小浮点容差判断该色点是否落在 sRGB 可显示色域内。
bool oklchInGamut(float L, float C, float H, float& outR, float& outG, float& outB) {
    const float a = C * std::cos(H);
    const float b = C * std::sin(H);

    const float l_ = L + 0.3963377774f * a + 0.2158037573f * b;
    const float m_ = L - 0.1055613458f * a - 0.0638541728f * b;
    const float s_ = L - 0.0894841775f * a - 1.2914855480f * b;

    const float l = l_ * l_ * l_;
    const float m = m_ * m_ * m_;
    const float s = s_ * s_ * s_;

    outR = +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    outG = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    outB = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;

    constexpr float eps = -0.0005f;
    constexpr float hi = 1.0005f;
    return outR >= eps && outR <= hi && outG >= eps && outG <= hi && outB >= eps && outB <= hi;
}

// 在保持亮度 L 与色相 H 不变的前提下生成 sRGB 颜色；若目标彩度越界，则通过 14 次二分查找平滑收敛到色域边界。
// 当 targetC <= 0 时直接按纯中性灰阶计算，确保 R == G == B 零色偏。
COLORREF toneColor(float tone01, float targetC, float hueRad) {
    const float L = clamp01(tone01);
    if (targetC <= 0.0f) {
        const float lin = L * L * L;
        const BYTE v = static_cast<BYTE>(std::lround(linearToSrgb(lin) * 255.0f));
        return RGB(v, v, v);
    }

    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (!oklchInGamut(L, targetC, hueRad, r, g, b)) {
        float lo = 0.0f;
        float hi = targetC;
        for (int iter = 0; iter < 14; ++iter) {
            const float mid = 0.5f * (lo + hi);
            float tr = 0.0f, tg = 0.0f, tb = 0.0f;
            if (oklchInGamut(L, mid, hueRad, tr, tg, tb)) {
                lo = mid;
                r = tr;
                g = tg;
                b = tb;
            } else {
                hi = mid;
            }
        }
        oklchInGamut(L, lo, hueRad, r, g, b);
    }
    const auto toByte = [](float lin) -> BYTE {
        return static_cast<BYTE>(std::lround(linearToSrgb(lin) * 255.0f));
    };
    return RGB(toByte(r), toByte(g), toByte(b));
}

} // namespace

const std::array<AccentPreset, kAccentPresetCount>& accentPresets() {
    static const std::array<AccentPreset, kAccentPresetCount> kPresets = {{
        {L"\u7CFB\u7EDF\u8272", L"System", RGB(26, 115, 232), RGB(168, 199, 250), RGB(211, 227, 253), RGB(26, 115, 232)},
        {L"\u7ECF\u5178\u84DD", L"Classic Blue", RGB(26, 115, 232), RGB(168, 199, 250), RGB(211, 227, 253), RGB(11, 87, 208)},
        {L"\u9F20\u5C3E\u8349\u7EFF", L"Sage Green", RGB(56, 106, 32), RGB(183, 211, 168), RGB(216, 231, 203), RGB(56, 106, 32)},
        {L"\u9676\u571F\u6696\u6A59", L"Terracotta", RGB(156, 67, 39), RGB(242, 184, 162), RGB(255, 219, 207), RGB(156, 67, 39)},
        {L"\u4E01\u9999\u7D2B", L"Lavender", RGB(103, 80, 164), RGB(208, 188, 255), RGB(234, 221, 255), RGB(103, 80, 164)},
        {L"\u6D77\u76D0\u9752", L"Sea Salt", RGB(0, 104, 116), RGB(151, 220, 230), RGB(194, 237, 244), RGB(0, 104, 116)},
        {L"\u8393\u679C\u7C89", L"Berry Pink", RGB(152, 64, 97), RGB(247, 177, 201), RGB(255, 217, 226), RGB(152, 64, 97)},
    }};
    return kPresets;
}

const wchar_t* accentPresetName(const AccentPreset& preset, UiLanguage lang) {
    return (lang == UiLanguage::English && preset.nameEn && preset.nameEn[0] != L'\0')
        ? preset.nameEn
        : preset.name;
}

// 读取 Windows DWM 系统主题强调色，忽略无效值以及纯黑/纯白并回退至默认经典蓝。
COLORREF readSystemAccent() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", 0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegQueryValueExW(key, L"AccentColor", nullptr, nullptr, reinterpret_cast<BYTE*>(&value), &size);
        RegCloseKey(key);
    }
    const COLORREF raw = value ? RGB(GetRValue(value), GetGValue(value), GetBValue(value)) : RGB(26, 115, 232);
    return (raw == RGB(0, 0, 0) || raw == RGB(255, 255, 255)) ? RGB(26, 115, 232) : raw;
}

// 从 Windows 个性化注册表 AppsUseLightTheme 读取应用深色模式状态（0 表示深色）。
bool readSystemDarkMode() {
    DWORD value = 1;
    DWORD size = sizeof(value);
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<BYTE*>(&value), &size);
        RegCloseKey(key);
    }
    return value == 0;
}

// 检测系统界面语言（优先查 UI 语言 ID，回退检查区域名 "zh" 前缀），用于自动切换中英文 UI。
UiLanguage readSystemLanguage() {
    const LANGID uiLang = GetUserDefaultUILanguage();
    if (uiLang != 0) {
        return (PRIMARYLANGID(uiLang) == LANG_CHINESE) ? UiLanguage::Chinese : UiLanguage::English;
    }
    const std::wstring locale = readSystemDefaultLocaleName();
    if (locale.size() >= 2 &&
        (locale[0] == L'z' || locale[0] == L'Z') &&
        (locale[1] == L'h' || locale[1] == L'H')) {
        return UiLanguage::Chinese;
    }
    return UiLanguage::English;
}

UiLanguage resolveUiLanguage(AppLanguage language) {
    const bool windowsChinese = (readSystemLanguage() == UiLanguage::Chinese);
    return ResolveAppLanguage(language, windowsChinese) ? UiLanguage::Chinese : UiLanguage::English;
}

UiLanguage resolveUiLanguage(const Config& cfg) {
    return resolveUiLanguage(cfg.language);
}

bool resolveDarkMode(const Config& cfg) {
    const ThemeMode mode = themeModeFromConfig(cfg.appearance);
    if (mode == ThemeMode::Dark) return true;
    if (mode == ThemeMode::Light) return false;
    return readSystemDarkMode();
}

// 获取系统默认 UI 字体族：优先取非客户区消息字体，其次回退 DEFAULT_GUI_FONT，
// 并追踪注册表 FontSubstitutes 最多两跳（剥离 ",charset" 后缀），使 DirectWrite 与 GDI 保持一致。
std::wstring readSystemDefaultFontFamily() {
    std::wstring face;
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0) &&
        ncm.lfMessageFont.lfFaceName[0] != L'\0') {
        face = ncm.lfMessageFont.lfFaceName;
    }
    if (face.empty()) {
        if (auto stock = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT))) {
            LOGFONTW lf{};
            if (GetObjectW(stock, sizeof(lf), &lf) > 0 && lf.lfFaceName[0] != L'\0') {
                face = lf.lfFaceName;
            }
        }
    }
    if (!face.empty()) {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\FontSubstitutes",
                0, KEY_READ, &key) == ERROR_SUCCESS) {
            for (int hop = 0; hop < 2; ++hop) {
                wchar_t buf[LF_FACESIZE * 2] = {};
                DWORD bytes = sizeof(buf) - sizeof(wchar_t);
                DWORD type = 0;
                if (RegQueryValueExW(key, face.c_str(), nullptr, &type, reinterpret_cast<BYTE*>(buf), &bytes) != ERROR_SUCCESS ||
                    (type != REG_SZ && type != REG_EXPAND_SZ) || buf[0] == L'\0') {
                    break;
                }
                std::wstring mapped(buf);
                const size_t comma = mapped.find(L',');
                if (comma != std::wstring::npos) {
                    mapped.resize(comma);
                }
                while (!mapped.empty() && (mapped.back() == L' ' || mapped.back() == L'\t')) {
                    mapped.pop_back();
                }
                if (mapped.empty() || mapped == face) break;
                face = std::move(mapped);
            }
            RegCloseKey(key);
        }
    }
    return face.empty() ? std::wstring(L"Segoe UI") : face;
}

std::wstring readSystemDefaultLocaleName() {
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = {};
    if (GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH) > 0 && locale[0] != L'\0') {
        return std::wstring(locale);
    }
    return L"en-US";
}

// 在 sRGB 空间对基色与覆盖色按不透明度 alpha 做线性混合。
COLORREF blendColor(COLORREF base, COLORREF overlay, float alpha) {
    const float a = clamp01(alpha);
    const auto mix = [a](BYTE b, BYTE o) -> BYTE {
        return static_cast<BYTE>(std::lround(b * (1.0f - a) + o * a));
    };
    return RGB(mix(GetRValue(base), GetRValue(overlay)),
        mix(GetGValue(base), GetGValue(overlay)),
        mix(GetBValue(base), GetBValue(overlay)));
}

// 按 BT.601 感知亮度挑选可读前景色（亮背景返回深灰，暗背景返回纯白）。
COLORREF contrastTextOn(COLORREF bg) {
    const float luma = (0.299f * GetRValue(bg) + 0.587f * GetGValue(bg) + 0.114f * GetBValue(bg)) / 255.0f;
    return luma > 0.58f ? RGB(26, 28, 30) : RGB(255, 255, 255);
}

// 基于 Material You TonalSpot 算法从单一主题种子色推导完整明暗调色板：
// 低彩度灰色种子自动回退默认蓝色相；由主色相派生低彩度次色、+60° 和谐三色；
// 深色模式采用纯中性无色偏表面（R == G == B），并生成壁纸日/夜状态徽章与危险色语义。
MaterialPalette buildMaterialPalette(COLORREF seed, bool dark) {
    MaterialPalette p{};
    p.dark = dark;
    p.seed = seed;

    const Oklch base = rgbToOklch(seed);
    const bool nearGray = base.C < 0.025f;
    const float primaryHue = nearGray ? 4.46f : base.H; // fallback to Pixel Blue hue (~255 deg)
    const float primaryC = nearGray ? 0.14f : std::clamp(base.C, 0.11f, 0.19f);
    const float secondaryC = std::clamp(primaryC * 0.34f, 0.032f, 0.052f);
    const float tertiaryHue = primaryHue + 1.04719755f; // +60 deg harmonious TonalSpot shift
    const float tertiaryC = std::clamp(primaryC * 0.72f, 0.08f, 0.145f);
    const float neutralC = nearGray ? 0.006f : 0.011f;
    const float neutralVarC = nearGray ? 0.012f : 0.022f;

    if (!dark) {
        p.primary = toneColor(0.50f, primaryC, primaryHue);
        p.onPrimary = RGB(255, 255, 255);
        p.primaryContainer = toneColor(0.90f, primaryC * 0.42f, primaryHue);
        p.onPrimaryContainer = toneColor(0.24f, primaryC * 0.75f, primaryHue);

        p.secondary = toneColor(0.49f, secondaryC, primaryHue);
        p.onSecondary = RGB(255, 255, 255);
        p.secondaryContainer = toneColor(0.905f, secondaryC * 0.95f, primaryHue);
        p.onSecondaryContainer = toneColor(0.24f, secondaryC * 1.15f, primaryHue);

        p.tertiary = toneColor(0.48f, tertiaryC, tertiaryHue);
        p.onTertiary = RGB(255, 255, 255);
        p.tertiaryContainer = toneColor(0.91f, tertiaryC * 0.38f, tertiaryHue);
        p.onTertiaryContainer = toneColor(0.24f, tertiaryC * 0.75f, tertiaryHue);

        p.surface = toneColor(0.985f, neutralC, primaryHue);
        p.surfaceContainerLowest = RGB(255, 255, 255);
        p.surfaceContainerLow = toneColor(0.972f, neutralC * 1.1f, primaryHue);
        p.surfaceContainer = toneColor(0.946f, neutralC * 1.35f, primaryHue);
        p.surfaceContainerHigh = toneColor(0.918f, neutralC * 1.55f, primaryHue);
        p.surfaceContainerHighest = toneColor(0.888f, neutralVarC * 0.9f, primaryHue);

        p.onSurface = toneColor(0.20f, neutralC, primaryHue);
        p.onSurfaceVariant = toneColor(0.44f, neutralVarC, primaryHue);
        p.outline = toneColor(0.57f, neutralVarC, primaryHue);
        p.outlineVariant = toneColor(0.84f, neutralVarC * 0.85f, primaryHue);

        p.inverseSurface = toneColor(0.26f, neutralC, primaryHue);
        p.inverseOnSurface = toneColor(0.95f, neutralC, primaryHue);
        p.inversePrimary = toneColor(0.80f, primaryC * 0.78f, primaryHue);

        p.error = RGB(179, 38, 30);
        p.onError = RGB(255, 255, 255);
        p.errorContainer = RGB(249, 222, 220);
        p.onErrorContainer = RGB(65, 14, 11);

        p.canvasBg = p.surfaceContainer;
        p.cardBg = p.surfaceContainerLowest;
        p.railBg = p.surfaceContainer;
        p.toolbarBg = p.surfaceContainerLow;
        p.selectionBg = blendColor(p.cardBg, p.primary, 0.20f);

        p.dayBadgeBg = toneColor(0.92f, 0.065f, 1.48f);
        p.dayBadgeFg = toneColor(0.36f, 0.115f, 1.32f);
        p.nightBadgeBg = toneColor(0.90f, 0.048f, 4.78f);
        p.nightBadgeFg = toneColor(0.34f, 0.125f, 4.72f);
    } else {
        p.primary = toneColor(0.80f, primaryC * 0.82f, primaryHue);
        p.onPrimary = toneColor(0.23f, primaryC * 0.70f, primaryHue);
        p.primaryContainer = toneColor(0.35f, primaryC * 0.75f, primaryHue);
        p.onPrimaryContainer = toneColor(0.93f, primaryC * 0.38f, primaryHue);

        p.secondary = toneColor(0.79f, secondaryC, primaryHue);
        p.onSecondary = toneColor(0.24f, secondaryC, primaryHue);
        p.secondaryContainer = toneColor(0.34f, secondaryC * 1.15f, primaryHue);
        p.onSecondaryContainer = toneColor(0.92f, secondaryC * 0.65f, primaryHue);

        p.tertiary = toneColor(0.80f, tertiaryC * 0.78f, tertiaryHue);
        p.onTertiary = toneColor(0.24f, tertiaryC * 0.65f, tertiaryHue);
        p.tertiaryContainer = toneColor(0.35f, tertiaryC * 0.72f, tertiaryHue);
        p.onTertiaryContainer = toneColor(0.93f, tertiaryC * 0.35f, tertiaryHue);

        // Dark mode: pure neutral achromatic gray surfaces (R == G == B, zero theme hue tint)
        p.surface = toneColor(0.165f, 0.0f, 0.0f);
        p.surfaceContainerLowest = toneColor(0.135f, 0.0f, 0.0f);
        p.surfaceContainerLow = toneColor(0.205f, 0.0f, 0.0f);
        p.surfaceContainer = toneColor(0.235f, 0.0f, 0.0f);
        p.surfaceContainerHigh = toneColor(0.275f, 0.0f, 0.0f);
        p.surfaceContainerHighest = toneColor(0.320f, 0.0f, 0.0f);

        p.onSurface = toneColor(0.915f, 0.0f, 0.0f);
        p.onSurfaceVariant = toneColor(0.74f, 0.0f, 0.0f);
        p.outline = toneColor(0.58f, 0.0f, 0.0f);
        p.outlineVariant = toneColor(0.34f, 0.0f, 0.0f);

        p.inverseSurface = toneColor(0.91f, 0.0f, 0.0f);
        p.inverseOnSurface = toneColor(0.22f, 0.0f, 0.0f);
        p.inversePrimary = toneColor(0.49f, primaryC, primaryHue);

        p.error = RGB(242, 184, 181);
        p.onError = RGB(96, 20, 16);
        p.errorContainer = RGB(140, 29, 24);
        p.onErrorContainer = RGB(249, 222, 220);

        p.canvasBg = p.surface;
        p.cardBg = p.surfaceContainerLow;
        p.railBg = p.surface;
        p.toolbarBg = p.surfaceContainer;
        p.selectionBg = blendColor(p.cardBg, p.primary, 0.30f);

        p.dayBadgeBg = toneColor(0.31f, 0.065f, 1.38f);
        p.dayBadgeFg = toneColor(0.86f, 0.125f, 1.50f);
        p.nightBadgeBg = toneColor(0.30f, 0.060f, 4.78f);
        p.nightBadgeFg = toneColor(0.84f, 0.105f, 4.76f);
    }

    p.danger = p.error;
    p.onDanger = p.onError;
    p.dangerContainer = p.errorContainer;
    p.onDangerContainer = p.onErrorContainer;
    return p;
}

MaterialPalette buildPaletteForConfig(const Config& cfg) {
    const bool dark = resolveDarkMode(cfg);
    const auto& presets = accentPresets();
    COLORREF seed = readSystemAccent();
    if (cfg.accentIndex > 0 && static_cast<size_t>(cfg.accentIndex) < presets.size()) {
        seed = presets[static_cast<size_t>(cfg.accentIndex)].seed;
    }
    return buildMaterialPalette(seed, dark);
}

MaterialPalette lerpMaterialPalette(const MaterialPalette& from, const MaterialPalette& to, float t) {
    const float k = std::clamp(t, 0.0f, 1.0f);
    if (k <= 0.001f) return from;
    if (k >= 0.999f) return to;

    auto mix = [k](COLORREF a, COLORREF b) -> COLORREF {
        return blendColor(a, b, k);
    };

    MaterialPalette out = to;
    out.dark = (k < 0.5f) ? from.dark : to.dark;
    out.seed = mix(from.seed, to.seed);

    out.primary = mix(from.primary, to.primary);
    out.onPrimary = mix(from.onPrimary, to.onPrimary);
    out.primaryContainer = mix(from.primaryContainer, to.primaryContainer);
    out.onPrimaryContainer = mix(from.onPrimaryContainer, to.onPrimaryContainer);

    out.secondary = mix(from.secondary, to.secondary);
    out.onSecondary = mix(from.onSecondary, to.onSecondary);
    out.secondaryContainer = mix(from.secondaryContainer, to.secondaryContainer);
    out.onSecondaryContainer = mix(from.onSecondaryContainer, to.onSecondaryContainer);

    out.tertiary = mix(from.tertiary, to.tertiary);
    out.onTertiary = mix(from.onTertiary, to.onTertiary);
    out.tertiaryContainer = mix(from.tertiaryContainer, to.tertiaryContainer);
    out.onTertiaryContainer = mix(from.onTertiaryContainer, to.onTertiaryContainer);

    out.surface = mix(from.surface, to.surface);
    out.surfaceContainerLowest = mix(from.surfaceContainerLowest, to.surfaceContainerLowest);
    out.surfaceContainerLow = mix(from.surfaceContainerLow, to.surfaceContainerLow);
    out.surfaceContainer = mix(from.surfaceContainer, to.surfaceContainer);
    out.surfaceContainerHigh = mix(from.surfaceContainerHigh, to.surfaceContainerHigh);
    out.surfaceContainerHighest = mix(from.surfaceContainerHighest, to.surfaceContainerHighest);

    out.onSurface = mix(from.onSurface, to.onSurface);
    out.onSurfaceVariant = mix(from.onSurfaceVariant, to.onSurfaceVariant);
    out.outline = mix(from.outline, to.outline);
    out.outlineVariant = mix(from.outlineVariant, to.outlineVariant);

    out.inverseSurface = mix(from.inverseSurface, to.inverseSurface);
    out.inverseOnSurface = mix(from.inverseOnSurface, to.inverseOnSurface);
    out.inversePrimary = mix(from.inversePrimary, to.inversePrimary);

    out.error = mix(from.error, to.error);
    out.onError = mix(from.onError, to.onError);
    out.errorContainer = mix(from.errorContainer, to.errorContainer);
    out.onErrorContainer = mix(from.onErrorContainer, to.onErrorContainer);

    out.canvasBg = mix(from.canvasBg, to.canvasBg);
    out.cardBg = mix(from.cardBg, to.cardBg);
    out.railBg = mix(from.railBg, to.railBg);
    out.toolbarBg = mix(from.toolbarBg, to.toolbarBg);
    out.selectionBg = mix(from.selectionBg, to.selectionBg);

    out.dayBadgeBg = mix(from.dayBadgeBg, to.dayBadgeBg);
    out.dayBadgeFg = mix(from.dayBadgeFg, to.dayBadgeFg);
    out.nightBadgeBg = mix(from.nightBadgeBg, to.nightBadgeBg);
    out.nightBadgeFg = mix(from.nightBadgeFg, to.nightBadgeFg);

    out.danger = out.error;
    out.onDanger = out.onError;
    out.dangerContainer = out.errorContainer;
    out.onDangerContainer = out.onErrorContainer;
    return out;
}

} // namespace dw
