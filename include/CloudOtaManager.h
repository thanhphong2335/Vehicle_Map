#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <atomic>

#ifndef MOTOMAP_FW_VERSION
#define MOTOMAP_FW_VERSION "2.1.0"
#endif

#ifndef MOTOMAP_FS_VERSION
#define MOTOMAP_FS_VERSION "2.1.0"
#endif

class GpsManager;
class ImuManager;
class RouteManager;
class SettingsStore;

enum class CloudOtaState : uint8_t {
    Idle = 0,
    Checking,
    Available,
    UpToDate,
    Downloading,
    Verifying,
    Success,
    Error,
};

inline const char* cloudOtaStateName(CloudOtaState state) {
    switch (state) {
        case CloudOtaState::Idle: return "IDLE";
        case CloudOtaState::Checking: return "CHECKING";
        case CloudOtaState::Available: return "AVAILABLE";
        case CloudOtaState::UpToDate: return "UP_TO_DATE";
        case CloudOtaState::Downloading: return "DOWNLOADING";
        case CloudOtaState::Verifying: return "VERIFYING";
        case CloudOtaState::Success: return "SUCCESS";
        case CloudOtaState::Error: return "ERROR";
    }
    return "IDLE";
}

struct CloudOtaStatus {
    CloudOtaState state = CloudOtaState::Idle;
    uint8_t progress = 0;
    String currentFwVersion = MOTOMAP_FW_VERSION;
    String currentFsVersion = MOTOMAP_FS_VERSION;
    String remoteFwVersion;
    String remoteFsVersion;
    String remoteNotes;
    size_t remoteFwSize = 0;
    size_t remoteFsSize = 0;
    bool fwUpdateAvailable = false;
    bool fsUpdateAvailable = false;
    String lastStatus = "Idle";
    String lastError;
};

class CloudOtaManager {
public:
    CloudOtaManager(SettingsStore* settings,
                    RouteManager* route,
                    ImuManager* imu,
                    GpsManager* gps);
    ~CloudOtaManager();

    bool begin();
    bool requestCheck();
    bool requestInstall(bool filesystem);
    void loop(bool internetConnected);

    CloudOtaStatus statusSnapshot() const;
    bool isBusy() const;
    bool isSafeToInstall(String* outReason = nullptr) const;

private:
    enum class CommandType : uint8_t {
        CheckManifest = 0,
        InstallFirmware,
        InstallFilesystem,
    };

    SettingsStore* _settings = nullptr;
    RouteManager* _route = nullptr;
    ImuManager* _imu = nullptr;
    GpsManager* _gps = nullptr;

    mutable SemaphoreHandle_t _mutex = nullptr;
    QueueHandle_t _cmdQueue = nullptr;
    TaskHandle_t _taskHandle = nullptr;
    std::atomic<bool> _busy{false};

    CloudOtaStatus _status{};
    String _remoteFwUrl;
    String _remoteFwSha256;
    String _remoteFsUrl;
    String _remoteFsSha256;

    uint32_t _internetOnlineSinceMs = 0;
    uint32_t _lastAutoCheckMs = 0;

    static void taskThunk(void* param);
    void workerLoop();
    bool performCheck();
    bool performInstall(bool filesystem);
    void updateStatus(CloudOtaState state,
                      uint8_t progress,
                      const String& statusText,
                      const String& errorText = "");
    String loadOptionalCaPem() const;
};
