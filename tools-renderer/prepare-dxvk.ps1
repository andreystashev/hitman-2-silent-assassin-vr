param(
    [string]$SourceDirectory,
    [string]$OutputDirectory
)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
$taskRootEntry=Get-Item -LiteralPath $root -Force
if($taskRootEntry.LinkType){
    $taskRootTargets=@($taskRootEntry.Target)
    if($taskRootTargets.Count -ne 1 -or -not $taskRootTargets[0]){throw 'Cannot resolve the H2 checkout directory link.'}
    $taskRootTarget=$taskRootTargets[0]
    if(-not [IO.Path]::IsPathRooted($taskRootTarget)){$taskRootTarget=Join-Path (Split-Path -Parent $root) $taskRootTarget}
    $root=[IO.Path]::GetFullPath($taskRootTarget)
}
$target = if ($OutputDirectory) { $OutputDirectory } else { Join-Path $root '.cache-build/h2-dxvk-3.1.1-x86' }
$releaseUrl = 'https://github.com/doitsujin/dxvk/releases/tag/v3.1.1'
$archiveHash = '40565b4a724aadc4433fa4e010b4b23916d9b1f1baeee64e17186db94f54e608'
$expected=[ordered]@{
    'd3d8.dll'='9152ba43386e756790a66f61cdcee01b3287d156d4161c7456d816faa82fc364'
    'd3d9.dll'='265888c31ca78dffa290c39cb7e50bfb02762590e41927906e46fb32f01497fa'
    'LICENSE'='a5cb1a6ded7d2d7e92d550ba28edd21be2d1d4044662b399887351023e30ce64'
}
if (-not $SourceDirectory) {
    if (Test-Path -LiteralPath (Join-Path $target 'provenance.json') -PathType Leaf) {
        $SourceDirectory = $target
    } else {
        $download = Join-Path (Split-Path -Parent $target) ('dxvk-download-' + [guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Force $download | Out-Null
        $archive = Join-Path $download 'dxvk-3.1.1.tar.gz'
        $archiveUrl = 'https://github.com/doitsujin/dxvk/releases/download/v3.1.1/dxvk-3.1.1.tar.gz'
        Invoke-WebRequest -UseBasicParsing -Uri $archiveUrl -OutFile $archive
        if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $archiveHash) {
            throw 'DXVK 3.1.1 archive hash mismatch.'
        }
        & tar.exe -xf $archive -C $download 'dxvk-3.1.1/x32/d3d8.dll' 'dxvk-3.1.1/x32/d3d9.dll'
        if ($LASTEXITCODE -ne 0) { throw 'DXVK x86 extraction failed.' }
        $SourceDirectory = Join-Path $download 'dxvk-3.1.1/x32'
        $licenseUrl = 'https://raw.githubusercontent.com/doitsujin/dxvk/v3.1.1/LICENSE'
        Invoke-WebRequest -UseBasicParsing -Uri $licenseUrl -OutFile (Join-Path $SourceDirectory 'LICENSE')
    }
}
foreach($name in $expected.Keys){
    $file=Join-Path $SourceDirectory $name
    if(-not (Test-Path -LiteralPath $file -PathType Leaf) -or (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected[$name]){
        throw "Missing or unverified DXVK source: $name"
    }
    if($name.EndsWith('.dll')){
        $bytes=[IO.File]::ReadAllBytes($file);$offset=[BitConverter]::ToInt32($bytes,0x3C)
        if($bytes[0] -ne 0x4D -or $bytes[1] -ne 0x5A -or $offset -lt 0 -or $offset -gt $bytes.Length-6 -or
           [BitConverter]::ToUInt32($bytes,$offset) -ne 0x4550 -or [BitConverter]::ToUInt16($bytes,$offset+4) -ne 0x14c){throw "Expected PE32 x86: $name"}
    }
}
New-Item -ItemType Directory -Path $target -Force | Out-Null
foreach($name in $expected.Keys){
    $output=Join-Path $target $name
    if(Test-Path -LiteralPath $output){
        if((Get-FileHash -LiteralPath $output -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected[$name]){throw "Existing staged file differs: $name"}
    }else{Copy-Item -LiteralPath (Join-Path $SourceDirectory $name) -Destination $output}
    if((Get-FileHash -LiteralPath $output -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected[$name]){throw "Staged file hash mismatch: $name"}
}
$provenance=[ordered]@{release='DXVK 3.1.1';source=$releaseUrl;
    archiveSha256=$archiveHash;architecture='x86';files=$expected;
    purpose='Isolated staging only; no game files or running process changed.'}
$manifest=Join-Path $target 'provenance.json'
if(Test-Path -LiteralPath $manifest){
    $existing=Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
    if($existing.release -ne $provenance.release -or $existing.source -ne $provenance.source -or
       $existing.archiveSha256 -ne $provenance.archiveSha256 -or $existing.architecture -ne 'x86'){
        throw 'Existing provenance does not match the verified release; no file was overwritten.'
    }
    foreach($name in $expected.Keys){if($existing.files.$name -ne $expected[$name]){throw "Existing provenance hash differs: $name"}}
}else{[IO.File]::WriteAllText($manifest,($provenance | ConvertTo-Json -Depth 5),(New-Object Text.UTF8Encoding($false)))}
Write-Output "DXVK files verified and staged at $target"
