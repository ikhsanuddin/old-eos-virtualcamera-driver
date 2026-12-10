param([string]$DeviceLike = 'USB\VID_04A9&*', [string]$NameLike = '*EOS*')
# Power-cycles the USB port a device is plugged into (IOCTL_USB_HUB_CYCLE_PORT on its parent hub):
# the device drops off the bus and re-enumerates, like unplugging and replugging the cable. Needs admin.
$ErrorActionPreference = 'Stop'
Add-Type @'
using System; using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles;
public static class UsbCycle {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern SafeFileHandle CreateFileW(string name, uint access, uint share, IntPtr sa, uint disp, uint flags, IntPtr tmpl);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool DeviceIoControl(SafeFileHandle h, uint code, byte[] inBuf, int inSize, byte[] outBuf, int outSize, out int returned, IntPtr ov);
    public static string Cycle(string hubPath, uint port) {
        using (var h = CreateFileW(hubPath, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero)) {
            if (h.IsInvalid) return "open failed, error " + Marshal.GetLastWin32Error();
            var buf = new byte[8]; BitConverter.GetBytes(port).CopyTo(buf, 0);   // USB_CYCLE_PORT_PARAMS { ConnectionIndex, StatusReturned }
            int ret;
            bool ok = DeviceIoControl(h, 0x220444, buf, 8, buf, 8, out ret, IntPtr.Zero); // IOCTL_USB_HUB_CYCLE_PORT
            return ok ? "cycled port " + port + ", status " + BitConverter.ToUInt32(buf, 4) : "ioctl failed, error " + Marshal.GetLastWin32Error();
        }
    }
}
'@
$dev = Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like $DeviceLike -and $_.FriendlyName -like $NameLike } | Select-Object -First 1
if (-not $dev) { throw "device $DeviceLike not present" }
$parent = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName DEVPKEY_Device_Parent).Data
$port = [uint32](Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName DEVPKEY_Device_Address).Data
$hubPath = '\\?\' + ($parent -replace '\\', '#') + '#{f18a0e88-c30c-11d0-8815-00a0c906bed8}'
"device $($dev.FriendlyName) on $parent port $port"
[UsbCycle]::Cycle($hubPath, $port)
