// ============================================================================
// core.cpp - Core application logic.
// ============================================================================
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#endif
#include "core.h"
#include "install_locale.h"
#include <shobjidl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <string_view>
#include <algorithm>

// Stable FOF_* ABI flags: 0x40=undo/recycle, 0x10=no confirmation, 0x04=silent, 0x400=no error UI.
// Provide standard values when newer NTDDI_VERSION settings hide them in MinGW headers.
#ifndef FOF_ALLOWUNDO
#define FOF_ALLOWUNDO 0x0040
#endif
#ifndef FOF_NOCONFIRMATION
#define FOF_NOCONFIRMATION 0x0010
#endif
#ifndef FOF_SILENT
#define FOF_SILENT 0x0004
#endif
#ifndef FOF_NOERRORUI
#define FOF_NOERRORUI 0x0400
#endif

static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kAppName = L"Dynamic Wallpapers";
static const wchar_t* kLegacyName = L"TimeWall";              // Legacy internal name for settings, startup, and uninstall entries.
static const wchar_t* kIniSection = L"Dynamic Wallpapers";    // Current config.ini section.
static const wchar_t* kLegacyIniSection = L"TimeWall";        // Migrate this legacy section when reading settings.

// ---------------------------------------------------------------------------
// Path helpers.
// ---------------------------------------------------------------------------
std::wstring JoinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    std::wstring r = a;
    if (r.back() != L'\\' && r.back() != L'/') r += L'\\';
    if (!b.empty() && (b.front() == L'\\' || b.front() == L'/')) return r + b.substr(1);
    return r + b;
}

bool FileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring ExePath() {
    wchar_t buf[MAX_PATH * 2] = {0};
    GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    return buf;
}

std::wstring ExeDir() {
    std::wstring p = ExePath();
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"" : p.substr(0, s);
}

// Name migration (2026-09-29): TimeWall stored settings in %APPDATA%\TimeWall.
// Move the directory to %APPDATA%\Dynamic Wallpapers to preserve settings and user themes.
// Only migrate if the new directory is absent; fall back to copying config.ini if moving fails.
// ThemeDirs() continues scanning the legacy path as a fallback.
static void MigrateLegacyAppData(const std::wstring& appdata, const std::wstring& newDir) {
    static bool done = false;
    if (done) return;
    done = true;
    if (GetFileAttributesW(newDir.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    std::wstring oldDir = JoinPath(appdata, kLegacyName);
    if (GetFileAttributesW(oldDir.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    if (!MoveFileExW(oldDir.c_str(), newDir.c_str(), MOVEFILE_COPY_ALLOWED)) {
        CreateDirectoryW(newDir.c_str(), nullptr);
        CopyFileW(JoinPath(oldDir, L"config.ini").c_str(),
                  JoinPath(newDir, L"config.ini").c_str(), FALSE);
    }
}

static std::wstring RoamingAppDataRoot() {
    wchar_t buf[MAX_PATH * 2] = {0};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH * 2);
    if (n > 0 && n < MAX_PATH * 2) return std::wstring(buf, n);
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, buf)) && buf[0])
        return buf;
    return {};
}

static void EnsureDir(const std::wstring& dir);

static std::wstring NormalizeDirPath(std::wstring p) {
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    if (p.empty()) return {};
    wchar_t full[MAX_PATH * 4] = {};
    DWORD n = GetFullPathNameW(p.c_str(), MAX_PATH * 4, full, nullptr);
    if (n > 0 && n < MAX_PATH * 4) {
        std::wstring out(full, n);
        while (out.size() > 3 && (out.back() == L'\\' || out.back() == L'/')) out.pop_back();
        return out;
    }
    return p;
}

std::wstring ResolvePortableDataDirForExeDir(const std::wstring& exeDir) {
    wchar_t envBuf[MAX_PATH * 2] = {};
    const DWORD envLen = GetEnvironmentVariableW(L"DW_PORTABLE_DIR", envBuf, MAX_PATH * 2);
    if (envLen > 0 && envLen < MAX_PATH * 2) {
        std::wstring envPath(envBuf, envLen);
        while (!envPath.empty() && (envPath.front() == L' ' || envPath.front() == L'\t' || envPath.front() == L'"'))
            envPath.erase(envPath.begin());
        while (!envPath.empty() && (envPath.back() == L' ' || envPath.back() == L'\t' || envPath.back() == L'"'))
            envPath.pop_back();
        if (!envPath.empty()) return NormalizeDirPath(envPath);
    }

    if (exeDir.empty()) return {};
    const std::wstring marker = JoinPath(exeDir, L"portable.mode");
    if (!FileExists(marker)) return {};

    HANDLE h = CreateFileW(marker.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return NormalizeDirPath(exeDir);

    char raw[1024] = {};
    DWORD rd = 0;
    ReadFile(h, raw, sizeof(raw) - 1, &rd, nullptr);
    CloseHandle(h);

    const char* p = raw;
    size_t len = rd;
    if (len >= 3 && static_cast<unsigned char>(p[0]) == 0xEF &&
        static_cast<unsigned char>(p[1]) == 0xBB && static_cast<unsigned char>(p[2]) == 0xBF) {
        p += 3;
        len -= 3;
    }
    while (len > 0 && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) { ++p; --len; }
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t' || p[len - 1] == '\r' || p[len - 1] == '\n')) --len;
    if (len == 0) return NormalizeDirPath(exeDir);

    int wlen = MultiByteToWideChar(CP_UTF8, 0, p, static_cast<int>(len), nullptr, 0);
    if (wlen <= 0) return NormalizeDirPath(exeDir);
    std::wstring rel(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, p, static_cast<int>(len), rel.data(), wlen);

    const bool isAbs = (rel.size() >= 2 && rel[1] == L':') ||
                       (rel.size() >= 2 && rel[0] == L'\\' && rel[1] == L'\\');
    return NormalizeDirPath(isAbs ? rel : JoinPath(exeDir, rel));
}

std::wstring PortableDataDir() {
    return ResolvePortableDataDirForExeDir(ExeDir());
}

bool IsPortableMode() {
    return !PortableDataDir().empty();
}

std::wstring AppDataDir() {
    const std::wstring portable = PortableDataDir();
    if (!portable.empty()) {
        EnsureDir(portable);
        return portable;
    }
    static const std::wstring dir = [] {
        const std::wstring root = RoamingAppDataRoot();
        if (root.empty()) return std::wstring();
        std::wstring d = JoinPath(root, kAppName);
        MigrateLegacyAppData(root, d);
        CreateDirectoryW(d.c_str(), nullptr);
        return d;
    }();
    return dir;
}

std::wstring ConfigPath() {
    const std::wstring ad = AppDataDir();
    return ad.empty() ? std::wstring() : JoinPath(ad, L"config.ini");
}

DeploymentPathAdvice EvaluateDeploymentPath(const std::wstring& dir) {
    DeploymentPathAdvice adv;
    wchar_t sysDrive[16] = {};
    DWORD n = GetEnvironmentVariableW(L"SystemDrive", sysDrive, 16);
    if (n >= 2 && sysDrive[1] == L':') {
        adv.systemDrive.assign(sysDrive, 2);
    } else {
        adv.systemDrive = L"C:";
    }

    for (wchar_t ch : dir) {
        if (static_cast<unsigned int>(ch) >= 128u) {
            adv.pureAscii = false;
            break;
        }
    }
    if (dir.size() >= 2 && dir[1] == L':') {
        adv.onSystemDrive = (std::towupper(dir[0]) == std::towupper(adv.systemDrive[0]));
    } else if (!dir.empty()) {
        adv.onSystemDrive = false;
    }
    adv.recommended = adv.onSystemDrive && adv.pureAscii;
    return adv;
}

// Theme search order:
// - Portable mode: themes beside executable and <PortableDataDir>\themes only (zero AppData access).
// - Installed mode: themes beside executable, legacy TimeWall\themes fallback, and %APPDATA%\Dynamic Wallpapers\themes.
std::vector<std::wstring> ThemeDirs() {
    std::vector<std::wstring> dirs;
    const std::wstring portable = PortableDataDir();
    if (!portable.empty()) {
        std::wstring pThemes = JoinPath(portable, L"themes");
        dirs.push_back(pThemes);
        std::wstring exeThemes = JoinPath(ExeDir(), L"themes");
        if (_wcsicmp(exeThemes.c_str(), pThemes.c_str()) != 0) {
            dirs.push_back(exeThemes);
        }
        return dirs;
    }
    dirs.push_back(JoinPath(ExeDir(), L"themes"));
    std::wstring user = JoinPath(AppDataDir(), L"themes");
    const std::wstring root = RoamingAppDataRoot();
    if (!root.empty()) {
        std::wstring legacy = JoinPath(JoinPath(root, kLegacyName), L"themes");
        if (std::find(dirs.begin(), dirs.end(), legacy) == dirs.end()) dirs.push_back(legacy);
    }
    if (std::find(dirs.begin(), dirs.end(), user) == dirs.end()) dirs.push_back(user);
    return dirs;
}

// ---------------------------------------------------------------------------
// Fast single-ReadFile INI engine (supports UTF-16 LE/BE BOM, UTF-8, ANSI).
// ---------------------------------------------------------------------------
static void EnsureDir(const std::wstring& dir);
static bool DirExists(const std::wstring& p);

static std::wstring TrimIniWhitespace(std::wstring_view sv) {
    size_t start = 0;
    while (start < sv.size() && (sv[start] == L' ' || sv[start] == L'\t')) ++start;
    size_t end = sv.size();
    while (end > start && (sv[end - 1] == L' ' || sv[end - 1] == L'\t')) --end;
    return std::wstring(sv.substr(start, end - start));
}

static std::wstring StripIniQuotes(std::wstring val) {
    if (val.size() >= 2 &&
        ((val.front() == L'"' && val.back() == L'"') ||
         (val.front() == L'\'' && val.back() == L'\''))) {
        val = val.substr(1, val.size() - 2);
    }
    return val;
}

static std::wstring SanitizeIniValue(std::wstring val) {
    val.erase(std::remove_if(val.begin(), val.end(), [](wchar_t ch) {
        return ch == L'\r' || ch == L'\n';
    }), val.end());
    return val;
}

static std::wstring DecodeIniBytes(const unsigned char* data, size_t size) {
    if (!data || size == 0) return {};

    // 1. UTF-16 LE BOM (0xFF 0xFE)
    if (size >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        const size_t count = (size - 2) / sizeof(wchar_t);
        std::wstring out(count, L'\0');
        if (count > 0) std::memcpy(out.data(), data + 2, count * sizeof(wchar_t));
        return out;
    }

    // 2. UTF-16 BE BOM (0xFE 0xFF)
    if (size >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
        const size_t count = (size - 2) / 2;
        std::wstring out(count, L'\0');
        for (size_t i = 0; i < count; ++i) {
            out[i] = static_cast<wchar_t>((static_cast<unsigned int>(data[2 + i * 2]) << 8) |
                                          static_cast<unsigned int>(data[2 + i * 2 + 1]));
        }
        return out;
    }

    const char* textPtr = reinterpret_cast<const char*>(data);
    size_t textBytes = size;
    bool hasUtf8Bom = false;
    if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        hasUtf8Bom = true;
        textPtr += 3;
        textBytes -= 3;
    }
    if (textBytes == 0) return {};

    const int byteCount = static_cast<int>(textBytes);
    if (hasUtf8Bom) {
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, textPtr, byteCount, nullptr, 0);
        if (wlen > 0) {
            std::wstring out(static_cast<size_t>(wlen), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, textPtr, byteCount, out.data(), wlen);
            return out;
        }
    } else {
        // Prefer strict UTF-8 without BOM; fall back to system ANSI code page if invalid UTF-8.
        int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, textPtr, byteCount, nullptr, 0);
        UINT cp = CP_UTF8;
        DWORD flags = MB_ERR_INVALID_CHARS;
        if (wlen <= 0) {
            cp = CP_ACP;
            flags = 0;
            wlen = MultiByteToWideChar(CP_ACP, 0, textPtr, byteCount, nullptr, 0);
        }
        if (wlen > 0) {
            std::wstring out(static_cast<size_t>(wlen), L'\0');
            MultiByteToWideChar(cp, flags, textPtr, byteCount, out.data(), wlen);
            return out;
        }
    }
    return {};
}

using IniKeyValueList = std::vector<std::pair<std::wstring, std::wstring>>;

static void SetIniPair(IniKeyValueList& list, const std::wstring& key, const std::wstring& val) {
    for (auto& kv : list) {
        if (_wcsicmp(kv.first.c_str(), key.c_str()) == 0) {
            kv.second = val;
            return;
        }
    }
    list.emplace_back(key, val);
}

static const std::wstring* FindIniValue(const IniKeyValueList& list, const wchar_t* key) {
    for (const auto& kv : list) {
        if (_wcsicmp(kv.first.c_str(), key) == 0) return &kv.second;
    }
    return nullptr;
}

static void ParseIniSections(const std::wstring& text, IniKeyValueList& primary, IniKeyValueList& legacy) {
    enum class Sec { None, Primary, Legacy, Other };
    Sec current = Sec::None;

    size_t pos = 0;
    const size_t n = text.size();
    while (pos < n) {
        size_t eol = pos;
        while (eol < n && text[eol] != L'\r' && text[eol] != L'\n') ++eol;

        std::wstring_view rawLine(text.data() + pos, eol - pos);
        if (!rawLine.empty() && rawLine.front() == 0xFEFF) rawLine.remove_prefix(1);

        std::wstring line = TrimIniWhitespace(rawLine);
        if (!line.empty() && line.front() != L';' && line.front() != L'#') {
            if (line.front() == L'[') {
                const size_t close = line.find(L']');
                if (close != std::wstring::npos) {
                    const std::wstring sec = TrimIniWhitespace(std::wstring_view(line.data() + 1, close - 1));
                    if (_wcsicmp(sec.c_str(), kIniSection) == 0) current = Sec::Primary;
                    else if (_wcsicmp(sec.c_str(), kLegacyIniSection) == 0) current = Sec::Legacy;
                    else current = Sec::Other;
                }
            } else if (current == Sec::Primary || current == Sec::Legacy) {
                const size_t eq = line.find(L'=');
                if (eq != std::wstring::npos) {
                    std::wstring key = TrimIniWhitespace(std::wstring_view(line.data(), eq));
                    if (!key.empty()) {
                        std::wstring val = StripIniQuotes(
                            TrimIniWhitespace(std::wstring_view(line.data() + eq + 1, line.size() - eq - 1)));
                        SetIniPair(current == Sec::Primary ? primary : legacy, key, val);
                    }
                }
            }
        }

        pos = eol;
        if (pos < n && text[pos] == L'\r') ++pos;
        if (pos < n && text[pos] == L'\n') ++pos;
    }
}

Config LoadConfigFromFile(const std::wstring& path) {
    Config c;
    if (!path.empty()) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER li{};
            constexpr LONGLONG kMaxIniBytes = 4LL * 1024 * 1024;
            if (GetFileSizeEx(h, &li) && li.QuadPart > 0 && li.QuadPart <= kMaxIniBytes) {
                const DWORD sz = static_cast<DWORD>(li.QuadPart);
                std::vector<unsigned char> bytes(sz);
                DWORD read = 0;
                if (ReadFile(h, bytes.data(), sz, &read, nullptr) && read > 0) {
                    const std::wstring text = DecodeIniBytes(bytes.data(), read);
                    IniKeyValueList primary, legacy;
                    ParseIniSections(text, primary, legacy);

                    auto getStr = [&](const wchar_t* key, const std::wstring& def) -> std::wstring {
                        if (const std::wstring* v = FindIniValue(primary, key); v && !v->empty())
                            return *v;
                        if (const std::wstring* v = FindIniValue(legacy, key); v && !v->empty())
                            return *v;
                        return def;
                    };
                    auto getInt = [&](const wchar_t* key, int def) -> int {
                        const std::wstring s = getStr(key, L"");
                        return s.empty() ? def : _wtoi(s.c_str());
                    };

                    c.theme            = getStr(L"Theme", L"");
                    c.noTheme          = getInt(L"NoTheme", 0) != 0;
                    c.dayStart         = getInt(L"DayStart", 6 * 60);
                    c.nightStart       = getInt(L"NightStart", 18 * 60);
                    c.autoSwitch       = getInt(L"AutoSwitch", 1) != 0;
                    c.switchMode       = getInt(L"SwitchMode", 0);
                    c.startOnBoot      = getInt(L"StartOnBoot", 0) != 0;
                    c.minimizeToTray   = getInt(L"MinimizeToTray", 1) != 0;
                    c.wallpaperStyle   = getInt(L"WallpaperStyle", 4);
                    c.appearance       = getInt(L"Appearance", 0);
                    c.backdropMode     = getInt(L"BackdropMode", 2);
                    c.language         = ParseAppLanguage(getStr(L"Language", L"system"));
                    c.chineseFont      = DecodeFontPreference(getStr(L"ChineseFont", L""));
                    c.englishFont      = DecodeFontPreference(getStr(L"EnglishFont", L""));
                    c.accentIndex      = getInt(L"AccentIndex", 0);
                    c.railPosition     = getInt(L"RailPosition", 2);
                    c.cachedThemeName  = getStr(L"CachedThemeName", L"");
                    c.cachedDayImage   = getStr(L"CachedDayImage", L"");
                    c.cachedNightImage = getStr(L"CachedNightImage", L"");
                    c.bootTrace        = getInt(L"BootTrace", 0) != 0;
                    c.zeroResident     = getInt(L"ZeroResident", 0) != 0;
                }
            }
            CloseHandle(h);
        }
    }

    auto clamp = [](int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); };
    c.dayStart = clamp(c.dayStart, 0, 1439);
    c.nightStart = clamp(c.nightStart, 0, 1439);
    if (c.dayStart == c.nightStart) c.nightStart = (c.dayStart + 720) % 1440;
    if (c.switchMode < 0 || c.switchMode > 1) c.switchMode = 0;
    if (c.wallpaperStyle < 0 || c.wallpaperStyle > 5) c.wallpaperStyle = 4;
    if (c.appearance < 0 || c.appearance > 2) c.appearance = 0;
    if (c.backdropMode < 0 || c.backdropMode > 2) c.backdropMode = 2;
    if (c.accentIndex < 0 || c.accentIndex > 6) c.accentIndex = 0;
    if (c.railPosition < 0 || c.railPosition > 2) c.railPosition = 2;
    return c;
}

Config LoadConfig() {
    return LoadConfigFromFile(ConfigPath());
}

static bool WriteAllBytes(HANDLE h, const void* data, DWORD totalBytes) {
    const auto* ptr = static_cast<const unsigned char*>(data);
    DWORD writtenTotal = 0;
    while (writtenTotal < totalBytes) {
        DWORD chunk = 0;
        if (!WriteFile(h, ptr + writtenTotal, totalBytes - writtenTotal, &chunk, nullptr) || chunk == 0)
            return false;
        writtenTotal += chunk;
    }
    return true;
}

bool SaveConfigToFile(const Config& c, const std::wstring& path) {
    if (path.empty()) return false;
    const size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos && slash > 0) {
        EnsureDir(path.substr(0, slash));
    }

    std::wstring out;
    out.reserve(1024);
    auto appendStr = [&](const wchar_t* key, const std::wstring& val) {
        out += key;
        out += L'=';
        out += SanitizeIniValue(val);
        out += L"\r\n";
    };
    auto appendInt = [&](const wchar_t* key, int val) {
        wchar_t buf[32];
        swprintf(buf, 32, L"%d", val);
        out += key;
        out += L'=';
        out += buf;
        out += L"\r\n";
    };

    out += L'[';
    out += kIniSection;
    out += L"]\r\n";
    appendStr(L"Theme", c.theme);
    appendInt(L"NoTheme", c.noTheme ? 1 : 0);
    appendInt(L"DayStart", c.dayStart);
    appendInt(L"NightStart", c.nightStart);
    appendInt(L"AutoSwitch", c.autoSwitch ? 1 : 0);
    appendInt(L"SwitchMode", c.switchMode);
    appendInt(L"StartOnBoot", c.startOnBoot ? 1 : 0);
    appendInt(L"MinimizeToTray", c.minimizeToTray ? 1 : 0);
    appendInt(L"WallpaperStyle", c.wallpaperStyle);
    appendInt(L"Appearance", c.appearance);
    appendInt(L"BackdropMode", c.backdropMode);
    appendStr(L"Language", AppLanguageTag(c.language));
    appendStr(L"ChineseFont", EncodeFontPreference(c.chineseFont));
    appendStr(L"EnglishFont", EncodeFontPreference(c.englishFont));
    appendInt(L"AccentIndex", c.accentIndex);
    appendInt(L"RailPosition", c.railPosition);
    appendStr(L"CachedThemeName", c.cachedThemeName);
    appendStr(L"CachedDayImage", c.cachedDayImage);
    appendStr(L"CachedNightImage", c.cachedNightImage);
    appendInt(L"BootTrace", c.bootTrace ? 1 : 0);
    appendInt(L"ZeroResident", c.zeroResident ? 1 : 0);

    // Atomic write with UTF-16 LE BOM + FlushFileBuffers + MoveFileExW.
    const std::wstring tmpPath = path + L".tmp." + std::to_wstring(GetCurrentProcessId()) +
                                 L"." + std::to_wstring(GetTickCount64());
    HANDLE h = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    const unsigned char bom[2] = {0xFF, 0xFE};
    bool ok = WriteAllBytes(h, bom, sizeof(bom));
    if (ok && !out.empty()) {
        ok = WriteAllBytes(h, out.data(), static_cast<DWORD>(out.size() * sizeof(wchar_t)));
    }
    if (ok) ok = FlushFileBuffers(h) != FALSE;
    CloseHandle(h);

    if (!ok) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }

    for (int attempt = 0; attempt < 4; ++attempt) {
        if (MoveFileExW(tmpPath.c_str(), path.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        if (attempt < 3) Sleep(5);
    }

    DeleteFileW(tmpPath.c_str());
    return false;
}

void SaveConfig(const Config& c) {
    SaveConfigToFile(c, ConfigPath());
}

// ---------------------------------------------------------------------------
// Theme discovery.
// ---------------------------------------------------------------------------
static bool IsImageFile(const std::wstring& name) {
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = name.substr(dot);
    for (auto& c : ext) c = towlower(c);
    return ext == L".jpg" || ext == L".jpeg" || ext == L".png" || ext == L".bmp";
}

// Extract the trailing number (The Desert_5.jpg -> 5) for natural sorting and index matching.
static int TrailingNumber(const std::wstring& file) {
    size_t dot = file.find_last_of(L'.');
    std::wstring stem = dot == std::wstring::npos ? file : file.substr(0, dot);
    size_t p = stem.find_last_of(L'_');
    if (p == std::wstring::npos) return 0;
    return (int)wcstol(stem.substr(p + 1).c_str(), nullptr, 10);
}

static void ListImages(const std::wstring& folder, std::vector<std::wstring>& out) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(JoinPath(folder, L"*.*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring n = fd.cFileName;
        if (IsImageFile(n)) out.push_back(n);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const std::wstring& a, const std::wstring& b) {
        int na = TrailingNumber(a), nb = TrailingNumber(b);
        if (na != nb) return na < nb;
        return a < b;
    });
}

// Minimal theme.json parsing: only the fields needed by this app.
static bool JsonString(const std::wstring& js, const wchar_t* key, std::wstring& out) {
    std::wstring pat = std::wstring(L"\"") + key + L"\"";
    size_t p = js.find(pat);
    if (p == std::wstring::npos) return false;
    p = js.find(L':', p + pat.size());
    if (p == std::wstring::npos) return false;
    p = js.find(L'"', p);
    if (p == std::wstring::npos) return false;
    size_t q = js.find(L'"', p + 1);
    if (q == std::wstring::npos) return false;
    out = js.substr(p + 1, q - p - 1);
    return true;
}

static bool JsonIntArray(const std::wstring& js, const wchar_t* key, std::vector<int>& out) {
    std::wstring pat = std::wstring(L"\"") + key + L"\"";
    size_t p = js.find(pat);
    if (p == std::wstring::npos) return false;
    p = js.find(L'[', p);
    if (p == std::wstring::npos) return false;
    size_t q = js.find(L']', p);
    if (q == std::wstring::npos) return false;
    std::wstring body = js.substr(p + 1, q - p - 1);
    int cur = 0; bool has = false;
    for (wchar_t ch : body) {
        if (ch >= L'0' && ch <= L'9') { cur = cur * 10 + (ch - L'0'); has = true; }
        else { if (has) { out.push_back(cur); cur = 0; has = false; } }
    }
    if (has) out.push_back(cur);
    return !out.empty();
}

// Resolve an imageFilename pattern such as "The Desert_*.jpg" to an actual file.
static std::wstring ResolveImageName(const std::wstring& folder, const std::wstring& pattern,
                                     int index, const std::vector<std::wstring>& files) {
    if (!pattern.empty()) {
        std::wstring name = pattern;
        size_t star = name.find(L'*');
        if (star != std::wstring::npos) {
            name = name.substr(0, star) + std::to_wstring(index) + name.substr(star + 1);
            if (FileExists(JoinPath(folder, name))) return name;
        } else if (FileExists(JoinPath(folder, name))) {
            return name;
        }
        // If the pattern fails, fall back to a filename containing the number.
        for (auto& f : files)
            if (TrailingNumber(f) == index) return f;
    }
    for (auto& f : files)
        if (TrailingNumber(f) == index) return f;
    return L"";
}

static bool LoadTheme(const std::wstring& folder, const std::wstring& folderName, ThemeInfo& t) {
    std::vector<std::wstring> files;
    ListImages(folder, files);
    t.folder = folder;
    t.name = folderName;
    t.imageCount = (int)files.size();
    if (files.empty()) return false;

    std::wstring json;
    std::wstring jsonPath = JoinPath(folder, L"theme.json");
    if (FileExists(jsonPath)) {
        HANDLE h = CreateFileW(jsonPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD size = GetFileSize(h, nullptr);
            if (size > 0 && size < 1024 * 1024) {
                std::string buf(size, 0);
                DWORD read = 0;
                ReadFile(h, &buf[0], size, &read, nullptr);
                int wlen = MultiByteToWideChar(CP_UTF8, 0, buf.data(), (int)read, nullptr, 0);
                json.resize(wlen);
                MultiByteToWideChar(CP_UTF8, 0, buf.data(), (int)read, &json[0], wlen);
                // Remove U+FEFF decoded from a UTF-8 BOM.
                if (!json.empty() && json[0] == 0xFEFF) json.erase(0, 1);
            }
            CloseHandle(h);
        }
    }

    std::wstring display, pattern, dayName, nightName;
    if (!json.empty()) {
        JsonString(json, L"displayName", display);
        JsonString(json, L"imageFilename", pattern);
    }
    if (!display.empty()) t.name = display;

    std::vector<int> dayList, nightList, sunriseList, sunsetList;
    if (!json.empty()) {
        JsonIntArray(json, L"dayImageList", dayList);
        JsonIntArray(json, L"nightImageList", nightList);
        JsonIntArray(json, L"sunriseImageList", sunriseList);
        JsonIntArray(json, L"sunsetImageList", sunsetList);
    }

    // Day: first dayImageList entry, or last sunriseImageList entry as a fallback.
    // Night: first nightImageList entry, or last sunsetImageList entry as a fallback.
    if (!dayList.empty())        dayName = ResolveImageName(folder, pattern, dayList.front(), files);
    else if (!sunriseList.empty()) dayName = ResolveImageName(folder, pattern, sunriseList.back(), files);
    if (!nightList.empty())      nightName = ResolveImageName(folder, pattern, nightList.front(), files);
    else if (!sunsetList.empty()) nightName = ResolveImageName(folder, pattern, sunsetList.back(), files);

    // If theme.json or its fields are absent, use the first and last images for day and night.
    if (dayName.empty()) dayName = files.front();
    if (nightName.empty()) nightName = files.size() > 1 ? files.back() : files.front();

    t.dayImage = JoinPath(folder, dayName);
    t.nightImage = JoinPath(folder, nightName);
    return true;
}

std::vector<ThemeInfo> ScanThemes() {
    std::vector<ThemeInfo> out;
    for (auto& dir : ThemeDirs()) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(JoinPath(dir, L"*.*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            ThemeInfo t;
            if (LoadTheme(JoinPath(dir, name), name, t) && t.valid()) {
                bool dup = false;   // Keep the first theme with each name; the executable directory takes priority.
                for (auto& e : out) if (e.name == t.name) dup = true;
                if (!dup) out.push_back(t);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(out.begin(), out.end(), [](const ThemeInfo& a, const ThemeInfo& b) {
        return a.name < b.name;
    });
    return out;
}

const ThemeInfo* FindTheme(const std::vector<ThemeInfo>& list, const std::wstring& name) {
    for (auto& t : list) if (t.name == name) return &t;
    // The caller, --delete-theme=<name>, must not fall back to the first theme on a typo.
    // Return no match so exit code 2 remains meaningful and unrelated themes stay safe.
    return nullptr;
}

void UpdateThemeCache(Config& cfg, const ThemeInfo& theme) {
    cfg.cachedThemeName = theme.name;
    cfg.cachedDayImage = theme.dayImage;
    cfg.cachedNightImage = theme.nightImage;
}

void ClearThemeCache(Config& cfg) {
    cfg.cachedThemeName.clear();
    cfg.cachedDayImage.clear();
    cfg.cachedNightImage.clear();
}

bool ResolveFastThemePair(const Config& cfg, const std::vector<std::wstring>& themeRoots,
                          std::wstring& dayImg, std::wstring& nightImg) {
    dayImg.clear();
    nightImg.clear();
    if (cfg.noTheme || cfg.theme.empty()) return false;

    // 1. Hot cache hit: 0 directory enumerations and 0 theme.json reads.
    if (cfg.cachedThemeName == cfg.theme &&
        !cfg.cachedDayImage.empty() && !cfg.cachedNightImage.empty() &&
        FileExists(cfg.cachedDayImage) && FileExists(cfg.cachedNightImage)) {
        dayImg = cfg.cachedDayImage;
        nightImg = cfg.cachedNightImage;
        return true;
    }

    // 2. Direct single-folder probe when folder name matches theme name.
    for (const auto& dir : themeRoots) {
        const std::wstring candidate = JoinPath(dir, cfg.theme);
        if (!DirExists(candidate)) continue;
        ThemeInfo t;
        if (LoadTheme(candidate, cfg.theme, t) && t.valid() && t.name == cfg.theme) {
            dayImg = std::move(t.dayImage);
            nightImg = std::move(t.nightImage);
            return true;
        }
    }

    // 3. Fallback root scan (covers themes whose displayName differs from folder name).
    std::vector<std::wstring> seenNames;
    for (const auto& dir : themeRoots) {
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW(JoinPath(dir, L"*.*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            std::wstring folderName = fd.cFileName;
            if (folderName == L"." || folderName == L"..") continue;
            ThemeInfo t;
            if (LoadTheme(JoinPath(dir, folderName), folderName, t) && t.valid()) {
                if (std::find(seenNames.begin(), seenNames.end(), t.name) != seenNames.end())
                    continue;
                seenNames.push_back(t.name);
                if (t.name == cfg.theme) {
                    dayImg = std::move(t.dayImage);
                    nightImg = std::move(t.nightImage);
                    FindClose(h);
                    return true;
                }
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return false;
}

bool ResolveFastThemePair(const Config& cfg, std::wstring& dayImg, std::wstring& nightImg) {
    return ResolveFastThemePair(cfg, ThemeDirs(), dayImg, nightImg);
}

// ---------------------------------------------------------------------------
// User themes (Add theme).
// ---------------------------------------------------------------------------
// Probe write access with a small file, including restricted Program Files installs.
static void EnsureDir(const std::wstring& dir);      // Defined below.
static bool DirWritable(const std::wstring& dir) {
    EnsureDir(dir);
    std::wstring probe = JoinPath(dir, L".write_test");
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

// Prefer the themes directory beside the executable. Imported images are independent copies.
// If this location is not writable (for example, Program Files), fall back to
// %APPDATA%\Dynamic Wallpapers\themes.
std::wstring UserThemeDir() {
    if (IsPortableMode()) {
        std::wstring app = JoinPath(AppDataDir(), L"themes");
        EnsureDir(app);
        return app;
    }
    std::wstring prog = JoinPath(ExeDir(), L"themes");
    if (DirWritable(prog)) return prog;
    std::wstring app = JoinPath(AppDataDir(), L"themes");
    EnsureDir(app);
    return app;
}

// Create parent directories; existing directories are harmless.
static void EnsureDir(const std::wstring& dir) {
    std::wstring cur;
    for (size_t i = 0; i < dir.size(); ++i) {
        cur += dir[i];
        if (dir[i] == L'\\' || dir[i] == L'/') {
            if (cur.size() > 3) CreateDirectoryW(cur.c_str(), nullptr);
        }
    }
    CreateDirectoryW(dir.c_str(), nullptr);
}

std::vector<std::wstring> ListImagesIn(const std::wstring& folder) {
    std::vector<std::wstring> names, full;
    ListImages(folder, names);
    for (auto& n : names) full.push_back(JoinPath(folder, n));
    return full;
}

bool DiscoverThemeImages(const std::wstring& folder, const std::wstring& name,
                         std::wstring& dayImage, std::wstring& nightImage) {
    ThemeInfo t;
    if (!LoadTheme(folder, name, t)) return false;
    dayImage = t.dayImage;
    nightImage = t.nightImage;
    return !dayImage.empty() && !nightImage.empty();
}

static bool DirExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// Check all theme roots for a case-insensitive folder name or display name collision.
// ScanThemes deduplicates names with executable-directory priority; checking only one root
// could hide a newly added or renamed theme. exceptFolder excludes the theme itself.
static bool ThemeNameTaken(const std::wstring& name, const std::wstring& exceptFolder) {
    for (const std::wstring& dir : ThemeDirs()) {
        WIN32_FIND_DATAW fd = {};
        HANDLE h = FindFirstFileW(JoinPath(dir, L"*.*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            std::wstring fn = fd.cFileName;
            if (fn == L"." || fn == L"..") continue;
            std::wstring full = JoinPath(dir, fn);
            if (!exceptFolder.empty() && _wcsicmp(exceptFolder.c_str(), full.c_str()) == 0) continue;
            if (_wcsicmp(fn.c_str(), name.c_str()) == 0) { FindClose(h); return true; }
            ThemeInfo t;
            if (LoadTheme(full, fn, t) && t.name == name) { FindClose(h); return true; }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return false;
}

bool ImportTheme(const std::wstring& name, const std::wstring& dayImage,
                 const std::wstring& nightImage, std::wstring& outName, std::wstring* err) {
    // Return specific failure reasons to both the UI and command-line callers.
    auto fail = [&](const std::wstring& why) {
        if (err) *err = why;
        return false;
    };
    if (dayImage.empty() || nightImage.empty()) return fail(AppText(L"Select two images.", L"请选择两张图片。"));
    // Use the rename validation rules so paths such as "..\..\x" cannot escape the theme root.
    std::wstring nameErr;
    if (!ThemeNameValid(name, nameErr)) return fail(nameErr);
    std::wstring root = UserThemeDir();
    if (root.empty()) return fail(AppText(L"The themes directory is unavailable.", L"主题目录不可用。"));
    EnsureDir(root);

    // Append a suffix on conflicts; ThemeNameTaken checks every theme directory.
    std::wstring finalName = name;
    for (int i = 2; ThemeNameTaken(finalName, L""); ++i) {
        wchar_t suffix[16];
        swprintf(suffix, 16, L" (%d)", i);
        finalName = name + suffix;
        if (i > 99) return fail(AppText(L"Too many themes share this name. Choose another name.", L"同名主题过多，请试用其他名称。"));
    }
    std::wstring target = JoinPath(root, finalName);
    if (!CreateDirectoryW(target.c_str(), nullptr))
        return fail(AppText(L"Cannot create a theme folder in the app directory or %APPDATA%.", L"无法在应用目录或 %APPDATA% 中创建主题文件夹。"));

    // Copy both images with .jpg suffixes; decoding still recognizes the actual image format.
    auto copyAs = [&](const std::wstring& src, int index) -> bool {
        std::wstring dst = JoinPath(target, finalName + L"_" + std::to_wstring(index) + L".jpg");
        return CopyFileW(src.c_str(), dst.c_str(), FALSE) != FALSE;
    };
    if (!copyAs(dayImage, 1)) return fail(AppText(L"Cannot copy the light image. It may have been moved or deleted.", L"无法复制浅色图片。文件可能已移动或删除。"));
    if (!copyAs(nightImage, 2)) return fail(AppText(L"Cannot copy the dark image. It may have been moved or deleted.", L"无法复制深色图片。文件可能已移动或删除。"));

    // Write UTF-8 theme.json in WDD format: day=1, night=2.
    std::wstring json = L"{\r\n"
                        L"  \"imageFilename\": \"" + finalName + L"_*.jpg\",\r\n"
                        L"  \"displayName\": \"" + finalName + L"\",\r\n"
                        L"  \"dayImageList\": [1],\r\n"
                        L"  \"nightImageList\": [2]\r\n"
                        L"}\r\n";
    std::wstring jsonPath = JoinPath(target, L"theme.json");
    HANDLE h = CreateFileW(jsonPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return fail(AppText(L"Cannot write theme.json.", L"无法写入 theme.json。"));
    int n = WideCharToMultiByte(CP_UTF8, 0, json.c_str(), (int)json.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, json.c_str(), (int)json.size(), &utf8[0], n, nullptr, nullptr);
    DWORD written = 0;
    BOOL ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
    CloseHandle(h);
    if (!ok) return fail(AppText(L"Cannot write theme.json.", L"无法写入 theme.json。"));

    outName = finalName;
    return true;
}

// ---------------------------------------------------------------------------
// Rename the folder and update theme.json displayName so rescanning shows the new name.
// Image filenames stay unchanged; imageFilename is a wildcard pattern.
// ---------------------------------------------------------------------------
bool ThemeNameValid(const std::wstring& name, std::wstring& err) {
    if (name.empty()) { err = AppText(L"Enter a name.", L"请输入名称。"); return false; }
    if (name.size() > 60) { err = AppText(L"Use 60 characters or fewer.", L"名称不能超过 60 个字符。"); return false; }
    for (wchar_t c : name) {
        if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) {
        err = AppText(L"Names cannot contain \\ / : * ? \" < > | characters.",
                      L"名称不能含有 \\ / : * ? \" < > | 字符。");
            return false;
        }
    }
    if (name == L"." || name == L"..") { err = AppText(L"This name is not allowed.", L"不能使用此名称。"); return false; }
    return true;
}

bool ThemeNameAvailable(const std::wstring& name, const std::wstring& exceptFolder, std::wstring& err) {
    if (!ThemeNameValid(name, err)) return false;
    if (ThemeNameTaken(name, exceptFolder)) {
        err = AppText(L"A theme with this name already exists. Choose another name.", L"已存在同名主题，请使用其他名称。");
        return false;
    }
    return true;
}

// Update displayName, inserting it if absent; skip nonexistent theme.json files.
static void UpdateThemeJsonDisplayName(const std::wstring& folder, const std::wstring& newName) {
    std::wstring path = JoinPath(folder, L"theme.json");
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD size = GetFileSize(h, nullptr), read = 0;
    std::string bytes(size, 0);
    if (size) ReadFile(h, &bytes[0], size, &read, nullptr);
    CloseHandle(h);

    // Decode UTF-8 to UTF-16 and remove any BOM.
    if (read >= 3 && (unsigned char)bytes[0] == 0xEF) bytes.erase(0, 3);
    int wn = MultiByteToWideChar(CP_UTF8, 0, bytes.c_str(), (int)bytes.size(), nullptr, 0);
    std::wstring w((size_t)(wn > 0 ? wn : 0), 0);
    if (wn > 0) MultiByteToWideChar(CP_UTF8, 0, bytes.c_str(), (int)bytes.size(), &w[0], wn);

    // Replace the quoted displayName value, or insert it after the opening brace.
    const std::wstring key = L"\"displayName\"";
    size_t k = w.find(key);
    if (k != std::wstring::npos) {
        size_t c = w.find(L':', k + key.size());
        size_t q1 = (c == std::wstring::npos) ? std::wstring::npos : w.find(L'"', c + 1);
        size_t q2 = (q1 == std::wstring::npos) ? std::wstring::npos : w.find(L'"', q1 + 1);
        if (q1 == std::wstring::npos || q2 == std::wstring::npos) return;
        w = w.substr(0, q1 + 1) + newName + w.substr(q2);
    } else {
        size_t brace = w.find(L'{');
        if (brace == std::wstring::npos) return;
        w.insert(brace + 1, L"\r\n  \"displayName\": \"" + newName + L"\",");
    }

    // Write UTF-8 without a BOM.
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)(n > 0 ? n : 0), 0);
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], n, nullptr, nullptr);
    h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                    nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    if (!out.empty()) WriteFile(h, out.data(), (DWORD)out.size(), &written, nullptr);
    CloseHandle(h);
}

bool RenameTheme(const std::wstring& folder, const std::wstring& newName, std::wstring& err) {
    if (folder.empty()) { err = AppText(L"The theme directory does not exist.", L"主题目录不存在。"); return false; }
    if (!ThemeNameAvailable(newName, folder, err)) return false;
    size_t sl = folder.find_last_of(L"\\/");
    if (sl == std::wstring::npos) { err = AppText(L"The theme directory path is invalid.", L"主题目录路径无效。"); return false; }
    std::wstring parent = folder.substr(0, sl);
    std::wstring target = JoinPath(parent, newName);
    if (target == folder) return true;                       // Unchanged.
    if (!MoveFileExW(folder.c_str(), target.c_str(), 0)) {
        err = AppText(L"Cannot rename the folder. It already exists or is in use. Close it in File Explorer and retry.", L"无法重命名文件夹。文件夹可能已存在或正在使用。请在文件资源管理器中关闭它，然后重试。");
        return false;
    }
    UpdateThemeJsonDisplayName(target, newName);
    return true;
}

// Reject dangerous deletion targets such as drive roots (for example, C:\).
static bool SafeToDelete(const std::wstring& folder) {
    if (folder.empty() || folder.size() <= 3) return false;
    // Require an absolute drive path with a component after the root.
    if (folder.size() >= 3 && folder[1] == L':' && (folder[2] == L'\\' || folder[2] == L'/'))
        return folder.size() > 3;
    return false;
}

// Move deleted themes to the Recycle Bin with IFileOperation.
// MinGW may hide SHFileOperation with newer NTDDI_VERSION; FOF_ALLOWUNDO gives equivalent behavior.
bool DeleteThemeFolder(const std::wstring& folder, std::wstring& outErr) {
    outErr.clear();
    if (folder.empty() || !DirExists(folder)) {
        outErr = AppText(L"The theme folder no longer exists.", L"主题文件夹已不存在。");
        return false;
    }
    if (!SafeToDelete(folder)) {
        outErr = AppText(L"Deletion refused: unsafe path.", L"未删除主题：路径不在允许的范围内。");
        return false;
    }

    bool ok = false;
    IFileOperation* pfo = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pfo))) && pfo) {
        pfo->SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI);
        IShellItem* item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&item))) && item) {
            if (SUCCEEDED(pfo->DeleteItem(item, nullptr)))
                ok = SUCCEEDED(pfo->PerformOperations());
            item->Release();
        }
        pfo->Release();
    }
    // Do not fall back to direct deletion on failure: a folder in use could be partially erased
    // without a recoverable Recycle Bin entry. Report the error so the user can retry.
    // IFileOperation itself handles drives without a Recycle Bin.
    if (!ok || DirExists(folder)) {
        outErr = AppText(L"Cannot delete the theme. Files may be in use or access may be denied.", L"无法删除主题。文件可能正在使用，或没有访问权限。");
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Time and day/night stages.
// ---------------------------------------------------------------------------
int StageAt(const Config& c, int m) {
    int d = c.dayStart, n = c.nightStart;
    if (d == n) return 0;
    if (d < n) return (m >= d && m < n) ? 0 : 1;   // Daytime does not cross midnight.
    return (m >= d || m < n) ? 0 : 1;              // Daytime crosses midnight, for example 22:00-06:00.
}

int NextSwitchAt(const Config& c, int m) {
    int d = c.dayStart, n = c.nightStart;
    if (d == n) return d;
    int best = -1, bestDelta = 0;
    int cands[2] = {d, n};
    for (int i = 0; i < 2; ++i) {
        int delta = ((cands[i] - m) % 1440 + 1440) % 1440;
        if (delta == 0) delta = 1440;
        if (best < 0 || delta < bestDelta) { best = cands[i]; bestDelta = delta; }
    }
    return best;
}

int MinutesUntilSwitch(const Config& c, int m) {
    int d = NextSwitchAt(c, m);
    return ((d - m) % 1440 + 1440) % 1440;
}

std::wstring FormatHM(int minutes) {
    minutes = ((minutes % 1440) + 1440) % 1440;
    wchar_t buf[16];
    swprintf(buf, 16, L"%02d:%02d", minutes / 60, minutes % 60);
    return buf;
}

std::wstring FormatDuration(int minutes) {
    if (minutes <= 0) return AppText(L"soon", L"即将切换");
    int h = minutes / 60, m = minutes % 60;
    wchar_t buf[64];
    if (h > 0 && m > 0) swprintf(buf, 64, AppText(L"%d hr %d min", L"%d 小时 %d 分钟"), h, m);
    else if (h > 0)     swprintf(buf, 64, AppText(L"%d hr", L"%d 小时"), h);
    else                swprintf(buf, 64, AppText(L"%d min", L"%d 分钟"), m);
    return buf;
}

// Read the current wallpaper path from the registry; return empty if unavailable or missing.
// Query the size first because wallpaper paths may exceed MAX_PATH.
std::wstring CurrentWallpaperPath() {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_READ, &k) != ERROR_SUCCESS)
        return std::wstring();
    DWORD n = 0, type = 0;
    LSTATUS st = RegQueryValueExW(k, L"WallPaper", nullptr, &type, nullptr, &n);
    std::wstring path;
    if (st == ERROR_SUCCESS && type == REG_SZ && n >= sizeof(wchar_t)) {
        path.resize(n / sizeof(wchar_t));
        st = RegQueryValueExW(k, L"WallPaper", nullptr, nullptr, (LPBYTE)&path[0], &n);
    }
    RegCloseKey(k);
    while (!path.empty() && path.back() == L'\0') path.pop_back();   // The value includes its terminating null.
    if (st != ERROR_SUCCESS || path.empty() || !FileExists(path)) return std::wstring();
    return path;
}

// ---------------------------------------------------------------------------
// Wallpaper position values match IDesktopWallpaper::SetPosition.
// ---------------------------------------------------------------------------
bool ReadWallpaperSnapshot(std::vector<std::pair<std::wstring, std::wstring>>& snapshot) {
    IDesktopWallpaper* dw = nullptr;
    if (FAILED(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL,
                                IID_IDesktopWallpaper, (void**)&dw))) return false;
    std::vector<std::pair<std::wstring, std::wstring>> result;
    UINT count = 0;
    bool ok = SUCCEEDED(dw->GetMonitorDevicePathCount(&count));
    for (UINT i = 0; ok && i < count; ++i) {
        LPWSTR monitor = nullptr, image = nullptr;
        HRESULT hr = dw->GetMonitorDevicePathAt(i, &monitor);
        if (SUCCEEDED(hr)) hr = dw->GetWallpaper(monitor, &image);
        if (SUCCEEDED(hr) && monitor) result.emplace_back(monitor, image ? image : L"");
        else ok = false;
        CoTaskMemFree(image);
        CoTaskMemFree(monitor);
    }
    dw->Release();
    if (!ok || result.empty()) return false;
    snapshot = std::move(result);
    return true;
}

static void EnsureWorkerWOnceAsync(HWND progman) {
    if (!progman) return;
    static PVOID volatile s_workerWProgman = nullptr;
    if (InterlockedCompareExchangePointer(&s_workerWProgman, nullptr, nullptr) ==
        reinterpret_cast<PVOID>(progman)) {
        return;
    }
    if (SendNotifyMessageW(progman, 0x052C, 0, 0) != FALSE) {
        InterlockedExchangePointer(&s_workerWProgman, reinterpret_cast<PVOID>(progman));
    }
}

bool ApplyWallpaper(const std::wstring& image, int style) {
    // Follow Windows Personalization wallpaper fit/position setting instead of overwriting it.
    (void)style;
    if (image.empty() || !FileExists(image)) return false;

    const HWND progman = FindWindowW(L"Progman", nullptr);
    const HWND trayWnd = FindWindowW(L"Shell_TrayWnd", nullptr);
    const bool shellReady = (progman != nullptr && trayWnd != nullptr);

    // Notify Explorer to enable wallpaper cross-fades once per Explorer Progman handle,
    // using asynchronous SendNotifyMessageW so hot switches never stall on Progman.
    EnsureWorkerWOnceAsync(progman);

    bool ok = false;
    IDesktopWallpaper* dw = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL,
                                   IID_IDesktopWallpaper, (void**)&dw))) {
        ok = SUCCEEDED(dw->SetWallpaper(nullptr, image.c_str()));
        dw->Release();
    }
    if (!ok && shellReady) {
        // Legacy API fallback also updates the registry and broadcasts the change.
        // Only fall back when Explorer desktop windows are confirmed ready so cold-logon
        // retries wait for IDesktopWallpaper instead of failing prematurely.
        ok = SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, (void*)image.c_str(),
                                   SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != FALSE;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Start with Windows.
// ---------------------------------------------------------------------------
bool AutoStartEnabled() {
    wchar_t buf[MAX_PATH * 2] = {0};
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kAppName, RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS)
        return false;
    return buf[0] != 0;
}

bool AutoStartHasBackgroundFlag() {
    wchar_t buf[MAX_PATH * 2] = {0};
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kAppName, RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS)
        return true;                               // If reading failed, avoid repeatedly rewriting the value.
    std::wstring s = buf;
    return s.find(L"--autostart") != std::wstring::npos ||
           s.find(L"--background") != std::wstring::npos ||
           s.find(L"--tray") != std::wstring::npos;
}

void SetAutoStart(bool on) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &key, nullptr) != ERROR_SUCCESS)
        return;
    if (on) {
        // Include --autostart so startup launches silently into the system tray.
        std::wstring cmd = L"\"" + ExePath() + L"\" --autostart";
        RegSetValueExW(key, kAppName, 0, REG_SZ, (const BYTE*)cmd.c_str(),
                       (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, kAppName);
    }
    RegDeleteValueW(key, kLegacyName);          // Remove the legacy entry so only one startup command remains.
    RegCloseKey(key);
}

// ---------------------------------------------------------------------------
// Single-instance handling.
// ---------------------------------------------------------------------------
static HANDLE g_mutex = nullptr;

bool SingleInstanceAcquire() {
    g_mutex = CreateMutexW(nullptr, FALSE, L"Local\\DynamicWallpapers_SingleInstance_Mutex");
    if (!g_mutex) return true;
    if (GetLastError() == ERROR_ALREADY_EXISTS) return false;
    return true;
}

// Find the main window by its fixed class name and send a custom message (show by default).
// Also check the legacy class name during upgrades when an older process may still be running.
void NotifyExistingInstance(int msg) {
    if (HWND h = FindWindowW(L"DynamicWallpapersMainWindow", nullptr))
        PostMessageW(h, msg, 0, 0);
    else if (HWND h2 = FindWindowW(L"TimeWallMainWindow", nullptr))
        PostMessageW(h2, msg, 0, 0);
}
