param(
    [ValidateSet('left','right')][string]$Eye='left',
    [ValidateRange(1,60)][int]$Fps=60,
    [ValidateSet('natural','raw')][string]$View='natural',
    [ValidateRange(50,120)][double]$HorizontalFov=90,
    [ValidateSet('auto','software','nvenc')][string]$Encoder='auto',
    [int]$GamePid=0,
    [string]$Output='',
    [ValidateRange(0,86400)][double]$Seconds=0,
    [string]$AudioDevice='',
    [switch]$ListAudioDevices,
    [switch]$NoAudio,
    [switch]$Immediate,
    [switch]$GameOnly
)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=New-Object Text.UTF8Encoding($false)
if(-not $GamePid -and -not $ListAudioDevices){
    $recordGames=@(Get-Process -Name hitman2 -ErrorAction SilentlyContinue)
    if(-not $recordGames.Count){Write-Host 'Waiting for Hitman 2: Silent Assassin VR. Start the game; Ctrl+C cancels.'}
    while(-not $recordGames.Count){
        Start-Sleep -Milliseconds 500
        $recordGames=@(Get-Process -Name hitman2 -ErrorAction SilentlyContinue)
    }
    if($recordGames.Count -ne 1){throw 'More than one Hitman 2 process is running; specify -GamePid.'}
    $GamePid=$recordGames[0].Id
}
$recordScript=Join-Path $PSScriptRoot 'scripts\record-vr.py'
if(-not(Test-Path -LiteralPath $recordScript)){throw "Recorder script missing: $recordScript"}
$recordArgs=@($recordScript,'--pid',"$GamePid",'--eye',$Eye,'--fps',"$Fps",'--seconds',
    $Seconds.ToString([Globalization.CultureInfo]::InvariantCulture),'--view',$View,
    '--horizontal-fov',$HorizontalFov.ToString([Globalization.CultureInfo]::InvariantCulture),'--encoder',$Encoder)
if($Output){$recordArgs+=@('--output',$Output)}
if($AudioDevice){$recordArgs+=@('--audio-device',$AudioDevice)}
if($ListAudioDevices){$recordArgs+='--list-audio-devices'}
if($NoAudio){$recordArgs+='--no-audio'}
if($Immediate){$recordArgs+='--immediate'}
if($GameOnly){$recordArgs+='--game-only'}
& python -X utf8 @recordArgs
if($LASTEXITCODE){throw 'Recording failed; see the message above.'}
