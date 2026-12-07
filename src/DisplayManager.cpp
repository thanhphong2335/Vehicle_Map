#include "DisplayManager.h"
#include "DebugLog.h"
#include "SyncGuards.h"
#include "TextUtils.h"

#include <LittleFS.h>
#include <TJpg_Decoder.h>
#include <WiFi.h>

namespace {
constexpr int32_t kWidth = DisplayConfig::kWidth;
constexpr int32_t kHeight = DisplayConfig::kHeight;
DisplayManager* gDisplayManager = nullptr;

bool jpegOutput(int16_t x, int16_t y, uint16_t width, uint16_t height, uint16_t* bitmap) {
    if (gDisplayManager == nullptr || x >= kWidth || y >= kHeight) {
        return false;
    }

    gDisplayManager->device().pushImage(x, y, width, height, bitmap);
    return true;
}

String compactDistance(uint32_t meters) {
    if (meters >= 10000) {
        return String(meters / 1000) + " km";
    }
    if (meters >= 1000) {
        return String(meters / 1000.0F, 1) + " km";
    }
    return String(meters) + " m";
}
}

DisplayManager::Panel::Panel() {
    {
        auto config = _bus.config();
        config.spi_host = SPI2_HOST; // FSPI on ESP32-S3
        config.spi_mode = 0;
        config.freq_write = 50000000;
        config.freq_read = 16000000;
        config.spi_3wire = true;
        config.use_lock = true;
        config.dma_channel = SPI_DMA_CH_AUTO;
        config.pin_sclk = PinConfig::kPinSclk;
        config.pin_mosi = PinConfig::kPinMosi;
        config.pin_miso = PinConfig::kPinMiso;
        config.pin_dc = PinConfig::kPinDc;
        _bus.config(config);
        _panel.setBus(&_bus);
    }

    {
        auto config = _panel.config();
        config.pin_cs = PinConfig::kPinCs;
        config.pin_rst = PinConfig::kPinRst;
        config.pin_busy = -1;
        config.memory_width = DisplayConfig::kMemoryWidth;
        config.memory_height = DisplayConfig::kMemoryHeight;
        config.panel_width = DisplayConfig::kPanelWidth;
        config.panel_height = DisplayConfig::kPanelHeight;
        config.offset_x = DisplayConfig::kOffsetX;
        config.offset_y = DisplayConfig::kOffsetY;
        config.offset_rotation = 0;
        config.dummy_read_pixel = 8;
        config.dummy_read_bits = 1;
        config.readable = false;
        config.invert = true;
        config.rgb_order = false;
        config.dlen_16bit = false;
        config.bus_shared = true;
        _panel.config(config);
    }

    setPanel(&_panel);
}

DisplayManager::DisplayManager() = default;

void DisplayManager::begin() {
    if (DisplayConfig::kHasBacklightPin && PinConfig::kPinBl >= 0) {
        pinMode(PinConfig::kPinBl, OUTPUT);
        digitalWrite(PinConfig::kPinBl, HIGH);
    }

    _display.init();
    _display.setRotation(1);
    _display.setColorDepth(16);
    _display.fillScreen(TFT_BLACK);

    gDisplayManager = this;
    TJpgDec.setJpgScale(1);
    TJpgDec.setSwapBytes(true);
    TJpgDec.setCallback(jpegOutput);
}

void DisplayManager::setMode(DeviceMode mode) {
    _mode = mode;
    if (mode != DeviceMode::Idle) _showingQr = false;
    switch (mode) {
        case DeviceMode::Idle: showIdle(); break;
        case DeviceMode::Media: showMediaPlaceholder(); break;
        case DeviceMode::Error: showError("Device error"); break;
        case DeviceMode::Navigation: break;
    }
}

void DisplayManager::enterNavigationMode() {
    _mode.store(DeviceMode::Navigation, std::memory_order_release);
    _showingQr.store(false, std::memory_order_release);
}

void DisplayManager::drawHeader(const char* title, uint16_t color) {
    _display.fillRect(0, 0, kWidth, 24, TFT_BLACK);
    _display.setTextColor(color, TFT_BLACK);
    _display.setTextSize(1);
    _display.setCursor(8, 8);
    _display.print(title);
    _display.drawFastHLine(0, 24, kWidth, color);
}

void DisplayManager::drawCentered(const String& text,
                                  int32_t y,
                                  uint8_t size,
                                  uint16_t color,
                                  uint16_t background) {
    _display.setTextSize(size);
    _display.setTextColor(color, background);
    const int16_t width = _display.textWidth(text);
    _display.setCursor(max<int32_t>(0, (kWidth - width) / 2), y);
    _display.print(text);
}

void DisplayManager::drawMetric(const String& label,
                                const String& value,
                                int32_t x,
                                int32_t y,
                                int32_t width) {
    _display.fillRect(x, y, width, 38, TFT_DARKGREY);
    _display.setTextSize(1);
    _display.setTextColor(TFT_LIGHTGREY, TFT_DARKGREY);
    _display.setCursor(x + 5, y + 5);
    _display.print(label);
    _display.setTextColor(TFT_WHITE, TFT_DARKGREY);
    _display.setCursor(x + 5, y + 20);
    _display.print(value);
}

void DisplayManager::drawArrow(Maneuver maneuver) {
    constexpr int16_t cx = 56;
    const int16_t cy = kHeight >= 220 ? 112 : 88;
    constexpr uint16_t color = TFT_CYAN;
    _display.fillRect(0, 25, 112, kHeight - 25, TFT_BLACK);

    switch (maneuver) {
        case Maneuver::Left:
            _display.drawWideLine(75, cy + 46, 75, cy - 10, 13, color);
            _display.drawWideLine(75, cy - 10, 32, cy - 10, 13, color);
            _display.fillCircle(75, cy - 10, 6, color);
            _display.fillTriangle(11, cy - 10, 33, cy - 28, 33, cy + 8, color);
            break;
        case Maneuver::Right:
            _display.drawWideLine(37, cy + 46, 37, cy - 10, 13, color);
            _display.drawWideLine(37, cy - 10, 80, cy - 10, 13, color);
            _display.fillCircle(37, cy - 10, 6, color);
            _display.fillTriangle(101, cy - 10, 79, cy - 28, 79, cy + 8, color);
            break;
        case Maneuver::UTurn:
            _display.drawWideLine(30, cy + 30, 30, cy - 15, 10, color);
            _display.drawWideLine(30, cy - 15, 82, cy - 15, 10, color);
            _display.drawWideLine(82, cy - 15, 82, cy + 22, 10, color);
            _display.fillTriangle(82, cy + 38, 66, cy + 12, 98, cy + 12, color);
            break;
        case Maneuver::Roundabout:
            _display.drawCircle(cx, cy, 34, color);
            _display.drawCircle(cx, cy, 20, color);
            _display.fillTriangle(cx + 21, cy - 28, cx + 46, cy - 25, cx + 31, cy - 7, color);
            break;
        case Maneuver::Arrive:
            _display.fillRect(cx - 6, cy - 36, 12, 76, color);
            _display.fillTriangle(cx + 6, cy - 36, cx + 47, cy - 16, cx + 6, cy + 4, color);
            break;
        case Maneuver::Straight:
        default:
            _display.fillRect(cx - 9, cy - 12, 18, 56, color);
            _display.fillTriangle(cx, cy - 48, cx - 30, cy - 10, cx + 30, cy - 10, color);
            break;
    }
}

void DisplayManager::showNavigation(const NavigationData& data) {
    _mode = DeviceMode::Navigation;
    _showingQr = false;
    _display.fillScreen(TFT_BLACK);
    drawHeader(data.statusMessage.length() ? data.statusMessage.c_str() : "NAVIGATION", TFT_GREEN);
    drawArrow(data.maneuver);

    _display.setTextColor(TFT_WHITE, TFT_BLACK);
    _display.setTextSize(3);
    _display.setCursor(118, 34);
    _display.print(compactDistance(data.distanceToTurnM));

    String road = tftSafeText(data.roadName.length() ? data.roadName : "Unnamed road");
    while (road.length() > 0 && _display.textWidth(road) > 194) {
        road.remove(road.length() - 1);
    }
    _display.setTextSize(2);
    _display.setTextColor(TFT_YELLOW, TFT_BLACK);
    _display.setCursor(118, 72);
    _display.print(road);

    const int32_t metricY = kHeight >= 220 ? 164 : 105;
    const int32_t statusY = metricY + 43;
    drawMetric("REMAIN", compactDistance(data.remainingDistanceM), 116, metricY, 76);
    drawMetric("ETA", String(data.etaSeconds / 60) + " min", 196, metricY, 58);
    drawMetric("SPEED", String(static_cast<int>(data.speedKmh + 0.5F)) + " km/h", 258, metricY, 62);

    _display.fillRect(116, statusY, 204, kHeight - statusY, TFT_BLACK);
    _display.setTextSize(1);
    _display.setTextColor(data.gpsValid ? TFT_GREEN : TFT_RED, TFT_BLACK);
    _display.setCursor(120, statusY + 8);
    _display.printf("GPS %u", data.satellites);
    _display.setTextColor(data.wifiConnected ? TFT_CYAN : TFT_ORANGE, TFT_BLACK);
    _display.setCursor(190, statusY + 8);
    _display.print(data.wifiConnected ? "Wi-Fi online" : "Wi-Fi offline");
}

void DisplayManager::showIdle(const String& detail) {
    _mode = DeviceMode::Idle;

    const bool isWebUrl = (detail.startsWith("http://") || detail.startsWith("https://")) &&
                          (detail.indexOf("192.168.4.1") < 0);
    _showingQr = isWebUrl;
    DEBUG_LOG("DISPLAY", "showIdle: detail='%s', isWebUrl=%d, showingQr=%d",
              detail.c_str(), isWebUrl ? 1 : 0, _showingQr ? 1 : 0);

    // Helper to render Wi-Fi status in the top-right header without overlapping "MOTOMAP S3"
    const auto drawWifiHeaderBadge = [this](uint16_t connectedColor, uint16_t disconnectedColor) {
        _display.setTextSize(1);
        const bool wifiOk = (WiFi.status() == WL_CONNECTED) && (WiFi.SSID().length() > 0);
        String label = wifiOk ? ("WiFi: " + tftSafeText(WiFi.SSID())) : String("Not connected WiFi");
        constexpr int16_t kRightEdge = 308;
        constexpr int16_t kMaxWidth = 156;
        while (label.length() > 4 && _display.textWidth(label) > kMaxWidth) {
            label.remove(label.length() - 1);
        }
        const int16_t x = max<int16_t>(150, kRightEdge - _display.textWidth(label));
        _display.setTextColor(wifiOk ? connectedColor : disconnectedColor);
        _display.setCursor(x, 25);
        _display.print(label);
    };

    // 1. Try to load the beautiful sci-fi background graphic (/ui/setup_background.jpg)
    const bool hasBgImage = drawJpegFile("/ui/setup_background.jpg", false);
    _mode = DeviceMode::Idle;
    _showingQr = isWebUrl;

    if (hasBgImage) {
        // Draw exact header on top of the graphic background
        _display.setTextSize(2);
        _display.setTextColor(0xFD20);
        _display.setCursor(22, 22);
        _display.print("MOTOMAP S3");
        drawWifiHeaderBadge(TFT_GREEN, 0xF81F);

        if (isWebUrl) {
            // =========================================================================
            // CONNECTED STATE: ENLARGED QR CODE CENTERED, NO HTTP TEXT, BALANCED UI
            // =========================================================================
            const int16_t padSize = (kHeight >= 220) ? 166 : 110;
            const int16_t padX = (kWidth - padSize) / 2;
            const int16_t padY = (kHeight >= 220) ? 45 : 38;
            const int16_t qrSize = (kHeight >= 220) ? 150 : 96;
            const int16_t qrX = padX + (padSize - qrSize) / 2;
            const int16_t qrY = padY + (padSize - qrSize) / 2;

            DEBUG_LOG("DISPLAY", "Drawing enlarged QR card (%dx%d at %d,%d) qrSize=%d on setup_background.jpg",
                      padSize, padSize, padX, padY, qrSize);

            // Pure white rounded card for crisp camera contrast
            _display.fillRoundRect(padX, padY, padSize, padSize, 6, TFT_WHITE);
            // LovyanGFX QR code generator (margin=false because 6px white padding is provided)
            _display.qrcode(detail.c_str(), qrX, qrY, qrSize, 1, false);

            DEBUG_LOG("DISPLAY", "showIdle QR rendered successfully.");
            return;
        }

        // =========================================================================
        // AP SETUP STATE: EXACT ORIGINAL TEXT OVERLAYS ON setup_background.jpg
        // =========================================================================
        const auto drawOverlayText = [this](const String& text,
                                            int16_t x,
                                            int16_t y,
                                            uint8_t size,
                                            uint16_t color) {
            _display.setTextSize(size);
            _display.setTextColor(color);
            _display.setCursor(x, y);
            _display.print(text);
        };

        drawOverlayText("STATUS:", 24, 50, 1, 0xF81F);
        drawOverlayText(detail, 36, 74, 2, TFT_WHITE);

        drawOverlayText("WIFI AP:", 32, 125, 1, 0xF81F);
        drawOverlayText("MotoMap-ESP32", 50, 148, 2, TFT_WHITE);
        drawOverlayText("(Khong can mat khau)", 50, 178, 1, 0xFD20);
        return;
    }

    // 2. Fallback Cyberneon drawn template if setup_background.jpg is missing
    constexpr uint16_t kBackground = 0x1005;
    constexpr uint16_t kCyanNeon = 0xFD20;
    constexpr uint16_t kMagentaNeon = 0xF81F;
    constexpr uint16_t kLilacNeon = 0xFB7F;
    constexpr uint16_t kTrace = 0x780E;

    const auto drawCutFrame = [this](int16_t x, int16_t y, int16_t width, int16_t height, uint16_t color) {
        constexpr int16_t kCut = 7;
        const int16_t right = x + width - 1;
        const int16_t bottom = y + height - 1;
        _display.drawFastHLine(x + kCut, y, width - 2 * kCut, color);
        _display.drawFastHLine(x + kCut, bottom, width - 2 * kCut, color);
        _display.drawFastVLine(x, y + kCut, height - 2 * kCut, color);
        _display.drawFastVLine(right, y + kCut, height - 2 * kCut, color);
        _display.drawLine(x, y + kCut, x + kCut, y, color);
        _display.drawLine(right - kCut, y, right, y + kCut, color);
        _display.drawLine(x, bottom - kCut, x + kCut, bottom, color);
        _display.drawLine(right - kCut, bottom, right, bottom - kCut, color);
    };

    _display.fillScreen(kBackground);
    for (int16_t y = 38; y < kHeight - 10; y += 10) {
        _display.drawFastHLine(16, y, kWidth - 32, 0x1807);
    }
    drawCutFrame(4, 4, kWidth - 8, kHeight - 8, 0x500B);
    drawCutFrame(7, 7, kWidth - 14, kHeight - 14, kMagentaNeon);
    drawCutFrame(11, 11, kWidth - 22, kHeight - 22, kCyanNeon);
    _display.fillRect(24, 15, 74, 2, kCyanNeon);
    _display.fillRect(113, 14, 94, 3, kMagentaNeon);
    _display.fillRect(224, 15, 70, 2, kCyanNeon);

    _display.setTextSize(2);
    _display.setTextColor(kCyanNeon, kBackground);
    _display.setCursor(22, 22);
    _display.print("MOTOMAP S3");
    drawWifiHeaderBadge(TFT_GREEN, kMagentaNeon);

    if (isWebUrl) {
        const int16_t padSize = (kHeight >= 220) ? 166 : 110;
        const int16_t padX = (kWidth - padSize) / 2;
        const int16_t padY = (kHeight >= 220) ? 45 : 38;
        const int16_t qrSize = (kHeight >= 220) ? 150 : 96;
        const int16_t qrX = padX + (padSize - qrSize) / 2;
        const int16_t qrY = padY + (padSize - qrSize) / 2;

        _display.fillRoundRect(padX, padY, padSize, padSize, 6, TFT_WHITE);
        _display.qrcode(detail.c_str(), qrX, qrY, qrSize, 1, false);
    } else {
        _display.setTextColor(kLilacNeon, kBackground);
        _display.setTextSize(1);
        _display.setCursor(22, 48);
        _display.print("STATUS");
        _display.fillRect(22, 61, kWidth - 44, 1, kTrace);
        drawCentered(detail, 70, 2, TFT_WHITE, kBackground);

        drawCutFrame(20, 105, kWidth - 40, 65, kCyanNeon);
        _display.setTextColor(kCyanNeon, kBackground);
        _display.setTextSize(1);
        _display.setCursor(32, 115);
        _display.print("WIFI AP (KHONG MAT KHAU):");
        _display.drawFastHLine(190, 120, 90, kTrace);
        drawCentered("MotoMap-ESP32", 140, 2, TFT_WHITE, kBackground);
    }

    for (int16_t x = 34; x <= 58; x += 8) _display.fillRect(x, 220, 3, 3, kCyanNeon);
    for (int16_t x = 262; x <= 286; x += 8) _display.fillRect(x, 220, 3, 3, kMagentaNeon);
    _display.drawFastHLine(82, 221, 156, kTrace);
}

void DisplayManager::showSosCountdown(int secondsLeft, bool cancelled) {
    // ── SOS Countdown Screen ─────────────────────────────────────────────────
    // Uses /ui/sos_background.jpg (320x240) + smooth rounded LovyanGFX fonts
    // (FreeSansBold / DejaVu56) instead of pixelated GLCD bitmap scaling.
    // ─────────────────────────────────────────────────────────────────────────
    const DeviceMode prevMode = _mode.load(std::memory_order_acquire);
    _showingQr.store(false, std::memory_order_release);

    if (cancelled) {
        _display.fillScreen(0x0240); // Deep emerald-black
        _display.drawRoundRect(8, 8, kWidth - 16, kHeight - 16, 12, 0x07E0);
        _display.drawRoundRect(9, 9, kWidth - 18, kHeight - 18, 11, 0x07E0);

        _display.setTextSize(1);
        _display.setFont(&fonts::FreeSansBold24pt7b);
        _display.setTextColor(0x07E0, 0x0240);
        const String msgA = "DA HUY";
        _display.setCursor(max<int32_t>(0, (kWidth - _display.textWidth(msgA)) / 2), 80);
        _display.print(msgA);

        _display.setFont(&fonts::FreeSansBold12pt7b);
        _display.setTextColor(TFT_WHITE, 0x0240);
        const String msgB = "Khong gui SOS";
        _display.setCursor(max<int32_t>(0, (kWidth - _display.textWidth(msgB)) / 2), 140);
        _display.print(msgB);

        _display.setFont(nullptr);
        _mode.store(prevMode, std::memory_order_release);
        return;
    }

    constexpr uint16_t kBgFallback = 0x1002;
    constexpr uint16_t kAccentRed = 0xF800;
    constexpr uint16_t kAmber = 0xFD20;

    const bool hasBg = drawJpegFile("/ui/sos_background.jpg", false);
    _mode.store(prevMode, std::memory_order_release);

    if (!hasBg) {
        _display.fillScreen(kBgFallback);
        _display.drawRoundRect(6, 6, kWidth - 12, kHeight - 12, 12, kAccentRed);
        _display.drawRoundRect(7, 7, kWidth - 14, kHeight - 14, 11, kAccentRed);
    }

    _display.setTextSize(1);

    // Top question in smooth rounded bold font
    _display.setFont(&fonts::FreeSansBold12pt7b);
    _display.setTextColor(TFT_YELLOW);
    const String q1 = "BAN BI TAI NAN?";
    _display.setCursor(max<int32_t>(0, (kWidth - _display.textWidth(q1)) / 2), 26);
    _display.print(q1);

    // Large smooth rounded countdown digits (DejaVu56)
    _display.setFont(&fonts::DejaVu56);
    _display.setTextColor(TFT_WHITE);
    const String countStr = String(secondsLeft) + "s";
    _display.setCursor(max<int32_t>(0, (kWidth - _display.textWidth(countStr)) / 2), 70);
    _display.print(countStr);

    // Short cancel instruction in smooth rounded font
    _display.setFont(&fonts::FreeSansBold9pt7b);
    _display.setTextColor(kAmber);
    const String inst = "Giu nut 3s de HUY";
    _display.setCursor(max<int32_t>(0, (kWidth - _display.textWidth(inst)) / 2), 148);
    _display.print(inst);

    // Rounded progress bar
    constexpr int32_t barX = 28;
    constexpr int32_t barY = 184;
    constexpr int32_t barMaxW = kWidth - 56;
    constexpr int32_t barH = 14;
    const int32_t barW = max<int32_t>(0, barMaxW * secondsLeft / 30);
    _display.fillRoundRect(barX, barY, barMaxW, barH, 7, 0x2800);
    if (barW >= 14) {
        _display.fillRoundRect(barX, barY, barW, barH, 7, kAccentRed);
    } else if (barW > 0) {
        _display.fillRect(barX + 2, barY + 2, barW, barH - 4, kAccentRed);
    }
    _display.drawRoundRect(barX, barY, barMaxW, barH, 7, kAmber);

    // Restore default bitmap font for other DisplayManager screens
    _display.setFont(nullptr);
}

void DisplayManager::showSosSent(const String& statusDetail) {
    const DeviceMode prevMode = _mode.load(std::memory_order_acquire);
    _showingQr.store(false, std::memory_order_release);

    constexpr uint16_t kBgFallback = 0x4000;
    constexpr uint16_t kAccentRed = 0xF800;
    constexpr uint16_t kAmber = 0xFD20;

    const bool hasBg = drawJpegFile("/ui/sos_background.jpg", false);
    _mode.store(prevMode, std::memory_order_release);

    if (!hasBg) {
        _display.fillScreen(kBgFallback);
        _display.drawRoundRect(6, 6, kWidth - 12, kHeight - 12, 12, kAccentRed);
        _display.drawRoundRect(7, 7, kWidth - 14, kHeight - 14, 11, kAccentRed);
    }

    _display.setTextSize(1);
    _display.setFont(&fonts::FreeSansBold18pt7b);
    _display.setTextColor(TFT_YELLOW);
    const String title = "SOS DA GUI";
    _display.setCursor(max<int32_t>(0, (kWidth - _display.textWidth(title)) / 2), 28);
    _display.print(title);

    _display.setFont(&fonts::FreeSansBold12pt7b);
    _display.setTextColor(TFT_WHITE);
    const String subtitle = "Da gui canh bao Zalo";
    _display.setCursor(max<int32_t>(0, (kWidth - _display.textWidth(subtitle)) / 2), 86);
    _display.print(subtitle);

    _display.fillRoundRect(16, 126, kWidth - 32, 42, 6, 0x2000);
    _display.drawRoundRect(16, 126, kWidth - 32, 42, 6, kAccentRed);
    String safeStatus = tftSafeText(statusDetail.length() ? statusDetail : "Sending SOS...");
    _display.setFont(&fonts::FreeSansBold9pt7b);
    _display.setTextColor(TFT_LIGHTGREY);
    const int32_t maxStatusW = kWidth - 48;
    if (_display.textWidth(safeStatus) > maxStatusW) {
        while (safeStatus.length() > 3 && _display.textWidth(safeStatus + "...") > maxStatusW) {
            safeStatus.remove(safeStatus.length() - 1);
        }
        safeStatus += "...";
    }
    _display.setCursor(max<int32_t>(18, (kWidth - _display.textWidth(safeStatus)) / 2), 140);
    _display.print(safeStatus);

    _display.setTextColor(kAmber);
    const String exitHint = "Giu nut 5s de thoat";
    _display.setCursor(max<int32_t>(0, (kWidth - _display.textWidth(exitHint)) / 2), 196);
    _display.print(exitHint);

    _display.setFont(nullptr);
}

void DisplayManager::showMediaPlaceholder() {
    _mode = DeviceMode::Media;
    _showingQr = false;
    _display.fillScreen(TFT_BLACK);
    drawHeader("MEDIA", TFT_MAGENTA);
    const int32_t titleY = kHeight >= 220 ? 94 : 70;
    drawCentered("No saved animation", titleY, 2, TFT_WHITE);
    drawCentered("Upload from MotoMap web", titleY + 42, 1, TFT_LIGHTGREY);
}

void DisplayManager::showError(const String& message) {
    _mode = DeviceMode::Error;
    _showingQr = false;
    showStatus("ERROR", message, TFT_RED);
}

void DisplayManager::showStatus(const String& title, const String& detail, uint16_t color) {
    _display.fillScreen(TFT_BLACK);
    drawHeader(title.c_str(), color);
    drawCentered(detail, kHeight >= 220 ? 110 : 76, 2, color);
}

bool DisplayManager::drawJpeg(const uint8_t* data, size_t length) {
    if (data == nullptr || length == 0) {
        return false;
    }
    _mode = DeviceMode::Media;
    TJpgDec.setJpgScale(1);
    _display.startWrite();
    const bool ok = (TJpgDec.drawJpg(0, 0, data, length) == JDR_OK);
    _display.endWrite();
    return ok;
}

bool DisplayManager::drawJpegFile(const String& path, bool setMediaMode) {
    constexpr size_t kMaxJpegFileBytes = 512U * 1024U;
    uint8_t* buffer = nullptr;
    size_t fileSize = 0;

    {
        FsLock fsLock(pdMS_TO_TICKS(1000));
        if (!fsLock.locked() || !LittleFS.exists(path)) {
            return false;
        }
        File file = LittleFS.open(path, FILE_READ);
        if (!file) {
            return false;
        }
        fileSize = file.size();
        if (fileSize < 4 || fileSize > kMaxJpegFileBytes) {
            file.close();
            return false;
        }
        buffer = static_cast<uint8_t*>(ps_malloc(fileSize));
        if (buffer == nullptr) {
            buffer = static_cast<uint8_t*>(malloc(fileSize));
        }
        if (buffer == nullptr) {
            file.close();
            return false;
        }
        const size_t bytesRead = file.read(buffer, fileSize);
        file.close();
        if (bytesRead != fileSize || buffer[0] != 0xFF || buffer[1] != 0xD8) {
            free(buffer);
            return false;
        }
    }

    if (setMediaMode) {
        _mode = DeviceMode::Media;
        _showingQr = false;
    }
    TJpgDec.setJpgScale(1);
    _display.startWrite();
    const bool ok = (TJpgDec.drawJpg(0, 0, buffer, fileSize) == JDR_OK);
    _display.endWrite();
    free(buffer);
    return ok;
}

lgfx::LGFX_Device& DisplayManager::device() {
    return _display;
}
