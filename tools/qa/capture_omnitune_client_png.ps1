# Capture an already-running OmniTune client area directly to PNG and a same-stem JSON metadata file.
# Example: .\tools\qa\capture_omnitune_client_png.ps1 -OutputPath .\before-1440.png -ClientWidth 1440 -ClientHeight 900 -Activate
# Example: .\tools\qa\capture_omnitune_client_png.ps1 -OutputPath .\before-1024.png -ClientWidth 1024 -ClientHeight 680 -Activate
param(
    [Parameter(Mandatory = $true)]
    [string] $OutputPath,

    [string] $ProcessName = 'OmniTune',
    [int] $ProcessId = 0,
    [int] $ClientWidth = 0,
    [int] $ClientHeight = 0,
    [switch] $Activate,
    [switch] $KeepCursor
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
if ([IO.Path]::GetExtension($OutputPath) -ine '.png') { throw 'OutputPath must use the .png extension.' }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class OmniTunePngCaptureNative
{
    [StructLayout(LayoutKind.Sequential)]
    public struct Rect { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    public struct Point { public int X, Y; }

    [StructLayout(LayoutKind.Sequential)]
    public struct CursorInfo { public int Size; public int Flags; public IntPtr Handle; public Point ScreenPosition; }

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool GetClientRect(IntPtr hwnd, out Rect rect);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool ClientToScreen(IntPtr hwnd, ref Point point);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool GetWindowRect(IntPtr hwnd, out Rect rect);

    [DllImport("user32.dll", EntryPoint = "GetWindowLongPtrW", SetLastError = true)]
    public static extern IntPtr GetWindowLongPtr(IntPtr hwnd, int index);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern IntPtr GetMenu(IntPtr hwnd);

    [DllImport("user32.dll", EntryPoint = "AdjustWindowRectExForDpi", SetLastError = true)]
    public static extern bool AdjustWindowRectExForDpi(ref Rect rect, uint style, bool hasMenu, uint exStyle, uint dpi);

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

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool GetCursorInfo(ref CursorInfo info);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool GetCursorPos(out Point point);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool SetCursorPos(int x, int y);

    [DllImport("user32.dll")]
    public static extern int GetSystemMetrics(int index);

    [DllImport("user32.dll")]
    public static extern int ShowCursor(bool show);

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
if ([OmniTunePngCaptureNative]::IsIconic($hwnd)) {
    [void][OmniTunePngCaptureNative]::ShowWindow($hwnd, 9) # SW_RESTORE
}
if ($Activate) {
    [void][OmniTunePngCaptureNative]::SetForegroundWindow($hwnd)
    Start-Sleep -Milliseconds 250
}

$dpi = [OmniTunePngCaptureNative]::GetDpiForWindow($hwnd)
if ($dpi -eq 0) { throw 'GetDpiForWindow returned zero.' }

if ($ClientWidth -gt 0 -or $ClientHeight -gt 0) {
    if ($ClientWidth -le 0 -or $ClientHeight -le 0) {
        throw 'Set both ClientWidth and ClientHeight when requesting a specific client size.'
    }
    $flags = 0x0004 -bor 0x0010 # SWP_NOZORDER | SWP_NOACTIVATE
    for ($attempt = 0; $attempt -lt 4; $attempt++) {
        $measure = [OmniTunePngCaptureNative+Rect]::new()
        if (-not [OmniTunePngCaptureNative]::GetClientRect($hwnd, [ref]$measure)) { throw 'GetClientRect failed.' }
        $measuredWidth = $measure.Right - $measure.Left
        $measuredHeight = $measure.Bottom - $measure.Top
        if ($measuredWidth -eq $ClientWidth -and $measuredHeight -eq $ClientHeight) { break }
        $current = [OmniTunePngCaptureNative+Rect]::new()
        if (-not [OmniTunePngCaptureNative]::GetWindowRect($hwnd, [ref]$current)) { throw 'GetWindowRect failed.' }
        $newOuterWidth = ($current.Right - $current.Left) + $ClientWidth - $measuredWidth
        $newOuterHeight = ($current.Bottom - $current.Top) + $ClientHeight - $measuredHeight
        if (-not [OmniTunePngCaptureNative]::SetWindowPos(
            $hwnd, [IntPtr]::Zero, $current.Left, $current.Top, $newOuterWidth, $newOuterHeight, $flags)) {
            throw "SetWindowPos failed with Win32 error $([Runtime.InteropServices.Marshal]::GetLastWin32Error())."
        }
        Start-Sleep -Milliseconds 120
    }
}

Start-Sleep -Milliseconds 350
[void][OmniTunePngCaptureNative]::DwmFlush()
$client = [OmniTunePngCaptureNative+Rect]::new()
if (-not [OmniTunePngCaptureNative]::GetClientRect($hwnd, [ref]$client)) { throw 'GetClientRect failed.' }
$width = $client.Right - $client.Left
$height = $client.Bottom - $client.Top
if ($width -le 0 -or $height -le 0) { throw "Invalid client area $width x $height." }
if ($ClientWidth -gt 0 -and ($width -ne $ClientWidth -or $height -ne $ClientHeight)) {
    throw "Client area measured $width x $height, expected $ClientWidth x $ClientHeight."
}
if (-not [OmniTunePngCaptureNative]::IsWindowVisible($hwnd)) { throw 'Target window is not visible.' }
if ([OmniTunePngCaptureNative]::GetForegroundWindow() -ne $hwnd) {
    throw 'Target window must be in the foreground. Use -Activate or foreground it before capture.'
}

$origin = [OmniTunePngCaptureNative+Point]::new()
if (-not [OmniTunePngCaptureNative]::ClientToScreen($hwnd, [ref]$origin)) { throw 'ClientToScreen failed.' }
$cursor = [OmniTunePngCaptureNative+CursorInfo]::new()
$cursor.Size = [Runtime.InteropServices.Marshal]::SizeOf([type][OmniTunePngCaptureNative+CursorInfo])
$cursorVisible = [OmniTunePngCaptureNative]::GetCursorInfo([ref]$cursor) -and (($cursor.Flags -band 1) -ne 0)
$originalCursor = [OmniTunePngCaptureNative+Point]::new()
$cursorPositionSaved = [OmniTunePngCaptureNative]::GetCursorPos([ref]$originalCursor)
$cursorMovedOutsideClient = $false
$hideCalls = 0
$bitmap = $null
$graphics = $null

try {
    if ($cursorVisible -and $cursorPositionSaved -and -not $KeepCursor) {
        $screenX = [int][OmniTunePngCaptureNative]::GetSystemMetrics(76) # SM_XVIRTUALSCREEN
        $screenY = [int][OmniTunePngCaptureNative]::GetSystemMetrics(77) # SM_YVIRTUALSCREEN
        $screenWidth = [int][OmniTunePngCaptureNative]::GetSystemMetrics(78) # SM_CXVIRTUALSCREEN
        $screenHeight = [int][OmniTunePngCaptureNative]::GetSystemMetrics(79) # SM_CYVIRTUALSCREEN
        $candidates = @()
        $candidates += [pscustomobject]@{ X = [int]($screenX + 8); Y = [int]($screenY + 8) }
        $candidates += [pscustomobject]@{ X = [int]($screenX + $screenWidth - 8); Y = [int]($screenY + 8) }
        $candidates += [pscustomobject]@{ X = [int]($screenX + 8); Y = [int]($screenY + $screenHeight - 8) }
        $candidates += [pscustomobject]@{ X = [int]($screenX + $screenWidth - 8); Y = [int]($screenY + $screenHeight - 8) }
        foreach ($candidate in $candidates) {
            $candidateX = [int]$candidate.X
            $candidateY = [int]$candidate.Y
            $inClient = $candidateX -ge $origin.X -and $candidateX -lt ($origin.X + $width) -and
                $candidateY -ge $origin.Y -and $candidateY -lt ($origin.Y + $height)
            if (-not $inClient -and [OmniTunePngCaptureNative]::SetCursorPos($candidateX, $candidateY)) {
                $cursorMovedOutsideClient = $true
                Start-Sleep -Milliseconds 350
                break
            }
        }
    }
    if ($cursorVisible -and -not $KeepCursor -and -not $cursorMovedOutsideClient) {
        do {
            $showCount = [OmniTunePngCaptureNative]::ShowCursor($false)
            $hideCalls++
            if ($hideCalls -gt 16) { throw 'Could not hide the cursor safely for the capture.' }
        } while ($showCount -ge 0)
    }
    $bitmap = [System.Drawing.Bitmap]::new($width, $height, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $captureCursor = [OmniTunePngCaptureNative+Point]::new()
    [void][OmniTunePngCaptureNative]::GetCursorPos([ref]$captureCursor)
    $graphics.CopyFromScreen(
        [System.Drawing.Point]::new($origin.X, $origin.Y),
        [System.Drawing.Point]::Empty,
        [System.Drawing.Size]::new($width, $height),
        [System.Drawing.CopyPixelOperation]::SourceCopy)
    $fullOutputPath = [IO.Path]::GetFullPath($OutputPath)
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($fullOutputPath)) | Out-Null
    $bitmap.Save($fullOutputPath, [System.Drawing.Imaging.ImageFormat]::Png)
} finally {
    if ($graphics) { $graphics.Dispose() }
    if ($bitmap) { $bitmap.Dispose() }
    for ($i = 0; $i -lt $hideCalls; $i++) { [void][OmniTunePngCaptureNative]::ShowCursor($true) }
    if ($cursorMovedOutsideClient -and $cursorPositionSaved) {
        [void][OmniTunePngCaptureNative]::SetCursorPos($originalCursor.X, $originalCursor.Y)
    }
}

$png = [IO.File]::ReadAllBytes($fullOutputPath)
$signature = [byte[]](137, 80, 78, 71, 13, 10, 26, 10)
$signatureMatches = $png.Length -ge 8
for ($i = 0; $i -lt $signature.Length -and $signatureMatches; $i++) {
    if ($png[$i] -ne $signature[$i]) { $signatureMatches = $false }
}
if (-not $signatureMatches) {
    throw 'PNG signature validation failed.'
}

$metadata = [ordered]@{
    capturedAtUtc = [DateTime]::UtcNow.ToString('o')
    imagePath = $fullOutputPath
    encoding = 'PNG'
    lossless = $true
    captureMethod = 'Win32 client bounds copied from the screen with GDI and encoded directly by System.Drawing ImageFormat.Png'
    processName = $process.ProcessName
    processId = $process.Id
    windowTitle = if ($process.MainWindowTitle) { $process.MainWindowTitle } else { $ProcessName }
    dpi = $dpi
    scaleFactor = [Math]::Round($dpi / 96.0, 4)
    clientWidth = $width
    clientHeight = $height
    clientOriginScreenX = $origin.X
    clientOriginScreenY = $origin.Y
    cursorWasVisibleBeforeCapture = $cursorVisible
    cursorHiddenDuringCapture = ($hideCalls -gt 0)
    cursorMovedOutsideClientDuringCapture = $cursorMovedOutsideClient
    captureCursorScreenX = $captureCursor.X
    captureCursorScreenY = $captureCursor.Y
}
$metadataPath = [IO.Path]::ChangeExtension($fullOutputPath, '.json')
$metadata | ConvertTo-Json -Depth 3 | Set-Content -LiteralPath $metadataPath -Encoding utf8
[pscustomobject]$metadata
