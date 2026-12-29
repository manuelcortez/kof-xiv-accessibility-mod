param(
    [string]$GameDir = "C:\Program Files (x86)\Steam\steamapps\common\THE KING OF FIGHTERS XIV"
)
$ErrorActionPreference = "Stop"
$stage = Join-Path $PSScriptRoot "..\stage"
$stage = (Resolve-Path $stage).Path
$game  = (Resolve-Path $GameDir).Path

if (-not (Test-Path (Join-Path $game "kofxiv.exe"))) { throw "No se encuentra kofxiv.exe en '$game'" }
if (Get-Process -Name kofxiv -ErrorAction SilentlyContinue) { throw "Cierra KOF XIV antes de instalar el mod." }

$orig = Join-Path $game "SDL2_orig.dll"
$sdl  = Join-Path $game "SDL2.dll"
if (Test-Path $orig) {
    Write-Host "Ya existe SDL2_orig.dll; se actualiza solo el proxy y Tolk."
} elseif (Test-Path $sdl) {
    Rename-Item -LiteralPath $sdl -NewName "SDL2_orig.dll"
    Write-Host "SDL2.dll original -> SDL2_orig.dll"
} else {
    throw "No se encuentra el SDL2.dll original en '$game'."
}

Copy-Item -LiteralPath (Join-Path $stage "SDL2.dll") -Destination $sdl -Force
Get-ChildItem -LiteralPath $stage -Filter "*.dll" | Where-Object { $_.Name -ne "SDL2.dll" } | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $game $_.Name) -Force
}
Write-Host "Instalado en: $game"
