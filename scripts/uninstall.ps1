param(
    [string]$GameDir = "C:\Program Files (x86)\Steam\steamapps\common\THE KING OF FIGHTERS XIV"
)
$ErrorActionPreference = "Stop"
$game = (Resolve-Path $GameDir).Path
if (Get-Process -Name kofxiv -ErrorAction SilentlyContinue) { throw "Cierra KOF XIV antes de desinstalar el mod." }

$orig = Join-Path $game "SDL2_orig.dll"
$sdl  = Join-Path $game "SDL2.dll"
if (Test-Path $orig) {
    Remove-Item -LiteralPath $sdl -Force -ErrorAction SilentlyContinue
    Rename-Item -LiteralPath $orig -NewName "SDL2.dll"
    Write-Host "SDL2.dll original restaurado."
} else {
    Write-Host "No parece instalado (no existe SDL2_orig.dll)."
}
foreach ($f in @("Tolk.dll","nvdaControllerClient64.dll","SAAPI64.dll","ZDSRAPI_x64.dll","BoyCtrl-x64.dll")) {
    $p = Join-Path $game $f
    if (Test-Path $p) { Remove-Item -LiteralPath $p -Force; Write-Host "Eliminado $f" }
}
Write-Host "Desinstalado (el log kofxiv_a11y.log se conserva)."
