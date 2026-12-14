// 字体管理与排版回退模块：基于 DirectWrite 枚举并分类系统字体，
// 提供自适应字体预设、中英混排脚本切分及自定义字体回退链。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "font_catalog.h"
#include <dwrite_2.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwctype>
#include <initializer_list>
#include <mutex>
#include <thread>

namespace dw {
namespace {

template <typename T>
class LocalComPtr {
public:
    LocalComPtr() = default;
    ~LocalComPtr() { reset(); }
    LocalComPtr(const LocalComPtr&) = delete;
    LocalComPtr& operator=(const LocalComPtr&) = delete;
    void reset(T* p = nullptr) {
        if (p_) p_->Release();
        p_ = p;
    }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    T** put() {
        reset();
        return &p_;
    }

private:
    T* p_ = nullptr;
};

bool iequals(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) return false;
    }
    return true;
}

bool iless(std::wstring_view a, std::wstring_view b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        const wint_t ca = std::towlower(a[i]);
        const wint_t cb = std::towlower(b[i]);
        if (ca != cb) return ca < cb;
    }
    return a.size() < b.size();
}

std::wstring readLocalizedName(IDWriteLocalizedStrings* names, const wchar_t* locale) {
    if (!names) return {};
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (locale && locale[0] != L'\0') {
        if (FAILED(names->FindLocaleName(locale, &index, &exists)) || !exists) {
            return {};
        }
    } else if (names->GetCount() == 0) {
        return {};
    }
    UINT32 len = 0;
    if (FAILED(names->GetStringLength(index, &len)) || len == 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    if (FAILED(names->GetString(index, out.data(), len + 1))) return {};
    return out;
}

bool hasChar(IDWriteFont* font, uint32_t cp) {
    if (!font) return false;
    BOOL exists = FALSE;
    return SUCCEEDED(font->HasCharacter(cp, &exists)) && exists;
}

bool isKnownExcludedSymbolFamily(std::wstring_view name) {
    static constexpr const wchar_t* kExcluded[] = {
        L"Segoe MDL2 Assets",
        L"Segoe Fluent Icons",
        L"HoloLens MDL2 Assets",
        L"Segoe UI Emoji",
        L"Webdings",
        L"Wingdings",
        L"Wingdings 2",
        L"Wingdings 3",
        L"Marlett",
        L"Symbol",
        L"Bookshelf Symbol 7",
        L"MT Extra",
        L"MS Outlook",
        L"MS Reference Specialty",
    };
    for (const wchar_t* ex : kExcluded) {
        if (iequals(name, ex)) return true;
    }
    return false;
}

std::wstring extractCanonicalFamilyName(IDWriteFontFamily* family, std::wstring* outEn = nullptr, std::wstring* outZh = nullptr) {
    if (!family) return {};
    LocalComPtr<IDWriteLocalizedStrings> names;
    if (FAILED(family->GetFamilyNames(names.put())) || !names || names->GetCount() == 0) return {};

    std::wstring enName = readLocalizedName(names.get(), L"en-us");
    if (enName.empty()) enName = readLocalizedName(names.get(), L"en-US");
    std::wstring zhName;
    if (outZh) {
        zhName = readLocalizedName(names.get(), L"zh-cn");
        if (zhName.empty()) zhName = readLocalizedName(names.get(), L"zh-CN");
        if (zhName.empty()) zhName = readLocalizedName(names.get(), L"zh-hans");
        if (zhName.empty()) zhName = readLocalizedName(names.get(), L"zh-tw");
    }

    std::wstring firstName = readLocalizedName(names.get(), nullptr);
    std::wstring canonical = !enName.empty() ? enName : firstName;
    if (canonical.empty() || canonical[0] == L'@') return {};
    if (outEn) *outEn = !enName.empty() ? std::move(enName) : canonical;
    if (outZh) *outZh = !zhName.empty() ? std::move(zhName) : canonical;
    return canonical;
}

std::wstring resolveFamilyDirect(IDWriteFontCollection* collection, const std::wstring& requested) {
    if (!collection || requested.empty()) return {};

    UINT32 index = 0;
    BOOL exists = FALSE;
    if (SUCCEEDED(collection->FindFamilyName(requested.c_str(), &index, &exists)) && exists) {
        LocalComPtr<IDWriteFontFamily> family;
        if (SUCCEEDED(collection->GetFontFamily(index, family.put())) && family) {
            std::wstring canonical = extractCanonicalFamilyName(family.get());
            if (!canonical.empty()) return canonical;
        }
    }

    const UINT32 familyCount = collection->GetFontFamilyCount();
    for (UINT32 i = 0; i < familyCount; ++i) {
        LocalComPtr<IDWriteFontFamily> family;
        if (FAILED(collection->GetFontFamily(i, family.put())) || !family) continue;
        std::wstring enName;
        std::wstring zhName;
        std::wstring canonical = extractCanonicalFamilyName(family.get(), &enName, &zhName);
        if (canonical.empty()) continue;
        if (iequals(canonical, requested) || iequals(enName, requested) || iequals(zhName, requested)) {
            return canonical;
        }
    }
    return {};
}

const InstalledFontInfo* findInstalled(const std::vector<InstalledFontInfo>& catalog, std::wstring_view name) {
    if (name.empty()) return nullptr;
    for (const auto& info : catalog) {
        if (iequals(info.familyName, name) ||
            iequals(info.displayZh, name) ||
            iequals(info.displayEn, name)) {
            return &info;
        }
    }
    return nullptr;
}

std::wstring pickFirstInstalled(
    const std::vector<InstalledFontInfo>& catalog,
    std::initializer_list<const wchar_t*> candidates) {
    for (const wchar_t* c : candidates) {
        if (const auto* info = findInstalled(catalog, c)) {
            return info->familyName;
        }
    }
    return {};
}

int rankInList(std::wstring_view name, std::initializer_list<const wchar_t*> preferred) {
    int idx = 0;
    for (const wchar_t* p : preferred) {
        if (iequals(name, p)) return idx;
        ++idx;
    }
    return 10000;
}

bool isAmbiguousCjkPunct(uint32_t cp) {
    return cp == 0x2018 || cp == 0x2019 || // ‘ ’
           cp == 0x201C || cp == 0x201D || // “ ”
           cp == 0x2014 || cp == 0x2026 || // — …
           cp == 0x00B7;                   // ·
}

uint32_t decodeUtf16(std::wstring_view text, size_t idx, size_t& step) {
    const uint16_t w0 = static_cast<uint16_t>(text[idx]);
    if (w0 >= 0xD800 && w0 <= 0xDBFF && idx + 1 < text.size()) {
        const uint16_t w1 = static_cast<uint16_t>(text[idx + 1]);
        if (w1 >= 0xDC00 && w1 <= 0xDFFF) {
            step = 2;
            return 0x10000u + ((static_cast<uint32_t>(w0 - 0xD800) << 10) | static_cast<uint32_t>(w1 - 0xDC00));
        }
    }
    step = 1;
    return w0;
}

std::vector<InstalledFontInfo> g_fontCache;
bool g_fontCacheReady = false;
std::wstring g_cachedSysDefaultFont;
bool g_sysDefaultFontCached = false;

std::mutex g_prewarmMutex;
std::vector<InstalledFontInfo> g_prewarmedCatalog;
uint64_t g_catalogGen = 1;
uint64_t g_prewarmGen = 0;
bool g_prewarmReady = false;
std::atomic<bool> g_prewarmRunning{false};
std::atomic<bool> g_prewarmCancel{false};
std::thread g_prewarmThread;

std::mutex g_fallbackMutex;
IDWriteFactory* g_fallbackFactory = nullptr;
IDWriteFontFallback* g_fallbackObj = nullptr;
std::wstring g_fallbackCjk;

void clearFallbackCacheLocked() {
    if (g_fallbackObj) {
        g_fallbackObj->Release();
        g_fallbackObj = nullptr;
    }
    if (g_fallbackFactory) {
        g_fallbackFactory->Release();
        g_fallbackFactory = nullptr;
    }
    g_fallbackCjk.clear();
}

const std::wstring& cachedSystemDefaultFontFamily() {
    if (!g_sysDefaultFontCached) {
        g_cachedSysDefaultFont = readSystemDefaultFontFamily();
        g_sysDefaultFontCached = true;
    }
    return g_cachedSysDefaultFont;
}

std::vector<InstalledFontInfo> enumerateSystemFontsInternal(const std::atomic<bool>* cancelFlag) {
    std::vector<InstalledFontInfo> result;
    LocalComPtr<IDWriteFactory> factory;
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(factory.put()))) || !factory) {
        return result;
    }

    LocalComPtr<IDWriteFontCollection> collection;
    if (FAILED(factory->GetSystemFontCollection(collection.put(), FALSE)) || !collection) {
        return result;
    }

    const UINT32 familyCount = collection->GetFontFamilyCount();
    result.reserve(familyCount);

    for (UINT32 i = 0; i < familyCount; ++i) {
        if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
            result.clear();
            return result;
        }
        LocalComPtr<IDWriteFontFamily> family;
        if (FAILED(collection->GetFontFamily(i, family.put())) || !family) continue;

        std::wstring enName;
        std::wstring zhName;
        std::wstring canonical = extractCanonicalFamilyName(family.get(), &enName, &zhName);
        if (canonical.empty()) continue;

        LocalComPtr<IDWriteFont> font;
        if (FAILED(family->GetFirstMatchingFont(
                DWRITE_FONT_WEIGHT_REGULAR,
                DWRITE_FONT_STRETCH_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,
                font.put())) || !font) {
            if (family->GetFontCount() == 0 || FAILED(family->GetFont(0, font.put())) || !font) {
                continue;
            }
        }

        InstalledFontInfo info{};
        info.familyName = std::move(canonical);
        info.displayEn = std::move(enName);
        info.displayZh = std::move(zhName);
        info.isSymbolOnly = (font->IsSymbolFont() != FALSE) || isKnownExcludedSymbolFamily(info.familyName);

        if (info.isSymbolOnly) {
            result.push_back(std::move(info));
            continue;
        }

        info.supportsLatin = hasChar(font.get(), 'A') && hasChar(font.get(), 'g') && hasChar(font.get(), '0');
        info.supportsCjk = hasChar(font.get(), 0x4E2D) && hasChar(font.get(), 0x6587) && hasChar(font.get(), 0x6C38); // 中文永

        result.push_back(std::move(info));
    }

    std::sort(result.begin(), result.end(), [](const InstalledFontInfo& a, const InstalledFontInfo& b) {
        return iless(a.familyName, b.familyName);
    });
    return result;
}

} // namespace

const std::array<FontPresetInfo, kFontPresetCount>& fontPresetInfos() {
    static const std::array<FontPresetInfo, kFontPresetCount> kPresets = {{
        {L"\u7CFB\u7EDF\u9ED8\u8BA4", L"System Default",
         L"\u8DDF\u968F\u7CFB\u7EDF\u5B57\u4F53", L"Follows Windows default"},
        {L"\u73B0\u4EE3\u65E0\u886C\u7EBF", L"Modern Sans",
         L"\u6E05\u6670\u5E72\u7EC3\u5C4F\u663E", L"Crisp geometric sans"},
        {L"\u5B66\u672F\u886C\u7EBF", L"Academic Serif",
         L"\u8BBA\u6587\u4E0E\u957F\u6587\u9605\u8BFB", L"Classic editorial serif"},
        {L"\u4EBA\u6587\u4E66\u5377", L"Literary",
         L"\u6E29\u6DA6\u6977\u4E66\u98CE\u683C", L"Warm calligraphy tone"},
    }};
    return kPresets;
}

const wchar_t* fontCategoryLabel(FontCategory category, bool englishUi) {
    switch (category) {
    case FontCategory::Chinese: return englishUi ? L"Chinese" : L"\u4E2D\u6587";
    case FontCategory::English: return englishUi ? L"English" : L"\u82F1\u6587";
    }
    return englishUi ? L"Chinese" : L"\u4E2D\u6587";
}

std::vector<InstalledFontInfo> enumerateSystemFonts() {
    return enumerateSystemFontsInternal(nullptr);
}

const std::vector<InstalledFontInfo>& cachedSystemFonts() {
    if (!g_fontCacheReady) {
        bool adopted = false;
        {
            std::lock_guard<std::mutex> lock(g_prewarmMutex);
            if (g_prewarmReady && g_prewarmGen == g_catalogGen) {
                g_fontCache = std::move(g_prewarmedCatalog);
                g_prewarmedCatalog.clear();
                g_prewarmReady = false;
                g_fontCacheReady = true;
                adopted = true;
            }
        }
        if (!adopted) {
            g_fontCache = enumerateSystemFontsInternal(nullptr);
            g_fontCacheReady = true;
        }
    }
    return g_fontCache;
}

bool isSystemFontCatalogLoaded() {
    if (g_fontCacheReady) return true;
    std::lock_guard<std::mutex> lock(g_prewarmMutex);
    return g_prewarmReady && g_prewarmGen == g_catalogGen;
}

void releaseSystemFontCache() {
    g_fontCache.clear();
    g_fontCache.shrink_to_fit();
    g_fontCacheReady = false;
    std::lock_guard<std::mutex> lock(g_prewarmMutex);
    g_prewarmedCatalog.clear();
    g_prewarmedCatalog.shrink_to_fit();
    g_prewarmReady = false;
}

void invalidateSystemFontCache() {
    {
        std::lock_guard<std::mutex> fallbackLock(g_fallbackMutex);
        clearFallbackCacheLocked();
    }
    g_fontCache.clear();
    g_fontCacheReady = false;
    g_cachedSysDefaultFont.clear();
    g_sysDefaultFontCached = false;
    std::lock_guard<std::mutex> lock(g_prewarmMutex);
    ++g_catalogGen;
    g_prewarmedCatalog.clear();
    g_prewarmReady = false;
}

void prewarmSystemFontsAsync() {
    if (g_fontCacheReady || g_prewarmRunning.load(std::memory_order_acquire)) return;
    uint64_t targetGen = 0;
    {
        std::lock_guard<std::mutex> lock(g_prewarmMutex);
        if (g_prewarmReady && g_prewarmGen == g_catalogGen) return;
        targetGen = g_catalogGen;
    }
    if (g_prewarmThread.joinable()) {
        g_prewarmThread.join();
    }
    g_prewarmCancel.store(false, std::memory_order_release);
    g_prewarmRunning.store(true, std::memory_order_release);
    try {
        g_prewarmThread = std::thread([targetGen]() {
            if (!SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN)) {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            }
            auto scanned = enumerateSystemFontsInternal(&g_prewarmCancel);
            if (!g_prewarmCancel.load(std::memory_order_acquire) && !scanned.empty()) {
                std::lock_guard<std::mutex> lock(g_prewarmMutex);
                if (targetGen == g_catalogGen) {
                    g_prewarmedCatalog = std::move(scanned);
                    g_prewarmGen = targetGen;
                    g_prewarmReady = true;
                }
            }
            g_prewarmRunning.store(false, std::memory_order_release);
        });
    } catch (...) {
        g_prewarmRunning.store(false, std::memory_order_release);
    }
}

void shutdownSystemFontPrewarm() {
    g_prewarmCancel.store(true, std::memory_order_release);
    if (g_prewarmThread.joinable()) {
        g_prewarmThread.join();
    }
    g_prewarmRunning.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> fallbackLock(g_fallbackMutex);
    clearFallbackCacheLocked();
}

std::vector<const InstalledFontInfo*> fontsForCategory(
    const std::vector<InstalledFontInfo>& catalog, FontCategory category) {
    std::vector<const InstalledFontInfo*> out;
    out.reserve(catalog.size());

    for (const auto& info : catalog) {
        if (info.isSymbolOnly) continue;
        switch (category) {
        case FontCategory::Chinese:
            if (info.supportsCjk) out.push_back(&info);
            break;
        case FontCategory::English:
            if (info.supportsLatin && !iequals(info.familyName, L"Segoe UI Symbol")) {
                out.push_back(&info);
            }
            break;
        }
    }

    switch (category) {
    case FontCategory::Chinese: {
        static constexpr std::initializer_list<const wchar_t*> kZhPref = {
            L"Microsoft YaHei UI", L"Microsoft YaHei",
            L"Noto Sans SC", L"Source Han Sans SC", L"Source Han Sans CN",
            L"Noto Serif SC", L"Source Han Serif SC", L"Source Han Serif CN",
            L"LXGW WenKai", L"LXGW WenKai Screen", L"HarmonyOS Sans SC", L"MiSans", L"PingFang SC",
            L"Sarasa UI SC", L"Sarasa Gothic SC",
            L"SimSun", L"NSimSun", L"STSong", L"KaiTi", L"STKaiti", L"FangSong", L"STFangsong", L"SimHei",
        };
        std::sort(out.begin(), out.end(), [](const InstalledFontInfo* a, const InstalledFontInfo* b) {
            const int ra = rankInList(a->familyName, kZhPref);
            const int rb = rankInList(b->familyName, kZhPref);
            if (ra != rb) return ra < rb;
            return iless(a->familyName, b->familyName);
        });
        break;
    }
    case FontCategory::English: {
        static constexpr std::initializer_list<const wchar_t*> kEnPref = {
            L"Inter", L"Segoe UI Variable Text", L"Segoe UI", L"Roboto", L"SF Pro Text",
            L"Georgia", L"Times New Roman", L"Cambria", L"Palatino Linotype", L"Garamond",
            L"Calibri", L"Arial", L"Verdana", L"Trebuchet MS", L"Tahoma", L"Bahnschrift",
        };
        std::sort(out.begin(), out.end(), [](const InstalledFontInfo* a, const InstalledFontInfo* b) {
            const int ra = rankInList(a->familyName, kEnPref);
            const int rb = rankInList(b->familyName, kEnPref);
            if (ra != rb) return ra < rb;
            if (a->supportsCjk != b->supportsCjk) return !a->supportsCjk;
            return iless(a->familyName, b->familyName);
        });
        break;
    }
    }

    return out;
}

std::wstring fontDisplayName(
    const std::vector<InstalledFontInfo>& catalog,
    std::wstring_view familyName,
    bool englishUi) {
    if (familyName.empty()) {
        return englishUi ? L"System Default" : L"\u8DDF\u968F\u7CFB\u7EDF";
    }
    if (const auto* info = findInstalled(catalog, familyName)) {
        return englishUi ? info->displayEn : info->displayZh;
    }
    return std::wstring(familyName);
}

FontConfig buildFontPresetConfig(size_t presetIndex, const std::vector<InstalledFontInfo>& catalog) {
    FontConfig cfg{};
    switch (presetIndex) {
    case 0:
        return cfg;
    case 1:
        cfg.zh = pickFirstInstalled(catalog, {
            L"Noto Sans SC", L"Source Han Sans SC", L"HarmonyOS Sans SC", L"MiSans",
            L"PingFang SC", L"Microsoft YaHei UI", L"Microsoft YaHei", L"SimHei"});
        cfg.en = pickFirstInstalled(catalog, {
            L"Inter", L"Segoe UI Variable Text", L"Segoe UI", L"Roboto", L"Calibri", L"Arial"});
        return cfg;
    case 2:
        cfg.zh = pickFirstInstalled(catalog, {
            L"Noto Serif SC", L"Source Han Serif SC", L"STSong", L"SimSun", L"FangSong"});
        cfg.en = pickFirstInstalled(catalog, {
            L"Georgia", L"Times New Roman", L"Cambria", L"Palatino Linotype"});
        return cfg;
    case 3:
        cfg.zh = pickFirstInstalled(catalog, {
            L"LXGW WenKai", L"LXGW WenKai Screen", L"STKaiti", L"KaiTi",
            L"FangSong", L"STFangsong", L"Noto Serif SC", L"Microsoft YaHei"});
        cfg.en = pickFirstInstalled(catalog, {
            L"Palatino Linotype", L"Georgia", L"Cambria", L"Segoe UI"});
        return cfg;
    default:
        return cfg;
    }
}

int matchFontPreset(const FontConfig& config, const std::vector<InstalledFontInfo>& catalog) {
    if (config.isAllDefault()) return 0;
    for (size_t i = 1; i < kFontPresetCount; ++i) {
        const FontConfig p = buildFontPresetConfig(i, catalog);
        if (iequals(config.zh, p.zh) && iequals(config.en, p.en)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

ResolvedFonts resolveFontConfig(const FontConfig& config, const std::vector<InstalledFontInfo>& catalog) {
    const std::wstring& sysDefault = cachedSystemDefaultFontFamily();
    auto resolveOne = [&](const std::wstring& requested, const std::wstring& fallback) -> std::wstring {
        if (requested.empty()) return fallback;
        if (const auto* info = findInstalled(catalog, requested)) {
            return info->familyName;
        }
        return fallback;
    };

    ResolvedFonts out{};
    out.zh = resolveOne(config.zh, sysDefault);
    out.en = resolveOne(config.en, sysDefault);
    return out;
}

ResolvedFonts resolveFontConfig(const FontConfig& config) {
    const std::wstring& sysDefault = cachedSystemDefaultFontFamily();
    if (config.isAllDefault()) {
        return ResolvedFonts{sysDefault, sysDefault};
    }
    if (g_fontCacheReady) {
        return resolveFontConfig(config, g_fontCache);
    }

    LocalComPtr<IDWriteFactory> factory;
    LocalComPtr<IDWriteFontCollection> collection;
    if (SUCCEEDED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(factory.put()))) && factory) {
        factory->GetSystemFontCollection(collection.put(), FALSE);
    }

    auto resolveDirect = [&](const std::wstring& requested, const std::wstring& fallback) -> std::wstring {
        if (requested.empty() || !collection) return fallback;
        std::wstring matched = resolveFamilyDirect(collection.get(), requested);
        return matched.empty() ? fallback : matched;
    };

    ResolvedFonts out{};
    out.zh = resolveDirect(config.zh, sysDefault);
    out.en = resolveDirect(config.en, sysDefault);
    return out;
}

bool isCjkCodePoint(uint32_t cp) {
    return (cp >= 0x2E80u && cp <= 0x2FFFu) ||
           (cp >= 0x3000u && cp <= 0x303Fu) ||
           (cp >= 0x3040u && cp <= 0x33FFu) ||
           (cp >= 0x3400u && cp <= 0x4DBFu) ||
           (cp >= 0x4E00u && cp <= 0x9FFFu) ||
           (cp >= 0xF900u && cp <= 0xFAFFu) ||
           (cp >= 0xFE10u && cp <= 0xFE1Fu) ||
           (cp >= 0xFE30u && cp <= 0xFE4Fu) ||
           (cp >= 0xFF00u && cp <= 0xFF60u) ||
           (cp >= 0xFFE0u && cp <= 0xFFE6u) ||
           (cp >= 0x20000u && cp <= 0x3FFFFu);
}

std::vector<ScriptFontRun> splitScriptFontRuns(std::wstring_view text) {
    std::vector<ScriptFontRun> runs;
    if (text.empty()) return runs;

    const size_t n = text.size();
    bool lastStrongCjk = false;
    bool hasLastStrong = false;

    auto peekNextStrongCjk = [&](size_t fromIdx) -> bool {
        size_t j = fromIdx;
        while (j < n) {
            size_t step = 1;
            const uint32_t cp = decodeUtf16(text, j, step);
            j += step;
            if (cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n' || isAmbiguousCjkPunct(cp)) {
                continue;
            }
            return isCjkCodePoint(cp);
        }
        return false;
    };

    size_t i = 0;
    while (i < n) {
        size_t step = 1;
        const uint32_t cp = decodeUtf16(text, i, step);
        bool cjk = false;
        if (isCjkCodePoint(cp)) {
            cjk = true;
            lastStrongCjk = true;
            hasLastStrong = true;
        } else if (isAmbiguousCjkPunct(cp)) {
            cjk = hasLastStrong ? lastStrongCjk : peekNextStrongCjk(i + step);
        } else {
            cjk = false;
            if (cp != ' ' && cp != '\t' && cp != '\r' && cp != '\n') {
                lastStrongCjk = false;
                hasLastStrong = true;
            }
        }

        if (!runs.empty() && runs.back().isCjk == cjk) {
            runs.back().length += static_cast<uint32_t>(step);
        } else {
            runs.push_back({static_cast<uint32_t>(i), static_cast<uint32_t>(step), cjk});
        }
        i += step;
    }

    return runs;
}

void applyMixedScriptFonts(
    IDWriteTextLayout* layout,
    std::wstring_view text,
    uint32_t rangeStart,
    std::wstring_view primaryFamily,
    std::wstring_view cjkFamily) {
    if (!layout || text.empty() || cjkFamily.empty() || iequals(primaryFamily, cjkFamily)) return;

    const std::wstring cjkNull(cjkFamily);
    const auto runs = splitScriptFontRuns(text);
    for (const auto& run : runs) {
        if (!run.isCjk || run.length == 0) continue;
        const DWRITE_TEXT_RANGE range{rangeStart + run.start, run.length};
        layout->SetFontFamilyName(cjkNull.c_str(), range);
    }
}

void applyFontFallback(
    IDWriteFactory* dwriteFactory,
    IDWriteTextFormat* format,
    std::wstring_view cjkFamily) {
    if (!dwriteFactory || !format || cjkFamily.empty()) return;

    LocalComPtr<IDWriteFactory2> factory2;
    if (FAILED(dwriteFactory->QueryInterface(__uuidof(IDWriteFactory2), reinterpret_cast<void**>(factory2.put()))) ||
        !factory2) {
        return;
    }
    LocalComPtr<IDWriteTextFormat1> format1;
    if (FAILED(format->QueryInterface(__uuidof(IDWriteTextFormat1), reinterpret_cast<void**>(format1.put()))) ||
        !format1) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g_fallbackMutex);
        if (g_fallbackObj && g_fallbackFactory == dwriteFactory &&
            std::wstring_view(g_fallbackCjk) == cjkFamily) {
            format1->SetFontFallback(g_fallbackObj);
            return;
        }
    }

    LocalComPtr<IDWriteFontFallbackBuilder> builder;
    if (FAILED(factory2->CreateFontFallbackBuilder(builder.put())) || !builder) {
        return;
    }

    static constexpr DWRITE_UNICODE_RANGE kCjkRanges[] = {
        {0x2E80, 0x33FF},
        {0x3400, 0x4DBF},
        {0x4E00, 0x9FFF},
        {0xF900, 0xFAFF},
        {0xFE10, 0xFE4F},
        {0xFF00, 0xFFEF},
        {0x20000, 0x3FFFF},
    };
    const std::wstring cjkNull(cjkFamily);
    const WCHAR* families[1] = {cjkNull.c_str()};
    builder->AddMapping(
        kCjkRanges,
        static_cast<UINT32>(std::size(kCjkRanges)),
        families,
        1,
        nullptr,
        L"zh-CN",
        nullptr,
        1.0f);

    LocalComPtr<IDWriteFontFallback> sysFallback;
    if (SUCCEEDED(factory2->GetSystemFontFallback(sysFallback.put())) && sysFallback) {
        builder->AddMappings(sysFallback.get());
    }

    LocalComPtr<IDWriteFontFallback> customFallback;
    if (SUCCEEDED(builder->CreateFontFallback(customFallback.put())) && customFallback) {
        format1->SetFontFallback(customFallback.get());
        std::lock_guard<std::mutex> lock(g_fallbackMutex);
        clearFallbackCacheLocked();
        g_fallbackFactory = dwriteFactory;
        g_fallbackFactory->AddRef();
        g_fallbackObj = customFallback.get();
        g_fallbackObj->AddRef();
        g_fallbackCjk.assign(cjkFamily.data(), cjkFamily.size());
    }
}

} // namespace dw
