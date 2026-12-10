# Try MediaCapture initialization the way Windows Camera does, one variation at a time.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$m = [System.WindowsRuntimeSystemExtensions].GetMethods()
$asTaskOp = ($m | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
$asTaskAct = ($m | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncAction' })[0]
function Unwrap($e) { while ($e.InnerException) { $e = $e.InnerException }; "{0} (0x{1:X8})" -f $e.Message.Trim(), $e.HResult }
function Await($op, [type]$t, $ms = 15000) { $task = $asTaskOp.MakeGenericMethod($t).Invoke($null, @($op)); try { if (-not $task.Wait($ms)) { throw 'timeout' } } catch { throw (Unwrap $_.Exception) }; $task.Result }
function AwaitAction($a, $ms = 15000) { $task = $asTaskAct.Invoke($null, @($a)); try { if (-not $task.Wait($ms)) { throw 'timeout' } } catch { throw (Unwrap $_.Exception) } }
[Windows.Devices.Enumeration.DeviceInformation, Windows.Devices.Enumeration, ContentType = WindowsRuntime] | Out-Null
[Windows.Media.Capture.MediaCapture, Windows.Media.Capture, ContentType = WindowsRuntime] | Out-Null
[Windows.Media.MediaProperties.ImageEncodingProperties, Windows.Media.MediaProperties, ContentType = WindowsRuntime] | Out-Null

$devs = Await ([Windows.Devices.Enumeration.DeviceInformation]::FindAllAsync([Windows.Devices.Enumeration.DeviceClass]::VideoCapture)) ([Windows.Devices.Enumeration.DeviceInformationCollection])
$d = $devs | Where-Object Name -like '*EOS*' | Select-Object -First 1
"device: $($d.Name)"
"IsVideoProfileSupported: $([Windows.Media.Capture.MediaCapture]::IsVideoProfileSupported($d.Id))"
$profiles = [Windows.Media.Capture.MediaCapture]::FindAllVideoProfiles($d.Id)
foreach ($p in $profiles) {
    "profile $($p.Id): record " + (($p.SupportedRecordMediaDescription | ForEach-Object { "$($_.Width)x$($_.Height)@$($_.FrameRate) $($_.Subtype)" }) -join ', ') +
    " | preview " + (($p.SupportedPreviewMediaDescription | ForEach-Object { "$($_.Width)x$($_.Height)@$($_.FrameRate)" }) -join ', ') +
    " | photo " + (($p.SupportedPhotoMediaDescription | ForEach-Object { "$($_.Width)x$($_.Height) $($_.Subtype)" }) -join ', ') +
    " | concurrency $($p.GetConcurrency().Count)"
}
foreach ($k in 'VideoRecording', 'HighQualityPhoto', 'BalancedVideoAndPhoto', 'VideoConferencing', 'PhotoSequence') {
    $kp = [Windows.Media.Capture.MediaCapture]::FindKnownVideoProfiles($d.Id, [Windows.Media.Capture.KnownVideoProfile]$k)
    "known $k : $($kp.Count)"
}

function Try-Init($label, [scriptblock]$configure) {
    $s = New-Object Windows.Media.Capture.MediaCaptureInitializationSettings
    $s.VideoDeviceId = $d.Id
    & $configure $s
    $mc = New-Object Windows.Media.Capture.MediaCapture
    $sw = [Diagnostics.Stopwatch]::StartNew()
    try {
        AwaitAction ($mc.InitializeAsync($s))
        $v = $mc.VideoDeviceController
        $prev = $v.GetAvailableMediaStreamProperties([Windows.Media.Capture.MediaStreamType]::VideoPreview).Count
        $photo = $v.GetAvailableMediaStreamProperties([Windows.Media.Capture.MediaStreamType]::Photo).Count
        $ll = Await ($mc.PrepareLowLagPhotoCaptureAsync([Windows.Media.MediaProperties.ImageEncodingProperties]::CreateJpeg())) ([Windows.Media.Capture.LowLagPhotoCapture])
        AwaitAction ($ll.FinishAsync())
        "{0,-34} OK ({1} ms) preview types {2}, photo types {3}, photoSource {4}" -f $label, $sw.ElapsedMilliseconds, $prev, $photo, $mc.MediaCaptureSettings.PhotoCaptureSource
    } catch { "{0,-34} FAILED after {1} ms: {2}" -f $label, $sw.ElapsedMilliseconds, $_ }
    $mc.Dispose()
}

Try-Init 'video, cpu (baseline)' { param($s) $s.StreamingCaptureMode = 'Video'; $s.MemoryPreference = 'Cpu' }
Try-Init 'audio+video' { param($s) $s.StreamingCaptureMode = 'AudioAndVideo' }
Try-Init 'video, auto memory' { param($s) $s.StreamingCaptureMode = 'Video'; $s.MemoryPreference = 'Auto' }
Try-Init 'video, exclusive, photoSource auto' { param($s) $s.StreamingCaptureMode = 'Video'; $s.SharingMode = 'ExclusiveControl'; $s.PhotoCaptureSource = 'Auto' }
Try-Init 'video, photoSource VideoPreview' { param($s) $s.StreamingCaptureMode = 'Video'; $s.PhotoCaptureSource = 'VideoPreview' }
if ($profiles.Count) { Try-Init 'video, profile[0]' { param($s) $s.StreamingCaptureMode = 'Video'; $s.VideoProfile = $profiles[0] } }
if ($profiles.Count) { Try-Init 'a+v, exclusive, profile[0], auto' { param($s) $s.StreamingCaptureMode = 'AudioAndVideo'; $s.SharingMode = 'ExclusiveControl'; $s.VideoProfile = $profiles[0]; $s.PhotoCaptureSource = 'Auto' } }
