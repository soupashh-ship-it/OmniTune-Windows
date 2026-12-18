param(
    [Parameter(Mandatory=$true)][string]$Executable,
    [Parameter(Mandatory=$true)][string]$Profile,
    [Parameter(Mandatory=$true)][string]$OutputDirectory,
    [string]$Only = ''
)
$ErrorActionPreference = 'Stop'
$cases = @(
    @('artist','artist','artist'), @('album','album','album'),
    @('track-info','track-info','track-info'), @('playlist','playlists','playlist'),
    @('external','album','external'), @('blend','album','blend'), @('liked','liked','liked'),
    @('downloads','downloads','downloads'), @('downloads-empty','downloads','empty'),
    @('local-files','local-files','local-files'), @('local-files-empty','local-files','empty'),
    @('radio','radio','radio'), @('radio-active','radio','radio-active'), @('podcast-discover','podcasts','podcast-discover'),
    @('podcast-subscriptions','podcasts','podcast-subscriptions'), @('podcast-show','podcasts','podcast-show'),
    @('stats-7d','stats','stats-7d'), @('stats-30d','stats','stats-30d'),
    @('stats-6m','stats','stats-6m'), @('stats-all','stats','stats-all'), @('stats-empty','stats','stats-empty')
)
$priorData = $env:OMNITUNE_DATA_DIR
$priorFixture = $env:OMNITUNE_BATCH3_FIXTURE
try {
    $env:OMNITUNE_DATA_DIR = (Resolve-Path $Profile).Path
    if (!(Test-Path (Join-Path $Profile '.batch3-qa'))) { throw 'Missing isolated fixture marker' }
    [IO.Directory]::CreateDirectory($OutputDirectory) | Out-Null
    $capture = Join-Path $PSScriptRoot 'capture_omnitune_client_wgc.ps1'
    $helper = (& (Join-Path $PSScriptRoot 'build_wgc_capture.ps1')).FullName
    foreach ($case in $cases) {
        $name, $route, $mode = $case
        if ($Only -and $name -notin $Only.Split(',')) { continue }
        $env:OMNITUNE_BATCH3_FIXTURE = $mode
        $process = Start-Process -FilePath $Executable -ArgumentList '--route',$route -PassThru
        try {
            for ($i=0; $i -lt 100; $i++) {
                $process.Refresh()
                if ($process.HasExited) { throw "$name exited early with $($process.ExitCode)" }
                if ($process.MainWindowHandle -ne 0) { break }
                Start-Sleep -Milliseconds 150
            }
            Start-Sleep -Milliseconds 1200
            foreach ($size in @(@(1440,900),@(1024,680))) {
                $out = Join-Path $OutputDirectory ("${name}_$($size[0])x$($size[1]).png")
                & $capture -OutputPath $out -ProcessId $process.Id -ClientWidth $size[0] -ClientHeight $size[1] -Activate -CaptureExecutable $helper | Out-Null
            }
            Write-Output "Captured $name"
        } finally {
            $process.Refresh()
            if (!$process.HasExited) {
                [void]$process.CloseMainWindow()
                if (!$process.WaitForExit(8000)) { $process.Kill(); $process.WaitForExit(); Write-Warning "$name required termination" }
            }
            $process.Dispose()
        }
    }
} finally {
    $env:OMNITUNE_DATA_DIR = $priorData
    $env:OMNITUNE_BATCH3_FIXTURE = $priorFixture
}
