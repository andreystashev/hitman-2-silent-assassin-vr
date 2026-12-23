Set-StrictMode -Version 2

$script:H2Builds=@{
    'f85765f1b36734165fc22122050ca39ca1b8873f9b2d430b50a8271cde5d5136'='Steam'
    'd885070dca88972a31e0c3eea298ae5c51a6e597350832a7dca2d1b2bbd1a621'='GOG'
}
$script:H2Renderers=@{
    Steam=@{OpenGL='d81d5bc9802ca9252d0ca93d080179bdfc0a1058306eeb3524082837e9c65688';D3D='e9aff44931aa6c361fdcc49d1f5969d19777923c8f6c2c2e18e439bfd53c871d'}
    GOG=@{OpenGL='42b9fa076a22c53b6dbad592e7c4b035d672209a7df5f0dbfaf2b2c56447df4c';D3D='94e9cb9ec5b61852848e383155e2c78cbf73a8965e0bbcbbdf90c4962d0b72b8'}
}

function Get-H2GameBuild {
    param([Parameter(Mandatory=$true)][string]$GameExecutable)
    if([IO.Path]::GetFileName($GameExecutable) -ine 'hitman2.exe' -or -not(Test-Path -LiteralPath $GameExecutable -PathType Leaf)){
        throw 'Select an existing hitman2.exe from the supported Steam or legacy installation.'
    }
    $hash=(Get-FileHash -LiteralPath $GameExecutable -Algorithm SHA256).Hash.ToLowerInvariant()
    if(-not $script:H2Builds.ContainsKey($hash)){throw "Unsupported Hitman 2 executable (SHA256 $hash)."}
    return $script:H2Builds[$hash]
}

function Get-H2RendererSha256 {
    param([Parameter(Mandatory=$true)][ValidateSet('Steam','GOG')][string]$Build,
          [Parameter(Mandatory=$true)][ValidateSet('OpenGL','D3D')][string]$Renderer)
    return $script:H2Renderers[$Build][$Renderer]
}

function Read-H2Vdf([string]$Path){
    try{
        if(-not(Test-Path -LiteralPath $Path -PathType Leaf)){return ''}
        if((Get-Item -LiteralPath $Path).Length -gt 1MB){return ''}
        return [IO.File]::ReadAllText($Path)
    }catch{return ''}
}
function Get-H2VdfValues([string]$Text,[string]$Name){
    $pattern='"'+[regex]::Escape($Name)+'"\s*"((?:\\.|[^"\\])*)"'
    foreach($match in [regex]::Matches($Text,$pattern,[Text.RegularExpressions.RegexOptions]::IgnoreCase)){
        # Valve KeyValues escapes quotes and backslashes in paths.
        [regex]::Replace($match.Groups[1].Value,'\\([\\"])','$1')
    }
}
function Get-H2SteamRoots {
    foreach($key in @('HKCU:\Software\Valve\Steam','HKLM:\Software\WOW6432Node\Valve\Steam','HKLM:\Software\Valve\Steam')){
        $entry=Get-ItemProperty -LiteralPath $key -ErrorAction SilentlyContinue
        if($entry){foreach($name in @('SteamPath','InstallPath')){if($entry.PSObject.Properties[$name]){[string]$entry.$name}}}
    }
    $programs=[Environment]::GetFolderPath('ProgramFilesX86')
    if($programs){Join-Path $programs 'Steam'}
}
function Get-H2GameInstallations {
    param([string[]]$SteamRoots,[string]$LegacyGameExecutable='')
    if(-not $PSBoundParameters.ContainsKey('SteamRoots')){$SteamRoots=@(Get-H2SteamRoots)}
    $libraries=New-Object 'System.Collections.Generic.List[string]'
    foreach($root in $SteamRoots){
        if(-not $root -or -not [IO.Path]::IsPathRooted($root)){continue}
        $libraries.Add([IO.Path]::GetFullPath($root))
        $vdf=Read-H2Vdf (Join-Path $root 'steamapps\libraryfolders.vdf')
        foreach($path in @(Get-H2VdfValues $vdf 'path')){
            if($path -and [IO.Path]::IsPathRooted($path)){$libraries.Add([IO.Path]::GetFullPath($path))}
        }
        # Older Steam clients store each library directly under its numeric key.
        foreach($match in [regex]::Matches($vdf,'"\d+"\s*"((?:\\.|[^"\\])*)"')){
            $path=[regex]::Replace($match.Groups[1].Value,'\\([\\"])','$1')
            if($path -and [IO.Path]::IsPathRooted($path)){$libraries.Add([IO.Path]::GetFullPath($path))}
        }
    }
    $seen=@{}
    foreach($library in @($libraries | Select-Object -Unique)){
        $manifest=Read-H2Vdf (Join-Path $library 'steamapps\appmanifest_6850.acf')
        $appIds=@(Get-H2VdfValues $manifest 'appid');$folders=@(Get-H2VdfValues $manifest 'installdir')
        if($appIds.Count -ne 1 -or $appIds[0] -ne '6850' -or $folders.Count -ne 1){continue}
        $folder=$folders[0]
        if(-not $folder -or $folder -eq '.' -or $folder -eq '..' -or $folder.IndexOfAny([IO.Path]::GetInvalidFileNameChars()) -ge 0){continue}
        $exe=Join-Path (Join-Path (Join-Path $library 'steamapps\common') $folder) 'hitman2.exe'
        if(-not(Test-Path -LiteralPath $exe -PathType Leaf)){continue}
        try{$build=Get-H2GameBuild $exe}catch{continue}
        if($build -ne 'Steam'){continue}
        $exe=(Resolve-Path -LiteralPath $exe).ProviderPath
        if(-not $seen.ContainsKey($exe)){$seen[$exe]=$true;[pscustomobject]@{GameExecutable=$exe;Build=$build}}
    }
    if($LegacyGameExecutable -and (Test-Path -LiteralPath $LegacyGameExecutable -PathType Leaf)){
        try{$build=Get-H2GameBuild $LegacyGameExecutable}catch{return}
        $exe=(Resolve-Path -LiteralPath $LegacyGameExecutable).ProviderPath
        if(-not $seen.ContainsKey($exe)){[pscustomobject]@{GameExecutable=$exe;Build=$build}}
    }
}

function Resolve-H2GameExecutable {
    param([string]$GameExecutable,[string[]]$SteamRoots,[string]$LegacyGameExecutable='')
    if($GameExecutable){
        if($GameExecutable -notmatch '^(?:[A-Za-z]:[\\/]|\\\\[^\\/]+[\\/][^\\/]+[\\/])'){throw 'GameExe must be an absolute path.'}
        Get-H2GameBuild $GameExecutable | Out-Null
        return (Resolve-Path -LiteralPath $GameExecutable -ErrorAction Stop).ProviderPath
    }
    $options=@{LegacyGameExecutable=$LegacyGameExecutable}
    if($PSBoundParameters.ContainsKey('SteamRoots')){$options.SteamRoots=$SteamRoots}
    $installations=@(Get-H2GameInstallations @options)
    if(-not $installations.Count){throw 'No supported Hitman 2 installation found. Install Steam app 6850 or select the legacy hitman2.exe explicitly.'}
    return $installations[0].GameExecutable
}

function Get-H2RendererRunningProcesses {
    @(Get-Process -Name hitman2,Hitman2VRHost,Hitman2OpenXRHost -ErrorAction SilentlyContinue)
}

function Assert-H2RendererStopped {
    if(@(Get-H2RendererRunningProcesses).Count){throw 'Close Hitman 2 and its VR host before changing or recovering the renderer.'}
}

function Enter-H2RendererSession {
    param([Parameter(Mandatory=$true)][string]$GameDirectory)
    $game=(Resolve-Path -LiteralPath $GameDirectory -ErrorAction Stop).ProviderPath
    $identity=[IO.Path]::GetFullPath($game).TrimEnd([char[]]'\/').ToUpperInvariant()
    $sha=[Security.Cryptography.SHA256]::Create()
    try{$digest=([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($identity)))).Replace('-','')}finally{$sha.Dispose()}
    $mutex=New-Object Threading.Mutex($false,('Local\Hitman2VR-Renderer-'+$digest))
    $owned=$false
    try{
        try{$owned=$mutex.WaitOne(0)}catch [Threading.AbandonedMutexException]{$owned=$true}
        if(-not $owned){throw 'Another Hitman 2 VR renderer launch is already active for this game. Wait for that session to close.'}
        return [pscustomobject]@{Mutex=$mutex;Owned=$true;GameDirectory=$game}
    }catch{$mutex.Dispose();throw}
}

function Exit-H2RendererSession {
    param($Session)
    if(-not $Session){return}
    try{if($Session.Owned){$Session.Mutex.ReleaseMutex();$Session.Owned=$false}}finally{$Session.Mutex.Dispose()}
}

function Test-H2OpenGLSession {
    param([Parameter(Mandatory=$true)][string]$GameDirectory)
    $journal=Join-Path $GameDirectory '.hitman2-vr-gl-session'
    return (Test-Path -LiteralPath (Join-Path $journal 'active.ini')) -or
        (Test-Path -LiteralPath (Join-Path $journal 'active.sha256'))
}

function Restore-H2OpenGLSession {
    param([Parameter(Mandatory=$true)][string]$GameDirectory,
          [Parameter(Mandatory=$true)][string]$HelperPath)
    if(-not(Test-H2OpenGLSession -GameDirectory $GameDirectory)){return $false}
    Assert-H2RendererStopped
    if(-not(Test-Path -LiteralPath $HelperPath -PathType Leaf)){throw 'H2GLConfig.exe is missing; the unfinished OpenGL session was retained.'}
    # The native helper validates both journal files, their hash, the owned
    # DrawDll value and concurrent changes before restoring only that value.
    # Keep its output out of the preflight/boolean result pipeline.
    try{$output=@(& $HelperPath restore (Join-Path $GameDirectory 'Hitman2.ini') 2>&1)}
    catch{throw ('OpenGL session recovery failed; the INI and backup were retained. '+$_.Exception.Message)}
    if($LASTEXITCODE -ne 0){throw ('OpenGL session recovery failed; the INI and backup were retained. '+($output|Out-String).Trim())}
    if(Test-H2OpenGLSession -GameDirectory $GameDirectory){throw 'OpenGL recovery did not finish archiving its journal; no new game was started.'}
    return $true
}

function Test-H2D3D8OverrideFile([string]$Path){
    try{$item=Get-Item -LiteralPath $Path -Force -ErrorAction Stop}
    catch [System.Management.Automation.ItemNotFoundException]{return $false}
    if($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)){
        throw "The DirectX 8 renderer path must be a regular file: $Path"
    }
    return $true
}

# Call while holding the renderer session and after checking for live games.
# A single same-directory rename doubles as the recovery record.
function Switch-H2D3D8Override {
    param([Parameter(Mandatory=$true)][string]$GameDirectory,[switch]$Restore)
    $local=Join-Path $GameDirectory 'd3d8.dll'
    $parked=Join-Path $GameDirectory '.hitman2-vr-wgc-d3d8.dll'
    if($Restore){$from=$parked;$to=$local}else{$from=$local;$to=$parked}
    if(-not(Test-H2D3D8OverrideFile $from)){return $false}
    if(Test-H2D3D8OverrideFile $to){throw "Both the local DirectX 8 renderer and its WGC recovery copy exist in $GameDirectory."}
    [IO.File]::Move($from,$to)
    return $true
}

Export-ModuleMember -Function Get-H2GameBuild,Get-H2RendererSha256,Get-H2GameInstallations,Resolve-H2GameExecutable,Get-H2RendererRunningProcesses,Assert-H2RendererStopped,Enter-H2RendererSession,Exit-H2RendererSession,Test-H2OpenGLSession,Restore-H2OpenGLSession,Switch-H2D3D8Override
