param([string]$Like = '*EOS*', [switch]$DryRun)
# Points Windows Camera's remembered camera (LocalState\SensorService\id in its settings.dat) at another camera.
# Windows Camera must be closed. A backup of settings.dat is kept next to this script.
$ErrorActionPreference = 'Stop'
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class RawReg {
    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)] public static extern int RegOpenKeyExW(IntPtr hKey, string sub, int opts, int sam, out IntPtr result);
    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)] public static extern int RegQueryValueExW(IntPtr hKey, string name, IntPtr reserved, out int type, byte[] data, ref int size);
    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)] public static extern int RegSetValueExW(IntPtr hKey, string name, int reserved, int type, byte[] data, int size);
    [DllImport("advapi32.dll")] public static extern int RegCloseKey(IntPtr hKey);
}
'@
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$m = [System.WindowsRuntimeSystemExtensions].GetMethods()
$asTaskOp = ($m | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
[Windows.Devices.Enumeration.DeviceInformation, Windows.Devices.Enumeration, ContentType = WindowsRuntime] | Out-Null
$t = $asTaskOp.MakeGenericMethod([Windows.Devices.Enumeration.DeviceInformationCollection]).Invoke($null, @([Windows.Devices.Enumeration.DeviceInformation]::FindAllAsync([Windows.Devices.Enumeration.DeviceClass]::VideoCapture))); $t.Wait(10000) | Out-Null
$dev = $t.Result | Where-Object { $_.Name -like $Like } | Select-Object -First 1
if (-not $dev) { throw "no camera like $Like" }
"target: $($dev.Name)"

if (Get-Process WindowsCamera -EA SilentlyContinue) { throw 'close Windows Camera first' }
$file = "$env:LOCALAPPDATA\Packages\Microsoft.WindowsCamera_8wekyb3d8bbwe\Settings\settings.dat"
$backup = Join-Path $PSScriptRoot ("settings.dat.bak-" + (Get-Date -f 'yyyyMMdd-HHmmss'))
Copy-Item $file $backup
"backup: $backup"
reg load 'HKU\WinCamEdit' $file | Out-Null
try {
    $HKU = [IntPtr]::new([long]-2147483645) # HKEY_USERS (0x80000003, sign-extended)
    $key = [IntPtr]::Zero
    $rc = [RawReg]::RegOpenKeyExW($HKU, 'WinCamEdit\LocalState\SensorService', 0, 0x20019 -bor 0x0002, [ref]$key)
    if ($rc -ne 0) { throw "open key failed $rc" }
    $type = 0; $size = 0
    [RawReg]::RegQueryValueExW($key, 'id', [IntPtr]::Zero, [ref]$type, $null, [ref]$size) | Out-Null
    $data = New-Object byte[] $size
    [RawReg]::RegQueryValueExW($key, 'id', [IntPtr]::Zero, [ref]$type, $data, [ref]$size) | Out-Null
    $old = [Text.Encoding]::Unicode.GetString($data, 0, $size - 10)
    "type 0x{0:X}, old id: {1}" -f $type, $old
    $stamp = [BitConverter]::GetBytes([DateTime]::UtcNow.ToFileTimeUtc())
    $new = [Text.Encoding]::Unicode.GetBytes($dev.Id + [char]0) + $stamp
    if ($DryRun) { 'dry run: not written' }
    else {
        $rc = [RawReg]::RegSetValueExW($key, 'id', 0, $type, $new, $new.Length)
        "write: $rc; new id: $($dev.Id)"
        # The remembered camera name, if present, follows the id.
        $nsize = 0; $ntype = 0
        if ([RawReg]::RegQueryValueExW($key, 'name', [IntPtr]::Zero, [ref]$ntype, $null, [ref]$nsize) -eq 0) {
            $nb = [Text.Encoding]::Unicode.GetBytes($dev.Name + [char]0) + $stamp
            "name write: $([RawReg]::RegSetValueExW($key, 'name', 0, $ntype, $nb, $nb.Length))"
        }
    }
    [RawReg]::RegCloseKey($key) | Out-Null
}
finally {
    [gc]::Collect(); [gc]::WaitForPendingFinalizers()
    reg unload 'HKU\WinCamEdit' | Out-Null
}
