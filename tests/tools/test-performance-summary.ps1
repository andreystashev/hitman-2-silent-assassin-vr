$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot)
$log=Join-Path $root '.cache-build/performance-summary-test.jsonl'
$rows=@()
function Row($renderer,$session,$dt,$presents,$pairs,$submits,$replay,$readback,$baseline=$false,$transition=$false){
    [ordered]@{schema=1;renderer=$renderer;session=$session;width=1920;height=1080;context=2;nightvision=$false;nightvisionObserved=$true;optic=0;focused=$true;ready=$true;baseline=$baseline;transition=$transition;counterReset=$false;dtMs=$dt
        delta=@{presents=$presents;stereoPairs=$pairs;hostSubmits=$submits;failures=0}
        timings=@{glReplay=@{totalUs=$replay};glReadback=@{totalUs=$readback};glPublish=@{totalUs=0};glPresent=@{totalUs=0};d3dCopy=@{totalUs=100000};d3dLock=@{totalUs=50000};d3dPublish=@{totalUs=0};d3dPresent=@{totalUs=0}}}
}
$rows+=Row 'OpenGL' 'a' 1000 30 30 72 300000 60000
$rows+=Row 'OpenGL' 'a' 2000 50 50 144 1000000 200000
$rows+=Row 'OpenGL' 'a' 1000 1000 1000 1000 999999 0 $true
$rows+=Row 'OpenGL' 'a' 1000 1000 1000 1000 999999 0 $false $true
$rows+=Row 'Original' 'b' 1000 90 45 72 0 0
$unknown=Row 'OpenGL' 'a' 1000 10 10 72 0 0
$unknown.nightvisionObserved=$false
$rows+=$unknown
[IO.File]::WriteAllLines($log,@($rows | ForEach-Object { $_ | ConvertTo-Json -Depth 8 -Compress }),[Text.UTF8Encoding]::new($false))
$json=& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'tools-renderer/Summarize-Hitman2VR-Performance.ps1') -Path $log -AsJson
if($LASTEXITCODE -ne 0){throw 'Summary script failed'}
$result=$json | ConvertFrom-Json
if($result.Count -ne 3){throw 'Renderer sessions or unknown NVG state were incorrectly combined'}
$gl=$result | Where-Object { $_.Renderer -eq 'OpenGL' -and $_.Nightvision -eq 'off' }
$d3d=$result | Where-Object Renderer -eq 'Original'
if($gl.Samples -ne 2 -or $gl.Seconds -ne 3 -or $gl.GameFPS -ne 26.67 -or $gl.HostSubmitHz -ne 72 -or $gl.ReplayMs -ne 16.25 -or $gl.ReadbackMs -ne 3.25){throw 'Weighted intervals or transition filtering are wrong'}
if($d3d.GameFPS -ne 90 -or $d3d.StereoPairsHz -ne 45 -or $d3d.ReadbackMs -ne 1.667){throw 'D3D paired-eye or readback costs are wrong'}
if(@($result | Where-Object Nightvision -eq 'unknown').Count -ne 1){throw 'Unknown NVG state must stay separate from known-off'}
Write-Host 'Performance report: weighted renderer comparison and transition filtering PASS'
