#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <shellapi.h>
#include <math.h>
#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "MinHook.h"
#include "NativeTouch.h"
void mis_diag(const char *fmt, ...);
static volatile long submit_calls, ctrl_calls;
static uint8_t *our_submit_relay;
#include "OutfitExtension.h"

#ifdef STAGE_PROBE
static FILE *log_file;
#define TRACE(...) do { if (log_file) { fprintf(log_file, __VA_ARGS__); fflush(log_file); } } while (0)
#else
#define TRACE(...) ((void)0)
#endif

/* Engine entry points and layouts for Steam build 11004484. */
enum {
    SUBMIT_OBJECT = 0x45c580, LOOK_UP_OBJECT = 0x469d60, GET_OBJECT = 0x469ca0,
    GET_INDEX_BUFFERS = 0x469cc0, GET_VERTEX_BUFFERS = 0x469ce0, GET_TEXTURES = 0x469d00,
    REQUEST_OBJECT_SET = 0x466e40, WAIT_FOR_OBJECT_SET = 0x467110, FREE_OBJECT_SET = 0x468970,
    STOCK_HAND_SET = 0x3b9, STOCK_HAND_OBJECT = 0x3b90132,
    CREATE_VERTEX_BUFFER = 0x2bd0b0, RELEASE_VERTEX_BUFFER = 0x2bd290,
    DISPLAY_MANAGER = 0x1148650, TEXTURE_PATTERN_COUNT = 0x3c0, EQUIPMENT_CTRL = 0x4e0ce0,
    ACTOR_EQUIPMENT = 0x30, EQUIPMENT_ITEMS = 0x10, ITEM_SIZE = 0x208,
    SET_BLUSH = 0x50a7a0, ACTOR_BLUSH = 0x9dc, ACTOR_PROFILE = 0x8010, BLUSH_VARIANT = 2,
    EQUIPMENT_DRAW = 0x590810, BLUSH_ITEM = 8, ITEM_ALPHA = 0x98,
    ITEM_OBJECT = 0x10, ITEM_SKIN = 0x1f8,
    EQUIPMENT_BONE_COUNT = 0xc1, BONE_NODE_SIZE = 0x50, TORSO_ROOT = 7,
    NECK_BASE = 10, NECK_TOP = 11, HEAD_ROOT = 12,
    ACTOR_CHARACTER = 0x10, ACTOR_COSTUME = 0x14,
    CHARACTER_MIKU = 0, CHARACTER_RIN = 1, CHARACTER_LEN = 2,
    CHARACTER_LUKA = 3, CHARACTER_NERU = 4, CHARACTER_HAKU = 5,
    CHARACTER_KAITO = 6, CHARACTER_MEIKO = 7, CHARACTER_SAKINE = 8, CHARACTER_TETO = 9,
    HEAD_SLOT = 1, OUTER_SLOT = 16, HAND_SLOT = 23,
    MESH_SIZE = 0x130, MESH_NAME = 0xf0, SUBMESH_SIZE = 0x78, MAX_MESHES = 72, MAX_BONES = 512
};

typedef float Matrix[4][4];

typedef struct {
    void *buffers[3];
    int32_t size;
    uint32_t offset;
    void *cpu;
    uint32_t count, index;
} VertexBuffer;

typedef struct {
    const void *set;
    int32_t index;
    int32_t padding;
} ObjectCache;

typedef struct {
    const void *equipment, *items, *head_skin, *outer_skin;
    int character, costume;
    uint32_t head, outer;
} OutfitIdentity;

typedef struct {
    TouchVec point, normal;
    int bone[4];
    float weight[4], score;
} ClothVertex;

enum { SHOULDER, UPPER_B, UPPER_C, UPPER_SLEEVE, ELBOW, ELBOW_FOLD, LOWER_A, LOWER_B, WRIST, CUFF, CUFF_TIP, ARM_JOINTS };
enum { PALM_JOINT, PALM_BASE, PALM_FOREARM, HAND_JOINTS };
enum { INDEX, MIDDLE, RING, PINKY, THUMB, DIGIT_COUNT };
enum { SKIRT_PANELS=19 };

typedef void (*SubmitObject)(void *object, const Matrix *transform, const VertexBuffer *vertices,
    const void *indices, const void *textures, const void *color, const Matrix *bones,
    const void *morph, const VertexBuffer *morph_vertices, float morph_weight, int instance_count,
    const Matrix *instances, uint64_t option_a, uint64_t option_b, void *callback,
    const void *callback_data, bool skinned);
typedef void (*EquipmentCtrl)(void *equipment);

static SubmitObject submit_object;
static EquipmentCtrl equipment_ctrl;
static EquipmentCtrl equipment_draw;
static uint8_t *image;
static ID3D11Device *device;
static ID3D11DeviceContext *context;
static bool device_owned;
static NativeTouchFrame request;
enum { PART_FINGER, PART_HAND, PART_FOOT, PART_BREAST, PART_BELLY, PART_CHEST, PART_THIGH, PART_KNEE,
       PART_SHIN, PART_UPPER_ARM, PART_FOREARM, PART_NECK, PART_FACE_SOFT, PART_FACE_HARD, PART_SKULL,
       PART_OTHER, PART_COUNT };
static const wchar_t *const part_key[PART_COUNT]={L"finger",L"hand",L"foot",L"breast",L"belly",L"chest",
    L"thigh",L"knee",L"shin",L"upper_arm",L"forearm",L"neck",L"cheek_mouth",L"eye_nose",L"skull",L"other"};
static const float part_soft0[PART_COUNT]={.06f,.15f,.15f,1.4f,.9f,.6f,1.f,.3f,.45f,.7f,.45f,.35f,.9f,.2f,.2f,.6f};
static const float part_rad0[PART_COUNT]={8,12,14,35,30,28,30,16,20,22,18,18,20,12,15,22};   /* mm */
static struct {
    float soft[PART_COUNT], rad[PART_COUNT];   /* rad in metres */
    float depth;          /* full dent depth, m */
    float track_sigma;    /* poke re-track averaging, m */
    float track_smooth;   /* dent centre easing rate, 1/s */
    float tip_radius;     /* fingertip radius, m */
    float bulge;          /* raised rim, fraction of the depth */
    float refine_edge;    /* runtime subdivision target edge, m (0 = off) */
    float refine_round;   /* Phong rounding of the split triangles, 0..1 */
    int refine_debug;
    float shear_max;      /* skin dragged with the finger before it slips, m */
    float push_shear;     /* oblique push: tangential share turned into shear */
    float shear_bulge;    /* skin piling up ahead / stretching behind */
    float finger_angle;   /* mouse poke: finger angle into the skin, rad */
    float finger_radius;  /* drawn finger thickness (capsule radius), m */
    float fat_spread;     /* membrane decay length = fat_spread * part radius */
    unsigned version;
} poke_cfg;
static wchar_t poke_cfg_path[MAX_PATH];
static FILETIME poke_cfg_time;

static bool hand_drawn, vr_hands_drawn;
static const void *head_object,*head_skin;
static struct {
    const void *skin;
    struct { TouchVec target; bool eyelid; } blink[MAX_BONES];
    float lower_lid_y[2];
    float mouth_center, mouth_width, lip_height;
} face_rig;
static wchar_t rig_path[MAX_PATH];
static _Atomic(MikuOutfitCallback) outfit_callback;
static struct {
    const void *actor,*object,*skin;
    int count, basis, cloth_bone[2];
    ClothVertex anchor[2];
    TouchSurface surface[2];
    bool ready;
    OutfitIdentity identity;
    float min_facing, cloth_gain;
    float chest_low, chest_high, chest_target;
} outfit;
static struct {
    MikuOutfitCallback callback;
    const void *actor;
    MikuOutfitEvent previous;
} extension;
static struct { const void *actor, *profile, *equipment; int saved, applied; } blush;
static unsigned pose_buffer;
static Matrix hand_pose[2][MAX_BONES], face_pose[2][MAX_BONES], outfit_pose[2][MAX_BONES];
static Matrix vr_hand_pose[2][2][MAX_BONES];
static TouchVec vr_tip[2];
static unsigned vr_tip_frame[2];
static unsigned touch_frame_no;
static Matrix skirt_pose[2][MAX_BONES], skirt_hands[2][MAX_BONES];
static struct {
    const void *hand, *skin;
    int count;
    ClothVertex hem[SKIRT_HEM_POINTS];
    TouchVec original[SKIRT_HEM_POINTS], current[SKIRT_HEM_POINTS];
    bool calibrated, visible;
    struct {
        int arm[ARM_JOINTS], hand[HAND_JOINTS], fingers[DIGIT_COUNT][3];
        Matrix palm;
        TouchVec pinch, forward, across;
    } side[2];
    struct {
        int root, tip;
        TouchVec radial;
        float pull;
    } panel[SKIRT_PANELS];
    Matrix fingers[36], open_fingers[36];
    float grip, hand_pose_weight;
    bool hands_ready, releasing;
    TouchVec release_points[2];
    ClothVertex detail_anchor;
    TouchVec detail_point;
    bool detail_ready;
} skirt;
/* The game retains pointers into these vertex descriptors until its draw queue is consumed. */
static VertexBuffer face_vertices[2][MAX_MESHES];

static struct {
    bool requested;
    void *object;
    const void *skin, *indices, *textures;
    const VertexBuffer *vertices;
    TouchVec nail_normal[2];
} stock_hand;

typedef struct {
    const void *object;
    const void *original_wrapper;
    ID3D11Buffer *source;
    void *replacement;
    uint8_t *original;
    uint8_t *deformed;
    const TouchVec *positions;
    UINT offset, bytes, stride, count, mesh;
    bool received, ready, changed;
} MeshPatch;

static MeshPatch face;
static MeshPatch poke_patch;
static const void *poke_ib_wrapper;
static uint8_t *poke_dirty_buffer;
static bool upload_patch(MeshPatch *patch);
static bool initialize_mesh_patch(MeshPatch *patch);
static void release_mesh_patch(MeshPatch *patch);
static const VertexBuffer *patched_vertices(const MeshPatch *patch, const VertexBuffer *source,
                                             VertexBuffer *substitute, const void *object, int n);
static VertexBuffer poke_vertices[2][MAX_MESHES];

#define FIELD(type, object, offset) (*(type const *)((const uint8_t *)(object) + (offset)))
#define NATIVE(type, offset) ((type)(image + (offset)))
#define DROP(pointer) do { if (pointer) { (pointer)->lpVtbl->Release(pointer); (pointer) = NULL; } } while (0)

static const Matrix identity = {{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}};
static TouchVec add(TouchVec a, TouchVec b) { return (TouchVec){a.x+b.x,a.y+b.y,a.z+b.z}; }
static TouchVec sub(TouchVec a, TouchVec b) { return (TouchVec){a.x-b.x,a.y-b.y,a.z-b.z}; }
static TouchVec scale(TouchVec v, float k) { return (TouchVec){v.x*k,v.y*k,v.z*k}; }
static float dot(TouchVec a, TouchVec b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
static TouchVec cross(TouchVec a, TouchVec b) {
    return (TouchVec){a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
static TouchVec unit(TouchVec v) {
    float length = sqrtf(dot(v,v));
    return length > .0001f ? scale(v, 1.f/length) : (TouchVec){0,0,0};
}

static void clear_blush(void) {
    if (blush.actor && FIELD(const void *,blush.actor,ACTOR_PROFILE)==blush.profile &&
        FIELD(const void *,blush.actor,ACTOR_EQUIPMENT)==blush.equipment &&
        FIELD(int,blush.actor,ACTOR_BLUSH)==blush.applied)
        *(int *)((uint8_t *)blush.actor+ACTOR_BLUSH)=blush.saved;
    memset(&blush,0,sizeof(blush));
}

static void update_blush(void) {
    const void *actor=request.actor;
    const void *profile=actor?FIELD(const void *,actor,ACTOR_PROFILE):NULL;
    const void *equipment=actor?FIELD(const void *,actor,ACTOR_EQUIPMENT):NULL;
    if (!profile || !equipment || request.blush<.016f) {
        clear_blush();
        return;
    }
    if (actor!=blush.actor || profile!=blush.profile || equipment!=blush.equipment) {
        clear_blush();
        blush.actor=actor;
        blush.profile=profile;
        blush.equipment=equipment;
        blush.saved=FIELD(int,actor,ACTOR_BLUSH);
        typedef void (*SetBlush)(const void *,int);
        NATIVE(SetBlush,SET_BLUSH)(actor,BLUSH_VARIANT);
        blush.applied=FIELD(int,actor,ACTOR_BLUSH);
        TRACE("Native EDIT_BLUSH %d -> %d\n",blush.saved,blush.applied);
    }
}

/* Which character's item is being drawn: several characters can wear the same object, so object
   identity alone does not tell the target character apart (grabbing one head moved every head). */
static int equip_depth;
static bool equip_mine, equip_hook_ok;
static unsigned equip_stats[3];   /* submits: inside the target's item, inside another item, outside */

#define MAX_ITEM_SLOTS_ 31
static const uint8_t *outfit_items(const void *actor);
static void draw_equipment_inner(void *item);
static void draw_equipment(void *item) {
    const uint8_t *mine=outfit_items(request.actor);
    bool saved=equip_mine;
    equip_mine=mine && (const uint8_t *)item>=mine && (const uint8_t *)item<mine+MAX_ITEM_SLOTS_*ITEM_SIZE;
    equip_depth++;
    draw_equipment_inner(item);
    equip_depth--;
    equip_mine=saved;
}

static void draw_equipment_inner(void *item) {
    const uint8_t *items=blush.equipment?FIELD(const uint8_t *,blush.equipment,EQUIPMENT_ITEMS):NULL;
    if (items && item==items+BLUSH_ITEM*ITEM_SIZE) {
        float *alpha=(float *)((uint8_t *)item+ITEM_ALPHA);
        float saved=*alpha;
        *alpha=saved*request.blush;
        equipment_draw(item);
        *alpha=saved;
        return;
    }
    equipment_draw(item);
}

static TouchVec rotate(const Matrix *m, TouchVec p) {
    return (TouchVec){(*m)[0][0]*p.x+(*m)[0][1]*p.y+(*m)[0][2]*p.z,
                      (*m)[1][0]*p.x+(*m)[1][1]*p.y+(*m)[1][2]*p.z,
                      (*m)[2][0]*p.x+(*m)[2][1]*p.y+(*m)[2][2]*p.z};
}

static void multiply(Matrix *out, const Matrix *a, const Matrix *b) {
    Matrix result;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            result[i][j] = (*a)[i][0]*(*b)[0][j]+(*a)[i][1]*(*b)[1][j]
                +(*a)[i][2]*(*b)[2][j]+(*a)[i][3]*(*b)[3][j];
    memcpy(out, result, sizeof(result));
}

static TouchVec bind_origin(const Matrix *inverse) {
    const float (*m)[4] = *inverse;
    return (TouchVec){-(m[0][0]*m[0][3]+m[1][0]*m[1][3]+m[2][0]*m[2][3]),
                      -(m[0][1]*m[0][3]+m[1][1]*m[1][3]+m[2][1]*m[2][3]),
                      -(m[0][2]*m[0][3]+m[1][2]*m[1][3]+m[2][2]*m[2][3])};
}

static void translate(Matrix *m, TouchVec p) {
    (*m)[0][3] = p.x; (*m)[1][3] = p.y; (*m)[2][3] = p.z;
}

static void rotation_around(Matrix *m, TouchVec axis, TouchVec pivot, float radians) {
    float c = cosf(radians), s = sinf(radians), u = 1-c;
    float x = axis.x, y = axis.y, z = axis.z;
    Matrix rotation = {
        {c+x*x*u, x*y*u-z*s, x*z*u+y*s, 0},
        {y*x*u+z*s, c+y*y*u, y*z*u-x*s, 0},
        {z*x*u-y*s, z*y*u+x*s, c+z*z*u, 0},
        {0,0,0,1}
    };
    translate(&rotation, sub(pivot,rotate(&rotation,pivot)));
    multiply(m,m,&rotation);
}

static int bone_index(const char *const *names, int count, const char *name) {
    for (int i=0;i<count;i++)
        if (names[i] && strcmp(names[i],name)==0) return i;
    return -1;
}

static void rotate_angles(Matrix *matrix, TouchVec pivot, TouchVec angles, TouchVec left, TouchVec forward) {
    if (angles.z!=0.f) rotation_around(matrix,forward,pivot,angles.z);
    if (angles.y!=0.f) rotation_around(matrix,(TouchVec){0,1,0},pivot,angles.y);
    if (angles.x!=0.f) rotation_around(matrix,left,pivot,angles.x);
}

static void head_matrices(const TouchHeadMotion *motion, Matrix *body, Matrix *neck, Matrix *head) {
    memcpy(body,identity,sizeof(Matrix));
    bool oriented=dot(motion->forward,motion->forward)>.5f && dot(motion->left,motion->left)>.5f;
    TouchVec left=oriented?motion->left:(TouchVec){1,0,0};
    TouchVec forward=oriented?motion->forward:(TouchVec){0,0,1};
    rotate_angles(body,motion->torso_pivot,motion->torso_angles,left,forward);

    TouchVec angles={motion->pitch,motion->yaw,motion->roll};
    TouchVec base_bend={angles.x*.38f,angles.y*.16f,angles.z*.42f};
    memcpy(neck,body,sizeof(Matrix));
    rotate_angles(neck,motion->neck_base,base_bend,left,forward);

    // The upper neck and head share a joint. Both follow the same final transform.
    memcpy(head,neck,sizeof(Matrix));
    rotate_angles(head,motion->neck_top,sub(angles,base_bend),left,forward);
    TouchVec shift=add(add(scale(left,motion->shift.x),(TouchVec){0,motion->shift.y,0}),
                       scale(forward,motion->shift.z));
    TouchVec slide=rotate(body,shift);
    (*head)[0][3]+=slide.x;
    (*head)[1][3]+=slide.y;
    (*head)[2][3]+=slide.z;
}

TouchVec native_touch_head_direction(const TouchHeadMotion *motion, TouchVec direction) {
    Matrix body, neck, head;
    head_matrices(motion,&body,&neck,&head);
    return rotate(&head,direction);
}

static const Matrix *equipment_matrix(const void *equipment, int joint) {
    const uint8_t *nodes=equipment?FIELD(const uint8_t *,equipment,0):NULL;
    return nodes?FIELD(const Matrix *,nodes+joint*BONE_NODE_SIZE,8):NULL;
}

bool native_touch_uses_gentle_motion(const void *actor) {
    if (!actor) return false;
    int character=FIELD(int,actor,ACTOR_CHARACTER);
    return character==CHARACTER_MEIKO || character==CHARACTER_HAKU || character==CHARACTER_TETO;
}

static bool joint_origin(const void *equipment, int joint, TouchVec *origin) {
    const Matrix *matrix=equipment_matrix(equipment,joint);
    if (!matrix || (*matrix)[3][3]!=1.f) return false;
    *origin=(TouchVec){(*matrix)[0][3],(*matrix)[1][3],(*matrix)[2][3]};
    return isfinite(origin->x) && isfinite(origin->y) && isfinite(origin->z);
}

static bool read_head_joints(const void *equipment, TouchHeadMotion *motion) {
    return joint_origin(equipment,TORSO_ROOT,&motion->torso_pivot) &&
        joint_origin(equipment,NECK_BASE,&motion->neck_base) &&
        joint_origin(equipment,NECK_TOP,&motion->neck_top);
}

bool native_touch_head_joints(const void *actor, TouchHeadMotion *motion) {
    return actor && read_head_joints(FIELD(const void *,actor,ACTOR_EQUIPMENT),motion);
}

static const uint8_t *outfit_items(const void *actor) {
    if (!actor) return NULL;
    const void *equipment=FIELD(void *,actor,ACTOR_EQUIPMENT);
    return equipment?FIELD(const uint8_t *,equipment,EQUIPMENT_ITEMS):NULL;
}

static OutfitIdentity outfit_identity(const void *actor) {
    const uint8_t *items=outfit_items(actor);
    if (!items) return (OutfitIdentity){0};
    const uint8_t *head=items+HEAD_SLOT*ITEM_SIZE, *outer=items+OUTER_SLOT*ITEM_SIZE;
    return (OutfitIdentity){FIELD(const void *,actor,ACTOR_EQUIPMENT),items,
        FIELD(const void *,head,ITEM_SKIN),FIELD(const void *,outer,ITEM_SKIN),
        FIELD(int,actor,ACTOR_CHARACTER),FIELD(int,actor,ACTOR_COSTUME),
        FIELD(uint32_t,head,ITEM_OBJECT),FIELD(uint32_t,outer,ITEM_OBJECT)};
}

static bool same_outfit(const OutfitIdentity *a, const OutfitIdentity *b) {
    return a->equipment==b->equipment && a->items==b->items && a->head_skin==b->head_skin &&
        a->outer_skin==b->outer_skin && a->character==b->character && a->costume==b->costume &&
        a->head==b->head && a->outer==b->outer;
}

static bool stock_skirt(const OutfitIdentity *id) {
    return id->character==CHARACTER_TETO && id->costume==0 &&
        id->head==0x063d0000 && id->outer==0x066b000f && id->outer_skin &&
        FIELD(uint32_t,id->items+HAND_SLOT*ITEM_SIZE,ITEM_OBJECT)==0x066c000e;
}

bool native_touch_has_stock_skirt(const void *actor) {
    const OutfitIdentity current=outfit_identity(actor);
    return stock_skirt(&current);
}

bool native_touch_skirt_hem(const void *actor, TouchVec original[SKIRT_HEM_POINTS],
                           TouchVec current[SKIRT_HEM_POINTS]) {
    if (!skirt.visible || actor!=outfit.actor) return false;
    const OutfitIdentity identity=outfit_identity(actor);
    if (!same_outfit(&identity,&outfit.identity) || !stock_skirt(&identity)) return false;
    memcpy(original,skirt.original,sizeof(skirt.original));
    memcpy(current,skirt.current,sizeof(skirt.current));
    return true;
}

bool native_touch_skirt_detail(const void *actor, TouchVec *point) {
    if (!skirt.visible || !skirt.detail_ready || actor!=outfit.actor) return false;
    *point=skirt.detail_point;
    return true;
}

static const wchar_t *settings_character(int character, bool legacy) {
    switch (character) {
    case CHARACTER_MIKU: return legacy?L"初音未来":L"Miku";
    case CHARACTER_RIN: return legacy?L"镜音铃":L"Rin";
    case CHARACTER_LEN: return legacy?L"镜音连":L"Len";
    case CHARACTER_LUKA: return legacy?L"巡音流歌":L"Luka";
    case CHARACTER_NERU: return legacy?L"亚北音留":L"Neru";
    case CHARACTER_HAKU: return legacy?L"弱音白":L"Haku";
    case CHARACTER_KAITO: return L"KAITO";
    case CHARACTER_MEIKO: return L"MEIKO";
    case CHARACTER_SAKINE: return legacy?L"咲音メイコ":L"Sakine";
    case CHARACTER_TETO: return legacy?L"重音蒂特":L"Teto";
    default: return NULL;
    }
}

bool native_touch_torso_surfaces(const void *actor, TouchSurface surface[2], float *min_facing) {
    if (!outfit.ready || actor!=outfit.actor) return false;
    OutfitIdentity current=outfit_identity(actor);
    if (!same_outfit(&current,&outfit.identity)) return false;
    memcpy(surface,outfit.surface,sizeof(outfit.surface));
    *min_facing=outfit.min_facing;
    return true;
}

__declspec(dllexport) MikuOutfitCallback MikuInteractionSetOutfitCallback(MikuOutfitCallback callback) {
    return atomic_exchange(&outfit_callback,callback);
}

static void dispatch_outfit_event(void) {
    MikuOutfitCallback callback=atomic_load(&outfit_callback);
    if (callback!=extension.callback) {
        extension.callback=callback;
        extension.actor=NULL;
    }
    if (!callback) return;
    const OutfitIdentity *id=&outfit.identity;
    const void *actor=id->items?outfit.actor:NULL;
    bool changed=actor!=extension.actor || id->character!=extension.previous.character ||
        id->costume!=extension.previous.costume || id->head!=extension.previous.head_object ||
        id->outer!=extension.previous.outer_object;
    if (extension.actor && changed) {
        MikuOutfitEvent leave=extension.previous;
        leave.event=MIKU_OUTFIT_LEAVE;
        leave.gesture=leave.contact=leave.torso_ready=0;
        callback(&leave);
    }
    extension.actor=actor;
    if (!actor) return;
    MikuOutfitEvent event={sizeof(event),MIKU_OUTFIT_ABI,changed?MIKU_OUTFIT_ENTER:MIKU_OUTFIT_FRAME,
        id->character,id->costume,id->head,id->outer,request.gesture,request.contact,outfit.ready};
    extension.previous=event;
    callback(&event);
}

static bool in_bone_chain(const uint8_t *nodes, const uint8_t *bone, int root) {
    const uint8_t *anchor=nodes+root*BONE_NODE_SIZE;
    for (int i=0; i<EQUIPMENT_BONE_COUNT; i++) {
        uintptr_t offset=(uintptr_t)bone-(uintptr_t)nodes;
        if (bone==anchor) return true;
        if (offset<(uintptr_t)(root*BONE_NODE_SIZE) || offset>=EQUIPMENT_BONE_COUNT*BONE_NODE_SIZE) break;
        bone=FIELD(const uint8_t *,bone,0x10);
    }
    return false;
}

static unsigned actor_ctrl_frame;
static Matrix applied_neck, applied_head;
static bool applied_valid, applied_nonidentity;

static void control_equipment(void *equipment) {
    ctrl_calls++;
    if (request.actor && equipment==FIELD(void *,request.actor,ACTOR_EQUIPMENT)) {
        actor_ctrl_frame=touch_frame_no;
        memcpy(applied_neck,identity,sizeof(Matrix));
        memcpy(applied_head,identity,sizeof(Matrix));
        applied_valid=true;
        applied_nonidentity=false;
    }
    TouchHeadMotion pose=request.head;
    const TouchHeadMotion *motion=&pose;
    bool swaying=dot(motion->torso_angles,motion->torso_angles)>.000001f;
    bool moving=swaying || dot(motion->shift,motion->shift)>.00000008f ||
        fabsf(motion->pitch)+fabsf(motion->yaw)+fabsf(motion->roll)>.0018f;
    if (moving && request.actor && equipment==FIELD(void *,request.actor,ACTOR_EQUIPMENT)) {
        const uint8_t *nodes=FIELD(const uint8_t *,equipment,0);
        if (nodes && read_head_joints(equipment,&pose)) {
            Matrix body, neck, head;
            head_matrices(motion,&body,&neck,&head);
            memcpy(applied_neck,neck,sizeof(Matrix));
            memcpy(applied_head,head,sizeof(Matrix));
            applied_nonidentity=true;
            Matrix *updated[2*EQUIPMENT_BONE_COUNT];
            int count=0;
            /* The engine evaluates the current outfit's hair and cloth after these parent matrices. */
            for (int i=0;i<EQUIPMENT_BONE_COUNT;i++) {
                const uint8_t *bone=nodes+i*BONE_NODE_SIZE;
                const Matrix *motion_matrix=i==NECK_TOP || in_bone_chain(nodes,bone,HEAD_ROOT)?&head:
                    i==NECK_BASE?&neck:swaying && in_bone_chain(nodes,bone,TORSO_ROOT)?&body:NULL;
                if (!motion_matrix) continue;
                Matrix *matrices[]={FIELD(Matrix *,bone,8),FIELD(Matrix *,bone,0x48)};
                for (int j=0;j<2;j++) {
                    Matrix *matrix=matrices[j];
                    if (!matrix) continue;
                    int k=0;
                    while (k<count && updated[k]!=matrix) k++;
                    if (k<count) continue;
                    multiply(matrix,motion_matrix,matrix);
                    updated[count++]=matrix;
                }
            }
        }
    }
    equipment_ctrl(equipment);
}

TouchVec native_touch_head_point(const TouchHeadMotion *motion, TouchVec point) {
    Matrix body, neck, head;
    head_matrices(motion,&body,&neck,&head);
    return add(rotate(&head,point),(TouchVec){head[0][3],head[1][3],head[2][3]});
}

static const char *const finger_names[DIGIT_COUNT][3]={
    {"nl_hito_l_wj","nl_hito_b_l_wj","nl_hito_c_l_wj"},
    {"nl_naka_l_wj","nl_naka_b_l_wj","nl_naka_c_l_wj"},
    {"nl_kusu_l_wj","nl_kusu_b_l_wj","nl_kusu_c_l_wj"},
    {"nl_ko_l_wj","nl_ko_b_l_wj","nl_ko_c_l_wj"},
    {"nl_oya_l_wj","nl_oya_b_l_wj","nl_oya_c_l_wj"}
};

static int hand_bone(const char *const *names, int count, const char *left_name, bool right) {
    char name[24];
    strcpy(name,left_name);
    if (right) strstr(name,"_l_")[1]='r';
    return bone_index(names,count,name);
}

static void point_finger(Matrix *out, TouchVec from, TouchVec to, TouchVec position, TouchVec target) {
    TouchVec axis=cross(from,to);
    float sin_angle=sqrtf(dot(axis,axis)),cos_angle=dot(from,to);
    memcpy(out,identity,sizeof(Matrix));
    if (sin_angle>.0001f) rotation_around(out,scale(axis,1.f/sin_angle),(TouchVec){0},atan2f(sin_angle,cos_angle));
    translate(out,sub(target,rotate(out,position)));
}

static void fit_digit(Matrix bones[MAX_BONES],const Matrix *placed,const Matrix *inverse,
                      const int indices[3],TouchVec tip, TouchVec bend, float tip_length) {
    TouchVec rest[4],pose[4];
    float lengths[3];
    for (int i=0;i<3;i++) rest[i]=bind_origin(inverse+indices[i]);
    rest[3]=add(rest[2],scale(unit(sub(rest[2],rest[1])),tip_length));
    TouchVec deviation=sub(tip,rest[3]);
    for (int i=0;i<4;i++) {
        float t=i/3.f;
        pose[i]=add(add(rest[i],scale(deviation,t)),scale(bend,sinf(t*3.14159265f)*.019f));
        if (i>0) {
            TouchVec delta=sub(rest[i],rest[i-1]);
            lengths[i-1]=sqrtf(dot(delta,delta));
        }
    }
    /* Keep the metacarpal anchors fixed and solve only the three digit segments. */
    for (int pass=0;pass<9;pass++) {
        pose[3]=tip;
        for (int i=2;i>=0;i--)
            pose[i]=add(pose[i+1],scale(unit(sub(pose[i],pose[i+1])),lengths[i]));
        pose[0]=rest[0];
        for (int i=0;i<3;i++)
            pose[i+1]=add(pose[i],scale(unit(sub(pose[i+1],pose[i])),lengths[i]));
    }
    for (int i=0;i<3;i++) {
        Matrix local;
        point_finger(&local,unit(sub(rest[i+1],rest[i])),unit(sub(pose[i+1],pose[i])),rest[i],pose[i]);
        multiply(bones+indices[i],placed,&local);
    }
}

static void curl_digit(Matrix bones[MAX_BONES],const Matrix *placed,const Matrix *inverse,
                       const int indices[3],TouchVec across,const float angles[3]) {
    Matrix chain;
    memcpy(chain,identity,sizeof(chain));
    for (int i=0;i<3;i++) {
        rotation_around(&chain,across,bind_origin(inverse+indices[i]),angles[i]);
        multiply(bones+indices[i],placed,&chain);
    }
}

/* Local change: a stock hand at a VR controller (OpenXR grip pose: -Z forward through the fist,
   +X normal to the palm: out of the palm for the left hand, into it for the right). */
static bool build_vr_hand(Matrix bones[MAX_BONES], const void *skin, int side) {
    int n=FIELD(int32_t,skin,0x20);
    const char *const *names=FIELD(const char *const *,skin,0x10);
    const Matrix *inverse=FIELD(const Matrix *,skin,8);
    if (n<15 || n>MAX_BONES || !names || !inverse) return false;
    const bool use_right=side==1;
    int wrist=hand_bone(names,n,"kl_te_l_wj",use_right), finger[DIGIT_COUNT][3];
    if (wrist<0) return false;
    for (int i=0;i<DIGIT_COUNT;i++) for (int j=0;j<3;j++) {
        finger[i][j]=hand_bone(names,n,finger_names[i][j],use_right);
        if (finger[i][j]<0) return false;
    }
    TouchVec palm=bind_origin(inverse+wrist);
    TouchVec middle=bind_origin(inverse+finger[MIDDLE][2]);
    TouchVec forward=unit(sub(middle,palm));
    TouchVec span=sub(bind_origin(inverse+finger[INDEX][0]),bind_origin(inverse+finger[PINKY][0]));
    TouchVec across=unit(sub(span,scale(forward,dot(span,forward))));
    if (dot(across,across)<.9f || dot(forward,forward)<.9f) return false;
    TouchVec nail=stock_hand.nail_normal[palm.x<0.f];
    if (dot(nail,nail)>.5f ? dot(cross(forward,across),nail)<0.f : palm.x>0.f)
        across=scale(across,-1.f);
    TouchVec normal=cross(forward,across);
    TouchVec inward=scale(normal,-1.f);

    /* grip pose: -Z runs along the handle, so the fingers (wrist -> knuckles) point along -Y */
    TouchVec gx=unit(request.vr_axis[side][0]), gy=unit(request.vr_axis[side][1]);
    TouchVec palm_face=side?scale(gx,-1.f):gx;          /* direction the palm faces */
    TouchVec aimed=scale(gy,-1.f);
    TouchVec dorsal=unit(sub(scale(palm_face,-1.f),scale(aimed,dot(scale(palm_face,-1.f),aimed))));
    if (dot(dorsal,dorsal)<.5f) return false;
    TouchVec horizontal=cross(dorsal,aimed);
    const TouchVec source[]={forward,across,normal}, dest[]={aimed,horizontal,dorsal};
    Matrix placed={{0}};
    for (int i=0;i<3;i++) {
        placed[0][0]+=dest[i].x*source[i].x; placed[0][1]+=dest[i].x*source[i].y; placed[0][2]+=dest[i].x*source[i].z;
        placed[1][0]+=dest[i].y*source[i].x; placed[1][1]+=dest[i].y*source[i].y; placed[1][2]+=dest[i].y*source[i].z;
        placed[2][0]+=dest[i].z*source[i].x; placed[2][1]+=dest[i].z*source[i].y; placed[2][2]+=dest[i].z*source[i].z;
    }
    for (int i=0;i<3;i++) for (int j=0;j<3;j++) placed[i][j]*=.93f;
    placed[3][3]=1.f;
    /* palm centre sits on the handle: grip centre minus the palm direction * handle radius */
    TouchVec anchor=add(add(palm,scale(forward,.045f)),scale(inward,.008f));
    TouchVec target=sub(request.vr_pos[side],scale(palm_face,.028f));
    translate(&placed,sub(target,rotate(&placed,anchor)));
    Matrix hidden={{.0001f,0,0,0},{0,.0001f,0,-80.f},{0,0,.0001f,0},{0,0,0,1}};
    const char *suffix=use_right?"_r_":"_l_";
    for (int i=0;i<n;i++)
        memcpy(bones[i],names[i] && strstr(names[i],suffix)?placed:hidden,sizeof(Matrix));
    float s=fminf(1.f,fmaxf(0.f,request.vr_squeeze[side])), t=fminf(1.f,fmaxf(0.f,request.vr_trigger[side]));
    /* trigger = point with the index finger (poke), the other fingers fold away */
    for (int i=0;i<DIGIT_COUNT;i++) {
        float k=i==INDEX?(t>.05f?0.f:s):i==THUMB?fmaxf(s,t)*.6f:fmaxf(s,t);
        float side_k=i==THUMB?.45f:1.f;
        const float angles[]={side_k*(.12f+1.05f*k),side_k*(.16f+1.25f*k),side_k*(.10f+.75f*k)};
        const float straight[]={.02f,.03f,.02f};
        curl_digit(bones,&placed,inverse,finger[i],across,i==INDEX && t>.05f?straight:angles);
    }
    int tip=finger[INDEX][2];
    TouchVec tip_joint=add(rotate(bones+tip,bind_origin(inverse+tip)),(TouchVec){bones[tip][0][3],bones[tip][1][3],bones[tip][2][3]});
    TouchVec tip_dir=unit(rotate(bones+tip,forward));
    vr_tip[side]=add(tip_joint,scale(tip_dir,.018f));
    vr_tip_frame[side]=touch_frame_no;
    return true;
}

static TouchVec mouse_finger_dir; static unsigned mouse_finger_frame;

/* VR grab, HIGGS style: on grab the hand pose is stored relative to the grabbed bone (palm moved onto
   the surface), and while held the hand is drawn from the bone, not from the controller, so it stays
   where it took hold instead of sinking in when the body can't follow the controller. */
static Matrix att_M[2]; static unsigned att_M_frame[2];
static struct { unsigned id; bool ready; TouchVec hp, ax[3]; float blend; TouchVec last_pos, last_ax[3]; } att[2];
static TouchVec mrot(const Matrix *m, TouchVec v) { return (TouchVec){(*m)[0][0]*v.x+(*m)[0][1]*v.y+(*m)[0][2]*v.z,(*m)[1][0]*v.x+(*m)[1][1]*v.y+(*m)[1][2]*v.z,(*m)[2][0]*v.x+(*m)[2][1]*v.y+(*m)[2][2]*v.z}; }
static TouchVec mrot_t(const Matrix *m, TouchVec v) { return (TouchVec){(*m)[0][0]*v.x+(*m)[1][0]*v.y+(*m)[2][0]*v.z,(*m)[0][1]*v.x+(*m)[1][1]*v.y+(*m)[2][1]*v.z,(*m)[0][2]*v.x+(*m)[1][2]*v.y+(*m)[2][2]*v.z}; }
static void ortho_axes(TouchVec ax[3]) {
    ax[0]=unit(ax[0]); ax[1]=unit(sub(ax[1],scale(ax[0],dot(ax[1],ax[0])))); ax[2]=cross(ax[0],ax[1]);
}
static void vr_attach_apply(void) {
    for (int s=0;s<2;s++) {
        if (!request.vr_hand[s]) { att[s].blend=0.f; att[s].ready=false; continue; }
        const Matrix *M=&att_M[s];
        bool have=request.vr_att_object[s] && touch_frame_no-att_M_frame[s]<=3;
        TouchVec pos=request.vr_pos[s], ax[3]={request.vr_axis[s][0],request.vr_axis[s][1],request.vr_axis[s][2]};
        TouchVec t={(*M)[0][3],(*M)[1][3],(*M)[2][3]};
        if (have && (att[s].id!=request.vr_att_id[s] || !att[s].ready)) {
            /* new grab: turn the palm toward the surface (at most 70 deg) and put it on the skin */
            TouchVec n=unit(request.vr_att_normal[s]);
            TouchVec pf=unit(s?scale(ax[0],-1.f):ax[0]);           /* palm faces +X (left) / -X (right) */
            TouchVec pc=sub(pos,scale(pf,.028f));                    /* palm centre, as build_vr_hand places it */
            TouchVec k=cross(pf,scale(n,-1.f));
            float sn=sqrtf(dot(k,k)), cs=-dot(pf,n), ang=atan2f(sn,cs);
            if (sn>1e-4f && ang>1e-3f) {
                ang=fminf(ang,1.22f); k=scale(k,1.f/sn);
                float c=cosf(ang), si=sinf(ang);
                for (int a=0;a<3;a++) ax[a]=add(add(scale(ax[a],c),scale(cross(k,ax[a]),si)),scale(k,dot(k,ax[a])*(1.f-c)));
                ortho_axes(ax);
                pf=unit(s?scale(ax[0],-1.f):ax[0]);
            }
            TouchVec want=add(request.vr_att_point[s],scale(n,.012f));
            TouchVec moved=add(want,scale(pf,.028f));
            att[s].hp=mrot_t(M,sub(moved,t));
            for (int a=0;a<3;a++) att[s].ax[a]=mrot_t(M,ax[a]);
            att[s].id=request.vr_att_id[s]; att[s].ready=true;
            mis_diag("vr grab: hand %d attached to bone %d (palm moved %.1f mm, turned %.0f deg)",s,request.vr_att_bone[s],
                sqrtf(dot(sub(want,pc),sub(want,pc)))*1000.f,ang*57.3f);
        }
        if (have && att[s].ready) {
            att[s].blend=fminf(1.f,att[s].blend+.25f);
            att[s].last_pos=add(mrot(M,att[s].hp),t);
            for (int a=0;a<3;a++) att[s].last_ax[a]=mrot(M,att[s].ax[a]);
        } else {
            att[s].ready=false;
            att[s].blend=fmaxf(0.f,att[s].blend-.2f);              /* released: glide back to the controller */
        }
        float b=att[s].blend;
        if (b<=0.f) continue;
        b=b*b*(3.f-2.f*b);
        request.vr_pos[s]=add(scale(pos,1.f-b),scale(att[s].last_pos,b));
        TouchVec na[3];
        for (int a=0;a<3;a++) na[a]=add(scale(ax[a],1.f-b),scale(att[s].last_ax[a],b));
        ortho_axes(na);
        for (int a=0;a<3;a++) request.vr_axis[s][a]=na[a];
    }
}
static bool build_hand(Matrix bones[MAX_BONES], const void *skin) {
    int n=FIELD(int32_t,skin,0x20);
    const char *const *names=FIELD(const char *const *,skin,0x10);
    const Matrix *inverse=FIELD(const Matrix *,skin,8);
    if (n<15 || n>MAX_BONES || !names || !inverse) return false;
    const bool use_right=request.right_side;
    int wrist=hand_bone(names,n,"kl_te_l_wj",use_right), finger[DIGIT_COUNT][3];
    if (wrist<0) return false;
    for (int i=0;i<DIGIT_COUNT;i++) for (int j=0;j<3;j++) {
        finger[i][j]=hand_bone(names,n,finger_names[i][j],use_right);
        if (finger[i][j]<0) return false;
    }
    TouchVec palm=bind_origin(inverse+wrist);
    TouchVec middle=bind_origin(inverse+finger[MIDDLE][2]);
    TouchVec forward=unit(sub(middle,palm));
    TouchVec span=sub(bind_origin(inverse+finger[INDEX][0]),bind_origin(inverse+finger[PINKY][0]));
    TouchVec across=unit(sub(span,scale(forward,dot(span,forward))));
    if (dot(across,across)<.9f || dot(forward,forward)<.9f) return false;
    TouchVec nail=stock_hand.nail_normal[palm.x<0.f];
    /* Orient the curl axis using the dorsal faces of the actual nail mesh. */
    if (dot(nail,nail)>.5f ? dot(cross(forward,across),nail)<0.f : palm.x>0.f)
        across=scale(across,-1.f);
    TouchVec normal=cross(forward,across);
    TouchVec thumb_side=unit(sub(span,scale(forward,dot(span,forward))));
    TouchVec inward=scale(normal,-1.f);

    float lean=request.right_side?-.52f:.52f;
    TouchVec back=request.camera_back;
    TouchVec right=dot(request.camera_right,request.camera_right)>.5f?request.camera_right:(TouchVec){1,0,0};
    TouchVec up=unit(cross(back,right));
    bool crown=request.gesture==GESTURE_PET || request.gesture==GESTURE_GRIP;
    bool torso=request.gesture==GESTURE_TORSO_HOLD;
    bool nose_pinch=request.gesture==GESTURE_NOSE_PINCH;
    bool pinch=request.gesture==GESTURE_PINCH || nose_pinch;
    TouchVec aimed=unit(add(add(scale(right,lean),scale(up,.79f)),scale(back,-.18f)));
    TouchVec view_normal=back;
    if (crown || torso) {
        view_normal=unit(request.surface_normal);
        TouchVec along=request.hand_along;
        aimed=unit(sub(along,scale(view_normal,dot(along,view_normal))));
    } else if (pinch) {
        float tilt=nose_pinch?.32f:.56f;
        view_normal=unit(add(back,scale(right,use_right?tilt:-tilt)));
    } else if (request.gesture==GESTURE_POKE && request.body_poke && dot(request.surface_normal,request.surface_normal)>.5f) {
        /* body poke: the finger points into the skin at finger_angle (it lay along the screen
           before and went through curved skin), coming from where the hand would be on screen */
        TouchVec nrm=unit(request.surface_normal);
        TouchVec t=sub(aimed,scale(nrm,dot(aimed,nrm)));
        if (dot(t,t)<1e-4f) t=sub(up,scale(nrm,dot(up,nrm)));
        t=unit(t);
        float ang=poke_cfg.finger_angle;
        aimed=unit(sub(scale(t,cosf(ang)),scale(nrm,sinf(ang))));
        view_normal=unit(add(scale(nrm,.6f),scale(back,.4f)));
        mouse_finger_dir=aimed; mouse_finger_frame=touch_frame_no;
    }
    TouchVec horizontal=unit(cross(view_normal,aimed));
    TouchVec dorsal=cross(aimed,horizontal);
    const TouchVec source[]={forward,across,normal}, dest[]={aimed,horizontal,dorsal};
    Matrix placed={{0}};
    for (int i=0;i<3;i++) {
        placed[0][0]+=dest[i].x*source[i].x; placed[0][1]+=dest[i].x*source[i].y; placed[0][2]+=dest[i].x*source[i].z;
        placed[1][0]+=dest[i].y*source[i].x; placed[1][1]+=dest[i].y*source[i].y; placed[1][2]+=dest[i].y*source[i].z;
        placed[2][0]+=dest[i].z*source[i].x; placed[2][1]+=dest[i].z*source[i].y; placed[2][2]+=dest[i].z*source[i].z;
    }
    for (int i=0;i<3;i++) for (int j=0;j<3;j++) placed[i][j]*=crown?.93f:torso?.94f:.89f;
    placed[3][3]=1.f;

    TouchVec tip=bind_origin(inverse+finger[INDEX][2]);
    TouchVec pinch_point=add(add(add(palm,scale(forward,.071f)),scale(thumb_side,.030f)),scale(inward,.022f));
    TouchVec anchor=(crown || torso)?add(add(palm,scale(forward,torso?.052f:.045f)),scale(inward,torso?.019f:.008f))
        :pinch?pinch_point:add(tip,scale(forward,.013f));
    translate(&placed,sub(request.hand_contact,rotate(&placed,anchor)));
    Matrix hidden={{.0001f,0,0,0},{0,.0001f,0,-80.f},{0,0,.0001f,0},{0,0,0,1}};
    const char *suffix=use_right?"_r_":"_l_";
    for (int i=0;i<n;i++)
        memcpy(bones[i],names[i] && strstr(names[i],suffix)?placed:hidden,sizeof(Matrix));

    if (crown || torso) {
        for (int i=0;i<DIGIT_COUNT;i++) {
            float pressure=request.grip, side=i==THUMB?.45f:1.f;
            const float angles[]={side*(.10f+pressure*(torso?.24f:.29f)),
                side*(.12f+pressure*(torso?.47f:.44f)),side*(.07f+pressure*(torso?.30f:.24f))};
            curl_digit(bones,&placed,inverse,finger[i],across,angles);
        }
    } else {
        const float angles[]={.87f,1.08f,.51f};
        for (int i=MIDDLE;i<=PINKY;i++) curl_digit(bones,&placed,inverse,finger[i],across,angles);
        if (pinch) {
            TouchVec gap=add(scale(thumb_side,nose_pinch?.005f:.0031f),scale(inward,.0030f));
            fit_digit(bones,&placed,inverse,finger[INDEX],sub(pinch_point,gap),unit(add(forward,scale(inward,.25f))),.011f);
            fit_digit(bones,&placed,inverse,finger[THUMB],add(pinch_point,gap),scale(thumb_side,-1.f),.012f);
        } else {
            const float tuck[]={.31f,.67f,.31f};
            curl_digit(bones,&placed,inverse,finger[THUMB],across,tuck);
        }
    }
    return true;
}

static bool starts(const char *name,const char *prefix) {
    return strncmp(name,prefix,strlen(prefix))==0;
}

static float clamp(float x,float lo,float hi) {
    return fminf(hi,fmaxf(lo,x));
}

typedef struct { float pat_eye, pat_mouth, smile, purse, wink, brow; } FaceResponse;

static const FaceResponse face_responses[]={
    [CHARACTER_MIKU]  ={.99f,1.00f,1.00f,.96f,.95f,.96f},
    [CHARACTER_RIN]   ={.90f,.66f,.73f,.80f,.79f,.72f},
    [CHARACTER_LEN]   ={.86f,.51f,.62f,.74f,.73f,.59f},
    [CHARACTER_LUKA]  ={.89f,.52f,.63f,.79f,.72f,.63f},
    [CHARACTER_NERU]  ={.91f,.64f,.70f,.78f,.78f,.70f},
    [CHARACTER_HAKU]  ={.84f,.39f,.48f,.63f,.58f,.50f},
    [CHARACTER_KAITO] ={.87f,.45f,.58f,.70f,.68f,.55f},
    [CHARACTER_MEIKO] ={.88f,.43f,.51f,.65f,.59f,.54f},
    [CHARACTER_SAKINE]={.92f,.63f,.72f,.80f,.78f,.69f},
    [CHARACTER_TETO]  ={.90f,.48f,.55f,.66f,.62f,.57f}
};

static void set_blink_target(const Matrix *inverse, int index, TouchVec offset) {
    if (index<0) return;
    face_rig.blink[index].target=add(bind_origin(inverse+index),offset);
    face_rig.blink[index].eyelid=true;
}

static void calibrate_face(const void *skin, const char *const *names, const Matrix *inverse, int count) {
    memset(&face_rig,0,sizeof(face_rig));
    face_rig.skin=skin;
    for (int side=0;side<2;side++) {
        char eye=side?'r':'l';
        for (int i=0;i<3;i++) {
            char name[32];
            snprintf(name,sizeof(name),"tl_mabu_%c_u_%c_wj",eye,'a'+i);
            int upper=bone_index(names,count,name);
            snprintf(name,sizeof(name),"tl_mabu_%c_d_%c_wj",eye,'a'+i);
            int lower=bone_index(names,count,name);
            if (upper<0 || lower<0) continue;
            TouchVec lower_lid=bind_origin(inverse+lower);
            TouchVec gap=sub(lower_lid,bind_origin(inverse+upper));
            if (!(gap.y<-.002f && gap.y>-.07f) || !isfinite(gap.x) || !isfinite(gap.z)) continue;
            float *floor=face_rig.lower_lid_y+(lower_lid.x>0.f);
            *floor=*floor?fminf(*floor,lower_lid.y):lower_lid.y;
            /* Slight overlap covers the edge of the iris between weighted lid vertices. */
            gap.x=clamp(gap.x,-.010f,.010f)*.65f;
            gap.z=clamp(gap.z,-.015f,.015f)*.70f;
            TouchVec upper_delta=scale(gap,.79f);
            set_blink_target(inverse,upper,upper_delta);
            set_blink_target(inverse,lower,scale(gap,-.26f));
            if (i<2) {
                snprintf(name,sizeof(name),"tl_eyelid_%c_%c_wj",eye,'a'+i);
                set_blink_target(inverse,bone_index(names,count,name),scale(upper_delta,i==0?.60f:1.f));
            }
            if (i==1) {
                snprintf(name,sizeof(name),"tl_eyelashes_%c_wj",eye);
                set_blink_target(inverse,bone_index(names,count,name),upper_delta);
            }
        }
    }
    int left=bone_index(names,count,"tl_kuti_l_wj"), right=bone_index(names,count,"tl_kuti_r_wj");
    int upper=bone_index(names,count,"tl_kuti_u_wj"), lower=bone_index(names,count,"tl_kuti_d_wj");
    if (left>=0 && right>=0) {
        float x1=bind_origin(inverse+left).x, x2=bind_origin(inverse+right).x;
        float width=fabsf(x1-x2);
        if (width>.009f && width<.075f) {
            face_rig.mouth_width=width;
            face_rig.mouth_center=(x1+x2)*.5f;
        }
    }
    if (upper>=0 && lower>=0) {
        float height=bind_origin(inverse+upper).y-bind_origin(inverse+lower).y;
        if (height>.002f && height<.028f) face_rig.lip_height=clamp(height,.0045f,.013f);
    }
}

static void react_face(Matrix *output,const Matrix *base,const Matrix *original,const Matrix *inverse,
                       const char *name,int joint,const FaceResponse *response) {
    float side=strstr(name,"_r_")?-1.f:strstr(name,"_l_")?1.f:0.f;
    float wink=fmaxf(0.f,request.wink*side);
    TouchVec delta;
    if (face_rig.blink[joint].eyelid) {
        float comfort=clamp(request.comfort,0.f,1.f);
        float pat=comfort*(response->pat_eye+(1.f-response->pat_eye)*comfort);
        float blink=clamp(fmaxf(request.squint,fmaxf(pat,wink*response->wink)),0.f,1.f);
        if (blink<.005f) return;
        TouchVec dst=add(rotate(base,face_rig.blink[joint].target),
                         (TouchVec){(*base)[0][3],(*base)[1][3],(*base)[2][3]});
        TouchVec src=add(rotate(original,bind_origin(inverse)),
                         (TouchVec){(*original)[0][3],(*original)[1][3],(*original)[2][3]});
        delta=scale(sub(dst,src),blink);
    } else {
        TouchVec local;
        float purse=request.purse*response->purse;
        if (starts(name,"tl_kuti_")) {
            if (!face_rig.mouth_width || !face_rig.lip_height) return;
            float x=bind_origin(inverse).x-face_rig.mouth_center;
            float edge=clamp((fabsf(x)/face_rig.mouth_width-.13f)/.38f,0.f,1.f);
            float opening=starts(name,"tl_kuti_u")?.31f:starts(name,"tl_kuti_d")?-.48f:0.f;
            float smile=request.smile*response->smile, comfort=request.comfort*response->pat_mouth;
            local.x=x*(smile*.21f-purse*.49f+comfort*.065f*edge);
            local.y=face_rig.lip_height*(smile*(.20f+edge*.51f)+purse*(opening*(1.f-edge)-edge*.55f)
                +comfort*(edge*edge*.46f+opening*.16f*(1.f-edge)));
            local.z=face_rig.mouth_width*purse*(.42f-edge*.27f);
        } else if (starts(name,"tl_mayu_")) {
            float edge=clamp((fabsf(bind_origin(inverse).x)-.026f)/.044f,0.f,1.f);
            local=(TouchVec){0,request.brow*response->brow*(wink>0.f?.0021f:.0067f)-purse*.0015f,0};
            local.y+=response->brow*(request.comfort*(.0012f-.0027f*edge)+request.shyness*(.0029f-.0040f*edge));
        } else return;
        delta=rotate(base,local);
    }
    (*output)[0][3]+=delta.x; (*output)[1][3]+=delta.y; (*output)[2][3]+=delta.z;
}

static const Matrix *react_pose(Matrix output[MAX_BONES],const Matrix *bones,const void *skin) {
    if (!skin || !bones) return bones;
    int n=FIELD(int32_t,skin,0x20);
    const char *const *names=FIELD(const char *const *,skin,0x10);
    const Matrix *inverse=FIELD(const Matrix *,skin,8);
    if (n<1 || n>MAX_BONES || !names || !inverse) return bones;
    if (face_rig.skin!=skin) calibrate_face(skin,names,inverse,n);
    if (request.smile+request.purse+request.squint+fabsf(request.wink)+request.brow+
        request.comfort+request.shyness<=.008f) return bones;
    int head_bone=bone_index(names,n,"j_kao_wj");
    if (head_bone<0) return bones;
    unsigned character=(unsigned)FIELD(int,request.actor,ACTOR_CHARACTER);
    const FaceResponse *response=face_responses+(character<sizeof(face_responses)/sizeof(*face_responses)?
        character:CHARACTER_HAKU);
    memcpy(output,bones,n*sizeof(Matrix));
    for (int i=0;i<n;i++) {
        const char *name=names[i];
        if (!name) continue;
        react_face(output+i,bones+head_bone,bones+i,inverse+i,name,i,response);
    }
    return output;
}

static const Matrix *move_outfit(const Matrix *bones) {
    int side=outfit.cloth_bone[request.torso_right];
    TouchVec delta=scale(request.torso_delta,outfit.cloth_gain);
    if (side<0 || dot(delta,delta)<.0000002f) return bones;
    Matrix *output=outfit_pose[pose_buffer];
    memcpy(output,bones,outfit.count*sizeof(Matrix));
    output[side][0][3]+=delta.x;
    output[side][1][3]+=delta.y;
    output[side][2][3]+=delta.z;
    return output;
}

static bool read_cloth_vertex(ClothVertex *vertex,const float weight[4],const float index[4],
                              const uint16_t *palette,int length) {
    float total=0.f;
    for (int i=0;i<4;i++) {
        float w=weight[i], id=index[i];
        if (w<=.0001f) continue;
        if (!(w<=1.01f && id>=0.f && id<length*3 && fmodf(id,3.f)==0.f)) return false;
        int bone=palette[(int)id/3];
        if (bone>=outfit.count) return false;
        vertex->bone[i]=bone;
        vertex->weight[i]=w;
        total+=w;
    }
    if (total<.90f || total>1.10f) return false;
    for (int i=0;i<4;i++) vertex->weight[i]/=total;
    return true;
}

static void scan_cloth_mesh(const uint8_t *mesh,TouchVec chest) {
    int n=FIELD(int32_t,mesh,0x28), subsets=FIELD(int32_t,mesh,0x14);
    const uint8_t *sub=FIELD(const uint8_t *,mesh,0x18);
    const TouchVec *points=FIELD(const TouchVec *,mesh,0x30), *normals=FIELD(const TouchVec *,mesh,0x38);
    const float *weights=FIELD(const float *,mesh,0x80);
    const float *indices=FIELD(const float *,mesh,0x88);
    if (n<3 || n>50000 || subsets<1 || subsets>64 || !sub || !points || !normals || !weights || !indices) return;
    for (int k=0;k<subsets;k++,sub+=SUBMESH_SIZE) {
        int length=FIELD(int32_t,sub,0x20);
        const uint16_t *palette=FIELD(const uint16_t *,sub,0x28);
        unsigned lo=FIELD(uint16_t,sub,0x68), hi=FIELD(uint16_t,sub,0x6a);
        if (!palette || length<1 || length>MAX_BONES || lo>hi || hi>=(unsigned)n) continue;
        for (unsigned i=lo;i<=hi;i++) {
            TouchVec point=points[i],normal=normals[i];
            float lateral=point.x-chest.x, height=point.y-chest.y, depth=point.z-chest.z;
            if (!(fabsf(lateral)>.017f && fabsf(lateral)<.123f &&
                  height>outfit.chest_low && height<outfit.chest_high &&
                  depth>.013f && depth<.17f && normal.z>.34f)) continue;
            int side=lateral>0.f;
            ClothVertex candidate={.point=point,.normal=normal};
            float score=depth-.52f*fabsf(fabsf(lateral)-.049f)
                -.43f*fabsf(height-outfit.chest_target)+.009f*normal.z;
            if (score+.017f<=outfit.anchor[side].score ||
                !read_cloth_vertex(&candidate,weights+4*i,indices+4*i,palette,length)) continue;
            float supported=0.f;
            for (int j=0;j<4;j++) {
                if (candidate.weight[j]>0.f && candidate.bone[j]==outfit.cloth_bone[side]) supported+=candidate.weight[j];
            }
            candidate.score=score+.017f*supported;
            if (candidate.score>outfit.anchor[side].score) outfit.anchor[side]=candidate;
        }
    }
}

enum { CHEST_BASIS, CLOTH_LEFT, CLOTH_RIGHT, CLOTH_PERCENT, FACING_PERCENT, SETTING_COUNT };

typedef struct {
    const wchar_t *section[2];
    const wchar_t *key[SETTING_COUNT];
} SettingsSchema;

static const SettingsSchema english_settings={
    {L"OutfitSettings",L"CharacterRig"},
    {L"ChestBasis",L"ClothLeft",L"ClothRight",L"ClothPercent",L"FacingPercent"}
};
static const SettingsSchema legacy_settings={
    {L"\u8863\u88c5\u8bbe\u7f6e",L"\u89d2\u8272\u9aa8\u9abc"},
    {L"\u80f8\u90e8\u53c2\u8003\u9aa8",L"\u5de6\u4fa7\u8863\u6599\u9aa8",L"\u53f3\u4fa7\u8863\u6599\u9aa8",L"\u8863\u6599\u8ddf\u968f\u5f3a\u5ea6",L"\u4fa7\u8eab\u63a5\u89e6\u9608\u503c"}
};

static bool settings_path(const OutfitIdentity *id, bool rig, bool legacy, wchar_t path[MAX_PATH]) {
    const wchar_t *character=settings_character(id->character,legacy);
    const wchar_t *leaf=wcsrchr(rig_path,L'\\');
    if (!character || !leaf || !id->head_skin || (!rig && !id->outer_skin)) return false;
    const wchar_t *directory=legacy?L"\u4e92\u52a8\u8bbe\u7f6e":L"interaction-settings";
    const wchar_t *kind=legacy?(rig?L"\u6a21\u578b":L"\u8863\u88c5"):(rig?L"model-":L"outfit-");
    const wchar_t *file=legacy?(rig?L"\u89d2\u8272\u9aa8\u9abc.ini":L"\u8863\u88c5\u8bbe\u7f6e.ini"):
        (rig?L"character-rig.ini":L"outfit-settings.ini");
    unsigned long number=rig?(unsigned long)id->head:(unsigned long)id->costume;
    int length=swprintf(path,MAX_PATH,L"%.*ls\\%ls\\%ls\\%ls%lu\\%ls",
        (int)(leaf-rig_path),rig_path,directory,character,kind,number,file);
    return length>0 && length<MAX_PATH;
}

static bool settings_file_exists(const wchar_t *path) {
    DWORD attributes=GetFileAttributesW(path);
    return attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_DIRECTORY);
}

static const SettingsSchema *player_settings(const OutfitIdentity *id, bool rig, wchar_t path[MAX_PATH]) {
    if (settings_path(id,rig,false,path) && settings_file_exists(path)) return &english_settings;
    if (!settings_path(id,rig,true,path)) path[0]=0;
    return &legacy_settings;
}

static bool create_settings_directories(wchar_t path[MAX_PATH]) {
    const wchar_t *leaf=wcsrchr(rig_path,L'\\');
    for (wchar_t *slash=path+(leaf-rig_path)+1; (slash=wcschr(slash,L'\\')); slash++) {
        *slash=0;
        BOOL okay=CreateDirectoryW(path,NULL);
        DWORD error=okay?ERROR_SUCCESS:GetLastError();
        *slash=L'\\';
        if (!okay && error!=ERROR_ALREADY_EXISTS) return false;
    }
    return true;
}

static int build_settings_text(const OutfitIdentity *id, bool rig, wchar_t *content, size_t capacity) {
    static const wchar_t rig_template[]=
        L"\ufeff; All outfits on this model share this rig. Enter bone names from the model.\r\n"
        L"; Blank uses defaults. Use none for a cloth bone to disable that side.\r\n"
        L"; Save and re-enter interaction to apply changes.\r\n\r\n"
        L"[CharacterRig]\r\nChestBasis=%ls\r\nClothLeft=%ls\r\nClothRight=%ls\r\n";
    static const wchar_t outfit_template[]=
        L"\ufeff; Applies to this outfit. Blank keeps automatic fitting.\r\n"
        L"; ClothPercent: 0 to 150. Use 0 to disable local cloth movement.\r\n"
        L"; FacingPercent: 15 to 95. Lower values allow contact at a steeper angle.\r\n"
        L"; Save and re-enter interaction to apply changes.\r\n\r\n"
        L"[OutfitSettings]\r\nClothPercent=%ls\r\nFacingPercent=%ls\r\n"
        L"\r\n; Outfit-only bone overrides.\r\n"
        L"ChestBasis=%ls\r\nClothLeft=%ls\r\nClothRight=%ls\r\n";
    wchar_t values[SETTING_COUNT][256]={{0}};
    wchar_t legacy[MAX_PATH];
    if (settings_path(id,rig,true,legacy) && settings_file_exists(legacy)) {
        for (int i=0;i<(rig?CLOTH_PERCENT:SETTING_COUNT);i++) {
            DWORD size=GetPrivateProfileStringW(legacy_settings.section[rig],legacy_settings.key[i],
                L"",values[i],256,legacy);
            if (size>=255) return -1;
        }
    }
    if (rig) return swprintf(content,capacity,rig_template,
        values[CHEST_BASIS],values[CLOTH_LEFT],values[CLOTH_RIGHT]);
    return swprintf(content,capacity,outfit_template,values[CLOTH_PERCENT],values[FACING_PERCENT],
        values[CHEST_BASIS],values[CLOTH_LEFT],values[CLOTH_RIGHT]);
}

bool native_touch_open_settings(const void *actor, bool rig) {
    OutfitIdentity identity=outfit_identity(actor);
    wchar_t path[MAX_PATH];
    if (!settings_path(&identity,rig,false,path)) return false;
    if (!settings_file_exists(path)) {
        wchar_t content[2304];
        int length=build_settings_text(&identity,rig,content,sizeof(content)/sizeof(*content));
        if (length<=0 || !create_settings_directories(path)) return false;
        HANDLE file=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
        if (file==INVALID_HANDLE_VALUE) {
            if (GetLastError()!=ERROR_FILE_EXISTS || !settings_file_exists(path)) return false;
        } else {
            DWORD size=(DWORD)(length*sizeof(*content)), written=0;
            bool saved=WriteFile(file,content,size,&written,NULL) && written==size;
            CloseHandle(file);
            if (!saved) {
                DeleteFileW(path);
                return false;
            }
        }
    }
    return (INT_PTR)ShellExecuteW(NULL,L"open",path,NULL,NULL,SW_SHOWNORMAL)>32;
}

static bool read_bone_name(const wchar_t *path, const wchar_t *section, const wchar_t *key, char name[64]) {
    if (!path[0]) return true;
    wchar_t value[64];
    DWORD count=GetPrivateProfileStringW(section,key,L"",value,64,path);
    if (!count) return true;
    if (count>=63) return false;
    return WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,-1,name,64,NULL,NULL)>0;
}

static int read_percentage(const wchar_t *path, const wchar_t *section, const wchar_t *key,
                           int fallback, int low, int high) {
    if (!path[0]) return fallback;
    wchar_t value[16],*end;
    if (!GetPrivateProfileStringW(section,key,L"",value,16,path)) return fallback;
    long number=wcstol(value,&end,10);
    return end!=value && !*end && number>=low && number<=high?(int)number:fallback;
}

static bool read_bone_settings(const wchar_t *path, const wchar_t *section, const SettingsSchema *schema,
                              char chest[64], char left[64], char right[64]) {
    return read_bone_name(path,section,schema->key[CHEST_BASIS],chest) &&
        read_bone_name(path,section,schema->key[CLOTH_LEFT],left) &&
        read_bone_name(path,section,schema->key[CLOTH_RIGHT],right);
}

static void calibrate_outfit(void) {
    outfit.count=FIELD(int32_t,outfit.skin,0x20);
    const char *const *names=FIELD(const char *const *,outfit.skin,0x10);
    const Matrix *inverse=FIELD(const Matrix *,outfit.skin,8);
    const uint8_t *meshes=FIELD(const uint8_t *,outfit.object,0x20);
    int n=FIELD(int32_t,outfit.object,0x18);
    outfit.anchor[0].score=outfit.anchor[1].score=-INFINITY;
    if (outfit.count<1 || outfit.count>MAX_BONES || !names || !inverse || !meshes || n<1 || n>MAX_MESHES) {
        mis_diag("calibrate: bad object (bones %d, meshes %d)",outfit.count,n); return; }
    char chest_name[64]="kl_mune_b_wj", right_name[64]="j_opai_r_000wj", left_name[64]="j_opai_l_000wj";
    wchar_t rig_section[32], outfit_section[32];
    swprintf(rig_section,32,L"Rig.%08lX",(unsigned long)outfit.identity.head);
    swprintf(outfit_section,32,L"Outfit.%08lX",(unsigned long)outfit.identity.outer);
    wchar_t player_rig[MAX_PATH], player_outfit[MAX_PATH];
    const SettingsSchema *rig_keys=player_settings(&outfit.identity,true,player_rig);
    const SettingsSchema *outfit_keys=player_settings(&outfit.identity,false,player_outfit);
    if (!read_bone_settings(rig_path,rig_section,&english_settings,chest_name,left_name,right_name) ||
        !read_bone_settings(player_rig,rig_keys->section[true],rig_keys,chest_name,left_name,right_name) ||
        !read_bone_settings(rig_path,outfit_section,&english_settings,chest_name,left_name,right_name) ||
        !read_bone_settings(player_outfit,outfit_keys->section[false],outfit_keys,chest_name,left_name,right_name)) {
        mis_diag("calibrate: settings read failed"); return; }
    // Teto's original preview stance puts the far contact patch at a steeper angle.
    int default_facing=outfit.identity.character==CHARACTER_TETO?27:34;
    int facing=read_percentage(rig_path,outfit_section,L"FacingPercent",default_facing,15,95);
    int cloth=read_percentage(rig_path,outfit_section,L"ClothPercent",100,0,150);
    outfit.min_facing=.01f*read_percentage(player_outfit,outfit_keys->section[false],
        outfit_keys->key[FACING_PERCENT],facing,15,95);
    outfit.cloth_gain=.01f*read_percentage(player_outfit,outfit_keys->section[false],
        outfit_keys->key[CLOTH_PERCENT],cloth,0,150);
    outfit.basis=bone_index(names,outfit.count,chest_name);
    if (outfit.basis<0) { mis_diag("calibrate: chest bone '%s' not in skin (%d bones)",chest_name,outfit.count); return; }
    outfit.cloth_bone[0]=strcmp(right_name,"none")?bone_index(names,outfit.count,right_name):-1;
    outfit.cloth_bone[1]=strcmp(left_name,"none")?bone_index(names,outfit.count,left_name):-1;
    for (int side=0;side<2;side++) if (outfit.cloth_bone[side]==outfit.basis) outfit.cloth_bone[side]=-1;
    if (outfit.cloth_bone[0]==outfit.cloth_bone[1]) outfit.cloth_bone[0]=outfit.cloth_bone[1]=-1;
    TouchVec chest=bind_origin(inverse+outfit.basis);
    outfit.chest_low=-.019f;
    outfit.chest_high=.105f;
    outfit.chest_target=.048f;
    // Miku's outfits put a necktie knot below the bust that is 13 cm forward at rib height,
    // so a plain depth search drags both contact patches down into the centre crease. Search
    // the band around this outfit's own breast joints instead. The other supported characters
    // keep the original band until their outfits are re-verified with it.
    if (outfit.identity.character==CHARACTER_MIKU && outfit.cloth_bone[0]>=0 && outfit.cloth_bone[1]>=0) {
        float bust=(bind_origin(inverse+outfit.cloth_bone[0]).y+
                    bind_origin(inverse+outfit.cloth_bone[1]).y)*.5f;
        float offset=bust-chest.y;
        if (offset>.012f && offset<.12f) {
            outfit.chest_low=fmaxf(outfit.chest_low,offset-.035f);
            outfit.chest_high=fminf(.13f,offset+.055f);
            outfit.chest_target=offset;
        }
    }
    for (int i=0;i<n;i++) scan_cloth_mesh(meshes+i*MESH_SIZE,chest);
    mis_diag("calibrate: chest=%s(%d) L=%s(%d) R=%s(%d) meshes=%d anchors %.4f %.4f band %.3f..%.3f target %.3f facing %.2f",
        chest_name,outfit.basis,left_name,outfit.cloth_bone[1],right_name,outfit.cloth_bone[0],n,
        outfit.anchor[0].score,outfit.anchor[1].score,outfit.chest_low,outfit.chest_high,outfit.chest_target,outfit.min_facing);
    TRACE("Outfit %08x anchors %.4f %.4f, joints %d %d, band %.3f..%.3f target %.3f.\n",
          outfit.identity.outer,outfit.anchor[0].score,outfit.anchor[1].score,
          outfit.cloth_bone[0],outfit.cloth_bone[1],outfit.chest_low,outfit.chest_high,
          outfit.chest_target);
}

static void update_surfaces(const Matrix *bones) {
    if (!isfinite(outfit.anchor[0].score) || !isfinite(outfit.anchor[1].score)) return;
    if (!outfit.ready) mis_diag("torso surfaces ready");
    TouchVec basis=rotate(bones+outfit.basis,(TouchVec){1,0,0});
    float radius=clamp(fabsf(outfit.anchor[1].point.x-outfit.anchor[0].point.x)*.37f,.027f,.042f);
    for (int i=0;i<2;i++) {
        const ClothVertex *anchor=&outfit.anchor[i];
        TouchVec point={0},normal={0};
        for (int j=0;j<4;j++) {
            if (anchor->weight[j]<=0.f) continue;
            const Matrix *m=bones+anchor->bone[j];
            TouchVec position=add(rotate(m,anchor->point),(TouchVec){(*m)[0][3],(*m)[1][3],(*m)[2][3]});
            point=add(point,scale(position,anchor->weight[j]));
            normal=add(normal,scale(rotate(m,anchor->normal),anchor->weight[j]));
        }
        normal=unit(normal);
        TouchVec right=unit(sub(basis,scale(normal,dot(basis,normal))));
        outfit.surface[i]=(TouchSurface){point,right,unit(cross(normal,right)),normal,radius,.040f};
    }
    outfit.ready=true;
}

typedef bool (*FindObject)(ObjectCache *, uint32_t);
typedef void *(*GetObjectPart)(ObjectCache *);

static const void *resolve_item(const uint8_t *items,int slot,const void **result_skin) {
    *result_skin=NULL;
    if (!items) return NULL;
    const uint8_t *item=items+slot*ITEM_SIZE;
    uint32_t id=FIELD(uint32_t,item,ITEM_OBJECT);
    const void *skin=FIELD(const void *,item,ITEM_SKIN);
    ObjectCache cache={0};
    if (!skin || id==UINT32_MAX || !NATIVE(FindObject,LOOK_UP_OBJECT)(&cache,id)) return NULL;
    *result_skin=skin;
    return NATIVE(GetObjectPart,GET_OBJECT)(&cache);
}

static TouchVec matrix_point(const Matrix *m, TouchVec p) {
    return add(rotate(m,p),(TouchVec){(*m)[0][3],(*m)[1][3],(*m)[2][3]});
}

static void solve_hinge(TouchVec root, TouchVec goal, TouchVec hint, float a, float b,
                        TouchVec *joint, TouchVec *end) {
    TouchVec line=sub(goal,root), axis=unit(line);
    float d=clamp(sqrtf(dot(line,line)),fabsf(a-b)+.0002f,a+b-.0002f);
    float along=(a*a-b*b+d*d)/(2.f*d);
    TouchVec bend=unit(sub(hint,scale(axis,dot(hint,axis))));
    *joint=add(root,add(scale(axis,along),scale(bend,sqrtf(fmaxf(0.f,a*a-along*along)))));
    *end=add(root,scale(axis,d));
}

static TouchVec prepare_skirt_grip(const Matrix *rest, int (*digits)[3],
                                   TouchVec across, TouchVec thumb, TouchVec inward) {
    /* The index curls around the hem. The opposed thumb meets its pad with both
       segments still flexed and their lengths taken from the original hand. */
    const float index_angles[]={.36f,1.29f,.81f};
    curl_digit(skirt.fingers,&identity,rest,digits[INDEX],across,index_angles);
    const float other_angles[]={.37f,.67f,.40f};
    for (int finger=MIDDLE;finger<=PINKY;finger++)
        curl_digit(skirt.fingers,&identity,rest,digits[finger],across,other_angles);

    int tip_id=digits[INDEX][2];
    TouchVec tip_base=bind_origin(rest+tip_id);
    TouchVec tip_axis=unit(sub(tip_base,bind_origin(rest+digits[INDEX][1])));
    TouchVec index_pad=matrix_point(skirt.fingers+tip_id,add(tip_base,scale(tip_axis,.010f)));
    TouchVec target=add(index_pad,add(scale(inward,-.006f),scale(thumb,.0035f)));
    TouchVec base[4],posed[4];
    float length[3];
    for (int i=0;i<3;i++) base[i]=bind_origin(rest+digits[THUMB][i]);
    base[3]=add(base[2],scale(unit(sub(base[2],base[1])),.013f));
    for (int i=0;i<3;i++) {
        TouchVec span=sub(base[i+1],base[i]);
        length[i]=sqrtf(dot(span,span));
    }
    float bent=sqrtf(length[1]*length[1]+length[2]*length[2]+
                     2.f*length[1]*length[2]*cosf(.36f));
    posed[0]=base[0];
    solve_hinge(posed[0],target,thumb,length[0],bent,&posed[1],&posed[3]);
    solve_hinge(posed[1],posed[3],inward,length[1],length[2],&posed[2],&posed[3]);
    for (int i=0;i<3;i++)
        point_finger(skirt.fingers+digits[THUMB][i],unit(sub(base[i+1],base[i])),
                     unit(sub(posed[i+1],posed[i])),base[i],posed[i]);
    return scale(add(index_pad,posed[3]),.5f);
}

static bool calibrate_skirt_panels(const char *const *names, const Matrix *rest) {
    /* Front and side panels fold towards their own outer edge. Keep the back hanging. */
    static const float lift[]={1.f,1.f,1.f,.89f,.66f,.36f,.16f,.05f,0.f,0.f};
    for (int i=0;i<SKIRT_PANELS;i++) {
        int section=i==0?0:1+(i-1)%9;
        char name[28];
        if (!section) strcpy(name,"j_skirt_f_000_wj");
        else snprintf(name,sizeof(name),"j_skirt_%c_%02d_000_wj",i<=9?'l':'r',section);
        int root=bone_index(names,outfit.count,name);
        strstr(name,"_000_wj")[3]='1';
        int tip=bone_index(names,outfit.count,name);
        if (root<0 || tip<0) return false;
        TouchVec p=bind_origin(rest+root);
        p.y=0.f;
        p.z+=.040f;
        skirt.panel[i].root=root;
        skirt.panel[i].tip=tip;
        skirt.panel[i].radial=unit(p);
        skirt.panel[i].pull=lift[section];
    }
    return true;
}

static void calibrate_skirt_detail(const uint8_t *mesh) {
    if (FIELD(int32_t,mesh,0x14)!=1) return;
    const uint8_t *subset=FIELD(const uint8_t *,mesh,0x18);
    const TouchVec *points=FIELD(const TouchVec *,mesh,0x30);
    const float *weights=FIELD(const float *,mesh,0x80), *indices=FIELD(const float *,mesh,0x88);
    if (!subset || !points || !weights || !indices) return;
    const uint16_t *palette=FIELD(const uint16_t *,subset,0x28);
    int length=FIELD(int32_t,subset,0x20), lo=FIELD(uint16_t,subset,0x68), hi=FIELD(uint16_t,subset,0x6a);
    if (!palette || length<1 || length>outfit.count || lo>hi ||
        hi>=FIELD(int32_t,mesh,0x28) || hi>10000) return;
    /* Bind-space center of the front fabric. Track the corresponding skinned vertex. */
    const TouchVec center={0.f,.866f,.0085f};
    float closest=.025f*.025f;
    for (int j=lo;j<=hi;j++) {
        TouchVec error=sub(points[j],center);
        float distance=dot(error,error);
        if (distance>=closest) continue;
        ClothVertex sample={.point=points[j]};
        if (!read_cloth_vertex(&sample,weights+4*j,indices+4*j,palette,length)) continue;
        skirt.detail_anchor=sample;
        skirt.detail_ready=true;
        closest=distance;
    }
}

static void calibrate_skirt(void) {
    const char *const arm_names[ARM_JOINTS]={
        "n_skata_l_wj_cd_ex","n_skata_b_l_wj_cd_cu_ex","n_skata_c_l_wj_cd_cu_ex","j_kata_l_wj_cu",
        "j_ude_l_wj","n_hiji_l_wj_ex","n_sude_l_wj_ex","n_sude_b_l_wj_ex",
        "n_ste_l_wj_ex","n_sleeve_l_wj_ex","j_sleeve_l_000_wj"
    };
    const char *const hand_names[HAND_JOINTS]={"kl_te_l_wj","n_ste_l_wj_ex","n_sude_b_l_wj_ex"};
    const char *const *names=FIELD(const char *const *,outfit.skin,0x10);
    const void *hand=resolve_item(outfit.identity.items,HAND_SLOT,&skirt.skin);
    const Matrix *skirt_rest=FIELD(const Matrix *,outfit.skin,8);
    if (!hand || !skirt.skin || !names || !skirt_rest || outfit.count!=87 ||
        !calibrate_skirt_panels(names,skirt_rest)) return;
    skirt.count=FIELD(int32_t,skirt.skin,0x20);
    const char *const *fingers=FIELD(const char *const *,skirt.skin,0x10);
    const Matrix *rest=FIELD(const Matrix *,skirt.skin,8);
    if (skirt.count!=36 || !fingers || !rest) return;
    for (int side=0;side<2;side++) {
        for (int j=0;j<ARM_JOINTS;j++) {
            skirt.side[side].arm[j]=hand_bone(names,outfit.count,arm_names[j],side);
            if (skirt.side[side].arm[j]<0) return;
        }
        for (int j=0;j<HAND_JOINTS;j++) {
            skirt.side[side].hand[j]=hand_bone(fingers,skirt.count,hand_names[j],side);
            if (skirt.side[side].hand[j]<0) return;
        }
        int (*digits)[3]=skirt.side[side].fingers;
        for (int i=0;i<DIGIT_COUNT;i++) for (int j=0;j<3;j++) {
            digits[i][j]=hand_bone(fingers,skirt.count,finger_names[i][j],side);
            if (digits[i][j]<0) return;
        }
        TouchVec palm=bind_origin(rest+skirt.side[side].hand[PALM_JOINT]);
        TouchVec forward=unit(sub(bind_origin(rest+digits[MIDDLE][2]),palm));
        TouchVec span=sub(bind_origin(rest+digits[INDEX][0]),bind_origin(rest+digits[PINKY][0]));
        TouchVec thumb=unit(sub(span,scale(forward,dot(span,forward))));
        TouchVec across=scale(thumb,side?1.f:-1.f);
        TouchVec inward=scale(cross(forward,across),-1.f);
        skirt.side[side].forward=forward;
        skirt.side[side].across=across;
        skirt.side[side].pinch=prepare_skirt_grip(rest,digits,across,thumb,inward);
        const float soft_palm[]={.075f,.18f,.10f};
        const float soft_thumb[]={.08f,.12f,.08f};
        for (int finger=0;finger<DIGIT_COUNT;finger++)
            curl_digit(skirt.open_fingers,&identity,rest,digits[finger],across,
                       finger==THUMB?soft_thumb:soft_palm);
    }

    int count=FIELD(int32_t,outfit.object,0x18);
    const uint8_t *mesh=FIELD(const uint8_t *,outfit.object,0x20);
    if (!mesh || count<1 || count>MAX_MESHES) return;
    const uint8_t *hem=NULL;
    for (int i=0;i<count;i++,mesh+=MESH_SIZE) {
        const char *name=(const char *)mesh+MESH_NAME;
        if (strcmp(name,"skirt_MZ")==0) hem=mesh;
        if (strcmp(name,"shorts")==0) calibrate_skirt_detail(mesh);
    }
    if (!hem || FIELD(int32_t,hem,0x14)!=1) return;
    mesh=hem;
    const uint8_t *sub=FIELD(const uint8_t *,mesh,0x18);
    const TouchVec *points=FIELD(const TouchVec *,mesh,0x30);
    const float *weights=FIELD(const float *,mesh,0x80), *indices=FIELD(const float *,mesh,0x88);
    if (!sub || !points || !weights || !indices) return;
    const uint16_t *palette=FIELD(const uint16_t *,sub,0x28);
    int length=FIELD(int32_t,sub,0x20), lo=FIELD(uint16_t,sub,0x68), hi=FIELD(uint16_t,sub,0x6a);
    if (!palette || length<1 || length>outfit.count || lo>hi ||
        hi>=FIELD(int32_t,mesh,0x28) || hi>10000) return;

    /* Sample the pink hem trim from the stock mesh. The separate belt tail shares this mesh. */
    static const float positions[SKIRT_HEM_POINTS]={-.163f,-.103f,-.041f,0.f,.041f,.103f,.163f};
    for (int i=0;i<SKIRT_HEM_POINTS;i++) {
        float best=INFINITY;
        for (int j=lo;j<=hi;j++) {
            TouchVec point=points[j];
            if (!(point.y>.785f && point.y<.817f && point.z>.047f)) continue;
            ClothVertex candidate={.point=point};
            if (!read_cloth_vertex(&candidate,weights+4*j,indices+4*j,palette,length)) continue;
            const char *primary=names[candidate.bone[0]];
            if (!primary || !starts(primary,"j_skirt_")) continue;
            float score=fabsf(point.x-positions[i])+1.5f*fabsf(point.y-(.792f+.067f*fabsf(point.x)));
            if (score<best) { best=score; skirt.hem[i]=candidate; }
        }
        if (best>.025f) return;
    }
    skirt.hand=hand;
    skirt.calibrated=true;
}

static TouchVec cloth_point(const ClothVertex *vertex,const Matrix *bones) {
    TouchVec p={0};
    for (int j=0;j<4;j++)
        if (vertex->weight[j]>0.f)
            p=add(p,scale(matrix_point(bones+vertex->bone[j],vertex->point),vertex->weight[j]));
    return p;
}

static float smooth(float t) {
    t=clamp(t,0.f,1.f);
    return t*t*(3.f-2.f*t);
}

static TouchVec mix_vec(TouchVec a, TouchVec b, float t) { return add(a,scale(sub(b,a),t)); }

static void orient_palm(Matrix *placed, TouchVec forward, TouchVec across,
                        TouchVec direction, TouchVec dorsal) {
    dorsal=unit(sub(dorsal,scale(direction,dot(dorsal,direction))));
    const TouchVec src[]={forward,across,cross(forward,across)};
    const TouchVec dst[]={direction,cross(dorsal,direction),dorsal};
    memset(placed,0,sizeof(Matrix));
    for (int i=0;i<3;i++) {
        (*placed)[0][0]+=dst[i].x*src[i].x; (*placed)[0][1]+=dst[i].x*src[i].y; (*placed)[0][2]+=dst[i].x*src[i].z;
        (*placed)[1][0]+=dst[i].y*src[i].x; (*placed)[1][1]+=dst[i].y*src[i].y; (*placed)[1][2]+=dst[i].y*src[i].z;
        (*placed)[2][0]+=dst[i].z*src[i].x; (*placed)[2][1]+=dst[i].z*src[i].y; (*placed)[2][2]+=dst[i].z*src[i].z;
    }
    (*placed)[3][3]=1.f;
}

static void place_skirt_arm(Matrix *output, const Matrix *source, const Matrix *rest,
                           int side, TouchVec contact, TouchVec out, TouchVec front,
                           float reach, float lift, float brush) {
    int *arm=skirt.side[side].arm;
    TouchVec joint[3];
    const int hinges[]={SHOULDER,ELBOW,WRIST};
    for (int i=0;i<3;i++) joint[i]=matrix_point(source+arm[hinges[i]],bind_origin(rest+arm[hinges[i]]));

    const Matrix *hand_rest=FIELD(const Matrix *,skirt.skin,8);
    TouchVec palm=bind_origin(hand_rest+skirt.side[side].hand[PALM_JOINT]);
    const TouchVec forward=skirt.side[side].forward, across=skirt.side[side].across;
    TouchVec down=unit(add(scale(out,-.30f),(TouchVec){0,-.94f,0}));
    TouchVec raised=unit(add(add(scale(out,-.65f),scale(front,.72f)),(TouchVec){0,-.24f,0}));
    TouchVec direction=unit(mix_vec(down,raised,lift));
    TouchVec raised_dorsal=unit(add(scale(out,.35f),(TouchVec){0,.85f,0}));
    TouchVec dorsal=unit(mix_vec(front,raised_dorsal,lift));
    Matrix *placed=&skirt.side[side].palm;
    TouchVec upper=sub(joint[1],joint[0]), lower=sub(joint[2],joint[1]);
    float a=sqrtf(dot(upper,upper)), b=sqrtf(dot(lower,lower));
    TouchVec hint=add(add(scale(out,.62f),scale(front,-1.f)),(TouchVec){0,-.22f,0});
    TouchVec native_axis=unit(sub(joint[2],joint[0]));
    TouchVec natural=unit(sub(upper,scale(native_axis,dot(upper,native_axis))));
    TouchVec bend=mix_vec(natural,hint,reach);
    TouchVec aim=direction, elbow, wrist;
    TouchVec palm_contact=add(scale(forward,.054f),scale(cross(forward,across),-.011f));
    TouchVec anchor=mix_vec(sub(skirt.side[side].pinch,palm),palm_contact,brush);
    for (int pass=0;pass<4;pass++) {
        orient_palm(placed,forward,across,aim,dorsal);
        TouchVec goal=mix_vec(joint[2],sub(contact,rotate(placed,anchor)),reach);
        solve_hinge(joint[0],goal,bend,a,b,&elbow,&wrist);
        if (pass==3) break;
        /* Keep the wrist close to the forearm axis while placing the grip on the hem. */
        TouchVec fore=unit(sub(wrist,elbow));
        TouchVec lateral=unit(sub(direction,scale(fore,dot(fore,direction))));
        float angle=acosf(clamp(dot(fore,direction),-1.f,1.f));
        angle=fminf(angle,.45f);
        aim=unit(add(scale(fore,cosf(angle)),scale(lateral,sinf(angle))));
    }

    Matrix raising;
    point_finger(&raising,unit(upper),unit(sub(elbow,joint[0])),joint[0],joint[0]);
    Matrix forearm;
    point_finger(&forearm,unit(lower),unit(sub(wrist,elbow)),joint[1],elbow);
    /* j_kata also weights the upper side of the sleeve at the elbow. Move it with n_skata. */
    for (int i=SHOULDER;i<=UPPER_SLEEVE;i++) multiply(output+arm[i],&raising,source+arm[i]);
    for (int i=ELBOW;i<=CUFF_TIP;i++) multiply(output+arm[i],&forearm,source+arm[i]);
    Matrix elbow_fold;
    TouchVec rest_fold=unit(add(unit(upper),unit(lower)));
    TouchVec bent_fold=unit(add(unit(sub(elbow,joint[0])),unit(sub(wrist,elbow))));
    point_finger(&elbow_fold,rest_fold,bent_fold,joint[1],elbow);
    multiply(output+arm[ELBOW_FOLD],&elbow_fold,source+arm[ELBOW_FOLD]);
    const Matrix *old=output+arm[WRIST];
    TouchVec palm_aim=unit(mix_vec(unit(rotate(old,forward)),aim,reach));
    TouchVec palm_dorsal=unit(mix_vec(unit(rotate(old,cross(forward,across))),dorsal,reach));
    orient_palm(placed,forward,across,palm_aim,palm_dorsal);
    translate(placed,sub(wrist,rotate(placed,palm)));
    memcpy(output+arm[WRIST],placed,sizeof(Matrix));
}

static const Matrix *move_skirt(const Matrix *source) {
    if (!skirt.calibrated) return source;
    for (int i=0;i<SKIRT_HEM_POINTS;i++) skirt.original[i]=cloth_point(skirt.hem+i,source);
    if (skirt.detail_ready) skirt.detail_point=cloth_point(&skirt.detail_anchor,source);
    skirt.visible=true;
    skirt.hands_ready=false;
    float release=request.skirt_release;
    if (release>0.f && !skirt.releasing) {
        skirt.release_points[0]=skirt.current[SKIRT_POSITIVE_GRIP];
        skirt.release_points[1]=skirt.current[SKIRT_NEGATIVE_GRIP];
    }
    skirt.releasing=release>0.f;
    if (request.skirt_time<=0.f) {
        memcpy(skirt.current,skirt.original,sizeof(skirt.original));
        return source;
    }
    const Matrix *rest=FIELD(const Matrix *,outfit.skin,8);
    Matrix *output=skirt_pose[pose_buffer];
    memcpy(output,source,outfit.count*sizeof(Matrix));
    float lift=smooth((request.skirt_time-.30f)/.64f);
    float reach=smooth(request.skirt_time/.32f);
    float brush=smooth((release-.21f)/.40f);
    float return_to_idle=smooth((release-1.02f)/.25f);
    float opening=smooth((release-.016f)/.12f);
    TouchVec horizontal=sub(skirt.original[6],skirt.original[0]);
    horizontal.y=0.f;
    TouchVec right=unit(horizontal), front=cross(right,(TouchVec){0,1,0});
    for (int i=0;i<SKIRT_PANELS;i++) {
        int root=skirt.panel[i].root, tip=skirt.panel[i].tip;
        float amount=lift*skirt.panel[i].pull;
        if (amount<=0.f) continue;
        static const float drag_weight[]={.12f,.63f,1.f,.77f,.40f,.18f,.06f,0.f,0.f,0.f};
        int section=i==0?0:1+(i-1)%9;
        TouchVec offset=i==0?add(request.skirt_drag[0],request.skirt_drag[1]):
            request.skirt_drag[i<=9?1:0];
        offset=scale(offset,drag_weight[section]*lift);
        TouchVec radial=add(scale(right,skirt.panel[i].radial.x),scale(front,skirt.panel[i].radial.z));
        TouchVec tangent=cross(radial,(TouchVec){0,1,0});
        TouchVec pivot=matrix_point(source+root,bind_origin(rest+root));
        Matrix deformation;
        memcpy(deformation,identity,sizeof(Matrix));
        rotation_around(&deformation,tangent,pivot,.24f*amount);
        translate(&deformation,add(matrix_point(&deformation,(TouchVec){0}),scale(offset,.08f)));
        multiply(output+root,&deformation,source+root);
        memcpy(deformation,identity,sizeof(Matrix));
        rotation_around(&deformation,tangent,pivot,1.24f*amount);
        TouchVec gather=add(scale(radial,-.050f*amount),(TouchVec){0,.028f*amount,0});
        translate(&deformation,add(matrix_point(&deformation,(TouchVec){0}),add(gather,offset)));
        multiply(output+tip,&deformation,source+tip);
    }
    for (int i=0;i<SKIRT_HEM_POINTS;i++) skirt.current[i]=cloth_point(skirt.hem+i,output);
    for (int side=0;side<2;side++) {
        int grip=side?SKIRT_NEGATIVE_GRIP:SKIRT_POSITIVE_GRIP;
        TouchVec out=scale(right,side?-1.f:1.f);
        TouchVec contact=skirt.current[grip];
        if (release>0.f) {
            TouchVec clearance=add(scale(out,.018f),scale(front,.037f));
            contact=add(skirt.release_points[side],scale(clearance,opening));
            /* Follow the stock skirt panel from its upper pleat to the lower trim. */
            int root=skirt.panel[side?SKIRT_PANELS/2+2:2].root;
            TouchVec upper=matrix_point(source+root,bind_origin(rest+root));
            float stroke=smooth((release-.60f)/.40f);
            TouchVec along=mix_vec(upper,skirt.original[grip],.19f+.71f*stroke);
            TouchVec surface=add(along,add(scale(out,.025f),scale(front,.029f)));
            contact=mix_vec(contact,surface,brush);
        }
        place_skirt_arm(output,source,rest,side,contact,out,front,
                        fmaxf(reach,brush)*(1.f-return_to_idle),lift,brush);
    }
    skirt.grip=release>0.f?1.f-opening:1.f;
    skirt.hand_pose_weight=release>0.f?
        (1.f-return_to_idle):smooth((request.skirt_time-.14f)/.25f);
    skirt.hands_ready=true;
    return output;
}

static void inverse_rigid(Matrix *inverse, const Matrix *matrix) {
    memcpy(inverse,identity,sizeof(Matrix));
    for (int r=0;r<3;r++) for (int c=0;c<3;c++) (*inverse)[r][c]=(*matrix)[c][r];
    translate(inverse,rotate(inverse,scale(matrix_point(matrix,(TouchVec){0}),-1.f)));
}

static TouchVec column(const Matrix *m, int i) {
    return (TouchVec){(*m)[0][i],(*m)[1][i],(*m)[2][i]};
}

static void blend_grip_digit(Matrix *output, const Matrix *source, const Matrix *rest,
                             const Matrix *palm_motion, const Matrix *palm, const int index[3]) {
    TouchVec center={0};
    for (int j=0;j<3;j++) {
        int bone=index[j];
        Matrix target, opened, natural;
        multiply(&target,palm,skirt.fingers+bone);
        if (skirt.grip>=1.f && skirt.hand_pose_weight>=1.f) {
            memcpy(output+bone,&target,sizeof(Matrix));
            continue;
        }
        multiply(&natural,palm_motion,source+bone);
        multiply(&opened,palm,skirt.open_fingers+bone);
        TouchVec hinge=bind_origin(rest+bone);
        float weight=skirt.hand_pose_weight;
        if (j==0) center=mix_vec(matrix_point(&natural,hinge),
            mix_vec(matrix_point(&opened,hinge),matrix_point(&target,hinge),skirt.grip),weight);
        TouchVec x=unit(mix_vec(column(&natural,0),
            mix_vec(column(&opened,0),column(&target,0),skirt.grip),weight));
        TouchVec y=mix_vec(column(&natural,1),
            mix_vec(column(&opened,1),column(&target,1),skirt.grip),weight);
        TouchVec z=unit(cross(x,y));
        y=cross(z,x);
        Matrix blended={{x.x,y.x,z.x,0},{x.y,y.y,z.y,0},{x.z,y.z,z.z,0},{0,0,0,1}};
        translate(&blended,sub(center,rotate(&blended,hinge)));
        memcpy(output+bone,&blended,sizeof(Matrix));
        if (j<2) center=matrix_point(&blended,bind_origin(rest+index[j+1]));
    }
}

static const Matrix *move_skirt_hands(const Matrix *source) {
    if (!skirt.hands_ready) return source;
    const Matrix *rest=FIELD(const Matrix *,skirt.skin,8);
    const Matrix *body=skirt_pose[pose_buffer];
    Matrix *output=skirt_hands[pose_buffer];
    memcpy(output,source,skirt.count*sizeof(Matrix));
    for (int side=0;side<2;side++) {
        int *joints=skirt.side[side].hand, (*fingers)[3]=skirt.side[side].fingers;
        const Matrix *palm=&skirt.side[side].palm;
        const int *arm=skirt.side[side].arm;
        Matrix inverse, palm_motion;
        inverse_rigid(&inverse,source+joints[PALM_JOINT]);
        multiply(&palm_motion,palm,&inverse);
        memcpy(output+joints[PALM_JOINT],palm,sizeof(Matrix));
        /* The stock hand and arm share these seam weights and bind coordinates. */
        memcpy(output+joints[PALM_BASE],body+arm[WRIST],sizeof(Matrix));
        memcpy(output+joints[PALM_FOREARM],body+arm[LOWER_B],sizeof(Matrix));
        for (int finger=0;finger<DIGIT_COUNT;finger++)
            blend_grip_digit(output,source,rest,&palm_motion,palm,fingers[finger]);
    }
    return output;
}

static void resolve_preview(void) {
    OutfitIdentity identity=outfit_identity(request.actor);
    const uint8_t *items=identity.items;
    head_object=resolve_item(items,HEAD_SLOT,&head_skin);
    const void *skin=NULL, *object=NULL;
    if (head_object && settings_character(identity.character,false)) object=resolve_item(items,OUTER_SLOT,&skin);
    if (object==outfit.object && skin==outfit.skin && request.actor==outfit.actor &&
        same_outfit(&identity,&outfit.identity)) return;
    face_rig.skin=NULL;
    memset(&outfit,0,sizeof(outfit));
    memset(&skirt,0,sizeof(skirt));
    outfit.actor=request.actor;
    outfit.identity=identity;
    outfit.object=object;
    outfit.skin=skin;
    mis_diag("resolve_preview: char=%d head_obj=%p outer=%08lX outer_obj=%p skin=%p",(int)identity.character,head_object,
        (unsigned long)identity.outer,object,skin);
    if (object && skin) {
        calibrate_outfit();
        if (stock_skirt(&identity)) calibrate_skirt();
    }
}

static void load_stock_hand(void) {
    typedef int (*RequestSet)(int,int);
    typedef bool (*WaitSet)(int);
    typedef void *(*GetTextures)(ObjectCache *,int);
    if (stock_hand.object) return;
    if (!stock_hand.requested) {
        int result=NATIVE(RequestSet,REQUEST_OBJECT_SET)(STOCK_HAND_SET,-1);
        stock_hand.requested=result>=0;
        TRACE("Requested the native hand object set (%d).\n",result);
        if (!stock_hand.requested) return;
    }
    if (NATIVE(WaitSet,WAIT_FOR_OBJECT_SET)(STOCK_HAND_SET)) return;
    ObjectCache cache={0};
    if (!NATIVE(FindObject,LOOK_UP_OBJECT)(&cache,STOCK_HAND_OBJECT) || !cache.set || cache.index<0) return;
    const void *set=FIELD(const void *,cache.set,0x38);
    const void *const *skins=set ? FIELD(const void *const *,set,0x18) : NULL;
    if (!skins || cache.index>=FIELD(int32_t,set,4) || !skins[cache.index]) return;
    stock_hand.vertices=NATIVE(GetObjectPart,GET_VERTEX_BUFFERS)(&cache);
    stock_hand.indices=NATIVE(GetObjectPart,GET_INDEX_BUFFERS)(&cache);
    stock_hand.textures=NATIVE(GetTextures,GET_TEXTURES)(&cache,-1);
    if (!stock_hand.vertices || !stock_hand.indices || !stock_hand.textures) return;
    stock_hand.skin=skins[cache.index];
    stock_hand.object=NATIVE(GetObjectPart,GET_OBJECT)(&cache);
    if (!stock_hand.object) return;
    const uint8_t *meshes=FIELD(const uint8_t *,stock_hand.object,0x20);
    int mesh_count=FIELD(int32_t,stock_hand.object,0x18);
    for (int i=0;meshes && i<mesh_count && i<MAX_MESHES;i++) {
        const uint8_t *mesh=meshes+i*MESH_SIZE;
        if (_strnicmp((const char *)mesh+MESH_NAME,"nail",4)!=0) continue;
        const TouchVec *positions=FIELD(const TouchVec *,mesh,0x30);
        const TouchVec *normals=FIELD(const TouchVec *,mesh,0x38);
        int count=FIELD(int32_t,mesh,0x28);
        for (int j=0;positions && normals && j<count && j<12000;j++) {
            int side=positions[j].x<0.f;
            stock_hand.nail_normal[side]=add(stock_hand.nail_normal[side],normals[j]);
        }
    }
    for (int i=0;i<2;i++) stock_hand.nail_normal[i]=unit(stock_hand.nail_normal[i]);
    TRACE("Stock hand ready: %p.\n",stock_hand.object);
}

/* ---- probe (runtime subdivision groundwork): dump mesh / submesh / index data layout once ---- */
static const uint8_t *probe_mesh_ptr; static bool probe_layout_pending;
static void probe_hex(const char *what, const void *p, int bytes) {
    if (!p || IsBadReadPtr(p,bytes)) { mis_diag("probe %s %p: unreadable",what,p); return; }
    const uint32_t *d=(const uint32_t *)p;
    for (int o=0;o<bytes/4;o+=8) {
        char line[160]; int n=0;
        for (int k=0;k<8 && o+k<bytes/4;k++) n+=snprintf(line+n,sizeof(line)-n,"%08x ",d[o+k]);
        mis_diag("probe %s +%03x: %s",what,o*4,line);
    }
}
static void __attribute__((unused)) probe_mesh(const void *object, const VertexBuffer *vertices, const void *indices, int mi, int vertex) {
    static const void *done[16]; static int done_n;
    const uint8_t *mesh=FIELD(const uint8_t *,object,0x20)+mi*MESH_SIZE;
    for (int i=0;i<done_n;i++) if (done[i]==mesh) return;
    if (done_n<16) done[done_n++]=mesh;
    mis_diag("probe: object %p mesh %d '%.32s' vertex %d, vertices %p indices %p",object,mi,(const char *)mesh+MESH_NAME,vertex,(const void*)vertices,indices);
    probe_hex("object",object,0x60);
    probe_hex("mesh",mesh,MESH_SIZE);
    int subsets=FIELD(int32_t,mesh,0x14);
    const uint8_t *sub=FIELD(const uint8_t *,mesh,0x18);
    mis_diag("probe: %d submeshes",subsets);
    for (int k=0;sub && k<subsets && k<64;k++,sub+=SUBMESH_SIZE) {
        unsigned lo=FIELD(uint16_t,sub,0x68), hi=FIELD(uint16_t,sub,0x6a);
        if (vertex>=0 && ((unsigned)vertex<lo || (unsigned)vertex>hi) && k>0) continue;
        char tag[32]; snprintf(tag,sizeof(tag),"submesh %d",k);
        probe_hex(tag,sub,SUBMESH_SIZE);
        for (int o=0;o<SUBMESH_SIZE;o+=8) {            /* pointers in the submesh: show what they hold */
            uint64_t q=FIELD(uint64_t,sub,o);
            if (q<0x10000 || q>0x7fffffffffffULL || (q&1)) continue;
            char t2[48]; snprintf(t2,sizeof(t2),"submesh %d ptr@%02x",k,o);
            probe_hex(t2,(const void *)q,0x20);
        }
    }
    probe_hex("vertices[mi]",vertices+mi,sizeof(VertexBuffer));
    if (indices) {
        probe_hex("indices",indices,0x40);
        probe_hex("indices[mi]?",(const uint8_t *)indices+mi*sizeof(VertexBuffer),sizeof(VertexBuffer));
        const void *ib=*(const void *const *)((const uint8_t *)indices+mi*sizeof(VertexBuffer));
        if (ib && !IsBadReadPtr(ib,0x30)) {
            probe_hex("ib wrapper?",ib,0x30);
            ID3D11Buffer *b=FIELD(ID3D11Buffer *,ib,0x18);
            if (b && !IsBadReadPtr(b,8)) {
                D3D11_BUFFER_DESC d; ID3D11Buffer_GetDesc(b,&d);
                mis_diag("probe: ib d3d buffer %p bytes %u usage %d bind 0x%x",(void*)b,d.ByteWidth,(int)d.Usage,d.BindFlags);
            }
        }
    }
    probe_mesh_ptr=mesh; probe_layout_pending=true;
}
/* after the vertex buffer copy: where each CPU attribute array sits inside the GPU vertex */
static void probe_vertex_layout(const MeshPatch *patch) {
    if (!probe_layout_pending || !probe_mesh_ptr) return;
    probe_layout_pending=false;
    static const char *const names[12]={"pos","normal","tangent","binormal","uv0","uv1","uv2","uv3","color0","color1","weight","index"};
    static const int dims[12]={3,3,4,3,2,2,2,2,4,4,4,4};
    mis_diag("probe: vertex stride %u",patch->stride);
    for (int a=0;a<12;a++) {
        const float *arr=FIELD(const float *,probe_mesh_ptr,0x30+8*a);
        if (!arr) continue;
        int found=-1;
        for (UINT off=0;off+4*dims[a]<=patch->stride && found<0;off+=4) {
            bool ok=true;
            for (UINT v=0;v<patch->count && v<64 && ok;v+=7) {
                const float *g=(const float *)(patch->original+v*patch->stride+off);
                for (int c=0;c<dims[a] && ok;c++) ok=fabsf(g[c]-arr[v*dims[a]+c])<1e-5f;
            }
            if (ok) found=(int)off;
        }
        mis_diag("probe: attribute %-8s cpu %p -> gpu offset %d (float%d)",names[a],(const void*)arr,found,dims[a]);
    }
    probe_hex("gpu vertex 0",patch->original,(int)patch->stride);
}

static void record_mesh_patch_limit(MeshPatch *patch, const void *object,
                              const VertexBuffer *vertices, int i, int limit) {
    const uint8_t *meshes = FIELD(const uint8_t *,object,0x20);
    if (!meshes || patch->received) return;
    const uint8_t *mesh=meshes+i*MESH_SIZE;
    const VertexBuffer *vb=vertices+i;
    if (vb->index>=vb->count || vb->index>=3 || !vb->buffers[vb->index]) return;
    const void *wrapper=vb->buffers[vb->index];
    ID3D11Buffer *source=FIELD(ID3D11Buffer *,wrapper,0x18);
    int n=FIELD(int32_t,mesh,0x28);
    UINT stride=FIELD(uint32_t,mesh,0x24);
    const TouchVec *positions=FIELD(const TouchVec *,mesh,0x30);
    if (!source || !positions || n<16 || n>limit || stride<24 || stride>160 || vb->size!=(int)(stride*n)) return;
    ID3D11Buffer_AddRef(source);
    patch->object=object; patch->original_wrapper=wrapper; patch->source=source; patch->positions=positions;
    patch->offset=vb->offset; patch->bytes=(UINT)vb->size; patch->stride=stride; patch->count=(UINT)n;
    patch->mesh=(UINT)i; patch->received=true;
}

static void record_mesh_patch(MeshPatch *patch, const void *object, const VertexBuffer *vertices, int i) {
    record_mesh_patch_limit(patch,object,vertices,i,12000);
}

static void record_face(const void *object, const VertexBuffer *vertices, int mesh_count) {
    const uint8_t *meshes=FIELD(const uint8_t *,object,0x20);
    if (!meshes || face.received) return;
    for (int i=0;i<mesh_count;i++) {
        const char *name=(const char *)(meshes+i*MESH_SIZE+MESH_NAME);
        if (_strnicmp(name,"face_",5)!=0 && _strnicmp(name,"face",5)!=0) continue;
        record_mesh_patch(&face,object,vertices,i);
        if (face.received) return;
    }
}

static const VertexBuffer *patched_vertices(const MeshPatch *patch, const VertexBuffer *source,
                                             VertexBuffer *substitute, const void *object, int n) {
    if (!patch->ready || !patch->changed || patch->object!=object || patch->mesh>=(UINT)n ||
        source[patch->mesh].index>=3 ||
        source[patch->mesh].buffers[source[patch->mesh].index]!=patch->original_wrapper) return source;
    memcpy(substitute,source,n*sizeof(*substitute));
    substitute[patch->mesh]=(VertexBuffer){{patch->replacement,NULL,NULL},(int32_t)patch->bytes,0,NULL,1,0};
    return substitute;
}


/* ---------------------------------------------------------------------------
   Local change: generic physics-chain drag (hair, ribbons, skirt panels).
   Osage joints are named j_<chain>_NNN_wj or j_<chain>_NNNwj (NNN = 3-digit index from the
   root). Every skinned draw of the target actor records those joints' world positions (from the
   un-modified skinning matrices: world = M * bind_origin), and when a drag is active the joints of
   the dragged chain are rotated about the chain pivot before the draw is submitted. Render-time
   only, so it also works while the scene is frozen; physics is not affected.
   --------------------------------------------------------------------------- */
enum { MAX_CHAINS=256, MAX_CHAIN_JOINTS=1024, MAX_ACTOR_ITEMS=31, MAX_SKIN_CACHE=24, CHAIN_POSE_SLOTS=160 };
static char chain_names[MAX_CHAINS][40];
static int chain_count;
static struct { const void *skin; int count; int16_t chain[MAX_BONES], index[MAX_BONES]; } skin_cache[MAX_SKIN_CACHE];
static int skin_cache_next;
static struct { const void *object, *skin; } actor_items[MAX_ACTOR_ITEMS];
static int actor_item_count;
static NativeChainJoint chain_joints[2][MAX_CHAIN_JOINTS];
static int chain_joint_count[2];
static unsigned chain_write;
static Matrix chain_pose[2][CHAIN_POSE_SLOTS][MAX_BONES];
static int chain_pose_used;

static bool excluded_chain(const char *key) {
    (void)key;
    return false;   /* breast chains (opai) are recorded; the mouse skips them, VR grabs them */
}

static int chain_id(const char *key) {
    for (int i=0;i<chain_count;i++) if (strcmp(chain_names[i],key)==0) return i;
    if (chain_count>=MAX_CHAINS) return -1;
    lstrcpynA(chain_names[chain_count],key,sizeof(chain_names[0]));
    return chain_count++;
}

const char *native_touch_chain_name(int chain) {
    return chain>=0 && chain<chain_count?chain_names[chain]:"?";
}

/* "j_skirt_l_01_000_wj" -> key "skirt_l_01", index 0; "j_opai_l_000wj" -> "opai_l", 0 */
static bool parse_chain_joint(const char *name, char key[40], int *index) {
    if (!name || name[0]!='j' || name[1]!='_') return false;
    size_t n=strlen(name);
    if (n<9 || strcmp(name+n-2,"wj")!=0) return false;
    size_t end=n-2;
    if (name[end-1]=='_') end--;
    if (end<6 || !isdigit((unsigned char)name[end-1]) || !isdigit((unsigned char)name[end-2]) ||
        !isdigit((unsigned char)name[end-3]) || name[end-4]!='_') return false;
    size_t key_len=end-4-2;
    if (key_len<1 || key_len>=40) return false;
    memcpy(key,name+2,key_len);
    key[key_len]=0;
    *index=(name[end-3]-'0')*100+(name[end-2]-'0')*10+(name[end-1]-'0');
    return !excluded_chain(key);
}

static int skin_chains(const void *skin) {
    for (int i=0;i<MAX_SKIN_CACHE;i++) if (skin_cache[i].skin==skin) return i;
    int n=FIELD(int32_t,skin,0x20);
    const char *const *names=FIELD(const char *const *,skin,0x10);
    if (n<1 || n>MAX_BONES || !names) return -1;
    int slot=skin_cache_next;
    skin_cache_next=(skin_cache_next+1)%MAX_SKIN_CACHE;
    skin_cache[slot].skin=skin;
    skin_cache[slot].count=n;
    int found=0;
    for (int i=0;i<n;i++) {
        char key[40]; int index;
        skin_cache[slot].chain[i]=-1;
        skin_cache[slot].index[i]=0;
        if (parse_chain_joint(names[i],key,&index)) {
            int id=chain_id(key);
            if (id>=0) { skin_cache[slot].chain[i]=(int16_t)id; skin_cache[slot].index[i]=(int16_t)index; found++; }
        }
    }
    mis_diag("chain: skin %p has %d bones, %d chain joints",skin,n,found);
    return slot;
}

/* ---- probe: costume skin ex data (parent relations of the extra bones) ---- */
static const char *probe_str(const void *p) {
    static char buf[4][64]; static int k;
    if (!p || (uintptr_t)p<0x10000 || (uintptr_t)p>0x7fffffffffffULL || IsBadReadPtr(p,4)) return NULL;
    const char *c=(const char *)p; int n=0;
    while (n<60 && !IsBadReadPtr(c+n,1) && c[n] && c[n]>=0x20 && c[n]<0x7f) n++;
    if (n<3 || (!IsBadReadPtr(c+n,1) && c[n]!=0)) return NULL;
    char *b=buf[k++&3]; memcpy(b,c,n); b[n]=0; return b;
}
static void probe_qwords(const char *what, const void *p, int bytes) {
    if (!p || IsBadReadPtr(p,bytes)) { mis_diag("exprobe %s %p unreadable",what,p); return; }
    for (int o=0;o<bytes;o+=8) {
        uint64_t q=*(const uint64_t *)((const uint8_t *)p+o);
        const char *str=probe_str((const void *)q);
        float f0=*(const float *)((const uint8_t *)p+o), f1=*(const float *)((const uint8_t *)p+o+4);
        mis_diag("exprobe %s +%03x: %016llx  i(%d,%d) f(%.4g,%.4g)%s%s",what,o,(unsigned long long)q,(int)(uint32_t)q,(int)(q>>32),f0,f1,
            str?"  str=":"",str?str:"");
    }
}
static void __attribute__((unused)) probe_skin_ex(const void *skin) {
    static const void *done[32]; static int nd;
    for (int i=0;i<nd;i++) if (done[i]==skin) return;
    if (nd<32) done[nd++]=skin;
    int n=FIELD(int32_t,skin,0x20);
    mis_diag("exprobe ===== skin %p (%d bones)",skin,n);
    probe_qwords("skin",skin,0x40);
    const void *ex=FIELD(const void *,skin,0x18);
    if (!ex || IsBadReadPtr(ex,0x80)) { mis_diag("exprobe no ex data"); return; }
    probe_qwords("ex",ex,0x80);
    /* every pointer field of ex: first 0x40 bytes, as qwords + strings */
    for (int o=0;o<0x80;o+=8) {
        const void *q=FIELD(const void *,ex,o);
        if (!q || (uintptr_t)q<0x10000 || (uintptr_t)q>0x7fffffffffffULL || IsBadReadPtr(q,0x40) || probe_str(q)) continue;
        char tag[24]; snprintf(tag,sizeof(tag),"ex@%02x",o);
        probe_qwords(tag,q,0x60);
        /* if it looks like an array of pointers/records, follow the first few pointers one level */
        for (int j=0;j<0x60;j+=8) {
            const void *r=FIELD(const void *,q,j);
            if (!r || (uintptr_t)r<0x10000 || (uintptr_t)r>0x7fffffffffffULL || IsBadReadPtr(r,0x50) || probe_str(r)) continue;
            char t2[32]; snprintf(t2,sizeof(t2),"ex@%02x[%02x]",o,j);
            probe_qwords(t2,r,0x50);
        }
    }
}

static void collect_actor_items(void) {
    actor_item_count=0;
    const uint8_t *items=outfit_items(request.actor);
    if (!items) return;
    for (int slot=0;slot<MAX_ACTOR_ITEMS;slot++) {
        const void *skin=NULL;
        const void *object=resolve_item(items,slot,&skin);
        if (!object || !skin) continue;
        actor_items[actor_item_count].object=object;
        actor_items[actor_item_count].skin=skin;
        actor_item_count++;
    }
    if (outfit.object && outfit.skin && actor_item_count<MAX_ACTOR_ITEMS) {   /* the outfit body, if a slot lookup missed it */
        int k=0; while (k<actor_item_count && actor_items[k].object!=outfit.object) k++;
        if (k==actor_item_count) { actor_items[k].object=outfit.object; actor_items[k].skin=outfit.skin; actor_item_count++; }
    }
    static const void *last_sig[MAX_ACTOR_ITEMS*2]; static int last_n=-1;
    bool changed=last_n!=actor_item_count;
    for (int k=0;k<actor_item_count && !changed;k++) changed=last_sig[k*2]!=actor_items[k].object || last_sig[k*2+1]!=actor_items[k].skin;
    if (changed) {
        last_n=actor_item_count;
        char line[900]; int w=0;
        for (int k=0;k<actor_item_count && w<860;k++) {
            last_sig[k*2]=actor_items[k].object; last_sig[k*2+1]=actor_items[k].skin;
            w+=snprintf(line+w,sizeof(line)-w,"%p/%p(%d) ",actor_items[k].object,actor_items[k].skin,FIELD(int32_t,actor_items[k].skin,0x20));
        }
        mis_diag("actor items (%d): %s",actor_item_count,line);
    }
}

int native_touch_chain_snapshot(const NativeChainJoint **joints) {
    unsigned done=chain_write;
    chain_write^=1u;
    chain_joint_count[chain_write]=0;
    *joints=chain_joints[done];
    return chain_joint_count[done];
}


enum { CHAIN_MAX_INDEX=64 };

/* Solve one chain of this skin: positions p[] (original), grab joint moved by offset. */
static void solve_chain(Matrix *pose, const Matrix *original, const Matrix *inverse, int n,
                        int cache, int chain, int grab, TouchVec offset) {
    int bone_of[CHAIN_MAX_INDEX];
    TouchVec p[CHAIN_MAX_INDEX], q[CHAIN_MAX_INDEX];
    for (int k=0;k<CHAIN_MAX_INDEX;k++) bone_of[k]=-1;
    int first=CHAIN_MAX_INDEX;
    for (int i=0;i<n;i++) {
        if (skin_cache[cache].chain[i]!=chain) continue;
        int k=skin_cache[cache].index[i];
        if (k<0 || k>=CHAIN_MAX_INDEX || bone_of[k]>=0) continue;
        bone_of[k]=i;
        p[k]=matrix_point(original+i,bind_origin(inverse+i));
        if (k<first) first=k;
    }
    if (first>=CHAIN_MAX_INDEX || grab<first || grab>=CHAIN_MAX_INDEX || bone_of[grab]<0) return;
    int last=first;
    while (last+1<CHAIN_MAX_INDEX && bone_of[last+1]>=0) last++;
    if (grab>last) return;
    if (last==first) {
        /* single-joint chain (breast): move the joint, at most 4 cm */
        float l=sqrtf(dot(offset,offset));
        TouchVec move=l>.04f?scale(offset,.04f/l):offset;
        int i=bone_of[first];
        pose[i][0][3]+=move.x; pose[i][1][3]+=move.y; pose[i][2][3]+=move.z;
        return;
    }
    float len[CHAIN_MAX_INDEX];
    for (int k=first;k<last;k++) len[k]=sqrtf(dot(sub(p[k+1],p[k]),sub(p[k+1],p[k])));
    for (int k=first;k<=last;k++) q[k]=p[k];
    TouchVec goal=add(p[grab],offset);
    if (grab==first) {
        /* Root grabbed: rotate the whole chain toward the goal about the root. */
        if (last>first) {
            TouchVec a=unit(sub(p[last],p[first])), b=unit(sub(goal,p[first]));
            TouchVec axis=cross(a,b);
            float sine=sqrtf(dot(axis,axis));
            if (sine>1e-5f) {
                Matrix r; memcpy(r,identity,sizeof(Matrix));
                rotation_around(&r,scale(axis,1.f/sine),p[first],fminf(atan2f(sine,dot(a,b)),.35f));
                for (int k=first+1;k<=last;k++) q[k]=matrix_point(&r,p[k]);
            }
        }
    } else {
        float total=0.f;
        for (int k=first;k<grab;k++) total+=len[k];
        TouchVec reach=sub(goal,p[first]);
        float distance=sqrtf(dot(reach,reach));
        if (distance>=total*.999f) {
            TouchVec d=unit(reach);
            for (int k=first+1;k<=grab;k++) q[k]=add(q[k-1],scale(d,len[k-1]));
        } else {
            for (int it=0;it<12;it++) {
                q[grab]=goal;
                for (int k=grab-1;k>=first;k--) q[k]=add(q[k+1],scale(unit(sub(q[k],q[k+1])),len[k]));
                q[first]=p[first];
                for (int k=first+1;k<=grab;k++) q[k]=add(q[k-1],scale(unit(sub(q[k],q[k-1])),len[k-1]));
            }
        }
        /* Past the grab joint: trail along the original direction with a little gravity. */
        for (int k=grab+1;k<=last;k++) {
            TouchVec d=unit(sub(p[k],p[k-1]));
            d=unit(add(scale(d,.8f),(TouchVec){0,-.2f,0}));
            q[k]=add(q[k-1],scale(d,len[k-1]));
        }
    }
    /* Joint k: rotate its original segment direction onto the solved one, then move to q[k]. */
    Matrix rot_prev; memcpy(rot_prev,identity,sizeof(Matrix));
    for (int k=first;k<=last;k++) {
        Matrix r; memcpy(r,identity,sizeof(Matrix));
        if (k<last) {
            TouchVec a=unit(sub(p[k+1],p[k])), b=unit(sub(q[k+1],q[k]));
            TouchVec axis=cross(a,b);
            float sine=sqrtf(dot(axis,axis));
            if (sine>1e-6f) rotation_around(&r,scale(axis,1.f/sine),(TouchVec){0,0,0},atan2f(sine,dot(a,b)));
            memcpy(rot_prev,r,sizeof(Matrix));
        } else memcpy(r,rot_prev,sizeof(Matrix));
        /* world transform = T(q) * R * T(-p) */
        TouchVec rp=rotate(&r,p[k]);
        r[0][3]=q[k].x-rp.x; r[1][3]=q[k].y-rp.y; r[2][3]=q[k].z-rp.z;
        int i=bone_of[k];
        multiply(pose+i,&r,pose+i);
    }
}

static const Matrix *chain_bones(const void *object, const Matrix *bones, const Matrix *original) {
    if (!request.actor || !original) return bones;
    int k=0;
    while (k<actor_item_count && actor_items[k].object!=object) k++;
    if (k==actor_item_count) return bones;
    const void *skin=actor_items[k].skin;
    int c=skin_chains(skin);
    if (c<0) return bones;
    int n=skin_cache[c].count;
    const Matrix *inverse=FIELD(const Matrix *,skin,8);
    if (!inverse) return bones;
    NativeChainJoint *out=chain_joints[chain_write];
    int *count=&chain_joint_count[chain_write];
    bool touches=false;
    for (int i=0;i<n;i++) {
        int chain=skin_cache[c].chain[i];
        if (chain<0) continue;
        for (int m=0;m<request.chain_count;m++) if (request.chains[m].chain==chain) touches=true;
        if (*count<MAX_CHAIN_JOINTS)
            out[(*count)++]=(NativeChainJoint){chain,skin_cache[c].index[i],matrix_point(original+i,bind_origin(inverse+i))};
    }
    if (!touches || request.chain_blend<.002f || chain_pose_used>=CHAIN_POSE_SLOTS) return bones;
    Matrix *pose=chain_pose[pose_buffer][chain_pose_used++];
    memcpy(pose,bones,n*sizeof(Matrix));
    for (int m=0;m<request.chain_count && m<12;m++)
        solve_chain(pose,original,inverse,n,c,request.chains[m].chain,request.chains[m].grab,
                    scale(request.chains[m].offset,request.chain_blend));
    return pose;
}

/* ---------------------------------------------------------------------------
   Local change: poke anywhere. A pick request skins the CPU copy of every mesh of the actor's
   objects (positions/normals/weights kept by the engine) and finds the vertex closest to the
   ray; poking then dents that mesh's vertex buffer around the hit point in bind space, using the
   same patch mechanism as the cheek.
   --------------------------------------------------------------------------- */
static struct {
    bool active, found;
    NativeTouchPick best;
    float score;
    /* re-track (filtered point query): Gaussian-weighted surface point around the fingertip, so the
       dent centre slides continuously instead of hopping from vertex to vertex */
    float sw; TouchVec sb, sbn, swp, swn;
    bool exact;           /* result from the triangle pick: no averaging */
} pick_state;
static NativeTouchPick pick_last;
static bool pick_last_found;
static struct { bool valid; TouchVec point, normal; } poke_world;

static bool skin_vertex(const uint8_t *mesh, int i, const Matrix *bones, int bone_count,
                        TouchVec *point, TouchVec *normal) {
    int subsets=FIELD(int32_t,mesh,0x14);
    const uint8_t *sub=FIELD(const uint8_t *,mesh,0x18);
    const TouchVec *points=FIELD(const TouchVec *,mesh,0x30), *normals=FIELD(const TouchVec *,mesh,0x38);
    const float *weights=FIELD(const float *,mesh,0x80), *indices=FIELD(const float *,mesh,0x88);
    if (!sub || !points || !normals || !weights || !indices || subsets<1 || subsets>64) return false;
    for (int k=0;k<subsets;k++,sub+=SUBMESH_SIZE) {
        unsigned lo=FIELD(uint16_t,sub,0x68), hi=FIELD(uint16_t,sub,0x6a);
        if ((unsigned)i<lo || (unsigned)i>hi) continue;
        int length=FIELD(int32_t,sub,0x20);
        const uint16_t *palette=FIELD(const uint16_t *,sub,0x28);
        if (!palette || length<1 || length>MAX_BONES) return false;
        TouchVec p={0}, n={0};
        float total=0.f;
        for (int j=0;j<4;j++) {
            float w=weights[i*4+j], id=indices[i*4+j];
            if (w<=.0001f) continue;
            int slot=(int)id/3;
            if (id<0.f || slot>=length) return false;
            int bone=palette[slot];
            if (bone>=bone_count) return false;
            p=add(p,scale(matrix_point(bones+bone,points[i]),w));
            n=add(n,scale(rotate(bones+bone,normals[i]),w));
            total+=w;
        }
        if (total<.5f) return false;
        *point=scale(p,1.f/total);
        *normal=unit(n);
        return true;
    }
    return false;
}

/* Blended skinning rotation (bind -> world) of vertex i: columns = world images of the bind axes. */
static bool skin_rotation(const uint8_t *mesh, int i, const Matrix *bones, int bone_count, TouchVec col[3]) {
    int subsets=FIELD(int32_t,mesh,0x14);
    const uint8_t *sub=FIELD(const uint8_t *,mesh,0x18);
    const float *weights=FIELD(const float *,mesh,0x80), *indices=FIELD(const float *,mesh,0x88);
    if (!sub || !weights || !indices || subsets<1 || subsets>64) return false;
    for (int k=0;k<subsets;k++,sub+=SUBMESH_SIZE) {
        unsigned lo=FIELD(uint16_t,sub,0x68), hi=FIELD(uint16_t,sub,0x6a);
        if ((unsigned)i<lo || (unsigned)i>hi) continue;
        int length=FIELD(int32_t,sub,0x20);
        const uint16_t *palette=FIELD(const uint16_t *,sub,0x28);
        if (!palette || length<1 || length>MAX_BONES) return false;
        TouchVec c[3]={{0,0,0},{0,0,0},{0,0,0}};
        float total=0.f;
        for (int j=0;j<4;j++) {
            float w=weights[i*4+j], id=indices[i*4+j];
            if (w<=.0001f) continue;
            int slot=(int)id/3;
            if (id<0.f || slot>=length) return false;
            int bone=palette[slot];
            if (bone>=bone_count) return false;
            c[0]=add(c[0],scale(rotate(bones+bone,(TouchVec){1,0,0}),w));
            c[1]=add(c[1],scale(rotate(bones+bone,(TouchVec){0,1,0}),w));
            c[2]=add(c[2],scale(rotate(bones+bone,(TouchVec){0,0,1}),w));
            total+=w;
        }
        if (total<.5f) return false;
        for (int a=0;a<3;a++) col[a]=scale(c[a],1.f/total);
        return true;
    }
    return false;
}

static int dominant_bone(const uint8_t *mesh, int i) {
    int subsets=FIELD(int32_t,mesh,0x14);
    const uint8_t *sub=FIELD(const uint8_t *,mesh,0x18);
    const float *weights=FIELD(const float *,mesh,0x80), *indices=FIELD(const float *,mesh,0x88);
    if (!sub || !weights || !indices || subsets<1 || subsets>64) return -1;
    for (int k=0;k<subsets;k++,sub+=SUBMESH_SIZE) {
        unsigned lo=FIELD(uint16_t,sub,0x68), hi=FIELD(uint16_t,sub,0x6a);
        if ((unsigned)i<lo || (unsigned)i>hi) continue;
        int length=FIELD(int32_t,sub,0x20);
        const uint16_t *palette=FIELD(const uint16_t *,sub,0x28);
        if (!palette || length<1) return -1;
        float best=0.f; int bone=-1;
        for (int j=0;j<4;j++) {
            float w=weights[i*4+j], id=indices[i*4+j];
            int slot=(int)id/3;
            if (w>best && id>=0.f && slot<length) { best=w; bone=palette[slot]; }
        }
        return bone;
    }
    return -1;
}

/* filtered ray re-track (mouse drag): candidates kept, averaged over the front surface afterwards */
enum { PICK_CANDIDATES=8192 };
static struct { float depth, off; TouchVec b, bn, w, wn; } pick_cand[PICK_CANDIDATES];
static int pick_cand_n;

/* Re-track on one mesh against its real triangles (the vertex-cloud pick jumped between vertices
   on coarse parts, ~4 cm triangles): ray -> nearest front-facing hit; point -> closest surface
   point. Positions / normals are interpolated, so the result moves continuously. */
static TouchVec tri_wp[65536], tri_wn[65536];
static unsigned tri_stamp[65536], tri_epoch;
static bool tri_vertex(const uint8_t *mesh, uint32_t i, const Matrix *bones, int bone_count) {
    if (tri_stamp[i]==tri_epoch) return true;
    TouchVec p,n;
    if (!skin_vertex(mesh,(int)i,bones,bone_count,&p,&n)) return false;
    tri_wp[i]=p; tri_wn[i]=n; tri_stamp[i]=tri_epoch;
    return true;
}
static TouchVec closest_on_triangle(TouchVec p, TouchVec a, TouchVec b, TouchVec c, float *u, float *v) {
    TouchVec ab=sub(b,a), ac=sub(c,a), ap=sub(p,a);
    float d1=dot(ab,ap), d2=dot(ac,ap);
    if (d1<=0 && d2<=0) { *u=0; *v=0; return a; }
    TouchVec bp=sub(p,b); float d3=dot(ab,bp), d4=dot(ac,bp);
    if (d3>=0 && d4<=d3) { *u=1; *v=0; return b; }
    float vc=d1*d4-d3*d2;
    if (vc<=0 && d1>=0 && d3<=0) { float t=d1/(d1-d3); *u=t; *v=0; return add(a,scale(ab,t)); }
    TouchVec cp=sub(p,c); float d5=dot(ab,cp), d6=dot(ac,cp);
    if (d6>=0 && d5<=d6) { *u=0; *v=1; return c; }
    float vb=d5*d2-d1*d6;
    if (vb<=0 && d2>=0 && d6<=0) { float t=d2/(d2-d6); *u=0; *v=t; return add(a,scale(ac,t)); }
    float va=d3*d6-d5*d4;
    if (va<=0 && (d4-d3)>=0 && (d5-d6)>=0) { float t=(d4-d3)/((d4-d3)+(d5-d6)); *u=1-t; *v=t; return add(b,scale(sub(c,b),t)); }
    float den=1.f/(va+vb+vc); *u=vb*den; *v=vc*den;
    return add(a,add(scale(ab,*u),scale(ac,*v)));
}
static bool pick_triangles(const void *object, int m, const Matrix *bones, int bone_count) {
    const uint8_t *mesh=FIELD(const uint8_t *,object,0x20)+m*MESH_SIZE;
    int n=FIELD(int32_t,mesh,0x28), subsets=FIELD(int32_t,mesh,0x14);
    const uint8_t *subs=FIELD(const uint8_t *,mesh,0x18);
    const TouchVec *points=FIELD(const TouchVec *,mesh,0x30), *normals=FIELD(const TouchVec *,mesh,0x38);
    if (!subs || !points || !normals || n<3 || n>65535 || subsets<1 || subsets>64) return false;
    static unsigned done_frame; static const void *done_object; static int done_mesh=-1;
    if (done_frame==touch_frame_no && done_object==object && done_mesh==m) return true;   /* submitted twice */
    done_frame=touch_frame_no; done_object=object; done_mesh=m;
    tri_epoch++;
    bool point=request.pick_radius>0.f, ref=dot(request.pick_ref,request.pick_ref)>.5f;
    TouchVec o=request.pick_origin, d=request.pick_dir;
    float best=point?request.pick_radius:INFINITY;
    uint32_t bt[3]={0,0,0}; float bw[3]={0,0,0}; bool found=false; TouchVec bp={0,0,0};
    bool near_only=request.poke_object==object && request.poke_mesh==m;
    TouchVec near_c=request.poke_point; const float near_r2=.12f*.12f;
  scan:
    for (int k=0;k<subsets;k++) {
        const uint8_t *sb=subs+k*SUBMESH_SIZE;
        int prim=FIELD(int32_t,sb,0x34), fmt=FIELD(int32_t,sb,0x38), count=FIELD(int32_t,sb,0x3c);
        const uint16_t *idx=FIELD(const uint16_t *,sb,0x40);
        if (!idx || fmt!=1 || (prim!=5 && prim!=4) || count<3) continue;
        int q=0; uint32_t a=0,b=0;
        for (int i=0;i<count;i++) {
            uint32_t c=idx[i], t0,t1;
            if (prim==4) { if (i%3!=2) continue; t0=idx[i-2]; t1=idx[i-1]; }
            else {
                if (c==0xFFFF) { q=0; continue; }
                if (q<2) { a=b; b=c; q++; continue; }
                t0=(q&1)?b:a; t1=(q&1)?a:b;
                a=b; b=c; q++;
            }
            if (t0==t1 || t1==c || t0==c || t0>=(uint32_t)n || t1>=(uint32_t)n || c>=(uint32_t)n) continue;
            if (near_only) {   /* only around the current contact (bind space, no skinning needed) */
                TouchVec g0=sub(points[t0],near_c);
                if (dot(g0,g0)>near_r2) { TouchVec g1=sub(points[t1],near_c), g2=sub(points[c],near_c);
                    if (dot(g1,g1)>near_r2 && dot(g2,g2)>near_r2) continue; }
            }
            if (!tri_vertex(mesh,t0,bones,bone_count) || !tri_vertex(mesh,t1,bones,bone_count) || !tri_vertex(mesh,c,bones,bone_count)) continue;
            TouchVec A=tri_wp[t0], B=tri_wp[t1], C=tri_wp[c];
            float u,v,dist;
            if (point) {
                TouchVec h=closest_on_triangle(o,A,B,C,&u,&v);
                dist=sqrtf(dot(sub(h,o),sub(h,o)));
                if (dist>=best) continue;
                TouchVec nrm=add(add(scale(tri_wn[t0],1-u-v),scale(tri_wn[t1],u)),scale(tri_wn[c],v));
                if (ref && dot(nrm,request.pick_ref)<.2f) continue;
                best=dist; bp=h;
            } else {
                TouchVec e1=sub(B,A), e2=sub(C,A), pv=cross(d,e2);
                float det=dot(e1,pv);
                if (fabsf(det)<1e-10f) continue;
                float inv=1.f/det; TouchVec tv=sub(o,A);
                u=dot(tv,pv)*inv; if (u<0.f || u>1.f) continue;
                TouchVec qv=cross(tv,e1);
                v=dot(d,qv)*inv; if (v<0.f || u+v>1.f) continue;
                dist=dot(e2,qv)*inv;
                if (dist<.05f || dist>=best) continue;
                TouchVec nrm=add(add(scale(tri_wn[t0],1-u-v),scale(tri_wn[t1],u)),scale(tri_wn[c],v));
                if (dot(nrm,d)>.15f) continue;                         /* back side */
                if (ref && dot(nrm,request.pick_ref)<.2f) continue;
                best=dist; bp=add(o,scale(d,dist));
            }
            found=true; bt[0]=t0; bt[1]=t1; bt[2]=c; bw[0]=1-u-v; bw[1]=u; bw[2]=v;
        }
    }
    if (!found && near_only) { near_only=false; goto scan; }   /* jumped far: whole mesh */
    if (!found) return true;     /* handled (nothing hit) */
    TouchVec b={0,0,0}, bn={0,0,0}, wn={0,0,0}; int dom=0;
    for (int j=0;j<3;j++) {
        b=add(b,scale(points[bt[j]],bw[j]));
        bn=add(bn,scale(unit(normals[bt[j]]),bw[j]));
        wn=add(wn,scale(tri_wn[bt[j]],bw[j]));
        if (bw[j]>bw[dom]) dom=j;
    }
    float score=best;
    if (!pick_state.found || score<pick_state.score) {
        pick_state.found=true; pick_state.score=score;
        pick_state.best=(NativeTouchPick){object,m,(int)bt[dom],b,unit(bn),bp,unit(wn),best,
            dominant_bone(mesh,(int)bt[dom]),-1,-1,0};
        pick_state.exact=true;
    }
    return true;
}

static void pick_object(const void *object, const Matrix *bones, int bone_count) {
    const uint8_t *meshes=FIELD(const uint8_t *,object,0x20);
    int mesh_count=FIELD(int32_t,object,0x18);
    if (!meshes || mesh_count<1 || mesh_count>MAX_MESHES) return;
    if (request.pick_object && request.pick_object!=object) return;
    if (request.pick_object && request.pick_mesh>=0 && request.pick_mesh<mesh_count &&
        pick_triangles(object,request.pick_mesh,bones,bone_count)) return;
    TouchVec o=request.pick_origin, d=request.pick_dir;
    for (int m=0;m<mesh_count;m++) {
        if (request.pick_object && m!=request.pick_mesh) continue;
        const uint8_t *mesh=meshes+m*MESH_SIZE;
        int n=FIELD(int32_t,mesh,0x28);
        if (n<16 || n>65535) continue;
        const TouchVec *points=FIELD(const TouchVec *,mesh,0x30), *normals=FIELD(const TouchVec *,mesh,0x38);
        if (!points || !normals) continue;
        /* point query: a cheap position from the vertex's strongest bone first; only vertices that
           could be near get the full 4-bone skinning (the submesh bounding spheres were not
           reliable enough to cull with) */
        bool cull=request.pick_radius>0.f;
        const float *wts=FIELD(const float *,mesh,0x80), *ids=FIELD(const float *,mesh,0x88);
        int nsub=FIELD(int32_t,mesh,0x14); const uint8_t *subs0=FIELD(const uint8_t *,mesh,0x18);
        if (!wts || !ids || !subs0 || nsub<1 || nsub>64) cull=false;
        int cur_sub=-1; unsigned cur_lo=1, cur_hi=0; const uint16_t *cur_pal=NULL; int cur_len=0;
        float slack=request.pick_radius+.08f;
        for (int i=0;i<n;i++) {
            TouchVec p,nn;
            if (cull) {
                if ((unsigned)i<cur_lo || (unsigned)i>cur_hi) {
                    cur_sub=-1;
                    for (int k=0;k<nsub;k++) { const uint8_t *sb=subs0+k*SUBMESH_SIZE;
                        unsigned lo=FIELD(uint16_t,sb,0x68), hi=FIELD(uint16_t,sb,0x6a);
                        if ((unsigned)i>=lo && (unsigned)i<=hi) { cur_sub=k; cur_lo=lo; cur_hi=hi;
                            cur_pal=FIELD(const uint16_t *,sb,0x28); cur_len=FIELD(int32_t,sb,0x20); break; } }
                    if (cur_sub<0) { cur_lo=1; cur_hi=0; }
                }
                if (cur_sub>=0 && cur_pal) {
                    int bj=0; for (int j2=1;j2<4;j2++) if (wts[i*4+j2]>wts[i*4+bj]) bj=j2;
                    int slot=(int)ids[i*4+bj]/3;
                    if (ids[i*4+bj]>=0.f && slot<cur_len && cur_pal[slot]<bone_count) {
                        TouchVec rp=sub(matrix_point(bones+cur_pal[slot],points[i]),o);
                        if (dot(rp,rp)>slack*slack) continue;
                    }
                }
            }
            if (!skin_vertex(mesh,i,bones,bone_count,&p,&nn)) continue;
            TouchVec r=sub(p,o);
            float score, depth;
            bool ref=request.pick_object && dot(request.pick_ref,request.pick_ref)>.5f;
            if (ref && dot(nn,request.pick_ref)<.2f) continue;  /* the far side of a limb: not this surface */
            if (request.pick_radius>0.f) {                 /* point query (VR fingertip) */
                depth=sqrtf(dot(r,r));
                if (depth>request.pick_radius) continue;
                score=depth;
                if (request.pick_object) {
                    float w=expf(-(depth*depth)/(poke_cfg.track_sigma*poke_cfg.track_sigma));
                    if (w>1e-12f) {
                        pick_state.sw+=w;
                        pick_state.sb=add(pick_state.sb,scale(points[i],w));
                        pick_state.sbn=add(pick_state.sbn,scale(unit(normals[i]),w));
                        pick_state.swp=add(pick_state.swp,scale(p,w));
                        pick_state.swn=add(pick_state.swn,scale(nn,w));
                    }
                }
            } else {
                depth=dot(r,d);
                if (depth<.05f) continue;
                TouchVec perp=sub(r,scale(d,depth));
                float off=sqrtf(dot(perp,perp));
                if (off>.022f*depth) continue;            /* ~2% of the depth around the ray */
                if (dot(nn,d)>.15f) continue;              /* back faces */
                score=depth+1.5f*off;                      /* front surface first (thin hands over cloth) */
                if (request.pick_object && pick_cand_n<PICK_CANDIDATES)
                    pick_cand[pick_cand_n++]=(typeof(pick_cand[0])){depth,off,points[i],unit(normals[i]),p,nn};
            }
            if (!pick_state.found || score<pick_state.score) {
                pick_state.found=true;
                pick_state.score=score;
                pick_state.best=(NativeTouchPick){object,m,i,points[i],unit(normals[i]),p,nn,depth,
                    dominant_bone(mesh,i),-1,-1,0};
            }
        }
    }
}

bool native_touch_pick_result(NativeTouchPick *out) {
    if (!pick_last_found) return false;
    *out=pick_last;
    pick_last_found=false;
    return true;
}

bool native_touch_vr_tip(int side, TouchVec *tip) {
    if (side<0 || side>1 || touch_frame_no-vr_tip_frame[side]>3) return false;
    *tip=vr_tip[side];
    return true;
}

bool native_touch_poke_world(TouchVec *point, TouchVec *normal) {
    if (!poke_world.valid) return false;
    *point=poke_world.point;
    *normal=poke_world.normal;
    return true;
}

/* Poke material per body part: softness (dent depth scale) and dent radius, by bone name.
   Per vertex both are blended with the skin weights, so the dent fades smoothly across a joint.
   Values come from the [poke] table of the mod's config.toml (re-read when the file changes). */
static float cfg_float(const wchar_t *key, float fallback, float lo, float hi) {
    wchar_t value[32],*end;
    if (!poke_cfg_path[0] || !GetPrivateProfileStringW(L"poke",key,L"",value,32,poke_cfg_path)) return fallback;
    wchar_t *v=value; while (*v==L' ' || *v==L'"') v++;
    float x=wcstof(v,&end);
    return end!=v && x>=lo && x<=hi?x:fallback;
}

static void load_poke_cfg(bool force) {
    if (!poke_cfg_path[0]) return;
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(poke_cfg_path,GetFileExInfoStandard,&a)) {
        if (!force) return;
        memset(&a,0,sizeof(a));
    } else if (!force && CompareFileTime(&a.ftLastWriteTime,&poke_cfg_time)==0) return;
    poke_cfg_time=a.ftLastWriteTime;
    for (int k=0;k<PART_COUNT;k++) {
        wchar_t key[48];
        wsprintfW(key,L"%s_soft",part_key[k]);
        poke_cfg.soft[k]=cfg_float(key,part_soft0[k],0.f,5.f);
        wsprintfW(key,L"%s_radius_mm",part_key[k]);
        poke_cfg.rad[k]=cfg_float(key,part_rad0[k],2.f,120.f)*.001f;
    }
    poke_cfg.depth=cfg_float(L"depth_mm",12.f,0.f,60.f)*.001f;
    poke_cfg.track_sigma=cfg_float(L"track_sigma_mm",9.f,1.f,50.f)*.001f;
    poke_cfg.track_smooth=cfg_float(L"track_smooth",28.f,1.f,200.f);
    poke_cfg.tip_radius=cfg_float(L"tip_radius_mm",7.f,1.f,40.f)*.001f;
    poke_cfg.bulge=cfg_float(L"bulge",.03f,0.f,1.f);
    poke_cfg.refine_edge=cfg_float(L"refine_edge_mm",2.5f,0.f,50.f)*.001f;
    poke_cfg.refine_round=cfg_float(L"refine_round",.6f,0.f,1.f);
    poke_cfg.refine_debug=(int)cfg_float(L"refine_debug",0.f,0.f,4.f);
    poke_cfg.shear_max=cfg_float(L"shear_max_mm",6.f,0.f,40.f)*.001f;
    poke_cfg.push_shear=cfg_float(L"push_shear",.6f,0.f,3.f);
    poke_cfg.shear_bulge=cfg_float(L"shear_bulge",.6f,0.f,3.f);
    poke_cfg.finger_angle=cfg_float(L"finger_angle_deg",40.f,10.f,90.f)*3.14159265f/180.f;
    poke_cfg.finger_radius=cfg_float(L"finger_thickness_mm",8.f,2.f,30.f)*.001f;
    poke_cfg.fat_spread=cfg_float(L"fat_spread",.45f,.05f,3.f);
    poke_cfg.version++;
    mis_diag("settings: [poke] loaded (depth %.1f mm, track sigma %.1f mm, smooth %.0f/s, finger %.2f/%.0f mm, breast %.2f/%.0f mm)",
        poke_cfg.depth*1000.f,poke_cfg.track_sigma*1000.f,poke_cfg.track_smooth,
        poke_cfg.soft[PART_FINGER],poke_cfg.rad[PART_FINGER]*1000.f,poke_cfg.soft[PART_BREAST],poke_cfg.rad[PART_BREAST]*1000.f);
}

float native_touch_poke_depth(void) { return poke_cfg.depth>0.f?poke_cfg.depth:.012f; }
float native_touch_track_smooth(void) { return poke_cfg.track_smooth>0.f?poke_cfg.track_smooth:28.f; }

static int bone_part(const char *n) {
    if (!n) return PART_OTHER;
    if (strstr(n,"oya_") || strstr(n,"hito_") || strstr(n,"naka_") || strstr(n,"kusu_") ||
        !strncmp(n,"j_ko_",5) || !strncmp(n,"nl_ko_",6)) return PART_FINGER;
    if (strstr(n,"kl_te") || strstr(n,"ste_")) return PART_HAND;
    if (strstr(n,"kl_asi") || strstr(n,"toe")) return PART_FOOT;
    if (strstr(n,"opai")) return PART_BREAST;
    if (strstr(n,"hara") || strstr(n,"kosi")) return PART_BELLY;
    if (strstr(n,"mune")) return PART_CHEST;
    if (strstr(n,"momo")) return PART_THIGH;
    if (strstr(n,"hiza")) return PART_KNEE;
    if (strstr(n,"sune") || strstr(n,"nude")) return PART_SHIN;
    if (strstr(n,"kata")) return PART_UPPER_ARM;
    if (strstr(n,"ude")) return PART_FOREARM;
    if (strstr(n,"kubi")) return PART_NECK;
    if (!strncmp(n,"tl_",3)) {
        if (strstr(n,"eye") || strstr(n,"mabu") || strstr(n,"mayu") || strstr(n,"nose") || strstr(n,"hana"))
            return PART_FACE_HARD;
        return PART_FACE_SOFT;
    }
    if (strstr(n,"kao") || strstr(n,"head")) return PART_SKULL;
    return PART_OTHER;
}

static void bone_material(const char *n, float *soft, float *rad) {
    int k=bone_part(n);
    *soft=poke_cfg.soft[k]; *rad=poke_cfg.rad[k];
}

static float poke_soft[65536], poke_rad[65536];
static const void *poke_mat_object; static int poke_mat_mesh=-1, poke_mat_count; static unsigned poke_mat_version;

static void poke_materials(const void *object, const uint8_t *mesh, int n) {
    if (poke_mat_object==object && poke_mat_mesh==request.poke_mesh && poke_mat_count==n &&
        poke_mat_version==poke_cfg.version) return;
    poke_mat_object=object; poke_mat_mesh=request.poke_mesh; poke_mat_count=n; poke_mat_version=poke_cfg.version;
    const void *skin=NULL;
    for (int k=0;k<actor_item_count;k++) if (actor_items[k].object==object) { skin=actor_items[k].skin; break; }
    const char *const *names=skin?FIELD(const char *const *,skin,0x10):NULL;
    int bones=skin?FIELD(int32_t,skin,0x20):0;
    float bk[MAX_BONES], br[MAX_BONES];
    for (int b=0;b<bones && b<MAX_BONES;b++) bone_material(names?names[b]:NULL,&bk[b],&br[b]);
    int subsets=FIELD(int32_t,mesh,0x14);
    const uint8_t *sub=FIELD(const uint8_t *,mesh,0x18);
    const float *weights=FIELD(const float *,mesh,0x80), *indices=FIELD(const float *,mesh,0x88);
    for (int i=0;i<n;i++) { poke_soft[i]=poke_cfg.soft[PART_OTHER]; poke_rad[i]=poke_cfg.rad[PART_OTHER]; }
    if (!sub || !weights || !indices || subsets<1 || subsets>64 || !names) return;
    for (int s2=0;s2<subsets;s2++,sub+=SUBMESH_SIZE) {
        unsigned lo=FIELD(uint16_t,sub,0x68), hi=FIELD(uint16_t,sub,0x6a);
        int length=FIELD(int32_t,sub,0x20);
        const uint16_t *palette=FIELD(const uint16_t *,sub,0x28);
        if (!palette || length<1) continue;
        for (unsigned i=lo;i<=hi && (int)i<n;i++) {
            float sw=0.f, ks=0.f, rs=0.f;
            for (int j=0;j<4;j++) {
                float w=weights[i*4+j], id=indices[i*4+j];
                int slot=(int)id/3;
                if (w<=0.f || id<0.f || slot>=length) continue;
                int b=palette[slot];
                if (b<0 || b>=bones || b>=MAX_BONES) continue;
                sw+=w; ks+=w*bk[b]; rs+=w*br[b];
            }
            if (sw>1e-4f) { poke_soft[i]=ks/sw; poke_rad[i]=rs/sw; }
        }
    }
}

static TouchVec poke_rot[3]; static bool poke_rot_valid;
static float poke_center_soft=1.f;
float native_touch_poke_soft(void) { return poke_center_soft; }
float native_touch_shear_max(void) { return poke_cfg.shear_max>0.f?poke_cfg.shear_max:.006f; }

static void track_poke(const void *object, const Matrix *bones, int bone_count) {
    if (!request.poke_object || object!=request.poke_object) return;
    const uint8_t *meshes=FIELD(const uint8_t *,object,0x20);
    if (!meshes || request.poke_mesh<0) return;
    const uint8_t *mesh=meshes+request.poke_mesh*MESH_SIZE;
    /* nearest vertex to the bind point (cheap: the poked vertex is stored as its bind point) */
    int n=FIELD(int32_t,mesh,0x28);
    const TouchVec *points=FIELD(const TouchVec *,mesh,0x30);
    if (!points || n<1) return;
    poke_materials(object,mesh,n);
    static const void *cached_object; static int cached_mesh=-1, cached_vertex=-1; static TouchVec cached_point;
    if (cached_object!=object || cached_mesh!=request.poke_mesh || cached_vertex<0 ||
        dot(sub(cached_point,request.poke_point),sub(cached_point,request.poke_point))>1e-10f) {
        float best=INFINITY;
        cached_vertex=-1;
        for (int i=0;i<n;i++) {
            TouchVec d=sub(points[i],request.poke_point);
            float e=dot(d,d);
            if (e<best) { best=e; cached_vertex=i; }
        }
        cached_object=object; cached_mesh=request.poke_mesh; cached_point=request.poke_point;
    }
    TouchVec p,nn;
    if (cached_vertex>=0 && skin_vertex(mesh,cached_vertex,bones,bone_count,&p,&nn)) {
        TouchVec col[3];
        if (skin_rotation(mesh,cached_vertex,bones,bone_count,col)) {
            poke_rot[0]=col[0]; poke_rot[1]=col[1]; poke_rot[2]=col[2]; poke_rot_valid=true;
            /* the contact itself, not the nearest vertex (1 cm apart on coarse parts) */
            TouchVec d=sub(request.poke_point,points[cached_vertex]);
            p=add(p,add(add(scale(col[0],d.x),scale(col[1],d.y)),scale(col[2],d.z)));
            TouchVec bn=unit(request.poke_normal);
            TouchVec wn=unit(add(add(scale(col[0],bn.x),scale(col[1],bn.y)),scale(col[2],bn.z)));
            if (dot(wn,wn)>.5f) nn=wn;
        }
        poke_world.valid=true; poke_world.point=p; poke_world.normal=nn;
    }
}

/* ---------------------------------------------------------------------------
   Local change: runtime subdivision around the poke. Coarse parts of a mesh (arms: ~1 cm between
   vertices) cannot show a fingertip-sized dent, so the triangles around the poke are split on the
   CPU (Phong-rounded, every vertex attribute interpolated), appended to a copy of the vertex and
   index buffers, and the target's draw is submitted with a shadow object / mesh / submesh that
   points at a triangle list in the new index buffer. Neighbouring triangles that touch a split
   edge are fanned so there are no cracks. Other characters' draws and other meshes are untouched.
   --------------------------------------------------------------------------- */
typedef struct { uint64_t key; int t0, t1, base; } RefineEdge;
static struct {
    bool active;
    const void *object; int mesh, sub;
    const void *ib_wrapper_src;            /* game index-buffer wrapper of this object */
    uint8_t *ib_cpu; UINT ib_bytes; const void *ib_cpu_object;
    uint8_t *pristine; UINT n_orig;        /* original vertices (bind space) */
    UINT n_total;
    TouchVec center; float radius;
    uint8_t *obj_copy, *meshes_copy, *subs_copy;
    uint8_t *obj_plain, *meshes_plain;     /* diagnostics: shadow copies left unmodified */
    uint16_t *list; UINT list_count;
    UINT off_ref, off_plain, cnt_plain, off_strip, orig_off; int orig_count, orig_prim; uint16_t orig_hi; int orig_n;
    ID3D11Buffer *ib; uint8_t wrapper[0x30];
    const void *indices_sub[2][MAX_MESHES];
    int src[3*65536/2]; float srcw[3*65536/2];   /* per new vertex: up to 3 sources (for materials) */
    unsigned mat_version; bool mat_valid;
    int off[12];
} refine;
static struct { void *ptr; ID3D11Buffer *ib; void *vb; unsigned frame; } refine_grave[24];
static UINT poke_soft_n;

static void refine_bury(void *ptr, ID3D11Buffer *ib, void *vb) {
    for (int i=0;i<24;i++) if (!refine_grave[i].ptr && !refine_grave[i].ib && !refine_grave[i].vb) {
        refine_grave[i].ptr=ptr; refine_grave[i].ib=ib; refine_grave[i].vb=vb; refine_grave[i].frame=touch_frame_no; return;
    }
    mis_diag("refine: grave full, leaking %p",ptr);
}
static void refine_collect(bool all) {
    typedef void (*Release)(void **);
    for (int i=0;i<24;i++) {
        if (!refine_grave[i].ptr && !refine_grave[i].ib && !refine_grave[i].vb) continue;
        if (!all && touch_frame_no-refine_grave[i].frame<4) continue;
        free(refine_grave[i].ptr);
        DROP(refine_grave[i].ib);
        if (refine_grave[i].vb) NATIVE(Release,RELEASE_VERTEX_BUFFER)(&refine_grave[i].vb);
        memset(&refine_grave[i],0,sizeof(refine_grave[i]));
    }
}
static void refine_drop_shadow(void) {
    refine_bury(refine.obj_copy,NULL,NULL); refine_bury(refine.meshes_copy,NULL,NULL);
    refine_bury(refine.subs_copy,NULL,NULL); refine_bury(refine.list,refine.ib,NULL);
    refine_bury(refine.obj_plain,NULL,NULL); refine_bury(refine.meshes_plain,NULL,NULL);
    refine.obj_copy=refine.meshes_copy=refine.subs_copy=NULL; refine.list=NULL; refine.ib=NULL;
    refine.obj_plain=refine.meshes_plain=NULL;
    refine.active=false;
}
/* called when the poke patch is released (its buffers are freed by release_mesh_patch) */
static void refine_reset(void) {
    refine_drop_shadow();
    free(refine.pristine); refine.pristine=NULL; refine.n_orig=refine.n_total=0;
    refine.object=NULL; refine.mesh=-1; refine.mat_valid=false;
    poke_soft_n=0;
}

static void refine_layout(const uint8_t *mesh, const uint8_t *vb, UINT stride, UINT n) {
    static const int dims[12]={3,3,4,3,2,2,2,2,4,4,4,4};
    for (int a=0;a<12;a++) {
        refine.off[a]=-1;
        const float *arr=FIELD(const float *,mesh,0x30+8*a);
        if (!arr) continue;
        for (UINT off=0;off+4*dims[a]<=stride && refine.off[a]<0;off+=4) {
            bool ok=true;
            for (UINT v=0;v<n && v<200 && ok;v+=13) {
                const float *g=(const float *)(vb+v*stride+off);
                for (int c=0;c<dims[a] && ok;c++) ok=fabsf(g[c]-arr[v*dims[a]+c])<1e-5f;
            }
            if (ok) refine.off[a]=(int)off;
        }
    }
}

static bool refine_copy_ib(void) {
    if (refine.ib_cpu && refine.ib_cpu_object==refine.object) return true;
    free(refine.ib_cpu); refine.ib_cpu=NULL; refine.ib_cpu_object=NULL;
    if (!refine.ib_wrapper_src) return false;
    ID3D11Buffer *src=FIELD(ID3D11Buffer *,refine.ib_wrapper_src,0x18);
    if (!src) return false;
    D3D11_BUFFER_DESC d; ID3D11Buffer_GetDesc(src,&d);
    D3D11_BUFFER_DESC rd={d.ByteWidth,D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0,0};
    ID3D11Buffer *st=NULL;
    if (FAILED(ID3D11Device_CreateBuffer(device,&rd,NULL,&st))) return false;
    ID3D11DeviceContext_CopyResource(context,(ID3D11Resource *)st,(ID3D11Resource *)src);
    D3D11_MAPPED_SUBRESOURCE v; bool ok=false;
    if (SUCCEEDED(ID3D11DeviceContext_Map(context,(ID3D11Resource *)st,0,D3D11_MAP_READ,0,&v))) {
        refine.ib_cpu=malloc(d.ByteWidth);
        if (refine.ib_cpu) { memcpy(refine.ib_cpu,v.pData,d.ByteWidth); refine.ib_bytes=d.ByteWidth; ok=true; }
        ID3D11DeviceContext_Unmap(context,(ID3D11Resource *)st,0);
    }
    DROP(st);
    if (ok) refine.ib_cpu_object=refine.object;
    return ok;
}

static RefineEdge *edge_find(RefineEdge *tab, UINT mask, uint32_t a, uint32_t b, bool insert) {
    uint32_t lo=a<b?a:b, hi=a<b?b:a;
    uint64_t key=((uint64_t)lo<<32)|hi;
    UINT h=(UINT)((key*0x9E3779B97F4A7C15ULL)>>40)&mask;
    for (UINT probe=0;probe<=mask;probe++,h=(h+1)&mask) {
        if (tab[h].key==key) return &tab[h];
        if (tab[h].key==UINT64_MAX) {
            if (!insert) return NULL;
            tab[h].key=key; tab[h].t0=tab[h].t1=-1; tab[h].base=-1;
            return &tab[h];
        }
    }
    return NULL;
}

static TouchVec rv_pos(const uint8_t *v) { const float *f=(const float *)v; return (TouchVec){f[0],f[1],f[2]}; }

/* new vertex = blend of up to 3 source vertices (weights w), Phong-rounded toward their tangent planes */
static void refine_blend(uint8_t *dst, const uint8_t *base, UINT stride, const int *s, const float *w, int ns, float round) {
    int dom=0; for (int k=1;k<ns;k++) if (w[k]>w[dom]) dom=k;
    memcpy(dst,base+(size_t)s[dom]*stride,stride);
    static const int dims[12]={3,3,4,3,2,2,2,2,4,4,4,4};
    for (int a=0;a<10;a++) {
        if (refine.off[a]<0) continue;
        float acc[4]={0,0,0,0};
        for (int k=0;k<ns;k++) {
            const float *f=(const float *)(base+(size_t)s[k]*stride+refine.off[a]);
            for (int c=0;c<dims[a];c++) acc[c]+=w[k]*f[c];
        }
        float *o=(float *)(dst+refine.off[a]);
        if (a==1 || a==2 || a==3) {            /* normal / tangent / binormal: renormalise xyz */
            float l=sqrtf(acc[0]*acc[0]+acc[1]*acc[1]+acc[2]*acc[2]);
            if (l>1e-6f) { acc[0]/=l; acc[1]/=l; acc[2]/=l; }
            if (a==2) acc[3]=((const float *)(base+(size_t)s[dom]*stride+refine.off[a]))[3];
        }
        for (int c=0;c<dims[a];c++) o[c]=acc[c];
    }
    if (round>0.f && refine.off[1]>=0 && ns>1) {   /* Phong tessellation */
        TouchVec q=rv_pos(dst), p={0,0,0};
        for (int k=0;k<ns;k++) {
            const uint8_t *v=base+(size_t)s[k]*stride;
            TouchVec P=rv_pos(v), n=*(const TouchVec *)(v+refine.off[1]);
            p=add(p,scale(sub(q,scale(n,dot(sub(q,P),n))),w[k]));
        }
        q=add(scale(q,1.f-round),scale(p,round));
        float *f=(float *)dst; f[0]=q.x; f[1]=q.y; f[2]=q.z;
    }
    if (refine.off[10]>=0 && refine.off[11]>=0) {  /* bone weights: union of the sources, top 4 */
        float bw[12]; float bi[12]; int m=0;
        for (int k=0;k<ns;k++) {
            const float *W=(const float *)(base+(size_t)s[k]*stride+refine.off[10]);
            const float *I=(const float *)(base+(size_t)s[k]*stride+refine.off[11]);
            for (int j=0;j<4;j++) {
                if (W[j]<=0.f || I[j]<0.f) continue;
                int e=0; while (e<m && bi[e]!=I[j]) e++;
                if (e==m) { if (m>=12) continue; bi[m]=I[j]; bw[m]=0.f; m++; }
                bw[e]+=w[k]*W[j];
            }
        }
        float *W=(float *)(dst+refine.off[10]), *I=(float *)(dst+refine.off[11]);
        float total=0.f;
        for (int j=0;j<4;j++) {
            int best=-1; for (int e=0;e<m;e++) if (bw[e]>0.f && (best<0 || bw[e]>bw[best])) best=e;
            if (best>=0) { W[j]=bw[best]; I[j]=bi[best]; total+=bw[best]; bw[best]=0.f; }
            else { W[j]=0.f; I[j]=-1.f; }
        }
        if (total>1e-6f) for (int j=0;j<4;j++) W[j]/=total;
    }
}

static void refine_materials(void) {
    if (!refine.active) { poke_soft_n=poke_mat_count; return; }
    if (refine.mat_valid && refine.mat_version==poke_mat_version && poke_mat_object==refine.object) return;
    if (poke_mat_object!=refine.object || poke_mat_mesh!=refine.mesh || (UINT)poke_mat_count!=refine.n_orig) return;
    for (UINT i=refine.n_orig;i<refine.n_total && i<65536;i++) {
        const int *s=&refine.src[(i-refine.n_orig)*3]; const float *w=&refine.srcw[(i-refine.n_orig)*3];
        float k=0.f, r=0.f;
        for (int j=0;j<3;j++) if (s[j]>=0) { k+=w[j]*poke_soft[s[j]]; r+=w[j]*poke_rad[s[j]]; }
        poke_soft[i]=k; poke_rad[i]=r;
    }
    poke_soft_n=refine.n_total; refine.mat_valid=true; refine.mat_version=poke_mat_version;
}

static bool refine_build_inner(void);
static bool refine_build(void) {
    LARGE_INTEGER f,a,b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    bool ok=refine_build_inner();
    QueryPerformanceCounter(&b);
    mis_diag("refine: build %s in %.1f ms",ok?"done":"skipped",(double)(b.QuadPart-a.QuadPart)*1000.0/(double)f.QuadPart);
    return ok;
}
static bool refine_build_inner(void) {
    MeshPatch *pp=&poke_patch;
    const uint8_t *meshes=FIELD(const uint8_t *,pp->object,0x20);
    int mesh_count=FIELD(int32_t,pp->object,0x18);
    if (!meshes || (int)pp->mesh>=mesh_count) return false;
    const uint8_t *mesh=meshes+pp->mesh*MESH_SIZE;
    UINT stride=pp->stride;
    if (refine.object!=pp->object || refine.mesh!=(int)pp->mesh || !refine.pristine) {
        refine_reset();
        refine.object=pp->object; refine.mesh=(int)pp->mesh;
        refine.pristine=malloc(pp->bytes); if (!refine.pristine) return false;
        memcpy(refine.pristine,pp->original,pp->bytes);     /* pp->original is still the original here */
        refine.n_orig=pp->count;
        refine_layout(mesh,refine.pristine,stride,refine.n_orig);
    }
    refine.ib_wrapper_src=poke_ib_wrapper;
    if (!refine_copy_ib()) { mis_diag("refine: index buffer copy failed"); return false; }
    const uint8_t *base=refine.pristine; UINT n=refine.n_orig;
    TouchVec center=request.poke_point, nn=unit(request.poke_normal);
    float edge_target=poke_cfg.refine_edge, round=poke_cfg.refine_round;
    /* region: the dent's reach at this part */
    float R=poke_cfg.rad[PART_OTHER];
    { float best=INFINITY; for (UINT i=0;i<n;i++) { TouchVec d=sub(rv_pos(base+(size_t)i*stride),center); float e=dot(d,d);
        if (e<best) { best=e; R=(i<(UINT)poke_mat_count && poke_mat_object==pp->object)?poke_rad[i]:R; } } }
    float Rsel=fminf(2.5f*R+.006f,.045f);
    /* every strip submesh of this mesh (seams between submeshes are refined on both sides) */
    int subsets=FIELD(int32_t,mesh,0x14);
    const uint8_t *subs=FIELD(const uint8_t *,mesh,0x18);
    if (!subs || subsets<1 || subsets>64) return false;
    int tri_cap=0;
    for (int k=0;k<subsets;k++) tri_cap+=FIELD(int32_t,subs+k*SUBMESH_SIZE,0x3c);
    if (tri_cap<3) return false;
    uint32_t (*tri)[3]=malloc(sizeof(*tri)*tri_cap);
    uint8_t *sel=calloc(tri_cap,1), *tsub=malloc(tri_cap);
    if (!tri || !sel || !tsub) { free(tri); free(sel); free(tsub); return false; }
    int nt=0; bool usable[64]={0};
    for (int k=0;k<subsets;k++) {
        const uint8_t *sb=subs+k*SUBMESH_SIZE;
        int prim=FIELD(int32_t,sb,0x34), fmt=FIELD(int32_t,sb,0x38), icount=FIELD(int32_t,sb,0x3c);
        UINT ioff=FIELD(uint32_t,sb,0x70);
        if (fmt!=1 || prim!=5 || icount<3 || ioff+(UINT)icount*2>refine.ib_bytes) {
            mis_diag("refine: submesh %d skipped (prim %d fmt %d count %d off %u)",k,prim,fmt,icount,ioff); continue;
        }
        usable[k]=true;
        const uint16_t *idx=(const uint16_t *)(refine.ib_cpu+ioff);
        int q=0; uint32_t a=0,b=0;
        for (int i=0;i<icount;i++) {
            uint32_t c=idx[i];
            if (c==0xFFFF) { q=0; continue; }
            if (q>=2) {
                uint32_t t0=(q&1)?b:a, t1=(q&1)?a:b;
                if (t0!=t1 && t1!=c && t0!=c && t0<n && t1<n && c<n && nt<tri_cap) {
                    tri[nt][0]=t0; tri[nt][1]=t1; tri[nt][2]=c; tsub[nt]=(uint8_t)k; nt++;
                }
            }
            a=b; b=c; q++;
        }
    }
    /* selection; only triangles near the poke take part in the topology work (sel bit 1 = split,
       bit 2 = near): the rest of the mesh is copied as is */
    float max_edge=0.f; int nsel=0, nnear=0;
    for (int t=0;t<nt;t++) {
        TouchVec A=rv_pos(base+(size_t)tri[t][0]*stride), B=rv_pos(base+(size_t)tri[t][1]*stride), C=rv_pos(base+(size_t)tri[t][2]*stride);
        TouchVec g=scale(add(add(A,B),C),1.f/3.f);
        float rad=sqrtf(fmaxf(fmaxf(dot(sub(A,g),sub(A,g)),dot(sub(B,g),sub(B,g))),dot(sub(C,g),sub(C,g))));
        float dg=sqrtf(dot(sub(g,center),sub(g,center)));
        if (dg-rad>Rsel+.08f) continue;    /* > 2x the largest triangle radius: neighbours of split ones are in */
        sel[t]=2; nnear++;
        TouchVec fnrm=unit(cross(sub(B,A),sub(C,A)));
        if (dg-rad<Rsel && fabsf(dot(sub(g,center),nn))<.03f && dot(fnrm,nn)>-.3f) { sel[t]=3; nsel++; }
    }
    /* edge table (near triangles only) */
    UINT cap=1; while (cap<(UINT)nnear*4u+16u) cap<<=1;
    RefineEdge *tab=malloc(sizeof(RefineEdge)*cap);
    if (!tab) { free(tri); free(sel); free(tsub); return false; }
    for (UINT i=0;i<cap;i++) tab[i].key=UINT64_MAX;
    for (int t=0;t<nt;t++) if (sel[t]) for (int e=0;e<3;e++) {
        RefineEdge *E=edge_find(tab,cap-1,tri[t][e],tri[t][(e+1)%3],true);
        if (!E) continue;
        if (E->t0<0) E->t0=t; else if (E->t1<0) E->t1=t;
    }
    for (int pass=0;pass<8;pass++) {
        int grown=0;
        for (int t=0;t<nt;t++) {
            if (!(sel[t]&2) || (sel[t]&1)) continue;
            int split=0;
            for (int e=0;e<3;e++) {
                RefineEdge *E=edge_find(tab,cap-1,tri[t][e],tri[t][(e+1)%3],false);
                int o=E?(E->t0==t?E->t1:E->t0):-1;
                if (o>=0 && (sel[o]&1)) split++;
            }
            if (split>=2) { sel[t]|=1; grown++; nsel++; }
        }
        if (!grown) break;
    }
    for (int t=0;t<nt;t++) if (sel[t]&1) for (int e=0;e<3;e++) {
        TouchVec A=rv_pos(base+(size_t)tri[t][e]*stride), B=rv_pos(base+(size_t)tri[t][(e+1)%3]*stride);
        float l=sqrtf(dot(sub(A,B),sub(A,B))); if (l>max_edge) max_edge=l;
    }
    int N=(int)ceilf(max_edge/fmaxf(edge_target,.0005f));
    if (N>8) N=8;
    if (N<2 || nsel==0) {
        mis_diag("refine: %d of %d triangles near the poke, longest edge %.1f mm -> no split needed",nsel,nt,max_edge*1000.f);
        free(tri); free(sel); free(tsub); free(tab); return false;
    }
    long edges;
    for (;;) {
        edges=0; for (UINT i=0;i<cap;i++) if (tab[i].key!=UINT64_MAX) {
            int a=tab[i].t0, b=tab[i].t1; if ((a>=0 && (sel[a]&1)) || (b>=0 && (sel[b]&1))) edges++; }
        long extra=edges*(N-1)+(long)nsel*((N-1)*(N-2)/2);
        if ((long)n+extra<=65535 && extra<=30000) break;
        if (--N<2) { free(tri); free(sel); free(tsub); free(tab); mis_diag("refine: vertex budget exceeded"); return false; }
    }
    UINT extra=(UINT)(edges*(N-1)+(long)nsel*((N-1)*(N-2)/2));
    UINT total=n+extra;
    uint8_t *ext=malloc((size_t)total*stride), *def=malloc((size_t)total*stride);
    /* per-submesh output (3 indices per triangle; converted to restart strips below) */
    UINT sub_tris[64]={0};
    for (int t=0;t<nt;t++) sub_tris[tsub[t]]+=(sel[t]&1)?(UINT)(N*N):(sel[t]?(UINT)N:1u);
    uint16_t *outl[64]={0}; UINT outc[64]={0}; bool touched[64]={0};
    bool ok=ext && def;
    for (int k=0;k<subsets && ok;k++) if (usable[k]) { outl[k]=malloc(sizeof(uint16_t)*3u*(sub_tris[k]+1)); ok=outl[k]!=NULL; }
    if (!ok) { free(ext); free(def); for (int k=0;k<64;k++) free(outl[k]); free(tri); free(sel); free(tsub); free(tab); return false; }
    memcpy(ext,base,(size_t)n*stride);
    UINT nv=n;
    for (UINT i=0;i<cap;i++) {
        if (tab[i].key==UINT64_MAX) continue;
        int a=tab[i].t0, b=tab[i].t1;
        if (!((a>=0 && (sel[a]&1)) || (b>=0 && (sel[b]&1)))) continue;
        uint32_t lo=(uint32_t)(tab[i].key>>32), hi=(uint32_t)tab[i].key;
        bool border=tab[i].t1<0;      /* open edge (a seam with duplicated vertices): stay straight */
        tab[i].base=(int)nv;
        for (int k=1;k<N;k++) {
            int s[3]={(int)lo,(int)hi,-1}; float w[3]={1.f-(float)k/N,(float)k/N,0.f};
            refine_blend(ext+(size_t)nv*stride,ext,stride,s,w,2,border?0.f:round);
            refine.src[(nv-n)*3]=s[0]; refine.src[(nv-n)*3+1]=s[1]; refine.src[(nv-n)*3+2]=-1;
            refine.srcw[(nv-n)*3]=w[0]; refine.srcw[(nv-n)*3+1]=w[1]; refine.srcw[(nv-n)*3+2]=0.f;
            nv++;
        }
    }
    #define EDGE_POINT(u,v,k) ({ RefineEdge *E_=edge_find(tab,cap-1,(u),(v),false); \
        (u)<(v)?(uint32_t)(E_->base+(k)-1):(uint32_t)(E_->base+(N-(k))-1); })
    #define EMIT(k_,a_,b_,c_) do { uint16_t *o_=outl[k_]+outc[k_]; o_[0]=(uint16_t)(a_); o_[1]=(uint16_t)(b_); o_[2]=(uint16_t)(c_); outc[k_]+=3; } while (0)
    static uint32_t grid[9][9];
    for (int t=0;t<nt;t++) {
        int k=tsub[t];
        uint32_t A=tri[t][0], B=tri[t][1], C=tri[t][2];
        if (!sel[t]) { EMIT(k,A,B,C); continue; }
        if (!(sel[t]&1)) {
            int se=-1;
            for (int e=0;e<3;e++) {
                RefineEdge *E=edge_find(tab,cap-1,tri[t][e],tri[t][(e+1)%3],false);
                if (E && E->base>=0) { se=e; break; }
            }
            if (se<0) { EMIT(k,A,B,C); continue; }
            touched[k]=true;
            uint32_t u=tri[t][se], v=tri[t][(se+1)%3], w=tri[t][(se+2)%3];
            uint32_t prev=u;
            for (int q=1;q<=N;q++) {
                uint32_t cur=q<N?EDGE_POINT(u,v,q):v;
                EMIT(k,prev,cur,w);
                prev=cur;
            }
            continue;
        }
        touched[k]=true;
        for (int i=0;i<=N;i++) for (int j=0;i+j<=N;j++) {
            uint32_t id;
            if (i==0 && j==0) id=A; else if (i==N) id=B; else if (j==N) id=C;
            else if (j==0) id=EDGE_POINT(A,B,i);
            else if (i==0) id=EDGE_POINT(A,C,j);
            else if (i+j==N) id=EDGE_POINT(B,C,j);
            else {
                int s[3]={(int)A,(int)B,(int)C}; float w[3]={(float)(N-i-j)/N,(float)i/N,(float)j/N};
                refine_blend(ext+(size_t)nv*stride,ext,stride,s,w,3,round);
                for (int q=0;q<3;q++) { refine.src[(nv-n)*3+q]=s[q]; refine.srcw[(nv-n)*3+q]=w[q]; }
                id=nv++;
            }
            grid[i][j]=id;
        }
        for (int i=0;i<N;i++) for (int j=0;i+j<N;j++) {
            EMIT(k,grid[i][j],grid[i+1][j],grid[i][j+1]);
            if (i+j+1<N) EMIT(k,grid[i+1][j],grid[i+1][j+1],grid[i][j+1]);
        }
    }
    #undef EDGE_POINT
    #undef EMIT
    free(tri); free(sel); free(tsub); free(tab);
    if (nv!=total) mis_diag("refine: vertex count %u != planned %u",nv,total);
    /* the renderer only draws strips (a triangle-list submesh is dropped): one 3-index strip per
       triangle, separated by the 0xFFFF restart index; appended to a copy of the object's IB */
    UINT ib_bytes=(refine.ib_bytes+3u)&~3u, new_off[64]={0}, new_cnt[64]={0};
    for (int k=0;k<subsets;k++) if (touched[k]) {
        new_off[k]=ib_bytes; new_cnt[k]=outc[k]/3u*4u;
        ib_bytes=(ib_bytes+new_cnt[k]*2u+3u)&~3u;
    }
    uint8_t *ibdata=calloc(ib_bytes,1);
    uint16_t *strips=malloc(sizeof(uint16_t)*((ib_bytes-refine.ib_bytes)/2u+4u));
    if (!ibdata || !strips) { free(ibdata); free(strips); free(ext); free(def); for (int k=0;k<64;k++) free(outl[k]); return false; }
    memcpy(ibdata,refine.ib_cpu,refine.ib_bytes);
    UINT lc=0, nsub=0, ntri_out=0; uint16_t *cpu_strip[64]={0};
    for (int k=0;k<subsets;k++) if (touched[k]) {
        uint16_t *dst=(uint16_t *)(ibdata+new_off[k]);
        cpu_strip[k]=strips+lc;
        for (UINT t=0;t<outc[k]/3u;t++) {
            dst[t*4]=outl[k][t*3]; dst[t*4+1]=outl[k][t*3+1]; dst[t*4+2]=outl[k][t*3+2]; dst[t*4+3]=0xFFFF;
        }
        memcpy(strips+lc,dst,new_cnt[k]*2u);
        lc+=new_cnt[k]; nsub++; ntri_out+=outc[k]/3u;
    }
    for (int k=0;k<64;k++) free(outl[k]);
    D3D11_BUFFER_DESC bd={ib_bytes,D3D11_USAGE_DEFAULT,D3D11_BIND_INDEX_BUFFER,0,0,0};
    D3D11_SUBRESOURCE_DATA init={ibdata,0,0};
    ID3D11Buffer *ib=NULL;
    HRESULT hr=ID3D11Device_CreateBuffer(device,&bd,&init,&ib);
    free(ibdata);
    if (FAILED(hr)) { free(ext); free(def); free(strips); mis_diag("refine: CreateBuffer IB failed 0x%lx",(unsigned long)hr); return false; }
    uint16_t *list=strips;
    /* vertex buffer replacement of the new size */
    typedef void (*Create)(void **, int, int);
    void *vb=NULL;
    NATIVE(Create,CREATE_VERTEX_BUFFER)(&vb,1,(int)(total*stride));
    if (!vb || !FIELD(ID3D11Buffer *,vb,0x18)) { DROP(ib); free(ext); free(def); free(list); return false; }
    /* shadow structs */
    refine_drop_shadow();
    refine.obj_copy=malloc(0x100); refine.meshes_copy=malloc((size_t)mesh_count*MESH_SIZE);
    refine.subs_copy=malloc((size_t)subsets*SUBMESH_SIZE);
    if (!refine.obj_copy || !refine.meshes_copy || !refine.subs_copy) { DROP(ib); free(ext); free(def); free(list); return false; }
    memcpy(refine.obj_copy,pp->object,0x100);
    refine.obj_plain=malloc(0x100); refine.meshes_plain=malloc((size_t)mesh_count*MESH_SIZE);
    if (refine.obj_plain && refine.meshes_plain) {
        memcpy(refine.obj_plain,pp->object,0x100);
        memcpy(refine.meshes_plain,meshes,(size_t)mesh_count*MESH_SIZE);
        *(uint8_t **)(refine.obj_plain+0x20)=refine.meshes_plain;
    }
    memcpy(refine.meshes_copy,meshes,(size_t)mesh_count*MESH_SIZE);
    memcpy(refine.subs_copy,subs,(size_t)subsets*SUBMESH_SIZE);
    *(uint8_t **)(refine.obj_copy+0x20)=refine.meshes_copy;
    uint8_t *m2=refine.meshes_copy+pp->mesh*MESH_SIZE;
    *(uint8_t **)(m2+0x18)=refine.subs_copy;
    *(int32_t *)(m2+0x28)=(int32_t)total;
    for (int k=0;k<subsets;k++) if (touched[k]) {
        uint8_t *s2=refine.subs_copy+k*SUBMESH_SIZE;
        *(int32_t *)(s2+0x34)=5;
        *(int32_t *)(s2+0x3c)=(int32_t)new_cnt[k];
        *(const uint16_t **)(s2+0x40)=cpu_strip[k];
        *(uint16_t *)(s2+0x6a)=(uint16_t)(total-1);
        *(uint32_t *)(s2+0x70)=new_off[k];
    }
    memcpy(refine.wrapper,refine.ib_wrapper_src,0x30);
    *(ID3D11Buffer **)(refine.wrapper+0x18)=ib;
    *(uint32_t *)(refine.wrapper+0x28)=ib_bytes;
    refine.ib=ib; refine.list=list; refine.list_count=lc;
    /* poke patch now works on the extended vertex set */
    refine_bury(pp->original,NULL,pp->replacement);
    free(pp->deformed);
    pp->original=ext; pp->deformed=def; pp->replacement=vb;
    poke_dirty_buffer=NULL;
    pp->bytes=total*stride; pp->count=total;
    memcpy(def,ext,(size_t)total*stride);
    refine.n_total=total; refine.center=center; refine.radius=Rsel; refine.sub=-1;
    refine.active=true; refine.mat_valid=false;
    mis_diag("refine: %u submesh(es), %d/%d triangles split x%d (longest edge %.1f mm, region %.0f mm): +%u vertices, %u triangles",
        nsub,nsel,nt,N,max_edge*1000.f,Rsel*1000.f,extra,ntri_out);
    return true;
}

static void refine_update(void) {
    refine_collect(false);
    if (!poke_patch.ready || request.poke_pressure<.013f || poke_cfg.refine_edge<=0.f || !device || !context) return;
    if (refine.active && refine.object==poke_patch.object && refine.mesh==(int)poke_patch.mesh) {
        TouchVec d=sub(request.poke_point,refine.center);
        if (dot(d,d)<(.35f*refine.radius)*(.35f*refine.radius)) return;
    }
    static unsigned last_try; static TouchVec last_center;
    TouchVec dc=sub(request.poke_point,last_center);
    if (touch_frame_no-last_try<20 && dot(dc,dc)<.005f*.005f) return;   /* failed recently here */
    last_try=touch_frame_no; last_center=request.poke_point;
    /* rebuild from the original vertices */
    if (refine.active && refine.pristine && refine.object==poke_patch.object) {
        /* restore the original-size patch arrays before rebuilding */
        uint8_t *o=malloc((size_t)refine.n_orig*poke_patch.stride), *d=malloc((size_t)refine.n_orig*poke_patch.stride);
        if (!o || !d) { free(o); free(d); return; }
        memcpy(o,refine.pristine,(size_t)refine.n_orig*poke_patch.stride);
        refine_bury(poke_patch.original,NULL,NULL); free(poke_patch.deformed);
        poke_patch.original=o; poke_patch.deformed=d; poke_patch.count=refine.n_orig; poke_patch.bytes=refine.n_orig*poke_patch.stride;
        poke_dirty_buffer=NULL;
        refine.active=false;
    }
    refine_build();
}

static UINT poke_dirty_count, poke_prev_lo, poke_prev_hi; static bool poke_full_upload=true;
static bool upload_patch_range(MeshPatch *patch, UINT lo, UINT hi) {
    ID3D11Buffer *buffer=FIELD(ID3D11Buffer *,patch->replacement,0x18);
    D3D11_BUFFER_DESC desc;
    ID3D11Buffer_GetDesc(buffer,&desc);
    { static int logged; if (!logged) { logged=1; mis_diag("poke: replacement vertex buffer usage %d",(int)desc.Usage); } }
    if (desc.Usage==D3D11_USAGE_DEFAULT && hi>lo) {
        if (hi>patch->bytes) hi=patch->bytes;
        D3D11_BOX box={lo,0,0,hi,1,1};
        ID3D11DeviceContext_UpdateSubresource(context,(ID3D11Resource *)buffer,0,&box,patch->deformed+lo,0,0);
        return true;
    }
    return upload_patch(patch);
}

/* Surface height (along the outward normal, negative = pressed in) at distance r from the centre. */
/* Skin over fat = a membrane on an elastic bed: away from the finger the dent is
   w(r) = w_a K0(r/lambda) / K0(a/lambda) (lambda grows with the fat thickness: the fat pushes back
   and the skin bridges over a wide, soft dimple). The skin only wraps the fingertip sphere inside
   the contact radius a, where the membrane's slope meets the sphere's; thin parts (small lambda)
   wrap the finger, fat ones touch just the tip. a(D), w_a(D) are tabulated each frame. */
static float bessel_i0(float x) { float t=(x/3.75f)*(x/3.75f);
    return 1.f+t*(3.5156229f+t*(3.0899424f+t*(1.2067492f+t*(.2659732f+t*(.0360768f+t*.0045813f))))); }
static float bessel_i1(float x) { float t=(x/3.75f)*(x/3.75f);
    return x*(.5f+t*(.87890594f+t*(.51498869f+t*(.15084934f+t*(.02658733f+t*(.00301532f+t*.00032411f)))))); }
static float bessel_k0(float x) {
    if (x<=2.f) { float y=x*x*.25f;
        return -logf(x*.5f)*bessel_i0(x)+(-.57721566f+y*(.42278420f+y*(.23069756f+y*(.03488590f+y*(.00262698f+y*(.00010750f+y*.0000074f)))))); }
    float y=2.f/x;
    return expf(-x)/sqrtf(x)*(1.25331414f+y*(-.07832358f+y*(.02189568f+y*(-.01062446f+y*(.00587872f+y*(-.00251540f+y*.00053208f)))))); }
static float bessel_k1(float x) {
    if (x<=2.f) { float y=x*x*.25f;
        return logf(x*.5f)*bessel_i1(x)+(1.f/x)*(1.f+y*(.15443144f+y*(-.67278579f+y*(-.18156897f+y*(-.01919402f+y*(-.00110404f+y*-.00004686f)))))); }
    float y=2.f/x;
    return expf(-x)/sqrtf(x)*(1.25331414f+y*(.23498619f+y*(-.03655620f+y*(.01504268f+y*(-.00780353f+y*(.00325614f+y*-.00068245f)))))); }

enum { MEM_TAB=48 };
static struct { float lambda, Rf, dmax, a[MEM_TAB], wa[MEM_TAB], k0a[MEM_TAB]; } mem;
static void membrane_prepare(float lambda, float Rf, float dmax) {
    mem.lambda=fmaxf(lambda,.0005f); mem.Rf=Rf; mem.dmax=fmaxf(dmax,1e-5f);
    for (int k=0;k<MEM_TAB;k++) {
        float D=mem.dmax*(float)k/(MEM_TAB-1);
        if (D<1e-6f) { mem.a[k]=0.f; mem.wa[k]=0.f; mem.k0a[k]=1.f; continue; }
        /* contact edge: membrane slope w_a K1/(lambda K0) = sphere slope a/sqrt(Rf^2-a^2) */
        float lo=1e-5f, hi=D>=Rf?Rf*.999f:fminf(Rf*.999f,sqrtf(2.f*Rf*D-D*D));
        for (int it=0;it<28;it++) {
            float a=.5f*(lo+hi), wa=D-(Rf-sqrtf(Rf*Rf-a*a)), x=a/mem.lambda;
            float f=wa*bessel_k1(x)/(mem.lambda*bessel_k0(x))-a/sqrtf(Rf*Rf-a*a);
            if (wa<=0.f || f<0.f) hi=a; else lo=a;
        }
        float a=lo;
        mem.a[k]=a; mem.wa[k]=D-(Rf-sqrtf(Rf*Rf-a*a)); mem.k0a[k]=bessel_k0(a/mem.lambda);
    }
}

static float poke_height(float r, float D, float a_unused, float Rf, float reach, float bulge) {
    (void)a_unused;
    float w;
    float fk=fminf(D/mem.dmax,1.f)*(MEM_TAB-1);
    int k=(int)fk; if (k>=MEM_TAB-1) k=MEM_TAB-2; float t=fk-k;
    float a=mem.a[k]+(mem.a[k+1]-mem.a[k])*t, wa=mem.wa[k]+(mem.wa[k+1]-mem.wa[k])*t;
    float k0a=mem.k0a[k]+(mem.k0a[k+1]-mem.k0a[k])*t;
    if (D>mem.dmax) { float s_=D/mem.dmax; a*=sqrtf(s_); wa*=s_; }
    if (r<=a) w=D-(Rf-sqrtf(fmaxf(0.f,Rf*Rf-r*r)));
    else w=k0a>1e-9f?wa*bessel_k0(r/mem.lambda)/k0a:0.f;
    float f=r/reach;                                            /* fade the tail out */
    float win=f<.5f?1.f:f>=1.f?0.f:({ float u=(f-.5f)*2.f; 1.f-u*u*(3.f-2.f*u); });
    float ring=bulge*D*expf(-((f-.8f)*(f-.8f))/(.15f*.15f));   /* a slight rise at the edge */
    return -w*win+ring;
}

/* poke_height tabulated over (depth, radius) once per frame; bilinear lookups in the vertex loop */
enum { PROF_D=48, PROF_R=192 };
static float prof[PROF_D][PROF_R], prof_rmax;
static void profile_prepare(float range, float bulge) {
    float rmax=range;
    for (int k=0;k<MEM_TAB;k++) rmax=fmaxf(rmax,3.f*mem.a[k]);
    prof_rmax=fmaxf(rmax,.001f);
    for (int k=0;k<PROF_D;k++) {
        float D=mem.dmax*(float)k/(PROF_D-1);
        float fk=fminf(D/mem.dmax,1.f)*(MEM_TAB-1); int kk=(int)fk; if (kk>=MEM_TAB-1) kk=MEM_TAB-2;
        float a=mem.a[kk]+(mem.a[kk+1]-mem.a[kk])*(fk-kk);
        float reach=fmaxf(range,3.f*a);
        for (int j=0;j<PROF_R;j++) {
            float r=prof_rmax*(float)j/(PROF_R-1);
            prof[k][j]=(D<1e-6f || r>reach)?0.f:poke_height(r,D,a,mem.Rf,reach,bulge);
        }
    }
}
static float profile_at(float r, float D) {
    if (r>=prof_rmax || D<=0.f) return 0.f;
    float fk=fminf(D/mem.dmax,1.f)*(PROF_D-1), fj=r/prof_rmax*(PROF_R-1);
    int k=(int)fk, j=(int)fj; if (k>=PROF_D-1) k=PROF_D-2; if (j>=PROF_R-1) j=PROF_R-2;
    float tk=fk-k, tj=fj-j;
    float a=prof[k][j]+(prof[k][j+1]-prof[k][j])*tj, b=prof[k+1][j]+(prof[k+1][j+1]-prof[k+1][j])*tj;
    float v=a+(b-a)*tk;
    if (D>mem.dmax) v*=D/mem.dmax;
    return v;
}

static void deform_poke(void) {
    bool had=poke_patch.changed;
    poke_patch.changed=false;
    if (!poke_patch.ready || request.poke_pressure<.013f) return;
    LARGE_INTEGER qf,q0,q1; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0);
    /* restore only what the last frame changed (the whole 5 MB copy + upload every frame stuttered in VR) */
    if (poke_dirty_buffer!=poke_patch.deformed || poke_dirty_count!=poke_patch.count) {
        memcpy(poke_patch.deformed,poke_patch.original,poke_patch.bytes);
        poke_dirty_buffer=poke_patch.deformed; poke_dirty_count=poke_patch.count;
        poke_prev_lo=0; poke_prev_hi=0; poke_full_upload=true;
    } else if (poke_prev_hi>poke_prev_lo) {
        memcpy(poke_patch.deformed+(size_t)poke_prev_lo*poke_patch.stride,poke_patch.original+(size_t)poke_prev_lo*poke_patch.stride,
               (size_t)(poke_prev_hi-poke_prev_lo)*poke_patch.stride);
    }
    UINT dirty_lo=UINT_MAX, dirty_hi=0;
    TouchVec center=request.poke_point, nn=unit(request.poke_normal);
    /* Height profile along the poke normal (x = r / R): a dent in the middle, a raised ring around
       it carrying roughly the displaced volume, and an outward sideways push near the rim. */
    bool mat=poke_mat_object==poke_patch.object && poke_mat_mesh==(int)poke_patch.mesh;
    refine_materials();
    UINT mn=mat?(poke_soft_n?poke_soft_n:(UINT)poke_mat_count):0;
    /* dent radius from the part under the centre (nearest vertex), eased so it doesn't jump */
    static float Rs; static const void *rs_object; static UINT rs_mesh;
    float Rt=poke_cfg.rad[PART_OTHER];
    UINT near_i=0; bool near_ok=false;
    if (mat) {
        float best=INFINITY;
        for (UINT i=0;i<poke_patch.count && i<mn;i++) {
            const float *v=(const float *)(poke_patch.original+i*poke_patch.stride);
            float dx=v[0]-center.x, dy=v[1]-center.y, dz=v[2]-center.z, e=dx*dx+dy*dy+dz*dz;
            if (e<best) { best=e; near_i=i; }
        }
        Rt=poke_rad[near_i]; near_ok=true;
    }
    if (!had || rs_object!=poke_patch.object || rs_mesh!=poke_patch.mesh) Rs=Rt;
    else Rs+=(Rt-Rs)*.25f;
    rs_object=poke_patch.object; rs_mesh=poke_patch.mesh;
    /* Fingertip pressed into soft tissue: inside the contact the surface takes the fingertip's
       (sphere) shape, outside it sags with a short soft tail, faded out over the part's range.
       Shear: the skin is gripped at the anchor and dragged toward the finger (and along an oblique
       push), so it stretches behind and piles up ahead (bulge ~ -divergence of the shift). */
    const float R=Rs, depth=poke_cfg.depth*request.poke_pressure, Rf=poke_cfg.tip_radius;
    const float range=fmaxf(2.5f*R,.004f), bulge=poke_cfg.bulge;
    poke_center_soft=near_ok?poke_soft[near_i]:poke_cfg.soft[PART_OTHER];
    float Dc=depth*poke_center_soft, ac=sqrtf(Rf*fmaxf(Dc,1e-6f));
    TouchVec e1=unit(cross(nn,fabsf(nn.y)<.9f?(TouchVec){0,1,0}:(TouchVec){1,0,0})), e2=cross(nn,e1);
    TouchVec anchor=request.poke_has_anchor?request.poke_anchor:center;
    TouchVec shear=sub(center,anchor); shear=sub(shear,scale(nn,dot(shear,nn)));
    /* finger direction (VR: controller finger axis; mouse: the drawn finger) in bind space */
    float fsin=1.f, fcos=0.f; TouchVec fdir_t={0,0,0}, faxis={0,0,0}; bool fvalid=false;
    {
        TouchVec w={0,0,0};
        if (dot(request.poke_push,request.poke_push)>.5f) w=request.poke_push;
        else if (touch_frame_no-mouse_finger_frame<=3) w=mouse_finger_dir;
        if (poke_rot_valid && dot(w,w)>.5f) {
            TouchVec b={dot(poke_rot[0],w),dot(poke_rot[1],w),dot(poke_rot[2],w)};   /* world -> bind */
            b=unit(b);
            faxis=b; fvalid=-dot(b,nn)>.05f;
            TouchVec bt=sub(b,scale(nn,dot(b,nn)));
            float l=sqrtf(dot(bt,bt));
            fsin=fminf(1.f,fmaxf(.25f,-dot(b,nn)));
            fcos=sqrtf(fmaxf(0.f,1.f-fsin*fsin));
            if (l>1e-4f) {
                bt=scale(bt,1.f/l);
                fdir_t=(TouchVec){dot(bt,e1),dot(bt,e2),0.f};
                shear=add(shear,scale(bt,Dc*poke_cfg.push_shear*fcos));   /* oblique push drags the skin ahead */
            } else fcos=0.f;
        }
    }
    shear=scale(shear,fminf(1.f,poke_center_soft));        /* stiff parts (fingers) hardly stretch */
    float L=fmaxf(2.f*ac,.008f);
    membrane_prepare(poke_cfg.fat_spread*R,Rf,depth*3.f+1e-5f);
    profile_prepare(range,bulge);
    { static unsigned lg; if (touch_frame_no-lg>60) { lg=touch_frame_no;
        int k=(int)(fminf(Dc/mem.dmax,1.f)*(MEM_TAB-1));
        mis_diag("poke: lambda %.1f mm, depth %.1f mm, contact radius %.1f mm",mem.lambda*1000.f,Dc*1000.f,mem.a[k]*1000.f); } }
    TouchVec sh_t={dot(shear,e1),dot(shear,e2),0.f};      /* shear in tangent coordinates */
    TouchVec an_t={dot(sub(anchor,center),e1),dot(sub(anchor,center),e2),0.f};
    float sb=poke_cfg.shear_bulge;
    UINT changed=0;
    for (UINT i=0;i<poke_patch.count;i++) {
        float soft=i<mn?poke_soft[i]:poke_cfg.soft[PART_OTHER];
        float D=depth*soft;
        if (D<1e-5f) continue;
        float *v=(float *)(poke_patch.deformed+i*poke_patch.stride);
        TouchVec p={v[0],v[1],v[2]}, d=sub(p,center);
        float along=dot(d,nn);
        if (fabsf(along)>.04f) continue;
        TouchVec n={v[3],v[4],v[5]};
        if (dot(n,nn)<-.2f) continue;                      /* not the far side of thin parts */
        float tx=dot(d,e1), ty=dot(d,e2);
        float a=sqrtf(Rf*D);
        float reach=fmaxf(range,3.f*a);
        float rx=tx-an_t.x, ry=ty-an_t.y;                   /* relative to the anchor */
        if (tx*tx+ty*ty>reach*reach && rx*rx+ry*ry>9.f*L*L) continue;
        /* height field in tangent coordinates (u,w) relative to the contact */
        /* the finger shaft also presses: spheres along the finger back from the tip, each shallower
           by its rise out of the skin; the deepest one wins (a groove toward the hand) */
        #define HF(u_,w_) ({ float u__=(u_), w__=(w_), au=u__-an_t.x, aw=w__-an_t.y; \
            float g=expf(-(au*au+aw*aw)/(L*L)); \
            float su=u__+sh_t.x*g, sw=w__+sh_t.y*g;           /* where this skin ends up, from the contact */ \
            float hp=profile_at(sqrtf(su*su+sw*sw),D); \
            if (fcos>.05f) for (int j_=1;j_<=3;j_++) { \
                float sj=(float)j_/3.f*D/fsin, Dj=D-sj*fsin; if (Dj<=1e-5f) break; \
                float cu=su+fdir_t.x*sj*fcos, cw=sw+fdir_t.y*sj*fcos; \
                float hj=profile_at(sqrtf(cu*cu+cw*cw),Dj); \
                if (hj<hp) hp=hj; } \
            float bz=2.f*sb*(sh_t.x*au+sh_t.y*aw)/L*g; \
            hp+(bz<0.f?.3f*bz:bz); })
        float h0=HF(tx,ty);
        float e=.0004f;
        float gx=(HF(tx+e,ty)-h0)/e, gy=(HF(tx,ty+e)-h0)/e;
        (void)a; (void)reach;
        #undef HF
        float g=expf(-(rx*rx+ry*ry)/(L*L));
        TouchVec slide=add(scale(e1,sh_t.x*g),scale(e2,sh_t.y*g));
        p=add(add(p,slide),scale(nn,h0));
        if (fvalid && request.poke_pressure>.05f) {
            /* the finger is solid: whatever is still inside its capsule is pushed out to its surface */
            float rf=poke_cfg.finger_radius;
            TouchVec tip=sub(center,scale(nn,Dc-.002f));
            TouchVec c0=sub(tip,scale(faxis,rf)), c1=sub(c0,scale(faxis,.07f));
            TouchVec seg=sub(c1,c0), rel=sub(p,c0);
            float t=fminf(1.f,fmaxf(0.f,dot(rel,seg)/dot(seg,seg)));
            TouchVec q=add(c0,scale(seg,t)), dq=sub(p,q);
            float dd=sqrtf(dot(dq,dq));
            if (dd<rf) {
                TouchVec out=dd>1e-5f?scale(dq,1.f/dd):scale(nn,-1.f);
                p=add(q,scale(out,rf));
            }
        }
        n=unit(sub(n,add(scale(e1,gx),scale(e2,gy))));
        v[0]=p.x; v[1]=p.y; v[2]=p.z;
        v[3]=n.x; v[4]=n.y; v[5]=n.z;
        changed++;
        if (i<dirty_lo) dirty_lo=i;
        if (i+1>dirty_hi) dirty_hi=i+1;
    }
    if (!changed) return;
    UINT up_lo=dirty_lo, up_hi=dirty_hi;
    if (poke_prev_hi>poke_prev_lo) { if (poke_prev_lo<up_lo) up_lo=poke_prev_lo; if (poke_prev_hi>up_hi) up_hi=poke_prev_hi; }
    if (poke_full_upload) { up_lo=0; up_hi=poke_patch.count; }
    poke_prev_lo=dirty_lo; poke_prev_hi=dirty_hi;
    poke_patch.changed=upload_patch_range(&poke_patch,up_lo*poke_patch.stride,up_hi*poke_patch.stride);
    if (poke_patch.changed) poke_full_upload=false;
    QueryPerformanceCounter(&q1);
    { static unsigned lg; static double acc; static int cnt; acc+=(double)(q1.QuadPart-q0.QuadPart)*1000.0/(double)qf.QuadPart; cnt++;
      if (touch_frame_no-lg>120) { lg=touch_frame_no; mis_diag("poke: deform %.2f ms/frame avg, %u vertices, upload %u KB",acc/cnt,changed,(up_hi-up_lo)*poke_patch.stride/1024u); acc=0; cnt=0; } }
    if (poke_patch.changed && !had) mis_diag("poke: deformed %u vertices of mesh %u (radius %.1f mm, materials %s)",changed,poke_patch.mesh,R*1000.f,mat?"yes":"no");
}

/* ---------------------------------------------------------------------------
   Local change: render-time skeleton edits, matched to the rob skeleton by bone name.
   - head / neck / body motion when the engine did not evaluate the skeleton this frame (FreeCamVR
     freeze): apply (current head matrix) * (last applied)^-1 to the matching bones.
   - hand grab: two-bone IK on the arm (upper arm / forearm subtrees).
   --------------------------------------------------------------------------- */
enum { CLS_HEAD=1, CLS_NECK=2, CLS_BODY=4, CLS_UPPER_L=8, CLS_FORE_L=16, CLS_UPPER_R=32, CLS_FORE_R=64,
       CLS_THIGH_L=128, CLS_SHIN_L=256, CLS_THIGH_R=512, CLS_SHIN_R=1024 };
/* limb index: 0 left arm, 1 right arm, 2 left leg, 3 right leg */
static const uint16_t limb_upper[4]={CLS_UPPER_L,CLS_UPPER_R,CLS_THIGH_L,CLS_THIGH_R};
static const uint16_t limb_lower[4]={CLS_FORE_L,CLS_FORE_R,CLS_SHIN_L,CLS_SHIN_R};
#define CLS_LIMBS (CLS_UPPER_L|CLS_FORE_L|CLS_UPPER_R|CLS_FORE_R|CLS_THIGH_L|CLS_SHIN_L|CLS_THIGH_R|CLS_SHIN_R)
static struct { const void *skin, *nodes; int count; bool body; uint16_t cls[MAX_BONES]; } bone_cls[MAX_SKIN_CACHE];
static int bone_cls_next;
static Matrix arm_x1[4], arm_x2[4];
static bool arm_ready;

/* Arm joint world positions, recorded from the skinning matrices of the last frame. */
static TouchVec arm_pos[4][3];
static unsigned arm_seen[4][3];

static int bone_side(const char *n) {
    if (strstr(n,"_l_") || (strlen(n)>2 && !strcmp(n+strlen(n)-2,"_l"))) return 0;
    if (strstr(n,"_r_") || (strlen(n)>2 && !strcmp(n+strlen(n)-2,"_r"))) return 1;
    return -1;
}

static bool upper_arm_name(const char *n) {
    return strstr(n,"kata") && (strstr(n,"_cu") || !strncmp(n,"j_kata_",7)) && strncmp(n,"n_skata_l_wj_cd_ex",18) &&
        strncmp(n,"n_skata_r_wj_cd_ex",18);
}

static bool forearm_name(const char *n) {
    return !strncmp(n,"j_ude",5) || strstr(n,"sude") || strstr(n,"hiji") || strstr(n,"kl_te") ||
        !strncmp(n,"nl_",3) || !strncmp(n,"j_te_",5) || !strncmp(n,"n_ste_",6);
}

static bool thigh_name(const char *n) {
    return !strncmp(n,"j_momo",6) || !strncmp(n,"n_momo_b",8) || !strncmp(n,"n_momo_c",8);
}

static bool shin_name(const char *n) {
    return !strncmp(n,"j_sune",6) || !strncmp(n,"kl_asi",6) || !strncmp(n,"kl_toe",6) ||
        !strncmp(n,"n_nude",6) || !strncmp(n,"n_hiza",6) || !strncmp(n,"e_sune",6);
}

void native_touch_limb_diag(void) {
    for (int s=0;s<4;s++)
        mis_diag("limb %d: joint ages %d %d %d frames (frame %u)",s,(int)(touch_frame_no-arm_seen[s][0]),
            (int)(touch_frame_no-arm_seen[s][1]),(int)(touch_frame_no-arm_seen[s][2]),touch_frame_no);
}

bool native_touch_arm_points(int side, TouchVec *shoulder, TouchVec *elbow, TouchVec *wrist) {
    if (side<0 || side>3) return false;
    for (int k=0;k<3;k++) if (touch_frame_no-arm_seen[side][k]>3) return false;
    *shoulder=arm_pos[side][0]; *elbow=arm_pos[side][1]; *wrist=arm_pos[side][2];
    return true;
}

/* Limb joints from the motion skeleton (rob bone nodes: +0 name, +8 matrix), which every costume is
   driven by; the costume skins only carry the bones their meshes are weighted to (some leg meshes
   only use n_*_ex helpers, so j_momo / j_sune / kl_asi were never found). Used once the node
   matrices are confirmed to be in the same (world) space as the skinned joints. */
enum { ROB_CHECK=15 };
static const char *const rob_check_name[ROB_CHECK]={"j_kata_l_wj_cu","j_ude_l_wj","kl_te_l_wj","j_kata_r_wj_cu","j_ude_r_wj","kl_te_r_wj",
    "j_momo_l_wj","j_sune_l_wj","kl_asi_l_wj_co","j_momo_r_wj","j_sune_r_wj","kl_asi_r_wj_co","kl_kosi_etc_wj","kl_mune_b_wj","j_kao_wj"};
static TouchVec skin_check_pos[ROB_CHECK]; static unsigned skin_check_frame[ROB_CHECK];
static const void *rob_equipment; static int rob_index[ROB_CHECK]; static int rob_state;   /* 0 unknown, 1 ok, -1 other space */
static void rob_joints(void) {
    /* node +0 is not a name, so the joints are identified by position: a skinned joint (j_momo,
       j_sune, j_kata, ...) sits exactly on its motion node. A joint no costume skin carries (the
       ankle kl_asi on this costume) is found as the node hanging off its parent joint's node
       (+0x10 = parent) farthest down the limb. */
    const void *equipment=request.actor?FIELD(const void *,request.actor,ACTOR_EQUIPMENT):NULL;
    const uint8_t *nodes=equipment?FIELD(const uint8_t *,equipment,0):NULL;
    if (!nodes || IsBadReadPtr(nodes,EQUIPMENT_BONE_COUNT*BONE_NODE_SIZE)) return;
    static TouchVec P[EQUIPMENT_BONE_COUNT]; static bool ok[EQUIPMENT_BONE_COUNT];
    for (int i=0;i<EQUIPMENT_BONE_COUNT;i++) {
        const Matrix *m=FIELD(const Matrix *,nodes+i*BONE_NODE_SIZE,8);
        ok[i]=m && !IsBadReadPtr(m,sizeof(Matrix));
        if (ok[i]) { P[i]=(TouchVec){(*m)[0][3],(*m)[1][3],(*m)[2][3]}; ok[i]=isfinite(P[i].x) && isfinite(P[i].y) && isfinite(P[i].z); }
    }
    if (equipment!=rob_equipment) { rob_equipment=equipment; for (int c=0;c<ROB_CHECK;c++) rob_index[c]=-1; rob_state=0; }
    /* map joints seen in a skin this frame or the last */
    for (int c=0;c<12;c++) {
        if (rob_index[c]>=0 || touch_frame_no-skin_check_frame[c]>2) continue;
        int best=-1; float bd=.02f*.02f;
        for (int i=0;i<EQUIPMENT_BONE_COUNT;i++) if (ok[i]) {
            TouchVec d=sub(P[i],skin_check_pos[c]); float e=dot(d,d);
            if (e<bd) { bd=e; best=i; }
        }
        if (best>=0) { rob_index[c]=best; mis_diag("rob skeleton: %s = node %d",rob_check_name[c],best); }
    }
    /* joints without a skin bone: the child of the previous joint farthest from it */
    for (int s2=0;s2<4;s2++) for (int k=1;k<3;k++) {
        int c=s2*3+k, parent=rob_index[c-1];
        if (rob_index[c]>=0 || parent<0 || !ok[parent]) continue;
        const uint8_t *pn=nodes+parent*BONE_NODE_SIZE;
        int best=-1; float bd=0.f;
        for (int i=0;i<EQUIPMENT_BONE_COUNT;i++) if (ok[i] && FIELD(const uint8_t *,nodes+i*BONE_NODE_SIZE,0x10)==pn) {
            TouchVec d=sub(P[i],P[parent]); float e=sqrtf(dot(d,d));
            if (e>bd && e>.12f && e<.8f) { bd=e; best=i; }
        }
        if (best>=0) { rob_index[c]=best; mis_diag("rob skeleton: %s = node %d (child of node %d, %.3f m)",rob_check_name[c],best,parent,bd); }
    }
    for (int c=0;c<12;c++) {
        int i=rob_index[c];
        if (i<0 || !ok[i]) continue;
        if (touch_frame_no-skin_check_frame[c]<=1) continue;     /* the skin has it: keep the skinned value */
        arm_pos[c/3][c%3]=P[i]; arm_seen[c/3][c%3]=touch_frame_no;
    }
}

static void record_arm_joints(const void *skin, const Matrix *original) {
    int n=FIELD(int32_t,skin,0x20);
    const char *const *names=FIELD(const char *const *,skin,0x10);
    const Matrix *inverse=FIELD(const Matrix *,skin,8);
    if (!names || !inverse || n<1 || n>MAX_BONES) return;
    {   /* once per skin: which limb-ish bones it has */
        static const void *seen[32]; static int ns;
        int q=0; while (q<ns && seen[q]!=skin) q++;
        if (q==ns && ns<32) { seen[ns++]=skin;
            char line[400]; int w=0;
            for (int i=0;i<n && w<360;i++) if (names[i] && (!strncmp(names[i],"j_momo",6) || !strncmp(names[i],"j_sune",6) ||
                !strncmp(names[i],"kl_asi",6) || !strncmp(names[i],"j_kata",6) || !strncmp(names[i],"kl_te",5)))
                w+=snprintf(line+w,sizeof(line)-w,"%s ",names[i]);
            mis_diag("limb bones in skin %p (%d bones): %s",skin,n,w?line:"(none)");
        }
    }
    static const char *const joint[4][3]={{"j_kata_l_wj_cu","j_ude_l_wj","kl_te_l_wj"},{"j_kata_r_wj_cu","j_ude_r_wj","kl_te_r_wj"},
        {"j_momo_l_wj","j_sune_l_wj","kl_asi_l_wj_co"},{"j_momo_r_wj","j_sune_r_wj","kl_asi_r_wj_co"}};
    /* other costumes name some of these differently (kl_asi_l_wj without _co, ...): fall back to the
       first bone with the same stem */
    static const char *const stem[4][3]={{"j_kata_l_","j_ude_l_","kl_te_l_"},{"j_kata_r_","j_ude_r_","kl_te_r_"},
        {"j_momo_l_","j_sune_l_","kl_asi_l_"},{"j_momo_r_","j_sune_r_","kl_asi_r_"}};
    bool got[4][3]={{0}};
    for (int i=0;i<n;i++) {
        if (!names[i]) continue;
        for (int s=0;s<4;s++) for (int k=0;k<3;k++) if (!strcmp(names[i],joint[s][k])) {
            arm_pos[s][k]=matrix_point(original+i,bind_origin(inverse+i));
            arm_seen[s][k]=touch_frame_no; got[s][k]=true;
        }
    }
    for (int i=0;i<n;i++) if (names[i])
        for (int c=0;c<ROB_CHECK;c++) if (!strcmp(names[i],rob_check_name[c])) {
            skin_check_pos[c]=matrix_point(original+i,bind_origin(inverse+i)); skin_check_frame[c]=touch_frame_no; }
    for (int s=0;s<4;s++) for (int k=0;k<3;k++) {
        if (got[s][k] || arm_seen[s][k]==touch_frame_no) continue;
        for (int i=0;i<n;i++) if (names[i] && !strncmp(names[i],stem[s][k],strlen(stem[s][k])) && strstr(names[i],"wj")) {
            arm_pos[s][k]=matrix_point(original+i,bind_origin(inverse+i));
            arm_seen[s][k]=touch_frame_no;
            static uint16_t logged; if (!(logged&(1u<<(s*3+k)))) { logged|=1u<<(s*3+k); mis_diag("limb %d joint %d: using %s",s,k,names[i]); }
            break;
        }
    }
}

/* Costume ex data (skin +0x18): +0x20 -> blocks {const char *signature ("EXP" "CNS" "OSG" "MOT" "CLS"),
   void *block}. Every block starts with its node: +0 parent bone name; EXP / CNS blocks name their
   own bone at +0x30. That parent link is how the game hangs armour plates, twist helpers and the
   like on the skeleton, so an unknown bone takes the class of the first classified bone up its chain. */
static int ex_parents(const void *skin, const char **child, const char **parent, int cap) {
    const uint8_t *ex=FIELD(const uint8_t *,skin,0x18);
    if (!ex || IsBadReadPtr(ex,0x30)) return 0;
    const uint8_t *blocks=FIELD(const uint8_t *,ex,0x20);
    if (!blocks) return 0;
    int n=0; static int logged_types;
    for (int b=0;b<1024 && n<cap;b++) {
        if (IsBadReadPtr(blocks+b*16,16)) break;
        const char *sig=FIELD(const char *,blocks+b*16,0);
        const uint8_t *blk=FIELD(const uint8_t *,blocks+b*16,8);
        const char *ss=probe_str(sig);
        if (!ss || strlen(ss)!=3 || !blk || IsBadReadPtr(blk,0x40)) break;
        const char *par=probe_str(FIELD(const char *,blk,0));
        if (!strcmp(ss,"EXP") || !strcmp(ss,"CNS")) {
            const char *nm=FIELD(const char *,blk,0x30);
            if (par && probe_str(nm)) { child[n]=nm; parent[n]=FIELD(const char *,blk,0); n++; }
        } else {
            int bit=!strcmp(ss,"OSG")?1:!strcmp(ss,"MOT")?2:!strcmp(ss,"CLS")?4:8;
            if (!(logged_types&bit)) {   /* layout of the other kinds, for later */
                logged_types|=bit;
                char tag[24]; snprintf(tag,sizeof(tag),"block %s",ss);
                probe_qwords(tag,blk,0x80);
            }
        }
    }
    return n;
}

static uint16_t name_class(const char *nm) {
    if (!nm) return 0;
    if (strstr(nm,"kubi")) return CLS_NECK;
    if (!strcmp(nm,"j_kao_wj") || !strncmp(nm,"cl_kao",6)) return CLS_HEAD;
    int side=bone_side(nm);
    if (side<0) return 0;
    if (forearm_name(nm)) return side?CLS_FORE_R:CLS_FORE_L;
    if (upper_arm_name(nm)) return side?CLS_UPPER_R:CLS_UPPER_L;
    if (shin_name(nm)) return side?CLS_SHIN_R:CLS_SHIN_L;
    if (thigh_name(nm)) return side?CLS_THIGH_R:CLS_THIGH_L;
    return 0;
}

static const uint16_t *classify_skin(const void *skin) {
    for (int i=0;i<MAX_SKIN_CACHE;i++) if (bone_cls[i].skin==skin) return bone_cls[i].cls;
    int n=FIELD(int32_t,skin,0x20);
    const char *const *names=FIELD(const char *const *,skin,0x10);
    const Matrix *inverse=FIELD(const Matrix *,skin,8);
    if (n<1 || n>MAX_BONES || !names || !inverse) return NULL;
    int slot=bone_cls_next; bone_cls_next=(bone_cls_next+1)%MAX_SKIN_CACHE;
    uint16_t *cls=bone_cls[slot].cls;
    bool has_head=false, has_body=false;
    for (int i=0;i<n;i++) {
        const char *nm=names[i];
        if (!nm) continue;
        if (!strcmp(nm,"j_kao_wj")) has_head=true;
        if (!strcmp(nm,"kl_mune_b_wj") || !strncmp(nm,"j_momo",6) || !strncmp(nm,"kl_kosi",7) ||
            !strncmp(nm,"j_mune",6) || !strncmp(nm,"j_sune",6)) has_body=true;
    }
    bool head_item=has_head && !has_body;
    int cache=skin_chains(skin);
    float head_y=INFINITY;
    for (int i=0;i<n;i++) if (names[i] && !strcmp(names[i],"j_kao_wj")) head_y=bind_origin(inverse+i).y;
    int heads=0, arms=0;
    for (int i=0;i<n;i++) {
        const char *nm=names[i];
        cls[i]=0;
        if (!nm) continue;
        bool body_name=!strcmp(nm,"kl_mune_b_wj") || !strncmp(nm,"j_momo",6) || !strncmp(nm,"kl_kosi",7) ||
            !strncmp(nm,"j_mune",6) || !strncmp(nm,"j_sune",6) || !strncmp(nm,"kl_mune",7);
        if (strstr(nm,"kubi")) cls[i]=CLS_NECK;
        else if (head_item || !strcmp(nm,"j_kao_wj")) cls[i]=CLS_HEAD;
        /* face rig bones in skins that also carry neck / chest bones: everything at head height */
        else if (!body_name && bind_origin(inverse+i).y>=head_y-.03f && !forearm_name(nm) && !upper_arm_name(nm))
            cls[i]=CLS_HEAD;
        else if (cache<0 || skin_cache[cache].chain[i]<0) {
            int side=bone_side(nm);
            if (side>=0 && forearm_name(nm)) cls[i]=side?CLS_FORE_R:CLS_FORE_L;
            else if (side>=0 && upper_arm_name(nm)) cls[i]=side?CLS_UPPER_R:CLS_UPPER_L;
            else if (side>=0 && shin_name(nm)) cls[i]=side?CLS_SHIN_R:CLS_SHIN_L;
            else if (side>=0 && thigh_name(nm)) cls[i]=side?CLS_THIGH_R:CLS_THIGH_L;
        }
    }
    /* unknown non-chain bones: follow the costume's own parent links up to a classified bone */
    {
        static const char *child[1024], *parent[1024];
        int np=ex_parents(skin,child,parent,1024), inherited=0;
        for (int i=0;i<n && np>0;i++) {
            if (cls[i] || !names[i] || (cache>=0 && skin_cache[cache].chain[i]>=0)) continue;
            const char *cur=names[i];
            for (int depth=0;depth<16 && cur;depth++) {
                int q=0; while (q<np && strcmp(child[q],cur)) q++;
                if (q==np) break;
                const char *par=parent[q];
                uint16_t c=0;
                for (int j=0;j<n;j++) if (names[j] && !strcmp(names[j],par)) { c=cls[j]; break; }
                if (!c) c=name_class(par);
                if (c) { cls[i]=c; inherited++; break; }
                cur=par;
            }
        }
        mis_diag("ex parents: skin %p, %d links, %d bones classified through their parent",skin,np,inherited);
    }
    for (int i=0;i<n;i++) { if (cls[i]&CLS_HEAD) heads++; if (cls[i]&CLS_LIMBS) arms++; }
    if (!has_body && !head_item) {
        char line[900]; int len=0;
        for (int i=0;i<n && len<850;i++) if (!cls[i] && names[i]) len+=snprintf(line+len,sizeof line-len,"%s ",names[i]);
        mis_diag("unclassified bones in skin %p: %s",skin,len?line:"(none)");
    }
    mis_diag("bone classes: skin %p %d bones, head item %d, head %d, limbs %d",skin,n,(int)head_item,heads,arms);
    bone_cls[slot].skin=skin; bone_cls[slot].count=n; bone_cls[slot].body=has_body;
    return cls;
}

static void rigid_inverse(Matrix *out, const Matrix *m) {
    Matrix r={{0}};
    for (int i=0;i<3;i++) for (int j=0;j<3;j++) r[i][j]=(*m)[j][i];
    for (int i=0;i<3;i++) r[i][3]=-(r[i][0]*(*m)[0][3]+r[i][1]*(*m)[1][3]+r[i][2]*(*m)[2][3]);
    r[3][3]=1.f;
    memcpy(out,r,sizeof(Matrix));
}

static void rotation_between(Matrix *out, TouchVec from, TouchVec to, TouchVec pivot) {
    memcpy(out,identity,sizeof(Matrix));
    TouchVec a=unit(from), b=unit(to), axis=cross(a,b);
    float sine=sqrtf(dot(axis,axis));
    if (sine<1e-6f) return;
    rotation_around(out,scale(axis,1.f/sine),pivot,atan2f(sine,dot(a,b)));
}

/* Called once per frame from native_touch_frame. */
/* Character frame from the hips / shoulders: right, up (spine), forward. */
static bool body_frame(TouchVec *right, TouchVec *up, TouchVec *forward);
/* Torso grab: grabbing the chest / back / belly leans the upper body about the lower back; grabbing
   the hips tilts the whole body about the feet. Bones blend in with their height above the pivot,
   so the spine bends instead of breaking. */
static bool body_ready; static TouchVec body_P, body_up, body_k; static float body_theta, body_h0, body_h1;
/* hip drag: the pelvis moves with the hand, the feet stay planted (both legs IK), the trunk is
   dragged along behind it (turned back about the moved pelvis so the head lags) */
static bool body_hip; static Matrix body_T, body_leg1[2], body_leg2[2];
static void frame_rotation(Matrix *out, TouchVec x0, TouchVec y0, TouchVec x1, TouchVec y1, TouchVec pivot);
static void prepare_body(void) {
    body_ready=false; body_hip=false;
    if (!request.body_grab || request.body_blend<.002f) return;
    TouchVec r,u,f, lh,lk,la, rh,rk,ra;
    if (!body_frame(&r,&u,&f) || !native_touch_arm_points(2,&lh,&lk,&la) || !native_touch_arm_points(3,&rh,&rk,&ra)) return;
    TouchVec H=scale(add(lh,rh),.5f);
    float hg=dot(sub(request.body_point,H),u);
    float maxa;
    if (hg<=.06f) {
        TouchVec T=scale(sub(request.body_target,request.body_point),request.body_blend);
        float tl=sqrtf(dot(T,T));
        if (tl>.15f) T=scale(T,.15f/tl);                                   /* the pelvis moves <= 15 cm */
        memcpy(body_T,identity,sizeof(Matrix)); translate(&body_T,T);
        TouchVec legs[2][3]={{lh,lk,la},{rh,rk,ra}};
        for (int s=0;s<2;s++) {
            TouchVec S=legs[s][0], E=legs[s][1], W=legs[s][2], S2=add(S,T);
            float a=sqrtf(dot(sub(E,S),sub(E,S))), b=sqrtf(dot(sub(W,E),sub(W,E)));
            TouchVec reach=sub(W,S2);
            float d=clamp(sqrtf(dot(reach,reach)),fabsf(a-b)+.002f,a+b-.002f);
            TouchVec uu=unit(reach);
            TouchVec pole=add(f,scale(u,dot(uu,f)));
            TouchVec v=unit(sub(pole,scale(uu,dot(pole,uu))));
            float along=(a*a+d*d-b*b)/(2.f*d), h=sqrtf(fmaxf(0.f,a*a-along*along));
            TouchVec E2=add(add(S2,scale(uu,along)),scale(v,h)), W2=add(S2,scale(uu,d));
            TouchVec l0=unit(sub(W,S)), q0=sub(E,S); q0=sub(q0,scale(l0,dot(q0,l0)));
            if (dot(q0,q0)<1e-4f) q0=sub(f,scale(l0,dot(f,l0)));
            TouchVec n0=unit(cross(l0,unit(q0))), n1=unit(cross(uu,v));
            Matrix R1; frame_rotation(&R1,unit(sub(E,S)),n0,unit(sub(E2,S2)),n1,S);
            multiply(&body_leg1[s],&body_T,&R1);
            TouchVec W1=matrix_point(&body_leg1[s],W);
            Matrix R2; rotation_between(&R2,sub(W1,E2),sub(W2,E2),E2);
            multiply(&body_leg2[s],&R2,&body_leg1[s]);
        }
        /* trunk: turned back about the moved pelvis so the head follows only ~40 % */
        TouchVec ls,le,lw,rs,re,rw;
        TouchVec top=add(H,scale(u,.55f));
        if (native_touch_arm_points(0,&ls,&le,&lw) && native_touch_arm_points(1,&rs,&re,&rw))
            top=add(scale(add(ls,rs),.5f),scale(u,.2f));
        TouchVec P2=add(H,T), from=sub(add(top,T),P2), to=sub(add(top,scale(T,.4f)),P2);
        TouchVec k=cross(unit(from),unit(to)); float sn=sqrtf(dot(k,k));
        body_P=P2; body_up=u; body_h0=.02f; body_h1=.30f;
        if (sn>1e-6f) { body_k=scale(k,1.f/sn); body_theta=atan2f(sn,dot(unit(from),unit(to))); }
        else { body_k=u; body_theta=0.f; }
        body_hip=true; body_ready=true;
        return;
    }
    body_P=add(H,scale(u,.08f)); body_h0=0.f; body_h1=.12f; maxa=.61f;          /* lean, <= 35 deg */
    TouchVec goal=add(request.body_point,scale(sub(request.body_target,request.body_point),request.body_blend));
    TouchVec a=unit(sub(request.body_point,body_P)), b=unit(sub(goal,body_P)), k=cross(a,b);
    float s=sqrtf(dot(k,k));
    if (s<1e-5f) return;
    body_k=scale(k,1.f/s); body_theta=fminf(atan2f(s,dot(a,b)),maxa); body_up=u;
    body_ready=true;
}
static bool body_frame(TouchVec *right, TouchVec *up, TouchVec *forward) {
    TouchVec ls,le,lw,rs,re,rw,lh,lk,la,rh,rk,ra;
    if (!native_touch_arm_points(2,&lh,&lk,&la) || !native_touch_arm_points(3,&rh,&rk,&ra)) return false;
    TouchVec r=sub(rh,lh);
    if (dot(r,r)<1e-6f) return false;
    TouchVec u={0,1,0};
    if (native_touch_arm_points(0,&ls,&le,&lw) && native_touch_arm_points(1,&rs,&re,&rw)) {
        TouchVec spine=sub(scale(add(ls,rs),.5f),scale(add(lh,rh),.5f));
        if (dot(spine,spine)>.01f) u=unit(spine);
    }
    r=unit(sub(r,scale(u,dot(r,u))));
    *right=r; *up=u; *forward=cross(u,r);
    return true;
}

/* Keep direction d (any length) inside a cone-ish box of the body frame:
   lo/hi bounds on the unit components along forward, up and right (outward for side). */
static TouchVec clamp_direction(TouchVec d, TouchVec fwd, TouchVec up, TouchVec out,
                                float fwd_min, float up_max, float out_min) {
    float l=sqrtf(dot(d,d));
    if (l<1e-6f) return d;
    TouchVec t=scale(d,1.f/l);
    for (int it=0;it<3;it++) {
        float f=dot(t,fwd), u=dot(t,up), o=dot(t,out);
        if (f<fwd_min) t=add(t,scale(fwd,fwd_min-f));
        if (u>up_max) t=sub(t,scale(up,u-up_max));
        if (o<out_min) t=add(t,scale(out,out_min-o));
        t=unit(t);
    }
    return scale(t,l);
}

/* rotation about pivot taking frame (x0, y0) to (x1, y1) (y made perpendicular to x) */
static void frame_rotation(Matrix *out, TouchVec x0, TouchVec y0, TouchVec x1, TouchVec y1, TouchVec pivot) {
    TouchVec a1=unit(x0), a2=unit(sub(y0,scale(a1,dot(y0,a1)))), a3=cross(a1,a2);
    TouchVec b1=unit(x1), b2=unit(sub(y1,scale(b1,dot(y1,b1)))), b3=cross(b1,b2);
    if (dot(a2,a2)<.5f || dot(b2,b2)<.5f) { rotation_between(out,x0,x1,pivot); return; }
    memcpy(out,identity,sizeof(Matrix));
    const TouchVec A[3]={a1,a2,a3}, B[3]={b1,b2,b3};
    for (int r=0;r<3;r++) for (int c=0;c<3;c++) {
        float acc=0.f;
        for (int k=0;k<3;k++) {
            float br=r==0?B[k].x:r==1?B[k].y:B[k].z, ac=c==0?A[k].x:c==1?A[k].y:A[k].z;
            acc+=br*ac;
        }
        (*out)[r][c]=acc;
    }
    TouchVec rp=rotate(out,pivot);
    (*out)[0][3]=pivot.x-rp.x; (*out)[1][3]=pivot.y-rp.y; (*out)[2][3]=pivot.z-rp.z;
}

static void prepare_arm(void) {
    arm_ready=false;
    int s=request.arm_side;
    if (s<0 || s>3 || request.arm_blend<.002f) return;
    TouchVec S,E,W;
    if (!native_touch_arm_points(s,&S,&E,&W)) return;
    float a=sqrtf(dot(sub(E,S),sub(E,S))), b=sqrtf(dot(sub(W,E),sub(W,E)));
    if (a<.01f || b<.01f) return;
    TouchVec bright,bup,bfwd;
    bool frame=body_frame(&bright,&bup,&bfwd);
    bool leg=s>=2;
    { static int logged=-1;
      if (frame && logged!=s) { logged=s;
        TouchVec line=unit(sub(W,S)), q=sub(E,S); q=sub(q,scale(line,dot(q,line)));
        mis_diag("body frame side %d: joint offset along forward %+.3f m, along up %+.3f m (knees should be > 0)",s,dot(q,bfwd),dot(q,bup)); } }
    TouchVec bout=frame?((s&1)?bright:scale(bright,-1.f)):(TouchVec){0,0,0};
    if (request.arm_mode==1) {
        /* aim: rotate the whole limb about the root so the grabbed point follows */
        TouchVec goal=add(request.arm_point,scale(sub(request.arm_target,request.arm_point),request.arm_blend));
        Matrix r0;
        rotation_between(&r0,sub(request.arm_point,S),sub(goal,S),S);
        if (frame && leg) {
            /* hip range: back <= ~30 deg, front up to ~30 deg above horizontal, across the body <= ~20 deg */
            TouchVec thigh=sub(matrix_point(&r0,E),S);
            TouchVec lim=clamp_direction(thigh,bfwd,bup,bout,-.5f,.5f,-.34f);
            Matrix r1; rotation_between(&r1,thigh,lim,S);
            multiply(&arm_x1[s],&r1,&r0);
        } else memcpy(arm_x1[s],r0,sizeof(Matrix));
        memcpy(arm_x2[s],arm_x1[s],sizeof(Matrix));
        arm_ready=true;
        return;
    }
    { static int logged_side=-1; if (logged_side!=s) { logged_side=s; mis_diag("arm IK side %d: upper %.3f m, forearm %.3f m",s,a,b); } }
    TouchVec target=add(W,scale(sub(request.arm_target,W),request.arm_blend));
    TouchVec reach=sub(target,S);
    float d=clamp(sqrtf(dot(reach,reach)),fabsf(a-b)+.002f,a+b-.002f);
    TouchVec u=unit(reach);
    /* Bend direction: anatomical when the body frame is known (knees forward, elbows back and down),
       so a nearly straight limb never folds the wrong way. */
    TouchVec pole;
    if (frame) {
        if (leg) pole=add(bfwd,scale(bup,dot(u,bfwd)));
        else pole=add(add(scale(bfwd,-1.f),scale(bup,-.5f+dot(u,bup)*-.5f)),scale(bout,.3f));
    } else pole=sub(E,S);
    TouchVec v=unit(sub(pole,scale(u,dot(pole,u))));
    if (dot(v,v)<.5f) { TouchVec q=sub(E,S); v=unit(sub(q,scale(u,dot(q,u)))); }
    if (dot(v,v)<.5f) v=unit(cross(u,(TouchVec){0,1,0}));
    float along=(a*a+d*d-b*b)/(2.f*d), h=sqrtf(fmaxf(0.f,a*a-along*along));
    TouchVec E2=add(add(S,scale(u,along)),scale(v,h));
    TouchVec W2=add(S,scale(u,d));
    if (frame && leg) {
        /* hip range as in aim mode; then the shin points at the target but never bends the knee backward */
        TouchVec thigh=clamp_direction(sub(E2,S),bfwd,bup,bout,-.5f,.5f,-.34f);
        E2=add(S,thigh);
        TouchVec td=unit(thigh), shin=unit(sub(add(S,scale(u,d)),E2));
        TouchVec kp=unit(sub(bfwd,scale(td,dot(bfwd,td))));    /* knee front, perpendicular to the thigh */
        if (dot(shin,kp)>0.f) { shin=sub(shin,scale(kp,dot(shin,kp))); shin=dot(shin,shin)>1e-6f?unit(shin):td; }
        W2=add(E2,scale(shin,b));
    }
    /* Knee / elbow are hinges: carry the bend plane with the upper bone (a shortest-arc turn of the
       thigh let it twist, so the foot turned out on a high leg lift), then fold the lower bone in that
       plane. Bend-plane normal = upper-bone direction x knee offset (anatomical pole if straight). */
    TouchVec n0, n1;
    {
        TouchVec l0=unit(sub(W,S)), q0=sub(E,S); q0=sub(q0,scale(l0,dot(q0,l0)));
        if (dot(q0,q0)<.01f*.01f) {
            TouchVec p0=frame?(leg?add(bfwd,scale(bup,dot(l0,bfwd))):add(add(scale(bfwd,-1.f),scale(bup,-.5f+dot(l0,bup)*-.5f)),scale(bout,.3f))):v;
            q0=sub(p0,scale(l0,dot(p0,l0)));
        }
        n0=unit(cross(l0,unit(q0)));
        TouchVec l1=unit(sub(W2,S)), q1=sub(E2,S); q1=sub(q1,scale(l1,dot(q1,l1)));
        if (dot(q1,q1)<.01f*.01f) q1=v;
        n1=unit(cross(l1,unit(q1)));
    }
    frame_rotation(&arm_x1[s],unit(sub(E,S)),n0,unit(sub(E2,S)),n1,S);
    TouchVec W1=matrix_point(&arm_x1[s],W);
    Matrix r2;
    rotation_between(&r2,sub(W1,E2),sub(W2,E2),E2);
    multiply(&arm_x2[s],&r2,&arm_x1[s]);
    arm_ready=true;
}

static float segment_distance(TouchVec p, TouchVec a, TouchVec b) {
    TouchVec ab=sub(b,a);
    float l=dot(ab,ab);
    float t=l>1e-8f?clamp(dot(sub(p,a),ab)/l,0.f,1.f):0.f;
    TouchVec d=sub(p,add(a,scale(ab,t)));
    return sqrtf(dot(d,d));
}

static bool skeleton_frozen(void) {
    return touch_frame_no-actor_ctrl_frame>1;
}

static const Matrix *skeleton_bones(const void *object, const Matrix *bones, const Matrix *original) {
    if (!request.actor) return bones;
    int k=0;
    while (k<actor_item_count && actor_items[k].object!=object) k++;
    if (k==actor_item_count) {
        static const void *told[16]; static int nt;
        int q=0; while (q<nt && told[q]!=object) q++;
        if (q==nt && nt<16) { told[nt++]=object; mis_diag("skeleton: skinned object %p of the target is not an actor item%s",object,object==outfit.object?" (OUTER)":""); }
        return bones;
    }
    const void *skin=actor_items[k].skin;
    if (original) record_arm_joints(skin,original);
    const TouchHeadMotion *motion=&request.head;
    bool head_moving=dot(motion->torso_angles,motion->torso_angles)>.000001f ||
        dot(motion->shift,motion->shift)>.00000008f || fabsf(motion->pitch)+fabsf(motion->yaw)+fabsf(motion->roll)>.0018f;
    bool frozen=skeleton_frozen() && (head_moving || applied_nonidentity);
    bool arm=arm_ready, bodyg=body_ready;
    if (!frozen && !arm && !bodyg) return bones;
    const uint16_t *cls=classify_skin(skin);
    if (!cls) return bones;
    int n=FIELD(int32_t,skin,0x20);
    uint16_t want=(frozen?(CLS_HEAD|CLS_NECK):0)|(arm?(limb_upper[request.arm_side]|limb_lower[request.arm_side]):0);
    /* Held props (microphone etc.): unclassified bones currently within 15 cm of the wrist follow the forearm. */
    static bool near_wrist[MAX_BONES];
    bool any_near=false;
    const Matrix *inverse=FIELD(const Matrix *,skin,8);
    bool prop_skin=false;
    for (int c=0;c<MAX_SKIN_CACHE;c++) if (bone_cls[c].skin==skin) prop_skin=!bone_cls[c].body;
    int chain_cache=skin_chains(skin);
    for (int b=0;b<n;b++) {
        near_wrist[b]=false;
        if (!arm || request.arm_side>1 || !prop_skin || cls[b] || !original || !inverse) continue;
        if (chain_cache>=0 && skin_cache[chain_cache].chain[b]>=0) continue;
        TouchVec d=sub(matrix_point(original+b,bind_origin(inverse+b)),arm_pos[request.arm_side][2]);
        if (dot(d,d)<.15f*.15f) { near_wrist[b]=true; any_near=true; }
    }
    /* Cloth attached to the moving limb (sleeves, a skirt on a lifted leg): physics-chain joints of
       chains whose root lies within 7 cm of the limb follow the nearest limb segment, weighted by
       distance (elastic: near joints follow, far joints lag). */
    static float cloth_w[MAX_BONES];
    static uint8_t cloth_seg[MAX_BONES];
    bool any_cloth=false;
    if (arm && original && inverse) {
        int s=request.arm_side;
        TouchVec S=arm_pos[s][0], E=arm_pos[s][1], W=arm_pos[s][2];
        TouchVec W2=add(W,scale(unit(sub(W,E)),.12f));
        static int16_t chain_root_ok[MAX_CHAINS];
        for (int c=0;c<MAX_CHAINS;c++) chain_root_ok[c]=-1;
        for (int b=0;b<n;b++) {
            cloth_w[b]=0.f;
            int ch=chain_cache>=0?skin_cache[chain_cache].chain[b]:-1;
            if (cls[b]&(CLS_HEAD|CLS_LIMBS)) continue;
            if (ch<0) {
                /* accessory skins (sleeves, arm covers): every other bone follows by distance */
                if (!prop_skin) continue;
                TouchVec p=matrix_point(original+b,bind_origin(inverse+b));
                float du=segment_distance(p,S,E), dl=segment_distance(p,E,W2);
                float d=fminf(du,dl);
                cloth_w[b]=expf(-(d*d)/(.09f*.09f));
                cloth_seg[b]=dl<du;
                if (cloth_w[b]>.01f) any_cloth=true;
                continue;
            }
            if (chain_root_ok[ch]<0) {
                int root=b, ri=1<<30;
                for (int j=0;j<n;j++) if (skin_cache[chain_cache].chain[j]==ch && skin_cache[chain_cache].index[j]<ri) { ri=skin_cache[chain_cache].index[j]; root=j; }
                TouchVec rp=matrix_point(original+root,bind_origin(inverse+root));
                float d=fminf(segment_distance(rp,S,E),segment_distance(rp,E,W2));
                const char *cn=native_touch_chain_name(ch);
                bool sleeve=s<2 && (strstr(cn,"sleeve") || strstr(cn,"sode"));
                chain_root_ok[ch]=sleeve || d<.10f;
            }
            if (!chain_root_ok[ch]) continue;
            TouchVec p=matrix_point(original+b,bind_origin(inverse+b));
            float du=segment_distance(p,S,E), dl=segment_distance(p,E,W2);
            float d=fminf(du,dl);
            cloth_w[b]=expf(-(d*d)/(.10f*.10f));
            cloth_seg[b]=dl<du;
            if (cloth_w[b]>.01f) any_cloth=true;
        }
    }
    int i=0;
    while (i<n && !(cls[i]&want)) i++;
    if ((i==n && !any_near && !any_cloth && !bodyg) || chain_pose_used>=CHAIN_POSE_SLOTS) return bones;
    Matrix delta_head, delta_neck;
    if (frozen) {
        Matrix now_body, now_neck, now_head, inv;
        const Matrix *ah=applied_valid?&applied_head:&identity, *an=applied_valid?&applied_neck:&identity;
        head_matrices(motion,&now_body,&now_neck,&now_head);
        rigid_inverse(&inv,ah); multiply(&delta_head,&now_head,&inv);
        rigid_inverse(&inv,an); multiply(&delta_neck,&now_neck,&inv);
    }
    Matrix *pose=chain_pose[pose_buffer][chain_pose_used++];
    memcpy(pose,bones,n*sizeof(Matrix));
    for (i=0;i<n;i++) {
        uint16_t c=cls[i];
        if (frozen) {
            if (c&CLS_HEAD) multiply(pose+i,&delta_head,pose+i);
            else if (c&CLS_NECK) multiply(pose+i,&delta_neck,pose+i);
        }
        if (arm) {
            int s=request.arm_side;
            uint16_t up=limb_upper[s], fo=limb_lower[s];
            if ((c&fo) || (s<2 && near_wrist[i])) multiply(pose+i,&arm_x2[s],pose+i);
            else if (c&up) multiply(pose+i,&arm_x1[s],pose+i);
            else if (any_cloth && cloth_w[i]>.01f) {
                const Matrix *x=cloth_seg[i]?&arm_x2[s]:&arm_x1[s];
                if (cloth_w[i]>.95f) multiply(pose+i,x,pose+i);
                else {
                    TouchVec p=matrix_point(original+i,bind_origin(inverse+i));
                    TouchVec d=scale(sub(matrix_point(x,p),p),cloth_w[i]);
                    pose[i][0][3]+=d.x; pose[i][1][3]+=d.y; pose[i][2][3]+=d.z;
                }
            }
        }
        if (bodyg && original && inverse) {
            /* arms (and what hangs on them) move with their shoulder, not by their own height: hands
               hanging below the pivot were left behind */
            TouchVec p=matrix_point(original+i,bind_origin(inverse+i));
            int arm_of=(c&(CLS_UPPER_L|CLS_FORE_L))?0:(c&(CLS_UPPER_R|CLS_FORE_R))?1:-1;
            if (arm_of<0 && !(c&CLS_LIMBS))
                for (int sd=0;sd<2 && arm_of<0;sd++) {
                    TouchVec W2_=add(arm_pos[sd][2],scale(unit(sub(arm_pos[sd][2],arm_pos[sd][1])),.12f));
                    if (fminf(segment_distance(p,arm_pos[sd][0],arm_pos[sd][1]),segment_distance(p,arm_pos[sd][1],W2_))<.10f) arm_of=sd;
                }
            TouchVec q=arm_of>=0?arm_pos[arm_of][0]:p;
            if (body_hip) {
                if (c&(CLS_THIGH_L|CLS_SHIN_L|CLS_THIGH_R|CLS_SHIN_R)) {
                    int sd=(c&(CLS_THIGH_R|CLS_SHIN_R))?1:0;
                    multiply(pose+i,(c&(CLS_SHIN_L|CLS_SHIN_R))?&body_leg2[sd]:&body_leg1[sd],pose+i);
                    continue;
                }
                multiply(pose+i,&body_T,pose+i);
                TouchVec qq=add(q,(TouchVec){body_T[0][3],body_T[1][3],body_T[2][3]});
                float h=dot(sub(qq,body_P),body_up);
                float w=h<=body_h0?0.f:h>=body_h1?1.f:({ float t=(h-body_h0)/(body_h1-body_h0); t*t*(3.f-2.f*t); });
                if (w>0.f && body_theta>0.f) {
                    Matrix rr; memcpy(rr,identity,sizeof(Matrix));
                    rotation_around(&rr,body_k,body_P,body_theta*w);
                    multiply(pose+i,&rr,pose+i);
                }
                continue;
            }
            float h=dot(sub(q,body_P),body_up);
            float w=h<=body_h0?0.f:h>=body_h1?1.f:({ float t=(h-body_h0)/(body_h1-body_h0); t*t*(3.f-2.f*t); });
            if (w>0.f) {
                Matrix rr; memcpy(rr,identity,sizeof(Matrix));
                rotation_around(&rr,body_k,body_P,body_theta*w);
                multiply(pose+i,&rr,pose+i);
            }
        }
    }
    return pose;
}

static void submit_touch(void *object, const Matrix *transform, const VertexBuffer *vertices,
    const void *indices, const void *textures, const void *color, const Matrix *bones,
    const void *morph, const VertexBuffer *morph_vertices, float morph_weight, int instance_count,
    const Matrix *instances, uint64_t option_a, uint64_t option_b, void *callback,
    const void *callback_data, bool skinned) {
    submit_calls++;
    {
        int w=equip_depth>0?(equip_mine?0:1):2;
        equip_stats[w]++;
        if (equip_hook_ok && w==1) {   /* another character's item: leave it untouched */
            submit_object(object,transform,vertices,indices,textures,color,bones,morph,morph_vertices,
                          morph_weight,instance_count,instances,option_a,option_b,callback,callback_data,skinned);
            return;
        }
    }
    if (request.actor && outfit.object) {
        static const void *seen[48]; static int seen_n; static const void *seen_outfit;
        if (seen_outfit!=outfit.object) { seen_n=0; seen_outfit=outfit.object; }
        int k=0; while (k<seen_n && seen[k]!=object) k++;
        if (k==seen_n && seen_n<48) {
            seen[seen_n++]=object;
            mis_diag("submit: obj=%p bones=%p skinned=%d %s%s meshes=%d",object,(const void*)bones,(int)skinned,
                object==outfit.object?"<OUTER> ":"",object==head_object?"<HEAD> ":"",
                object?FIELD(int32_t,object,0x18):-1);
        }
    }
    const Matrix *original_bones=bones;
    if (outfit.object && object==outfit.object && bones) {
        update_surfaces(bones);
        if (outfit.ready) bones=move_outfit(bones);
        bones=move_skirt(bones);
    }
    if (bones && object==skirt.hand) bones=move_skirt_hands(bones);
    if (request.actor && original_bones && skinned) {
        int k=0;
        while (k<actor_item_count && actor_items[k].object!=object) k++;
        if (k<actor_item_count) {
            int bone_count=FIELD(int32_t,actor_items[k].skin,0x20);
            if (bone_count>0 && bone_count<=MAX_BONES) {
                if (request.pick && pick_state.active) pick_object(object,original_bones,bone_count);
                track_poke(object,original_bones,bone_count);
            }
            if (object==request.poke_object && request.poke_mesh>=0 && vertices && !poke_patch.received)
            {
                record_mesh_patch_limit(&poke_patch,object,vertices,request.poke_mesh,65535);
                if (poke_patch.received && indices) poke_ib_wrapper=((const void *const *)indices)[request.poke_mesh];
            }
        }
    }
    if (request.actor && object==head_object && vertices && bones) {
        bones=react_pose(face_pose[pose_buffer],bones,head_skin);
        int n = FIELD(int32_t,object,0x18);
        if (n > 0 && n <= MAX_MESHES) {
            record_face(object,vertices,n);
            vertices=patched_vertices(&face,vertices,face_vertices[pose_buffer],object,n);
        }
    }
    if (bones && skinned && request.actor) bones=skeleton_bones(object,bones,original_bones);
    if (transform && (!bones || !skinned) && request.actor && chain_pose_used<CHAIN_POSE_SLOTS) {
        int k=0;
        while (k<actor_item_count && actor_items[k].object!=object) k++;
        if (k<actor_item_count) {
            TouchVec origin={(*transform)[0][3],(*transform)[1][3],(*transform)[2][3]};
            const Matrix *apply=NULL;
            Matrix delta;
            if (arm_ready && request.arm_side<2) {
                TouchVec d=sub(origin,arm_pos[request.arm_side][2]);
                if (dot(d,d)<.2f*.2f) apply=&arm_x2[request.arm_side];
            }
            if (!apply && skeleton_frozen()) {
                const TouchHeadMotion *m=&request.head;
                TouchVec d=sub(origin,m->neck_top);
                if (dot(d,d)<.28f*.28f && fabsf(m->pitch)+fabsf(m->yaw)+fabsf(m->roll)+sqrtf(dot(m->shift,m->shift))>.002f) {
                    Matrix body, neck, head, inv;
                    head_matrices(m,&body,&neck,&head);
                    rigid_inverse(&inv,applied_valid?&applied_head:&identity);
                    multiply(&delta,&head,&inv);
                    apply=&delta;
                }
            }
            if (apply) {
                Matrix *t=chain_pose[pose_buffer][chain_pose_used++];
                multiply(t,apply,transform);
                transform=(const Matrix *)t;
            }
        }
    }
    if (bones && skinned && request.actor) bones=chain_bones(object,bones,original_bones);
    if (vertices && poke_patch.changed && object==poke_patch.object) {
        int n=FIELD(int32_t,object,0x18);
        if (n>0 && n<=MAX_MESHES) vertices=patched_vertices(&poke_patch,vertices,poke_vertices[pose_buffer],object,n);
    }
    if (refine.active && object==refine.object && refine.obj_copy && indices && poke_patch.changed &&
        vertices==poke_vertices[pose_buffer]) {
        int nm=FIELD(int32_t,object,0x18);
        if (nm>0 && nm<=MAX_MESHES) {
            const void **ix=refine.indices_sub[pose_buffer];
            memcpy(ix,indices,nm*sizeof(void *));
            ix[refine.mesh]=refine.wrapper;
            int dbg=poke_cfg.refine_debug;
            void *obj=refine.obj_copy; const void *ind=ix;
            if (dbg==1) { obj=refine.obj_plain; ind=indices; }          /* shadow object only */
            else if (dbg==2) { obj=refine.obj_plain; }                   /* + our index buffer */
            else if (dbg==3) { obj=object; }                             /* real object + our index buffer */
            else if (dbg==4) { obj=object; ind=indices; }                /* nothing but the bigger VB */
            static int logged=-1;
            if (logged!=dbg) { logged=dbg; mis_diag("refine: submitting with debug mode %d (object %p, indices %p)",dbg,obj,ind); }
            if (obj) {
                submit_object(obj,transform,vertices,ind,textures,color,bones,morph,morph_vertices,
                              morph_weight,instance_count,instances,option_a,option_b,callback,callback_data,skinned);
                goto submitted;
            }
        }
    }
    submit_object(object,transform,vertices,indices,textures,color,bones,morph,morph_vertices,
                  morph_weight,instance_count,instances,option_a,option_b,callback,callback_data,skinned);
submitted:
    for (int s_=0;s_<2;s_++)     /* the grabbed bone as drawn (after IK / chain / head edits) */
        if (bones && request.vr_att_object[s_]==object && request.vr_att_bone[s_]>=0 && request.vr_att_bone[s_]<MAX_BONES) {
            memcpy(att_M[s_],bones[request.vr_att_bone[s_]],sizeof(Matrix)); att_M_frame[s_]=touch_frame_no;
        }
    if (!vr_hands_drawn && object==head_object && stock_hand.object && bones && (request.vr_hand[0] || request.vr_hand[1])) {
        vr_hands_drawn=true;
        for (int side=0;side<2;side++) {
            if (!request.vr_hand[side]) continue;
            Matrix *pose=vr_hand_pose[pose_buffer][side];
            if (!build_vr_hand(pose,stock_hand.skin,side)) continue;
            uint8_t *manager = FIELD(uint8_t *,image,DISPLAY_MANAGER);
            int32_t *pattern_count = manager ? (int32_t *)(manager+TEXTURE_PATTERN_COUNT) : NULL;
            int32_t old_pattern_count = pattern_count ? *pattern_count : 0;
            if (old_pattern_count > 0 && old_pattern_count <= 24) *pattern_count = 0;
            submit_object(stock_hand.object,&identity,stock_hand.vertices,stock_hand.indices,
                          stock_hand.textures,NULL,pose,NULL,NULL,0.f,0,NULL,0,0,NULL,NULL,true);
            if (old_pattern_count > 0 && old_pattern_count <= 24) *pattern_count = old_pattern_count;
        }
    }
    if (request.hand && !hand_drawn && object==head_object && stock_hand.object && bones) {
        Matrix *palm=hand_pose[pose_buffer];
        if (build_hand(palm,stock_hand.skin)) {
            uint8_t *manager = FIELD(uint8_t *,image,DISPLAY_MANAGER);
            int32_t *pattern_count = manager ? (int32_t *)(manager+TEXTURE_PATTERN_COUNT) : NULL;
            int32_t old_pattern_count = pattern_count ? *pattern_count : 0;
            // Costume overlays can mask the palm for a glove that is drawn in a separate item.
            if (old_pattern_count > 0 && old_pattern_count <= 24) *pattern_count = 0;
            submit_object(stock_hand.object,&identity,stock_hand.vertices,stock_hand.indices,
                          stock_hand.textures,NULL,palm,NULL,NULL,0.f,0,NULL,0,0,NULL,NULL,true);
            if (old_pattern_count > 0 && old_pattern_count <= 24) *pattern_count = old_pattern_count;
            hand_drawn=true;
        }
    }
}

static void refine_reset(void);
static void release_mesh_patch(MeshPatch *patch) {
    typedef void (*Release)(void **);
    if (patch==&poke_patch) { refine_reset(); poke_dirty_buffer=NULL; }
    if (patch->replacement) NATIVE(Release,RELEASE_VERTEX_BUFFER)(&patch->replacement);
    DROP(patch->source);
    free(patch->original);
    free(patch->deformed);
    memset(patch,0,sizeof(*patch));
}

static bool initialize_mesh_patch(MeshPatch *patch) {
    D3D11_BUFFER_DESC original_desc;
    ID3D11Buffer_GetDesc(patch->source,&original_desc);
    if (patch->offset+patch->bytes > original_desc.ByteWidth) return false;
    D3D11_BUFFER_DESC read_desc={patch->bytes,D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0,0};
    ID3D11Buffer *staging=NULL;
    if (FAILED(ID3D11Device_CreateBuffer(device,&read_desc,NULL,&staging))) return false;
    D3D11_BOX box={patch->offset,0,0,patch->offset+patch->bytes,1,1};
    ID3D11DeviceContext_CopySubresourceRegion(context,(ID3D11Resource *)staging,0,0,0,0,
        (ID3D11Resource *)patch->source,0,&box);
    D3D11_MAPPED_SUBRESOURCE view;
    bool okay=false;
    if (SUCCEEDED(ID3D11DeviceContext_Map(context,(ID3D11Resource *)staging,0,D3D11_MAP_READ,0,&view))) {
        patch->original=malloc(patch->bytes);
        patch->deformed=malloc(patch->bytes);
        if (patch->original && patch->deformed) {
            memcpy(patch->original,view.pData,patch->bytes);
            okay=true;
        }
        ID3D11DeviceContext_Unmap(context,(ID3D11Resource *)staging,0);
    }
    DROP(staging);
    if (!okay) return false;

    // Confirm that this costume's native GPU layout starts with float position and normal.
    for (UINT i=0;i<patch->count;i+=13) {
        const float *v=(const float *)(patch->original+i*patch->stride);
        TouchVec p=patch->positions[i];
        if (!(fabsf(v[0]-p.x)<.00001f && fabsf(v[1]-p.y)<.00001f && fabsf(v[2]-p.z)<.00001f))
            return false;
    }
    if (patch==&poke_patch) probe_vertex_layout(patch);
    typedef void (*Create)(void **, int, int);
    NATIVE(Create,CREATE_VERTEX_BUFFER)(&patch->replacement,1,(int)patch->bytes);
    return patch->replacement && FIELD(ID3D11Buffer *,patch->replacement,0x18);
}

static bool upload_patch(MeshPatch *patch) {
    ID3D11Buffer *buffer=FIELD(ID3D11Buffer *,patch->replacement,0x18);
    D3D11_BUFFER_DESC desc;
    ID3D11Buffer_GetDesc(buffer,&desc);
    if (desc.Usage==D3D11_USAGE_DYNAMIC) {
        D3D11_MAPPED_SUBRESOURCE view;
        if (FAILED(ID3D11DeviceContext_Map(context,(ID3D11Resource *)buffer,0,D3D11_MAP_WRITE_DISCARD,0,&view))) return false;
        memcpy(view.pData,patch->deformed,patch->bytes);
        ID3D11DeviceContext_Unmap(context,(ID3D11Resource *)buffer,0);
    } else if (desc.Usage==D3D11_USAGE_DEFAULT) {
        D3D11_BOX box={0,0,0,patch->bytes,1,1};
        ID3D11DeviceContext_UpdateSubresource(context,(ID3D11Resource *)buffer,0,&box,patch->deformed,0,0);
    } else return false;
    return true;
}

static void deform_face(void) {
    bool had_change = face.changed;
    face.changed=false;
    if (!face.ready || request.pressure < .013f || request.cheek < 0 || request.cheek > 1) return;
    memcpy(face.deformed,face.original,face.bytes);
    float side=request.cheek ? 1.f : -1.f;
    TouchVec center={side*.044f+request.contact_x,1.407f+request.contact_y,.034f};
    bool poke=request.gesture==GESTURE_POKE;
    TouchVec delta=poke?(TouchVec){0.f,0.f,-.013f}:(TouchVec){request.drag_x,request.drag_y,.0013f};
    delta=scale(delta,request.pressure);
    float lid_y=face_rig.skin==head_skin?face_rig.lower_lid_y[request.cheek]:0.f;
    if (lid_y<1.30f || lid_y>1.56f) lid_y=1.431f;
    float fade_top=lid_y-.002f, fade_width=.025f;
    TouchVec axes=poke?(TouchVec){.023f,.023f,.033f}:(TouchVec){.035f,.028f,.044f};
    UINT changed=0;
    for (UINT i=0;i<face.count;i++) {
        float *v=(float *)(face.deformed+i*face.stride);
        TouchVec p={v[0],v[1],v[2]}, diff=sub(p,center);
        TouchVec g={diff.x/(axes.x*axes.x),diff.y/(axes.y*axes.y),diff.z/(axes.z*axes.z)};
        float strength=1.f-dot(diff,g);
        if (strength<=0.f) continue;
        float eye_clearance=poke?1.f:clamp((fade_top-p.y)/fade_width,0.f,1.f);
        if (eye_clearance<=0.f) continue;
        float eye_weight=smooth(eye_clearance), weight=strength*strength;
        p=add(p,scale(delta,weight*eye_weight));
        TouchVec n={v[3],v[4],v[5]};
        g=scale(g,-4.f*strength*eye_weight);
        g.y-=weight*6.f*eye_clearance*(1.f-eye_clearance)/fade_width;
        float denominator=fmaxf(.35f,1.f+dot(g,delta));
        n=unit(sub(n,scale(g,dot(n,delta)/denominator)));
        v[0]=p.x; v[1]=p.y; v[2]=p.z;
        v[3]=n.x; v[4]=n.y; v[5]=n.z;
        changed++;
    }
    if (!changed) return;
    face.changed=upload_patch(&face);
    if (!face.changed) return;
    if (!had_change) TRACE("Cheek %d: uploaded %u native vertices at %.3f pressure.\n",request.cheek,changed,request.pressure);
}

void mis_diag(const char *fmt, ...);
bool native_touch_init(uint8_t *game, const wchar_t *config_path) {
    static const uint8_t prologue[]={0x40,0x55,0x53,0x56,0x41,0x54};
    static const uint8_t ctrl_prologue[]={0x40,0x57,0x48,0x83,0xec,0x20,0x83,0x3d};
    static const uint8_t draw_prologue[]={0x40,0x57,0x48,0x83,0xec,0x50,0x83,0x79};
    /* Another mod (X Song Pack) may already have a jmp hook on SUBMIT_OBJECT; MinHook can chain onto it. */
    bool submit_chained=game[SUBMIT_OBJECT]==0xE9;
    if (submit_chained) mis_diag("touch_init: SUBMIT_OBJECT already hooked by another mod (jmp -> %p), chaining",
        (void *)(game+SUBMIT_OBJECT+5+*(int32_t *)(game+SUBMIT_OBJECT+1)));
    if ((!submit_chained && memcmp(game+SUBMIT_OBJECT,prologue,sizeof(prologue))!=0) ||
        memcmp(game+EQUIPMENT_CTRL,ctrl_prologue,sizeof(ctrl_prologue))!=0) {
        mis_diag("touch_init: prologue mismatch SUBMIT=%02x%02x%02x%02x%02x%02x%02x%02x CTRL=%02x%02x%02x%02x%02x%02x%02x%02x",
            game[SUBMIT_OBJECT],game[SUBMIT_OBJECT+1],game[SUBMIT_OBJECT+2],game[SUBMIT_OBJECT+3],game[SUBMIT_OBJECT+4],game[SUBMIT_OBJECT+5],game[SUBMIT_OBJECT+6],game[SUBMIT_OBJECT+7],
            game[EQUIPMENT_CTRL],game[EQUIPMENT_CTRL+1],game[EQUIPMENT_CTRL+2],game[EQUIPMENT_CTRL+3],game[EQUIPMENT_CTRL+4],game[EQUIPMENT_CTRL+5],game[EQUIPMENT_CTRL+6],game[EQUIPMENT_CTRL+7]);
        return false;
    }
    image=game;
    lstrcpynW(rig_path,config_path,MAX_PATH);
    {
        lstrcpynW(poke_cfg_path,config_path,MAX_PATH);
        wchar_t *slash=wcsrchr(poke_cfg_path,L'\\');
        if (slash && (slash-poke_cfg_path)+12<MAX_PATH) lstrcpyW(slash+1,L"config.toml"); else poke_cfg_path[0]=0;
        load_poke_cfg(true);
    }
#ifdef STAGE_PROBE
    log_file=fopen("native-touch.log","w");
#endif
    MH_STATUS begun=MH_Initialize();
    if (begun!=MH_OK && begun!=MH_ERROR_ALREADY_INITIALIZED) { mis_diag("touch_init: MH_Initialize=%d",(int)begun); return false; }
    { MH_STATUS a=MH_CreateHook(game+SUBMIT_OBJECT,submit_touch,(void **)&submit_object); if (a!=MH_OK) { mis_diag("touch_init: CreateHook SUBMIT=%d",(int)a); return false; } }
    { MH_STATUS a=MH_CreateHook(game+EQUIPMENT_CTRL,control_equipment,(void **)&equipment_ctrl); if (a!=MH_OK) { mis_diag("touch_init: CreateHook CTRL=%d",(int)a); return false; } }
    if (MH_QueueEnableHook(game+SUBMIT_OBJECT)!=MH_OK || MH_QueueEnableHook(game+EQUIPMENT_CTRL)!=MH_OK) return false;
    {
        bool match=memcmp(game+EQUIPMENT_DRAW,draw_prologue,sizeof(draw_prologue))==0, jumped=game[EQUIPMENT_DRAW]==0xE9;
        MH_STATUS a=(match||jumped)?MH_CreateHook(game+EQUIPMENT_DRAW,draw_equipment,(void **)&equipment_draw):MH_UNKNOWN;
        if (a==MH_OK) a=MH_QueueEnableHook(game+EQUIPMENT_DRAW);
        equip_hook_ok=a==MH_OK;
        mis_diag("touch_init: equipment draw hook %s (prologue %s)",equip_hook_ok?"ok":"NOT installed",match?"match":jumped?"jmp (chaining)":"mismatch");
    }
    { MH_STATUS a=MH_ApplyQueued(); if (a!=MH_OK) mis_diag("touch_init: ApplyQueued=%d",(int)a);
      if (a==MH_OK && game[SUBMIT_OBJECT]==0xE9) our_submit_relay=game+SUBMIT_OBJECT+5+*(const int32_t *)(game+SUBMIT_OBJECT+1);
      return a==MH_OK; }
}

void native_touch_device(void *new_device, void *new_context) {
    // The loader can call D3DInit again for another swap chain and hand over a device the
    // game has already released; that pointer must never be released here. It is only used
    // as a fallback until the live swap chain has been seen.
    if (!device_owned) {
        device=new_device;
        context=new_context;
    }
}

void native_touch_swapchain(void *chain) {
    static void *cached;
    if (!chain || chain==cached) return;
    ID3D11Device *next=NULL;
    if (FAILED(IDXGISwapChain_GetDevice((IDXGISwapChain *)chain,&IID_ID3D11Device,(void **)&next)) || !next) return;
    ID3D11DeviceContext *next_context=NULL;
    ID3D11Device_GetImmediateContext(next,&next_context);
    if (!next_context) { DROP(next); return; }
    if (device_owned) { DROP(device); DROP(context); }
    device=next;
    context=next_context;
    device_owned=true;
    cached=chain;
}

void native_touch_frame(const NativeTouchFrame *frame) {
    chain_pose_used=0;
    touch_frame_no++;
    vr_hands_drawn=false;
    if (pick_state.active) {
        pick_last_found=pick_state.found;
        pick_last=pick_state.best;
        bool quiet=request.pick_object!=NULL;
        if (pick_state.exact) { pick_state.sw=0.f; pick_cand_n=0; }
        if (pick_last_found && quiet && request.pick_radius<=0.f && pick_cand_n>0) {
            /* ray: Gaussian-weighted (distance from the ray) over the front surface only */
            float front=INFINITY;
            for (int c=0;c<pick_cand_n;c++) front=fminf(front,pick_cand[c].depth);
            float sg=fmaxf(poke_cfg.track_sigma,.002f);
            pick_state.sw=0.f; pick_state.sb=pick_state.sbn=pick_state.swp=pick_state.swn=(TouchVec){0,0,0};
            for (int c=0;c<pick_cand_n;c++) {
                if (pick_cand[c].depth>front+.012f) continue;
                float w=expf(-(pick_cand[c].off*pick_cand[c].off)/(sg*sg));
                pick_state.sw+=w;
                pick_state.sb=add(pick_state.sb,scale(pick_cand[c].b,w));
                pick_state.sbn=add(pick_state.sbn,scale(pick_cand[c].bn,w));
                pick_state.swp=add(pick_state.swp,scale(pick_cand[c].w,w));
                pick_state.swn=add(pick_state.swn,scale(pick_cand[c].wn,w));
            }
        }
        pick_cand_n=0;
        if (pick_last_found && quiet && pick_state.sw>0.f) {
            float k=1.f/pick_state.sw;
            pick_last.bind_point=scale(pick_state.sb,k);
            pick_last.bind_normal=unit(pick_state.sbn);
            pick_last.world_point=scale(pick_state.swp,k);
            pick_last.world_normal=unit(pick_state.swn);
        }
        if (pick_last_found && pick_last.bone>=0) {
            for (int k=0;k<actor_item_count;k++) if (actor_items[k].object==pick_last.object) {
                const void *skin=actor_items[k].skin;
                const uint16_t *cls=classify_skin(skin);
                int c=skin_chains(skin);
                int n=FIELD(int32_t,skin,0x20);
                if (pick_last.bone<n) {
                    if (cls) pick_last.bone_class=cls[pick_last.bone];
                    if (c>=0) { pick_last.chain=skin_cache[c].chain[pick_last.bone]; pick_last.chain_index=skin_cache[c].index[pick_last.bone]; }
                    const char *const *names=FIELD(const char *const *,skin,0x10);
                    if (!quiet) mis_diag("pick bone: %s class 0x%x chain %d",names&&names[pick_last.bone]?names[pick_last.bone]:"?",pick_last.bone_class,pick_last.chain);
                }
                break;
            }
        }
        pick_state.active=false;
        if (quiet) {}
        else if (pick_last_found) mis_diag("pick: object %p mesh %d vertex %d depth %.2f",pick_last.object,pick_last.mesh,pick_last.vertex,pick_last.depth);
        else mis_diag("pick: nothing hit");
    }
    poke_world.valid=false;
    hand_drawn=false;
    skirt.hands_ready=false;
    pose_buffer^=1u;
    if (!frame || !submit_object) {
        request=(NativeTouchFrame){0};
        request.chain_count=0;
        request.arm_side=-1;
        arm_ready=false;
        applied_valid=false;
        actor_item_count=0;
        if (poke_patch.received) release_mesh_patch(&poke_patch);
        clear_blush();
        head_object=NULL;
        head_skin=NULL;
        face_rig.skin=NULL;
        memset(&outfit,0,sizeof(outfit));
        memset(&skirt,0,sizeof(skirt));
        dispatch_outfit_event();
        if (face.received) release_mesh_patch(&face);
        if (stock_hand.requested) {
            typedef void (*FreeSet)(int,int);
            NATIVE(FreeSet,FREE_OBJECT_SET)(STOCK_HAND_SET,-1);
        }
        memset(&stock_hand,0,sizeof(stock_hand));
        return;
    }
    request=*frame;
    vr_attach_apply();
    if (request.pick) { pick_state.active=true; pick_state.found=false;
        pick_state.sw=0.f; pick_state.sb=pick_state.sbn=pick_state.swp=pick_state.swn=(TouchVec){0,0,0}; pick_state.exact=false; }
    if (poke_patch.received && (poke_patch.object!=request.poke_object || (int)poke_patch.mesh!=request.poke_mesh) &&
        request.poke_object) release_mesh_patch(&poke_patch);
    update_blush();
    if (request.actor) {
        resolve_preview();
        load_stock_hand();
        collect_actor_items();
    } else {
        head_object=NULL;
        head_skin=NULL;
        memset(&outfit,0,sizeof(outfit));
        memset(&skirt,0,sizeof(skirt));
    }
    if (face.received && face.object!=head_object) release_mesh_patch(&face);
    if (face.received && !face.ready && face.source && device && context) {
        face.ready=initialize_mesh_patch(&face);
        DROP(face.source);
    }
    if (context) deform_face();
    if (poke_patch.received && !poke_patch.ready && poke_patch.source && device && context) {
        poke_patch.ready=initialize_mesh_patch(&poke_patch);
        DROP(poke_patch.source);
        mis_diag("poke: patch for mesh %u (%u vertices) %s",poke_patch.mesh,poke_patch.count,poke_patch.ready?"ready":"FAILED");
    }
    if (context) { refine_update(); deform_poke(); }
    rob_joints();
    prepare_arm();
    prepare_body();
    {
        static ULONGLONG last;
        ULONGLONG now=GetTickCount64();
        if (request.actor && now-last>1000) {
            last=now;
            load_poke_cfg(false);
            mis_diag("submits/s: target items %u, other characters' items %u, outside item draw %u",equip_stats[0],equip_stats[1],equip_stats[2]);
            equip_stats[0]=equip_stats[1]=equip_stats[2]=0;
            const TouchHeadMotion *m=&request.head;
            const void *nodes=request.actor?FIELD(void *,request.actor,ACTOR_EQUIPMENT):NULL;
            TouchVec a,b,c;
            bool left=native_touch_arm_points(0,&a,&b,&c), right=native_touch_arm_points(1,&a,&b,&c);
            mis_diag("diag1s: frame %u lastctrl %u (frozen=%d) ctrl_calls %ld applied=%d head p%.3f y%.3f r%.3f shift %.3f nodes %p arms L%d R%d armside %d blend %.2f",
                touch_frame_no,actor_ctrl_frame,(int)skeleton_frozen(),ctrl_calls,(int)applied_valid,
                m->pitch,m->yaw,m->roll,sqrtf(dot(m->shift,m->shift)),(const void *)nodes,left,right,
                request.arm_side,request.arm_blend);
        }
    }
    dispatch_outfit_event();
}

bool native_touch_hand_drawn(void) {
    return hand_drawn;
}

void native_touch_diag(void) {
    if (!image) return;
    const uint8_t *p=image+SUBMIT_OBJECT, *q=image+EQUIPMENT_CTRL;
    const uint8_t *tp=p[0]==0xE9?p+5+*(const int32_t *)(p+1):NULL;
    const uint8_t *tq=q[0]==0xE9?q+5+*(const int32_t *)(q+1):NULL;
    mis_diag("diag: submit_calls=%ld ctrl_calls=%ld SUBMIT[%02x %02x %02x %02x %02x]->%p (relay %02x %02x %02x %02x %02x %02x) abs=%p CTRL[%02x..]->%p ours=%p",
        submit_calls,ctrl_calls,p[0],p[1],p[2],p[3],p[4],(const void*)tp,
        tp?tp[0]:0,tp?tp[1]:0,tp?tp[2]:0,tp?tp[3]:0,tp?tp[4]:0,tp?tp[5]:0,(tp&&tp[0]==0xFF&&tp[1]==0x25)?*(void *const *)(tp+6+*(const int32_t *)(tp+2)):NULL,q[0],(const void*)tq,(void*)submit_touch);
}

/* Local change: X Song Pack (re)installs its own hook on SUBMIT_OBJECT after our Init and drops ours
   from the chain. Each frame, if the entry no longer jumps to our relay, take the current target as our
   "original" and point the entry back at our relay: game -> ours -> previous hook(s) -> original. */
void native_touch_guard(void) {
    static int rehooks;
    if (!image || !our_submit_relay || rehooks>=8) return;
    uint8_t *entry=image+SUBMIT_OBJECT;
    if (entry[0]!=0xE9) return;
    uint8_t *target=entry+5+*(const int32_t *)(entry+1);
    if (target==our_submit_relay) return;
    int64_t rel=(int64_t)(our_submit_relay-(entry+5));
    if (rel<INT32_MIN || rel>INT32_MAX) { mis_diag("guard: relay out of range"); rehooks=8; return; }
    DWORD old;
    if (!VirtualProtect(entry,8,PAGE_EXECUTE_READWRITE,&old)) { mis_diag("guard: VirtualProtect failed"); rehooks=8; return; }
    submit_object=(SubmitObject)(void *)target;
    uint64_t cur=*(volatile uint64_t *)entry, next=cur;
    uint8_t *b=(uint8_t *)&next; int32_t r=(int32_t)rel;
    b[0]=0xE9; memcpy(b+1,&r,4);
    InterlockedExchange64((volatile LONG64 *)entry,(LONG64)next);
    VirtualProtect(entry,8,old,&old);
    FlushInstructionCache(GetCurrentProcess(),entry,8);
    rehooks++;
    mis_diag("guard: SUBMIT entry was taken over (-> %p); re-chained ours in front (#%d)",(void *)target,rehooks);
}
