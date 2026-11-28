#ifndef NATIVE_DETAIL_H
#define NATIVE_DETAIL_H

#include <stdbool.h>
#include <stdint.h>
#include "NativeTouch.h"

void native_detail_init(uint8_t *image);
void native_detail_device(void *device);
void native_detail_focus(const TouchVec *point);
void *native_detail_view(float *aspect);

#endif
