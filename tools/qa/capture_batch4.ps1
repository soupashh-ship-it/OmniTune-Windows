param(
    [Parameter(Mandatory=$true)][string]$Exe,
    [Parameter(Mandatory=$true)][string]$OutputDirectory,
    [string[]]$Only = @()
)
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path -LiteralPath $Exe).Path
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$profile = (& python (Join-Path $PSScriptRoot 'seed_batch4_profile.py') | Select-Object -Last 1).Trim()
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath (Join-Path $profile '.batch4-sanitized-qa'))) { throw 'QA profile creation failed.' }
$helper = & (Join-Path $PSScriptRoot 'build_wgc_capture.ps1')
$cases = @(
    @('settings-general','settings','general'), @('settings-appearance','settings','appearance'),
    @('settings-audio','settings','audio'), @('settings-library','settings','library'),
    @('settings-downloads','settings','downloads'), @('settings-account','settings','account'),
    @('settings-shortcuts','settings','shortcuts'), @('settings-privacy','settings','privacy'),
    @('settings-updates','settings','updates'), @('settings-podcasts','settings','podcasts'),
    @('settings-filters','settings','filters'), @('settings-video','settings','video'),
    @('settings-lyrics','settings','lyrics'), @('settings-remote','settings','remote'),
    @('artist-banner','artist',''),
    @('queue','home','queue'), @('queue-history','home','queue-history'),
    @('lyrics','now-playing','lyrics-full'), @('equalizer','equalizer',''),
    @('cast','home','cast'), @('now-playing','now-playing',''),
    @('shortcuts','home','shortcuts-sheet'),
    @('menu-track','liked-songs','menu-track'), @('menu-card','home','menu-card'),
    @('menu-artist','library','menu-artist'), @('menu-playlist','library','menu-playlist'),
    @('menu-sidebar-playlist','home','menu-sidebar-playlist'), @('menu-queue','home','menu-queue'),
    @('dialog-create','library','dialog-create'), @('dialog-rename','library','dialog-rename'),
    @('dialog-delete','library','dialog-delete'), @('dialog-add','library','dialog-add'),
    @('dialog-blend','library','dialog-blend'), @('dialog-account','settings','dialog-account'),
    @('toast','home','toast'), @('tooltip','home','tooltip'),
    @('focus-ring','settings','focus-ring'), @('skeleton','liked-songs','skeleton'),
    @('empty','downloads',''),
    @('mini','home','mini'), @('fullscreen','now-playing','fullscreen')
)
if ($Only.Count) { $cases = @($cases | Where-Object { $Only -contains $_[0] }) }
$oldData=$env:OMNITUNE_DATA_DIR
$oldMode=$env:OMNITUNE_BATCH3_FIXTURE
try {
    $env:OMNITUNE_DATA_DIR=$profile
    $env:OMNITUNE_BATCH3_FIXTURE='batch4'
    foreach ($size in @(@(1440,900),@(1024,680))) {
        foreach ($case in $cases) {
            if ($case[0] -in @('mini','fullscreen') -and $size[0] -ne 1440) { continue }
            $arguments = @('--route', $case[1])
            if ($case[2]) { $arguments += @('--open-card', $case[2]) }
            $process = Start-Process -FilePath $Exe -ArgumentList $arguments -PassThru
            try {
                $deadline=[DateTime]::UtcNow.AddSeconds(25)
                do {
                    Start-Sleep -Milliseconds 200
                    $process.Refresh()
                    if ($process.HasExited) { throw "OmniTune exited before capture for $($case[0])." }
                } while ($process.MainWindowHandle -eq [IntPtr]::Zero -and [DateTime]::UtcNow -lt $deadline)
                if ($process.MainWindowHandle -eq [IntPtr]::Zero) { throw 'Window did not appear.' }
                Start-Sleep -Milliseconds 900
                if ($case[0] -in @('mini','fullscreen')) {
                    $nativeDir=Join-Path $OutputDirectory 'native'
                    [IO.Directory]::CreateDirectory($nativeDir) | Out-Null
                    $file=Join-Path $nativeDir ($case[0]+'.png')
                    if ($case[0] -eq 'mini') {
                        & $helper.FullName $process.Id $file 'OmniTune Mini Player'
                        if ($LASTEXITCODE -ne 0) { throw 'Mini-player capture failed.' }
                    } else {
                        & (Join-Path $PSScriptRoot 'capture_omnitune_client_wgc.ps1') -OutputPath $file -ProcessId $process.Id -Activate -CaptureExecutable $helper.FullName | Out-Null
                    }
                    Write-Output $file
                    continue
                }
                $file=Join-Path $OutputDirectory ("{0}x{1}\{2}.png" -f $size[0],$size[1],$case[0])
                & (Join-Path $PSScriptRoot 'capture_omnitune_client_wgc.ps1') -OutputPath $file -ProcessId $process.Id -ClientWidth $size[0] -ClientHeight $size[1] -Activate -CaptureExecutable $helper.FullName | Out-Null
                Write-Output $file
            } finally {
                if (-not $process.HasExited) {
                    [void]$process.CloseMainWindow()
                    if (-not $process.WaitForExit(8000)) { $process.Kill(); $process.WaitForExit() }
                }
            }
        }
    }
} finally {
    $env:OMNITUNE_DATA_DIR=$oldData
    $env:OMNITUNE_BATCH3_FIXTURE=$oldMode
}
