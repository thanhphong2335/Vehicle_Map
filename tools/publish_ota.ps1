param(
    [Parameter(Mandatory = $true)]
    [string]$Version,

    [Parameter(Mandatory = $true)]
    [string]$WorkerUrl,

    [string]$AuthKey = "",
    [string]$Notes = "",
    [switch]$IncludeFs,
    [switch]$SkipBuild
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

$baseUrl = $WorkerUrl.TrimEnd("/")
$buildDir = Join-Path $projectRoot ".pio\build\esp32s3_n16r8"

if (-not $SkipBuild) {
    Write-Host "[OTA] Building firmware v$Version..." -ForegroundColor Cyan
    $prevFlags = $env:PLATFORMIO_BUILD_FLAGS
    try {
        $env:PLATFORMIO_BUILD_FLAGS = "-DMOTOMAP_FW_VERSION=\`"$Version\`" -DMOTOMAP_FS_VERSION=\`"$Version\`""
        & $pioExe run -d $projectRoot -e esp32s3_n16r8
        if ($LASTEXITCODE -ne 0) { throw "Firmware build failed." }

        if ($IncludeFs) {
            Write-Host "[OTA] Syncing env.js & building littlefs.bin..." -ForegroundColor Cyan
            & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "sync_env.ps1")
            & $pioExe run -d $projectRoot -e esp32s3_n16r8 --target buildfs
            if ($LASTEXITCODE -ne 0) { throw "LittleFS build failed." }
        }
    } finally {
        $env:PLATFORMIO_BUILD_FLAGS = $prevFlags
    }
}

$fwPath = Join-Path $buildDir "firmware.bin"
if (-not (Test-Path $fwPath)) {
    throw "Missing firmware binary at $fwPath"
}

$fwHash = (Get-FileHash -Algorithm SHA256 $fwPath).Hash.ToLower()
$fwSize = (Get-Item $fwPath).Length
$fwFileName = "firmware-$Version.bin"

$headers = @{}
if (-not [string]::IsNullOrWhiteSpace($AuthKey)) {
    $headers["Authorization"] = "Bearer $AuthKey"
}

Write-Host "[OTA] Uploading $fwFileName ($fwSize bytes, sha256=$fwHash)..." -ForegroundColor Yellow
Invoke-RestMethod -Method Put -Uri "$baseUrl/ota/bin/$fwFileName" -Headers $headers -InFile $fwPath -ContentType "application/octet-stream" | Out-Null

$manifest = [ordered]@{
    fw_version   = $Version
    fw_url       = "$baseUrl/ota/bin/$fwFileName"
    fw_size      = $fwSize
    fw_sha256    = $fwHash
    notes        = $Notes
    published_at = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
}

if ($IncludeFs) {
    $fsPath = Join-Path $buildDir "littlefs.bin"
    if (-not (Test-Path $fsPath)) {
        throw "Missing LittleFS binary at $fsPath"
    }
    $fsHash = (Get-FileHash -Algorithm SHA256 $fsPath).Hash.ToLower()
    $fsSize = (Get-Item $fsPath).Length
    $fsFileName = "littlefs-$Version.bin"

    Write-Host "[OTA] Uploading $fsFileName ($fsSize bytes, sha256=$fsHash)..." -ForegroundColor Yellow
    Invoke-RestMethod -Method Put -Uri "$baseUrl/ota/bin/$fsFileName" -Headers $headers -InFile $fsPath -ContentType "application/octet-stream" | Out-Null

    $manifest["fs_version"] = $Version
    $manifest["fs_url"] = "$baseUrl/ota/bin/$fsFileName"
    $manifest["fs_size"] = $fsSize
    $manifest["fs_sha256"] = $fsHash
}

$manifestJson = $manifest | ConvertTo-Json -Depth 4
Write-Host "[OTA] Publishing manifest.json to $baseUrl/ota/manifest..." -ForegroundColor Yellow
Invoke-RestMethod -Method Put -Uri "$baseUrl/ota/manifest" -Headers $headers -Body $manifestJson -ContentType "application/json" | Out-Null

Write-Host "[OTA] Published v$Version successfully!" -ForegroundColor Green
Write-Host "Manifest URL: $baseUrl/ota/manifest"
