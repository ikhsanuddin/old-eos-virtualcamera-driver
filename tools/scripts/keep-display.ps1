param([int]$Seconds = 300)
# Turns the display on and keeps it on (ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED) for a while.
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class Exec { [DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint f); }
'@
[Exec]::SetThreadExecutionState([uint32]2147483651) | Out-Null
Start-Sleep -Seconds $Seconds
[Exec]::SetThreadExecutionState([uint32]2147483648) | Out-Null
