#requires -Version 7
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Sdk, [Parameter(Mandatory)][string]$Wintun,
      [Parameter(Mandatory)][string]$WebRtc, [string]$CMake = 'cmake', [string]$Generator,
      [string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (!$OutputDirectory) { $OutputDirectory = Join-Path $root 'target/debug/components/steam-link' }
$b = Join-Path $root 'target/steam-link-msvc'
$gen = if ($Generator) { @('-G',$Generator) } else { @() }
& $CMake -S (Join-Path $root 'vendor/connecttool-headless') -B $b @gen -A x64 "-DSTEAMWORKS_PATH_HINT=$Sdk"
if ($LASTEXITCODE) { throw 'CMake configure failed' }
& $CMake --build $b --config Release --parallel 4
if ($LASTEXITCODE) { throw 'CMake build failed' }
& $CMake --install $b --config Release --prefix $OutputDirectory
if ($LASTEXITCODE) { throw 'CMake install failed' }
Copy-Item -LiteralPath $Wintun -Destination (Join-Path $OutputDirectory 'wintun.dll') -Force
Copy-Item -LiteralPath $WebRtc -Destination (Join-Path $OutputDirectory 'steamwebrtc64.dll') -Force
. (Join-Path $PSScriptRoot 'steam-link-component.ps1')
Set-Content -LiteralPath (Join-Path $OutputDirectory 'steam_appid.txt') -Value $BoundaryAppId -Encoding ascii
Assert-SteamComponent $OutputDirectory
foreach ($name in $SteamLinkFiles) { Get-FileHash -LiteralPath (Join-Path $OutputDirectory $name) }
