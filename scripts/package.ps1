param(
    [string]$OutDir = (Join-Path $PSScriptRoot "..\dist")
)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$sdl = Join-Path $root "stage\SDL2.dll"
if (-not (Test-Path $sdl)) { throw "stage\SDL2.dll not found. Run build.bat first." }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$out = Join-Path $OutDir "SDL2.dll"
Copy-Item -LiteralPath $sdl -Destination $out -Force
Write-Host "Release binary ready: $out"
