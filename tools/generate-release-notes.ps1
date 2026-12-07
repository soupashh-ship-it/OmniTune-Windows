# Generates dist\RELEASE_NOTES.md automatically from CHANGELOG.md, git history, and built dist artifacts.
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$OutPath
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root 'dist'
if ([string]::IsNullOrWhiteSpace($OutPath)) {
    $OutPath = Join-Path $dist 'RELEASE_NOTES.md'
}

$changelogPath = Join-Path $root 'CHANGELOG.md'
$patchBody = ''
if (Test-Path $changelogPath) {
    $raw = Get-Content $changelogPath -Raw -Encoding UTF8
    $escaped = [regex]::Escape($Version)
    $pattern = "(?ms)^##\s+\[?$escaped\]?[^\r\n]*\r?\n(.*?)(?=^##\s+|\z)"
    if ($raw -match $pattern) {
        $patchBody = $Matches[1].Trim()
    }
}

# Include recent commits since the previous version tag when available
$commitSection = ''
try {
    $tags = @(git -C $root tag --sort=-version:refname 2>$null | Where-Object { $_ -and ($_ -ne "v$Version") -and ($_ -ne $Version) })
    $prevTag = $tags | Select-Object -First 1
    $range = if ($prevTag) { "$prevTag..HEAD" } else { '' }
    $logArgs = @('-C', $root, 'log', '--no-merges', '--pretty=format:- %s (`%h`)')
    if ($range) { $logArgs += $range } else { $logArgs += @('-n', '15') }
    $commits = @(& git @logArgs 2>$null | Where-Object { $_ -and $_ -notmatch '^-\s*Merge\b' })
    if ($commits.Count -gt 0 -and $prevTag) {
        $commitSection = "### Changes Since ``$prevTag```n" + ($commits -join "`n")
    } elseif ([string]::IsNullOrWhiteSpace($patchBody) -and $commits.Count -gt 0) {
        $commitSection = "### Recent Changes`n" + ($commits -join "`n")
    }
} catch { }

if ([string]::IsNullOrWhiteSpace($patchBody)) {
    $patchBody = if ($commitSection) { $commitSection } else { "Maintenance and feature release for OmniTune v$Version." }
    $commitSection = ''
}

$setupName = "OmniTune-$Version-setup.exe"
$zipName = "OmniTune-$Version-win64.zip"
$setupPath = Join-Path $dist $setupName
$zipPath = Join-Path $dist $zipName

$checksumLines = @()
foreach ($f in @($setupPath, $zipPath)) {
    if (Test-Path $f) {
        $h = (Get-FileHash $f -Algorithm SHA256).Hash.ToLowerInvariant()
        $leaf = Split-Path $f -Leaf
        $checksumLines += "sha256: $h  $leaf"
    }
}

$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine("## OmniTune for Windows v$Version")
[void]$sb.AppendLine()
[void]$sb.AppendLine("Native Windows music player (.NET 10 / WPF / SkiaSharp / Direct WASAPI): stream your Spotify library from YouTube with no ads and no Premium, or browse YouTube Music & MusicBrainz without an account.")
[void]$sb.AppendLine()
if ($patchBody -notmatch '^\s*###\s+') {
    [void]$sb.AppendLine("### Patch Notes")
}
[void]$sb.AppendLine($patchBody)

if (-not [string]::IsNullOrWhiteSpace($commitSection)) {
    [void]$sb.AppendLine()
    [void]$sb.AppendLine($commitSection)
}

[void]$sb.AppendLine()
[void]$sb.AppendLine("### Downloads")
[void]$sb.AppendLine("| Edition | File | Notes |")
[void]$sb.AppendLine("|---|---|---|")
[void]$sb.AppendLine("| **Windows Installer** | ``$setupName`` | Custom native-styled OmniTune Setup (per-user install, no admin required), Start Menu & optional Desktop shortcut, Windows Apps uninstaller, silent ``/S`` support. |")
[void]$sb.AppendLine("| **Portable Archive** | ``$zipName`` | Self-contained Windows x64 build; extract and run ``OmniTune.exe`` directly (no separate .NET runtime required). |")
[void]$sb.AppendLine()
[void]$sb.AppendLine("> **SmartScreen note:** Binaries are currently unsigned, so Windows SmartScreen may prompt on first run - click **More info -> Run anyway**.")

if ($checksumLines.Count -gt 0) {
    [void]$sb.AppendLine()
    [void]$sb.AppendLine("### Checksums")
    [void]$sb.AppendLine('```text')
    foreach ($line in $checksumLines) { [void]$sb.AppendLine($line) }
    [void]$sb.AppendLine('```')
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $OutPath) | Out-Null
[System.IO.File]::WriteAllText($OutPath, $sb.ToString().TrimEnd() + "`n", (New-Object System.Text.UTF8Encoding($false)))
Write-Output "Generated release notes: $OutPath"
