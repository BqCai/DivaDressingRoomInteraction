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
    GESTURE_SKIRT,
    GESTURE_NOSE_TAP,
    GESTURE_NOSE_PINCH
} TouchGesture;

typedef struct {
    TouchVec neck_base, neck_top, shift, torso_pivot, torso_angles;
    float pitch, yaw, roll;
    /* Local change: character axes (horizontal). Zero = dressing-room defaults (+z forward, +x left). */
    TouchVec forward, left;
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
    /* Local change: generic physics-chain drag (hair, ribbons, skirt panels). Render-time only.
       For each listed chain the joint `grab` is moved by `offset` (world, metres) * chain_blend; the
       joints between the chain root and the grab joint are solved with FABRIK (root fixed, lengths
       kept), joints past the grab joint trail along their original direction. */
    int chain_count;
    struct { int chain, grab; TouchVec offset; } chains[12];
    float chain_blend;
    bool all_items;
    /* Local change: camera right vector (zero = +x, the dressing-room camera). */
    TouchVec camera_right;
    /* Local change: poke anywhere. pick: find the surface under the ray this frame.
       poke_*: dent the given mesh vertex region (bind space) with poke_pressure 0..1. */
    bool pick;
    TouchVec pick_origin, pick_dir;
    float pick_radius;   /* > 0: nearest vertex within this distance of pick_origin (VR fingertip) */
    const void *pick_object;   /* optional filter: only this object / mesh */
    int pick_mesh;
    TouchVec pick_ref;         /* re-track: current surface normal (world); vertices facing away are ignored */
    const void *poke_object;
    int poke_mesh;
    TouchVec poke_point, poke_normal;   /* bind space */
    float poke_pressure;
    TouchVec poke_anchor;      /* bind space: where the skin was gripped (lags the finger when dragged) */
    TouchVec poke_push;        /* world: direction the finger pushes (finger axis / view ray), unit */
    bool poke_has_anchor;
    bool body_poke;            /* the mouse hand pokes the body (finger aimed into the skin) */
    /* Local change: hand grab. arm_side 0 = character left, 1 = right, -1 = none.
       The wrist is moved toward arm_target (world) by arm_blend with a two-bone IK. */
    int arm_side;          /* limb 0..3 */
    TouchVec arm_target;
    float arm_blend;
    int arm_mode;          /* 0: two-bone IK, end joint -> arm_target; 1: aim the upper bone so arm_point -> arm_target */
    TouchVec arm_point;
    /* Local change: VR controller hands (world). axis = hand x / y / z (OpenXR grip pose). */
    bool vr_hand[2];
    TouchVec vr_pos[2], vr_axis[2][3];
    float vr_squeeze[2], vr_trigger[2];
    /* VR grab: the drawn hand sticks to the grabbed bone (HIGGS style) instead of the controller */
    const void *vr_att_object[2];   /* object holding the grabbed bone (NULL = not attached) */
    int vr_att_bone[2];             /* skin bone index */
    TouchVec vr_att_point[2], vr_att_normal[2];   /* world surface point / normal at the grab */
    unsigned vr_att_id[2];          /* changes with every new grab */
    /* torso grab: body_point (world, where it was taken) is pulled toward body_target */
    bool body_grab;
    TouchVec body_point, body_target;
    float body_blend;
} NativeTouchFrame;

typedef struct { int chain, index; TouchVec position; } NativeChainJoint;
/* Joints recorded from the actor's skinned draws since the previous call (un-dragged positions). */
typedef struct {
    const void *object;
    int mesh, vertex;
    TouchVec bind_point, bind_normal, world_point, world_normal;
    float depth;
    /* dominant bone of the hit vertex: class bits (see NativeTouch.c), physics chain id / index or -1 */
    int bone, chain, chain_index;
    unsigned bone_class;
} NativeTouchPick;
enum { TOUCH_CLS_HEAD=1, TOUCH_CLS_NECK=2, TOUCH_CLS_UPPER_L=8, TOUCH_CLS_FORE_L=16, TOUCH_CLS_UPPER_R=32,
       TOUCH_CLS_FORE_R=64, TOUCH_CLS_THIGH_L=128, TOUCH_CLS_SHIN_L=256, TOUCH_CLS_THIGH_R=512, TOUCH_CLS_SHIN_R=1024 };
/* Result of the last pick request (false if nothing was hit). */
bool native_touch_pick_result(NativeTouchPick *out);
/* World position/normal of the poked vertex in the last frame. */
bool native_touch_poke_world(TouchVec *point, TouchVec *normal);
/* VR index fingertip (world) from the last drawn hand. */
bool native_touch_vr_tip(int side, TouchVec *tip);
/* Shoulder / elbow / wrist world positions of the target actor (side 0 = left, 1 = right). */
bool native_touch_arm_points(int side, TouchVec *shoulder, TouchVec *elbow, TouchVec *wrist);
int native_touch_chain_snapshot(const NativeChainJoint **joints);
const char *native_touch_chain_name(int chain);

enum { SKIRT_HEM_POINTS=7, SKIRT_NEGATIVE_GRIP=1, SKIRT_POSITIVE_GRIP=5 };
bool native_touch_has_stock_skirt(const void *actor);
bool native_touch_skirt_hem(const void *actor, TouchVec original[SKIRT_HEM_POINTS],
                            TouchVec current[SKIRT_HEM_POINTS]);
bool native_touch_skirt_detail(const void *actor, TouchVec *point);

TouchVec native_touch_head_point(const TouchHeadMotion *motion, TouchVec point);
TouchVec native_touch_head_direction(const TouchHeadMotion *motion, TouchVec direction);
bool native_touch_uses_gentle_motion(const void *actor);
bool native_touch_open_settings(const void *actor, bool rig);
bool native_touch_head_joints(const void *actor, TouchHeadMotion *motion);
bool native_touch_torso_surfaces(const void *actor, TouchSurface surface[2], float *min_facing);
bool native_touch_init(uint8_t *game, const wchar_t *rig_path);
void native_touch_device(void *device, void *context);
void native_touch_swapchain(void *chain);
void native_touch_frame(const NativeTouchFrame *frame);
bool native_touch_hand_drawn(void);

float native_touch_track_smooth(void);
float native_touch_poke_depth(void);
void native_touch_limb_diag(void);
float native_touch_poke_soft(void);
float native_touch_shear_max(void);

#endif
