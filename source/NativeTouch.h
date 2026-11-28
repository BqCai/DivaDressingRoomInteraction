#ifndef NATIVE_TOUCH_H
#define NATIVE_TOUCH_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct { float x, y, z; } TouchVec;

typedef struct {
    TouchVec center, right, up, normal;
    float width, height;
} TouchSurface;

typedef enum {
    GESTURE_NONE,
    GESTURE_PINCH,
    GESTURE_POKE,
    GESTURE_PET,
    GESTURE_GRIP,
    GESTURE_KISS,
    GESTURE_TORSO_HOLD,
    GESTURE_SKIRT
} TouchGesture;

typedef struct {
    TouchVec pivot, shift, torso_pivot, torso_angles;
    float pitch, yaw, roll;
} TouchHeadMotion;

typedef struct {
    const void *actor;
    TouchVec hand_contact, surface_normal, hand_along, camera_back, torso_delta;
    TouchHeadMotion head;
    float drag_x, drag_y, pressure, contact_x, contact_y;
    float smile, purse, squint, wink, brow, grip, comfort, blush;
    int cheek; /* 0 for screen left, 1 for screen right. */
    TouchGesture gesture;
    bool hand, right_side, torso_right, contact;
    float skirt_time, skirt_release;
    TouchVec skirt_drag[2];
    float shyness;
} NativeTouchFrame;

enum { SKIRT_HEM_POINTS=7, SKIRT_NEGATIVE_GRIP=1, SKIRT_POSITIVE_GRIP=5 };
bool native_touch_has_stock_skirt(const void *actor);
bool native_touch_skirt_hem(const void *actor, TouchVec original[SKIRT_HEM_POINTS],
                            TouchVec current[SKIRT_HEM_POINTS]);
bool native_touch_skirt_detail(const void *actor, TouchVec *point);

TouchVec native_touch_head_point(const TouchHeadMotion *motion, TouchVec point);
TouchVec native_touch_head_direction(const TouchHeadMotion *motion, TouchVec direction);
bool native_touch_uses_gentle_motion(const void *actor);
bool native_touch_open_settings(const void *actor, bool rig);
TouchVec native_touch_torso_pivot(const void *actor, TouchVec fallback);
bool native_touch_torso_surfaces(const void *actor, TouchSurface surface[2], float *min_facing);
bool native_touch_init(uint8_t *game, const wchar_t *rig_path);
void native_touch_device(void *device, void *context);
void native_touch_frame(const NativeTouchFrame *frame);
bool native_touch_hand_drawn(void);

#endif
