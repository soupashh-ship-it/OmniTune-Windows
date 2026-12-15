# Builds the native C++20 Windows release artifacts:
#   OmniTune-<version>-win64.zip  portable app, setup launcher, and license files
#   OmniTune-<version>-setup.exe  native per-user installer with an OTSETUP1 payload
# The portable ZIP includes the SFX installer at its root because the in-app updater
# downloads and launches that file after validating the ZIP and release checksum.
param(
    [switch]$SkipBuild,
    [string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$nativeRoot = Join-Path $root 'native'
$buildDir = Join-Path $nativeRoot 'build\Release'
$appExe = Join-Path $buildDir 'src\app\OmniTune.exe'
$setupStub = Join-Path $buildDir 'src\setup\OmniTuneSetup.exe'

if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $dist = Join-Path $root 'dist'
} elseif ([System.IO.Path]::IsPathRooted($OutputDirectory)) {
    $dist = [System.IO.Path]::GetFullPath($OutputDirectory)
} else {
    $dist = [System.IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
}
New-Item -ItemType Directory -Force -Path $dist | Out-Null

if (-not $SkipBuild) {
    $buildScript = Join-Path $nativeRoot 'build.bat'
    & $buildScript Release
    if ($LASTEXITCODE -ne 0) { throw "Native Release build failed ($LASTEXITCODE)" }
}

foreach ($required in @($appExe, $setupStub)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Missing native Release executable: $required"
    }
    if ((Get-Item -LiteralPath $required).Length -le 0) {
        throw "Native Release executable is empty: $required"
    }
}

$setupVersion = (Get-Item -LiteralPath $setupStub).VersionInfo.ProductVersion.Trim()
if ($setupVersion -match '\+') { $setupVersion = $setupVersion.Split('+')[0] }
if ($setupVersion -notmatch '^\d+\.\d+\.\d+(?:\.\d+)?$') {
    throw "Native setup has an invalid ProductVersion: '$setupVersion'"
}
$versionParts = $setupVersion.Split('.')
$version = ($versionParts | Select-Object -First 3) -join '.'
$stageName = "OmniTune-$version-win64"
$zipPath = Join-Path $dist "$stageName.zip"
$setupPath = Join-Path $dist "OmniTune-$version-setup.exe"

$workRoot = Join-Path ([System.IO.Path]::GetTempPath()) ('OmniTunePackage-' + [guid]::NewGuid().ToString('N'))
$payloadStage = Join-Path $workRoot 'payload'
$portableStage = Join-Path $workRoot 'portable'
$payloadZip = Join-Path $workRoot 'payload.zip'

function Copy-NativeAssets([string]$destination) {
    $source = Join-Path $nativeRoot 'assets'
    if (-not (Test-Path -LiteralPath $source -PathType Container)) { return }
    New-Item -ItemType Directory -Force -Path $destination | Out-Null
    Get-ChildItem -LiteralPath $source -Force | Copy-Item -Destination $destination -Recurse -Force
}

function Copy-LicenseFiles([string]$destination, [switch]$UnderAssets) {
    if ($UnderAssets) { $destination = Join-Path $destination 'assets\licenses' }
    New-Item -ItemType Directory -Force -Path $destination | Out-Null
    $license = Join-Path $root 'LICENSE'
    $notices = Join-Path $root 'THIRD_PARTY_NOTICES.md'
    $ofl = Join-Path $root 'assets\fonts\OFL.txt'
    if (Test-Path -LiteralPath $license -PathType Leaf) {
        Copy-Item -LiteralPath $license -Destination (Join-Path $destination 'LICENSE.txt') -Force
    }
    if (Test-Path -LiteralPath $notices -PathType Leaf) {
        Copy-Item -LiteralPath $notices -Destination (Join-Path $destination 'THIRD_PARTY_NOTICES.md') -Force
    }
    if (Test-Path -LiteralPath $ofl -PathType Leaf) {
        Copy-Item -LiteralPath $ofl -Destination (Join-Path $destination 'OFL.txt') -Force
    }
}

try {
    New-Item -ItemType Directory -Force -Path $payloadStage, $portableStage | Out-Null
    Copy-Item -LiteralPath $appExe -Destination (Join-Path $payloadStage 'OmniTune.exe') -Force
    Copy-Item -LiteralPath $setupStub -Destination (Join-Path $payloadStage 'OmniTuneSetup.exe') -Force
    Copy-NativeAssets (Join-Path $payloadStage 'assets')
    Copy-LicenseFiles $payloadStage -UnderAssets

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::CreateFromDirectory(
        $payloadStage,
        $payloadZip,
        [System.IO.Compression.CompressionLevel]::Optimal,
        $false
    )

    if (Test-Path -LiteralPath $setupPath) { Remove-Item -LiteralPath $setupPath -Force }
    [System.IO.File]::Copy($setupStub, $setupPath, $true)

    $sha = [System.Security.Cryptography.SHA256]::Create()
    $payloadStream = [System.IO.File]::OpenRead($payloadZip)
    try {
        $payloadHash = $sha.ComputeHash($payloadStream)
        $payloadLength = $payloadStream.Length
    } finally {
        $payloadStream.Dispose()
        $sha.Dispose()
    }

    $unpackedSize = [int64](Get-ChildItem -LiteralPath $payloadStage -File -Recurse |
        Measure-Object -Property Length -Sum).Sum
    if ($unpackedSize -le 0) { throw 'Native setup payload has no files.' }
    $metadata = [System.Text.UTF8Encoding]::new($false).GetBytes(
        (@{ version = $version; unpackedSize = $unpackedSize } | ConvertTo-Json -Compress)
    )
    $magic = [System.Text.Encoding]::ASCII.GetBytes('OTSETUP1')
    if ($magic.Length -ne 8 -or -not [System.BitConverter]::IsLittleEndian) {
        throw 'This packager requires the Windows little-endian OTSETUP1 format.'
    }

    $output = [System.IO.File]::Open($setupPath, [System.IO.FileMode]::Append, [System.IO.FileAccess]::Write)
    $source = [System.IO.File]::OpenRead($payloadZip)
    $writer = [System.IO.BinaryWriter]::new($output)
    try {
        $payloadOffset = [int64]$output.Position
        $source.CopyTo($output)
        $writer.Write($metadata)
        $writer.Write([int64]$payloadOffset)
        $writer.Write([int64]$payloadLength)
        $writer.Write([int64]$metadata.Length)
        $writer.Write([byte[]]$payloadHash)
        $writer.Write([byte[]]$magic)
        $writer.Flush()
    } finally {
        $source.Dispose()
        $writer.Dispose()
    }

    Copy-Item -LiteralPath $appExe -Destination (Join-Path $portableStage 'OmniTune.exe') -Force
    Copy-Item -LiteralPath $setupPath -Destination (Join-Path $portableStage 'OmniTuneSetup.exe') -Force
    Copy-NativeAssets (Join-Path $portableStage 'assets')
    Copy-LicenseFiles $portableStage
    $readme = @"
OmniTune $version (Windows x64)
===============================
- Portable: extract this archive and run OmniTune.exe.
- Installer: run OmniTuneSetup.exe for a per-user install; no administrator rights are required.
- Data directory: %LOCALAPPDATA%\OmniTune (credentials are protected with Windows DPAPI).
- Updates: SHA-256 verified packages are downloaded from GitHub Releases when enabled in Settings.
- Licenses: see LICENSE.txt, THIRD_PARTY_NOTICES.md, and OFL.txt when present.
"@
    [System.IO.File]::WriteAllText(
        (Join-Path $portableStage 'README.txt'),
        $readme,
        [System.Text.UTF8Encoding]::new($true)
    )

    if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
    [System.IO.Compression.ZipFile]::CreateFromDirectory(
        $portableStage,
        $zipPath,
        [System.IO.Compression.CompressionLevel]::Optimal,
        $false
    )

    $artifactPaths = @($zipPath, $setupPath)
    foreach ($artifact in $artifactPaths) {
        $hash = (Get-FileHash -LiteralPath $artifact -Algorithm SHA256).Hash.ToLowerInvariant()
        $leaf = Split-Path -Leaf $artifact
        [System.IO.File]::WriteAllText(
            "$artifact.sha256",
            "$hash  $leaf`n",
            [System.Text.ASCIIEncoding]::new()
        )
        Write-Output ("{0}  ({1:N0} bytes)" -f $artifact, (Get-Item -LiteralPath $artifact).Length)
        Write-Output "$artifact.sha256"
    }

    $notesScript = Join-Path $PSScriptRoot 'generate-release-notes.ps1'
    if (Test-Path -LiteralPath $notesScript -PathType Leaf) {
        & $notesScript -Version $version -ArtifactDirectory $dist -OutPath (Join-Path $dist 'RELEASE_NOTES.md')
    }

    Write-Output ''
    Write-Output 'Release checksums:'
    foreach ($artifact in $artifactPaths) {
        $hash = (Get-FileHash -LiteralPath $artifact -Algorithm SHA256).Hash.ToLowerInvariant()
        Write-Output ("sha256: {0}  {1}" -f $hash, (Split-Path -Leaf $artifact))
    }
    $global:LASTEXITCODE = 0
} finally {
    if (Test-Path -LiteralPath $workRoot -PathType Container) {
        $tempPrefix = [System.IO.Path]::GetFullPath([System.IO.Path]::GetTempPath()).TrimEnd('\') + '\'
        $absoluteWork = [System.IO.Path]::GetFullPath($workRoot)
        $rootItem = Get-Item -LiteralPath $absoluteWork
        $reparse = [bool](($rootItem.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0)
        if (-not $reparse) {
            $reparse = [bool](Get-ChildItem -LiteralPath $absoluteWork -Force -Recurse -ErrorAction Stop |
                Where-Object { ($_.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0 } |
                Select-Object -First 1)
        }
        $safe = $absoluteWork.StartsWith($tempPrefix, [System.StringComparison]::OrdinalIgnoreCase) -and
                $rootItem.Name.StartsWith('OmniTunePackage-', [System.StringComparison]::Ordinal) -and
                -not $reparse
        if ($safe) {
            Remove-Item -LiteralPath $absoluteWork -Recurse -Force
        } else {
            Write-Warning "Skipped unsafe package staging cleanup: $absoluteWork"
        }
    }
}
