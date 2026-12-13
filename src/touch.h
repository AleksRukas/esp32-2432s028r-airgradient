#pragma once
#include <Arduino.h>

enum TouchEvent {
    TOUCH_NONE,
    TOUCH_TAP_NEXT,
    TOUCH_TAP_PREV,
    TOUCH_HOLD,
    TOUCH_BRIGHTNESS
};

void touchInit();

// Returns an event once per gesture; mapped screen coords (0..319, 0..239)
// are optionally written to lastX/lastY.
TouchEvent touchPoll(uint16_t* lastX = nullptr, uint16_t* lastY = nullptr);
