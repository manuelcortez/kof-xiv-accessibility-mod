param(
    [string]$GameDir = "C:\Program Files (x86)\Steam\steamapps\common\THE KING OF FIGHTERS XIV"
)
$ErrorActionPreference = "Stop"
$game = (Resolve-Path $GameDir).Path
if (Get-Process -Name kofxiv -ErrorAction SilentlyContinue) { throw "Close KOF XIV before uninstalling the mod." }

$orig = Join-Path $game "SDL2_orig.dll"
$sdl  = Join-Path $game "SDL2.dll"
if (Test-Path $orig) {
    Remove-Item -LiteralPath $sdl -Force -ErrorAction SilentlyContinue
    Rename-Item -LiteralPath $orig -NewName "SDL2.dll"
    Write-Host "Original SDL2.dll restored."
} else {
    Write-Host "Not installed (SDL2_orig.dll not found)."
}
foreach ($f in @("Tolk.dll","nvdaControllerClient64.dll","SAAPI64.dll","ZDSRAPI_x64.dll","BoyCtrl-x64.dll")) {
    $p = Join-Path $game $f
    if (Test-Path $p) { Remove-Item -LiteralPath $p -Force; Write-Host "Removed $f" }
}
Write-Host "Uninstalled (kofxiv_a11y.log is kept)."
