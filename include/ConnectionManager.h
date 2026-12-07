#pragma once

#include <Arduino.h>
#include <DNSServer.h>
#include <FS.h>
#include <WebServer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

class DisplayManager;
class GpsManager;
class MediaManager;
class ModeController;
class RouteManager;
class SettingsStore;
class NavigationMapManager;
class AlertManager;
class CloudOtaManager;
class ImuManager;

class ConnectionManager {
public:
    ConnectionManager(DisplayManager* display,
                      MediaManager* media,
                      ModeController* modeController,
                      GpsManager* gps,
                      RouteManager* route,
                      SettingsStore* settings,
                      NavigationMapManager* mapManager = nullptr,
                      AlertManager* alertManager = nullptr,
                      ImuManager* imu = nullptr);
    ~ConnectionManager();

    void begin();
    void loop();
    void setCloudOtaManager(CloudOtaManager* cloudOta);
    bool internetConnected() const;
    String webAddress() const;

private:
    enum class NetworkState : uint8_t {
        Connecting,
        Station,
        AccessPoint,
    };

    WebServer _server{80};
    TaskHandle_t _webTaskHandle = nullptr;
    static void webTaskThunk(void* parameter);
    void webTaskLoop();
    DisplayManager* _display;
    MediaManager* _media;
    ModeController* _modeController;
    GpsManager* _gps;
    RouteManager* _route;
    SettingsStore* _settings;
    NavigationMapManager* _mapManager;
    AlertManager* _alertManager;
    ImuManager* _imu;
    CloudOtaManager* _cloudOta = nullptr;
    NetworkState _networkState = NetworkState::Connecting;
    String _stationSsid;
    String _stationPassword;
    uint32_t _connectionStartedMs = 0;
    uint32_t _nextReconnectMs = 0;
    uint32_t _stationSwitchAtMs = 0;
    uint8_t _reconnectAttempt = 0;
    bool _mdnsStarted = false;
    DNSServer _dnsServer;
    bool _dnsStarted = false;
    bool _uploadRequestOk = false;
    String _uploadRequestError;
    uint8_t* _testImageUploadBuf = nullptr;
    size_t _testImageUploadLen = 0;
    String _testImageUploadError;
    bool _testImageUploadOk = false;
    uint8_t* _tileUploadBuf = nullptr;
    size_t _tileUploadLen = 0;
    int32_t _tileUploadZ = 0;
    int32_t _tileUploadX = 0;
    int32_t _tileUploadY = 0;
    bool _otaInProgress = false;
    bool _otaFsUnmounted = false;
    size_t _otaWrittenBytes = 0;
    int _otaCommand = 0;
    String _otaError;
    IPAddress _lastConnectedIp;
    String _lastConnectedSsid;

    void freeTestImageUploadBuffer();
    void freeTileUploadBuffer();
    void remountFsIfNeeded();

    void configureRoutes();
    void startStation();
    void startAccessPoint();
    void startDnsServer();
    void stopDnsServer();
    void handleStationConnected();
    void handleStationDisconnected();
    void scheduleStationSwitch(uint32_t delayMs);
    void updateNetwork();
    bool navigationActive() const;
    const char* networkStateName() const;

    void handleStatus();
    void handleConfig();
    void handleWifiConfig();
    void handleDestination();
    void handleNavigationStop();
    void handleNavigationReroute();
    void handleTestImage();
    void handleTestImageUpload();
    void handleTestImageClear();
    void handleAnimationBegin();
    void handleAnimationFrameUpload();
    void handleAnimationCommit();
    void handleAnimationDelete();
    void handleMapOfflineStats();
    void handleMapOfflineDelete();
    void handleMapTileUpload();
    void handleAlertConfigGet();
    void handleAlertConfigPost();
    void handleAlertTest();
    void handleImuApi();
    void handleImuClearAlert();
    void handleOtaInfo();
    void handleOtaUpdateDone();
    void handleOtaUploadProgress();
    void handleCloudOtaConfigGet();
    void handleCloudOtaConfigPost();
    void handleCloudOtaStatus();
    void handleCloudOtaCheck();
    void handleCloudOtaInstall();

    void sendJson(const String& body, int status = 200);
    void sendError(const String& error, int status);
    bool serveFile(const char* path, const char* contentType);
};
