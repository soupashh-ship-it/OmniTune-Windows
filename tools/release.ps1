# Builds native artifacts and creates or updates the matching GitHub release.
# This publishing command must run on a committed native-cpp-rewrite checkout.
param(
    [string]$Version,
    [switch]$SkipBuild,
    [switch]$Draft,
    [switch]$Prerelease,
    [switch]$UpdateExisting
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$cmakeFile = Join-Path $root 'native\CMakeLists.txt'
$cmake = Get-Content -LiteralPath $cmakeFile -Raw
if ($cmake -notmatch 'project\(OmniTune\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)') {
    throw "Could not read the native version from $cmakeFile"
}
$nativeVersion = $Matches[1]
if ([string]::IsNullOrWhiteSpace($Version)) { $Version = $nativeVersion }
if ($Version -ne $nativeVersion) { throw "Requested version $Version does not match native version $nativeVersion." }

$branch = (git -C $root branch --show-current).Trim()
if ($LASTEXITCODE -ne 0) { throw 'Could not read the current Git branch.' }
if ($branch -ne 'native-cpp-rewrite') {
    throw "Refusing to publish from '$branch'; use the native-cpp-rewrite branch."
}
$status = @(git -C $root status --porcelain)
if ($LASTEXITCODE -ne 0) { throw 'Could not read Git status.' }
if ($status.Count -gt 0) { throw 'Commit the native worktree before creating a release.' }
$target = (git -C $root rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace($target)) { throw 'Could not resolve the release commit.' }

$tag = "v$Version"
$pkgArgs = @{}
if ($SkipBuild) { $pkgArgs.SkipBuild = $true }
& (Join-Path $PSScriptRoot 'package.ps1') @pkgArgs
if ($LASTEXITCODE -ne 0) { throw 'Native artifact packaging failed.' }

$dist = Join-Path $root 'dist'
$notesFile = Join-Path $dist 'RELEASE_NOTES.md'
if (-not (Test-Path -LiteralPath $notesFile -PathType Leaf)) { throw "Release notes file missing: $notesFile" }

$assets = @(
    (Join-Path $dist "OmniTune-$Version-setup.exe"),
    (Join-Path $dist "OmniTune-$Version-setup.exe.sha256"),
    (Join-Path $dist "OmniTune-$Version-win64.zip"),
    (Join-Path $dist "OmniTune-$Version-win64.zip.sha256")
)
foreach ($asset in $assets) {
    if (-not (Test-Path -LiteralPath $asset -PathType Leaf)) { throw "Missing release asset: $asset" }
}
# Include detached ECDSA P-256 signature sidecars produced when OMNITUNE_RELEASE_SIGNING_KEY_* is set.
foreach ($sig in @(
    (Join-Path $dist "OmniTune-$Version-setup.exe.sig"),
    (Join-Path $dist "OmniTune-$Version-win64.zip.sig")
)) {
    if (Test-Path -LiteralPath $sig -PathType Leaf) { $assets += $sig }
}

$exists = $false
& gh release view $tag --repo soupashh-ship-it/OmniTune-Windows 2>$null | Out-Null
if ($LASTEXITCODE -eq 0) { $exists = $true }

if ($exists) {
    if (-not $UpdateExisting) {
        throw "Release $tag already exists. Pass -UpdateExisting to replace its assets and notes."
    }
    & gh release upload $tag @assets --clobber --repo soupashh-ship-it/OmniTune-Windows
    if ($LASTEXITCODE -ne 0) { throw 'Failed uploading native release assets.' }
    & gh release edit $tag --title "OmniTune $Version (Windows x64)" --notes-file $notesFile --repo soupashh-ship-it/OmniTune-Windows
    if ($LASTEXITCODE -ne 0) { throw 'Failed updating release notes.' }
} else {
    $createArgs = @(
        'release', 'create', $tag,
        '--repo', 'soupashh-ship-it/OmniTune-Windows',
        '--target', $target,
        '--title', "OmniTune $Version (Windows x64)",
        '--notes-file', $notesFile
    )
    if ($Draft) { $createArgs += '--draft' }
    if ($Prerelease) { $createArgs += '--prerelease' }
    $createArgs += $assets
    & gh @createArgs
    if ($LASTEXITCODE -ne 0) { throw "Failed creating GitHub release $tag." }
}
