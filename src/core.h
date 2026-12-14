// ============================================================================
// core.h - Paths, settings, themes, scheduling, wallpaper changes, and startup.
//
// Theme format and wallpaper handling follow WinDynamicDesktop:
// theme.json fields: imageFilename / dayImageList / nightImageList /
// sunriseImageList / sunsetImageList; this app uses one day image and one night image.
// Use IDesktopWallpaper for monitors and positioning, and notify Progman to enable fades.
// ============================================================================
#pragma once
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <utility>
#include <vector>
#include "preferences.h"

// A theme is a folder containing images and optional WDD-compatible theme.json.
struct ThemeInfo {
    std::wstring name;        // Display name from theme.json, falling back to the folder name.
    std::wstring folder;      // Absolute theme folder path.
    std::wstring dayImage;    // Absolute daytime wallpaper path.
    std::wstring nightImage;  // Absolute nighttime wallpaper path.
    int imageCount = 0;       // Total images in the folder.
    bool valid() const { return !dayImage.empty() && !nightImage.empty(); }
};

// Settings are stored in %APPDATA%\Dynamic Wallpapers\config.ini.
// Automatically migrate the legacy %APPDATA%\TimeWall directory on first launch.
struct Config {
    std::wstring theme;          // Selected theme name.
    bool noTheme = false;        // Keep no theme selected after the user changes the Windows wallpaper.
    int dayStart = 6 * 60;       // Day start in minutes since midnight.
    int nightStart = 18 * 60;    // Night start in minutes since midnight.
    bool autoSwitch = true;      // Master switch for automatic wallpaper changes.
    // Switch mode: 0=schedule using the two times above.
    // 1=system app theme: light image for light mode, dark image for dark mode.
    int switchMode = 0;
    bool startOnBoot = false;    // Start automatically with Windows.
    bool minimizeToTray = true;  // Close the window to the system tray.
    // Wallpaper position (legacy config field; wallpaper fit follows Windows Settings).
    int wallpaperStyle = 4;
    int appearance = 0;          // Appearance: 0=system, 1=light, 2=dark.
    int backdropMode = 2;        // Window material: 0=solid, 1=mica, 2=acrylic (default).
    AppLanguage language = AppLanguage::System;
    std::wstring chineseFont, englishFont; // Empty uses Windows UI typography.
    int accentIndex = 0;         // Material You accent preset: 0=system, 1..6=preset.
    int railPosition = 2;        // Floating navigation rail: 0=left, 1=right, 2=bottom.
    std::wstring cachedThemeName;  // Fast-path theme resolution cache for daemon startup.
    std::wstring cachedDayImage;
    std::wstring cachedNightImage;
    bool bootTrace = false;        // Optional cold-boot diagnostic trace log (BootTrace=1).
    bool zeroResident = false;     // P3: Task Scheduler daily one-shot --apply mode (SwitchMode=0 only).
};

struct DeploymentPathAdvice {
    bool onSystemDrive = true;
    bool pureAscii = true;
    bool recommended = true;
    std::wstring systemDrive;
};

// Paths.
std::wstring ExeDir();
std::wstring ExePath();
std::wstring ResolvePortableDataDirForExeDir(const std::wstring& exeDir);
std::wstring PortableDataDir();                  // Non-empty in portable mode (DW_PORTABLE_DIR or portable.mode).
bool IsPortableMode();
std::wstring AppDataDir();                       // PortableDataDir() when portable; else %APPDATA%\Dynamic Wallpapers.
std::wstring ConfigPath();
std::vector<std::wstring> ThemeDirs();           // Theme roots beside the executable and in user/portable data directories.
DeploymentPathAdvice EvaluateDeploymentPath(const std::wstring& dir);
std::wstring JoinPath(const std::wstring& a, const std::wstring& b);
bool FileExists(const std::wstring& p);

// Settings.
Config LoadConfig();
Config LoadConfigFromFile(const std::wstring& path);
void SaveConfig(const Config& c);
bool SaveConfigToFile(const Config& c, const std::wstring& path);

// Themes.
std::vector<ThemeInfo> ScanThemes();
// Find by name; return nullptr if absent. Never fall back to the first theme: callers may delete it.
const ThemeInfo* FindTheme(const std::vector<ThemeInfo>& list, const std::wstring& name);
// Fast theme pair lookup using cached paths first, then single-folder probe, then full scan.
bool ResolveFastThemePair(const Config& cfg, std::wstring& dayImg, std::wstring& nightImg);
bool ResolveFastThemePair(const Config& cfg, const std::vector<std::wstring>& themeRoots,
                          std::wstring& dayImg, std::wstring& nightImg);
void UpdateThemeCache(Config& cfg, const ThemeInfo& theme);
void ClearThemeCache(Config& cfg);

// User themes (Add theme).
std::wstring UserThemeDir();                       // %APPDATA%\Dynamic Wallpapers\themes
std::vector<std::wstring> ListImagesIn(const std::wstring& folder);  // Naturally sorted image paths.
bool RenameTheme(const std::wstring& folder, const std::wstring& newName, std::wstring& err);
// Validate the name and check all roots for conflicts, excluding exceptFolder itself.
bool ThemeNameAvailable(const std::wstring& name, const std::wstring& exceptFolder, std::wstring& err);
// Require 1-60 characters, excluding path separators, reserved punctuation, ".", and "..".
// Pure string validation with no file I/O; safe for live dialog feedback.
bool ThemeNameValid(const std::wstring& name, std::wstring& err);
// Discover day/night images using theme rules, with or without theme.json.
bool DiscoverThemeImages(const std::wstring& folder, const std::wstring& name,
                         std::wstring& dayImage, std::wstring& nightImage);
// Copy the selected pair as <name>_1.jpg / _2.jpg and generate theme.json.
bool ImportTheme(const std::wstring& name, const std::wstring& dayImage,
                 const std::wstring& nightImage, std::wstring& outName,
                 std::wstring* err = nullptr);
// Move the theme folder to the Recycle Bin; outErr describes failures.
bool DeleteThemeFolder(const std::wstring& folder, std::wstring& outErr);

// Time and stages.
int StageAt(const Config& c, int minuteOfDay);       // 0=day, 1=night.
int NextSwitchAt(const Config& c, int minuteOfDay);  // Next switching time.
int MinutesUntilSwitch(const Config& c, int minuteOfDay);
std::wstring FormatHM(int minutes);                  // "06:00"
std::wstring FormatDuration(int minutes);            // "2 hr 14 min".

// Wallpaper.
std::wstring CurrentWallpaperPath();                 // Current wallpaper path for the frosted background.
bool ApplyWallpaper(const std::wstring& image, int style); // Sets wallpaper while preserving Windows fit/position setting.
// Read each monitor's wallpaper. Empty paths mean a solid background; false means a read failure.
bool ReadWallpaperSnapshot(std::vector<std::pair<std::wstring, std::wstring>>& snapshot);

// Startup: HKCU\Software\Microsoft\Windows\CurrentVersion\Run.
bool AutoStartEnabled();
// Check --autostart / --background / --tray for legacy startup migration.
bool AutoStartHasBackgroundFlag();
void SetAutoStart(bool on);

// Single instance.
bool SingleInstanceAcquire();
// Notify the running instance; default 0x8001 = WM_APP+1 = show window.
void NotifyExistingInstance(int msg = 0x8001);
