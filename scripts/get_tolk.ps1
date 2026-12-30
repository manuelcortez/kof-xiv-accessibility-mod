param(
    [string]$Version = "dev-latest",
    [string]$OutDir = (Join-Path $PSScriptRoot "..\vendor\tolk"),
    [switch]$SkipStage
)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$headers = @{ "User-Agent" = "kof-xiv-accessibility-mod" }
$apiUrl = "https://api.github.com/repos/sig-a11y/tolk/releases/tags/" + [uri]::EscapeDataString($Version)
$release = Invoke-RestMethod -Uri $apiUrl -Headers $headers
$zips = @($release.assets | Where-Object { $_.name -like "*.zip" })
$assetX64 = $zips | Where-Object { $_.name -match "x64" } | Select-Object -First 1
$assetX86 = $zips | Where-Object { $_.name -match "Win32|x86" } | Select-Object -First 1
if (-not $assetX64) { throw "No x64 Tolk asset found for release '$Version'." }
if (-not $assetX86) { throw "No Win32 Tolk asset found for release '$Version'." }

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$tagDir = Join-Path $OutDir ($Version -replace "[^A-Za-z0-9._+-]", "_")
New-Item -ItemType Directory -Force -Path $tagDir | Out-Null

function Get-TolkVariant($asset, $variant) {
    $zip = Join-Path $tagDir $asset.name
    if (-not (Test-Path $zip)) {
        Write-Host "Downloading $($asset.name)..."
        Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $zip -UseBasicParsing -Headers $headers
    }
    $dir = Join-Path $tagDir $variant
    if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
    Expand-Archive -LiteralPath $zip -DestinationPath $dir -Force
    return $dir
}

$x64Dir = Get-TolkVariant $assetX64 "x64"
$x86Dir = Get-TolkVariant $assetX86 "Win32"
Write-Host "Tolk extracted:"
Write-Host "  x64:   $x64Dir"
Write-Host "  Win32: $x86Dir"

if (-not $SkipStage) {
    $stage = Join-Path $root "stage"
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    $needed = @(
        "Tolk.dll",
        "nvdaControllerClient64.dll",
        "SAAPI64.dll",
        "ZDSRAPI_x64.dll",
        "BoyCtrl-x64.dll"
    )
    $allFiles = @(Get-ChildItem -LiteralPath $x64Dir -Recurse -File)
    foreach ($name in $needed) {
        $f = $allFiles | Where-Object { $_.Name -ieq $name } | Select-Object -First 1
        if (-not $f) { throw "Required x64 Tolk file not found in archive: $name" }
        Copy-Item -LiteralPath $f.FullName -Destination (Join-Path $stage $f.Name) -Force
        Write-Host "Copied stage\$($f.Name)"
    }
}
