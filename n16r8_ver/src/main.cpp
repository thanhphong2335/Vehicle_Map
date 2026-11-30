#include <Arduino.h>
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>

#include "AlertManager.h"
#include "ButtonManager.h"
#include "ConnectionManager.h"
#include "DebugLog.h"
#include "DisplayManager.h"
#include "GpsManager.h"
#include "ImuManager.h"
#include "MediaManager.h"
#include "ModeController.h"
#if defined(MOTOMAP_NAV_MAP)
#include "NavigationMapManager.h"
#endif
#include "PinConfig.h"
#include "RouteManager.h"
#include "SettingsStore.h"
#include "SyncGuards.h"

ButtonManager buttonManager(PinConfig::kButtonPin);
DisplayManager displayManager;
SettingsStore settingsStore;
AlertManager alertManager(&settingsStore);
GpsManager gpsManager;
ImuManager imuManager(&alertManager, &gpsManager);
MediaManager mediaManager(&displayManager);
ModeController modeController(&displayManager);
RouteManager routeManager(&gpsManager, &settingsStore);
#if defined(MOTOMAP_NAV_MAP)
NavigationMapManager navigationMapManager(&displayManager, &routeManager);
#endif
ConnectionManager connectionManager(
    &displayManager,
    &mediaManager,
    &modeController,
    &gpsManager,
    &routeManager,
    &settingsStore
#if defined(MOTOMAP_NAV_MAP)
    , &navigationMapManager
#else
    , nullptr
#endif
    , &alertManager
    , &imuManager
);

namespace {
bool s_mediaDismissedByUser = false;

// ── SOS Countdown State (Core 1 / loop()) ────────────────────────────────────
// When ImuManager sets isFallPending(), main loop starts a 30s countdown.
// User holds button 3s to cancel; after 30s alert is confirmed and sent via Zalo.
static bool s_sosActive = false;
static uint32_t s_sosTriggerMs = 0;
constexpr uint32_t kSosCountdownMs = 30000; // 30 seconds before Zalo alert fires
constexpr uint32_t kSosCancelHoldMs = 3000; // 3 seconds hold to cancel
// ─────────────────────────────────────────────────────────────────────────────

bool isNavigationActiveState(RouteState routeState) {
    return routeState == RouteState::WaitingGps ||
           routeState == RouteState::Requesting ||
           routeState == RouteState::Navigating ||
           routeState == RouteState::OffRoute ||
           routeState == RouteState::Error;
}

void confirmOtaBootValid() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (running == nullptr) return;

    esp_ota_img_states_t otaState = ESP_OTA_IMG_UNDEFINED;
    if (esp_ota_get_state_partition(running, &otaState) == ESP_OK &&
        otaState == ESP_OTA_IMG_PENDING_VERIFY) {
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            Serial.printf("[OTA] Partition '%s' verified and marked valid.\n", running->label);
        } else {
            Serial.printf("[OTA] WARNING: Failed to mark partition '%s' valid!\n", running->label);
        }
    }
}

void processPendingUiActions() {
    const RouteState routeState = routeManager.state();
    const bool navActive = isNavigationActiveState(routeState);
    UiAction action{};
    while (UiActionQueue::poll(action)) {
        if (action.type == UiActionType::ShowIdle) {
            if (navActive) {
                continue;
            }
        } else if (navActive && action.type != UiActionType::ShowStatus) {
            continue;
        }
        switch (action.type) {
            case UiActionType::ShowIdle:
                s_mediaDismissedByUser = true;
                modeController.onIdle(action.detail[0] ? String(action.detail) : String("Chua ket noi Wi-Fi"));
                break;

            case UiActionType::EnterMediaMode:
                s_mediaDismissedByUser = false;
                modeController.onMedia(action.flag);
                break;

            case UiActionType::ShowSavedImage:
                if (mediaManager.showSavedImage()) {
                    s_mediaDismissedByUser = false;
                    modeController.onMedia(false);
                }
                break;

            case UiActionType::ShowStatus:
                displayManager.showStatus(action.title, action.detail, action.color);
                break;

            case UiActionType::DrawStreamFrame:
                if (mediaManager.drawPendingStreamFrame()) {
                    s_mediaDismissedByUser = false;
                    modeController.onMedia(false);
                }
                break;
        }
    }
}
} // namespace

void onNavigationUpdate(const NavigationData& data) {
#if defined(MOTOMAP_NAV_MAP)
    if (data.state == NavigationState::Stop || data.state == NavigationState::Arrived) {
        navigationMapManager.onNavigation(data);
        const String detail = (data.state == NavigationState::Arrived)
            ? String("Arrived")
            : (connectionManager.internetConnected()
                ? connectionManager.webAddress()
                : String("Chua ket noi Wi-Fi"));
        modeController.onIdle(detail);
        return;
    }
    const RouteState rs = routeManager.state();
    const bool shouldFocusDisplay = (data.state == NavigationState::Start) ||
                                    data.gpsValid ||
                                    (rs == RouteState::Navigating) ||
                                    (rs == RouteState::OffRoute);
    modeController.onNavigation(data, false, shouldFocusDisplay);
    navigationMapManager.onNavigation(data);
#else
    modeController.onNavigation(data);
#endif
}

void setup() {
    Serial.begin(115200);
    delay(200);

    if (!SyncGuards::init()) {
        Serial.println("[SYS] ERROR: Failed to initialize SyncGuards!");
    }

    DEBUG_LOG_INIT();
    setCpuFrequencyMhz(240); // Set ESP32-S3 maximum CPU frequency to 240MHz
    Serial.println("\n==============================================");
    Serial.println("  MotoMap ESP32-S3 N16R8 (Active Object Dual-Core)");
    Serial.println("==============================================");

    if (psramInit()) {
        Serial.printf("[PSRAM] Initialized successfully! Size: %u MB, Free: %u KB\n",
                      ESP.getPsramSize() / (1024 * 1024),
                      ESP.getFreePsram() / 1024);
    } else {
        Serial.println("[PSRAM] WARNING: PSRAM not initialized or not detected!");
    }

    // Initialize Task Watchdog Timer (10s timeout, panic on hang) before spawning Core 0 tasks
    esp_task_wdt_init(10, true);

    buttonManager.begin();
    displayManager.begin();
    settingsStore.begin();
    alertManager.begin();
    imuManager.begin();
    {
        AlertConfig initialAlertCfg;
        settingsStore.loadAlertConfig(initialAlertCfg);
        imuManager.setFallDetectionEnabled(initialAlertCfg.enabled);
    }
    gpsManager.begin();
    mediaManager.begin();
#if defined(MOTOMAP_NAV_MAP)
    navigationMapManager.begin();
#endif
    modeController.begin();
    routeManager.begin(onNavigationUpdate);

    connectionManager.begin();

    if (!isNavigationActiveState(routeManager.state()) && mediaManager.hasSavedImage()) {
        mediaManager.showSavedImage();
        modeController.onMedia(false);
    }

    confirmOtaBootValid();
    esp_task_wdt_add(nullptr); // Subscribe Core 1 loopTask after initial asset load
}

void loop() {
    esp_task_wdt_reset();
    processPendingUiActions();

    buttonManager.loop();
    gpsManager.loop();

    if (OtaGuard::isActive()) {
        delay(10);
        return;
    }

    const bool internetOk = connectionManager.internetConnected();
    routeManager.loop(internetOk);
#if defined(MOTOMAP_NAV_MAP)
    navigationMapManager.loop(internetOk);
#endif

    const RouteState routeState = routeManager.state();
    const bool navigationActive = isNavigationActiveState(routeState);

    // ── SOS Countdown: triggered when ImuManager confirms a fall ─────────────
    // Fall is detected on Core 0 (ImuTask). isFallPending() is an atomic flag.
    // The 30s countdown runs here on Core 1 to keep the UI responsive.
    static int s_lastSosSeconds = -1;
    if (imuManager.isFallPending() && !s_sosActive) {
        s_sosActive = true;
        s_sosTriggerMs = millis();
        s_lastSosSeconds = -1;
        Serial.println("[SOS] Fall pending — starting 30s countdown.");
    }

    if (s_sosActive) {
        auto restoreNormalDisplay = [&]() {
            s_lastSosSeconds = -1;
            if (navigationActive) {
                const NavigationData navData = routeManager.currentNavigation();
                modeController.onNavigation(navData, false, true);
#if defined(MOTOMAP_NAV_MAP)
                navigationMapManager.onNavigation(navData);
#endif
            } else if (internetOk) {
                modeController.onIdle(connectionManager.webAddress());
            } else {
                modeController.onIdle("Chua ket noi Wi-Fi");
            }
        };

        // Check if alert was cleared remotely via Web UI (/api/imu/clear-alert)
        if (!imuManager.isFallPending()) {
            Serial.println("[SOS] Fall alert cleared remotely — cancelling countdown.");
            s_sosActive = false;
            restoreNormalDisplay();
            delay(2);
            return;
        }

        const uint32_t elapsed = millis() - s_sosTriggerMs;
        const int secondsLeft = max<int>(0, static_cast<int>((kSosCountdownMs - elapsed) / 1000));

        // Redraw SOS screen only when the countdown second changes (prevents SPI flicker)
        if (secondsLeft != s_lastSosSeconds) {
            s_lastSosSeconds = secondsLeft;
            displayManager.showSosCountdown(secondsLeft);
        }

        // Check if user holds button for 3s to cancel
        if (buttonManager.isHeldFor(kSosCancelHoldMs)) {
            Serial.println("[SOS] User held button — CANCELLED!");
            imuManager.clearFallAlert();
            s_sosActive = false;
            displayManager.showSosCountdown(0, true); // Show green "DA HUY" message
            delay(2000);                               // Keep green screen for 2s
            restoreNormalDisplay();
        } else if (elapsed >= kSosCountdownMs) {
            // Countdown expired — confirm alert (saves blackbox + sends Zalo)
            Serial.println("[SOS] Countdown expired — confirming fall alert!");
            imuManager.confirmFallAlert();
            s_sosActive = false;
            displayManager.showStatus("SOS DA GUI", "Da gui canh bao qua Zalo", TFT_RED);
            delay(2000);
            restoreNormalDisplay();
        }

        delay(2);
        return; // Skip all normal processing during SOS countdown
    }
    // ─────────────────────────────────────────────────────────────────────────

    if (buttonManager.wasPressed()) {
        Serial.printf("[BUTTON] Clicked! Mode: %s, hasTestImage: %s, hasSavedImage: %s\n",
                      modeName(modeController.mode()),
                      mediaManager.hasTestImage() ? "YES" : "NO",
                      mediaManager.hasSavedImage() ? "YES" : "NO");
        if (!navigationActive) {
            if (mediaManager.hasTestImage() || modeController.mode() == DeviceMode::Media) {
                mediaManager.setTestImageActive(false);
                s_mediaDismissedByUser = true;
                if (internetOk) {
                    modeController.onIdle(connectionManager.webAddress());
                } else {
                    modeController.onIdle("Chua ket noi Wi-Fi");
                }
            } else if (mediaManager.hasSavedImage()) {
                s_mediaDismissedByUser = false;
                mediaManager.showSavedImage();
                modeController.onMedia(false);
            } else if (mediaManager.hasAnimation()) {
                s_mediaDismissedByUser = false;
                modeController.onMedia(false);
            } else {
                modeController.onMedia(true);
            }
        }
#if defined(MOTOMAP_NAV_MAP)
        else {
            // During navigation: single press cycles zoom Near/Medium/Far
            navigationMapManager.cycleZoom();
        }
#endif
    }

    if (!navigationActive && !s_mediaDismissedByUser && mediaManager.hasAnimation() && !mediaManager.hasTestImage()) {
        if (modeController.mode() != DeviceMode::Media) {
            modeController.onMedia(false);
        }
    }
    mediaManager.loop(navigationActive);
    delay(2);
}
