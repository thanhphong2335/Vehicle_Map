#pragma once

#include <Arduino.h>
#include <FS.h>
#include <LittleFS.h>
#include <LovyanGFX.hpp>
#include <atomic>

#include "DisplayConfig.h"
#include "MotoMapTypes.h"
#include "PinConfig.h"

class DisplayManager {
public:
    DisplayManager();

    void begin();
    void setMode(DeviceMode mode);
    void enterNavigationMode();
    void showNavigation(const NavigationData& data);
    void showIdle(const String& detail = "Chua ket noi Wi-Fi");
    void showMediaPlaceholder();
    void showError(const String& message);
    void showStatus(const String& title, const String& detail, uint16_t color = TFT_CYAN);
    // SOS countdown screen: secondsLeft=remaining time, cancelled=true shows green "HUY" message
    void showSosCountdown(int secondsLeft, bool cancelled = false);
    void showSosSent(const String& statusDetail);
    bool drawJpeg(const uint8_t* data, size_t length);
    bool drawJpegFile(const String& path, bool setMediaMode = true);
    int32_t width() const { return DisplayConfig::kWidth; }
    int32_t height() const { return DisplayConfig::kHeight; }
    DeviceMode mode() const { return _mode.load(std::memory_order_acquire); }
    bool isShowingQr() const { return _showingQr.load(std::memory_order_acquire); }

    lgfx::LGFX_Device& device();

private:
    class Panel : public lgfx::LGFX_Device {
    public:
        Panel();
    private:
        lgfx::Bus_SPI _bus;
        lgfx::Panel_ST7789 _panel;
    };

    Panel _display;
    std::atomic<DeviceMode> _mode{DeviceMode::Idle};
    std::atomic<bool> _showingQr{false};

    void drawHeader(const char* title, uint16_t color);
    void drawArrow(Maneuver maneuver);
    void drawCentered(const String& text, int32_t y, uint8_t size, uint16_t color,
                      uint16_t background = TFT_BLACK);
    void drawMetric(const String& label, const String& value, int32_t x, int32_t y, int32_t width);
};
