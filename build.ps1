# Builds the plugin on Windows using Visual Studio's own copy of CMake.
# The plugin's names come from CMakeLists.txt (set by new-plugin.ps1).
#
#   .\build.cmd            Release build: what you want for playing (same as -Release)
#   .\build.cmd -Debug     Debug build: quicker to compile, but Dinyth then uses many times
#                          the CPU. Only for hunting bugs
#   .\build.cmd -Clean     delete the Builds folder first, then build
#   .\build.cmd -Test      build and run the test suite (Waveform can stay open)
#
# Local builds copy the .vst3 into ..\VST3 (D:\Plugin\VST3).
# Quit Waveform before rebuilding, or the copy can fail (the plugin file is in use).
param([switch]$Release, [switch]$Debug, [switch]$Clean, [switch]$Test)

$ErrorActionPreference = "Stop"
$config   = if ($Debug) { "Debug" } else { "Release" }
$root     = $PSScriptRoot
$buildDir = Join-Path $root "Builds"

$cmakeLists  = Get-Content (Join-Path $root "CMakeLists.txt") -Raw
$projectName = [regex]::Match($cmakeLists, 'set\(PROJECT_NAME "([^"]+)"\)').Groups[1].Value
$productName = [regex]::Match($cmakeLists, 'set\(PRODUCT_NAME "([^"]+)"\)').Groups[1].Value

# Waveform keeps the plugin file locked while it's running, which makes the final copy fail
# (the tests don't touch the plugin file, so they don't mind)
$waveform = Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -like "Waveform*" }
if ($waveform -and -not $Test) {
    Write-Host "Waveform is still running. Quit it fully, then build again." -ForegroundColor Yellow
    Write-Host "(It keeps $productName's file locked, so the new build can't be copied in.)"
    exit 1
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "Visual Studio isn't installed." }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "Visual Studio's C++ tools aren't installed." }
$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (-not (Test-Path $cmake)) { throw "Visual Studio's CMake tools aren't installed." }

if ($Clean -and (Test-Path $buildDir)) {
    Write-Host "Removing the old Builds folder..."
    Remove-Item $buildDir -Recurse -Force
}

$started = Get-Date
& $cmake --version | Select-Object -First 1

Write-Host "`nConfiguring..." -ForegroundColor Cyan
& $cmake -S $root -B $buildDir -A x64
if ($LASTEXITCODE -ne 0) { throw "Configure failed." }

if ($Test) {
    Write-Host "`nBuilding the tests ($config)..." -ForegroundColor Cyan
    & $cmake --build $buildDir --config $config --parallel --target Tests
    if ($LASTEXITCODE -ne 0) { throw "Building the tests failed." }

    Write-Host "`nRunning the tests..." -ForegroundColor Cyan
    $testsExe = Join-Path $buildDir "$config\Tests.exe"
    & $testsExe
    $result = $LASTEXITCODE
    $mins = [math]::Round(((Get-Date) - $started).TotalMinutes, 1)
    if ($result -eq 0) { Write-Host "`nAll tests passed ($mins min)." -ForegroundColor Green }
    else { Write-Host "`nSome tests failed: paste the FAILED parts above into the chat." -ForegroundColor Yellow }
    exit $result
}

Write-Host "`nBuilding ($config)..." -ForegroundColor Cyan
& $cmake --build $buildDir --config $config --parallel --target "$($projectName)_VST3" "$($projectName)_Standalone"
if ($LASTEXITCODE -ne 0) { throw "Build failed." }

$vst3 = Join-Path (Split-Path $root -Parent) "VST3\$productName.vst3"
$mins = [math]::Round(((Get-Date) - $started).TotalMinutes, 1)
Write-Host "`nDone in $mins min." -ForegroundColor Green
Write-Host "VST3: $vst3"
