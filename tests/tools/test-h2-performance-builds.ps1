$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot)
$log=Join-Path $root ('.cache-build\performance-builds-'+[guid]::NewGuid().ToString('N')+'.jsonl')
try {
    $rows=foreach($build in @('Steam','GOG')){
        [ordered]@{schema=1;gameBuild=$build;gameExeSha256=$build;renderer='OpenGL';session='same-session';width=1920;height=1080;
            context=2;nightvision=$false;nightvisionObserved=$true;optic=0;focused=$true;ready=$true;baseline=$false;transition=$false;counterReset=$false;dtMs=1000;
            delta=@{presents=30;stereoPairs=30;hostSubmits=72;failures=0};
            timings=@{glReplay=@{totalUs=1000};glReadback=@{totalUs=1000};glPublish=@{totalUs=0};glPresent=@{totalUs=0}}} | ConvertTo-Json -Depth 6 -Compress
    }
    [IO.File]::WriteAllLines($log,[string[]]$rows,[Text.UTF8Encoding]::new($false))
    $json=& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot '../../tools-renderer/Summarize-Hitman2VR-Performance.ps1') -Path $log -AsJson
    if($LASTEXITCODE -ne 0){throw 'Performance summary failed'}
    $result=$json | ConvertFrom-Json
    if($result.Count -ne 2 -or @($result | Where-Object GameBuild -eq 'Steam').Count -ne 1 -or @($result | Where-Object GameBuild -eq 'GOG').Count -ne 1){throw 'Performance results combined different executable builds'}
    Write-Host 'Performance reports retain separate Steam and legacy results PASS'
} finally {if(Test-Path -LiteralPath $log){Remove-Item -LiteralPath $log}}
