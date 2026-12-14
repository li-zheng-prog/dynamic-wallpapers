param(
    [ValidateSet('mingw', 'msvc', 'msvc-md')]
    [string]$Toolchain = 'msvc',
    [string]$MingwBin = 'D:\mingw64\bin',
    [switch]$BuildTests,
    [switch]$KeepStage
)
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path $PSScriptRoot -Parent
$distDir  = Join-Path $repoRoot 'dist'

function Import-VsDevEnv {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found; install Visual Studio Build Tools or use -Toolchain mingw.' }
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) { throw 'No Visual Studio installation with x64 C++ tools found.' }
    $vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found at $vcvars" }
    $envLines = cmd.exe /d /c "call `"$vcvars`" >nul && set"
    if ($LASTEXITCODE -ne 0) { throw 'vcvars64.bat failed.' }
    foreach ($line in $envLines) {
        $eq = $line.IndexOf('=')
        if ($eq -gt 0) {
            $k = $line.Substring(0, $eq)
            $v = $line.Substring($eq + 1)
            [Environment]::SetEnvironmentVariable($k, $v, 'Process')
        }
    }
}

function Resolve-Tool([string]$Name, [string]$PreferredDir = '') {
    if ($PreferredDir) {
        $cand = Join-Path $PreferredDir $Name
        if (Test-Path $cand) { return $cand }
    }
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw "Required tool not found: $Name"
}

if ($Toolchain -eq 'msvc' -or $Toolchain -eq 'msvc-md') {
    Write-Host "==> Initializing Visual Studio x64 MSVC environment ($Toolchain)"
    Import-VsDevEnv
}

$cmake  = Resolve-Tool 'cmake.exe' $MingwBin
$ninja  = Resolve-Tool 'ninja.exe' $MingwBin
$python = (Get-Command python -ErrorAction Stop).Source

# Stage into a pure-ASCII, space-free temp directory for consistent RC compilation.
$stageBase = [IO.Path]::GetTempPath()
if ($stageBase -match '[\s\u0080-\uFFFF]') {
    foreach ($cand in @('D:\', "$env:SystemDrive\")) {
        if ($cand -and (Test-Path $cand)) { $stageBase = $cand; break }
    }
}
$stageRoot = Join-Path $stageBase ('dw-build-' + $Toolchain + '-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
$srcStage  = Join-Path $stageRoot 'src_tree'
$outDir    = Join-Path $stageRoot 'out'

New-Item -ItemType Directory -Path `
    (Join-Path $srcStage 'src\ui_kit'), `
    (Join-Path $srcStage 'setup'), `
    (Join-Path $srcStage 'build'), `
    (Join-Path $srcStage 'tests'), `
    (Join-Path $srcStage 'themes'), `
    $outDir, $distDir -Force | Out-Null

try {
    Copy-Item (Join-Path $repoRoot 'CMakeLists.txt'), (Join-Path $repoRoot 'logo.png') $srcStage
    Copy-Item (Join-Path $repoRoot 'src\*.cpp'), (Join-Path $repoRoot 'src\*.h'), (Join-Path $repoRoot 'src\*.rc'), (Join-Path $repoRoot 'src\*.manifest') (Join-Path $srcStage 'src')
    Copy-Item (Join-Path $repoRoot 'src\ui_kit\*.cpp'), (Join-Path $repoRoot 'src\ui_kit\*.h') (Join-Path $srcStage 'src\ui_kit')
    Copy-Item (Join-Path $repoRoot 'setup\*.cpp'), (Join-Path $repoRoot 'setup\*.h'), (Join-Path $repoRoot 'setup\*.rc') (Join-Path $srcStage 'setup')
    Copy-Item (Join-Path $repoRoot 'build\make_icon.py'), (Join-Path $repoRoot 'build\pack_setup.py') (Join-Path $srcStage 'build')
    Copy-Item (Join-Path $repoRoot 'themes\*') (Join-Path $srcStage 'themes') -Recurse
    if ($BuildTests) {
        Copy-Item (Join-Path $repoRoot 'tests\*.cpp') (Join-Path $srcStage 'tests')
    }

    $cmakeArgs = @(
        '-S', $srcStage,
        '-B', $outDir,
        '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release',
        "-DCMAKE_MAKE_PROGRAM=$($ninja -replace '\\', '/')",
        "-DPython3_EXECUTABLE=$($python -replace '\\', '/')",
        '-DDW_BUILD_SETUP=ON',
        '-DDW_BUILD_PORTABLE=ON',
        "-DDW_BUILD_TESTS=$(if ($BuildTests) { 'ON' } else { 'OFF' })"
    )

    if ($Toolchain -eq 'mingw') {
        $gxx     = Resolve-Tool 'g++.exe' $MingwBin
        $windres = Resolve-Tool 'windres.exe' $MingwBin
        $cmakeArgs += @(
            "-DCMAKE_CXX_COMPILER=$($gxx -replace '\\', '/')",
            "-DCMAKE_RC_COMPILER=$($windres -replace '\\', '/')"
        )
    } else {
        $cl = Resolve-Tool 'cl.exe'
        $cmakeArgs += @(
            "-DCMAKE_CXX_COMPILER=$($cl -replace '\\', '/')",
            "-DDW_DAEMON_MSVC_MD=$(if ($Toolchain -eq 'msvc-md') { 'ON' } else { 'OFF' })"
        )
    }

    Write-Host "==> Configuring CMake + Ninja ($Toolchain) in $stageRoot"
    & $cmake @cmakeArgs
    if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }

    Write-Host '==> Building DynamicWallpapers, DynamicWallpapersUI, DynamicWallpapersSetup, DynamicWallpapers-portable'
    & $cmake --build $outDir --parallel
    if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }

    $daemonExe   = Join-Path $outDir 'DynamicWallpapers.exe'
    $uiExe       = Join-Path $outDir 'DynamicWallpapersUI.exe'
    $setupExe    = Join-Path $outDir 'DynamicWallpapersSetup.exe'
    $portableExe = Join-Path $outDir 'DynamicWallpapers-portable.exe'
    $appIco      = Join-Path $outDir 'generated_res\app.ico'

    # PE Import Table Audit on DynamicWallpapers.exe (works with objdump or dumpbin)
    Write-Host '==> Auditing DynamicWallpapers.exe PE import table'
    $objdump = $null
    try { $objdump = Resolve-Tool 'objdump.exe' $MingwBin } catch {}
    $importLines = @()
    if ($objdump) {
        $importLines = (& $objdump -p $daemonExe | Select-String -Pattern 'DLL Name:') | ForEach-Object { $_.Line.Trim() }
    } else {
        $dumpbin = Resolve-Tool 'dumpbin.exe'
        $importLines = (& $dumpbin /imports $daemonExe | Select-String -Pattern '\.dll\s*$') | ForEach-Object { $_.Line.Trim() }
    }
    $importLines | ForEach-Object { Write-Host "    $_" }
    $forbidden = 'gdi32|gdiplus|d2d1|d3d11|dxgi|dcomp|dwrite|dwmapi|windowscodecs|uxtheme|imm32|propsys|winmm|comctl32|shell32|ole32|oleaut32|taskschd|libstdc|libwinpthread'
    $bad = $importLines | Where-Object { $_ -match $forbidden }
    if ($bad) {
        throw "Forbidden DLL imported by DynamicWallpapers.exe: $($bad -join '; ')"
    }
    if ($Toolchain -ne 'msvc-md') {
        $vcrtBad = $importLines | Where-Object { $_ -match 'vcruntime|msvcp' }
        if ($vcrtBad) {
            throw "Non-self-contained VC++ runtime DLL imported by DynamicWallpapers.exe: $($vcrtBad -join '; ')"
        }
    }

    # Package dist/
    $portableDir = Join-Path $distDir 'DynamicWallpapers-portable'
    $portableZip = Join-Path $distDir 'DynamicWallpapers-portable.zip'
    if (Test-Path $portableDir) { Remove-Item $portableDir -Recurse -Force }
    if (Test-Path $portableZip) { Remove-Item $portableZip -Force }
    New-Item -ItemType Directory -Path (Join-Path $portableDir 'themes') | Out-Null

    Copy-Item $daemonExe (Join-Path $portableDir 'DynamicWallpapers.exe') -Force
    Copy-Item $uiExe (Join-Path $portableDir 'DynamicWallpapersUI.exe') -Force
    Copy-Item $appIco (Join-Path $portableDir 'DynamicWallpapers-logo-v5.ico') -Force
    [IO.File]::WriteAllText((Join-Path $portableDir 'portable.mode'), '')
    Copy-Item (Join-Path $repoRoot 'themes\*') (Join-Path $portableDir 'themes') -Recurse -Force

    & $python -c "import os, sys, zipfile
src, dst = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(dst, 'w', compression=zipfile.ZIP_DEFLATED) as zf:
    for r, _d, fs in os.walk(src):
        for fn in sorted(fs):
            full = os.path.join(r, fn)
            zf.write(full, os.path.relpath(full, os.path.dirname(src)))" $portableDir $portableZip
    if ($LASTEXITCODE -ne 0) { throw 'Zip packaging failed.' }

    Copy-Item $setupExe (Join-Path $distDir 'DynamicWallpapersSetup.exe') -Force
    Copy-Item $portableExe (Join-Path $distDir 'DynamicWallpapers-portable.exe') -Force

    Write-Host ''
    Write-Host "==> Build complete ($Toolchain)"
    Get-Item `
        (Join-Path $portableDir 'DynamicWallpapers.exe'), `
        (Join-Path $portableDir 'DynamicWallpapersUI.exe'), `
        (Join-Path $distDir 'DynamicWallpapersSetup.exe'), `
        (Join-Path $distDir 'DynamicWallpapers-portable.exe'), `
        $portableZip | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
} finally {
    if (-not $KeepStage -and (Test-Path $stageRoot)) {
        Remove-Item $stageRoot -Recurse -Force -ErrorAction SilentlyContinue
    } elseif ($KeepStage) {
        Write-Host "Build staging kept at: $stageRoot"
    }
}
