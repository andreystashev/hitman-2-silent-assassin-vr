[CmdletBinding(SupportsShouldProcess=$true,ConfirmImpact='Medium')]
param([ValidateSet('Preflight','Enable','Restore','Original')][string]$Action='Preflight',
      [Parameter(Mandatory=$true)][string]$GameDirectory,[string]$BundleDirectory,[string]$BackupDirectory)
$ErrorActionPreference='Stop'
if(-not $BundleDirectory){$BundleDirectory=Join-Path (Split-Path $PSScriptRoot) '.cache-build\h2-dxvk-3.1.1-x86'}
Import-Module (Join-Path $PSScriptRoot 'h2-dxvk-switch.psm1') -Force
$arguments=@{Action=$Action;GameDirectory=$GameDirectory;BundleDirectory=$BundleDirectory}
if($BackupDirectory){$arguments.BackupDirectory=$BackupDirectory}
if($WhatIfPreference){$arguments.WhatIf=$true}
if($PSBoundParameters.ContainsKey('Confirm')){$arguments.Confirm=$PSBoundParameters.Confirm}
Invoke-H2RendererTrial @arguments
