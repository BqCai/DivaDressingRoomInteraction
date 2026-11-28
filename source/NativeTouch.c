#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <shellapi.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "MinHook.h"
#include "NativeTouch.h"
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
    NECK_BASE = 10, HEAD_ROOT = 12,
    ACTOR_CHARACTER = 0x10, ACTOR_COSTUME = 0x14,
    CHARACTER_MIKU = 0, CHARACTER_LUKA = 3, CHARACTER_HAKU = 5, CHARACTER_MEIKO = 7, CHARACTER_TETO = 9,
    HEAD_SLOT = 1, OUTER_SLOT = 16, HAND_SLOT = 23,
    MESH_SIZE = 0x130, MESH_NAME = 0xf0, SUBMESH_SIZE = 0x78, MAX_MESHES = 72, MAX_BONES = 192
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
static NativeTouchFrame request;
static bool hand_drawn;
static const void *head_object,*head_skin;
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

static void draw_equipment(void *item) {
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

static void head_matrix(Matrix *matrix, const TouchHeadMotion *motion, float weight) {
    memcpy(matrix,identity,sizeof(Matrix));
    TouchVec angles=motion->torso_angles;
    if (angles.z!=0.f) rotation_around(matrix,(TouchVec){0,0,1},motion->torso_pivot,angles.z);
    if (angles.y!=0.f) rotation_around(matrix,(TouchVec){0,1,0},motion->torso_pivot,angles.y);
    if (angles.x!=0.f) rotation_around(matrix,(TouchVec){1,0,0},motion->torso_pivot,angles.x);
    if (weight==0.f) return;
    TouchVec slide=rotate(matrix,scale(motion->shift,weight));
    rotation_around(matrix,(TouchVec){0,0,1},motion->pivot,motion->roll*weight);
    rotation_around(matrix,(TouchVec){0,1,0},motion->pivot,motion->yaw*weight);
    rotation_around(matrix,(TouchVec){1,0,0},motion->pivot,motion->pitch*weight);
    (*matrix)[0][3]+=slide.x;
    (*matrix)[1][3]+=slide.y;
    (*matrix)[2][3]+=slide.z;
}

TouchVec native_touch_head_direction(const TouchHeadMotion *motion, TouchVec direction) {
    Matrix matrix;
    head_matrix(&matrix,motion,1.f);
    return rotate(&matrix,direction);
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

TouchVec native_touch_torso_pivot(const void *actor, TouchVec fallback) {
    const Matrix *matrix=equipment_matrix(FIELD(void *,actor,ACTOR_EQUIPMENT),TORSO_ROOT);
    if (!matrix || fabsf((*matrix)[1][3]-fallback.y)>.6f) return fallback;
    return (TouchVec){(*matrix)[0][3],(*matrix)[1][3],(*matrix)[2][3]};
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
    case CHARACTER_LUKA: return legacy?L"巡音流歌":L"Luka";
    case CHARACTER_MEIKO: return L"MEIKO";
    case CHARACTER_HAKU: return legacy?L"弱音白":L"Haku";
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

static void control_equipment(void *equipment) {
    TouchHeadMotion pose=request.head;
    const TouchHeadMotion *motion=&pose;
    bool swaying=dot(motion->torso_angles,motion->torso_angles)>.000001f;
    bool moving=swaying || dot(motion->shift,motion->shift)>.00000008f ||
        fabsf(motion->pitch)+fabsf(motion->yaw)+fabsf(motion->roll)>.0018f;
    if (moving && request.actor && equipment==FIELD(void *,request.actor,ACTOR_EQUIPMENT)) {
        const uint8_t *nodes=FIELD(const uint8_t *,equipment,0);
        if (nodes) {
            if (swaying && native_touch_uses_gentle_motion(request.actor)) {
                // Pin the sway to the root of this evaluation, which can differ from the preview frame.
                const Matrix *root=equipment_matrix(equipment,TORSO_ROOT);
                if (root && (*root)[3][3]==1.f && isfinite((*root)[0][3]) &&
                    isfinite((*root)[1][3]) && isfinite((*root)[2][3])) {
                    pose.torso_pivot=(TouchVec){(*root)[0][3],(*root)[1][3],(*root)[2][3]};
                } else {
                    pose.torso_angles=(TouchVec){0};
                    swaying=false;
                }
            }
            Matrix body, neck, head;
            head_matrix(&body,motion,0.f);
            head_matrix(&neck,motion,.52f);
            head_matrix(&head,motion,1.f);
            Matrix *updated[2*EQUIPMENT_BONE_COUNT];
            int count=0;
            /* The engine evaluates the current outfit's hair and cloth after these parent matrices. */
            for (int i=0;i<EQUIPMENT_BONE_COUNT;i++) {
                const uint8_t *bone=nodes+i*BONE_NODE_SIZE;
                const Matrix *motion_matrix=in_bone_chain(nodes,bone,HEAD_ROOT)?&head:
                    i>=NECK_BASE && i<HEAD_ROOT?&neck:swaying && in_bone_chain(nodes,bone,TORSO_ROOT)?&body:NULL;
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
    Matrix matrix;
    head_matrix(&matrix,motion,1.f);
    return add(rotate(&matrix,point),(TouchVec){matrix[0][3],matrix[1][3],matrix[2][3]});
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
    TouchVec right={1,0,0}, back=request.camera_back, up={0,back.z,-back.y};
    bool crown=request.gesture==GESTURE_PET || request.gesture==GESTURE_GRIP;
    bool torso=request.gesture==GESTURE_TORSO_HOLD;
    TouchVec aimed=unit(add(add(scale(right,lean),scale(up,.79f)),scale(back,-.18f)));
    TouchVec view_normal=back;
    if (crown || torso) {
        view_normal=unit(request.surface_normal);
        TouchVec along=request.hand_along;
        aimed=unit(sub(along,scale(view_normal,dot(along,view_normal))));
    } else if (request.gesture==GESTURE_PINCH) {
        view_normal=unit(add(back,scale(right,use_right?.56f:-.56f)));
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
    TouchVec pinch=add(add(add(palm,scale(forward,.071f)),scale(thumb_side,.030f)),scale(inward,.022f));
    TouchVec anchor=(crown || torso)?add(add(palm,scale(forward,torso?.052f:.045f)),scale(inward,torso?.019f:.008f))
        :request.gesture==GESTURE_PINCH?pinch:add(tip,scale(forward,.013f));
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
        if (request.gesture==GESTURE_PINCH) {
            TouchVec gap=add(scale(thumb_side,.0031f),scale(inward,.0030f));
            fit_digit(bones,&placed,inverse,finger[INDEX],sub(pinch,gap),unit(add(forward,scale(inward,.25f))),.011f);
            fit_digit(bones,&placed,inverse,finger[THUMB],add(pinch,gap),scale(thumb_side,-1.f),.012f);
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

typedef struct {const char *kind; float x,y,z;} BlinkJoint;

static void react_face(Matrix *output,const Matrix *base,const Matrix *original,const Matrix *inverse,
                       const char *name,float side) {
    static const BlinkJoint closed[]={
        {"eyelashes",.0004f,-.0299f,.0010f}, {"eyelid_a",0,-.0053f,0},
        {"eyelid_b",-.0025f,-.0323f,0}, {"mabu_d_a",.0063f,.0053f,.0020f},
        {"mabu_d_b",.0006f,.0133f,.0007f}, {"mabu_d_c",-.0063f,.0023f,.0085f},
        {"mabu_u_a",-.0024f,-.0090f,0}, {"mabu_u_b",.0004f,-.0299f,.0010f},
        {"mabu_u_c",-.0019f,-.0117f,0}
    };
    char kind[24]={0};
    if (starts(name,"tl_eyelashes_")) strcpy(kind,"eyelashes");
    else if (starts(name,"tl_eyelid_") && strlen(name)>13) {
        strcpy(kind,"eyelid_a"); kind[7]=name[12];
    } else if (starts(name,"tl_mabu_") && strlen(name)>12) {
        strcpy(kind,"mabu_d_a"); kind[5]=name[10]; kind[7]=name[12];
    }

    float blink=clamp(fmaxf(request.squint,request.comfort*1.06f)+fmaxf(0.f,request.wink*side),0.f,1.f);
    for (int i=0;i<(int)(sizeof(closed)/sizeof(closed[0]));i++) {
        if (strcmp(kind,closed[i].kind)!=0 || blink<.005f) continue;
        TouchVec bind=bind_origin(inverse);
        TouchVec dst=add(rotate(base,add(bind,(TouchVec){closed[i].x*side,closed[i].y,closed[i].z})),
                         (TouchVec){(*base)[0][3],(*base)[1][3],(*base)[2][3]});
        TouchVec src=add(rotate(original,bind),
                         (TouchVec){(*original)[0][3],(*original)[1][3],(*original)[2][3]});
        TouchVec shift=scale(sub(dst,src),blink);
        (*output)[0][3]+=shift.x; (*output)[1][3]+=shift.y; (*output)[2][3]+=shift.z;
        return;
    }
    TouchVec local={0};
    if (starts(name,"tl_kuti_")) {
        TouchVec bind=bind_origin(inverse);
        const float edge=clamp((fabsf(bind.x)-.004f)/.012f,0.f,1.f);
        const float opening=starts(name,"tl_kuti_u")?.0024f:starts(name,"tl_kuti_d")?-.0036f:0.f;
        local.x=bind.x*(request.smile*.21f-request.purse*.49f+request.comfort*.065f*edge);
        local.y=request.smile*(.0016f+edge*.0041f)+request.purse*(opening*(1.f-edge)-edge*.0044f)
            +request.comfort*(edge*edge*.004f+opening*.25f*(1.f-edge));
        local.z=request.purse*(.0134f-edge*.0086f);
    } else if (starts(name,"tl_mayu_")) {
        float edge=clamp((fabsf(bind_origin(inverse).x)-.026f)/.044f,0.f,1.f);
        local.y=request.brow*(side*request.wink>0.f?.0021f:.0067f)-request.purse*.0015f;
        local.y+=request.comfort*(.0012f-.0027f*edge)+request.shyness*(.0029f-.0040f*edge);
    }
    TouchVec delta=rotate(base,local);
    (*output)[0][3]+=delta.x; (*output)[1][3]+=delta.y; (*output)[2][3]+=delta.z;
}

static const Matrix *react_pose(Matrix output[MAX_BONES],const Matrix *bones,const void *skin) {
    if (!skin || !bones) return bones;
    int n=FIELD(int32_t,skin,0x20);
    const char *const *names=FIELD(const char *const *,skin,0x10);
    const Matrix *inverse=FIELD(const Matrix *,skin,8);
    if (n<1 || n>MAX_BONES || !names || !inverse) return bones;
    if (request.smile+request.purse+request.squint+fabsf(request.wink)+request.brow+
        request.comfort+request.shyness<=.008f) return bones;
    int head_bone=bone_index(names,n,"j_kao_wj");
    if (head_bone<0) return bones;
    memcpy(output,bones,n*sizeof(Matrix));
    for (int i=0;i<n;i++) {
        const char *name=names[i];
        if (!name) continue;
        float side=strstr(name,"_r_")?-1.f:strstr(name,"_l_")?1.f:0.f;
        react_face(output+i,bones+head_bone,bones+i,inverse+i,name,side);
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
    {L"衣装设置",L"角色骨骼"},
    {L"胸部参考骨",L"左侧衣料骨",L"右侧衣料骨",L"衣料跟随强度",L"侧身接触阈值"}
};

static bool settings_path(const OutfitIdentity *id, bool rig, bool legacy, wchar_t path[MAX_PATH]) {
    const wchar_t *character=settings_character(id->character,legacy);
    const wchar_t *leaf=wcsrchr(rig_path,L'\\');
    if (!character || !leaf || !id->head_skin || (!rig && !id->outer_skin)) return false;
    const wchar_t *directory=legacy?L"互动设置":L"interaction-settings";
    const wchar_t *kind=legacy?(rig?L"模型":L"衣装"):(rig?L"model-":L"outfit-");
    const wchar_t *file=legacy?(rig?L"角色骨骼.ini":L"衣装设置.ini"):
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
        L"; 同一模型的衣装共用这份骨骼映射。请填写模型中的骨骼名。\r\n"
        L"; Blank uses defaults. Use none for a cloth bone to disable that side.\r\n"
        L"; 留空沿用默认值。衣料骨设为 none 可停用该侧位移。\r\n"
        L"; Save and re-enter interaction to apply changes. / 保存后重新进入互动生效。\r\n\r\n"
        L"[CharacterRig]\r\nChestBasis=%ls\r\nClothLeft=%ls\r\nClothRight=%ls\r\n";
    static const wchar_t outfit_template[]=
        L"\ufeff; Applies to this outfit. Blank keeps automatic fitting.\r\n"
        L"; 仅应用于当前衣装。留空沿用自动适配。\r\n"
        L"; ClothPercent: 0 to 150. Use 0 to disable local cloth movement.\r\n"
        L"; 衣料跟随强度为 0 到 150。填 0 可停用局部衣料位移。\r\n"
        L"; FacingPercent: 15 to 95. Lower values allow contact at a steeper angle.\r\n"
        L"; 侧身接触阈值为 15 到 95。数值越小，侧身时越容易接触。\r\n"
        L"; Save and re-enter interaction to apply changes. / 保存后重新进入互动生效。\r\n\r\n"
        L"[OutfitSettings]\r\nClothPercent=%ls\r\nFacingPercent=%ls\r\n"
        L"\r\n; Outfit-only bone overrides. / 以下骨骼映射仅覆盖当前衣装。\r\n"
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
    if (outfit.count<1 || outfit.count>MAX_BONES || !names || !inverse || !meshes || n<1 || n>MAX_MESHES) return;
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
        !read_bone_settings(player_outfit,outfit_keys->section[false],outfit_keys,chest_name,left_name,right_name)) return;
    // Teto's original preview stance puts the far contact patch at a steeper angle.
    int default_facing=outfit.identity.character==CHARACTER_TETO?27:34;
    int facing=read_percentage(rig_path,outfit_section,L"FacingPercent",default_facing,15,95);
    int cloth=read_percentage(rig_path,outfit_section,L"ClothPercent",100,0,150);
    outfit.min_facing=.01f*read_percentage(player_outfit,outfit_keys->section[false],
        outfit_keys->key[FACING_PERCENT],facing,15,95);
    outfit.cloth_gain=.01f*read_percentage(player_outfit,outfit_keys->section[false],
        outfit_keys->key[CLOTH_PERCENT],cloth,0,150);
    outfit.basis=bone_index(names,outfit.count,chest_name);
    if (outfit.basis<0) return;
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
    TRACE("Outfit %08x anchors %.4f %.4f, joints %d %d, band %.3f..%.3f target %.3f.\n",
          outfit.identity.outer,outfit.anchor[0].score,outfit.anchor[1].score,
          outfit.cloth_bone[0],outfit.cloth_bone[1],outfit.chest_low,outfit.chest_high,
          outfit.chest_target);
}

static void update_surfaces(const Matrix *bones) {
    if (!isfinite(outfit.anchor[0].score) || !isfinite(outfit.anchor[1].score)) return;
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
    memset(&outfit,0,sizeof(outfit));
    memset(&skirt,0,sizeof(skirt));
    outfit.actor=request.actor;
    outfit.identity=identity;
    outfit.object=object;
    outfit.skin=skin;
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

static void record_mesh_patch(MeshPatch *patch, const void *object,
                              const VertexBuffer *vertices, int i) {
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
    if (!source || !positions || n<64 || n>12000 || stride<24 || stride>160 || vb->size!=(int)(stride*n)) return;
    ID3D11Buffer_AddRef(source);
    patch->object=object; patch->original_wrapper=wrapper; patch->source=source; patch->positions=positions;
    patch->offset=vb->offset; patch->bytes=(UINT)vb->size; patch->stride=stride; patch->count=(UINT)n;
    patch->mesh=(UINT)i; patch->received=true;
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

static void submit_touch(void *object, const Matrix *transform, const VertexBuffer *vertices,
    const void *indices, const void *textures, const void *color, const Matrix *bones,
    const void *morph, const VertexBuffer *morph_vertices, float morph_weight, int instance_count,
    const Matrix *instances, uint64_t option_a, uint64_t option_b, void *callback,
    const void *callback_data, bool skinned) {
    if (outfit.object && object==outfit.object && bones) {
        update_surfaces(bones);
        if (outfit.ready) bones=move_outfit(bones);
        bones=move_skirt(bones);
    }
    if (bones && object==skirt.hand) bones=move_skirt_hands(bones);
    if (request.actor && object==head_object && vertices && bones) {
        bones=react_pose(face_pose[pose_buffer],bones,head_skin);
        int n = FIELD(int32_t,object,0x18);
        if (n > 0 && n <= MAX_MESHES) {
            record_face(object,vertices,n);
            vertices=patched_vertices(&face,vertices,face_vertices[pose_buffer],object,n);
        }
    }
    submit_object(object,transform,vertices,indices,textures,color,bones,morph,morph_vertices,
                  morph_weight,instance_count,instances,option_a,option_b,callback,callback_data,skinned);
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

static void release_mesh_patch(MeshPatch *patch) {
    typedef void (*Release)(void **);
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
    TouchVec delta={request.drag_x,request.drag_y,request.gesture==GESTURE_POKE ? -.013f : .0018f};
    delta=scale(delta,request.pressure);
    if (request.gesture==GESTURE_POKE) delta.x=delta.y=0.f;
    UINT changed=0;
    for (UINT i=0;i<face.count;i++) {
        float *v=(float *)(face.deformed+i*face.stride);
        TouchVec p={v[0],v[1],v[2]}, diff=sub(p,center);
        TouchVec axes = request.gesture==GESTURE_POKE ? (TouchVec){.023f,.023f,.033f} : (TouchVec){.035f,.028f,.044f};
        TouchVec g={diff.x/(axes.x*axes.x),diff.y/(axes.y*axes.y),diff.z/(axes.z*axes.z)};
        float strength=1.f-dot(diff,g);
        if (strength<=0.f) continue;
        p=add(p,scale(delta,strength*strength));
        TouchVec n={v[3],v[4],v[5]};
        g=scale(g,-4.f*strength);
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

bool native_touch_init(uint8_t *game, const wchar_t *config_path) {
    static const uint8_t prologue[]={0x40,0x55,0x53,0x56,0x41,0x54};
    static const uint8_t ctrl_prologue[]={0x40,0x57,0x48,0x83,0xec,0x20,0x83,0x3d};
    static const uint8_t draw_prologue[]={0x40,0x57,0x48,0x83,0xec,0x50,0x83,0x79};
    if (memcmp(game+SUBMIT_OBJECT,prologue,sizeof(prologue))!=0 ||
        memcmp(game+EQUIPMENT_CTRL,ctrl_prologue,sizeof(ctrl_prologue))!=0) return false;
    image=game;
    lstrcpynW(rig_path,config_path,MAX_PATH);
#ifdef STAGE_PROBE
    log_file=fopen("native-touch.log","w");
#endif
    MH_STATUS begun=MH_Initialize();
    if (begun!=MH_OK && begun!=MH_ERROR_ALREADY_INITIALIZED) return false;
    if (MH_CreateHook(game+SUBMIT_OBJECT,submit_touch,(void **)&submit_object)!=MH_OK) return false;
    if (MH_CreateHook(game+EQUIPMENT_CTRL,control_equipment,(void **)&equipment_ctrl)!=MH_OK) return false;
    if (MH_QueueEnableHook(game+SUBMIT_OBJECT)!=MH_OK || MH_QueueEnableHook(game+EQUIPMENT_CTRL)!=MH_OK) return false;
    if (memcmp(game+EQUIPMENT_DRAW,draw_prologue,sizeof(draw_prologue))==0 &&
        MH_CreateHook(game+EQUIPMENT_DRAW,draw_equipment,(void **)&equipment_draw)==MH_OK)
        MH_QueueEnableHook(game+EQUIPMENT_DRAW);
    return MH_ApplyQueued()==MH_OK;
}

void native_touch_device(void *new_device, void *new_context) {
    device=new_device;
    context=new_context;
}

void native_touch_frame(const NativeTouchFrame *frame) {
    hand_drawn=false;
    skirt.hands_ready=false;
    pose_buffer^=1u;
    if (!frame || !submit_object) {
        request=(NativeTouchFrame){0};
        clear_blush();
        head_object=NULL;
        head_skin=NULL;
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
    if (native_touch_uses_gentle_motion(request.actor)) {
        request.smile*=.48f;
        request.purse*=.65f;
        request.wink*=.56f;
        request.brow*=.60f;
    }
    update_blush();
    if (request.actor) {
        resolve_preview();
        load_stock_hand();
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
    dispatch_outfit_event();
}

bool native_touch_hand_drawn(void) {
    return hand_drawn;
}
