# Generates dist\RELEASE_NOTES.md automatically from CHANGELOG.md, git history, and built dist artifacts.
# Optional detached ECDSA P-256 signing: when OMNITUNE_RELEASE_SIGNING_KEY_PATH or
# OMNITUNE_RELEASE_SIGNING_KEY_PEM is set, signs each artifact's SHA-256 digest in IEEE P1363 raw
# r||s format (compatible with Windows CNG BCryptVerifySignature), emits *.sig sidecars, and adds
# "sig: <hex> <assetName>" lines under Checksums.
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$OutPath,
    [string]$ArtifactDirectory
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dist = if ([string]::IsNullOrWhiteSpace($ArtifactDirectory)) {
    Join-Path $root 'dist'
} elseif ([System.IO.Path]::IsPathRooted($ArtifactDirectory)) {
    [System.IO.Path]::GetFullPath($ArtifactDirectory)
} else {
    [System.IO.Path]::GetFullPath((Join-Path $root $ArtifactDirectory))
}
if ([string]::IsNullOrWhiteSpace($OutPath)) {
    $OutPath = Join-Path $dist 'RELEASE_NOTES.md'
}

function Get-ReleaseSigningKeyPem {
    if (-not [string]::IsNullOrWhiteSpace($env:OMNITUNE_RELEASE_SIGNING_KEY_PEM)) {
        return $env:OMNITUNE_RELEASE_SIGNING_KEY_PEM
    }
    if (-not [string]::IsNullOrWhiteSpace($env:OMNITUNE_RELEASE_SIGNING_KEY_PATH) -and
        (Test-Path -LiteralPath $env:OMNITUNE_RELEASE_SIGNING_KEY_PATH -PathType Leaf)) {
        return [System.IO.File]::ReadAllText($env:OMNITUNE_RELEASE_SIGNING_KEY_PATH, [System.Text.Encoding]::UTF8)
    }
    return $null
}

$signingPem = Get-ReleaseSigningKeyPem
$ecdsa = $null
if ($signingPem) {
    $ecdsa = [System.Security.Cryptography.ECDsa]::Create()
    $importMethod = $ecdsa.GetType().GetMethod('ImportFromPem', [Type[]]@([string]))
    if ($null -eq $importMethod) {
        $ecdsa.Dispose()
        throw 'Release signing requires PowerShell 7+ (.NET 5+) with ECDsa.ImportFromPem.'
    }
    $ecdsa.ImportFromPem($signingPem)
}

$changelogPath = Join-Path $root 'CHANGELOG.md'
$patchBody = ''
if (Test-Path -LiteralPath $changelogPath) {
    $raw = Get-Content -LiteralPath $changelogPath -Raw -Encoding UTF8
    $escaped = [regex]::Escape($Version)
    $pattern = "(?ms)^##\s+\[?$escaped\]?[^\r\n]*\r?\n(.*?)(?=^##\s+|\z)"
    if ($raw -match $pattern) {
        $patchBody = $Matches[1].Trim()
    }
}

# Fall back to commits since the previous tag only when CHANGELOG.md has no section for this version.
$commitSection = ''
if ([string]::IsNullOrWhiteSpace($patchBody)) {
    try {
        $tags = @(git -C $root tag --sort=-version:refname 2>$null | Where-Object { $_ -and ($_ -ne "v$Version") -and ($_ -ne $Version) })
        $prevTag = $tags | Select-Object -First 1
        $range = if ($prevTag) { "$prevTag..HEAD" } else { '' }
        $logArgs = @('-C', $root, 'log', '--no-merges', '--pretty=format:- %s (`%h`)')
        if ($range) { $logArgs += $range } else { $logArgs += @('-n', '15') }
        $commits = @(& git @logArgs 2>$null | Where-Object { $_ -and $_ -notmatch '^-\s*Merge\b' })
        if ($commits.Count -gt 0 -and $prevTag) {
            $commitSection = "### Changes Since ``$prevTag```n" + ($commits -join "`n")
        } elseif ($commits.Count -gt 0) {
            $commitSection = "### Recent Changes`n" + ($commits -join "`n")
        }
    } catch { }
    $patchBody = if ($commitSection) { $commitSection } else { "Maintenance and feature release for OmniTune v$Version." }
    $commitSection = ''
}

$setupName = "OmniTune-$Version-setup.exe"
$zipName = "OmniTune-$Version-win64.zip"
$setupPath = Join-Path $dist $setupName
$zipPath = Join-Path $dist $zipName

$checksumLines = @()
$signatureLines = @()
try {
    foreach ($f in @($setupPath, $zipPath)) {
        $sigPath = "$f.sig"
        if (Test-Path -LiteralPath $f) {
            $h = (Get-FileHash -LiteralPath $f -Algorithm SHA256).Hash.ToLowerInvariant()
            $leaf = Split-Path -Path $f -Leaf
            $checksumLines += "sha256: $h  $leaf"
            if ($ecdsa) {
                $digestBytes = New-Object byte[] ($h.Length / 2)
                for ($i = 0; $i -lt $digestBytes.Length; $i++) {
                    $digestBytes[$i] = [Convert]::ToByte($h.Substring($i * 2, 2), 16)
                }
                $sigBytes = $ecdsa.SignHash($digestBytes, [System.Security.Cryptography.DSASignatureFormat]::IeeeP1363FixedFieldConcatenation)
                $sigHex = ([System.BitConverter]::ToString($sigBytes) -replace '-', '').ToLowerInvariant()
                [System.IO.File]::WriteAllText($sigPath, "$sigHex`n", (New-Object System.Text.UTF8Encoding($false)))
                $signatureLines += "sig: $sigHex  $leaf"
            } elseif (Test-Path -LiteralPath $sigPath) {
                Remove-Item -LiteralPath $sigPath -Force -ErrorAction SilentlyContinue
            }
        }
    }
} finally {
    if ($ecdsa) { $ecdsa.Dispose() }
}

$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine("## OmniTune for Windows v$Version")
[void]$sb.AppendLine()
[void]$sb.AppendLine("Native C++20 Windows music player built with Win32, Direct2D 1.1, Direct3D 11, WASAPI, and Media Foundation. The Windows x64 app and installer are self-contained; a separate .NET runtime is not required.")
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
[void]$sb.AppendLine("| **Portable Archive** | ``$zipName`` | Self-contained Windows x64 app with the native setup launcher and license files; extract and run ``OmniTune.exe`` directly. |")
[void]$sb.AppendLine()
[void]$sb.AppendLine("> **SmartScreen note:** Binaries are currently unsigned, so Windows SmartScreen may prompt on first run - click **More info -> Run anyway**.")

if ($checksumLines.Count -gt 0) {
    [void]$sb.AppendLine()
    [void]$sb.AppendLine("### Checksums")
    [void]$sb.AppendLine('```text')
    foreach ($line in $checksumLines) { [void]$sb.AppendLine($line) }
    foreach ($line in $signatureLines) { [void]$sb.AppendLine($line) }
    [void]$sb.AppendLine('```')
}

$outParent = Split-Path -Parent $OutPath
if (-not [string]::IsNullOrWhiteSpace($outParent)) {
    New-Item -ItemType Directory -Force -Path $outParent | Out-Null
}
$resolvedOut = if ([System.IO.Path]::IsPathRooted($OutPath)) { $OutPath } else { Join-Path (Get-Location).Path $OutPath }
[System.IO.File]::WriteAllText($resolvedOut, $sb.ToString().TrimEnd() + "`n", (New-Object System.Text.UTF8Encoding($false)))
Write-Output "Generated release notes: $OutPath"
