cmake_minimum_required(VERSION 3.21)
project(DynamicWallpapers VERSION 3.0.0 LANGUAGES CXX RC)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Dynamic Wallpapers requires an x64 Windows toolchain.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_compile_definitions(
  UNICODE
  _UNICODE
  NOMINMAX
  WINVER=0x0A00
  _WIN32_WINNT=0x0A00
  NTDDI_VERSION=0x0A000000
)

option(DW_BUILD_SETUP "Build DynamicWallpapersSetup installer" ON)
option(DW_BUILD_PORTABLE "Build single-file DynamicWallpapers-portable.exe" ON)
option(DW_BUILD_TESTS "Build unit and integration test executables" ON)
option(DW_DAEMON_MSVC_MD "Link DynamicWallpapers daemon with /MD (shared system UCRT) under MSVC" OFF)
set(DW_GENERATED_RES_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated_res"
    CACHE PATH "Directory for generated app.ico and logo_ui.png")

if(MINGW)
  string(APPEND CMAKE_RC_FLAGS " --codepage=65001")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# ----------------------------------------------------------------------------
# Generated icons & title-bar mark (shared across Daemon, UI, and Setup)
# ----------------------------------------------------------------------------
set(DW_APP_ICO "${DW_GENERATED_RES_DIR}/app.ico")
set(DW_DAEMON_TRAY_ICO "${DW_GENERATED_RES_DIR}/daemon_tray.ico")
set(DW_LOGO_UI_PNG "${DW_GENERATED_RES_DIR}/logo_ui.png")

add_custom_command(
  OUTPUT "${DW_APP_ICO}" "${DW_DAEMON_TRAY_ICO}" "${DW_LOGO_UI_PNG}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${DW_GENERATED_RES_DIR}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/build/make_icon.py"
          "${DW_APP_ICO}" "${CMAKE_CURRENT_SOURCE_DIR}/logo.png"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/build/make_icon.py"
          "${CMAKE_CURRENT_SOURCE_DIR}/logo.png"
  COMMENT "Generating app.ico, daemon_tray.ico, and logo_ui.png from logo.png"
  VERBATIM
)
add_custom_target(dw_icons DEPENDS "${DW_APP_ICO}" "${DW_DAEMON_TRAY_ICO}" "${DW_LOGO_UI_PNG}")

# ----------------------------------------------------------------------------
# 1. dw_core (Zero-graphics shared core: config, themes, IPC, Task Scheduler)
# ----------------------------------------------------------------------------
add_library(dw_core STATIC
  src/core.cpp
  src/ipc.cpp
  src/autostart.cpp
)
target_include_directories(dw_core PUBLIC src)
target_link_libraries(dw_core PUBLIC
  ole32
  oleaut32
  uuid
  taskschd
  user32
  shell32
  advapi32
)

# ----------------------------------------------------------------------------
# 2. dw_ui_kit (Material You OKLCH, Apple Squircle, CachedBuffer, FontCatalog)
# ----------------------------------------------------------------------------
add_library(dw_ui_kit STATIC
  src/ui_kit/material_theme.cpp
  src/ui_kit/font_catalog.cpp
  src/ui_kit/pixel_draw.cpp
  src/ui_kit/pixel_dialog.cpp
)
target_include_directories(dw_ui_kit PUBLIC src)
target_link_libraries(dw_ui_kit PUBLIC
  gdi32
  gdiplus
  dwmapi
  dwrite
  uxtheme
  ole32
  uuid
  user32
  advapi32
)

# ----------------------------------------------------------------------------
# 3. DynamicWallpapers (Pure Win32 zero-STL ultra-slim daemon / tray / CLI host)
# ----------------------------------------------------------------------------
set_source_files_properties(src/daemon.rc PROPERTIES
  OBJECT_DEPENDS "${DW_DAEMON_TRAY_ICO}"
)
add_executable(DynamicWallpapers WIN32
  src/daemon_main.cpp
  src/daemon.rc
)
add_dependencies(DynamicWallpapers dw_icons)
target_include_directories(DynamicWallpapers PRIVATE src "${DW_GENERATED_RES_DIR}")
target_link_libraries(DynamicWallpapers PRIVATE
  kernel32
  user32
  advapi32
)

# ----------------------------------------------------------------------------
# 4. DynamicWallpapersUI (Lazy-loaded Material You + CachedBuffer frontend)
# ----------------------------------------------------------------------------
set_source_files_properties(src/app.rc PROPERTIES
  OBJECT_DEPENDS "${DW_APP_ICO};${DW_LOGO_UI_PNG}"
)
add_executable(DynamicWallpapersUI WIN32
  src/ui_main.cpp
  src/ui_app.cpp
  src/ui_themes_page.cpp
  src/ui_settings_page.cpp
  src/ui_dialogs.cpp
  src/thumbs.cpp
  src/app.rc
)
add_dependencies(DynamicWallpapersUI dw_icons)
target_include_directories(DynamicWallpapersUI PRIVATE src "${DW_GENERATED_RES_DIR}")
target_link_libraries(DynamicWallpapersUI PRIVATE
  dw_core
  dw_ui_kit
  windowscodecs
  imm32
  propsys
  shlwapi
  comctl32
)

# ----------------------------------------------------------------------------
# Toolchain flags (MinGW-w64 & MSVC)
# ----------------------------------------------------------------------------
if(MINGW)
  target_compile_options(dw_core PRIVATE
    -Wall -Wextra -Wpedantic
    $<$<CONFIG:Release>:-O2;-ffunction-sections;-fdata-sections>
  )
  target_compile_options(dw_ui_kit PRIVATE
    -Wall -Wextra -Wpedantic
    $<$<CONFIG:Release>:-O2;-ffunction-sections;-fdata-sections>
  )
  target_compile_options(DynamicWallpapers PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic;-fno-exceptions;-fno-rtti;-fno-threadsafe-statics;$<$<CONFIG:Release>:-Os;-ffunction-sections;-fdata-sections>>
  )
  target_link_options(DynamicWallpapers PRIVATE
    -municode
    -static
    $<$<CONFIG:Release>:-s;-Wl,--gc-sections>
  )
  target_compile_options(DynamicWallpapersUI PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic;$<$<CONFIG:Release>:-O2;-ffunction-sections;-fdata-sections>>
  )
  target_link_options(DynamicWallpapersUI PRIVATE
    -municode
    -static
    $<$<CONFIG:Release>:-s;-Wl,--gc-sections>
  )
elseif(MSVC)
  target_compile_options(dw_core PRIVATE /utf-8 /W4 $<$<CONFIG:Release>:/O2;/Gy>)
  target_compile_options(dw_ui_kit PRIVATE /utf-8 /W4 $<$<CONFIG:Release>:/O2;/Gy>)
  target_compile_options(DynamicWallpapers PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/GR-;/EHs-c-;$<$<CONFIG:Release>:/O1;/Os;/Gy;/GL>>
  )
  target_link_options(DynamicWallpapers PRIVATE
    $<$<CONFIG:Release>:/LTCG;/OPT:REF;/OPT:ICF>
  )
  if(DW_DAEMON_MSVC_MD)
    set_property(TARGET DynamicWallpapers PROPERTY
      MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  endif()
  target_compile_options(DynamicWallpapersUI PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;$<$<CONFIG:Release>:/O2;/Gy>>)
  target_link_options(DynamicWallpapersUI PRIVATE $<$<CONFIG:Release>:/OPT:REF;/OPT:ICF>)
endif()

# ----------------------------------------------------------------------------
# 5. Shared Embedded Payload + DynamicWallpapersSetup + DynamicWallpapers-portable
# ----------------------------------------------------------------------------
if(DW_BUILD_SETUP OR DW_BUILD_PORTABLE)
  set(DW_SETUP_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/setup_gen")
  set(DW_PAYLOAD_RC "${DW_SETUP_GEN_DIR}/payload.rc")
  set(DW_PAYLOAD_MANIFEST "${DW_SETUP_GEN_DIR}/payload_manifest.txt")

  file(MAKE_DIRECTORY "${DW_SETUP_GEN_DIR}")
  file(GLOB_RECURSE DW_THEME_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/themes/*")

  add_custom_command(
    OUTPUT "${DW_PAYLOAD_RC}" "${DW_PAYLOAD_MANIFEST}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/build/pack_setup.py"
            --out "${DW_SETUP_GEN_DIR}"
            --app "$<TARGET_FILE:DynamicWallpapers>"
            --app "$<TARGET_FILE:DynamicWallpapersUI>"
            --themes "${CMAKE_CURRENT_SOURCE_DIR}/themes"
            --shell-icon "${DW_APP_ICO}"
            --shell-icon-name "DynamicWallpapers-logo-v5.ico"
    DEPENDS DynamicWallpapers
            DynamicWallpapersUI
            dw_icons
            "${CMAKE_CURRENT_SOURCE_DIR}/build/pack_setup.py"
            "${DW_APP_ICO}"
            ${DW_THEME_FILES}
    COMMENT "Packing dual-process installer and single-file portable payload"
    VERBATIM
  )
  add_custom_target(dw_setup_payload DEPENDS "${DW_PAYLOAD_RC}" "${DW_PAYLOAD_MANIFEST}")
endif()

if(DW_BUILD_SETUP)
  set(DW_SETUP_BUNDLE_RC "${DW_SETUP_GEN_DIR}/setup_bundle.rc")
  file(WRITE "${DW_SETUP_BUNDLE_RC}"
    "/* Generated by CMakeLists.txt; combines setup.rc and payload.rc. */\n"
    "#include \"setup.rc\"\n"
    "#include \"payload.rc\"\n"
  )

  set_source_files_properties("${DW_SETUP_BUNDLE_RC}" PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/setup/setup.rc;${DW_PAYLOAD_RC};${DW_PAYLOAD_MANIFEST};${DW_APP_ICO};${DW_LOGO_UI_PNG}"
  )

  add_executable(DynamicWallpapersSetup WIN32
    setup/setup.cpp
    src/gfx.cpp
    src/ui.cpp
    "${DW_SETUP_BUNDLE_RC}"
  )
  add_dependencies(DynamicWallpapersSetup dw_icons dw_setup_payload)
  target_include_directories(DynamicWallpapersSetup PRIVATE
    src
    setup
    "${DW_GENERATED_RES_DIR}"
    "${DW_SETUP_GEN_DIR}"
  )
  target_link_libraries(DynamicWallpapersSetup PRIVATE
    dw_core
    d2d1
    dwrite
    d3d11
    dxgi
    dxguid
    dcomp
    dwmapi
    windowscodecs
    shlwapi
    gdi32
    propsys
    comctl32
    winmm
  )
  if(MINGW)
    target_compile_options(DynamicWallpapersSetup PRIVATE
      $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wno-unknown-pragmas;$<$<CONFIG:Release>:-O2;-ffunction-sections;-fdata-sections>>
    )
    target_link_options(DynamicWallpapersSetup PRIVATE
      -municode
      -static
      $<$<CONFIG:Release>:-s;-Wl,--gc-sections>
    )
  elseif(MSVC)
    target_compile_options(DynamicWallpapersSetup PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W3;$<$<CONFIG:Release>:/O2;/Gy>>)
    target_link_options(DynamicWallpapersSetup PRIVATE $<$<CONFIG:Release>:/OPT:REF;/OPT:ICF>)
  endif()
endif()

if(DW_BUILD_PORTABLE)
  set(DW_PORTABLE_BUNDLE_RC "${DW_SETUP_GEN_DIR}/portable_bundle.rc")
  file(WRITE "${DW_PORTABLE_BUNDLE_RC}"
    "/* Generated by CMakeLists.txt; combines portable.rc and payload.rc. */\n"
    "#include \"portable.rc\"\n"
    "#include \"payload.rc\"\n"
  )

  set_source_files_properties("${DW_PORTABLE_BUNDLE_RC}" PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/setup/portable.rc;${DW_PAYLOAD_RC};${DW_PAYLOAD_MANIFEST};${DW_APP_ICO}"
  )

  add_executable(DynamicWallpapersPortable WIN32
    setup/portable_launcher.cpp
    "${DW_PORTABLE_BUNDLE_RC}"
  )
  set_target_properties(DynamicWallpapersPortable PROPERTIES
    OUTPUT_NAME "DynamicWallpapers-portable"
  )
  add_dependencies(DynamicWallpapersPortable dw_icons dw_setup_payload)
  target_include_directories(DynamicWallpapersPortable PRIVATE
    src
    setup
    "${DW_GENERATED_RES_DIR}"
    "${DW_SETUP_GEN_DIR}"
  )
  target_link_libraries(DynamicWallpapersPortable PRIVATE
    kernel32
    user32
    advapi32
  )
  if(MINGW)
    target_compile_options(DynamicWallpapersPortable PRIVATE
      $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic;-fno-exceptions;-fno-rtti;-fno-threadsafe-statics;$<$<CONFIG:Release>:-Os;-ffunction-sections;-fdata-sections>>
    )
    target_link_options(DynamicWallpapersPortable PRIVATE
      -municode
      -static
      $<$<CONFIG:Release>:-s;-Wl,--gc-sections>
    )
  elseif(MSVC)
    target_compile_options(DynamicWallpapersPortable PRIVATE
      $<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/GR-;/EHs-c-;$<$<CONFIG:Release>:/O1;/Os;/Gy;/GL>>
    )
    target_link_options(DynamicWallpapersPortable PRIVATE
      $<$<CONFIG:Release>:/LTCG;/OPT:REF;/OPT:ICF>
    )
  endif()
endif()

# ----------------------------------------------------------------------------
# 6. Automated Test Targets (compile-checked; run separately via ctest)
# ----------------------------------------------------------------------------
if(DW_BUILD_TESTS)
  include(CTest)

  add_executable(core_tests tests/core_tests.cpp)
  target_link_libraries(core_tests PRIVATE dw_core)

  add_executable(m2_tests tests/m2_tests.cpp)
  target_link_libraries(m2_tests PRIVATE dw_core)

  add_executable(ui_kit_smoke tests/ui_kit_smoke.cpp)
  target_link_libraries(ui_kit_smoke PRIVATE dw_ui_kit)

  add_executable(m4_tests
    tests/m4_tests.cpp
    src/ui_app.cpp
    src/ui_themes_page.cpp
    src/ui_settings_page.cpp
    src/ui_dialogs.cpp
    src/thumbs.cpp
  )
  target_link_libraries(m4_tests PRIVATE
    dw_core
    dw_ui_kit
    windowscodecs
    imm32
    propsys
    shlwapi
    comctl32
  )

  add_executable(m6_tests tests/m6_tests.cpp)
  target_include_directories(m6_tests PRIVATE src setup)
  target_link_libraries(m6_tests PRIVATE dw_core)

  add_executable(startup_tests
    tests/startup_tests.cpp
    src/thumbs.cpp
  )
  target_link_libraries(startup_tests PRIVATE
    dw_core
    windowscodecs
    propsys
    shlwapi
    comctl32
    gdi32
  )

  add_executable(ipc_autostart_tests
    tests/ipc_autostart_tests.cpp
    src/ui_app.cpp
    src/ui_themes_page.cpp
    src/ui_settings_page.cpp
    src/ui_dialogs.cpp
    src/thumbs.cpp
  )
  target_link_libraries(ipc_autostart_tests PRIVATE
    dw_core
    dw_ui_kit
    windowscodecs
    imm32
    propsys
    shlwapi
    comctl32
  )

  foreach(_t IN ITEMS core_tests m2_tests ui_kit_smoke m4_tests m6_tests startup_tests ipc_autostart_tests)
    if(MINGW)
      target_compile_options(${_t} PRIVATE -Wall -Wextra -Wpedantic)
      target_link_options(${_t} PRIVATE -static)
    elseif(MSVC)
      target_compile_options(${_t} PRIVATE /utf-8 /W4)
    endif()
    add_test(NAME ${_t} COMMAND ${_t})
  endforeach()

  if(MINGW)
    target_compile_options(startup_tests PRIVATE -Wno-unused-function)
  endif()
endif()
