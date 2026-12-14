<div align="center">

<img src="logo.png" alt="Dynamic Wallpapers logo" width="112" />

# Dynamic Wallpapers

**Lightweight, native Windows 10/11 dynamic wallpaper switcher with a zero-graphics Win32 daemon and a lazy-loaded Material You + Apple Squircle UI.**

[![GitHub Release](https://img.shields.io/github/v/release/li-zheng-prog/dynamic-wallpapers?style=flat-square&color=2563eb)](https://github.com/li-zheng-prog/dynamic-wallpapers/releases/latest)
[![GitHub Downloads](https://img.shields.io/github/downloads/li-zheng-prog/dynamic-wallpapers/total?style=flat-square&color=0ea5e9)](https://github.com/li-zheng-prog/dynamic-wallpapers/releases)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20(x64)-0078D6?style=flat-square&logo=windows)
![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?style=flat-square&logo=cplusplus)
![Build](https://img.shields.io/badge/Build-CMake%20%2B%20Ninja-064F8C?style=flat-square&logo=cmake)
[![License: MIT](https://img.shields.io/badge/License-MIT-16a34a?style=flat-square)](LICENSE)

[Features](#features) • [Previews](#previews) • [Installation](#installation) • [Getting Started](#getting-started) • [Architecture](#architecture) • [CLI & Diagnostics](#cli--diagnostics) • [Building & Testing](#building--testing)

</div>

---

Dynamic Wallpapers automatically switches between light and dark desktop wallpapers on a daily schedule or in sync with the Windows app appearance. Built in C++17 with a PowerToys-style dual-process architecture, it pairs an ultra-slim native background daemon (`DynamicWallpapers.exe`) with an on-demand Material You UI (`DynamicWallpapersUI.exe`)—and offers an optional **Zero-Resident Power Saver (0 MB)** mode for scheduled switching with zero background processes.

**System requirement:** Windows 10 or Windows 11 (x64).

> [!NOTE]
> Upgrading from legacy **TimeWall**? Dynamic Wallpapers automatically migrates `%APPDATA%\TimeWall` configuration, `[TimeWall]` INI sections, user themes, and legacy shortcuts/startup entries on first run or install.

## Previews

<!-- TODO: Add UI screenshots (e.g., docs/preview-themes.png, docs/preview-settings.png) when captured. -->

### Bundled Theme Example — *Big Sur Graphic*

| Daytime (Light) | Nighttime (Dark) |
| :---: | :---: |
| <img src="themes/Big%20Sur%20Graphic/Big%20Sur%20Graphic_1.jpg" alt="Big Sur Graphic daytime wallpaper" width="420" /> | <img src="themes/Big%20Sur%20Graphic/Big%20Sur%20Graphic_2.jpg" alt="Big Sur Graphic nighttime wallpaper" width="420" /> |

## Features

- **Dual-Process Efficiency**: `DynamicWallpapers.exe` handles tray hosting, scheduling, and wallpaper application with zero graphics, DWM, DirectX, or IME static imports. `DynamicWallpapersUI.exe` launches lazily on demand and exits cleanly when closed to the tray, returning UI/GPU memory to zero.
- **Zero-Resident Power Saver (0 MB)**: In **Schedule** mode, replace the background tray daemon with two daily Windows Task Scheduler triggers (`_Day` / `_Night`) that run `DynamicWallpapers.exe --apply` once and exit immediately (**0 background processes, 0 MB RAM**).
- **Event-Driven Switching**: Switch by configurable **Day Start** / **Night Start** times (via `WaitableTimer`) or automatically follow the Windows app theme (via Registry `Personalize` watch + `WM_SETTINGCHANGE`), with zero idle polling loops.
- **Fast Logon Autostart**: Registers a zero-delay (`PT0S`) Task Scheduler `TASK_TRIGGER_LOGON` entry (`ExecutionTimeLimit=PT0S`, battery-safe) with automatic Registry `Run` fallback if restricted by group policy.
- **Material You & Apple Squircle UI**: Custom `dw_ui_kit` featuring OKLCH perceptual dynamic palettes across 7 accent schemes (**System**, **Classic Blue**, **Sage Green**, **Terracotta**, **Lavender**, **Sea Salt**, **Berry Pink**), pure achromatic dark surfaces (`R = G = B`), continuous-curvature corners, spring animations, and a dockable floating navigation bar (**Left / Right / Bottom**).
- **Windows 11 Materials & Smooth Windowing**: Supports **Acrylic** (default), **Mica**, and **Solid** window materials on Windows 11 (with Solid fallback on Windows 10), native `WM_NCCALCSIZE` frameless resizing, and reusable 32bpp premultiplied `CachedBuffer` compositing with SSE2 acceleration.
- **Theme Library & Drag-and-Drop Import**: Responsive card grid with async WIC split day/night thumbnails, hover rename/delete pills, drag-and-drop folder import, full Unicode/IME theme naming, WinDynamicDesktop `theme.json` compatibility, and safe deletion to the Windows Recycle Bin.
- **Bilingual UI & Custom Typography**: Instant switching between **System**, **简体中文**, and **English**, with independent Chinese and English font selection, font search, and live mixed-script preview.
- **Fullscreen & Manual Override Awareness**: Defers scheduled switches while fullscreen games or presentations are active (`SHQueryUserNotificationState`), preserves your Windows Personalization wallpaper fit mode, and respects manual external wallpaper changes.

## Installation

Download the latest release from [GitHub Releases](https://github.com/li-zheng-prog/dynamic-wallpapers/releases/latest):

| Package | Best For | Description |
| --- | --- | --- |
| [`DynamicWallpapersSetup.exe`](https://github.com/li-zheng-prog/dynamic-wallpapers/releases/latest/download/DynamicWallpapersSetup.exe) | Standard install | Self-contained bilingual installer (`简体中文` / `English`). Installs per-user to `%LOCALAPPDATA%\Programs\Dynamic Wallpapers` (no admin rights required), optionally adds shortcuts and Task Scheduler logon startup, and registers an Apps & Features uninstaller. |
| [`DynamicWallpapers-portable.exe`](https://github.com/li-zheng-prog/dynamic-wallpapers/releases/latest/download/DynamicWallpapers-portable.exe) | Single-file portable | Self-contained portable launcher. Unpacks `bin/` and `themes/` into a sibling `DynamicWallpapers-data\` folder (`bin\portable.mode`) on first run and stores all config, themes, and logs locally with zero `%APPDATA%` or Registry writes. |
| [`DynamicWallpapers-portable.zip`](https://github.com/li-zheng-prog/dynamic-wallpapers/releases/latest/download/DynamicWallpapers-portable.zip) | Portable archive | Pre-extracted portable folder with `DynamicWallpapers.exe`, `DynamicWallpapersUI.exe`, `portable.mode`, app icon, and bundled `themes/`. |

### Portable Directory Layout

Extract `DynamicWallpapers-portable.zip` into any writable folder and run `DynamicWallpapers.exe`:

```text
DynamicWallpapers-portable/
├── DynamicWallpapers.exe
├── DynamicWallpapersUI.exe
├── DynamicWallpapers-logo-v5.ico
├── portable.mode
└── themes/
    └── Big Sur Graphic/
        ├── theme.json
        ├── Big Sur Graphic_1.jpg
        └── Big Sur Graphic_2.jpg
```

When `portable.mode` is present beside the executables (empty to use the current folder, or containing a relative/absolute path such as `..`) or when `DW_PORTABLE_DIR` is set, `config.ini`, `window.ini`, diagnostic logs, and user-imported themes stay completely self-contained inside the portable data directory.

## Getting Started

1. **Select or add a theme**: Launch `DynamicWallpapers.exe`, choose a theme in **Themes**, click **Add Theme** to pair a light and dark image, or drag and drop a wallpaper folder directly onto the window.
2. **Choose a switch mode**: Open **Settings** from the floating navigation bar:
   - **Schedule**: Set **Day Start** and **Night Start** times (defaults: `06:00` and `18:00`).
   - **System**: Match the Windows light/dark app theme automatically.
3. **Personalize the UI**: Under **Settings**, adjust **Appearance** (`System` / `Light` / `Dark`), **Window Material** (`Solid` / `Mica` / `Acrylic`), **Language** (`System` / `中文` / `English`), **Color Palette**, **Typography**, and **Navigation Bar** position (`Left` / `Right` / `Bottom`).
4. **Configure background behavior**: Toggle **Auto-switch Wallpaper**, **Start with Windows**, **Minimize to Tray on Close**, or **Zero-Resident Power Saver (0 MB)** (available in **Schedule** mode).

> [!TIP]
> Wallpaper fit/positioning (Fill, Fit, Stretch, Tile, Center, Span) automatically follows your Windows settings under **Settings → Personalization → Background** instead of overwriting them.

### System Tray & Manual Wallpaper Behavior

- **System Tray**: Closing the window with **Minimize to Tray on Close** enabled exits `DynamicWallpapersUI.exe` while `DynamicWallpapers.exe` stays in the tray. Left-click the tray icon to reopen the UI; right-click for **Apply now**, **Appearance**, **Switch Mode**, **Auto-switch**, **Start with Windows**, and **Quit**.
- **External Change Protection**: Manually switching between the active theme's own day/night images keeps that theme selected. Switching to an unrelated wallpaper waits ~1 second to confirm stability and pauses automatic overrides (`NoTheme=1`) until you pick a theme again. Transient shell failures are retried up to 3 times with backoff.

## Themes & Configuration

### Theme Format

Each theme lives in its own folder containing wallpaper images (`.jpg`, `.jpeg`, `.png`, `.bmp` during theme scanning; `.webp` is also accepted in the **Add Theme** file picker) and an optional WinDynamicDesktop-compatible `theme.json`:

```json
{
  "imageFilename": "Big Sur Graphic_*.jpg",
  "imageCredits": "Apple",
  "dayImageList": [1],
  "nightImageList": [2]
}
```

- Supported `theme.json` fields: `imageFilename`, `displayName`, `dayImageList`, `nightImageList`, `sunriseImageList`, `sunsetImageList`.
- Without `theme.json`, the naturally sorted first image is used for daytime and the last image for nighttime.

### Data & Configuration Locations

| Mode | Settings (`config.ini`) | Bundled Themes | User-Imported Themes |
| --- | --- | --- | --- |
| **Installed** | `%APPDATA%\Dynamic Wallpapers\config.ini` | `<InstallDir>\themes\` | `<InstallDir>\themes\` if writable; otherwise `%APPDATA%\Dynamic Wallpapers\themes\` |
| **Portable** | `<PortableDataDir>\config.ini` | `<PortableDataDir>\themes\` | `<PortableDataDir>\themes\` |

## Architecture

| Component | Role | Key Implementation Details |
| --- | --- | --- |
| **`DynamicWallpapers.exe`** | Background Daemon, Tray Host & CLI | Pure Win32, zero-STL, `-fno-exceptions -fno-rtti` / `/GR- /EHs-c-`; uses `daemon_win32.h` with static imports limited to `KERNEL32.dll`, `USER32.dll`, and `ADVAPI32.dll`, lazy-loads `shell32`/`ole32`/`oleaut32`, and communicates with the UI over `WM_COPYDATA`. |
| **`DynamicWallpapersUI.exe`** | Lazy-Loaded Frontend | Links `dw_core` + `dw_ui_kit` + WIC thumbnail pipeline (`thumbs.cpp`). Hosts the `Themes` library, `Settings`, `Color` sub-page, `Typography` sub-page, and continuous-corner modal dialogs. |
| **`DynamicWallpapersSetup.exe` / `DynamicWallpapers-portable.exe`** | Packaging & Deployment | Embed both executables, shell icon, and bundled `themes/` as `RCDATA` resources via [`build/pack_setup.py`](build/pack_setup.py) (`ID 2000` manifest). |

<details>
<summary>Internal engineering &amp; startup details</summary>

- **3-DLL Daemon Import Boundary**: Verified in CI/test scripts (`build/build.ps1`, `build/test.ps1`) using `objdump`/`dumpbin`—`DynamicWallpapers.exe` forbids static imports from graphics, DWM, DirectX, WIC, COM, Shell, Task Scheduler, C++ runtime (`libstdc++`/`vcruntime`/`msvcp` in static builds), or `Imm32` (`ImmDisableIME(-1)` is called at entry so `MSCTF.dll` is never loaded).
- **Zero-Thread Idle Scheduler**: Uses a single `MsgWaitForMultipleObjectsEx` loop waiting on a `WaitableTimer` (Schedule mode) and a Registry `RegNotifyChangeKeyValue` event on `Personalize` (System mode).
- **On-Demand Wallpaper Worker**: Spawns a short-lived 64 KB stack worker thread only when calling `IDesktopWallpaper` COM (`Progman` `0x052C` cross-fade notification + `SystemParametersInfoW` fallback), then tears down the thread.
- **Efficiency Mode & Cold-Boot Fast Path**: Loads `config.ini` via single-`ReadFile` INI parsing, evaluates cached theme pairs against `HKCU\Control Panel\Desktop\WallPaper`, applies Windows 11 EcoQoS efficiency mode, trims idle Working Set (`SetProcessWorkingSetSizeEx`), and uses a pure BMP micro tray icon (zero WIC decoding in the daemon).

</details>

## CLI & Diagnostics

Run command-line flags against `DynamicWallpapers.exe` (or `DynamicWallpapers-portable.exe`, which forwards arguments to the extracted daemon):

```powershell
.\DynamicWallpapers.exe --show
.\DynamicWallpapers.exe "--set-theme=Big Sur Graphic"
.\DynamicWallpapers.exe --apply
```

### Daemon & Theme Commands

| Option | Behavior |
| --- | --- |
| `--show` | Launch or bring `DynamicWallpapersUI.exe` to the foreground. |
| `--apply` | Apply the current wallpaper once and exit immediately (used by Zero-Resident Power Saver tasks). |
| `--set-theme=<name>` | Select `<name>` and apply its wallpaper (notifies a running daemon via IPC if present). |
| `--add-theme=<folder>` | Import a theme folder non-interactively and select it (returns exit code `4` if a daemon instance is already running). |
| `--delete-theme=<name>` | Move a theme to the Windows Recycle Bin and exit (returns exit code `4` if a daemon instance is already running). |
| `--autostart`, `--background`, `--tray` | Start silently in the system tray without opening the UI window. |
| `--install-autostart`, `--remove-autostart`, `--migrate-autostart` | Register, remove, or migrate Windows logon startup configuration and exit. |
| `--uninstall` | Run the uninstaller cleanup flow. |

<details>
<summary>UI appearance flags, portable flags &amp; diagnostic environment variables</summary>

| Flag / Environment Variable | Target | Effect |
| --- | --- | --- |
| `--acrylic` / `--mica` / `--solid` (`--opaque`, `--no-acrylic`, `--self-glass`) | Daemon / UI | Override the Windows 11 window backdrop material on `DynamicWallpapersUI.exe`. |
| `--simulate-hour=<0..23>` | Daemon / UI | Override the current hour for testing schedule transitions. |
| `--hover-card=<index>` | Daemon / UI | Force hover state on a theme card index (UI layout/visual testing). |
| `--add-theme-ui=<folder>` | Daemon / UI | Open `DynamicWallpapersUI.exe` directly into the **Add Theme** dialog pre-filled with `<folder>`. |
| `--extract-only` | Portable EXE | Extract runtime files into `DynamicWallpapers-data\` and exit without launching the daemon. |
| `DW_PORTABLE_DIR=<path>` | Daemon / UI / Portable | Override the portable data directory location. |
| `--boot-bench` | Daemon | Run an isolated startup benchmark printing QPC stage timings (`dpi_mutex_ms`, `config_ms`, `window_ms`, `tray_ms`, `fastpath_ms`, `total_ms`) and exit. |
| `--boot-trace` / `DW_BOOT_TRACE=1` / `BootTrace=1` | Daemon | Write cold-boot diagnostic trace events to `boot-trace.log` (path overridable via `DW_BOOT_TRACE_PATH`). |
| `DW_FRAME_BENCH=1` | UI | Log `WM_PAINT` and `WM_SIZE` frame latency statistics on exit (optional output file via `DW_FRAME_BENCH_OUT=<path>`). |

</details>

## Building & Testing

### Prerequisites

- **OS**: Windows 10 or Windows 11 (x64)
- **Compiler**: [Visual Studio / Build Tools (x64 MSVC)](https://visualstudio.microsoft.com/) *(recommended default)* or [MinGW-w64](https://winlibs.com/) (`g++`, `windres`, `objdump`, default script path `D:\mingw64\bin`)
- **Build tools**: CMake `>= 3.21` and Ninja
- **Python**: Python 3 with Pillow (`python -m pip install Pillow`) for icon generation (`build/make_icon.py`) and resource packing (`build/pack_setup.py`)

### Build Release Artifacts

Build `DynamicWallpapers.exe`, `DynamicWallpapersUI.exe`, `DynamicWallpapersSetup.exe`, `DynamicWallpapers-portable.exe`, and `DynamicWallpapers-portable.zip` into `dist/`:

```powershell
python -m pip install Pillow
powershell -ExecutionPolicy Bypass -File build/build.ps1 -Toolchain msvc
```

Supported `-Toolchain` values in [`build/build.ps1`](build/build.ps1):
- `msvc` *(default)*: Self-contained MSVC x64 `/MT` build (zero VC++ Redistributable dependency).
- `msvc-md`: MSVC x64 linking `DynamicWallpapers.exe` with `/MD` for minimal daemon size (requires VC++ 2015–2022 Redistributable).
- `mingw`: Static MinGW-w64 build (also available via Git Bash: `bash build/build.sh`).

Standard [`CMakePresets.json`](CMakePresets.json) presets (`msvc-release`, `msvc-daemon-md`, `mingw-release`) are also provided for IDE and direct `cmake --preset` workflows.

> [!TIP]
> For optimal cold-boot performance at Windows logon, install to a pure-ASCII path on the system SSD (default `%LOCALAPPDATA%\Programs\Dynamic Wallpapers`). When distributing builds publicly, Authenticode-signing the release executables prevents Windows Defender heuristic cold-boot scanning delays.

### Run Regression Tests & Benchmarks

Run the full CMake + Ninja test suite, PE import table audit, 120-step resize/maximize `WM_PAINT` latency benchmark (`P95 < 6.0 ms`), and 5-run `--autostart --boot-bench` suite (`median < 30.0 ms`):

```powershell
powershell -ExecutionPolicy Bypass -File build/test.ps1 -Toolchain msvc
```

Pass `-Toolchain mingw` (with optional `-Compiler "C:\mingw64\bin\g++.exe"`) or `-Toolchain msvc-md` to verify other toolchains. All tests run in an isolated staging directory without modifying your real wallpaper, `config.ini`, or scheduled tasks.

<details>
<summary>Automated test targets (7 suites in <code>tests/</code>)</summary>

| Target | Coverage |
| --- | --- |
| `core_tests` | Single-`ReadFile` INI parsing (UTF-16 LE/BE, UTF-8, ANSI), `[TimeWall]` migration, `ResolveFastThemePair`, and `WM_COPYDATA` codec. |
| `m2_tests` | Task Scheduler COM registration (`PT0S` delay, `ExecutionTimeLimit=PT0S`, battery flags), legacy `Run` cleanup, Registry fallback, and live daemon `--boot-bench`. |
| `ui_kit_smoke` | OKLCH Material You palette neutrality (`R == G == B` dark surfaces), Apple Squircle geometry, QPC spring physics, font catalog, and GDI+ rendering smoke. |
| `m4_tests` | Frameless `WM_NCCALCSIZE` / `WM_NCHITTEST` invariants, 120-step resize + 10x maximize/restore latency benchmark (`WM_PAINT P95 < 6.0 ms`), dual-slot `ThumbLoader`, and `DynamicWallpapersUI.exe` `DW_FRAME_BENCH=1` IPC smoke. |
| `m6_tests` | Setup payload manifest validation, dual-process install detection, Task Scheduler setup logic, and uninstall cleanup command generation. |
| `startup_tests` | `WallpaperTracker` state machine, async generation guard, `ImmersiveColorSet` deduplication, delayed multi-monitor confirmation, external wallpaper protection, WIC thumbnails, localization, and Shell AUMID relaunch identity. |
| `ipc_autostart_tests` | Fast INI edge cases, theme cache consistency, bidirectional Daemon ↔ UI `WM_COPYDATA` IPC, Task Scheduler idempotency, `TextEditState` IME composition, `ThemeNameValid`, and `Settings` → `Palette` → `Fonts` sub-page regression. |

</details>

## Project Structure

| Path | Description |
| --- | --- |
| [`CMakeLists.txt`](CMakeLists.txt) | Root CMake build definition (`dw_core`, `dw_ui_kit`, `DynamicWallpapers`, `DynamicWallpapersUI`, `DynamicWallpapersSetup`, `DynamicWallpapersPortable`, and 7 test targets). |
| [`CMakePresets.json`](CMakePresets.json) | Configure and build presets (`msvc-release`, `msvc-daemon-md`, `mingw-release`). |
| [`src/`](src/) | Daemon (`daemon_main.cpp`, `daemon_win32.h`), shared core (`core.*`, `ipc.*`, `autostart.*`, `wallpaper_state.h`), and frontend UI (`ui_main.cpp`, `ui_app.*`, `ui_themes_page.cpp`, `ui_settings_page.cpp`, `ui_dialogs.*`, `thumbs.*`). |
| [`src/ui_kit/`](src/ui_kit/) | Custom UI design system (`apple_corners.h`, `material_theme.*`, `font_catalog.*`, `pixel_draw.*`, `pixel_dialog.*`, `spring_anim.h`). |
| [`setup/`](setup/) | Windows installer (`setup.cpp`, `setup_logic.h`) and single-file portable launcher (`portable_launcher.cpp`). |
| [`build/`](build/) | Build scripts (`build.ps1`, `build.sh`), icon & payload scripts (`make_icon.py`, `pack_setup.py`), and test runner (`test.ps1`). |
| [`tests/`](tests/) | Automated unit, integration, and latency benchmark suites. |
| [`themes/`](themes/) | Bundled sample dynamic wallpaper theme (`Big Sur Graphic`). |
| [`dist/`](dist/) | Packaged release artifacts (`DynamicWallpapersSetup.exe`, `DynamicWallpapers-portable.exe`, `DynamicWallpapers-portable.zip`, `DynamicWallpapers-portable/`). |

## Contributing

Contributions, bug reports, and pull requests are welcome! Before opening a PR, please run the full test and PE audit suite via `build/test.ps1` and verify that `DynamicWallpapers.exe` maintains its 3-DLL import boundary (`KERNEL32.dll`, `USER32.dll`, `ADVAPI32.dll`).

## License & Acknowledgments

- Source code is licensed under the [MIT License](LICENSE).
- Sample wallpaper images in `themes/Big Sur Graphic/` are copyrighted by Apple and included solely for demonstration and personal use; review applicable rights before redistributing installers containing third-party artwork.
- Inspired by [WinDynamicDesktop](https://github.com/t1m0thyj/WinDynamicDesktop) for the `theme.json` schema and Windows wallpaper transition approach.
