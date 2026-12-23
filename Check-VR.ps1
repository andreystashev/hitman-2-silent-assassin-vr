$ErrorActionPreference='Stop'
$root=$PSScriptRoot
Write-Host "== Files =="
foreach($file in @('Hitman2VR.dll','Hitman2VR.exe','LaunchVR.exe','Hitman2VRHost.exe','Hitman2OpenXRHost.exe','openxr_loader.dll','vr.ini')){
    $path=Join-Path $root $file
    if(Test-Path $path){
        $hash=(Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.Substring(0,16)
        Write-Host ("  {0}  {1}" -f $file,$hash)
    } else { Write-Warning "  $file missing" }
}
Write-Host "== Game status =="
$statusPath=Join-Path $root 'Hitman2VR-status.json'
if(Test-Path $statusPath){
    (Get-Content $statusPath -Raw | ConvertFrom-Json) | Format-List
} else { Write-Host "No Hitman2VR-status.json yet." }
Write-Host "== Host status =="
$hostPath=Join-Path $root 'Hitman2VRHost-status.json'
if(Test-Path $hostPath){
    (Get-Content $hostPath -Raw | ConvertFrom-Json) | Format-List
} else { Write-Host "No Hitman2VRHost-status.json yet." }
Write-Host "== Game audio status =="
$audioPath=Join-Path $root 'Hitman2VR-audio-status.json'
if(Test-Path $audioPath){
    (Get-Content $audioPath -Raw -Encoding UTF8 | ConvertFrom-Json) | Format-List
} else { Write-Host "No Hitman2VR-audio-status.json yet." }
