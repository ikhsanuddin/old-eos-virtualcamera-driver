param([ValidateSet('enable', 'disable', 'resume')][string]$Action = 'enable')
# Toggle PLM debug mode (no suspension) for the Windows Camera package, for testing only.
Add-Type @'
using System; using System.Runtime.InteropServices;
[ComImport, Guid("F27C3930-8029-4AD1-94E3-3DBA417810C1"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IPackageDebugSettings {
    int EnableDebugging([MarshalAs(UnmanagedType.LPWStr)] string packageFullName, [MarshalAs(UnmanagedType.LPWStr)] string debuggerCommandLine, IntPtr environment);
    int DisableDebugging([MarshalAs(UnmanagedType.LPWStr)] string packageFullName);
    int Suspend([MarshalAs(UnmanagedType.LPWStr)] string packageFullName);
    int Resume([MarshalAs(UnmanagedType.LPWStr)] string packageFullName);
}
[ComImport, Guid("B1AEC16F-2383-4852-B0E9-8F0B1DC66B4D")] public class PackageDebugSettings { }
public static class Plm {
    public static int Do(string action, string pkg) {
        var s = (IPackageDebugSettings)new PackageDebugSettings();
        if (action == "enable") { int hr = s.EnableDebugging(pkg, null, IntPtr.Zero); s.Resume(pkg); return hr; }
        if (action == "disable") return s.DisableDebugging(pkg);
        return s.Resume(pkg);
    }
}
'@
$pkg = (Get-AppxPackage Microsoft.WindowsCamera).PackageFullName
'{0} {1}: 0x{2:X8}' -f $Action, $pkg, [Plm]::Do($Action, $pkg)
