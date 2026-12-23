$ErrorActionPreference = 'Stop'

function Resolve-VRToolchain([string]$Directory, [string]$Root) {
    if (-not $Directory) { $Directory = $env:VR_TOOLCHAIN }
    if (-not $Directory) {
        $tools = Join-Path $Root 'tools'
        if (Test-Path -LiteralPath $tools -PathType Container) {
            $installation = Get-ChildItem -LiteralPath $tools -Directory -Filter 'llvm-mingw*' |
                Sort-Object Name -Descending | Select-Object -First 1
            if ($installation) { $Directory = $installation.FullName }
        }
    }
    if (-not $Directory -or -not (Test-Path -LiteralPath $Directory -PathType Container)) {
        throw 'LLVM-MinGW was not found. Pass -ToolchainDirectory or set VR_TOOLCHAIN.'
    }
    (Resolve-Path -LiteralPath $Directory).Path
}

function Resolve-H2MetaSdkInclude([string]$Directory) {
    if (-not $Directory) { $Directory = $env:H2_META_SDK }
    if ($Directory) {
        foreach ($relative in @('LibOVR/Include', 'Include', '.')) {
            $include = Join-Path $Directory $relative
            if ((Test-Path -LiteralPath (Join-Path $include 'OVR_CAPI.h') -PathType Leaf) -and
                (Test-Path -LiteralPath (Join-Path $include 'OVR_CAPI_D3D.h') -PathType Leaf)) {
                $version = Get-Content -LiteralPath (Join-Path $include 'OVR_Version.h') -Raw
                if ($version -notmatch '(?m)^#define\s+OVR_MAJOR_VERSION\s+1\b' -or
                    $version -notmatch '(?m)^#define\s+OVR_MINOR_VERSION\s+10\b') {
                    throw 'Use the Meta PC SDK 1.10 headers to preserve the existing host ABI.'
                }
                return (Resolve-Path -LiteralPath $include).Path
            }
        }
    }
    throw 'Meta PC SDK 1.10 headers were not found. Pass -MetaSdkDirectory or set H2_META_SDK. See docs/BUILD.md.'
}

Export-ModuleMember -Function Resolve-VRToolchain, Resolve-H2MetaSdkInclude
