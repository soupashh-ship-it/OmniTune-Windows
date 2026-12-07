# Builds an OmniTune for Windows release, both editions:
#   dist\OmniTune-<version>-win64.zip    portable: self-contained single-file OmniTune.exe + assets + licenses
#   dist\OmniTune-<version>-setup.exe    custom native-styled OmniTune Setup carrying the verified zip payload
#                                        (per-user install, no admin required, /S for silent CLI install)
# Each with a .sha256 file next to it. The printed "sha256: <hex>" lines go into the GitHub release notes
# so the in-app updater (UpdaterService) can verify downloaded packages against them.
param(
    [switch]$SkipBuild,
    [switch]$SkipSetup
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$proj = Join-Path $root 'src\OmniTune.App\OmniTune.App.csproj'
$setupProj = Join-Path $root 'src\OmniTune.Setup\OmniTune.Setup.csproj'

[xml]$csproj = Get-Content $proj -Raw
$version = ($csproj.Project.PropertyGroup | Where-Object { $_.Version } | Select-Object -First 1).Version
if ([string]::IsNullOrWhiteSpace($version)) { throw "Version not found in $proj" }

$pubDir = Join-Path $root 'src\OmniTune.App\bin\Release\net10.0-windows10.0.19041.0\win-x64\publish'
$setupPubDir = Join-Path $root 'src\OmniTune.Setup\bin\Release\net10.0-windows10.0.19041.0\win-x64\publish'

if (-not $SkipBuild) {
    if (Test-Path $pubDir) { Remove-Item $pubDir -Recurse -Force }
    dotnet publish $proj -c Release -r win-x64 --self-contained true `
        -p:PublishSingleFile=true `
        -p:IncludeNativeLibrariesForSelfExtract=true `
        -p:EnableCompressionInSingleFile=true `
        -p:DebugType=none `
        -p:DebugSymbols=false
    if ($LASTEXITCODE -ne 0) { throw "App publish failed ($LASTEXITCODE)" }

    if (-not $SkipSetup) {
        if (Test-Path $setupPubDir) { Remove-Item $setupPubDir -Recurse -Force }
        dotnet publish $setupProj -c Release -r win-x64 --self-contained true `
            -p:PublishSingleFile=true `
            -p:IncludeNativeLibrariesForSelfExtract=true `
            -p:EnableCompressionInSingleFile=true `
            -p:DebugType=none `
            -p:DebugSymbols=false
        if ($LASTEXITCODE -ne 0) { throw "Setup publish failed ($LASTEXITCODE)" }
    }
}

$exe = Join-Path $pubDir 'OmniTune.exe'
if (-not (Test-Path $exe)) { throw "Missing published executable: $exe" }

$dist = Join-Path $root 'dist'
$stageName = "OmniTune-$version-win64"
$stage = Join-Path $dist $stageName
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $stage | Out-Null

Copy-Item $exe $stage -Force
$assetsSrc = Join-Path $pubDir 'assets'
if (-not (Test-Path $assetsSrc)) { $assetsSrc = Join-Path $root 'assets' }
Copy-Item $assetsSrc (Join-Path $stage 'assets') -Recurse -Force

foreach ($lic in @('LICENSE', 'THIRD_PARTY_NOTICES.md')) {
    $srcLic = Join-Path $root $lic
    if (Test-Path $srcLic) {
        $dstName = if ($lic -eq 'LICENSE') { 'LICENSE.txt' } else { $lic }
        Copy-Item $srcLic (Join-Path $stage $dstName) -Force
    }
}
$ofl = Join-Path $root 'assets\fonts\OFL.txt'
if (Test-Path $ofl) { Copy-Item $ofl (Join-Path $stage 'OFL.txt') -Force }

$readme = @"
OmniTune $version (Windows x64, portable)
==========================================
- Portable: Extract this folder anywhere and run OmniTune.exe directly (no .NET install required).
- Installer: Prefer an installer? Run OmniTune-$version-setup.exe to install per-user with Start Menu & Uninstall support.
- Data directory: %LOCALAPPDATA%\OmniTune (credentials protected via Windows DPAPI).
- Updates: Automatic SHA-256 verified updates from GitHub Releases (Settings > About OmniTune).
"@
[System.IO.File]::WriteAllText((Join-Path $stage 'README.txt'), $readme, (New-Object System.Text.UTF8Encoding($true)))

$zip = Join-Path $dist "$stageName.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip

$artifacts = @($zip)

if (-not $SkipSetup) {
    $stubExe = Join-Path $setupPubDir 'OmniTuneSetup.exe'
    if (-not (Test-Path $stubExe)) { throw "Missing setup stub executable: $stubExe" }

    $setupExe = Join-Path $dist "OmniTune-$version-setup.exe"
    if (Test-Path $setupExe) { Remove-Item $setupExe -Force }

    # Compute unpacked size & SHA-256 of zip payload and append trailer ("OTSETUP1")
    $unpackedSize = (Get-ChildItem $stage -Recurse -File | Measure-Object -Property Length -Sum).Sum
    $zipBytes = [System.IO.File]::ReadAllBytes($zip)
    $shaAlg = [System.Security.Cryptography.SHA256]::Create()
    try {
        $zipHash = $shaAlg.ComputeHash($zipBytes)
    } finally {
        $shaAlg.Dispose()
    }

    $metaObj = @{ version = $version; unpackedSize = [int64]$unpackedSize }
    $metaJson = ($metaObj | ConvertTo-Json -Compress)
    $metaBytes = [System.Text.Encoding]::UTF8.GetBytes($metaJson)
    $magic = [System.Text.Encoding]::ASCII.GetBytes('OTSETUP1')

    [System.IO.File]::Copy($stubExe, $setupExe, $true)
    $fs = [System.IO.File]::Open($setupExe, [System.IO.FileMode]::Append, [System.IO.FileAccess]::Write)
    try {
        $payloadOffset = [int64]$fs.Position
        $payloadLen = [int64]$zipBytes.Length
        $metaLen = [int64]$metaBytes.Length

        $fs.Write($zipBytes, 0, $zipBytes.Length)
        $fs.Write($metaBytes, 0, $metaBytes.Length)
        $fs.Write([System.BitConverter]::GetBytes($payloadOffset), 0, 8)
        $fs.Write([System.BitConverter]::GetBytes($payloadLen), 0, 8)
        $fs.Write([System.BitConverter]::GetBytes($metaLen), 0, 8)
        $fs.Write($zipHash, 0, 32)
        $fs.Write($magic, 0, 8)
    } finally {
        $fs.Dispose()
    }

    $artifacts += $setupExe
}

$lines = @()
foreach ($f in $artifacts) {
    $hash = (Get-FileHash $f -Algorithm SHA256).Hash.ToLowerInvariant()
    $leaf = Split-Path $f -Leaf
    [System.IO.File]::WriteAllText("$f.sha256", "$hash  $leaf`n", (New-Object System.Text.ASCIIEncoding))
    Write-Output ("{0}  ({1:N0} bytes)" -f $f, (Get-Item $f).Length)
    Write-Output "$f.sha256"
    $lines += "sha256: $hash  $leaf"
}

$notesScript = Join-Path $PSScriptRoot 'generate-release-notes.ps1'
if (Test-Path $notesScript) {
    & $notesScript -Version $version
}

Write-Output ''
Write-Output 'Release notes checksums:'
$lines | ForEach-Object { Write-Output $_ }
