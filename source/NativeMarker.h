#ifndef NATIVE_MARKER_H
#define NATIVE_MARKER_H

#include <stdbool.h>
#include "NativeTouch.h"

enum { TOUCH_HEART_COUNT = 4 };

typedef struct {
    float x, y, age, drift;
    bool active;
} TouchHeart;

typedef struct {
    float x, y, score_opacity;
    void *detail;
    float detail_aspect;
    TouchGesture gesture;
    const wchar_t *const *pose_label;
    bool marker, help, torso_help, skirt_help;
    unsigned affinity;
    bool affinity_lost, pv;
    TouchHeart hearts[TOUCH_HEART_COUNT];
} TouchOverlay;

bool native_marker_draw(void *swap_chain, const TouchOverlay *overlay);

#endif
