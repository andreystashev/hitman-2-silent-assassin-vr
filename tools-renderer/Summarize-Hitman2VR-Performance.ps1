param(
    [string[]]$Path = @((Join-Path (Split-Path $PSScriptRoot) 'Hitman2VR-performance.jsonl')),
    [ValidateSet('Game','Optic','All')][string]$Context = 'Game',
    [switch]$AsJson
)
$ErrorActionPreference = 'Stop'
$samples = New-Object 'System.Collections.Generic.List[object]'
$seen = New-Object 'System.Collections.Generic.HashSet[string]'
$invalid = 0
foreach ($pattern in $Path) {
    foreach ($resolved in @(Resolve-Path -Path $pattern -ErrorAction SilentlyContinue)) {
        if (-not $seen.Add($resolved.Path)) { continue }
        foreach ($line in [IO.File]::ReadLines($resolved.Path)) {
            if (-not $line.Trim()) { continue }
            try { $sample = $line | ConvertFrom-Json } catch { $invalid++; continue }
            # A writer may still be appending the last line. Startup, context
            # switches and reset intervals do not describe one stable workload.
            if ($sample.schema -ne 1 -or $sample.baseline -or $sample.transition -or $sample.counterReset -or
                -not $sample.focused -or -not $sample.ready -or $sample.dtMs -le 0 -or
                $sample.delta.presents -le 0) { continue }
            if ($Context -eq 'Game' -and $sample.context -ne 2) { continue }
            if ($Context -eq 'Optic' -and $sample.context -notin 7,8) { continue }
            $sample | Add-Member -NotePropertyName sourceLog -NotePropertyValue $resolved.Path
            $nightvisionState=if($sample.nightvisionObserved -ne $true){'unknown'}elseif($sample.nightvision){'on'}else{'off'}
            $sample | Add-Member -NotePropertyName nightvisionState -NotePropertyValue $nightvisionState
            $samples.Add($sample)
        }
    }
}
if (-not $samples.Count) {
    if ($AsJson) { '[]' } else { Write-Host 'No stable performance samples yet. Run a mission in VR first.' }
    exit 0
}
function Sum-Value($items, [scriptblock]$select) {
    [double]$total = 0
    foreach ($item in $items) { $total += [double](& $select $item) }
    return $total
}
$results = @($samples | Group-Object gameBuild,gameExeSha256,renderer,session,width,height,context,nightvisionState,optic | ForEach-Object {
    $items = @($_.Group)
    $first = $items[0]
    $milliseconds = Sum-Value $items { param($s) $s.dtMs }
    $presents = Sum-Value $items { param($s) $s.delta.presents }
    $pairs = Sum-Value $items { param($s) $s.delta.stereoPairs }
    $submits = Sum-Value $items { param($s) $s.delta.hostSubmits }
    $gl = $first.renderer -eq 'OpenGL'
    $replay = Sum-Value $items { param($s) $s.timings.glReplay.totalUs }
    $readback = if ($gl) {
        Sum-Value $items { param($s) $s.timings.glReadback.totalUs }
    } else {
        (Sum-Value $items { param($s) $s.timings.d3dCopy.totalUs }) +
        (Sum-Value $items { param($s) $s.timings.d3dLock.totalUs })
    }
    $publish = if ($gl) {
        Sum-Value $items { param($s) $s.timings.glPublish.totalUs }
    } else { Sum-Value $items { param($s) $s.timings.d3dPublish.totalUs } }
    $wait = if ($gl) {
        Sum-Value $items { param($s) $s.timings.glPresent.totalUs }
    } else { Sum-Value $items { param($s) $s.timings.d3dPresent.totalUs } }
    [pscustomobject][ordered]@{
        GameBuild = if($first.gameBuild){$first.gameBuild}else{'Unknown'}
        GameExeSha256 = $first.gameExeSha256
        Renderer = $first.renderer
        Session = $first.session
        Resolution = '{0}x{1}' -f $first.width,$first.height
        Context = $first.context
        Nightvision = $first.nightvisionState
        Optic = $first.optic
        Samples = $items.Count
        Seconds = [Math]::Round($milliseconds / 1000, 2)
        GameFPS = [Math]::Round($presents * 1000 / $milliseconds, 2)
        StereoPairsHz = [Math]::Round($pairs * 1000 / $milliseconds, 2)
        HostSubmitHz = [Math]::Round($submits * 1000 / $milliseconds, 2)
        FrameMs = [Math]::Round($milliseconds / $presents, 3)
        ReplayMs = [Math]::Round($replay / $presents / 1000, 3)
        ReadbackMs = [Math]::Round($readback / $presents / 1000, 3)
        PublishMs = [Math]::Round($publish / $presents / 1000, 3)
        PresentMs = [Math]::Round($wait / $presents / 1000, 3)
        Failures = Sum-Value $items { param($s) $s.delta.failures }
        Log = $first.sourceLog
    }
})
if ($AsJson) { ConvertTo-Json -InputObject $results -Depth 5; exit 0 }
$results | Format-Table GameBuild,Renderer,Resolution,Nightvision,Samples,Seconds,GameFPS,StereoPairsHz,HostSubmitHz,FrameMs,ReplayMs,ReadbackMs,PublishMs,PresentMs -AutoSize
Write-Host 'GameFPS = game updates; StereoPairsHz = fresh complete eye pairs; HostSubmitHz may include repeated images.'
Write-Host 'Stage times are CPU wall time per game present, including waits. They are not GPU-only measurements.'
Write-Host 'Compare the same location, resolution, view direction, weapon and NVG state. Sessions and contexts are kept separate.'
if ($invalid) { Write-Host "Ignored $invalid incomplete or invalid JSON lines." }
