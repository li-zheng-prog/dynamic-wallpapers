param(
    [ValidateSet('mingw', 'msvc', 'msvc-md')]
    [string]$Toolchain = 'mingw',
    [string]$Compiler = 'D:\mingw64\bin\g++.exe',
    [switch]$KeepTemp
)
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path $PSScriptRoot -Parent
$toolchainDir = Split-Path $Compiler -Parent

function Import-VsDevEnv {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found.' }
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) { throw 'No Visual Studio installation with x64 C++ tools found.' }
    $vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
    $envLines = cmd.exe /d /c "call `"$vcvars`" >nul && set"
    if ($LASTEXITCODE -ne 0) { throw 'vcvars64.bat failed.' }
    foreach ($line in $envLines) {
        $eq = $line.IndexOf('=')
        if ($eq -gt 0) {
            [Environment]::SetEnvironmentVariable($line.Substring(0, $eq), $line.Substring($eq + 1), 'Process')
        }
    }
}

if ($Toolchain -eq 'msvc' -or $Toolchain -eq 'msvc-md') {
    Write-Host "==> Initializing Visual Studio x64 MSVC environment ($Toolchain)"
    Import-VsDevEnv
}

function Resolve-Tool([string]$Name) {
    $candidate = Join-Path $toolchainDir $Name
    if (Test-Path $candidate) { return $candidate }
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw "Required tool not found: $Name (checked $toolchainDir and PATH)"
}

$cmake   = Resolve-Tool 'cmake.exe'
$ninja   = Resolve-Tool 'ninja.exe'
$python  = (Get-Command python -ErrorAction Stop).Source
$objdump = $null
try { $objdump = Resolve-Tool 'objdump.exe' } catch {}

# Stage into a pure-ASCII, space-free temp directory because MinGW windres.exe fails on spaces/non-ASCII paths.
$tempBase = [IO.Path]::GetTempPath()
if ($tempBase -match '[\s\u0080-\uFFFF]') {
    foreach ($cand in @('D:\', "$env:SystemDrive\")) {
        if ($cand -and (Test-Path $cand)) { $tempBase = $cand; break }
    }
}
$testRoot = Join-Path $tempBase ('dw-tests-' + [guid]::NewGuid().ToString('N'))
$srcStage = Join-Path $testRoot 'src_tree'
$outDir   = Join-Path $testRoot 'out'

New-Item -ItemType Directory -Path `
    (Join-Path $srcStage 'src\ui_kit'), `
    (Join-Path $srcStage 'setup'), `
    (Join-Path $srcStage 'build'), `
    (Join-Path $srcStage 'tests'), `
    (Join-Path $srcStage 'themes'), `
    $outDir | Out-Null

try {
    Copy-Item (Join-Path $repoRoot 'CMakeLists.txt'), (Join-Path $repoRoot 'logo.png') $srcStage
    Copy-Item (Join-Path $repoRoot 'src\*.cpp'), (Join-Path $repoRoot 'src\*.h'), (Join-Path $repoRoot 'src\*.rc'), (Join-Path $repoRoot 'src\*.manifest') (Join-Path $srcStage 'src')
    Copy-Item (Join-Path $repoRoot 'src\ui_kit\*.cpp'), (Join-Path $repoRoot 'src\ui_kit\*.h') (Join-Path $srcStage 'src\ui_kit')
    Copy-Item (Join-Path $repoRoot 'setup\*.cpp'), (Join-Path $repoRoot 'setup\*.h'), (Join-Path $repoRoot 'setup\*.rc') (Join-Path $srcStage 'setup')
    Copy-Item (Join-Path $repoRoot 'build\make_icon.py'), (Join-Path $repoRoot 'build\pack_setup.py') (Join-Path $srcStage 'build')
    Copy-Item (Join-Path $repoRoot 'tests\*.cpp') (Join-Path $srcStage 'tests')
    Copy-Item (Join-Path $repoRoot 'themes\*') (Join-Path $srcStage 'themes') -Recurse

    Write-Host "==> Configuring CMake + Ninja ($Toolchain) in $testRoot"
    $cmakeArgs = @(
        '-S', $srcStage,
        '-B', $outDir,
        '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release',
        "-DCMAKE_MAKE_PROGRAM=$($ninja -replace '\\', '/')",
        "-DPython3_EXECUTABLE=$($python -replace '\\', '/')",
        '-DDW_BUILD_SETUP=OFF',
        '-DDW_BUILD_PORTABLE=OFF',
        '-DDW_BUILD_TESTS=ON'
    )
    if ($Toolchain -eq 'mingw') {
        $gxx     = Resolve-Tool (Split-Path $Compiler -Leaf)
        $windres = Resolve-Tool 'windres.exe'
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
    & $cmake @cmakeArgs
    if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }

    Write-Host '==> Building DynamicWallpapers, DynamicWallpapersUI, and 7 test suites'
    & $cmake --build $outDir --parallel
    if ($LASTEXITCODE -ne 0) { throw 'Test build failed.' }

    # 1. PE Import Table Audit on DynamicWallpapers.exe
    $daemonExe = Join-Path $outDir 'DynamicWallpapers.exe'
    $uiExe     = Join-Path $outDir 'DynamicWallpapersUI.exe'
    Write-Host '==> Auditing DynamicWallpapers.exe PE import table'
    if ($objdump) {
        $imports = & $objdump -p $daemonExe | Select-String -Pattern 'DLL Name:'
    } else {
        $dumpbin = Resolve-Tool 'dumpbin.exe'
        $imports = & $dumpbin /imports $daemonExe | Select-String -Pattern '\.dll\s*$'
    }
    if ($LASTEXITCODE -ne 0) { throw 'PE import audit failed.' }
    $imports | ForEach-Object { Write-Host $_.Line }
    $forbidden = 'gdi32|gdiplus|d2d1|d3d11|dxgi|dcomp|dwrite|dwmapi|windowscodecs|uxtheme|imm32|propsys|winmm|comctl32|shell32|ole32|oleaut32|taskschd'
    $bad = $imports | Where-Object { $_.Line -match $forbidden }
    if ($bad) {
        throw "Forbidden graphics/UI/COM/Shell DLL imported by DynamicWallpapers.exe: $($bad -join '; ')"
    }
    Write-Host ("    Binary sizes: Daemon={0} bytes, UI={1} bytes" -f (Get-Item $daemonExe).Length, (Get-Item $uiExe).Length)

    # 2. Run all 7 automated test suites sequentially
    $suites = @(
        'core_tests',
        'm2_tests',
        'ui_kit_smoke',
        'm4_tests',
        'm6_tests',
        'startup_tests',
        'ipc_autostart_tests'
    )
    foreach ($suite in $suites) {
        $exe = Join-Path $outDir "$suite.exe"
        Write-Host "==> Running $suite"
        & $exe
        if ($LASTEXITCODE -ne 0) {
            throw "Test suite '$suite' failed with exit code $LASTEXITCODE."
        }
    }

    # 3. 5-run --autostart --boot-bench benchmark
    Write-Host '==> Running 5x DynamicWallpapers.exe --autostart --boot-bench'
    $bootRuns = @()
    for ($i = 1; $i -le 5; $i++) {
        $line = (& $daemonExe --autostart --boot-bench | Out-String).Trim()
        if ($LASTEXITCODE -ne 0) {
            throw "boot-bench run $i failed with exit code $LASTEXITCODE"
        }
        if ($line -notmatch 'total_ms=([0-9]+\.[0-9]+)') {
            throw "Unexpected boot-bench output on run ${i}: $line"
        }
        $ms = [double]$Matches[1]
        $bootRuns += [PSCustomObject]@{ Run = $i; TotalMs = $ms; Line = $line }
        Write-Host "    Run ${i}: $line"
    }
    $sorted = $bootRuns | Sort-Object TotalMs
    $minMs = $sorted[0].TotalMs
    $medRun = $sorted[2]
    $maxMs = $sorted[4].TotalMs
    Write-Host ("BENCH: --autostart --boot-bench (5 runs) min={0:F3} ms median={1:F3} ms max={2:F3} ms" -f $minMs, $medRun.TotalMs, $maxMs)
    Write-Host ("       Median breakdown: {0}" -f $medRun.Line)
    if ($medRun.TotalMs -ge 30.0) {
        throw ("Boot bench median {0:F3} ms exceeded 30.0 ms threshold" -f $medRun.TotalMs)
    }

    Write-Host 'ALL 7 TEST SUITES, PE AUDIT, AND BENCHMARKS PASSED (100%).'
} finally {
    if (-not $KeepTemp -and (Test-Path $testRoot)) {
        Remove-Item -Path $testRoot -Recurse -Force -ErrorAction SilentlyContinue
    } elseif ($KeepTemp) {
        Write-Host "Test artifacts kept at: $testRoot"
    }
}
