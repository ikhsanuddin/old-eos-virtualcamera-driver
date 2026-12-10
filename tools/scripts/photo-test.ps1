# Takes photos through WinRT MediaCapture, the way an app would, then saves them and prints their size.
#   -Flash Off/On/Auto sets the flash first, -LowLag uses LowLagPhotoCapture (with -Shots and -PrepareWait),
#   -WithPreview keeps a frame reader running during the shot to check the preview survives it.
param([string]$Out = "$PSScriptRoot\winrt-photo.jpg", [ValidateSet('Off', 'On', 'Auto', 'Keep')][string]$Flash = 'Keep', [switch]$LowLag, [int]$PrepareWait = 8, [int]$Shots = 1, [switch]$WithPreview)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Runtime.WindowsRuntime, System.Drawing
$m = [System.WindowsRuntimeSystemExtensions].GetMethods()
$asTaskOp = ($m | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
$asTaskAct = ($m | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncAction' })[0]
function Unwrap($e) { while ($e.InnerException) { $e = $e.InnerException }; "{0} (0x{1:X8})" -f $e.Message.Trim(), $e.HResult }
function Await($op, [type]$t, $ms = 10000) { $task = $asTaskOp.MakeGenericMethod($t).Invoke($null, @($op)); try { if (-not $task.Wait($ms)) { throw 'timeout' } } catch { throw (Unwrap $_.Exception) }; $task.Result }
function AwaitAction($a, $ms = 10000) { $task = $asTaskAct.Invoke($null, @($a)); try { if (-not $task.Wait($ms)) { throw 'timeout' } } catch { throw (Unwrap $_.Exception) } }
[Windows.Devices.Enumeration.DeviceInformation, Windows.Devices.Enumeration, ContentType = WindowsRuntime] | Out-Null
[Windows.Media.Capture.MediaCapture, Windows.Media.Capture, ContentType = WindowsRuntime] | Out-Null
[Windows.Media.MediaProperties.ImageEncodingProperties, Windows.Media.MediaProperties, ContentType = WindowsRuntime] | Out-Null
[Windows.Storage.Streams.InMemoryRandomAccessStream, Windows.Storage.Streams, ContentType = WindowsRuntime] | Out-Null
[Windows.Storage.Streams.DataReader, Windows.Storage.Streams, ContentType = WindowsRuntime] | Out-Null

$devs = Await ([Windows.Devices.Enumeration.DeviceInformation]::FindAllAsync([Windows.Devices.Enumeration.DeviceClass]::VideoCapture)) ([Windows.Devices.Enumeration.DeviceInformationCollection])
$d = $devs | Where-Object Name -like '*EOS*' | Select-Object -First 1
$s = New-Object Windows.Media.Capture.MediaCaptureInitializationSettings
$s.VideoDeviceId = $d.Id
$s.StreamingCaptureMode = [Windows.Media.Capture.StreamingCaptureMode]::Video
$s.MemoryPreference = [Windows.Media.Capture.MediaCaptureMemoryPreference]::Cpu
$mc = New-Object Windows.Media.Capture.MediaCapture
AwaitAction ($mc.InitializeAsync($s))
$cs = $mc.MediaCaptureSettings
"PhotoCaptureSource=$($cs.PhotoCaptureSource) ConcurrentRecordAndPhoto=$($cs.ConcurrentRecordAndPhotoSupported)"
$v = $mc.VideoDeviceController
$photoProps = $v.GetAvailableMediaStreamProperties([Windows.Media.Capture.MediaStreamType]::Photo)
"Photo stream formats: " + (($photoProps | ForEach-Object { "$($_.Subtype) $($_.Width)x$($_.Height)" }) -join ', ')
$f = $v.FlashControl
"FlashControl supported=$($f.Supported) enabled=$($f.Enabled) auto=$($f.Auto) redEye=$($f.RedEyeReductionSupported)"
if ($Flash -ne 'Keep' -and $f.Supported) {
    try { $f.Enabled = ($Flash -ne 'Off'); $f.Auto = ($Flash -eq 'Auto'); "Flash set to $Flash -> enabled=$($f.Enabled) auto=$($f.Auto)" } catch { "Flash set failed: $(Unwrap $_.Exception)" }
}
if ($LowLag) {
    [Windows.Media.Capture.LowLagPhotoCapture, Windows.Media.Capture, ContentType = WindowsRuntime] | Out-Null
    [Windows.Media.Capture.CapturedPhoto, Windows.Media.Capture, ContentType = WindowsRuntime] | Out-Null
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $ll = Await ($mc.PrepareLowLagPhotoCaptureAsync([Windows.Media.MediaProperties.ImageEncodingProperties]::CreateJpeg())) ([Windows.Media.Capture.LowLagPhotoCapture])
    "$(Get-Date -f HH:mm:ss.fff) LowLag prepared in $($sw.ElapsedMilliseconds) ms; waiting $PrepareWait s before the shot"
    Start-Sleep -Seconds $PrepareWait
    for ($i = 1; $i -le $Shots; $i++) {
        $sw.Restart(); "$(Get-Date -f HH:mm:ss.fff) shot $i"
        try {
            $cp = Await ($ll.CaptureAsync()) ([Windows.Media.Capture.CapturedPhoto]) 90000
            $fr = $cp.Frame
            "shot $i OK in $([int]$sw.Elapsed.TotalSeconds) s: $($fr.Width)x$($fr.Height), $($fr.Size) bytes"
            $reader = New-Object Windows.Storage.Streams.DataReader($fr.GetInputStreamAt(0))
            $n = Await ($reader.LoadAsync([uint32]$fr.Size)) ([uint32])
            $bytes = New-Object byte[] $n; $reader.ReadBytes($bytes)
            [IO.File]::WriteAllBytes(($Out -replace '\.jpg$', "-ll$i.jpg"), $bytes)
        } catch { "shot $i FAILED after $([int]$sw.Elapsed.TotalSeconds) s: $_" }
    }
    try { AwaitAction ($ll.FinishAsync()) } catch {}
    $mc.Dispose(); return
}
$reader = $null
function Count-Frames([double]$seconds, $op) {
    $seen = @{}; $t = [Diagnostics.Stopwatch]::StartNew()
    while ($t.Elapsed.TotalSeconds -lt $seconds) {
        if ($op -and $op.IsCompleted) { break }
        $fr = $reader.TryAcquireLatestFrame(); if ($fr) { $seen["$($fr.SystemRelativeTime)"] = 1 }
        Start-Sleep -Milliseconds 15
    }
    "{0} frames in {1:N1} s" -f $seen.Count, $t.Elapsed.TotalSeconds
}
if ($WithPreview) {
    [Windows.Media.Capture.Frames.MediaFrameReader, Windows.Media.Capture, ContentType = WindowsRuntime] | Out-Null
    $src = $null
    foreach ($kv in $mc.FrameSources) { "frame source $($kv.Key): $($kv.Value.Info.MediaStreamType) $($kv.Value.Info.SourceKind)"; if (-not $src -and $kv.Value.Info.MediaStreamType -ne 'Photo') { $src = $kv.Value } }
    $reader = Await ($mc.CreateFrameReaderAsync($src, 'NV12')) ([Windows.Media.Capture.Frames.MediaFrameReader])
    $st = Await ($reader.StartAsync()) ([Windows.Media.Capture.Frames.MediaFrameReaderStartStatus])
    "preview reader: $st ($($src.CurrentFormat.VideoFormat.Width)x$($src.CurrentFormat.VideoFormat.Height))"
    Start-Sleep -Seconds 4
    "preview before photo: " + (Count-Frames 3)
}
$stream = New-Object Windows.Storage.Streams.InMemoryRandomAccessStream
$sw = [Diagnostics.Stopwatch]::StartNew()
if ($WithPreview) {
    $op = $asTaskAct.Invoke($null, @($mc.CapturePhotoToStreamAsync([Windows.Media.MediaProperties.ImageEncodingProperties]::CreateJpeg(), $stream)))
    "preview during photo: " + (Count-Frames 90 $op)
    "photo task: $($op.Status) after $([int]$sw.Elapsed.TotalSeconds) s, $($stream.Size) bytes"
    if ($op.IsFaulted) { "error: " + (Unwrap $op.Exception) }
    Start-Sleep -Seconds 2
    "preview after photo: " + (Count-Frames 3)
    if ($stream.Size -gt 0) {
        $rd = New-Object Windows.Storage.Streams.DataReader($stream.GetInputStreamAt(0))
        $n = Await ($rd.LoadAsync([uint32]$stream.Size)) ([uint32]); $bytes = New-Object byte[] $n; $rd.ReadBytes($bytes)
        [IO.File]::WriteAllBytes($Out, $bytes); $img = [Drawing.Image]::FromFile($Out); "saved $Out ($($img.Width)x$($img.Height))"; $img.Dispose()
    }
    AwaitAction ($reader.StopAsync()); $mc.Dispose(); return
}
try {
    AwaitAction ($mc.CapturePhotoToStreamAsync([Windows.Media.MediaProperties.ImageEncodingProperties]::CreateJpeg(), $stream)) 90000
    "CapturePhotoToStreamAsync OK in $([int]$sw.Elapsed.TotalSeconds) s, $($stream.Size) bytes"
    $stream.Seek(0)
    $reader = New-Object Windows.Storage.Streams.DataReader($stream.GetInputStreamAt(0))
    $n = Await ($reader.LoadAsync([uint32]$stream.Size)) ([uint32])
    $bytes = New-Object byte[] $n; $reader.ReadBytes($bytes)
    [IO.File]::WriteAllBytes($Out, $bytes)
    $img = [Drawing.Image]::FromFile($Out); "saved $Out ($($img.Width)x$($img.Height))"; $img.Dispose()
} catch { "CapturePhotoToStreamAsync FAILED after $([int]$sw.Elapsed.TotalSeconds) s: $_" }
$mc.Dispose()
