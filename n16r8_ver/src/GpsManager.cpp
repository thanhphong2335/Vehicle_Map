#include "GpsManager.h"

#include <cmath>

namespace {
constexpr int kGpsRxPin = PinConfig::kGpsRxPin;  // GPS TX -> ESP32-S3 RX
constexpr int kGpsTxPin = PinConfig::kGpsTxPin;  // Optional: ESP32-S3 TX -> GPS RX
constexpr uint32_t kGpsBaud = 9600;
constexpr uint32_t kMaximumFixAgeMs = 3000;
constexpr uint8_t kMinimumSatellites = 4;
constexpr float kMaximumHdop = 5.0F;

bool isUsableCoordinate(double lat, double lon) {
    return std::isfinite(lat) && std::isfinite(lon) &&
           lat >= -90.0 && lat <= 90.0 &&
           lon >= -180.0 && lon <= 180.0 &&
           (std::fabs(lat) > 0.0001 || std::fabs(lon) > 0.0001);
}
} // namespace

void GpsManager::begin() {
    if (_mutex == nullptr) {
        _mutex = xSemaphoreCreateMutex();
    }
    _serial.begin(kGpsBaud, SERIAL_8N1, kGpsRxPin, kGpsTxPin);
    Serial.printf("GPS UART: RX=%d TX=%d baud=%lu\n",
                  kGpsRxPin,
                  kGpsTxPin,
                  static_cast<unsigned long>(kGpsBaud));
}

void GpsManager::loop() {
    while (_serial.available() > 0) {
        char batch[64];
        size_t count = 0;
        while (_serial.available() > 0 && count < sizeof(batch)) {
            batch[count++] = static_cast<char>(_serial.read());
        }
        if (count == 0) {
            break;
        }

        if (_mutex == nullptr || xSemaphoreTake(_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            bool updated = false;
            for (size_t i = 0; i < count; ++i) {
                if (_gps.encode(batch[i]) && _gps.location.isUpdated()) {
                    ++_fixSequence;
                    updated = true;
                }
            }
            if (updated && hasNeoFixLocked()) {
                cacheGoodFixLocked();
            }
            if (_mutex != nullptr) {
                xSemaphoreGive(_mutex);
            }
        } else {
            break;
        }
    }
}

void GpsManager::cacheGoodFixLocked() {
    const double lat = _gps.location.lat();
    const double lon = _gps.location.lng();
    if (!isUsableCoordinate(lat, lon)) {
        return;
    }
    const uint32_t satellites = _gps.satellites.isValid() ? _gps.satellites.value() : 0;
    _lastGoodFix.valid = true;
    _lastGoodFix.hasLastKnown = true;
    _lastGoodFix.latitude = lat;
    _lastGoodFix.longitude = lon;
    _lastGoodFix.speedKmh = _gps.speed.isValid() ? _gps.speed.kmph() : 0.0F;
    _lastGoodFix.courseDeg = _gps.course.isValid() ? _gps.course.deg() : 0.0F;
    _lastGoodFix.hdop = _gps.hdop.isValid() ? _gps.hdop.hdop() : 99.9F;
    _lastGoodFix.satellites = static_cast<uint8_t>(satellites > 255 ? 255 : satellites);
    _lastGoodFix.ageMs = _gps.location.age();
    _lastGoodFix.lastFixAgeMs = 0;
    _lastGoodFixAtMs = millis();
    _hasLastGoodFix = true;
}

GpsSnapshot GpsManager::snapshot() const {
    GpsSnapshot result;
    if (_mutex != nullptr && xSemaphoreTake(_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return result;
    }
    const uint32_t satellites = _gps.satellites.isValid() ? _gps.satellites.value() : 0;
    result.satellites = static_cast<uint8_t>(satellites > 255 ? 255 : satellites);
    result.ageMs = _gps.location.isValid() ? _gps.location.age() : UINT32_MAX;
    result.valid = hasNeoFixLocked();
    if (_gps.location.isValid()) {
        result.latitude = _gps.location.lat();
        result.longitude = _gps.location.lng();
    }
    result.speedKmh = _gps.speed.isValid() ? _gps.speed.kmph() : 0.0F;
    result.courseDeg = _gps.course.isValid() ? _gps.course.deg() : 0.0F;
    result.hdop = _gps.hdop.isValid() ? _gps.hdop.hdop() : 99.9F;
    result.hasLastKnown = result.valid || _hasLastGoodFix;
    result.lastFixAgeMs = result.valid ? 0U : (_hasLastGoodFix ? (millis() - _lastGoodFixAtMs) : UINT32_MAX);
    if (_mutex != nullptr) {
        xSemaphoreGive(_mutex);
    }
    return result;
}

bool GpsManager::lastKnownFix(GpsSnapshot& outSnapshot, uint32_t maxAgeMs) const {
    if (_mutex != nullptr && xSemaphoreTake(_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return false;
    }
    bool available = false;
    if (hasNeoFixLocked()) {
        outSnapshot = _lastGoodFix;
        outSnapshot.valid = true;
        outSnapshot.hasLastKnown = true;
        outSnapshot.latitude = _gps.location.lat();
        outSnapshot.longitude = _gps.location.lng();
        outSnapshot.speedKmh = _gps.speed.isValid() ? _gps.speed.kmph() : 0.0F;
        outSnapshot.courseDeg = _gps.course.isValid() ? _gps.course.deg() : 0.0F;
        outSnapshot.hdop = _gps.hdop.isValid() ? _gps.hdop.hdop() : 99.9F;
        const uint32_t satellites = _gps.satellites.isValid() ? _gps.satellites.value() : 0;
        outSnapshot.satellites = static_cast<uint8_t>(satellites > 255 ? 255 : satellites);
        outSnapshot.ageMs = _gps.location.age();
        outSnapshot.lastFixAgeMs = 0;
        available = isUsableCoordinate(outSnapshot.latitude, outSnapshot.longitude);
    } else if (_hasLastGoodFix) {
        const uint32_t ageSinceGoodMs = millis() - _lastGoodFixAtMs;
        if (ageSinceGoodMs <= maxAgeMs && isUsableCoordinate(_lastGoodFix.latitude, _lastGoodFix.longitude)) {
            outSnapshot = _lastGoodFix;
            outSnapshot.valid = false;
            outSnapshot.hasLastKnown = true;
            outSnapshot.lastFixAgeMs = ageSinceGoodMs;
            available = true;
        }
    }
    if (_mutex != nullptr) {
        xSemaphoreGive(_mutex);
    }
    return available;
}

uint32_t GpsManager::fixSequence() const {
    uint32_t seq = 0;
    if (_mutex == nullptr || xSemaphoreTake(_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        seq = _fixSequence;
        if (_mutex != nullptr) xSemaphoreGive(_mutex);
    }
    return seq;
}

uint32_t GpsManager::charactersProcessed() const {
    uint32_t chars = 0;
    if (_mutex == nullptr || xSemaphoreTake(_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        chars = _gps.charsProcessed();
        if (_mutex != nullptr) xSemaphoreGive(_mutex);
    }
    return chars;
}

bool GpsManager::hasNeoFixLocked() const {
    if (!_gps.location.isValid() || !isUsableCoordinate(_gps.location.lat(), _gps.location.lng())) {
        return false;
    }
    const uint32_t satellites = _gps.satellites.isValid() ? _gps.satellites.value() : 0;
    const bool hdopOk = !_gps.hdop.isValid() ||
                        (_gps.hdop.hdop() > 0.0F && _gps.hdop.hdop() <= kMaximumHdop);
    return _gps.location.age() <= kMaximumFixAgeMs &&
           satellites >= kMinimumSatellites &&
           hdopOk;
}
