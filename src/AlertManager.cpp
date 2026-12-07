#include "AlertManager.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <cmath>
#include <ctime>
#include <cstring>

#include "SyncGuards.h"

namespace {
constexpr size_t kQueueLength = 4;
constexpr uint32_t kWorkerStackSize = 8192;
constexpr UBaseType_t kWorkerPriority = 3;
constexpr BaseType_t kWorkerCore = 0; // Run on Core 0 to prevent UI and GPS contention on Core 1
constexpr uint32_t kHttpTimeoutMs = 7000;
constexpr uint32_t kInitialWifiWaitMs = 8000;
constexpr uint8_t kMaxDispatchAttempts = 3;
constexpr uint32_t kRetryDelaysMs[] = {5000, 10000};
constexpr char kGatewayCaPath[] = "/certs/gateway_ca.pem";
constexpr time_t kMinValidEpoch = 1700000000; // Nov 2023+ confirms SNTP clock sync
} // namespace

AlertManager::AlertManager(SettingsStore* settings)
    : _settings(settings) {}

AlertManager::~AlertManager() {
    if (_workerTaskHandle != nullptr) {
        vTaskDelete(_workerTaskHandle);
        _workerTaskHandle = nullptr;
    }
    if (_alertQueue != nullptr) {
        vQueueDelete(_alertQueue);
        _alertQueue = nullptr;
    }
    if (_statusMutex != nullptr) {
        vSemaphoreDelete(_statusMutex);
        _statusMutex = nullptr;
    }
}

void AlertManager::setLastStatus(const char* status) {
    if (_statusMutex == nullptr || xSemaphoreTake(_statusMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        if (status == nullptr) {
            _lastStatus[0] = '\0';
        } else {
            strncpy(_lastStatus, status, sizeof(_lastStatus) - 1);
            _lastStatus[sizeof(_lastStatus) - 1] = '\0';
        }
        if (_statusMutex != nullptr) {
            xSemaphoreGive(_statusMutex);
        }
    }
}

bool AlertManager::begin() {
    if (_statusMutex == nullptr) {
        _statusMutex = xSemaphoreCreateMutex();
        if (_statusMutex == nullptr) {
            Serial.println("[ALERT] ERROR: Failed to create status mutex!");
            return false;
        }
    }

    if (_alertQueue == nullptr) {
        _alertQueue = xQueueCreate(kQueueLength, sizeof(AlertEvent));
        if (_alertQueue == nullptr) {
            Serial.println("[ALERT] ERROR: Failed to create alert queue!");
            return false;
        }
    }

    if (_workerTaskHandle == nullptr) {
        const BaseType_t result = xTaskCreatePinnedToCore(
            workerTask,
            "AlertWorker",
            kWorkerStackSize,
            this,
            kWorkerPriority,
            &_workerTaskHandle,
            kWorkerCore
        );

        if (result != pdPASS) {
            Serial.println("[ALERT] ERROR: Failed to spawn AlertWorker task!");
            return false;
        }
    }

    Serial.println("[ALERT] Module initialized successfully.");
    return true;
}

bool AlertManager::triggerAlert(const AlertEvent& event) {
    if (_alertQueue == nullptr) {
        return false;
    }

    const BaseType_t sent = xQueueSend(_alertQueue, &event, 0);
    if (sent != pdPASS) {
        Serial.println("[ALERT] WARNING: Alert queue is full, dropping event!");
        return false;
    }

    Serial.println("[ALERT] Event queued successfully.");
    return true;
}

bool AlertManager::triggerTestAlert(const GpsSnapshot& gps) {
    AlertEvent event{};
    strncpy(event.event, "System Alert Test (Manual Trigger)", sizeof(event.event) - 1);
    if (gps.valid) {
        event.latitude = gps.latitude;
        event.longitude = gps.longitude;
        event.speedKmh = gps.speedKmh;
        event.courseDeg = gps.courseDeg;
        event.locationValid = true;
        event.locationIsStale = false;
        event.locationAgeSec = 0;
        strncpy(event.status, "Manually triggered via Web Portal", sizeof(event.status) - 1);
    } else if (gps.hasLastKnown && (std::fabs(gps.latitude) > 0.0001 || std::fabs(gps.longitude) > 0.0001)) {
        event.latitude = gps.latitude;
        event.longitude = gps.longitude;
        event.speedKmh = gps.speedKmh;
        event.courseDeg = gps.courseDeg;
        event.locationValid = true;
        event.locationIsStale = true;
        event.locationAgeSec = gps.lastFixAgeMs / 1000UL;
        strncpy(event.status, "Manually triggered via Web Portal", sizeof(event.status) - 1);
    } else {
        // Use fallback demo coordinates only for manual portal test when GPS has never fixed
        event.latitude = 10.776889;
        event.longitude = 106.656000;
        event.speedKmh = 0.0F;
        event.courseDeg = 0.0F;
        event.locationValid = true;
        strncpy(event.status, "Manual test (No GPS - sample coords)", sizeof(event.status) - 1);
    }
    return triggerAlert(event);
}

bool AlertManager::isBusy() const {
    return _isBusy.load(std::memory_order_acquire);
}

String AlertManager::lastStatus() const {
    String copy;
    if (_statusMutex == nullptr || xSemaphoreTake(_statusMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        copy = _lastStatus;
        if (_statusMutex != nullptr) {
            xSemaphoreGive(_statusMutex);
        }
    } else {
        copy = "Busy";
    }
    return copy;
}

void AlertManager::workerTask(void* param) {
    auto* manager = static_cast<AlertManager*>(param);
    manager->runWorker();
}

void AlertManager::runWorker() {
    AlertEvent event;
    while (true) {
        if (xQueueReceive(_alertQueue, &event, portMAX_DELAY) == pdPASS) {
            _isBusy.store(true, std::memory_order_release);
            Serial.printf("[ALERT] Worker received event: %s\n", event.event);

            if (_settings == nullptr) {
                setLastStatus("Error: SettingsStore not initialized");
                _isBusy.store(false, std::memory_order_release);
                continue;
            }

            AlertConfig config;
            if (!_settings->loadAlertConfig(config) || !config.enabled) {
                setLastStatus("Alerts are currently disabled");
                Serial.println("[ALERT] Alert feature is disabled in settings.");
                _isBusy.store(false, std::memory_order_release);
                continue;
            }

            if (config.gatewayUrl.isEmpty()) {
                setLastStatus("Cloudflare Gateway URL not configured");
                Serial.println("[ALERT] Gateway URL is empty. Aborting.");
                _isBusy.store(false, std::memory_order_release);
                continue;
            }

            dispatchWithRetries(event, config);
            _isBusy.store(false, std::memory_order_release);
        }
    }
}

bool AlertManager::dispatchWithRetries(const AlertEvent& event, AlertConfig& config) {
    for (uint8_t attempt = 0; attempt < kMaxDispatchAttempts; ++attempt) {
        if (attempt > 0) {
            const uint32_t backoffMs = kRetryDelaysMs[attempt - 1];
            Serial.printf("[ALERT] Retry %u/%u in %lu ms...\n",
                          attempt + 1, kMaxDispatchAttempts, static_cast<unsigned long>(backoffMs));
            vTaskDelay(pdMS_TO_TICKS(backoffMs));
            if (_settings == nullptr || !_settings->loadAlertConfig(config) ||
                !config.enabled || config.gatewayUrl.isEmpty()) {
                setLastStatus("Alerts disabled during retry");
                return false;
            }
        }

        const uint32_t wifiWaitMs = (attempt == 0) ? kInitialWifiWaitMs : 4000;
        if (WiFi.status() != WL_CONNECTED) {
            Serial.printf("[ALERT] Wi-Fi not connected! Waiting up to %lu ms...\n",
                          static_cast<unsigned long>(wifiWaitMs));
            const uint32_t waitStart = millis();
            while (WiFi.status() != WL_CONNECTED && millis() - waitStart < wifiWaitMs) {
                vTaskDelay(pdMS_TO_TICKS(100));
            }
        }

        if (WiFi.status() != WL_CONNECTED) {
            setLastStatus("Error: No Wi-Fi or Hotspot connection");
            Serial.println("[ALERT] Cannot send alert: No Internet connection.");
            continue;
        }

        int httpCode = 0;
        if (sendAlertPayload(event, config, httpCode)) {
            return true;
        }
        // Do not retry permanent 4xx client/auth errors
        if (httpCode >= 400 && httpCode < 500) {
            return false;
        }
    }
    return false;
}

bool AlertManager::sendAlertPayload(const AlertEvent& event, const AlertConfig& config, int& outHttpCode) {
    outHttpCode = 0;
    JsonDocument doc;
    doc["event"] = event.event;
    doc["latitude"] = event.latitude;
    doc["longitude"] = event.longitude;
    doc["locationValid"] = event.locationValid;
    doc["locationIsStale"] = event.locationIsStale;
    doc["locationAgeSec"] = event.locationAgeSec;
    doc["speedKmh"] = event.speedKmh;
    doc["courseDeg"] = event.courseDeg;
    doc["status"] = event.status;
    doc["deviceId"] = "MotoMap-S3";

    const time_t nowEpoch = std::time(nullptr);
    if (event.timestamp[0] != '\0') {
        doc["timestamp"] = event.timestamp;
    } else if (nowEpoch >= kMinValidEpoch) {
        struct tm utcTm{};
        gmtime_r(&nowEpoch, &utcTm);
        char isoBuf[32];
        strftime(isoBuf, sizeof(isoBuf), "%Y-%m-%dT%H:%M:%SZ", &utcTm);
        doc["timestamp"] = isoBuf;
    }

    // Parse comma-separated Chat IDs
    JsonArray chatArray = doc["chatIds"].to<JsonArray>();
    String rawChats = config.chatIds;
    rawChats.trim();
    int startIdx = 0;
    while (startIdx < rawChats.length()) {
        int commaIdx = rawChats.indexOf(',', startIdx);
        if (commaIdx == -1) {
            commaIdx = rawChats.length();
        }
        String item = rawChats.substring(startIdx, commaIdx);
        item.trim();
        if (item.length() > 0) {
            chatArray.add(item);
        }
        startIdx = commaIdx + 1;
    }

    String jsonBody;
    serializeJson(doc, jsonBody);

    // Load optional Root CA from LittleFS when system clock is SNTP-synced
    String caPem;
    if (nowEpoch >= kMinValidEpoch) {
        FsLock fsLock(pdMS_TO_TICKS(500));
        if (fsLock.locked() && LittleFS.exists(kGatewayCaPath)) {
            File caFile = LittleFS.open(kGatewayCaPath, "r");
            if (caFile && caFile.size() > 0 && caFile.size() < 8192) {
                caPem = caFile.readString();
            }
            if (caFile) caFile.close();
        }
    }

    // Serialize outbound TLS allocation across Core 0 tasks
    NetTlsGate tlsGate(pdMS_TO_TICKS(15000));
    if (!tlsGate.acquired()) {
        setLastStatus("Error: Network busy (TLS gate timeout)");
        Serial.println("[ALERT] NetTlsGate timeout!");
        return false;
    }

    Serial.printf("[ALERT] Dispatching to Gateway: %s\n", config.gatewayUrl.c_str());

    WiFiClientSecure client;
    if (!caPem.isEmpty()) {
        client.setCACert(caPem.c_str());
    } else {
        client.setInsecure();
    }
    client.setTimeout(kHttpTimeoutMs / 1000U);

    HTTPClient http;
    http.setConnectTimeout(kHttpTimeoutMs);
    http.setTimeout(kHttpTimeoutMs);

    if (!http.begin(client, config.gatewayUrl)) {
        setLastStatus("Error: Cannot connect to Gateway URL");
        Serial.println("[ALERT] http.begin() failed!");
        return false;
    }

    http.addHeader("Content-Type", "application/json");
    if (!config.authKey.isEmpty()) {
        http.addHeader("Authorization", "Bearer " + config.authKey);
    }

    const int httpCode = http.POST(jsonBody);
    outHttpCode = httpCode;
    bool ok = false;
    char statusBuf[96];
    if (httpCode >= 200 && httpCode < 300) {
        snprintf(statusBuf, sizeof(statusBuf), "Sent successfully (HTTP %d)", httpCode);
        setLastStatus(statusBuf);
        Serial.printf("[ALERT] Sent successfully! Response: %s\n", http.getString().c_str());
        ok = true;
    } else {
        snprintf(statusBuf, sizeof(statusBuf), "Gateway error (HTTP %d)", httpCode);
        setLastStatus(statusBuf);
        Serial.printf("[ALERT] Gateway responded with error code %d: %s\n", httpCode, http.getString().c_str());
    }

    http.end();
    return ok;
}
