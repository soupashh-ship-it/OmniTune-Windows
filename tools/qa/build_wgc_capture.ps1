param(
    [string] $BuildDirectory = (Join-Path $env:TEMP 'OmniTuneWgcCaptureBuild'),
    [switch] $Force
)

$ErrorActionPreference = 'Stop'
$sourceDirectory = Join-Path $PSScriptRoot 'wgc_capture'
$executable = Join-Path $BuildDirectory 'omnitune_wgc_capture.exe'
$sources = @(Get-ChildItem -LiteralPath $sourceDirectory -File -Recurse)
$newestSource = ($sources | Measure-Object -Property LastWriteTime -Maximum).Maximum
$needsBuild = $Force -or -not (Test-Path -LiteralPath $executable)
if (-not $needsBuild) { $needsBuild = (Get-Item -LiteralPath $executable).LastWriteTime -lt $newestSource }

if ($needsBuild) {
    $vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) { throw 'Could not locate Visual Studio Installer vswhere.exe.' }
    $rawInstall = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
    $installation = if ($rawInstall) { $rawInstall.Trim() } else { '' }
    if (-not $installation) { throw 'Could not locate the Visual Studio C++ x64 build tools.' }
    $vcvars = Join-Path $installation 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path -LiteralPath $vcvars)) { throw "Visual Studio x64 environment script is missing at $vcvars." }
    $cmake = (Get-Command cmake.exe -ErrorAction Stop).Source

    # Import MSVC environment into this PowerShell process via an env var so paths cannot be shell-interpreted.
    $env:OT_VCVARS_SCRIPT = $vcvars
    try {
        $envDump = & cmd.exe /d /c 'call "%OT_VCVARS_SCRIPT%" >nul && set'
        if ($LASTEXITCODE -ne 0) { throw "Failed to initialize Visual Studio x64 environment (exit $LASTEXITCODE)." }
    } finally {
        Remove-Item Env:OT_VCVARS_SCRIPT -ErrorAction SilentlyContinue
    }
    foreach ($line in $envDump) {
        if ($line -is [string] -and $line -match '^([^=]+)=(.*)$') {
            Set-Item -LiteralPath ("Env:" + $Matches[1]) -Value $Matches[2]
        }
    }

    & $cmake -S $sourceDirectory -B $BuildDirectory -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release
    if ($LASTEXITCODE -ne 0) { throw "Windows Graphics Capture helper configure failed with exit $LASTEXITCODE." }
    & $cmake --build $BuildDirectory --config Release
    if ($LASTEXITCODE -ne 0) { throw "Windows Graphics Capture helper build failed with exit $LASTEXITCODE." }
}

if (-not (Test-Path -LiteralPath $executable)) { throw 'Windows Graphics Capture helper was not produced.' }
Get-Item -LiteralPath $executable
