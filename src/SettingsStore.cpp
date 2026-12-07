#include "SettingsStore.h"

#include <Preferences.h>

namespace {
class NvsLock {
public:
    explicit NvsLock(SemaphoreHandle_t mutex) : _mutex(mutex) {
        if (_mutex != nullptr) {
            _acquired = (xSemaphoreTakeRecursive(_mutex, pdMS_TO_TICKS(1000)) == pdTRUE);
        } else {
            _acquired = true;
        }
    }
    ~NvsLock() {
        if (_acquired && _mutex != nullptr) {
            xSemaphoreGiveRecursive(_mutex);
        }
    }
    bool locked() const { return _acquired; }
private:
    SemaphoreHandle_t _mutex;
    bool _acquired = false;
};

constexpr char kNamespace[] = "motomap";
constexpr char kWifiSsid[] = "wifi_ssid";
constexpr char kWifiPassword[] = "wifi_pass";
constexpr char kDestinationValid[] = "dest_valid";
constexpr char kDestinationActive[] = "dest_active";
constexpr char kDestinationLat[] = "dest_lat";
constexpr char kDestinationLon[] = "dest_lon";
constexpr char kDestinationLabel[] = "dest_label";
constexpr char kDestinationVehicle[] = "dest_vehicle";
constexpr char kAlertEnabled[] = "alrt_en";
constexpr char kAlertGateway[] = "alrt_url";
constexpr char kAlertAuthKey[] = "alrt_key";
constexpr char kAlertChatIds[] = "alrt_chats";
constexpr char kOtaUrl[] = "ota_url";
constexpr char kOtaKey[] = "ota_key";
constexpr char kOtaAuto[] = "ota_auto";
}

bool SettingsStore::begin() {
    if (_mutex == nullptr) {
        _mutex = xSemaphoreCreateRecursiveMutex();
    }
    NvsLock lock(_mutex);
    if (!lock.locked()) return false;
    Preferences preferences;
    const bool ok = preferences.begin(kNamespace, false);
    preferences.end();
    return ok;
}

bool SettingsStore::loadWifi(String& ssid, String& password) const {
    NvsLock lock(_mutex);
    if (!lock.locked()) return false;
    Preferences preferences;
    if (!preferences.begin(kNamespace, true)) {
        return false;
    }
    ssid = preferences.getString(kWifiSsid, "");
    password = preferences.getString(kWifiPassword, "");
    preferences.end();
    return ssid.length() > 0;
}

bool SettingsStore::saveWifi(const String& ssid, const String& password) {
    if (ssid.length() == 0 || ssid.length() > 32 || password.length() > 63) {
        return false;
    }
    NvsLock lock(_mutex);
    if (!lock.locked()) return false;
    Preferences preferences;
    if (!preferences.begin(kNamespace, false)) {
        return false;
    }
    const size_t ssidBytes = preferences.putString(kWifiSsid, ssid);
    const size_t passwordBytes = preferences.putString(kWifiPassword, password);
    preferences.end();
    return ssidBytes > 0 && (password.length() == 0 || passwordBytes > 0);
}

bool SettingsStore::hasWifi() const {
    String ssid;
    String password;
    return loadWifi(ssid, password);
}

DestinationData SettingsStore::loadDestination() const {
    DestinationData destination;
    NvsLock lock(_mutex);
    if (!lock.locked()) return destination;
    Preferences preferences;
    if (!preferences.begin(kNamespace, true)) {
        return destination;
    }
    destination.valid = preferences.getBool(kDestinationValid, false);
    destination.active = preferences.getBool(kDestinationActive, false);
    destination.latitude = preferences.getDouble(kDestinationLat, 0.0);
    destination.longitude = preferences.getDouble(kDestinationLon, 0.0);
    destination.label = preferences.getString(kDestinationLabel, "");
    destination.vehicle = preferences.getString(kDestinationVehicle, "motorcycle");
    preferences.end();

    if (destination.latitude < -90.0 || destination.latitude > 90.0 ||
        destination.longitude < -180.0 || destination.longitude > 180.0) {
        destination.valid = false;
        destination.active = false;
    }
    return destination;
}

bool SettingsStore::saveDestination(const DestinationData& destination) {
    if (!destination.valid || destination.latitude < -90.0 || destination.latitude > 90.0 ||
        destination.longitude < -180.0 || destination.longitude > 180.0) {
        return false;
    }

    NvsLock lock(_mutex);
    if (!lock.locked()) return false;
    Preferences preferences;
    if (!preferences.begin(kNamespace, false)) {
        return false;
    }
    bool ok = preferences.putBool(kDestinationValid, true);
    ok = preferences.putBool(kDestinationActive, destination.active) && ok;
    ok = preferences.putDouble(kDestinationLat, destination.latitude) > 0 && ok;
    ok = preferences.putDouble(kDestinationLon, destination.longitude) > 0 && ok;
    ok = preferences.putString(kDestinationLabel, destination.label.substring(0, 80)) > 0 && ok;
    ok = preferences.putString(kDestinationVehicle, destination.vehicle) > 0 && ok;
    preferences.end();
    return ok;
}

bool SettingsStore::setDestinationActive(bool active) {
    NvsLock lock(_mutex);
    if (!lock.locked()) return false;
    Preferences preferences;
    if (!preferences.begin(kNamespace, false)) {
        return false;
    }
    const bool ok = preferences.putBool(kDestinationActive, active);
    preferences.end();
    return ok;
}

bool SettingsStore::loadAlertConfig(AlertConfig& config) const {
    NvsLock lock(_mutex);
    if (!lock.locked()) return false;
    Preferences preferences;
    if (!preferences.begin(kNamespace, true)) {
        return false;
    }
    config.enabled = preferences.getBool(kAlertEnabled, true);
    config.gatewayUrl = preferences.getString(kAlertGateway, "");
    config.authKey = preferences.getString(kAlertAuthKey, "");
    config.chatIds = preferences.getString(kAlertChatIds, "");
    preferences.end();
    return true;
}

bool SettingsStore::saveAlertConfig(const AlertConfig& config) {
    NvsLock lock(_mutex);
    if (!lock.locked()) return false;
    Preferences preferences;
    if (!preferences.begin(kNamespace, false)) {
        return false;
    }
    bool ok = preferences.putBool(kAlertEnabled, config.enabled);
    preferences.putString(kAlertGateway, config.gatewayUrl);
    preferences.putString(kAlertAuthKey, config.authKey);
    preferences.putString(kAlertChatIds, config.chatIds);
    preferences.end();
    return ok;
}

bool SettingsStore::loadCloudOtaConfig(CloudOtaConfig& config) const {
    NvsLock lock(_mutex);
    if (!lock.locked()) return false;
    Preferences preferences;
    if (!preferences.begin(kNamespace, true)) {
        return false;
    }
    config.manifestUrl = preferences.getString(kOtaUrl, "");
    config.authKey = preferences.getString(kOtaKey, "");
    config.autoCheck = preferences.getBool(kOtaAuto, false);
    preferences.end();
    return true;
}

bool SettingsStore::saveCloudOtaConfig(const CloudOtaConfig& config) {
    NvsLock lock(_mutex);
    if (!lock.locked()) return false;
    Preferences preferences;
    if (!preferences.begin(kNamespace, false)) {
        return false;
    }
    preferences.putString(kOtaUrl, config.manifestUrl);
    preferences.putString(kOtaKey, config.authKey);
    const bool ok = preferences.putBool(kOtaAuto, config.autoCheck);
    preferences.end();
    return ok;
}
