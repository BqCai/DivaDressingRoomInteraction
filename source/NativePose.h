#ifndef NATIVE_POSE_H
#define NATIVE_POSE_H

#include <stdbool.h>
#include <stdint.h>
#include <wchar.h>

void native_pose_init(uint8_t *game, const wchar_t *path, const wchar_t *arcade_index);
void native_pose_start(void *actor);
void native_pose_stop(const void *actor);
bool native_pose_step(const void *actor, int direction);
bool native_pose_save(const void *actor);
const wchar_t *const *native_pose_label(void);

#endif
