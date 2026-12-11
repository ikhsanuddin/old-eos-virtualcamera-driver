# Builds Canon Old EOS Camera Driver (x64) with Visual Studio 2022 or its Build Tools (needs the C++ workload, which
# includes CMake and Ninja). vswhere finds the installation; -VsRoot overrides it.
#
# The tray app, the virtual camera and the test tools build with CMake. The control panel is a WinUI 3 app and builds
# with MSBuild; its NuGet packages (listed in src\panel\packages.config) are downloaded into out\packages the first
# time, so the first build needs an internet connection.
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

# Control panel: fetch the NuGet packages it needs, build it, then copy it to $build\panel without the build leftovers.
$packages = Join-Path $root 'out\packages'
[xml]$packageList = Get-Content (Join-Path $root 'src\panel\packages.config')
Add-Type -AssemblyName System.IO.Compression.FileSystem
$ProgressPreference = 'SilentlyContinue'
foreach ($p in $packageList.packages.package) {
    $dir = Join-Path $packages "$($p.id).$($p.version)"
    if (Test-Path $dir) { continue }
    $id = $p.id.ToLowerInvariant(); $ver = $p.version.ToLowerInvariant()
    $nupkg = Join-Path $packages "$id.$ver.nupkg"
    New-Item -ItemType Directory -Force $packages | Out-Null
    Write-Host "Downloading $($p.id) $($p.version)"
    Invoke-WebRequest "https://api.nuget.org/v3-flatcontainer/$id/$ver/$id.$ver.nupkg" -OutFile $nupkg -UseBasicParsing
    [System.IO.Compression.ZipFile]::ExtractToDirectory($nupkg, $dir)
    Remove-Item $nupkg
}
$panelBuild = Join-Path $root "out\panel-$Config"
$project = Join-Path $root 'src\panel\CanonOldEosCameraPanel.vcxproj'
$cmd = "call `"$vcvars`" >nul 2>nul && msbuild `"$project`" -nologo -v:m -nodeReuse:false -p:Configuration=$Config -p:Platform=x64 `"-p:PanelBuildDir=$panelBuild`" 2>&1"
$ErrorActionPreference = 'Continue'
cmd.exe /c $cmd | Where-Object { $_ -notmatch 'Processing WinMD|warning CS1668' }
$code = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
if ($code -ne 0) { throw "Control panel build failed ($code)" }
$panelOut = Join-Path $build 'panel'
robocopy (Join-Path $panelBuild 'bin') $panelOut /MIR /NJH /NJS /NFL /NDL /NP /XF *.pdb *.ilk *.lib *.exp *.winmd | Out-Null
if ($LASTEXITCODE -ge 8) { throw "Copying the control panel failed ($LASTEXITCODE)" }
# The Windows App SDK runtime in the panel folder comes under Microsoft's license, so its terms travel with it.
$wasdk = $packageList.packages.package | Where-Object { $_.id -eq 'Microsoft.WindowsAppSDK' }
$wasdkDir = Join-Path $packages "$($wasdk.id).$($wasdk.version)"
Copy-Item (Join-Path $wasdkDir 'license.txt') (Join-Path $panelOut 'WindowsAppSDK-LICENSE.txt')
Copy-Item (Join-Path $wasdkDir 'NOTICE.txt') (Join-Path $panelOut 'WindowsAppSDK-NOTICE.txt')
Write-Host "Build OK: $build"

if ($Installer) {
    $iscc = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
        "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $iscc) { throw 'Inno Setup 6 not found. Install it with: winget install JRSoftware.InnoSetup' }
    & $iscc /Q "/DBuildDir=$build" (Join-Path $root 'installer\CanonOldEosCamera.iss')
    if ($LASTEXITCODE -ne 0) { throw "Installer build failed ($LASTEXITCODE)" }
    Write-Host "Installer: $(Get-ChildItem (Join-Path $root 'out\installer\*.exe') | Sort-Object LastWriteTime | Select-Object -Last 1)"
}
