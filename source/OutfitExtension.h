#ifndef OUTFIT_EXTENSION_H
#define OUTFIT_EXTENSION_H

#include <stdint.h>

enum { MIKU_OUTFIT_ABI = 1, MIKU_OUTFIT_ENTER = 1, MIKU_OUTFIT_FRAME, MIKU_OUTFIT_LEAVE };
enum { MIKU_GESTURE_NONE, MIKU_GESTURE_PINCH, MIKU_GESTURE_POKE, MIKU_GESTURE_PET,
    MIKU_GESTURE_GRIP, MIKU_GESTURE_KISS, MIKU_GESTURE_TORSO_HOLD };

typedef struct {
    uint32_t size, abi, event;
    int32_t character, costume;
    uint32_t head_object, outer_object;
    uint32_t gesture, contact, torso_ready;
} MikuOutfitEvent;

typedef void (*MikuOutfitCallback)(const MikuOutfitEvent *event);
typedef MikuOutfitCallback (*MikuSetOutfitCallback)(MikuOutfitCallback callback);

#endif
