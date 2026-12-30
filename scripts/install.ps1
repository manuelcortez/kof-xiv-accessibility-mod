param(
    [string]$GameDir = "C:\Program Files (x86)\Steam\steamapps\common\THE KING OF FIGHTERS XIV"
)
$ErrorActionPreference = "Stop"
$stage = Join-Path $PSScriptRoot "..\stage"
$stage = (Resolve-Path $stage).Path
$game  = (Resolve-Path $GameDir).Path

if (-not (Test-Path (Join-Path $game "kofxiv.exe"))) { throw "kofxiv.exe not found in '$game'" }
if (Get-Process -Name kofxiv -ErrorAction SilentlyContinue) { throw "Close KOF XIV before installing the mod." }

$orig = Join-Path $game "SDL2_orig.dll"
$sdl  = Join-Path $game "SDL2.dll"
if (Test-Path $orig) {
    Write-Host "SDL2_orig.dll already exists; updating only the proxy and Tolk files."
} elseif (Test-Path $sdl) {
    Rename-Item -LiteralPath $sdl -NewName "SDL2_orig.dll"
    Write-Host "SDL2.dll original -> SDL2_orig.dll"
} else {
    throw "Original SDL2.dll not found in '$game'."
}

Copy-Item -LiteralPath (Join-Path $stage "SDL2.dll") -Destination $sdl -Force
Get-ChildItem -LiteralPath $stage -Filter "*.dll" | Where-Object { $_.Name -ne "SDL2.dll" } | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $game $_.Name) -Force
}
Write-Host "Installed to: $game"
