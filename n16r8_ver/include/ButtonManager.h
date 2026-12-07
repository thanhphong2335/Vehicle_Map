#pragma once

#include <Arduino.h>
#include "PinConfig.h"

class ButtonManager {
public:
    explicit ButtonManager(uint8_t pin = PinConfig::kButtonPin, uint32_t debounceMs = 25, int activeState = LOW);

    void begin();
    void loop();

    // Returns true once per press event (rising edge, latched)
    bool wasPressed();

    // Returns true while button has been held continuously for >= durationMs
    // Non-latching: stays true every loop() call while held that long
    bool isHeldFor(uint32_t durationMs) const;

    // Returns true if button is currently pressed (stable state)
    bool isDown() const;

private:
    uint8_t _pin;
    uint32_t _debounceMs;
    int _activeState = LOW;
    int _lastReading = HIGH;
    int _stableState = HIGH;
    uint32_t _lastDebounceTime = 0;
    bool _pressedEvent = false;

    // Long-press tracking
    bool _isDown = false;
    uint32_t _pressStartMs = 0;
};
