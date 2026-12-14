#pragma once
// 系统字体枚举、分类筛选、预设匹配及中英混排 DirectWrite 回退链模块。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "material_theme.h"
#include <dwrite.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dw {

// 可独立配置的两类 UI 字体槽位（中文 / 英文）
enum class FontCategory : int {
    Chinese = 0,
    English = 1,
};

inline constexpr size_t kFontCategoryCount = 2;

// 用户持久化的字体偏好（空字符串表示“跟随系统”）
struct FontConfig {
    std::wstring zh; // empty = Follow System
    std::wstring en; // empty = Follow System

    std::wstring& at(FontCategory cat) {
        return (cat == FontCategory::Chinese) ? zh : en;
    }

    const std::wstring& at(FontCategory cat) const {
        return (cat == FontCategory::Chinese) ? zh : en;
    }

    bool isAllDefault() const {
        return zh.empty() && en.empty();
    }

    bool operator==(const FontConfig& o) const {
        return zh == o.zh && en == o.en;
    }
    bool operator!=(const FontConfig& o) const { return !(*this == o); }
};

inline FontConfig fontConfigFromConfig(const Config& cfg) {
    return FontConfig{cfg.chineseFont, cfg.englishFont};
}

struct ResolvedFonts {
    std::wstring zh;
    std::wstring en;

    bool operator==(const ResolvedFonts& o) const {
        return zh == o.zh && en == o.en;
    }
    bool operator!=(const ResolvedFonts& o) const { return !(*this == o); }
};

struct InstalledFontInfo {
    std::wstring familyName; // Canonical family name (en-US preferred) persisted in config
    std::wstring displayZh;  // Localized zh-CN name (fallback to familyName)
    std::wstring displayEn;  // Localized en-US name (fallback to familyName)
    bool supportsCjk = false;
    bool supportsLatin = false;
    bool isSymbolOnly = false;
};

struct FontPresetInfo {
    const wchar_t* nameZh;
    const wchar_t* nameEn;
    const wchar_t* descZh;
    const wchar_t* descEn;
};

inline constexpr size_t kFontPresetCount = 4; // 0 = System, 1 = Modern Sans, 2 = Academic Serif, 3 = Literary

const std::array<FontPresetInfo, kFontPresetCount>& fontPresetInfos();
const wchar_t* fontCategoryLabel(FontCategory category, bool englishUi);

// 通过 DirectWrite 枚举已安装的 Windows 字体（按字族分组，排除 '@' 竖排别名）
std::vector<InstalledFontInfo> enumerateSystemFonts();

// 进程级系统字体目录缓存（收到 WM_FONTCHANGE 时需调用 invalidateSystemFontCache）
const std::vector<InstalledFontInfo>& cachedSystemFonts();
bool isSystemFontCatalogLoaded();
void releaseSystemFontCache();
void invalidateSystemFontCache();
// 后台低优先级异步预热字体目录（建议在主窗口显示后再调用）
void prewarmSystemFontsAsync();
// 取消并等待预热线程安全退出（进程退出前调用）
void shutdownSystemFontPrewarm();

// 按字体类别筛选并排序后的可用字体列表
std::vector<const InstalledFontInfo*> fontsForCategory(
    const std::vector<InstalledFontInfo>& catalog, FontCategory category);

// 查询规范字体族名对应的本地化显示名称
std::wstring fontDisplayName(
    const std::vector<InstalledFontInfo>& catalog,
    std::wstring_view familyName,
    bool englishUi);

// 根据本机已安装字体构建自适应预设组合，以及反查当前配置是否命中预设
FontConfig buildFontPresetConfig(size_t presetIndex, const std::vector<InstalledFontInfo>& catalog);
int matchFontPreset(const FontConfig& config, const std::vector<InstalledFontInfo>& catalog);

// 将 FontConfig 解析为保证可用的系统字体族
ResolvedFonts resolveFontConfig(const FontConfig& config, const std::vector<InstalledFontInfo>& catalog);
ResolvedFonts resolveFontConfig(const FontConfig& config);

// Unicode CJK / 中文字符判断（支持 UTF-16 代理对）
bool isCjkCodePoint(uint32_t cp);

struct ScriptFontRun {
    uint32_t start = 0;  // UTF-16 code unit offset
    uint32_t length = 0; // UTF-16 code unit count
    bool isCjk = false;
};

// 将 UTF-16 文本切分为连续的 CJK 与非 CJK 片段（含上下文相关的弯引号/破折号归属）
std::vector<ScriptFontRun> splitScriptFontRuns(std::wstring_view text);

// 在 DirectWrite TextLayout 的 [rangeStart, rangeStart + text.size()) 区间应用 CJK/Latin 混排字体
void applyMixedScriptFonts(
    IDWriteTextLayout* layout,
    std::wstring_view text,
    uint32_t rangeStart,
    std::wstring_view primaryFamily,
    std::wstring_view cjkFamily);

// 为 DirectWrite TextFormat 挂载自定义字体回退链（CJK -> cjkFamily，末级串联系统默认回退）
void applyFontFallback(
    IDWriteFactory* dwriteFactory,
    IDWriteTextFormat* format,
    std::wstring_view cjkFamily);

} // namespace dw
