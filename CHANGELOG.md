# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [3.0.3] - 2026-12-21

### Fixed
- **Theme switching after reopening from system tray**: Updated `UiApp::selectTheme` to send explicit `IpcCmd::SetTheme` commands to the daemon (`src/ui_themes_page.cpp`) and updated `ReloadConfigFromDisk` to treat theme/path changes as explicit selections (`src/daemon_main.cpp`), preventing the daemon from misclassifying the previous theme's wallpaper as an external change after the 5-second settle window expires or after fast-hit startup. Also allowed `WM_COPYDATA` through UIPI on the daemon window.

### Changed
- **Compact 32dp title bar**: Reduced the main window custom title bar height from `44dp` / `40dp` to `32dp` (scaled by system DPI, matching Windows 11 native caption bars) with synchronized window control button height (`src/ui_internal.h`, `tests/m4_tests.cpp`).

### Tests
- Added idle-tray theme switching regression coverage (`SetTheme` and `ReloadConfigAndApply`) and non-theme external wallpaper protection checks in `tests/startup_tests.cpp`, plus a `32dp` title bar height assertion in `tests/m4_tests.cpp`.

## [3.0.2] - 2026-12-21

### Changed
- **Minimal title bar**: Removed the top-left app icon and `"Dynamic Wallpapers"` title text from the main window's custom title bar while keeping the draggable area and window controls (`src/ui_app.cpp`, `src/ui_themes_page.cpp`).
- **Windows 10 Settings**: Completely hid the **Window Material** row in **Settings → Appearance & Personalization** on Windows 10 (`RtlGetVersion` build `< 22000` / `--win10`), forcing a clean solid window background while preserving existing `BackdropMode` config compatibility (`src/ui_settings_page.cpp`, `src/ui_app.cpp`).
- **Single-file portable launcher**: Updated `DynamicWallpapers-portable.exe` to unpack runtime binaries into `%LOCALAPPDATA%\Dynamic Wallpapers\portable\` and share `%APPDATA%\Dynamic Wallpapers` configuration/themes with the installed app (still honoring explicit `DW_PORTABLE_DIR` overrides) (`setup/portable_launcher.cpp`).

### Fixed
- **Windows 11 Mica backdrop**: Extended the DWM client frame before setting `DWMWA_SYSTEMBACKDROP_TYPE`, added `DWMWA_MICA_EFFECT` (`1029`) fallback for Windows 11 21H2 (`Build 22000–22620`), reset cached offscreen buffers and refreshed frame state (`SWP_FRAMECHANGED` + active `WM_NCACTIVATE` sync + `WM_DWMCOMPOSITIONCHANGED`) so Mica activates reliably on launch, focus, and runtime switches (`src/ui_app.cpp`, `src/ui_internal.h`).

## [3.0.1] - 2026-12-14

### Changed
- **Windows 10 Window Material row**: Disabled interaction and grayed out the entire **Window Material** row (label and segmented control) on Windows 10 (`RtlGetVersion` build `< 22000`, plus `--win10` test flag) in `src/ui_settings_page.cpp` and `src/ui_kit/pixel_draw.cpp`.
- **Theme card delete button**: Updated the theme card hover delete button (`src/ui_themes_page.cpp`) and context menu delete item to use `Icon::TrashOutline` with `errorContainer` / `onErrorContainer` styling, matching the delete confirmation dialog (`src/ui_dialogs.cpp`).

### Tests
- Added `TestWin10DisabledBackdrop` to `tests/m4_tests.cpp` verifying Windows 10 backdrop disabling and command filtering.

## [3.0.0] - 2026-12-14

### Added
- **Dual-process architecture**: Split the application into a pure Win32 background daemon (`DynamicWallpapers.exe`, statically importing only `KERNEL32.dll`, `USER32.dll`, and `ADVAPI32.dll`) and a lazy-loaded UI frontend (`DynamicWallpapersUI.exe`) communicating over `WM_COPYDATA` IPC (`src/ipc.*`).
- **Zero-Resident Power Saver (`0 MB`)**: Added a Schedule-mode option (`zeroResident`) that registers daily `_Day` and `_Night` Windows Task Scheduler triggers to run `DynamicWallpapers.exe --apply` and exit immediately with zero background processes.
- **Task Scheduler logon autostart**: Added `src/autostart.*` with zero-delay (`PT0S`) `TASK_TRIGGER_LOGON`, `ExecutionTimeLimit=PT0S`, battery-safe settings, automatic legacy `Run` cleanup, and Registry `Run` fallback when Task Scheduler is restricted.
- **Custom `dw_ui_kit` design system**: Added OKLCH perceptual dynamic palettes across 7 accent presets (`System`, `Classic Blue`, `Sage Green`, `Terracotta`, `Lavender`, `Sea Salt`, `Berry Pink`), pure achromatic dark surfaces (`R = G = B`), Apple Squircle continuous-curvature corners, QPC spring animations, 32bpp premultiplied `CachedBuffer` compositing, font catalog search/preview, and continuous-corner modal dialogs (`src/ui_kit/*`).
- **Windows 11 materials & navigation**: Added selectable window backdrop materials (`Solid`, `Mica`, and default `Acrylic`), a dockable floating navigation rail (`Left`, `Right`, `Bottom`), and native `WM_NCCALCSIZE` frameless window resizing.
- **Theme library & portable workflows**: Added dual-slot async WIC day/night split thumbnails (`src/thumbs.*`), drag-and-drop folder import, `.webp` picker support in **Add Theme**, hover rename/delete actions, and portable mode (`portable.mode` / `DW_PORTABLE_DIR`).
- **Single-file portable launcher**: Added `setup/portable_launcher.cpp` (`DynamicWallpapers-portable.exe`) to extract runtime files and bundled themes into `DynamicWallpapers-data\` with zero `%APPDATA%` or Registry writes.
- **Fast-path cache, CLI & diagnostics**: Added cached theme pair resolution (`ResolveFastThemePair`), Windows 11 EcoQoS efficiency mode, `--boot-bench`, `--boot-trace`, `DW_FRAME_BENCH=1`, `--install-autostart`, `--remove-autostart`, `--migrate-autostart`, `--add-theme-ui`, `--mica`, `--acrylic`, and `--hover-card`.
- **CMake + Ninja build & test suites**: Added `CMakeLists.txt`, `CMakePresets.json`, `build/build.ps1`, 7 automated test/benchmark suites (`core_tests`, `m2_tests`, `ui_kit_smoke`, `m4_tests`, `m6_tests`, `startup_tests`, `ipc_autostart_tests`), and PE 3-DLL daemon import verification (`build/test.ps1`).

### Changed
- **Wallpaper switch latency & reliability**: Moved multi-monitor `IDesktopWallpaper` snapshots off the daemon main thread (`kSnapshotAsyncDoneMsg`), added fast `HKCU\Control Panel\Desktop\WallPaper` pre-checks, dual `Personalize` key (`AppsUseLightTheme` / `SystemUsesLightTheme`) deduplication, in-flight target preemption, cold-boot first-frame prioritization, non-blocking tray registration, one-time background warmup, a 45-second cold-boot trim protection window, and narrowed fullscreen detection (`QUNS_RUNNING_D3D_FULL_SCREEN` and `QUNS_PRESENTATION_MODE` only).
- **Windows wallpaper positioning**: Preserved the user's Windows Personalization background fit/position setting when applying wallpapers instead of overriding it from an in-app selector.
- **Installer & packaging**: Updated `setup/setup.cpp`, `setup/setup_logic.h`, `build/pack_setup.py`, and `build/make_icon.py` to package the dual-process payload, generate an uncompressed 32bpp DIB tray icon (`daemon_tray.ico`) without WIC in the daemon, and embed bundled themes inside both `DynamicWallpapersSetup.exe` and `DynamicWallpapers-portable.exe`.
- **Documentation**: Rewrote `README.md` for the v3.0.0 dual-process architecture, Zero-Resident mode, portable directory layout, CLI reference, and CMake + Ninja workflows.

### Removed
- **Monolithic entry point**: Removed `src/main.cpp` in favor of the separated daemon (`src/daemon_main.cpp`) and UI (`src/ui_main.cpp`, `src/ui_app.*`, `src/ui_themes_page.cpp`, `src/ui_settings_page.cpp`, `src/ui_dialogs.*`) targets.
- **Standalone theme archive**: Removed `dist/themes.zip` from the repository; bundled themes are embedded directly in the installer and portable executable.
- **Legacy asset cleanup**: Removed the unused legacy `素材.png` asset from the working tree and Git history.

## [2.0.0] - 2026-11-24

### Added
- **Runtime language switcher**: Added a segmented **System / Chinese / English** selector in Appearance (`AppLanguage` in `src/preferences.h`) that updates the UI, dialogs, and tray menu immediately without restarting.
- **Per-script font selection**: Added independent Chinese and English font selection (defaulting to system fonts or any installed family), applying each font separately to mixed-script text while preserving existing font preferences via lossless `u16:` INI encoding.
- **Font dropdown interactions**: Added expand/collapse animations and smooth scrolling via mouse wheel, touchpad, and keyboard arrow keys for font selection dropdowns.

### Changed
- **INI read buffer**: Increased `ReadIniRaw` buffer capacity in `src/core.cpp` from 512 to 2048 characters to support encoded font preference values.

### Fixed
- **Minimum window resizing**: Fixed a constraint preventing the main window from shrinking below its initial launch dimensions and enabled scrolling to reach all settings at compact sizes.

## [1.1.2] - 2026-11-22

### Changed
- **Theme actions layout**: Removed the folder icon from the **Open themes folder** button so its label centers across the full button width while keeping button geometry and behavior unchanged.
- **Release metadata**: Updated application and installer version resources to `1.1.2` and rebuilt `DynamicWallpapersSetup.exe` and `DynamicWallpapers-portable.exe`.

## [1.1.1] - 2026-11-19

### Added
- **Bilingual installer & language persistence**: Added Simplified Chinese and English language selection to `setup/setup.cpp` and `src/install_locale.h`, persisting `InstallLanguage` (`zh-CN` / `en-US`) for both the installed app and uninstaller.
- **Shell identity & visual styles**: Added `src/shell_identity.h` (`AppUserModelID` and window relaunch icon/command properties) and `src/common-controls.manifest`.

### Changed
- **Application icon refresh**: Updated `logo.png`, `build/make_icon.py`, and icon resources (`DynamicWallpapers-logo-v5.ico`) so the application, tray, shortcuts, taskbar, and installer share the updated monochrome ring icon across upgrades.
- **Font defaults**: Configured Chinese UI text to prefer Windows `NSimSun` and English UI text to use the system UI font without bundling or installing fonts.
- **Conflict & status copy**: Shortened the Wallpaper Engine conflict warning and removed two persistent status lines from the UI.

### Fixed
- **Distribution links**: Fixed download links and portable packaging instructions in `README.md`.

## [1.0.0] - 2026-11-16

### Added
- **Initial release**: Windows 10/11 (x64) dynamic wallpaper switcher built with C++ and a Direct2D/WIC WinUI 3-inspired interface.
- **Switching modes**: Automatic switching on a configurable **Day starts** / **Night starts** schedule or in sync with the Windows app theme (including Custom color mode).
- **Theme library & compatibility**: Responsive theme card grid with async thumbnails, **Add theme** dialog with IME support, folder rename, safe Recycle Bin deletion, WinDynamicDesktop `theme.json` compatibility, legacy `%APPDATA%\TimeWall` migration, and bundled *Big Sur Graphic* sample theme.
- **Appearance & window effects**: System / Light / Dark appearance with Windows accent color, Windows 11 live system acrylic (with solid fallback on Windows 10 and `--self-glass` wallpaper blur), and native minimize/restore animations.
- **System tray, overrides & CLI**: Background tray operation, silent Windows startup, external wallpaper change confirmation with bounded retries, and CLI flags (`--show`, `--apply`, `--set-theme`, `--add-theme`, `--delete-theme`, `--autostart`, `--self-glass`, `--solid`, `--opaque`, `--simulate-hour`).
- **Packaging & tests**: Bilingual-ready Win32 installer (`DynamicWallpapersSetup.exe`), standalone portable executable (`DynamicWallpapers-portable.exe`), optional `themes.zip`, and `tests/startup_tests.cpp`.

[3.0.3]: https://github.com/li-zheng-prog/dynamic-wallpapers/compare/v3.0.2...v3.0.3
[3.0.2]: https://github.com/li-zheng-prog/dynamic-wallpapers/compare/v3.0.1...v3.0.2
[3.0.1]: https://github.com/li-zheng-prog/dynamic-wallpapers/compare/v3.0.0...v3.0.1
[3.0.0]: https://github.com/li-zheng-prog/dynamic-wallpapers/compare/v2.0.0...v3.0.0
[2.0.0]: https://github.com/li-zheng-prog/dynamic-wallpapers/compare/v1.1.2...v2.0.0
[1.1.2]: https://github.com/li-zheng-prog/dynamic-wallpapers/compare/v1.1.1...v1.1.2
[1.1.1]: https://github.com/li-zheng-prog/dynamic-wallpapers/compare/v1.0.0...v1.1.1
[1.0.0]: https://github.com/li-zheng-prog/dynamic-wallpapers/releases/tag/v1.0.0
