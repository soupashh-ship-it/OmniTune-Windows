# Builds an OmniTune for Windows release, both editions:
#   dist\OmniTune-<version>-win64.zip    portable: self-contained single-file OmniTune.exe + assets + licenses
#   dist\OmniTune-<version>-setup.exe    per-user Windows installer (Inno Setup; no admin required, /VERYSILENT for CLI)
# Each with a .sha256 file next to it. The printed "sha256: <hex>" lines go into the GitHub release notes
# so the in-app updater (UpdaterService) can verify downloaded packages against them.
param(
    [switch]$SkipBuild,
    [switch]$SkipSetup
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$proj = Join-Path $root 'src\OmniTune.App\OmniTune.App.csproj'

[xml]$csproj = Get-Content $proj -Raw
$version = ($csproj.Project.PropertyGroup | Where-Object { $_.Version } | Select-Object -First 1).Version
if ([string]::IsNullOrWhiteSpace($version)) { throw "Version not found in $proj" }

$pubDir = Join-Path $root 'src\OmniTune.App\bin\Release\net10.0-windows10.0.19041.0\win-x64\publish'

if (-not $SkipBuild) {
    if (Test-Path $pubDir) { Remove-Item $pubDir -Recurse -Force }
    dotnet publish $proj -c Release -r win-x64 --self-contained true `
        -p:PublishSingleFile=true `
        -p:IncludeNativeLibrariesForSelfExtract=true `
        -p:EnableCompressionInSingleFile=true `
        -p:DebugType=none `
        -p:DebugSymbols=false
    if ($LASTEXITCODE -ne 0) { throw "Publish failed ($LASTEXITCODE)" }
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
    $isccCandidates = @(
        (Get-Command iscc -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -ErrorAction SilentlyContinue),
        "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
        "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
        "C:\Program Files\Inno Setup 6\ISCC.exe"
    ) | Where-Object { $_ -and (Test-Path $_) }

    $iscc = $isccCandidates | Select-Object -First 1
    if (-not $iscc) { throw "Inno Setup compiler (ISCC.exe) not found. Install Inno Setup 6 or pass -SkipSetup." }

    $iss = Join-Path $root 'packaging\OmniTune.iss'
    & $iscc "/DMyAppVersion=$version" $iss
    if ($LASTEXITCODE -ne 0) { throw "Inno Setup build failed ($LASTEXITCODE)" }

    $setupExe = Join-Path $dist "OmniTune-$version-setup.exe"
    if (-not (Test-Path $setupExe)) { throw "Expected setup executable not found: $setupExe" }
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

Write-Output ''
Write-Output 'Release notes checksums:'
$lines | ForEach-Object { Write-Output $_ }
