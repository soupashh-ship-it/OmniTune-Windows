# Captures a running OmniTune client area to native PNG with Windows Graphics Capture.
# The companion native helper disables cursor capture and encodes the BGRA frame directly through WIC.
param(
    [Parameter(Mandatory = $true)]
    [string] $OutputPath,

    [string] $ProcessName = 'OmniTune',
    [int] $ProcessId = 0,
    [int] $ClientWidth = 0,
    [int] $ClientHeight = 0,
    [switch] $Activate,
    [string] $CaptureExecutable
)

$ErrorActionPreference = 'Stop'
if ([IO.Path]::GetExtension($OutputPath) -ine '.png') { throw 'OutputPath must use the .png extension.' }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class OmniTuneWgcCaptureNative
{
    [StructLayout(LayoutKind.Sequential)]
    public struct Rect { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    public struct Point { public int X, Y; }

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool GetClientRect(IntPtr hwnd, out Rect rect);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool ClientToScreen(IntPtr hwnd, ref Point point);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool GetWindowRect(IntPtr hwnd, out Rect rect);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern uint GetDpiForWindow(IntPtr hwnd);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool SetWindowPos(IntPtr hwnd, IntPtr insertAfter, int x, int y, int width, int height, uint flags);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool ShowWindow(IntPtr hwnd, int command);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool IsWindowVisible(IntPtr hwnd);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool IsIconic(IntPtr hwnd);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern IntPtr GetForegroundWindow();

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool SetForegroundWindow(IntPtr hwnd);

    [DllImport("dwmapi.dll")]
    public static extern int DwmFlush();
}
'@

$process = if ($ProcessId -gt 0) {
    Get-Process -Id $ProcessId
} else {
    Get-Process -Name $ProcessName | Where-Object MainWindowHandle | Select-Object -First 1
}
if (-not $process -or $process.MainWindowHandle -eq [IntPtr]::Zero) {
    throw "Could not find a visible main window for process '$ProcessName'."
}

$hwnd = $process.MainWindowHandle
if ([OmniTuneWgcCaptureNative]::IsIconic($hwnd)) {
    [void][OmniTuneWgcCaptureNative]::ShowWindow($hwnd, 9) # SW_RESTORE
}
if ($Activate) {
    [void][OmniTuneWgcCaptureNative]::SetForegroundWindow($hwnd)
    Start-Sleep -Milliseconds 250
}

$dpi = [OmniTuneWgcCaptureNative]::GetDpiForWindow($hwnd)
if ($dpi -eq 0) { throw 'GetDpiForWindow returned zero.' }
if ($ClientWidth -gt 0 -or $ClientHeight -gt 0) {
    if ($ClientWidth -le 0 -or $ClientHeight -le 0) {
        throw 'Set both ClientWidth and ClientHeight when requesting a specific client size.'
    }
    $flags = 0x0004 -bor 0x0010 # SWP_NOZORDER | SWP_NOACTIVATE
    for ($attempt = 0; $attempt -lt 4; $attempt++) {
        $measure = [OmniTuneWgcCaptureNative+Rect]::new()
        if (-not [OmniTuneWgcCaptureNative]::GetClientRect($hwnd, [ref]$measure)) { throw 'GetClientRect failed.' }
        $measuredWidth = $measure.Right - $measure.Left
        $measuredHeight = $measure.Bottom - $measure.Top
        if ($measuredWidth -eq $ClientWidth -and $measuredHeight -eq $ClientHeight) { break }
        $current = [OmniTuneWgcCaptureNative+Rect]::new()
        if (-not [OmniTuneWgcCaptureNative]::GetWindowRect($hwnd, [ref]$current)) { throw 'GetWindowRect failed.' }
        $newOuterWidth = ($current.Right - $current.Left) + $ClientWidth - $measuredWidth
        $newOuterHeight = ($current.Bottom - $current.Top) + $ClientHeight - $measuredHeight
        if (-not [OmniTuneWgcCaptureNative]::SetWindowPos(
            $hwnd, [IntPtr]::Zero, $current.Left, $current.Top, $newOuterWidth, $newOuterHeight, $flags)) {
            throw "SetWindowPos failed with Win32 error $([Runtime.InteropServices.Marshal]::GetLastWin32Error())."
        }
        Start-Sleep -Milliseconds 120
    }
}

Start-Sleep -Milliseconds 350
[void][OmniTuneWgcCaptureNative]::DwmFlush()
$client = [OmniTuneWgcCaptureNative+Rect]::new()
if (-not [OmniTuneWgcCaptureNative]::GetClientRect($hwnd, [ref]$client)) { throw 'GetClientRect failed.' }
$width = $client.Right - $client.Left
$height = $client.Bottom - $client.Top
if ($width -le 0 -or $height -le 0) { throw "Invalid client area $width x $height." }
if ($ClientWidth -gt 0 -and ($width -ne $ClientWidth -or $height -ne $ClientHeight)) {
    throw "Client area measured $width x $height, expected $ClientWidth x $ClientHeight."
}
if (-not [OmniTuneWgcCaptureNative]::IsWindowVisible($hwnd)) { throw 'Target window is not visible.' }
if ([OmniTuneWgcCaptureNative]::IsIconic($hwnd)) { throw 'Target window is minimized.' }

$origin = [OmniTuneWgcCaptureNative+Point]::new()
if (-not [OmniTuneWgcCaptureNative]::ClientToScreen($hwnd, [ref]$origin)) { throw 'ClientToScreen failed.' }
$window = [OmniTuneWgcCaptureNative+Rect]::new()
if (-not [OmniTuneWgcCaptureNative]::GetWindowRect($hwnd, [ref]$window)) { throw 'GetWindowRect failed.' }

$fullOutputPath = [IO.Path]::GetFullPath($OutputPath)
[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($fullOutputPath)) | Out-Null
if (-not $CaptureExecutable) {
    $built = & (Join-Path $PSScriptRoot 'build_wgc_capture.ps1')
    $CaptureExecutable = $built.FullName
}
if (-not (Test-Path -LiteralPath $CaptureExecutable)) { throw "Capture executable not found at $CaptureExecutable." }
& $CaptureExecutable $process.Id $fullOutputPath
if ($LASTEXITCODE -ne 0) { throw "Windows Graphics Capture exited with code $LASTEXITCODE." }

$png = [IO.File]::ReadAllBytes($fullOutputPath)
$signature = [byte[]](137, 80, 78, 71, 13, 10, 26, 10)
if ($png.Length -lt 24) { throw 'PNG is truncated.' }
for ($i = 0; $i -lt $signature.Length; $i++) {
    if ($png[$i] -ne $signature[$i]) { throw 'PNG signature validation failed.' }
}
$pngWidth = [System.Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($png, 16))
$pngHeight = [System.Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($png, 20))
if ($pngWidth -ne $width -or $pngHeight -ne $height) {
    throw "PNG bounds measured $pngWidth x $pngHeight, expected client bounds $width x $height."
}

$metadata = [ordered]@{
    capturedAtUtc = [DateTime]::UtcNow.ToString('o')
    imagePath = $fullOutputPath
    encoding = 'PNG'
    lossless = $true
    captureMethod = 'Windows Graphics Capture with cursor disabled, copied from BGRA to WIC PNG with no JPEG intermediate'
    processName = $process.ProcessName
    processId = $process.Id
    windowTitle = if ($process.MainWindowTitle) { $process.MainWindowTitle } else { $ProcessName }
    dpi = $dpi
    scaleFactor = [Math]::Round($dpi / 96.0, 4)
    clientWidth = $width
    clientHeight = $height
    clientOriginScreenX = $origin.X
    clientOriginScreenY = $origin.Y
    windowLeft = $window.Left
    windowTop = $window.Top
    cursorCaptureEnabled = $false
}
$metadataPath = [IO.Path]::ChangeExtension($fullOutputPath, '.json')
$metadata | ConvertTo-Json -Depth 3 | Set-Content -LiteralPath $metadataPath -Encoding utf8
[pscustomobject]$metadata
