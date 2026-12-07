#include <Arduino.h>
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>

#include "AlertManager.h"
#include "ButtonManager.h"
#include "CloudOtaManager.h"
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
CloudOtaManager cloudOtaManager(&settingsStore, &routeManager, &imuManager, &gpsManager);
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

// ── SOS Countdown & Display Arbitration State (Core 1 / loop()) ──────────────
// Core 1 is the single owner of the SPI2 LCD. SOS takes strict priority over
// navigation, media, and non-OTA UI actions so the map never overwrites SOS.
enum class SosUiState : uint8_t {
    Inactive = 0,
    Countdown,
    CancelledBanner,
    AlertSent,
};

static SosUiState s_sosState = SosUiState::Inactive;
static uint32_t s_sosTriggerMs = 0;
static uint32_t s_sosBannerUntilMs = 0;
static int s_lastSosSeconds = -1;
static String s_lastSosStatusText;
static bool s_sosExitHoldArmed = true;
constexpr uint32_t kSosCountdownMs = 30000;      // 30 seconds before Zalo alert fires
constexpr uint32_t kSosCancelHoldMs = 3000;      // 3 seconds hold to cancel countdown
constexpr uint32_t kSosExitHoldMs = 5000;        // 5 seconds hold to exit locked SOS screen
constexpr uint32_t kSosCancelledBannerMs = 2000; // Non-blocking green confirmation duration

bool isSosUiOwningDisplay() {
    return s_sosState != SosUiState::Inactive;
}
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
        if (!OtaGuard::isActive() && isSosUiOwningDisplay()) {
            continue;
        }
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
    if (isSosUiOwningDisplay()) {
        if (data.state == NavigationState::Stop || data.state == NavigationState::Arrived) {
            navigationMapManager.onNavigation(data);
        }
        return;
    }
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
                                    data.usingAssistedOrigin ||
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
    cloudOtaManager.begin();
    connectionManager.setCloudOtaManager(&cloudOtaManager);
    connectionManager.begin();

    if (!isNavigationActiveState(routeManager.state()) && mediaManager.hasSavedImage()) {
        if (mediaManager.showSavedImage()) {
            modeController.onMedia(false);
        } else {
            Serial.println("[MEDIA] Saved image decode failed — falling back to Idle.");
            modeController.onIdle(connectionManager.internetConnected()
                ? connectionManager.webAddress()
                : String("Chua ket noi Wi-Fi"));
        }
    }

    confirmOtaBootValid();
    esp_task_wdt_add(nullptr); // Subscribe Core 1 loopTask after initial asset load
}

void loop() {
    esp_task_wdt_reset();
    buttonManager.loop();
    gpsManager.loop();

    if (OtaGuard::isActive()) {
        processPendingUiActions();
        delay(10);
        return;
    }

    auto restoreNormalDisplay = [&](bool internetOk) {
        s_lastSosSeconds = -1;
        if (isNavigationActiveState(routeManager.state())) {
            const NavigationData navData = routeManager.currentNavigation();
            modeController.onNavigation(navData, false, true);
#if defined(MOTOMAP_NAV_MAP)
            navigationMapManager.onNavigation(navData);
            navigationMapManager.forceRedraw();
#endif
        } else if (internetOk) {
            modeController.onIdle(connectionManager.webAddress());
        } else {
            modeController.onIdle("Chua ket noi Wi-Fi");
        }
    };

    // ── Display Arbitration Priority: OTA > SOS > Navigation > Idle/Media ──
    if (s_sosState == SosUiState::Inactive && imuManager.isFallPending()) {
        s_sosState = SosUiState::Countdown;
        s_sosTriggerMs = millis();
        s_lastSosSeconds = -1;
        Serial.println("[SOS] Fall pending — locking LCD for 30s countdown.");
    }

    if (s_sosState != SosUiState::Inactive) {
        processPendingUiActions(); // Drain non-OTA actions without drawing

        switch (s_sosState) {
            case SosUiState::Countdown: {
                if (!imuManager.isFallPending()) {
                    Serial.println("[SOS] Fall alert cleared (vehicle righted or remote clear) — returning to normal display.");
                    s_sosState = SosUiState::Inactive;
                    restoreNormalDisplay(connectionManager.internetConnected());
                    break;
                }

                const uint32_t elapsed = millis() - s_sosTriggerMs;
                const int secondsLeft = (elapsed >= kSosCountdownMs)
                    ? 0
                    : static_cast<int>((kSosCountdownMs - elapsed + 999U) / 1000U);

                if (secondsLeft != s_lastSosSeconds) {
                    s_lastSosSeconds = secondsLeft;
                    displayManager.showSosCountdown(secondsLeft);
                }

                if (buttonManager.isHeldFor(kSosCancelHoldMs)) {
                    Serial.println("[SOS] User held button — CANCELLED!");
                    imuManager.clearFallAlert();
                    displayManager.showSosCountdown(0, true);
                    s_sosState = SosUiState::CancelledBanner;
                    s_sosBannerUntilMs = millis() + kSosCancelledBannerMs;
                } else if (elapsed >= kSosCountdownMs) {
                    Serial.println("[SOS] Countdown expired — confirming fall alert and stopping navigation!");
                    imuManager.confirmFallAlert();
                    routeManager.stop();
                    s_sosState = SosUiState::AlertSent;
                    s_sosExitHoldArmed = !buttonManager.isDown();
                    s_lastSosStatusText = alertManager.lastStatus();
                    displayManager.showSosSent(s_lastSosStatusText);
                }
                break;
            }

            case SosUiState::CancelledBanner: {
                if (static_cast<int32_t>(millis() - s_sosBannerUntilMs) >= 0) {
                    s_sosState = SosUiState::Inactive;
                    restoreNormalDisplay(connectionManager.internetConnected());
                }
                break;
            }

            case SosUiState::AlertSent: {
                if (!imuManager.isFallAlertConfirmed()) {
                    Serial.println("[SOS] Alert cleared remotely — leaving SOS screen.");
                    s_sosState = SosUiState::Inactive;
                    restoreNormalDisplay(connectionManager.internetConnected());
                    break;
                }

                if (!buttonManager.isDown()) {
                    s_sosExitHoldArmed = true;
                }
                if (s_sosExitHoldArmed && buttonManager.isHeldFor(kSosExitHoldMs)) {
                    Serial.println("[SOS] User held button 5s — exiting SOS sent screen.");
                    imuManager.clearFallAlert();
                    s_sosState = SosUiState::Inactive;
                    restoreNormalDisplay(connectionManager.internetConnected());
                    break;
                }

                const String currentStatus = alertManager.lastStatus();
                if (currentStatus != s_lastSosStatusText) {
                    s_lastSosStatusText = currentStatus;
                    displayManager.showSosSent(s_lastSosStatusText);
                }
                break;
            }

            case SosUiState::Inactive:
            default:
                break;
        }

        delay(2);
        return; // Block route/map/media rendering while SOS owns the display
    }
    // ─────────────────────────────────────────────────────────────────────────

    processPendingUiActions();

    const bool internetOk = connectionManager.internetConnected();
    routeManager.loop(internetOk);
#if defined(MOTOMAP_NAV_MAP)
    navigationMapManager.loop(internetOk);
#endif

    const RouteState routeState = routeManager.state();
    const bool navigationActive = isNavigationActiveState(routeState);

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
