#include "CloudOtaManager.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <ctime>
#include <esp_heap_caps.h>
#include <mbedtls/md.h>

#include "GpsManager.h"
#include "ImuManager.h"
#include "RouteManager.h"
#include "SettingsStore.h"
#include "SyncGuards.h"

namespace {
constexpr uint32_t kCloudOtaTaskStack = 10240;
constexpr UBaseType_t kCloudOtaTaskPriority = 1;
constexpr BaseType_t kCloudOtaTaskCore = 0;
constexpr uint32_t kHttpTimeoutMs = 15000;
constexpr size_t kChunkSize = 4096;
constexpr time_t kMinValidEpoch = 1700000000;
constexpr uint32_t kAutoCheckInitialDelayMs = 60000;
constexpr uint32_t kAutoCheckIntervalMs = 30UL * 60UL * 1000UL;
constexpr float kMaxSafeInstallSpeedKmh = 2.0F;
constexpr char kOtaCaPath[] = "/certs/ota_ca.pem";
constexpr char kGatewayCaPath[] = "/certs/gateway_ca.pem";
constexpr uint16_t kColorCyan = 0x07FF;
constexpr uint16_t kColorRed = 0xF800;
constexpr uint16_t kColorGreen = 0x07E0;

void parseSemVer(const String& version, int& major, int& minor, int& patch) {
    major = 0;
    minor = 0;
    patch = 0;
    String clean = version;
    clean.trim();
    if (clean.startsWith("v") || clean.startsWith("V")) {
        clean.remove(0, 1);
    }
    const int d1 = clean.indexOf('.');
    if (d1 < 0) {
        major = clean.toInt();
        return;
    }
    major = clean.substring(0, d1).toInt();
    const int d2 = clean.indexOf('.', d1 + 1);
    if (d2 < 0) {
        minor = clean.substring(d1 + 1).toInt();
        return;
    }
    minor = clean.substring(d1 + 1, d2).toInt();
    patch = clean.substring(d2 + 1).toInt();
}

int compareSemVer(const String& a, const String& b) {
    int aMaj = 0, aMin = 0, aPat = 0;
    int bMaj = 0, bMin = 0, bPat = 0;
    parseSemVer(a, aMaj, aMin, aPat);
    parseSemVer(b, bMaj, bMin, bPat);
    if (aMaj != bMaj) return (aMaj > bMaj) ? 1 : -1;
    if (aMin != bMin) return (aMin > bMin) ? 1 : -1;
    if (aPat != bPat) return (aPat > bPat) ? 1 : -1;
    return 0;
}

String toHexLower(const uint8_t* bytes, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    String out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out += kHex[(bytes[i] >> 4) & 0x0F];
        out += kHex[bytes[i] & 0x0F];
    }
    return out;
}
} // namespace

CloudOtaManager::CloudOtaManager(SettingsStore* settings,
                                 RouteManager* route,
                                 ImuManager* imu,
                                 GpsManager* gps)
    : _settings(settings), _route(route), _imu(imu), _gps(gps) {}

CloudOtaManager::~CloudOtaManager() {
    if (_taskHandle != nullptr) {
        vTaskDelete(_taskHandle);
        _taskHandle = nullptr;
    }
    if (_cmdQueue != nullptr) {
        vQueueDelete(_cmdQueue);
        _cmdQueue = nullptr;
    }
    if (_mutex != nullptr) {
        vSemaphoreDelete(_mutex);
        _mutex = nullptr;
    }
}

bool CloudOtaManager::begin() {
    if (_mutex == nullptr) {
        _mutex = xSemaphoreCreateMutex();
    }
    if (_cmdQueue == nullptr) {
        _cmdQueue = xQueueCreate(2, sizeof(CommandType));
    }
    if (_mutex == nullptr || _cmdQueue == nullptr) {
        Serial.println("[CLOUD_OTA] Failed to create sync primitives!");
        return false;
    }
    if (_taskHandle == nullptr) {
        const BaseType_t created = xTaskCreatePinnedToCore(
            taskThunk,
            "CloudOtaTask",
            kCloudOtaTaskStack,
            this,
            kCloudOtaTaskPriority,
            &_taskHandle,
            kCloudOtaTaskCore);
        if (created != pdPASS) {
            Serial.println("[CLOUD_OTA] Failed to spawn CloudOtaTask!");
            return false;
        }
    }
    Serial.printf("[CLOUD_OTA] Ready (FW=%s, FS=%s)\n", MOTOMAP_FW_VERSION, MOTOMAP_FS_VERSION);
    return true;
}

bool CloudOtaManager::isBusy() const {
    return _busy.load(std::memory_order_acquire);
}

bool CloudOtaManager::isSafeToInstall(String* outReason) const {
    if (OtaGuard::isActive()) {
        if (outReason) *outReason = "local_ota_active";
        return false;
    }
    if (_imu != nullptr && (_imu->isFallPending() || _imu->isFallAlertConfirmed())) {
        if (outReason) *outReason = "sos_active";
        return false;
    }
    if (_route != nullptr && _route->state() != RouteState::Idle) {
        if (outReason) *outReason = "navigation_active";
        return false;
    }
    if (_gps != nullptr) {
        const GpsSnapshot snap = _gps->snapshot();
        if (snap.valid && snap.speedKmh > kMaxSafeInstallSpeedKmh) {
            if (outReason) *outReason = "vehicle_moving";
            return false;
        }
    }
    if (WiFi.status() != WL_CONNECTED) {
        if (outReason) *outReason = "no_internet";
        return false;
    }
    return true;
}

bool CloudOtaManager::requestCheck() {
    if (_cmdQueue == nullptr || isBusy()) {
        return false;
    }
    const CommandType cmd = CommandType::CheckManifest;
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

bool CloudOtaManager::requestInstall(bool filesystem) {
    if (_cmdQueue == nullptr || isBusy()) {
        return false;
    }
    if (!isSafeToInstall()) {
        return false;
    }
    const CommandType cmd = filesystem ? CommandType::InstallFilesystem : CommandType::InstallFirmware;
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

void CloudOtaManager::loop(bool internetConnected) {
    if (!internetConnected || _settings == nullptr) {
        _internetOnlineSinceMs = 0;
        return;
    }
    const uint32_t now = millis();
    if (_internetOnlineSinceMs == 0) {
        _internetOnlineSinceMs = now;
    }
    if (isBusy() || OtaGuard::isActive()) {
        return;
    }
    if (_route != nullptr && _route->state() != RouteState::Idle) {
        return;
    }
    if (_imu != nullptr && (_imu->isFallPending() || _imu->isFallAlertConfirmed())) {
        return;
    }

    CloudOtaConfig cfg;
    if (!_settings->loadCloudOtaConfig(cfg) || !cfg.autoCheck || cfg.manifestUrl.isEmpty()) {
        return;
    }

    const bool initialReady = (_lastAutoCheckMs == 0) && (now - _internetOnlineSinceMs >= kAutoCheckInitialDelayMs);
    const bool intervalReady = (_lastAutoCheckMs != 0) && (now - _lastAutoCheckMs >= kAutoCheckIntervalMs);
    if (initialReady || intervalReady) {
        if (requestCheck()) {
            _lastAutoCheckMs = now;
        }
    }
}

CloudOtaStatus CloudOtaManager::statusSnapshot() const {
    CloudOtaStatus copy;
    if (_mutex != nullptr && xSemaphoreTake(_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        copy = _status;
        xSemaphoreGive(_mutex);
    }
    return copy;
}

void CloudOtaManager::updateStatus(CloudOtaState state,
                                   uint8_t progress,
                                   const String& statusText,
                                   const String& errorText) {
    if (_mutex != nullptr && xSemaphoreTake(_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        _status.state = state;
        _status.progress = progress;
        _status.lastStatus = statusText;
        _status.lastError = errorText;
        xSemaphoreGive(_mutex);
    }
}

String CloudOtaManager::loadOptionalCaPem() const {
    const time_t nowEpoch = std::time(nullptr);
    if (nowEpoch < kMinValidEpoch) {
        return "";
    }
    FsLock fsLock(pdMS_TO_TICKS(500));
    if (!fsLock.locked()) {
        return "";
    }
    const char* caPath = LittleFS.exists(kOtaCaPath) ? kOtaCaPath
                       : (LittleFS.exists(kGatewayCaPath) ? kGatewayCaPath : nullptr);
    if (caPath == nullptr) {
        return "";
    }
    File f = LittleFS.open(caPath, "r");
    if (!f || f.size() == 0 || f.size() >= 8192) {
        if (f) f.close();
        return "";
    }
    String pem = f.readString();
    f.close();
    return pem;
}

void CloudOtaManager::taskThunk(void* param) {
    auto* self = static_cast<CloudOtaManager*>(param);
    if (self != nullptr) {
        self->workerLoop();
    }
    vTaskDelete(nullptr);
}

void CloudOtaManager::workerLoop() {
    CommandType cmd{};
    for (;;) {
        if (xQueueReceive(_cmdQueue, &cmd, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        _busy.store(true, std::memory_order_release);
        switch (cmd) {
            case CommandType::CheckManifest:
                performCheck();
                break;
            case CommandType::InstallFirmware:
                performInstall(false);
                break;
            case CommandType::InstallFilesystem:
                performInstall(true);
                break;
        }
        _busy.store(false, std::memory_order_release);
    }
}

bool CloudOtaManager::performCheck() {
    updateStatus(CloudOtaState::Checking, 0, "Checking cloud manifest...");

    CloudOtaConfig cfg;
    if (_settings == nullptr || !_settings->loadCloudOtaConfig(cfg) || cfg.manifestUrl.isEmpty()) {
        updateStatus(CloudOtaState::Error, 0, "Cloud OTA URL not configured", "missing_manifest_url");
        return false;
    }
    if (WiFi.status() != WL_CONNECTED) {
        updateStatus(CloudOtaState::Error, 0, "No Internet connection", "no_internet");
        return false;
    }

    const String caPem = loadOptionalCaPem();
    NetTlsGate tlsGate(pdMS_TO_TICKS(15000));
    if (!tlsGate.acquired()) {
        updateStatus(CloudOtaState::Error, 0, "Network busy (TLS gate timeout)", "tls_gate_timeout");
        return false;
    }

    WiFiClientSecure client;
    if (!caPem.isEmpty()) {
        client.setCACert(caPem.c_str());
    } else {
        Serial.println("[CLOUD_OTA] WARNING: No Root CA PEM found or SNTP unsynced; using TLS setInsecure().");
        client.setInsecure();
    }
    client.setTimeout(kHttpTimeoutMs / 1000U);

    HTTPClient http;
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setConnectTimeout(kHttpTimeoutMs);
    http.setTimeout(kHttpTimeoutMs);

    if (!http.begin(client, cfg.manifestUrl)) {
        updateStatus(CloudOtaState::Error, 0, "Cannot connect to manifest URL", "http_begin_failed");
        return false;
    }
    if (!cfg.authKey.isEmpty()) {
        http.addHeader("Authorization", "Bearer " + cfg.authKey);
    }

    const int httpCode = http.GET();
    if (httpCode != 200) {
        char errBuf[48];
        snprintf(errBuf, sizeof(errBuf), "Manifest HTTP %d", httpCode);
        http.end();
        updateStatus(CloudOtaState::Error, 0, errBuf, errBuf);
        return false;
    }

    const String payload = http.getString();
    http.end();

    JsonDocument doc;
    const DeserializationError parseErr = deserializeJson(doc, payload);
    if (parseErr) {
        updateStatus(CloudOtaState::Error, 0, "Invalid manifest JSON", parseErr.c_str());
        return false;
    }

    const String fwVer = String(doc["fw_version"] | "");
    const String fwUrl = String(doc["fw_url"] | "");
    const size_t fwSize = doc["fw_size"] | 0U;
    String fwSha = String(doc["fw_sha256"] | "");
    fwSha.trim();
    fwSha.toLowerCase();

    const String fsVer = String(doc["fs_version"] | "");
    const String fsUrl = String(doc["fs_url"] | "");
    const size_t fsSize = doc["fs_size"] | 0U;
    String fsSha = String(doc["fs_sha256"] | "");
    fsSha.trim();
    fsSha.toLowerCase();

    const String notes = String(doc["notes"] | "");

    const bool fwNewer = !fwVer.isEmpty() && compareSemVer(fwVer, MOTOMAP_FW_VERSION) > 0;
    const bool fsNewer = !fsVer.isEmpty() && compareSemVer(fsVer, MOTOMAP_FS_VERSION) > 0;
    const bool anyUpdate = fwNewer || fsNewer;

    if (_mutex != nullptr && xSemaphoreTake(_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        _status.remoteFwVersion = fwVer;
        _status.remoteFsVersion = fsVer;
        _status.remoteFwSize = fwSize;
        _status.remoteFsSize = fsSize;
        _status.remoteNotes = notes;
        _status.fwUpdateAvailable = fwNewer;
        _status.fsUpdateAvailable = fsNewer;
        _remoteFwUrl = fwUrl;
        _remoteFwSha256 = fwSha;
        _remoteFsUrl = fsUrl;
        _remoteFsSha256 = fsSha;
        _status.state = anyUpdate ? CloudOtaState::Available : CloudOtaState::UpToDate;
        _status.progress = 0;
        _status.lastStatus = anyUpdate ? ("Update available: v" + (fwNewer ? fwVer : fsVer))
                                       : "Already up to date";
        _status.lastError = "";
        xSemaphoreGive(_mutex);
    }

    Serial.printf("[CLOUD_OTA] Manifest OK: remoteFW=%s (cur=%s), remoteFS=%s (cur=%s)\n",
                  fwVer.c_str(), MOTOMAP_FW_VERSION, fsVer.c_str(), MOTOMAP_FS_VERSION);
    return true;
}

bool CloudOtaManager::performInstall(bool filesystem) {
    String unsafeReason;
    if (!isSafeToInstall(&unsafeReason)) {
        updateStatus(CloudOtaState::Error, 0, "Unsafe to install: " + unsafeReason, unsafeReason);
        return false;
    }

    CloudOtaConfig cfg;
    if (_settings == nullptr || !_settings->loadCloudOtaConfig(cfg) || cfg.manifestUrl.isEmpty()) {
        updateStatus(CloudOtaState::Error, 0, "Cloud OTA URL not configured", "missing_manifest_url");
        return false;
    }

    String targetUrl;
    String expectedSha;
    size_t expectedSize = 0;
    if (_mutex != nullptr && xSemaphoreTake(_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        targetUrl = filesystem ? _remoteFsUrl : _remoteFwUrl;
        expectedSha = filesystem ? _remoteFsSha256 : _remoteFwSha256;
        expectedSize = filesystem ? _status.remoteFsSize : _status.remoteFwSize;
        xSemaphoreGive(_mutex);
    }

    if (targetUrl.isEmpty() || expectedSha.length() != 64) {
        if (!performCheck()) {
            return false;
        }
        if (_mutex != nullptr && xSemaphoreTake(_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
            targetUrl = filesystem ? _remoteFsUrl : _remoteFwUrl;
            expectedSha = filesystem ? _remoteFsSha256 : _remoteFwSha256;
            expectedSize = filesystem ? _status.remoteFsSize : _status.remoteFwSize;
            xSemaphoreGive(_mutex);
        }
    }

    if (targetUrl.isEmpty() || expectedSha.length() != 64) {
        updateStatus(CloudOtaState::Error, 0, "Missing binary URL or SHA-256 in manifest", "invalid_manifest");
        return false;
    }

    const String caPem = loadOptionalCaPem();

    NetTlsGate tlsGate(pdMS_TO_TICKS(15000));
    if (!tlsGate.acquired()) {
        updateStatus(CloudOtaState::Error, 0, "Network busy (TLS gate timeout)", "tls_gate_timeout");
        return false;
    }

    OtaGuard::setActive(true);
    updateStatus(CloudOtaState::Downloading, 0, filesystem ? "Downloading LittleFS..." : "Downloading Firmware...");
    UiActionQueue::pushStatus("CLOUD OTA", filesystem ? "Downloading FS..." : "Downloading FW...", kColorCyan);

    bool fsUnmounted = false;
    bool updateStarted = false;
    uint8_t* chunkBuf = nullptr;
    mbedtls_md_context_t mdCtx;
    mbedtls_md_init(&mdCtx);
    bool mdReady = false;
    HTTPClient http;

    auto cleanup = [&](const String& errText, bool success) {
        http.end();
        if (mdReady) {
            mbedtls_md_free(&mdCtx);
            mdReady = false;
        }
        if (chunkBuf != nullptr) {
            free(chunkBuf);
            chunkBuf = nullptr;
        }
        if (!success && updateStarted) {
            Update.abort();
            updateStarted = false;
        }
        if (!success && fsUnmounted) {
            FsLock fsLock(pdMS_TO_TICKS(2000));
            LittleFS.begin(false);
            fsUnmounted = false;
        }
        if (!success) {
            OtaGuard::setActive(false);
            updateStatus(CloudOtaState::Error, 0, errText, errText);
            UiActionQueue::pushStatus("CLOUD OTA ERR", errText.c_str(), kColorRed);
        }
    };

    WiFiClientSecure client;
    if (!caPem.isEmpty()) {
        client.setCACert(caPem.c_str());
    } else {
        client.setInsecure();
    }
    client.setTimeout(kHttpTimeoutMs / 1000U);

    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setConnectTimeout(kHttpTimeoutMs);
    http.setTimeout(kHttpTimeoutMs);

    if (!http.begin(client, targetUrl)) {
        cleanup("HTTP begin failed", false);
        return false;
    }
    if (!cfg.authKey.isEmpty()) {
        http.addHeader("Authorization", "Bearer " + cfg.authKey);
    }

    const int httpCode = http.GET();
    if (httpCode != 200) {
        char errBuf[48];
        snprintf(errBuf, sizeof(errBuf), "Download HTTP %d", httpCode);
        cleanup(errBuf, false);
        return false;
    }

    const int rawLen = http.getSize();
    const size_t totalSize = (rawLen > 0) ? static_cast<size_t>(rawLen) : expectedSize;
    if (totalSize == 0) {
        cleanup("Unknown binary size", false);
        return false;
    }
    if (expectedSize > 0 && rawLen > 0 && static_cast<size_t>(rawLen) != expectedSize) {
        cleanup("Binary size mismatch", false);
        return false;
    }

    if (filesystem) {
        FsLock fsLock(pdMS_TO_TICKS(2000));
        if (!fsLock.locked()) {
            cleanup("FsLock timeout before FS OTA", false);
            return false;
        }
        LittleFS.end();
        fsUnmounted = true;
    }

    if (!Update.begin(totalSize, filesystem ? U_SPIFFS : U_FLASH)) {
        cleanup("Update.begin() failed", false);
        return false;
    }
    updateStarted = true;

    const mbedtls_md_info_t* mdInfo = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (mdInfo == nullptr || mbedtls_md_setup(&mdCtx, mdInfo, 0) != 0 || mbedtls_md_starts(&mdCtx) != 0) {
        cleanup("SHA-256 init failed", false);
        return false;
    }
    mdReady = true;

    chunkBuf = static_cast<uint8_t*>(ps_malloc(kChunkSize));
    if (chunkBuf == nullptr) {
        chunkBuf = static_cast<uint8_t*>(malloc(kChunkSize));
    }
    if (chunkBuf == nullptr) {
        cleanup("Out of memory", false);
        return false;
    }

    WiFiClient* stream = http.getStreamPtr();
    size_t writtenTotal = 0;
    uint8_t lastReportedPct = 0;
    uint32_t lastDataMs = millis();

    while (writtenTotal < totalSize) {
        const size_t avail = static_cast<size_t>(stream->available());
        if (avail == 0) {
            if (!http.connected() || (millis() - lastDataMs > kHttpTimeoutMs)) {
                cleanup("Download stream timeout", false);
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }

        const size_t toRead = min<size_t>(avail, min<size_t>(kChunkSize, totalSize - writtenTotal));
        const int readBytes = stream->readBytes(chunkBuf, toRead);
        if (readBytes <= 0) {
            if (millis() - lastDataMs > kHttpTimeoutMs) {
                cleanup("Stream read failed", false);
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }

        lastDataMs = millis();
        const size_t n = static_cast<size_t>(readBytes);
        if (Update.write(chunkBuf, n) != n) {
            cleanup("Flash write failed", false);
            return false;
        }
        if (mbedtls_md_update(&mdCtx, chunkBuf, n) != 0) {
            cleanup("SHA-256 update failed", false);
            return false;
        }

        writtenTotal += n;
        const uint8_t pct = static_cast<uint8_t>((writtenTotal * 100ULL) / totalSize);
        if (pct >= lastReportedPct + 5 || pct == 100) {
            lastReportedPct = pct;
            char msg[32];
            snprintf(msg, sizeof(msg), "Downloading %u%%", pct);
            updateStatus(CloudOtaState::Downloading, pct, msg);
            UiActionQueue::pushStatus("CLOUD OTA", msg, kColorCyan);
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    updateStatus(CloudOtaState::Verifying, 100, "Verifying SHA-256...");
    UiActionQueue::pushStatus("CLOUD OTA", "Verifying SHA-256...", kColorCyan);

    uint8_t digest[32]{};
    if (mbedtls_md_finish(&mdCtx, digest) != 0) {
        cleanup("SHA-256 finish failed", false);
        return false;
    }

    const String actualSha = toHexLower(digest, sizeof(digest));
    if (!actualSha.equalsIgnoreCase(expectedSha)) {
        Serial.printf("[CLOUD_OTA] SHA-256 mismatch! expected=%s actual=%s\n",
                      expectedSha.c_str(), actualSha.c_str());
        cleanup("SHA-256 mismatch", false);
        return false;
    }

    if (!Update.end(true)) {
        cleanup("Update.end() failed", false);
        return false;
    }

    cleanup("", true);
    updateStatus(CloudOtaState::Success, 100, "Update verified! Rebooting...");
    UiActionQueue::pushStatus("CLOUD OTA OK", "Rebooting...", kColorGreen);
    Serial.println("[CLOUD_OTA] Update verified and flashed! Rebooting in 1500 ms...");
    vTaskDelay(pdMS_TO_TICKS(1500));
    ESP.restart();
    return true;
}
