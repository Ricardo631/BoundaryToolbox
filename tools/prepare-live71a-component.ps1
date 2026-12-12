#requires -Version 7.0
param([Parameter(Mandatory)][string]$Payload,[Parameter(Mandatory)][string]$Destination)
$ErrorActionPreference = 'Stop'
$pin = (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'live71a.sha256') -Raw).Trim()
if ((Get-FileHash -LiteralPath $Payload).Hash -ne $pin) { throw 'Unexpected live71a build.' }
$out = [IO.Path]::GetFullPath($Destination)
[void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($out))
[IO.File]::Copy((Resolve-Path -LiteralPath $Payload).Path, $out, $false)
if ((Get-FileHash -LiteralPath $out).Hash -ne $pin) { throw 'Copy verification failed.' }
