param(
    [string]$Version = "dev",
    [string]$OutDir = (Join-Path $PSScriptRoot "..\dist")
)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$stage = Join-Path $root "stage"
$dlldir = Join-Path $stage "SDL2.dll"
if (-not (Test-Path $dlldir)) { throw "stage\SDL2.dll not found. Run build.bat first." }

$required = @("SDL2.dll","Tolk.dll","nvdaControllerClient64.dll","SAAPI64.dll","ZDSRAPI_x64.dll","BoyCtrl-x64.dll")
foreach ($f in $required) {
    if (-not (Test-Path (Join-Path $stage $f))) {
        throw "Missing stage\$f. Run scripts\get_tolk.ps1 before packaging."
    }
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$tmp = Join-Path $OutDir "_release_tmp"
if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

# Flat release layout: users extract all files into the game folder.
Get-ChildItem -LiteralPath $stage -Filter "*.dll" | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $tmp $_.Name) -Force
}
Copy-Item -LiteralPath (Join-Path $root "README.md") -Destination $tmp -Force
Copy-Item -LiteralPath (Join-Path $root "LICENSE") -Destination $tmp -Force
Copy-Item -LiteralPath (Join-Path $root "CHANGELOG.md") -Destination $tmp -Force
Copy-Item -LiteralPath (Join-Path $root "licenses") -Destination (Join-Path $tmp "licenses") -Recurse -Force

$zip = Join-Path $OutDir "kof-xiv-accessibility-mod-$Version.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path (Join-Path $tmp "*") -DestinationPath $zip -Force
Remove-Item -Recurse -Force $tmp
Write-Host "Release package ready: $zip"
