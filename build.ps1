# Builds Canon Old EOS Camera Driver (x64) with Visual Studio 2022 or its Build Tools (needs the C++ workload, which
# includes CMake and Ninja). vswhere finds the installation; -VsRoot overrides it.
param(
    [ValidateSet('Release', 'Debug')] [string]$Config = 'Release',
    [switch]$Clean,
    [string]$VsRoot,
    [switch]$Installer   # also build the setup exe (needs Inno Setup 6)
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$build = Join-Path $root "out\build-$Config"
if (-not $VsRoot) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $VsRoot = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
    }
    if (-not $VsRoot) { throw 'No Visual Studio 2022 with the C++ tools found. Install it or pass -VsRoot.' }
}
$vcvars = Join-Path $VsRoot 'VC\Auxiliary\Build\vcvars64.bat'
$cmakeDir = Join-Path $VsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake'
if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found at $vcvars" }
if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }

$cmake = Join-Path $cmakeDir 'CMake\bin\cmake.exe'
$ninja = Join-Path $cmakeDir 'Ninja\ninja.exe'
$env:PATH = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer;$env:PATH"
$cmd = "call `"$vcvars`" >nul 2>nul && `"$cmake`" -S `"$root`" -B `"$build`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninja`" -DCMAKE_BUILD_TYPE=$Config && `"$cmake`" --build `"$build`" 2>&1"
$ErrorActionPreference = 'Continue'
cmd.exe /c $cmd
$code = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
if ($code -ne 0) { throw "Build failed ($code)" }
Write-Host "Build OK: $build"

if ($Installer) {
    $iscc = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
        "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $iscc) { throw 'Inno Setup 6 not found. Install it with: winget install JRSoftware.InnoSetup' }
    & $iscc /Q "/DBuildDir=$build" (Join-Path $root 'installer\CanonOldEosCamera.iss')
    if ($LASTEXITCODE -ne 0) { throw "Installer build failed ($LASTEXITCODE)" }
    Write-Host "Installer: $(Get-ChildItem (Join-Path $root 'out\installer\*.exe') | Sort-Object LastWriteTime | Select-Object -Last 1)"
}
