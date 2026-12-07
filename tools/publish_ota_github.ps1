param(
    [Parameter(Mandatory = $true)]
    [string]$Version,

    [Parameter(Mandatory = $true)]
    [string]$Repo, # Vi du: "username/Vehicle_Map"

    [string]$Notes = "",
    [switch]$IncludeFs,
    [switch]$SkipBuild,
    [switch]$UploadWithGh
)

$ErrorActionPreference = "Stop"

$projectRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
$pioExe = Join-Path $env:USERPROFILE ".platformio\penv\Scripts\pio.exe"
if (-not (Test-Path $pioExe)) {
    $pioExe = Join-Path $env:USERPROFILE ".platformio\penv\Scripts\platformio.exe"
}
if (-not $SkipBuild -and -not (Test-Path $pioExe)) {
    throw "PlatformIO CLI not found at $pioExe"
}

$buildDir = Join-Path $projectRoot ".pio\build\esp32s3_n16r8"
$releaseDir = Join-Path $projectRoot ".pio\release\v$Version"
New-Item -ItemType Directory -Force -Path $releaseDir | Out-Null

if (-not $SkipBuild) {
    Write-Host "[OTA-GH] Building firmware v$Version..." -ForegroundColor Cyan
    $prevFlags = $env:PLATFORMIO_BUILD_FLAGS
    try {
        $env:PLATFORMIO_BUILD_FLAGS = "-DMOTOMAP_FW_VERSION=\`"$Version\`" -DMOTOMAP_FS_VERSION=\`"$Version\`""
        & $pioExe run -d $projectRoot -e esp32s3_n16r8
        if ($LASTEXITCODE -ne 0) { throw "Firmware build failed." }

        if ($IncludeFs) {
            Write-Host "[OTA-GH] Syncing env.js & building littlefs.bin..." -ForegroundColor Cyan
            & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "sync_env.ps1")
            & $pioExe run -d $projectRoot -e esp32s3_n16r8 --target buildfs
            if ($LASTEXITCODE -ne 0) { throw "LittleFS build failed." }
        }
    } finally {
        $env:PLATFORMIO_BUILD_FLAGS = $prevFlags
    }
}

$fwSrc = Join-Path $buildDir "firmware.bin"
if (-not (Test-Path $fwSrc)) { throw "Missing $fwSrc" }

$fwName = "firmware-$Version.bin"
$fwDst = Join-Path $releaseDir $fwName
Copy-Item $fwSrc $fwDst -Force
$fwHash = (Get-FileHash -Algorithm SHA256 $fwDst).Hash.ToLower()
$fwSize = (Get-Item $fwDst).Length

$baseDownload = "https://github.com/$Repo/releases/download/v$Version"
$manifest = [ordered]@{
    fw_version   = $Version
    fw_url       = "$baseDownload/$fwName"
    fw_size      = $fwSize
    fw_sha256    = $fwHash
    notes        = $Notes
    published_at = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
}

$assets = @($fwDst)

if ($IncludeFs) {
    $fsSrc = Join-Path $buildDir "littlefs.bin"
    if (-not (Test-Path $fsSrc)) { throw "Missing $fsSrc" }
    $fsName = "littlefs-$Version.bin"
    $fsDst = Join-Path $releaseDir $fsName
    Copy-Item $fsSrc $fsDst -Force
    $fsHash = (Get-FileHash -Algorithm SHA256 $fsDst).Hash.ToLower()
    $fsSize = (Get-Item $fsDst).Length

    $manifest["fs_version"] = $Version
    $manifest["fs_url"] = "$baseDownload/$fsName"
    $manifest["fs_size"] = $fsSize
    $manifest["fs_sha256"] = $fsHash
    $assets += $fsDst
}

$manifestPath = Join-Path $releaseDir "manifest.json"
$manifestJson = $manifest | ConvertTo-Json -Depth 4
[System.IO.File]::WriteAllText($manifestPath, $manifestJson, (New-Object System.Text.UTF8Encoding($false)))
$assets += $manifestPath

if ($UploadWithGh) {
    Write-Host "[OTA-GH] Creating GitHub Release v$Version..." -ForegroundColor Yellow
    & gh release create "v$Version" @assets --repo $Repo --title "MotoMap S3 v$Version" --notes $Notes
    if ($LASTEXITCODE -ne 0) { throw "gh release create failed." }
    Write-Host "[OTA-GH] Published! Manifest URL:" -ForegroundColor Green
    Write-Host "$baseDownload/manifest.json"
} else {
    Write-Host "[OTA-GH] Prepared release files in: $releaseDir" -ForegroundColor Green
    Write-Host "1. Upload all files in that folder to GitHub Release tag 'v$Version'"
    Write-Host "2. Set Cloud Manifest URL on ESP32 to:"
    Write-Host "   https://github.com/$Repo/releases/latest/download/manifest.json" -ForegroundColor Cyan
}
