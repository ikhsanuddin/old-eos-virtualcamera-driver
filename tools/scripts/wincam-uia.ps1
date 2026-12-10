param([string]$Invoke, [switch]$List, [string]$Shot)
# Inspect / drive the Windows Camera app through UI Automation; optional screen grab of its window rect.
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing, System.Windows.Forms
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class Fg { [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h); [DllImport("user32.dll")] public static extern bool SetProcessDPIAware(); }
'@
[Fg]::SetProcessDPIAware() | Out-Null
$root = [Windows.Automation.AutomationElement]::RootElement
$cond = New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::NameProperty, 'Camera')
$win = $root.FindFirst([Windows.Automation.TreeScope]::Children, $cond)
if (-not $win) { 'Camera window not found'; exit 1 }
$all = $win.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition)
if ($List) {
    $rows = foreach ($e in $all) { $c = $e.Current; if ($c.Name -or $c.AutomationId) { '{0} | {1} | {2}' -f $c.ControlType.ProgrammaticName, $c.Name, $c.AutomationId } }
    $rows | Select-Object -First 80
}
if ($Invoke) {
    $target = $null
    foreach ($e in $all) {
        $c = $e.Current
        if (($c.Name -like $Invoke -or $c.AutomationId -like $Invoke) -and $c.ControlType.ProgrammaticName -match 'Button|ListItem|MenuItem|RadioButton|CheckBox') { $target = $e; break }
    }
    if (-not $target) { "element '$Invoke' not found" } else {
        $pat = $null
        if ($target.TryGetCurrentPattern([Windows.Automation.InvokePattern]::Pattern, [ref]$pat)) { $pat.Invoke(); "invoked '$($target.Current.Name)'" }
        elseif ($target.TryGetCurrentPattern([Windows.Automation.TogglePattern]::Pattern, [ref]$pat)) { $pat.Toggle(); "toggled '$($target.Current.Name)'" }
        elseif ($target.TryGetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern, [ref]$pat)) { $pat.Select(); "selected '$($target.Current.Name)'" }
        else { "no invoke pattern on '$($target.Current.Name)'" }
    }
}
if ($Shot) {
    [Fg]::SetForegroundWindow([IntPtr]$win.Current.NativeWindowHandle) | Out-Null
    Start-Sleep -Milliseconds 800
    $r = $win.Current.BoundingRectangle
    $bmp = New-Object Drawing.Bitmap ([int]$r.Width), ([int]$r.Height)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen([int]$r.X, [int]$r.Y, 0, 0, $bmp.Size)
    $g.Dispose(); $bmp.Save($Shot, [Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    "saved $Shot"
}
