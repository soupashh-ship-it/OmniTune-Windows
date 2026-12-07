# One-command release script: builds packages, generates professional patch notes from CHANGELOG.md + git log,
# and creates (or updates) the GitHub release with all artifacts and SHA-256 checksums.
param(
    [string]$Version,
    [switch]$SkipBuild,
    [switch]$Draft,
    [switch]$Prerelease
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$proj = Join-Path $root 'src\OmniTune.App\OmniTune.App.csproj'

if ([string]::IsNullOrWhiteSpace($Version)) {
    [xml]$csproj = Get-Content $proj -Raw
    $Version = ($csproj.Project.PropertyGroup | Where-Object { $_.Version } | Select-Object -First 1).Version
}
if ([string]::IsNullOrWhiteSpace($Version)) { throw "Version could not be determined." }

$tag = "v$Version"
$pkgArgs = @{}
if ($SkipBuild) { $pkgArgs.SkipBuild = $true }
& (Join-Path $PSScriptRoot 'package.ps1') @pkgArgs

$dist = Join-Path $root 'dist'
$notesFile = Join-Path $dist 'RELEASE_NOTES.md'
if (-not (Test-Path $notesFile)) { throw "Release notes file missing: $notesFile" }

$assets = @(
    (Join-Path $dist "OmniTune-$Version-setup.exe"),
    (Join-Path $dist "OmniTune-$Version-setup.exe.sha256"),
    (Join-Path $dist "OmniTune-$Version-win64.zip"),
    (Join-Path $dist "OmniTune-$Version-win64.zip.sha256")
)
foreach ($a in $assets) {
    if (-not (Test-Path $a)) { throw "Missing release asset: $a" }
}

$exists = $false
try {
    gh release view $tag --repo soupashh-ship-it/OmniTune-Windows 2>$null | Out-Null
    if ($LASTEXITCODE -eq 0) { $exists = $true }
} catch { }

if ($exists) {
    Write-Output "Updating existing release $tag with latest artifacts and patch notes..."
    & gh release upload $tag @assets --clobber --repo soupashh-ship-it/OmniTune-Windows
    if ($LASTEXITCODE -ne 0) { throw "Failed uploading release assets." }
    & gh release edit $tag --title "OmniTune $Version (Windows x64)" --notes-file $notesFile --repo soupashh-ship-it/OmniTune-Windows
    if ($LASTEXITCODE -ne 0) { throw "Failed updating release notes." }
} else {
    $createArgs = @(
        'release', 'create', $tag,
        '--repo', 'soupashh-ship-it/OmniTune-Windows',
        '--target', 'main',
        '--title', "OmniTune $Version (Windows x64)",
        '--notes-file', $notesFile
    )
    if ($Draft) { $createArgs += '--draft' }
    if ($Prerelease) { $createArgs += '--prerelease' }
    $createArgs += $assets
    & gh @createArgs
    if ($LASTEXITCODE -ne 0) { throw "Failed creating GitHub release $tag." }
}
