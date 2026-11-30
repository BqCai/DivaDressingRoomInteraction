#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <stdio.h>
#include "NativeMarker.h"
#include "NativeDetail.h"
#include "NativeMusic.h"
#include "NativePose.h"
#include "NativeTouch.h"
void mis_diag(const char *fmt, ...);
void native_touch_diag(void);
void native_touch_guard(void);

#ifdef STAGE_PROBE
#include <stdio.h>
static FILE *trace_file;
#define TRACE(...) do { if (trace_file) { fprintf(trace_file, __VA_ARGS__); fflush(trace_file); } } while (0)
static LONG CALLBACK log_exception(EXCEPTION_POINTERS *exception) {
    EXCEPTION_RECORD *record=exception->ExceptionRecord;
    if (record->ExceptionCode==EXCEPTION_ACCESS_VIOLATION || record->ExceptionCode==EXCEPTION_STACK_OVERFLOW) {
        PVOID frames[16];
        USHORT count=CaptureStackBackTrace(0,16,frames,NULL);
        TRACE("Fault %08lx at %p, accessing %p\n",(unsigned long)record->ExceptionCode,
              record->ExceptionAddress,(void *)record->ExceptionInformation[1]);
        for (USHORT i=0;i<count;i++) TRACE("Frame %p\n",frames[i]);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#else
#define TRACE(...) ((void)0)
#endif

/* Native objects for the Windows Steam build 11004484. */
enum {
    GAME_STATE = 0x0cc61078,
    SET_GAME_STATE = 0x002c4bb0,
    CUSTOMIZATION = 7,
    CUSTOMIZATION_PREVIEW = 36,
    CAMERA_FOV = 0x0cc2b5ac,
    CAMERA_DATA = 0x0cc2b590,   /* PV camera: position, focus, roll (deg), fovY (deg) */
    OVERRIDE_CAMERA_ENABLED = 0x0cc2b7c0,
    OVERRIDE_CAMERA = 0x0cc2b7c8,
    FINAL_SPRITES_ENABLED = 0x017582de,
    ROB_ACTORS = 0x0175d750,
    ROB_STRIDE = 0x8118,
    ROB_HEAD = 0x2420
};

typedef struct { float x, y, z; } Position;
typedef struct { Position eye, target; } Camera;

static uint8_t *game;
static HWND game_window;
static WNDPROC original_proc;
static volatile LONG next_key, preview_available, touch_enabled, cursor_active;
static volatile LONG mouse_coords = -1, mouse_press, mouse_press_coords, mouse_release=-1, mouse_down, mouse_toggle;
static volatile LONG64 mouse_press_tick;
static Camera previous_camera;
static int previous_camera_mode;
static uint8_t previous_sprites;
static bool active, show_help=true, show_detail;
enum { BLUSH_AFFINITY = 12, MAX_AFFINITY = 100, KEY_RIG_SETTINGS = 0x100 + VK_F7,
    KEY_NEXT_POSE = 'P', KEY_PREVIOUS_POSE = 0x100 + 'P', KEY_SAVE_POSE = 0x200 + 'P' };
static const float cheek_hold_limit=1.20f, cheek_pull_limit=.035f, nose_pinch_delay=.38f;
typedef enum { MODE_PREVIEW, MODE_PV } TouchMode;
static TouchMode mode;
static int pv_slot=-1;
static volatile int *freecam_locked;
static bool freecam_searched;
static wchar_t affinity_path[MAX_PATH];

#define FN(type, offset) ((type)(game + (offset)))
#define FIELD(type, object, offset) (*(type *)((uint8_t *)(object) + (offset)))
#define LENGTH(array) ((int)(sizeof(array) / sizeof((array)[0])))

typedef enum {
    ZONE_NONE, ZONE_LEFT, ZONE_RIGHT, ZONE_CROWN, ZONE_LIPS, ZONE_NOSE,
    ZONE_TORSO_LEFT, ZONE_TORSO_RIGHT, ZONE_COUNT
} ContactZone;

typedef enum { HEM_MISS, HEM_NEGATIVE, HEM_POSITIVE, HEM_CENTER } HemHit;

typedef struct {
    bool raised, pending, dragging;
    HemHit side;
    float time, release, release_start, held, start_x, start_y, depth;
    float reward_wait, shyness;
    TouchVec offset[2], velocity[2];
} SkirtControl;

static struct {
    bool poke, hand_right, gripping, pinch_penalized, affinity_lost, nose_tap_played;
    ContactZone zone;
    LONG press;
    ULONGLONG frame_time, press_tick;
    float start_x, start_y, offset_x, offset_y, last_x, last_y;
    float drag_x, drag_y, torso_drag_x, torso_drag_y, pressure, idle_hold, hold_time, stroke_time, next_reward;
    float smile, purse, squint, wink, brow, grip, badge, comfort, blush, blush_linger, blush_peak, nose_tap;
    SkirtControl skirt;
    TouchHeadMotion head;
    TouchVec torso_velocity;
    TouchHeart hearts[TOUCH_HEART_COUNT];
    /* chain drag */
    int chain, chain_grab;
    bool chain_held;
    float chain_blend, chain_depth;
    TouchVec chain_offset;
    int link_count;
    struct { int chain, grab; float weight; } links[12];
    /* VR grab: which hand owns the chain / arm drag (-1 = mouse) */
    int chain_vr, arm_vr, poke_vr, head_vr, poke_miss;
    int pick_owner;            /* 0 mouse / poke, 1 + h: VR grab by hand h, -1 poke re-track, PICK_MOUSE_GRAB */
    float grab_click_x, grab_click_y;
    float pick_ray_x, pick_ray_y;  /* ray picks: cursor position when pick_ray_set, else the press position */
    bool pick_ray_set;
    TouchVec pick_ref;
    const void *pick_filter_object;
    int pick_filter_mesh;
    int grab_wait[2];
    TouchVec grab_hand[2];
    int arm_mode;
    TouchVec arm_point;
    TouchVec head_hand0, head_pivot;
    bool pick_point;
    TouchVec pick_tip;
    unsigned vr_frame;
    TouchVec vr_hand0[2], vr_target0[2];
    float vr_prev_squeeze[2];
    /* hand grab */
    int arm_side;
    bool arm_held;
    float arm_blend, arm_depth;
    TouchVec arm_target, arm_grab_offset;
    /* poke anywhere */
    bool pick_issue, poke_pending, poke_has, poke_held;
    int poke_wait;
    float poke_pressure;
    NativeTouchPick poke_target;
    TouchVec poke_sp, poke_sn;   /* dent centre / normal (bind space), smoothed over frames */
    TouchVec poke_anchor;        /* bind space: skin gripped here, dragged toward the finger until it slips */
    TouchVec poke_push;          /* world: push direction (finger axis / view ray) */
    TouchVec vr_off[2];
    int body_vr;                 /* hand holding the torso (-1 none, 2 mouse) */
    TouchVec body_point, body_target, body_hand0; float body_blend, body_depth; TouchVec body_offset;
    const void *att_obj[2]; int att_bone[2]; TouchVec att_point[2], att_normal[2]; unsigned att_id[2];          /* VR hand pulled back so the fingertip rests in the dent, not through it */
    bool poke_s_valid;
} touch;

static unsigned affinity;

static bool mod_file(wchar_t path[MAX_PATH], const wchar_t *name) {
    HMODULE self;
    path[0]=0;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)affinity_path,&self)) return false;
    DWORD length=GetModuleFileNameW(self,path,MAX_PATH);
    wchar_t *filename=length && length<MAX_PATH?wcsrchr(path,L'\\'):NULL;
    if (!filename || (size_t)(filename+1-path)+wcslen(name)>=MAX_PATH) {
        path[0]=0;
        return false;
    }
    wcscpy(filename+1,name);
    return true;
}

static LONG read_flag(volatile LONG *value) {
    return InterlockedCompareExchange(value, 0, 0);
}

static float limit(float value, float low, float high) {
    return fminf(high, fmaxf(low, value));
}

static const float *slot_head(int slot) {
    if (slot<0 || slot>=6) return NULL;
    return (const float *)(game + ROB_ACTORS + slot * ROB_STRIDE + ROB_HEAD);
}

static bool pv_head_valid(const float *head) {
    return head && head[15]==1.f && isfinite(head[3]) && isfinite(head[7]) && isfinite(head[11]) &&
        head[7]>-5.f && head[7]<8.f && fabsf(head[3])<60.f && fabsf(head[11])<60.f;
}

/* FreeCamVR keeps the locked character slot in a static int; find it from the code that logs
   "[lock] locked on chara slot %d": lea rcx,[string] ... mov [rip+X],reg  -> X. */
static void find_freecam(void) {
    freecam_searched=true;
    uint8_t *base=(uint8_t *)GetModuleHandleW(L"FreeCamVR.dll");
    if (!base) { mis_diag("pv: FreeCamVR.dll not loaded, using the first character on stage"); return; }
    const IMAGE_NT_HEADERS64 *pe=(const IMAGE_NT_HEADERS64 *)(base+((const IMAGE_DOS_HEADER *)base)->e_lfanew);
    size_t size=pe->OptionalHeader.SizeOfImage;
    static const char text[]="[lock] locked on chara slot";
    uint8_t *str=NULL;
    for (size_t i=0;i+sizeof(text)<size && !str;i++) {
        MEMORY_BASIC_INFORMATION mbi;
        if ((i&0xfff)==0 && (!VirtualQuery(base+i,&mbi,sizeof mbi) || mbi.State!=MEM_COMMIT ||
            (mbi.Protect&(PAGE_NOACCESS|PAGE_GUARD)))) { i+=0xfff; continue; }
        if (base[i]=='[' && memcmp(base+i,text,sizeof(text)-1)==0) str=base+i;
    }
    if (!str) { mis_diag("pv: FreeCamVR lock string not found"); return; }
    const IMAGE_SECTION_HEADER *sec=IMAGE_FIRST_SECTION(pe);
    for (int k=0;k<pe->FileHeader.NumberOfSections;k++,sec++) {
        if (!(sec->Characteristics&IMAGE_SCN_MEM_EXECUTE)) continue;
        uint8_t *code=base+sec->VirtualAddress;
        size_t n=sec->Misc.VirtualSize;
        for (size_t i=0;i+7<n;i++) {
            if (!((code[i]==0x48 || code[i]==0x4c) && code[i+1]==0x8d && (code[i+2]&0xc7)==0x05)) continue;
            if (code+i+7+*(int32_t *)(code+i+3)!=str) continue;
            for (size_t j=i+7;j<i+40 && j+6<n;j++) {
                if (code[j]==0x89 && (code[j+1]&0xc7)==0x05) {
                    uint8_t *var=code+j+6+*(int32_t *)(code+j+2);
                    if (var>=base && var<base+size) {
                        freecam_locked=(volatile int *)var;
                        mis_diag("pv: FreeCamVR locked-slot variable at %p (now %d)",(void *)var,*freecam_locked);
                        return;
                    }
                }
            }
        }
    }
    mis_diag("pv: FreeCamVR locked-slot store not found");
}

static int pv_candidate(void) {
    if (!freecam_searched) find_freecam();
    if (freecam_locked) {
        int slot=*freecam_locked;
        if (slot>=0 && slot<6 && pv_head_valid(slot_head(slot))) return slot;
    }
    for (int slot=0;slot<6;slot++) if (pv_head_valid(slot_head(slot))) return slot;
    return -1;
}

static const float *current_head(void);

static TouchVec v_sub(TouchVec a, TouchVec b);
static float v_dot(TouchVec a, TouchVec b);
/* FreeCamVR hand export (VR controllers in game-world coordinates). */
typedef struct { int valid; float pos[3]; float axis[3][3]; float squeeze, trigger; } FcvHand;
typedef struct { int version; int calibrated; float scale; float head[3]; FcvHand hand[2]; } FcvHands;
typedef int (*FcvGetHands)(FcvHands *);
static FcvGetHands freecam_hands;
static bool freecam_hands_searched;

static void log_vr_hands(const float *head) {
    if (!freecam_hands_searched) {
        freecam_hands_searched=true;
        HMODULE m=GetModuleHandleW(L"FreeCamVR.dll");
        freecam_hands=m?(FcvGetHands)(void *)GetProcAddress(m,"FreeCamVR_GetHands"):NULL;
        mis_diag("vr: FreeCamVR_GetHands %s",freecam_hands?"found":"not exported (old FreeCamVR)");
    }
    if (!freecam_hands) return;
    static ULONGLONG last;
    ULONGLONG now=GetTickCount64();
    if (now-last<1000) return;
    last=now;
    FcvHands h;
    if (!freecam_hands(&h)) { mis_diag("vr hands: not available (calibrated %d)",h.calibrated); return; }
    TouchVec hd=head?(TouchVec){head[3],head[7],head[11]}:(TouchVec){0,0,0};
    char line[600]; int n=snprintf(line,sizeof line,"vr hands: scale %.3f headset (%.2f %.2f %.2f) chara head (%.2f %.2f %.2f)",
        h.scale,h.head[0],h.head[1],h.head[2],hd.x,hd.y,hd.z);
    for (int i=0;i<2;i++) {
        if (!h.hand[i].valid) { n+=snprintf(line+n,sizeof line-n," | %s: no pose",i?"R":"L"); continue; }
        TouchVec p={h.hand[i].pos[0],h.hand[i].pos[1],h.hand[i].pos[2]};
        TouchVec sh,el,wr;
        float dw[2]={-1,-1};
        for (int side=0;side<2;side++) if (native_touch_arm_points(side,&sh,&el,&wr)) dw[side]=sqrtf(v_dot(v_sub(p,wr),v_sub(p,wr)));
        n+=snprintf(line+n,sizeof line-n," | %s (%.2f %.2f %.2f) to head %.2f, to wrist L %.2f R %.2f, squeeze %.2f trigger %.2f",
            i?"R":"L",p.x,p.y,p.z,head?sqrtf(v_dot(v_sub(p,hd),v_sub(p,hd))):-1.f,dw[0],dw[1],h.hand[i].squeeze,h.hand[i].trigger);
    }
    mis_diag("%s",line);
}

static const float *preview_head(void) {
    for (int slot = 0; slot < 6; slot++) {
        const float *head = (const float *)(game + ROB_ACTORS + slot * ROB_STRIDE + ROB_HEAD);
        if (head[15] == 1.f && head[7] > 8.f && head[7] < 15.f && fabsf(head[11]) < 8.f)
            return head;
    }
    return NULL;
}

typedef struct {
    TouchVec eye, forward, right, up, back;
    float lens, aspect;
} TouchCamera;

static TouchVec v_add(TouchVec a, TouchVec b) { return (TouchVec){a.x+b.x,a.y+b.y,a.z+b.z}; }
static TouchVec v_sub(TouchVec a, TouchVec b) { return (TouchVec){a.x-b.x,a.y-b.y,a.z-b.z}; }
static TouchVec v_scale(TouchVec v, float k) { return (TouchVec){v.x*k,v.y*k,v.z*k}; }
static float v_dot(TouchVec a, TouchVec b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
static TouchVec v_cross(TouchVec a, TouchVec b) {
    return (TouchVec){a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
static TouchVec v_unit(TouchVec v) {
    float l=sqrtf(v_dot(v,v));
    return l>1e-6f?v_scale(v,1.f/l):(TouchVec){0,0,0};
}

/* Pinhole camera from eye/target/roll/fovY. Same conventions as the original preview code:
   screen x,y in 0..1 (y down), lens = 0.5/tan(fovY/2) in units of the screen height. */
static bool make_camera(TouchCamera *view, TouchVec eye, TouchVec target, float roll_degrees,
                        float fov, float aspect) {
    TouchVec forward=v_unit(v_sub(target,eye));
    if (v_dot(forward,forward)<.5f || !(fov>5.f && fov<120.f)) return false;
    TouchVec right=v_unit(v_cross(forward,(TouchVec){0,1,0}));
    if (v_dot(right,right)<.5f) right=(TouchVec){1,0,0};
    TouchVec up=v_cross(right,forward);
    if (roll_degrees!=0.f) {
        float r=roll_degrees*.0174532925f, c=cosf(r), s=sinf(r);
        TouchVec r2=v_add(v_scale(right,c),v_scale(up,s)), u2=v_sub(v_scale(up,c),v_scale(right,s));
        right=r2; up=u2;
    }
    *view=(TouchCamera){eye,forward,right,up,v_scale(forward,-1.f),.5f/tanf(fov*.00872664626f),aspect};
    return true;
}

typedef struct {
    TouchVec world;
    float x, y, depth, rx, ry;
} TouchTarget;

static const float *current_head(void) {
    if (mode==MODE_PV) {
        const float *head=slot_head(pv_slot);
        return pv_head_valid(head)?head:NULL;
    }
    return preview_head();
}

static bool current_camera(TouchCamera *view, float aspect) {
    if (mode==MODE_PV) {
        const float *c=(const float *)(game+CAMERA_DATA);
        return make_camera(view,(TouchVec){c[0],c[1],c[2]},(TouchVec){c[3],c[4],c[5]},c[6],c[7],aspect);
    }
    const Camera *cam=(const Camera *)(game+OVERRIDE_CAMERA);
    return make_camera(view,(TouchVec){cam->eye.x,cam->eye.y,cam->eye.z},
        (TouchVec){cam->target.x,cam->target.y,cam->target.z},0.f,FIELD(float,game,CAMERA_FOV),aspect);
}

static TouchVec head_local(const float *m, float forward, float side, float up) {
    return (TouchVec){m[0]*forward + m[1]*side + m[2]*up + m[3],
                      m[4]*forward + m[5]*side + m[6]*up + m[7],
                      m[8]*forward + m[9]*side + m[10]*up + m[11]};
}

static TouchVec head_axis(const float *m, float forward, float side, float up) {
    return (TouchVec){m[0]*forward + m[1]*side + m[2]*up,
                      m[4]*forward + m[5]*side + m[6]*up,
                      m[8]*forward + m[9]*side + m[10]*up};
}

static bool project(const TouchCamera *camera, TouchVec point, TouchTarget *target) {
    TouchVec d=v_sub(point,camera->eye);
    float depth=v_dot(d,camera->forward);
    if (!(depth>.25f && depth<40.f)) return false;
    float scale=camera->lens/depth;
    target->world=point;
    target->x=.5f+v_dot(d,camera->right)*scale/camera->aspect;
    target->y=.5f-v_dot(d,camera->up)*scale;
    target->depth=depth;
    return true;
}

static TouchVec unproject(const TouchCamera *view, float x, float y, float depth) {
    float vertical=depth/view->lens;
    return v_add(v_add(v_add(view->eye,v_scale(view->forward,depth)),
        v_scale(view->right,(x-.5f)*vertical*view->aspect)),v_scale(view->up,(.5f-y)*vertical));
}

static bool project_targets(const TouchCamera *view, const float *head, TouchTarget targets[ZONE_COUNT]) {
    if (!head || view->lens<=0.f) return false;
    static const struct {float front, side, up, width, height;} position[ZONE_COUNT] = {
        {0}, {.074f,-.039f,-.064f,.032f,.033f}, {.074f,.039f,-.064f,.032f,.033f},
        {.030f,0.f,.121f,.082f,.048f}, {.092f,0.f,-.092f,.025f,.015f},
        {.106f,0.f,-.056f,.016f,.016f}
    };
    for (int i=ZONE_LEFT;i<=ZONE_NOSE;i++) {
        TouchVec p=head_local(head,position[i].front,position[i].side,position[i].up);
        p=native_touch_head_point(&touch.head,p);
        if (!project(view,p,&targets[i])) return false;
        float scale=view->lens/targets[i].depth;
        targets[i].rx=position[i].width*scale/view->aspect;
        targets[i].ry=position[i].height*scale;
    }
    return true;
}

static bool torso_zone(ContactZone zone) {
    return zone==ZONE_TORSO_LEFT || zone==ZONE_TORSO_RIGHT;
}

static bool project_torso(const TouchCamera *view, const TouchSurface surface[2], float min_facing,
                          TouchTarget targets[ZONE_COUNT]) {
    bool visible=false;
    for (int i=0;i<2;i++) {
        const TouchSurface *patch=&surface[i];
        if (v_dot(patch->normal,view->back)<min_facing) continue;
        TouchTarget *target=&targets[ZONE_TORSO_LEFT+i];
        if (!project(view,patch->center,target)) continue;
        float scale=view->lens/target->depth;
        target->rx=patch->width*fmaxf(.69f,fabsf(patch->right.x))*scale/view->aspect;
        target->ry=patch->height*scale;
        visible=true;
    }
    return visible;
}

static float target_distance(const TouchTarget *target, float x, float y) {
    if (target->rx<=0.f || target->ry<=0.f) return INFINITY;
    float dx=(x-target->x)/target->rx, dy=(y-target->y)/target->ry;
    return dx*dx+dy*dy;
}

static HemHit skirt_hit(const TouchCamera *view, const TouchVec hem[SKIRT_HEM_POINTS], float x,float y) {
    TouchTarget previous;
    if (!project(view,hem[0],&previous)) return HEM_MISS;
    float best=.026f;
    HemHit hit=HEM_MISS;
    for (int i=1;i<SKIRT_HEM_POINTS;i++) {
        TouchTarget next;
        if (!project(view,hem[i],&next)) return HEM_MISS;
        float dx=(next.x-previous.x)*view->aspect, dy=next.y-previous.y;
        float px=(x-previous.x)*view->aspect, py=y-previous.y;
        float length=dx*dx+dy*dy;
        float t=length>1e-7f?limit((px*dx+py*dy)/length,0.f,1.f):0.f;
        float distance=hypotf(px-dx*t,py-dy*t);
        if (distance<best) {
            best=distance;
            float along=(float)(i-1)+t;
            hit=along<2.65f?HEM_NEGATIVE:along>3.35f?HEM_POSITIVE:HEM_CENTER;
        }
        previous=next;
    }
    return hit;
}

static bool press_skirt(const TouchCamera *view, const TouchVec rest[SKIRT_HEM_POINTS],
                        const TouchVec current[SKIRT_HEM_POINTS], float x, float y) {
    SkirtControl *state=&touch.skirt;
    state->pending=state->dragging=false;
    HemHit hit=skirt_hit(view,current,x,y);
    if (hit==HEM_MISS && skirt_hit(view,rest,x,y)==HEM_MISS) return false;
    if (state->release>0.f) return true;
    if (!state->raised) {
        state->raised=true;
        state->reward_wait=.92f;
        return true;
    }
    state->pending=true;
    state->side=hit;
    state->held=0.f;
    state->start_x=x;
    state->start_y=y;
    TouchTarget grip;
    int anchor=hit==HEM_NEGATIVE?SKIRT_NEGATIVE_GRIP:SKIRT_POSITIVE_GRIP;
    state->depth=project(view,current[anchor],&grip)?grip.depth:1.7f;
    return true;
}

static float skirt_spring(float value, float *velocity, float goal, float dt) {
    *velocity=(*velocity+126.f*(goal-value)*dt)*expf(-14.f*dt);
    return value+*velocity*dt;
}

static void update_skirt(const TouchCamera *view, bool down, bool released, float x, float y, float dt) {
    SkirtControl *state=&touch.skirt;
    TouchVec goal[2]={{0},{0}};
    if (state->pending) {
        float dx=(x-state->start_x)*view->aspect, dy=state->start_y-y;
        float moved=hypotf(dx,dy);
        if (down) {
            state->held+=dt;
            bool side=state->side==HEM_NEGATIVE || state->side==HEM_POSITIVE;
            if (side && state->time>=.88f && (state->held>=.17f || moved>.010f))
                state->dragging=true;
            if (state->dragging) {
                float scale=state->depth/view->lens;
                float height=limit(dy*scale,-.061f,.073f);
                goal[state->side==HEM_POSITIVE]=v_add(v_scale(view->right,limit(dx*scale,-.066f,.066f)),
                    v_scale(view->up,height));
            }
        } else {
            if (released && !state->dragging && state->held<.17f && moved<.012f) {
                state->raised=false;
                state->release=.001f;
                state->release_start=state->time;
            }
            state->pending=state->dragging=false;
        }
    }
    if (state->raised) state->time=fminf(.94f,state->time+dt);
    if (state->release>0.f) {
        state->release+=dt;
        state->time=fmaxf(fminf(state->release_start,.30f),
                          state->release_start-1.70f*fmaxf(0.f,state->release-.12f));
        if (state->release>=1.27f) state->time=state->release=0.f;
    }
    for (int i=0;i<2;i++) {
        TouchVec *p=state->offset+i, *v=state->velocity+i;
        *p=(TouchVec){skirt_spring(p->x,&v->x,goal[i].x,dt),
                      skirt_spring(p->y,&v->y,goal[i].y,dt),
                      skirt_spring(p->z,&v->z,goal[i].z,dt)};
    }
}

static ContactZone locate_touch(const TouchCamera *view, const float *head, const TouchTarget targets[ZONE_COUNT],
                                bool torso_available, float x, float y) {
    if (target_distance(&targets[ZONE_CROWN],x,y) < 1.f) return ZONE_CROWN;
    if (torso_available) {
        float left=target_distance(&targets[ZONE_TORSO_LEFT],x,y);
        float right=target_distance(&targets[ZONE_TORSO_RIGHT],x,y);
        if (fminf(left,right)<1.f) return left<right?ZONE_TORSO_LEFT:ZONE_TORSO_RIGHT;
    }
    TouchVec facing=native_touch_head_direction(&touch.head,(TouchVec){head[0],head[4],head[8]});
    if (v_dot(facing,view->back)<.31f) return ZONE_NONE;
    if (target_distance(&targets[ZONE_LIPS],x,y) < 1.f) return ZONE_LIPS;
    if (target_distance(&targets[ZONE_NOSE],x,y) < 1.f) return ZONE_NOSE;
    float left=target_distance(&targets[ZONE_LEFT],x,y), right=target_distance(&targets[ZONE_RIGHT],x,y);
    return left<right ? (left<1.f ? ZONE_LEFT : ZONE_NONE) : (right<1.f ? ZONE_RIGHT : ZONE_NONE);
}

static TouchGesture gesture_for(ContactZone zone, bool nose_pinch) {
    if (zone==ZONE_CROWN) return touch.gripping ? GESTURE_GRIP : GESTURE_PET;
    if (zone==ZONE_LIPS) return GESTURE_KISS;
    if (zone==ZONE_NOSE) return nose_pinch ? GESTURE_NOSE_PINCH : GESTURE_NOSE_TAP;
    if (torso_zone(zone)) return GESTURE_TORSO_HOLD;
    if (zone!=ZONE_NONE) return touch.poke ? GESTURE_POKE : GESTURE_PINCH;
    return GESTURE_NONE;
}

static float ease(float value, float target, float speed, float dt) {
    return value + (target-value)*(1.f-expf(-speed*dt));
}

static float spring(float angle, float *velocity, float target, float dt) {
    const float damping=7.f, frequency=6.f;
    float difference=angle-target;
    float slope=(*velocity+damping*difference)/frequency;
    float sine=sinf(frequency*dt), cosine=cosf(frequency*dt), decay=expf(-damping*dt);
    float moved=difference*cosine+slope*sine;
    *velocity=decay*(frequency*(slope*cosine-difference*sine)-damping*moved);
    return target+decay*moved;
}

static void save_affinity(void) {
    if (!affinity_path[0]) return;
    wchar_t number[4];
    swprintf(number,LENGTH(number),L"%03u",affinity);
    WritePrivateProfileStringW(L"Interaction",L"Affinity",number,affinity_path);
}

static void reward(const TouchTarget *target, TouchGesture gesture) {
    unsigned oldest=0;
    for (unsigned i=0;i<TOUCH_HEART_COUNT;i++)
        if (!touch.hearts[i].active || touch.hearts[i].age>touch.hearts[oldest].age) oldest=i;
    float drift=affinity%2u ? -.014f : .014f;
    touch.hearts[oldest]=(TouchHeart){target->x+(gesture==GESTURE_KISS?.040f:.045f),
        target->y-(gesture==GESTURE_TORSO_HOLD?.060f:0.f),0.f,drift,true};
    if (affinity<MAX_AFFINITY) {
        ++affinity;
        save_affinity();
    }
    touch.badge=2.2f;
    touch.affinity_lost=false;
    TRACE("Affection %u (gesture %d)\n",affinity,gesture);
}

static void penalize_pinch(void) {
    touch.pinch_penalized=true;
    if (!affinity) return;
    --affinity;
    save_affinity();
    touch.affinity_lost=true;
    touch.badge=2.2f;
    mis_diag("affinity: %u (pinch penalty, zone %d)",affinity,touch.zone);
}

static void update_skirt_reaction(const TouchTarget *cheek, float dt) {
    SkirtControl *skirt=&touch.skirt;
    float shyness=skirt->raised?limit(skirt->time/.55f,0.f,1.f):0.f;
    skirt->shyness=ease(skirt->shyness,shyness,skirt->raised?11.f:5.5f,dt);
    if (skirt->raised && skirt->time>=.94f) {
        skirt->reward_wait-=dt;
        if (skirt->reward_wait<=0.f && cheek->rx>0.f) {
            TouchTarget heart=*cheek;
            heart.y-=.024f;
            reward(&heart,GESTURE_SKIRT);
            skirt->reward_wait=1.45f;
        }
    }
}

static void update_reaction(TouchGesture gesture, bool contact, float dx, float dy, float speed,
                            const TouchTarget *target, bool gentle_motion, float press_seconds, float dt) {
    bool pet=gesture==GESTURE_PET && contact, grip=gesture==GESTURE_GRIP && contact;
    bool pinch=gesture==GESTURE_PINCH && contact, poke=gesture==GESTURE_POKE && contact;
    bool nose_tap=gesture==GESTURE_NOSE_TAP && (contact || touch.nose_tap>0.f);
    bool nose_pinch=gesture==GESTURE_NOSE_PINCH && contact;
    bool kiss=gesture==GESTURE_KISS && contact, torso_hold=gesture==GESTURE_TORSO_HOLD && contact;
    if (contact) touch.hold_time+=dt;
    if (!touch.pinch_penalized && (nose_pinch ||
        (pinch && (press_seconds>=cheek_hold_limit || hypotf(dx,dy)>=cheek_pull_limit))))
        penalize_pinch();
    if (pet) {
        if (speed>.018f && speed<.28f && touch.hold_time>.12f) touch.stroke_time+=dt;
        if (touch.stroke_time>=.59f && touch.hold_time>=touch.next_reward) {
            reward(target,gesture);
            touch.next_reward=touch.hold_time+1.15f;
            touch.stroke_time=0.f;
        }
    }
    if ((kiss || torso_hold) && touch.hold_time>=touch.next_reward) {
        reward(target,gesture);
        touch.next_reward=touch.hold_time+(torso_hold?1.45f:1.30f);
    }
    bool scalp=pet || grip;
    float sideways=scalp?tanhf(dx/.082f):0.f;
    float depth=scalp?tanhf(-dy/.059f):0.f;
    if (scalp || kiss || touch.skirt.raised) {
        touch.blush_linger=2.65f;
        touch.blush_peak=touch.skirt.raised?1.f:kiss?.98f:.82f;
    } else touch.blush_linger=fmaxf(0.f,touch.blush_linger-dt);
    float baseline=affinity>=BLUSH_AFFINITY?.56f:0.f;
    float blush_target=touch.blush_linger>0.f?fmaxf(baseline,touch.blush_peak):baseline;
    touch.blush=ease(touch.blush,blush_target,blush_target>touch.blush?7.f:3.9f,dt);
    float comfort=scalp?limit((touch.hold_time-.085f)/.24f,0.f,1.f):0.f;
    touch.comfort=ease(touch.comfort,comfort,scalp?12.f:6.f,dt);

    float tick=touch.hold_time*6.1f;
    float pulse=.95f+.05f*sinf(tick);
    touch.smile=ease(touch.smile,pinch?.28f:poke?.32f:nose_tap?.16f:torso_hold?.26f:0.f,11.f,dt);
    touch.purse=ease(touch.purse,kiss?pulse:0.f,kiss?10.f:12.f,dt);
    touch.squint=ease(touch.squint,kiss?.98f:nose_pinch?.27f:nose_tap?.15f:pinch?.09f:0.f,12.f,dt);
    float wink_side=touch.zone==ZONE_LEFT?-1.f:1.f;
    touch.wink=ease(touch.wink,pinch?wink_side*.42f:poke?wink_side*.74f:0.f,16.f,dt);
    touch.brow=ease(touch.brow,pinch?.36f:poke?.66f:nose_pinch?.29f:nose_tap?.18f:0.f,13.f,dt);
    touch.grip=ease(touch.grip,grip || torso_hold?1.f:0.f,11.f,dt);

    TouchVec *torso=&touch.head.torso_angles, *velocity=&touch.torso_velocity;
    float drag_side=torso_hold?tanhf(dx/.047f):0.f;
    float drag_up=torso_hold?tanhf(dy/.040f):0.f;
    float sway_gain=gentle_motion?.63f:1.f, surface_gain=gentle_motion?.68f:1.f;
    torso->x=spring(torso->x,&velocity->x,depth*(grip?.145f:.11f)-drag_up*.053f*sway_gain,dt);
    torso->y=spring(torso->y,&velocity->y,sideways*(grip?.115f:.082f)+drag_side*.063f*sway_gain,dt);
    torso->z=spring(torso->z,&velocity->z,-sideways*(grip?.14f:.095f)-drag_side*.060f*sway_gain,dt);
    touch.torso_drag_x=ease(touch.torso_drag_x,drag_side*.017f*surface_gain,12.f,dt);
    touch.torso_drag_y=ease(touch.torso_drag_y,drag_up*.014f*surface_gain,12.f,dt);
    float shift_x=pinch?limit(dx*.085f,-.0045f,.0045f):0.f;
    float shift_z=kiss?.019f*pulse:nose_pinch?-.007f:nose_tap?-.0035f:0.f;
    touch.head.shift.x=ease(touch.head.shift.x,shift_x,9.f,dt);
    touch.head.shift.z=ease(touch.head.shift.z,shift_z,8.f,dt);
    float head_gain=gentle_motion?.82f:1.f;
    float yaw=sideways*(grip?.39f:.29f)*head_gain;
    float roll=-sideways*(grip?.125f:.09f)*head_gain;
    float pitch=scalp?(.036f+depth*(grip?.215f:.16f))*head_gain:kiss?-.102f*pulse:0.f;
    touch.head.roll=ease(touch.head.roll,roll,9.f,dt);
    touch.head.yaw=ease(touch.head.yaw,yaw,10.f,dt);
    touch.head.pitch=ease(touch.head.pitch,pitch,9.f,dt);
}

/* Start a chain drag on joint `pick` (links neighbouring chains within ~8 cm). */
static void start_chain_grab(const NativeChainJoint *joints, int joint_count, int pick, float depth) {
    touch.chain=joints[pick].chain;
    touch.chain_grab=joints[pick].index;
    touch.chain_depth=depth;
    touch.chain_held=true;
    touch.chain_blend=0.f;
    touch.chain_offset=(TouchVec){0,0,0};
    TouchVec grab_point=joints[pick].position;
    touch.link_count=0;
    touch.links[touch.link_count++]=(typeof(touch.links[0])){touch.chain,touch.chain_grab,1.f};
    for (int i=0;i<joint_count;i++) {
        if (joints[i].chain==touch.chain) continue;
        TouchVec d=v_sub(joints[i].position,grab_point);
        float w=expf(-v_dot(d,d)/(.08f*.08f));
        if (w<.12f) continue;
        int m=0;
        while (m<touch.link_count && touch.links[m].chain!=joints[i].chain) m++;
        if (m<touch.link_count) {
            if (w>touch.links[m].weight) { touch.links[m].weight=w; touch.links[m].grab=joints[i].index; }
        } else if (touch.link_count<12) {
            touch.links[touch.link_count++]=(typeof(touch.links[0])){joints[i].chain,joints[i].index,w};
        }
    }
}

static void vr_grab_nearest(int h, TouchVec hp, const NativeChainJoint *joints, int joint_count, const float *head) {
        {
            /* nearest target, distance relative to its reach: chain joint 8 cm, wrist / ankle 10 cm, head 15 cm */
            float best_ratio=1.f; int kind=0, pick=-1, limb=-1; TouchVec limb_pos={0};
            for (int i=0;i<joint_count;i++) {
                TouchVec d=v_sub(joints[i].position,hp);
                float r=sqrtf(v_dot(d,d))/.08f;
                if (r<best_ratio) { best_ratio=r; kind=1; pick=i; }
            }
            for (int side=0;side<4;side++) {
                TouchVec sh,el,wr;
                if (!native_touch_arm_points(side,&sh,&el,&wr)) continue;
                TouchVec d=v_sub(wr,hp);
                float r=sqrtf(v_dot(d,d))/.10f;
                if (r<best_ratio) { best_ratio=r; kind=2; limb=side; limb_pos=wr; }
            }
            if (head) {
                TouchVec hc=head_local(head,.02f,0.f,.05f), d=v_sub(hc,hp);
                float r=sqrtf(v_dot(d,d))/.15f;
                if (r<best_ratio) { best_ratio=r; kind=3; }
            }
            if (kind==2 && touch.arm_vr!=(1-h)) {
                touch.arm_side=limb; touch.arm_held=true; touch.arm_vr=h; touch.arm_mode=0;
                touch.vr_hand0[h]=hp; touch.vr_target0[h]=limb_pos; touch.arm_target=limb_pos;
                mis_diag("vr grab: hand %d -> %s %s",h,limb<2?"wrist":"ankle",(limb&1)?"R":"L");
            } else if (kind==1 && touch.chain_vr!=(1-h)) {
                start_chain_grab(joints,joint_count,pick,0.f);
                touch.chain_vr=h;
                touch.vr_hand0[h]=hp;
                mis_diag("vr grab: hand %d -> %s joint %d, %d linked",h,
                    native_touch_chain_name(touch.chain),touch.chain_grab,touch.link_count-1);
            } else if (kind==3 && touch.head_vr!=(1-h)) {
                touch.head_vr=h; touch.head_hand0=hp; touch.head_pivot=touch.head.neck_top; touch.hold_time=0.f;
                mis_diag("vr grab: hand %d -> head",h);
            } else mis_diag("vr grab: hand %d, nothing within reach",h);
        }
}

/* VR grab: dispatch on the dominant bone of the surface under the hand. */
static void vr_attach(int h, const NativeTouchPick *hit) {
    if (!hit->object || hit->bone<0) return;
    touch.att_obj[h]=hit->object; touch.att_bone[h]=hit->bone;
    touch.att_point[h]=hit->world_point; touch.att_normal[h]=hit->world_normal; touch.att_id[h]++;
}

static void vr_grab_dispatch(int h, const NativeTouchPick *hit, const NativeChainJoint *joints, int joint_count,
                             const float *head) {
    TouchVec hp=touch.grab_hand[h];
    unsigned c=hit->bone_class;
    static const unsigned upper[4]={TOUCH_CLS_UPPER_L,TOUCH_CLS_UPPER_R,TOUCH_CLS_THIGH_L,TOUCH_CLS_THIGH_R};
    static const unsigned lower[4]={TOUCH_CLS_FORE_L,TOUCH_CLS_FORE_R,TOUCH_CLS_SHIN_L,TOUCH_CLS_SHIN_R};
    if (hit->chain>=0) {
        int pick=-1;
        for (int i=0;i<joint_count;i++) if (joints[i].chain==hit->chain && joints[i].index==hit->chain_index) { pick=i; break; }
        if (pick>=0 && touch.chain_vr!=(1-h)) {
            start_chain_grab(joints,joint_count,pick,0.f);
            touch.chain_vr=h; touch.vr_hand0[h]=hp;
            mis_diag("vr grab: hand %d -> %s joint %d (surface), %d linked",h,native_touch_chain_name(touch.chain),touch.chain_grab,touch.link_count-1);
            vr_attach(h,hit);
            return;
        }
    }
    for (int limb=0;limb<4;limb++) {
        if (!(c&(upper[limb]|lower[limb])) || touch.arm_vr==(1-h)) continue;
        TouchVec sh,el,wr;
        if (!native_touch_arm_points(limb,&sh,&el,&wr)) { mis_diag("vr grab: limb %d joints missing",limb); native_touch_limb_diag(); break; }
        touch.arm_side=limb; touch.arm_held=true; touch.arm_vr=h; touch.vr_hand0[h]=hp;
        if (c&lower[limb]) { touch.arm_mode=0; touch.vr_target0[h]=wr; touch.arm_target=wr; }
        else { touch.arm_mode=1; touch.arm_point=hit->world_point; touch.vr_target0[h]=hit->world_point; touch.arm_target=hit->world_point; }
        mis_diag("vr grab: hand %d -> %s %s %s",h,limb<2?"arm":"leg",(limb&1)?"R":"L",(c&lower[limb])?"lower (IK)":"upper (aim)");
        vr_attach(h,hit);
        return;
    }
    if ((c&(TOUCH_CLS_HEAD|TOUCH_CLS_NECK)) && touch.head_vr!=(1-h)) {
        touch.head_vr=h; touch.head_hand0=hp; touch.head_pivot=touch.head.neck_top; touch.hold_time=0.f;
        mis_diag("vr grab: hand %d -> head",h);
        vr_attach(h,hit);
        return;
    }
    if (touch.body_vr<0 && hit->bone>=0 && !(c&(TOUCH_CLS_HEAD|TOUCH_CLS_NECK))) {
        /* everything else on the body (chest, back, belly, hips, cloth over them): the torso */
        touch.body_vr=h; touch.body_point=hit->world_point; touch.body_target=hit->world_point; touch.body_hand0=hp;
        mis_diag("vr grab: hand %d -> torso (bone class 0x%x)",h,c);
        vr_attach(h,hit);
        return;
    }
    mis_diag("vr grab: hand %d surface bone class 0x%x not grabbable, trying nearest",h,c);
    vr_grab_nearest(h,hp,joints,joint_count,head);
}

enum { PICK_MOUSE_GRAB=100 };
/* Mouse grab without a usable surface hit: wrist within ~5% of the screen, else the nearest chain joint. */
static void mouse_grab_fallback(const TouchCamera *view, float click_x, float click_y, float aspect,
                                const NativeChainJoint *joints, int joint_count) {
    bool grabbed=false;
    float best=.05f*.05f;
    for (int side=0;side<4;side++) {
        TouchVec sh,el,wr; TouchTarget hit;
        if (!native_touch_arm_points(side,&sh,&el,&wr) || !project(view,wr,&hit)) continue;
        float ddx=(hit.x-click_x)*aspect, ddy=hit.y-click_y, d=ddx*ddx+ddy*ddy;
        if (d<best) {
            best=d; grabbed=true;
            touch.arm_side=side; touch.arm_depth=hit.depth;
            touch.arm_grab_offset=v_sub(wr,unproject(view,click_x,click_y,hit.depth));
            touch.arm_target=wr;
        }
    }
    if (grabbed) {
        touch.arm_held=true;
        touch.arm_vr=-1;
        touch.arm_mode=0;
        touch.chain=-1; touch.chain_blend=0.f; touch.link_count=0;
        mis_diag("hand grab (fallback): side %d, depth %.2f",touch.arm_side,touch.arm_depth);
        return;
    }
    best=.045f*.045f;
    int pick=-1;
    TouchTarget hit, best_hit={0};
    for (int i=0;i<joint_count;i++) {
        if (!strncmp(native_touch_chain_name(joints[i].chain),"opai",4)) continue;
        if (!project(view,joints[i].position,&hit)) continue;
        float ddx=(hit.x-click_x)*aspect, ddy=hit.y-click_y, d=ddx*ddx+ddy*ddy;
        if (d<best) { best=d; pick=i; best_hit=hit; }
    }
    if (pick>=0) {
        start_chain_grab(joints,joint_count,pick,best_hit.depth);
        touch.chain_vr=-1;
        mis_diag("chain grab (fallback): %s joint %d, depth %.2f, %d linked chains",
            native_touch_chain_name(touch.chain),touch.chain_grab,best_hit.depth,touch.link_count-1);
    }
}

/* Mouse grab on the surface under the cursor, by the dominant bone of the hit vertex. */
static void mouse_grab_dispatch(const NativeTouchPick *hit, const TouchCamera *view, float aspect,
                                const NativeChainJoint *joints, int joint_count) {
    float cx=touch.grab_click_x, cy=touch.grab_click_y;
    unsigned c=hit->bone_class;
    static const unsigned upper[4]={TOUCH_CLS_UPPER_L,TOUCH_CLS_UPPER_R,TOUCH_CLS_THIGH_L,TOUCH_CLS_THIGH_R};
    static const unsigned lower[4]={TOUCH_CLS_FORE_L,TOUCH_CLS_FORE_R,TOUCH_CLS_SHIN_L,TOUCH_CLS_SHIN_R};
    TouchTarget t;
    if (!project(view,hit->world_point,&t)) { mouse_grab_fallback(view,cx,cy,aspect,joints,joint_count); return; }
    TouchVec base=unproject(view,cx,cy,t.depth);
    if (hit->chain>=0) {
        for (int i=0;i<joint_count;i++) if (joints[i].chain==hit->chain && joints[i].index==hit->chain_index) {
            if (!strncmp(native_touch_chain_name(joints[i].chain),"opai",4)) break;
            TouchTarget jt;
            float depth=project(view,joints[i].position,&jt)?jt.depth:t.depth;
            start_chain_grab(joints,joint_count,i,depth);
            touch.chain_vr=-1;
            mis_diag("chain grab: %s joint %d (surface), depth %.2f, %d linked chains",
                native_touch_chain_name(touch.chain),touch.chain_grab,depth,touch.link_count-1);
            return;
        }
    }
    for (int limb=0;limb<4;limb++) {
        if (!(c&(upper[limb]|lower[limb]))) continue;
        TouchVec sh,el,wr;
        if (!native_touch_arm_points(limb,&sh,&el,&wr)) { mis_diag("mouse grab: limb %d joints missing",limb); native_touch_limb_diag(); break; }
        touch.arm_side=limb; touch.arm_held=true; touch.arm_vr=-1; touch.arm_depth=t.depth;
        if (c&lower[limb]) { touch.arm_mode=0; touch.arm_target=wr; touch.arm_grab_offset=v_sub(wr,base); }
        else { touch.arm_mode=1; touch.arm_point=hit->world_point; touch.arm_target=hit->world_point;
               touch.arm_grab_offset=v_sub(hit->world_point,base); }
        touch.chain=-1; touch.chain_blend=0.f; touch.link_count=0;
        mis_diag("mouse grab: %s %s %s, depth %.2f",limb<2?"arm":"leg",(limb&1)?"R":"L",(c&lower[limb])?"lower (IK)":"upper (aim)",t.depth);
        return;
    }
    if (touch.body_vr<0 && hit->bone>=0 && !(c&(TOUCH_CLS_HEAD|TOUCH_CLS_NECK))) {
        touch.body_vr=2; touch.body_point=hit->world_point; touch.body_target=hit->world_point;
        touch.body_depth=t.depth; touch.body_offset=v_sub(hit->world_point,base);
        mis_diag("mouse grab: torso (bone class 0x%x), depth %.2f",c,t.depth);
        return;
    }
    mis_diag("mouse grab: surface bone class 0x%x not grabbable, trying nearest",c);
    mouse_grab_fallback(view,cx,cy,aspect,joints,joint_count);
}

static void update_touch(void *swap_chain, bool toggle) {
    RECT bounds;
    if (!GetClientRect(game_window,&bounds) || bounds.right<1 || bounds.bottom<1) return;
    LONG coords=read_flag(&mouse_coords), pressed=read_flag(&mouse_press);
    bool foreground=GetForegroundWindow()==game_window;
    bool down=foreground && read_flag(&mouse_down);
    LONG released=read_flag(&mouse_release);
    bool right_clicked=InterlockedExchange(&mouse_toggle,0)!=0;
    if ((toggle || right_clicked) && !down) touch.poke=!touch.poke;

    ULONGLONG now=GetTickCount64();
    float dt=touch.frame_time?limit((float)(now-touch.frame_time)*.001f,.001f,.05f):.016f;
    touch.frame_time=now;
    float width=(float)bounds.right,height=(float)bounds.bottom,aspect=width/height;
    float x=GET_X_LPARAM(coords)/width,y=GET_Y_LPARAM(coords)/height;
    bool inside=x>=0.f && x<1.f && y>=0.f && y<1.f;
    float speed=hypotf((x-touch.last_x)*aspect,y-touch.last_y)/dt;
    touch.last_x=x;
    touch.last_y=y;

    const float *head=current_head();
    const void *actor=head?(const uint8_t *)head-ROB_HEAD:NULL;
    TouchCamera view={0};
    if (!current_camera(&view,aspect)) view.lens=0.f;
    const NativeChainJoint *joints=NULL;
    int joint_count=native_touch_chain_snapshot(&joints);
    /* VR controllers: grab with the grip (squeeze) button */
    if (!freecam_hands_searched) log_vr_hands(NULL);
    FcvHands vrh;
    bool vr_ok=mode==MODE_PV && freecam_hands && freecam_hands(&vrh);
    for (int h=0;h<2;h++) {
        float sq=vr_ok && vrh.hand[h].valid?vrh.hand[h].squeeze:0.f;
        TouchVec hp=vr_ok?(TouchVec){vrh.hand[h].pos[0],vrh.hand[h].pos[1],vrh.hand[h].pos[2]}:(TouchVec){0,0,0};
        bool pressed_now=sq>.6f && touch.vr_prev_squeeze[h]<=.6f && vr_ok && vrh.hand[h].valid;
        bool released_now=sq<.35f;
        touch.vr_prev_squeeze[h]=sq;
        if (pressed_now) {
            touch.grab_wait[h]=1;          /* point query at the hand, dispatched when the result arrives */
            touch.grab_hand[h]=hp;
        }
        if (touch.grab_wait[h] && !touch.pick_issue && !touch.poke_pending) {
            touch.pick_issue=true; touch.pick_point=true; touch.pick_tip=hp;
            touch.poke_pending=true; touch.poke_wait=0; touch.pick_owner=1+h;
            touch.grab_wait[h]=0;
        }
        if (touch.head_vr==h && (released_now || !vr_ok)) touch.head_vr=-1;
        if (touch.chain_vr==h) {
            if (released_now || !vr_ok) { touch.chain_held=false; touch.chain_vr=-1; }
            else touch.chain_offset=v_sub(hp,touch.vr_hand0[h]);
        }
        if (touch.arm_vr==h) {
            if (released_now || !vr_ok) { touch.arm_held=false; touch.arm_vr=-1; }
            else touch.arm_target=v_add(touch.vr_target0[h],v_sub(hp,touch.vr_hand0[h]));
        }
        if (touch.body_vr==h) {
            if (released_now || !vr_ok) touch.body_vr=-1;
            else touch.body_target=v_add(touch.body_point,v_sub(hp,touch.body_hand0));
        }
        if (touch.att_obj[h] && touch.chain_vr!=h && touch.arm_vr!=h && touch.head_vr!=h && touch.body_vr!=h) touch.att_obj[h]=NULL;
        /* trigger: poke with the index fingertip */
        float trig=vr_ok && vrh.hand[h].valid?vrh.hand[h].trigger:0.f;
        TouchVec tip;
        bool have_tip=native_touch_vr_tip(h,&tip);
        if (touch.poke_vr==h && touch.poke_has && touch.poke_held && trig>=.05f && have_tip &&
            !touch.pick_issue && !touch.poke_pending) {
            /* follow the fingertip: nearest vertex on the poked mesh this frame */
            { TouchVec wp_,wn_; touch.pick_ref=native_touch_poke_world(&wp_,&wn_)?v_unit(wn_):(TouchVec){0,0,0}; }
            touch.pick_issue=true; touch.pick_point=true; touch.pick_tip=tip;
            touch.poke_pending=true; touch.poke_wait=0; touch.pick_owner=-1;
            touch.pick_filter_object=touch.poke_target.object; touch.pick_filter_mesh=touch.poke_target.mesh;
        }
        if (touch.poke_vr==h) {
            if (trig<.05f) { touch.poke_held=false; touch.poke_vr=-1; }
            else if (touch.poke_has) {
                TouchVec wp,wn;
                bool tracked=native_touch_poke_world(&wp,&wn);
                bool away=tracked && have_tip && v_dot(v_sub(tip,wp),v_sub(tip,wp))>.07f*.07f;
                touch.poke_miss=away?touch.poke_miss+1:0;
                if (touch.poke_miss>6) { touch.poke_held=false; touch.poke_vr=-1; }
            }
        } else if (trig>.08f && have_tip && touch.poke_vr<0 && !touch.poke_pending && !touch.poke_held &&
                   !touch.pick_issue && (touch.vr_frame++%4)==0) {
            touch.pick_issue=true; touch.pick_point=true; touch.pick_tip=tip;
            touch.poke_pending=true; touch.poke_wait=0; touch.poke_vr=h; touch.poke_miss=0; touch.pick_owner=0;
        }
    }
    TouchVec char_left={1,0,0}, char_up={0,1,0};
    if (head) {
        /* character axes from the head bone, flattened to the horizontal plane */
        TouchVec fwd=v_unit((TouchVec){head[0],0.f,head[8]}), left=v_unit((TouchVec){head[1],0.f,head[9]});
        if (mode==MODE_PV && v_dot(fwd,fwd)>.5f && v_dot(left,left)>.5f) {
            touch.head.forward=fwd; touch.head.left=left;
            char_left=left;
        } else {
            touch.head.forward=touch.head.left=(TouchVec){0,0,0};
        }
        if (!native_touch_head_joints(actor,&touch.head)) head=NULL;
    }
    TouchTarget targets[ZONE_COUNT]={0};
    bool tracked=project_targets(&view,head,targets);
    TouchSurface torso[2];
    float min_facing;
    bool torso_surf=mode==MODE_PREVIEW && tracked && native_touch_torso_surfaces(actor,torso,&min_facing);
    bool torso_available=torso_surf && project_torso(&view,torso,min_facing,targets);
    { static int lt=-1,ls=-1,la=-1; if (tracked!=lt||torso_surf!=ls||torso_available!=la) {
        lt=tracked; ls=torso_surf; la=torso_available;
        mis_diag("torso: tracked=%d surfaces=%d projected=%d",lt,ls,la); } }
    TouchVec hem[SKIRT_HEM_POINTS], raised[SKIRT_HEM_POINTS];
    bool skirt_available=mode==MODE_PREVIEW && tracked && native_touch_skirt_hem(actor,hem,raised);
    if (!skirt_available) touch.skirt=(SkirtControl){0};
    bool skirt_hover=inside && skirt_available &&
        (skirt_hit(&view,raised,x,y)!=HEM_MISS || skirt_hit(&view,hem,x,y)!=HEM_MISS);
    if (torso_zone(touch.zone) && !torso_available) touch.zone=ZONE_NONE;
    ContactZone hover=inside && tracked && !skirt_hover ?
        locate_touch(&view,head,targets,torso_available,x,y) : ZONE_NONE;
    if (pressed!=touch.press) {
        touch.press=pressed;
        touch.press_tick=(ULONGLONG)InterlockedCompareExchange64(&mouse_press_tick,0,0);
        LONG click=read_flag(&mouse_press_coords);
        float click_x=GET_X_LPARAM(click)/width, click_y=GET_Y_LPARAM(click)/height;
        bool skirt_click=foreground && skirt_available &&
            press_skirt(&view,hem,raised,click_x,click_y);
        ContactZone clicked=tracked && !skirt_click && foreground?
            locate_touch(&view,head,targets,torso_available,click_x,click_y):ZONE_NONE;
        touch.zone=(down || (clicked==ZONE_NOSE && released==pressed))?clicked:ZONE_NONE;
        touch.start_x=click_x; touch.start_y=click_y;
        touch.hold_time=0.f; touch.idle_hold=0.f; touch.stroke_time=0.f; touch.next_reward=.57f;
        touch.nose_tap=0.f;
        touch.gripping=touch.pinch_penalized=touch.nose_tap_played=false;
        touch.hand_right=torso_zone(touch.zone)?touch.zone==ZONE_TORSO_RIGHT:click_x>=.5f;
        if (touch.zone!=ZONE_NONE) {
            touch.offset_x=click_x-targets[touch.zone].x;
            touch.offset_y=click_y-targets[touch.zone].y;
        }
        TRACE("Contact %d (%.3f, %.3f)\n",touch.zone,x,y);
        if (down) mis_diag("press: zone %d poke %d at (%.3f, %.3f)",(int)touch.zone,(int)touch.poke,click_x,click_y);
        touch.chain_held=false;
        touch.poke_held=false;
        bool body_poke=mode==MODE_PV && down && !skirt_click && touch.zone==ZONE_NONE && touch.poke && view.lens>0.f;
        if (body_poke) {
            touch.pick_owner=0;
            touch.pick_issue=true;
            touch.pick_point=false;
            touch.poke_vr=-1;
            touch.poke_pending=true;
            touch.poke_wait=0;
        } else if (mode==MODE_PV && down && !skirt_click && touch.zone==ZONE_NONE && view.lens>0.f) {
            /* grab: what is under the cursor (surface pick, result next frame) */
            touch.pick_owner=PICK_MOUSE_GRAB;
            touch.pick_issue=true;
            touch.pick_point=false;
            touch.poke_pending=true;
            touch.poke_wait=0;
            touch.grab_click_x=click_x; touch.grab_click_y=click_y;
        }
    }
    if (touch.chain>=0) {
        if (touch.chain_held && !down && touch.chain_vr<0) touch.chain_held=false;
        if (touch.chain_held && touch.chain_vr>=0) {
            touch.chain_blend=ease(touch.chain_blend,1.f,22.f,dt);
        } else if (touch.chain_held && view.lens>0.f) {
            bool have_grab=false;
            TouchVec grab={0};
            for (int i=0;i<joint_count && !have_grab;i++)
                if (joints[i].chain==touch.chain && joints[i].index==touch.chain_grab) { grab=joints[i].position; have_grab=true; }
            if (have_grab) {
                TouchVec offset=v_sub(unproject(&view,x,y,touch.chain_depth),grab);
                float length=sqrtf(v_dot(offset,offset));
                if (length>.6f) offset=v_scale(offset,.6f/length);
                touch.chain_offset=offset;
            }
            touch.chain_blend=ease(touch.chain_blend,1.f,22.f,dt);
        } else {
            touch.chain_blend=ease(touch.chain_blend,0.f,6.5f,dt);
            if (touch.chain_blend<.003f) { touch.chain=-1; touch.chain_blend=0.f; touch.link_count=0; }
        }
    }
    if (touch.arm_side>=0) {
        if (touch.arm_held && !down && touch.arm_vr<0) touch.arm_held=false;
        if (touch.arm_held && touch.arm_vr>=0) {
            touch.arm_blend=ease(touch.arm_blend,1.f,18.f,dt);
        } else if (touch.arm_held && view.lens>0.f) {
            touch.arm_target=v_add(unproject(&view,x,y,touch.arm_depth),touch.arm_grab_offset);
            touch.arm_blend=ease(touch.arm_blend,1.f,18.f,dt);
        } else {
            touch.arm_blend=ease(touch.arm_blend,0.f,6.f,dt);
            if (touch.arm_blend<.003f) { touch.arm_side=-1; touch.arm_blend=0.f; }
        }
    }
    /* torso grab (mouse: drag at the grab depth; VR: updated with the controller above) */
    if (touch.body_vr==2) {
        if (down && view.lens>0.f) touch.body_target=v_add(unproject(&view,x,y,touch.body_depth),touch.body_offset);
        else touch.body_vr=-1;
    }
    touch.body_blend=ease(touch.body_blend,touch.body_vr>=0?1.f:0.f,touch.body_vr>=0?18.f:6.f,dt);
    if (touch.poke_pending) {
        NativeTouchPick hit;
        if (touch.pick_owner<0) {
            if (native_touch_pick_result(&hit)) {
                touch.poke_pending=false; touch.pick_owner=0;
                touch.poke_target.vertex=hit.vertex;
                touch.poke_target.bind_point=hit.bind_point; touch.poke_target.bind_normal=hit.bind_normal;
                touch.poke_target.world_point=hit.world_point; touch.poke_target.world_normal=hit.world_normal;
            } else if (++touch.poke_wait>2) {
                touch.poke_pending=false; touch.pick_owner=0;
                if (touch.poke_vr>=0) { touch.poke_held=false; touch.poke_vr=-1; }
            }
        } else if (touch.pick_owner==PICK_MOUSE_GRAB) {
            if (native_touch_pick_result(&hit)) {
                touch.poke_pending=false; touch.pick_owner=0;
                if (down && view.lens>0.f) mouse_grab_dispatch(&hit,&view,aspect,joints,joint_count);
            } else if (++touch.poke_wait>3) {
                touch.poke_pending=false; touch.pick_owner=0;
                if (down && view.lens>0.f) mouse_grab_fallback(&view,touch.grab_click_x,touch.grab_click_y,aspect,joints,joint_count);
            }
        } else if (touch.pick_owner>0) {
            int h=touch.pick_owner-1;
            if (native_touch_pick_result(&hit)) {
                touch.poke_pending=false; touch.pick_owner=0;
                vr_grab_dispatch(h,&hit,joints,joint_count,head);
            } else if (++touch.poke_wait>10) {
                touch.poke_pending=false; touch.pick_owner=0;
                vr_grab_nearest(h,touch.grab_hand[h],joints,joint_count,head);
            }
        } else if (native_touch_pick_result(&hit)) {
            touch.poke_pending=false;
            touch.poke_target=hit;
            touch.poke_s_valid=false;
            touch.poke_has=true;
            touch.poke_held=touch.poke_vr>=0?true:down;
            if (touch.poke_vr>=0) mis_diag("vr poke: hand %d mesh %d vertex %d (%.3f m from the fingertip)",touch.poke_vr,hit.mesh,hit.vertex,hit.depth);
        } else if (++touch.poke_wait>10) { touch.poke_pending=false; if (!touch.poke_has) touch.poke_vr=-1; }
    }
    if (touch.poke_held && !down && touch.poke_vr<0) touch.poke_held=false;
    if (touch.poke_held && down && touch.poke_vr<0 && touch.poke_has && view.lens>0.f &&
        !touch.pick_issue && !touch.poke_pending) {
        /* mouse poke drag: the cursor ray itself, on the poked mesh only (front surface, averaged).
           (A tangent-plane guess fed back into a point query wandered around thin limbs.) */
        TouchVec wp,wn;
        touch.pick_issue=true; touch.pick_point=false; touch.pick_ray_x=x; touch.pick_ray_y=y; touch.pick_ray_set=true;
        touch.poke_pending=true; touch.poke_wait=0; touch.pick_owner=-1;
        touch.pick_filter_object=touch.poke_target.object; touch.pick_filter_mesh=touch.poke_target.mesh;
        touch.pick_ref=native_touch_poke_world(&wp,&wn)?v_unit(wn):(TouchVec){0,0,0};
    }
    if (touch.poke_has) {
        float goal=touch.poke_held?1.f:0.f;
        if (touch.poke_held && touch.poke_vr>=0) {
            /* depth = how far the fingertip is below the (undeformed) surface, 1.2 cm = full */
            TouchVec wp,wn,tip;
            goal=0.f;
            if (native_touch_poke_world(&wp,&wn) && native_touch_vr_tip(touch.poke_vr,&tip)) {
                tip=v_sub(tip,touch.vr_off[touch.poke_vr]);        /* where the real fingertip is */
                float full=fmaxf(native_touch_poke_depth()*native_touch_poke_soft(),.001f);
                goal=limit(v_dot(v_sub(wp,tip),v_unit(wn))/full,0.f,1.f);
            }
        }
        touch.poke_pressure=ease(touch.poke_pressure,goal,touch.poke_held?19.f:11.f,dt);
        if (!touch.poke_held && touch.poke_pressure<.01f) { touch.poke_has=false; touch.poke_pressure=0.f; }
    }
    bool body_contact=touch.poke_has && touch.poke_held && touch.poke_vr<0;
    if (skirt_available)
        update_skirt(&view,down,foreground && released==touch.press,x,y,dt);
    TouchTarget *target=&targets[touch.zone];
    bool contact=down && tracked && touch.zone!=ZONE_NONE && target->rx>0.f;
    float vertical=tracked?(contact?target->depth:targets[ZONE_RIGHT].depth)/view.lens:1.f;
    float dx=contact?(x-touch.start_x)*vertical*aspect:0.f;
    float dy=contact?(touch.start_y-y)*vertical:0.f;
    if (mode==MODE_PV && contact) {
        TouchVec world=v_add(v_scale(view.right,dx),v_scale(view.up,dy));
        dx=v_dot(world,char_left);
        dy=v_dot(world,char_up);
    }
    if (contact && touch.zone==ZONE_CROWN && !touch.gripping) {
        touch.idle_hold=limit(touch.idle_hold+(speed<.037f?dt:-3.f*dt),0.f,1.f);
        if (touch.idle_hold>.71f) {
            touch.gripping=true;
            touch.start_x=x; touch.start_y=y;
            touch.offset_x=x-target->x; touch.offset_y=y-target->y;
            dx=dy=0.f;
            TRACE("Grip latched\n");
        }
    }
    float press_seconds=now>=touch.press_tick ? (float)(now-touch.press_tick)*.001f : 0.f;
    if (!down) touch.gripping=false;
    if (tracked && foreground && !down && touch.zone==ZONE_NOSE && released==touch.press &&
        !touch.pinch_penalized && !touch.nose_tap_played) {
        touch.nose_tap=.19f;
        touch.nose_tap_played=true;
    }
    touch.nose_tap=fmaxf(0.f,touch.nose_tap-dt);
    TouchGesture gesture=gesture_for(touch.zone,contact && press_seconds>=nose_pinch_delay);
    bool nose_feedback=tracked && foreground && touch.nose_tap>0.f;
    if (body_contact && touch.zone==ZONE_NONE) { gesture=GESTURE_POKE; contact=true; }
    update_skirt_reaction(&targets[ZONE_RIGHT],dt);
    {
        TouchGesture rg=gesture; bool rc=contact; float rdx=dx, rdy=dy;
        if (touch.head_vr>=0) { rg=GESTURE_GRIP; rc=true; rdx=rdy=0.f; }   /* VR head grab: the stock "held" face */
        update_reaction(rg,rc,rdx,rdy,speed,target,native_touch_uses_gentle_motion(actor),press_seconds,dt);
    }
    if (touch.head_vr>=0 && vr_ok && vrh.hand[touch.head_vr].valid && head) {
        /* VR head grab: turn the head about the neck pivot toward the hand */
        TouchVec hp={vrh.hand[touch.head_vr].pos[0],vrh.hand[touch.head_vr].pos[1],vrh.hand[touch.head_vr].pos[2]};
        TouchVec a=v_sub(touch.head_hand0,touch.head_pivot), b=v_sub(hp,touch.head_pivot);
        TouchVec up={0,1,0};
        TouchVec fwd=v_dot(touch.head.forward,touch.head.forward)>.5f?touch.head.forward:(TouchVec){0,0,1};
        TouchVec left=v_dot(touch.head.left,touch.head.left)>.5f?touch.head.left:(TouchVec){1,0,0};
        const TouchVec axes[3]={left,up,fwd};
        float ang[3];
        for (int k=0;k<3;k++) {
            TouchVec ax=axes[k];
            TouchVec pa=v_sub(a,v_scale(ax,v_dot(a,ax))), pb=v_sub(b,v_scale(ax,v_dot(b,ax)));
            float la=sqrtf(v_dot(pa,pa)), lb=sqrtf(v_dot(pb,pb));
            if (la<.03f || lb<.03f) { ang[k]=0.f; continue; }
            ang[k]=atan2f(v_dot(v_cross(pa,pb),ax),v_dot(pa,pb));
        }
        touch.head.pitch=ease(touch.head.pitch,limit(ang[0],-.6f,.6f),12.f,dt);
        touch.head.yaw=ease(touch.head.yaw,limit(ang[1],-.9f,.9f),12.f,dt);
        touch.head.roll=ease(touch.head.roll,limit(ang[2],-.5f,.5f),12.f,dt);
    }
    bool cheek=gesture==GESTURE_PINCH || gesture==GESTURE_POKE;
    touch.pressure=ease(touch.pressure,contact && cheek?1.f:0.f,contact?19.f:11.f,dt);
    touch.drag_x=ease(touch.drag_x,contact && gesture==GESTURE_PINCH?limit(dx*.38f,-.015f,.015f):0.f,19.f,dt);
    touch.drag_y=ease(touch.drag_y,contact && gesture==GESTURE_PINCH?limit(dy*.38f,-.011f,.011f):0.f,19.f,dt);
    if (tracked) project_targets(&view,head,targets);

    TouchVec hand={0},normal={0,.64f,.77f},hand_along={0},torso_delta={0};
    if (torso_available && torso_zone(touch.zone)) {
        const TouchSurface *patch=&torso[touch.zone==ZONE_TORSO_RIGHT];
        torso_delta=(TouchVec){patch->right.x*touch.torso_drag_x+patch->up.x*touch.torso_drag_y,
            patch->right.y*touch.torso_drag_x+patch->up.y*touch.torso_drag_y,
            patch->right.z*touch.torso_drag_x+patch->up.z*touch.torso_drag_y};
    }
    bool show_hand=(contact && gesture!=GESTURE_KISS) || nose_feedback;
    bool hand_ok=true;
    if (show_hand && body_contact && touch.zone==ZONE_NONE) {
        TouchVec wp,wn;
        hand_ok=native_touch_poke_world(&wp,&wn);
        if (hand_ok) {
            hand=v_sub(wp,v_scale(wn,native_touch_poke_depth()*native_touch_poke_soft()*touch.poke_pressure-.002f));
            normal=wn;
        }
    } else if (show_hand) {
        float sx=x,sy=y,depth=target->depth-.026f;
        if (touch.zone==ZONE_CROWN) {
            float across=touch.gripping?touch.offset_x+.16f*(x-touch.start_x):x-target->x;
            float along=touch.gripping?touch.offset_y+.19f*(y-touch.start_y):y-target->y;
            float side=limit(across/target->rx,-.94f,.94f);
            float front=limit(along/target->ry,-.94f,.94f);
            float rise=.126f-.019f*side*side-.018f*front*front;
            float normal_up=.84f-.22f*(side*side+front*front);
            float normal_front=.44f+.48f*front;
            float clearance=.018f-.003f*touch.grip;
            TouchVec crown=head_local(head,.044f+.052f*front+normal_front*clearance,
                side*(.074f+.55f*clearance),rise+normal_up*clearance);
            hand=native_touch_head_point(&touch.head,crown);
            hand=v_add(hand,v_scale(view.back,.016f));
            normal=native_touch_head_direction(&touch.head,head_axis(head,normal_front,side*.59f,normal_up));
            hand_along=native_touch_head_direction(&touch.head,head_axis(head,-1.f,touch.hand_right?-.37f:.37f,-.21f));
        } else if (gesture==GESTURE_TORSO_HOLD) {
            const TouchSurface *patch=&torso[touch.zone==ZONE_TORSO_RIGHT];
            float lateral=limit(touch.offset_x*vertical*aspect*.45f,-.018f,.018f)+touch.torso_drag_x;
            float height=limit(-touch.offset_y*vertical*.46f,-.020f,.020f)+touch.torso_drag_y;
            float lift=.004f-4.f*(lateral*lateral+height*height);
            hand=(TouchVec){patch->center.x+patch->right.x*lateral+patch->up.x*height+patch->normal.x*lift,
                patch->center.y+patch->right.y*lateral+patch->up.y*height+patch->normal.y*lift,
                patch->center.z+patch->right.z*lateral+patch->up.z*height+patch->normal.z*lift};
            normal=(TouchVec){patch->normal.x+patch->right.x*lateral*7.5f+patch->up.x*height*6.5f,
                patch->normal.y+patch->right.y*lateral*7.5f+patch->up.y*height*6.5f,
                patch->normal.z+patch->right.z*lateral*7.5f+patch->up.z*height*6.5f};
            normal.z+=.27f;
            hand_along=(TouchVec){touch.hand_right?-.82f:.81f,.47f,-.09f};
        } else {
            if (gesture==GESTURE_PINCH) {
                float cheek_x=touch.offset_x+touch.drag_x/(vertical*aspect);
                float cheek_y=touch.offset_y-touch.drag_y/vertical;
                sx=target->x+limit(cheek_x,-.9f*target->rx,.9f*target->rx);
                sy=target->y+limit(cheek_y,-.18f*target->ry,.9f*target->ry);
                depth=target->depth-.020f;
            } else if (touch.zone==ZONE_NOSE) {
                sx=target->x+touch.offset_x*.35f;
                sy=target->y+touch.offset_y*.35f;
                depth=target->depth-(gesture==GESTURE_NOSE_PINCH?.017f:.010f);
            }
            hand=unproject(&view,sx,sy,depth);
        }
    }
    TouchVec contact_local={touch.offset_x*vertical*aspect,-touch.offset_y*vertical,0.f};
    if (mode==MODE_PV) {
        TouchVec world=v_add(v_scale(view.right,contact_local.x),v_scale(view.up,contact_local.y));
        contact_local=(TouchVec){v_dot(world,char_left),v_dot(world,char_up),0.f};
    }
    if (touch.poke_has) {
        if (!touch.poke_s_valid) {
            touch.poke_sp=touch.poke_target.bind_point; touch.poke_sn=touch.poke_target.bind_normal;
            touch.poke_anchor=touch.poke_sp;
            touch.poke_s_valid=true;
        } else {
            float a=1.f-expf(-native_touch_track_smooth()*dt);
            touch.poke_sp=v_add(touch.poke_sp,v_scale(v_sub(touch.poke_target.bind_point,touch.poke_sp),a));
            touch.poke_sn=v_unit(v_add(touch.poke_sn,v_scale(v_sub(touch.poke_target.bind_normal,touch.poke_sn),a)));
        }
        /* static friction: the gripped skin follows the finger up to shear_max, then slips */
        TouchVec sh=v_sub(touch.poke_sp,touch.poke_anchor);
        sh=v_sub(sh,v_scale(touch.poke_sn,v_dot(sh,touch.poke_sn)));
        float l=sqrtf(v_dot(sh,sh)), smax=native_touch_shear_max()*limit(touch.poke_pressure*1.5f,0.f,1.f);
        if (l>smax) touch.poke_anchor=v_sub(touch.poke_sp,v_scale(sh,l>1e-6f?smax/l:0.f));
        if (!touch.poke_held) {        /* released: the skin springs back under the finger */
            float b=1.f-expf(-14.f*dt);
            touch.poke_anchor=v_add(touch.poke_anchor,v_scale(v_sub(touch.poke_sp,touch.poke_anchor),b));
        }
        /* push direction */
        if (touch.poke_vr>=0 && vr_ok && vrh.hand[touch.poke_vr].valid) {
            const float *ax=vrh.hand[touch.poke_vr].axis[1];
            touch.poke_push=v_unit((TouchVec){-ax[0],-ax[1],-ax[2]});
        } else touch.poke_push=(TouchVec){0,0,0};     /* mouse: the drawn finger's direction is used */
    } else touch.poke_s_valid=false;
    NativeTouchFrame frame={
        .actor=actor,.hand_contact=hand,.surface_normal=normal,.hand_along=hand_along,.camera_back=view.back,
        .torso_delta=torso_delta,
        .head=touch.head,.drag_x=touch.drag_x,.drag_y=touch.drag_y,.pressure=touch.pressure,
        .contact_x=limit(contact_local.x*.42f,-.012f,.012f),
        .contact_y=limit(contact_local.y*.42f,-.009f,.009f),
        .smile=fmaxf(touch.smile,touch.skirt.shyness*.48f),.purse=touch.purse,
        .squint=fmaxf(touch.squint,touch.skirt.shyness*.29f),.wink=touch.wink,
        .brow=touch.brow,.grip=touch.grip,.cheek=(int)touch.zone-ZONE_LEFT,
        .comfort=touch.comfort,.blush=touch.blush,
        .gesture=gesture,.hand=show_hand && hand_ok,.right_side=touch.hand_right,.contact=contact,
        .torso_right=touch.zone==ZONE_TORSO_RIGHT,.skirt_time=touch.skirt.time,.skirt_release=touch.skirt.release,
        .skirt_drag={touch.skirt.offset[0],touch.skirt.offset[1]},.shyness=touch.skirt.shyness,
        .chain_blend=touch.chain>=0?touch.chain_blend:0.f,
        .camera_right=view.right,
        .pick=touch.pick_issue && (touch.pick_point || view.lens>0.f),
        .pick_origin=touch.pick_point?touch.pick_tip:view.eye,
        .pick_dir=touch.pick_point?(TouchVec){0,0,1}:v_unit(v_sub(unproject(&view,touch.pick_ray_set?touch.pick_ray_x:touch.start_x,
            touch.pick_ray_set?touch.pick_ray_y:touch.start_y,1.f),view.eye)),
        .pick_ref=touch.pick_owner<0?touch.pick_ref:(TouchVec){0,0,0},
        .pick_radius=touch.pick_point?(touch.pick_owner>0 && touch.pick_owner!=PICK_MOUSE_GRAB?.07f:touch.pick_owner<0?.05f:.035f):0.f,
        .pick_object=touch.pick_owner<0?touch.pick_filter_object:NULL,
        .pick_mesh=touch.pick_owner<0?touch.pick_filter_mesh:-1,
        .poke_object=touch.poke_has?touch.poke_target.object:NULL,
        .poke_mesh=touch.poke_has?touch.poke_target.mesh:-1,
        .poke_point=touch.poke_sp,.poke_normal=touch.poke_sn,
        .poke_anchor=touch.poke_anchor,
        .body_grab=touch.body_blend>.003f,.body_point=touch.body_point,.body_target=touch.body_target,.body_blend=touch.body_blend,.body_poke=body_contact && touch.zone==ZONE_NONE,.poke_has_anchor=touch.poke_has && touch.poke_s_valid,.poke_push=touch.poke_push,
        .poke_pressure=touch.poke_has?touch.poke_pressure:0.f,
        .arm_side=touch.arm_side,.arm_target=touch.arm_target,.arm_blend=touch.arm_side>=0?touch.arm_blend:0.f,
        .arm_mode=touch.arm_mode,.arm_point=touch.arm_point,
        .all_items=mode==MODE_PV
    };
    if (touch.chain>=0) {
        frame.chain_count=touch.link_count;
        for (int i=0;i<touch.link_count;i++) {
            frame.chains[i].chain=touch.links[i].chain;
            frame.chains[i].grab=touch.links[i].grab;
            frame.chains[i].offset=v_scale(touch.chain_offset,touch.links[i].weight);
        }
    }
    touch.pick_issue=false;
    touch.pick_ray_set=false;
    touch.pick_point=false;
    if (!freecam_hands_searched) log_vr_hands(NULL);
    if (vr_ok) {
        FcvHands vh=vrh;
        for (int i=0;i<2;i++) {
            if (!vh.hand[i].valid) continue;
            frame.vr_hand[i]=true;
            frame.vr_pos[i]=(TouchVec){vh.hand[i].pos[0],vh.hand[i].pos[1],vh.hand[i].pos[2]};
            {   /* keep the fingertip out of the skin: pull the hand back by what the dent can't take */
                TouchVec off={0,0,0}, wp,wn,tip;
                if (touch.poke_vr==i && touch.poke_has && native_touch_poke_world(&wp,&wn) && native_touch_vr_tip(i,&tip)) {
                    tip=v_sub(tip,touch.vr_off[i]);
                    wn=v_unit(wn);
                    float pen=v_dot(v_sub(wp,tip),wn);
                    float dent=native_touch_poke_depth()*native_touch_poke_soft()*touch.poke_pressure;
                    if (pen>dent) off=v_scale(wn,pen-dent);
                }
                touch.vr_off[i]=v_add(touch.vr_off[i],v_scale(v_sub(off,touch.vr_off[i]),.5f));
                frame.vr_pos[i]=v_add(frame.vr_pos[i],touch.vr_off[i]);
            }
            for (int a=0;a<3;a++) frame.vr_axis[i][a]=(TouchVec){vh.hand[i].axis[a][0],vh.hand[i].axis[a][1],vh.hand[i].axis[a][2]};
            frame.vr_squeeze[i]=vh.hand[i].squeeze;
            frame.vr_att_object[i]=touch.att_obj[i]; frame.vr_att_bone[i]=touch.att_bone[i];
            frame.vr_att_point[i]=touch.att_point[i]; frame.vr_att_normal[i]=touch.att_normal[i]; frame.vr_att_id[i]=touch.att_id[i];
            frame.vr_trigger[i]=vh.hand[i].trigger;
        }
    }
    bool hand_visible=frame.hand && native_touch_hand_drawn();
    native_touch_swapchain(swap_chain);
    native_touch_frame(&frame);
    touch.badge=fmaxf(0.f,touch.badge-dt);
    TouchOverlay overlay={.x=x,.y=y,.score_opacity=limit(touch.badge/.43f,0.f,1.f),
        .gesture=(skirt_hover || touch.skirt.dragging)?GESTURE_SKIRT:gesture_for(hover,false),
        .marker=foreground && (inside || down) && !hand_visible && !(contact && gesture==GESTURE_KISS),
        .help=show_help,.torso_help=torso_available,.skirt_help=skirt_available,
        .pv=mode==MODE_PV,.pose_label=mode==MODE_PREVIEW?native_pose_label():NULL,
        .affinity=affinity,.affinity_lost=touch.affinity_lost};
    TouchVec detail;
    native_detail_focus(swap_chain,show_detail && skirt_available &&
        native_touch_skirt_detail(actor,&detail)?&detail:NULL);
    overlay.detail=native_detail_view(&overlay.detail_aspect);
    for (int i=0;i<TOUCH_HEART_COUNT;i++) {
        TouchHeart *h=&touch.hearts[i];
        if (h->active) {
            h->age+=dt;
            h->active=h->age<1.1f;
        }
        overlay.hearts[i]=*h;
    }
    bool rendered=foreground && native_marker_draw(swap_chain,&overlay);
    bool visible=foreground && (inside || down) &&
        ((overlay.marker && rendered) || hand_visible || (contact && gesture==GESTURE_KISS));
    InterlockedExchange(&cursor_active,visible);
    if (visible) SetCursor(NULL);
}


#include <stdarg.h>
#include <stdio.h>
void mis_diag(const char *fmt, ...) {
    static wchar_t path[MAX_PATH];
    if (!path[0]) { if (!mod_file(path,L"MikuStage.log")) { path[0]=0; return; } }
    FILE *f=_wfopen(path,L"ab");
    if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(f,"%02d:%02d:%02d.%03d ",t.wHour,t.wMinute,t.wSecond,t.wMilliseconds);
    va_list ap; va_start(ap,fmt); vfprintf(f,fmt,ap); va_end(ap);
    fputc('\n',f); fclose(f);
}

static BOOL CALLBACK find_game_window(HWND window, LPARAM result) {
    DWORD pid;
    wchar_t name[32];
    GetWindowThreadProcessId(window, &pid);
    if (pid == GetCurrentProcessId() && GetClassNameW(window, name, LENGTH(name))
        && lstrcmpW(name, L"DIVAMIXP") == 0) {
        *(HWND *)result = window;
        return FALSE;
    }
    return TRUE;
}

static bool is_pose_key(WPARAM key) {
    return key==VK_NEXT || key==VK_PRIOR ||
        (key==KEY_NEXT_POSE && !GetModuleHandleW(L"FreeCamVR.dll"));
}

static LONG pose_key(WPARAM key) {
    if (GetKeyState(VK_CONTROL)<0) return KEY_SAVE_POSE;
    if (key==VK_PRIOR || (key==KEY_NEXT_POSE && GetKeyState(VK_SHIFT)<0)) return KEY_PREVIOUS_POSE;
    return KEY_NEXT_POSE;
}

__declspec(dllexport) int MikuInteractionIsActive(void) {
    return read_flag(&touch_enabled)!=0;
}

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM key, LPARAM flags) {
    if (message==WM_KEYDOWN || (message==WM_SYSKEYDOWN && key==VK_F10)) {
        bool active = read_flag(&touch_enabled) != 0;
        bool available = read_flag(&preview_available) != 0;
        if (key>=VK_F1 && key<=VK_F12) mis_diag("WM_KEYDOWN F%d active=%d preview_available=%d",(int)(key-VK_F1+1),active,available);
        bool pv=mode==MODE_PV;
        if ((available && (key == VK_F7 || key == VK_F6)) ||
            (active && (key == VK_ESCAPE || key == VK_F5 ||
                        (!pv && (key == 'T' || is_pose_key(key) || key == VK_F9 || key == VK_F10))))) {
            if (!(flags & (1L << 30))) {
                LONG action=(LONG)key;
                if (!pv && is_pose_key(key)) action=pose_key(key);
                else if (key==VK_F7 && GetKeyState(VK_SHIFT)<0) action=KEY_RIG_SETTINGS;
                InterlockedExchange(&next_key,action);
            }
            return 0;
        }
    }
    if (read_flag(&touch_enabled)) {
        if (mode==MODE_PREVIEW && (message==WM_KEYUP || message==WM_SYSKEYUP) &&
            (key==VK_F10 || is_pose_key(key))) return 0;
        switch (message) {
        case WM_MOUSEMOVE:
            InterlockedExchange(&mouse_coords, (LONG)flags);
            {
                TRACKMOUSEEVENT event = {sizeof(event), TME_LEAVE, window, 0};
                TrackMouseEvent(&event);
            }
            return 0;
        case WM_MOUSELEAVE:
            if (!read_flag(&mouse_down)) InterlockedExchange(&mouse_coords, -1);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            if (GetForegroundWindow() != window) break;
            InterlockedExchange(&mouse_coords, (LONG)flags);
            if (!InterlockedExchange(&mouse_down, 1)) {
                InterlockedExchange(&mouse_press_coords,(LONG)flags);
                InterlockedExchange64(&mouse_press_tick,(LONG64)GetTickCount64());
                InterlockedIncrement(&mouse_press);
            }
            SetCapture(window);
            return 0;
        case WM_LBUTTONUP:
            InterlockedExchange(&mouse_coords, (LONG)flags);
            InterlockedExchange(&mouse_release,read_flag(&mouse_press));
            InterlockedExchange(&mouse_down, 0);
            if (GetCapture() == window) ReleaseCapture();
            return 0;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
            InterlockedExchange(&mouse_toggle, 1);
            return 0;
        case WM_RBUTTONUP:
            return 0;
        case WM_MOUSEWHEEL:
            return 0;
        case WM_KILLFOCUS:
        case WM_CANCELMODE:
        case WM_CAPTURECHANGED:
            InterlockedExchange(&mouse_down, 0);
            if (message != WM_CAPTURECHANGED && GetCapture() == window) ReleaseCapture();
            break;
        case WM_SETCURSOR:
            if (LOWORD(flags) == HTCLIENT && read_flag(&cursor_active)) {
                SetCursor(NULL);
                return TRUE;
            }
            break;
        }
    }
    return CallWindowProcW(original_proc, window, message, key, flags);
}

__declspec(dllexport) void Init(void) {
    uint8_t *image = (uint8_t *)GetModuleHandleW(NULL);
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)image;
    const IMAGE_NT_HEADERS64 *pe = (const IMAGE_NT_HEADERS64 *)(image + dos->e_lfanew);
    static const uint8_t state_prologue[] = {0x48, 0x83, 0xec, 0x28, 0xe8, 0x57, 0xfc, 0xff, 0xff};
    mis_diag("Init: ts=%lu size=0x%lx", (unsigned long)pe->FileHeader.TimeDateStamp, (unsigned long)pe->OptionalHeader.SizeOfImage);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || pe->Signature != IMAGE_NT_SIGNATURE
        || pe->FileHeader.TimeDateStamp != 1666920875 || pe->OptionalHeader.SizeOfImage != 0x23e73000
        || memcmp(image + SET_GAME_STATE, state_prologue, sizeof(state_prologue))) {
        mis_diag("Init FAILED at exe/SET_GAME_STATE check; bytes at SET_GAME_STATE: %02x %02x %02x %02x %02x",image[SET_GAME_STATE],image[SET_GAME_STATE+1],image[SET_GAME_STATE+2],image[SET_GAME_STATE+3],image[SET_GAME_STATE+4]);
        return;
    }
    wchar_t rig_path[MAX_PATH];
    mod_file(rig_path,L"interaction-rigs.ini");
    if (!native_touch_init(image,rig_path)) { mis_diag("Init FAILED in native_touch_init"); return; }
    native_detail_init(image);
    wchar_t pose_path[MAX_PATH], arcade_index[MAX_PATH];
    mod_file(pose_path,L"interaction-poses.ini");
    mod_file(arcade_index,L"selector-poses\\index.ini");
    native_pose_init(image,pose_path,arcade_index);
    game = image;
    mod_file(affinity_path,L"affinity.ini");
    mis_diag("Init OK (touch hooks installed)");
#ifdef STAGE_PROBE
    trace_file = fopen("dressing-probe.log", "w");
    AddVectoredExceptionHandler(1,log_exception);
    TRACE("Initialized\n");
#endif
}

static void reset_touch_input(void) {
    memset(&touch, 0, sizeof(touch));
    touch.chain=-1;
    touch.arm_side=-1;
    touch.chain_vr=touch.arm_vr=touch.poke_vr=touch.head_vr=-1;
    touch.body_vr=-1;
    touch.press = read_flag(&mouse_press);
    InterlockedExchange(&mouse_down, 0);
    InterlockedExchange(&mouse_toggle, 0);
}

static void start_touch(const float *head, TouchMode new_mode) {
    mode=new_mode;
    if (affinity_path[0]) {
        unsigned saved=GetPrivateProfileIntW(L"Interaction",L"Affinity",0,affinity_path);
        affinity=saved>MAX_AFFINITY?MAX_AFFINITY:saved;
        if (saved>MAX_AFFINITY) save_affinity();
    }
    if (mode==MODE_PREVIEW) {
        previous_camera_mode = FIELD(int, game, OVERRIDE_CAMERA_ENABLED);
        previous_camera = FIELD(Camera, game, OVERRIDE_CAMERA);
        void *actor=(uint8_t *)head-ROB_HEAD;
        native_pose_start(actor);
        bool skirt_camera=native_touch_has_stock_skirt(actor);
        float x=head[3], y=head[7]-(skirt_camera?.32f:.22f), z=head[11];
        FIELD(Camera, game, OVERRIDE_CAMERA) = (Camera){{x, y+.12f, z+(skirt_camera?1.77f:1.50f)}, {x,y,z}};
        FIELD(int, game, OVERRIDE_CAMERA_ENABLED) = 1;
        previous_sprites = FIELD(uint8_t, game, FINAL_SPRITES_ENABLED);
        FIELD(uint8_t, game, FINAL_SPRITES_ENABLED) = 0;
        native_music_set_muted(game,true);
    }
    mis_diag("start_touch: %s, slot %d",mode==MODE_PV?"PV":"preview",pv_slot);
    reset_touch_input();
    POINT cursor;
    if (GetCursorPos(&cursor) && ScreenToClient(game_window, &cursor))
        InterlockedExchange(&mouse_coords, (LONG)MAKELPARAM(cursor.x, cursor.y));
    active = true;
    InterlockedExchange(&touch_enabled, 1);
    TRACE("Interaction started; muted music streams.\n");
}

static void stop_touch(const void *actor) {
    InterlockedExchange(&touch_enabled, 0);
    InterlockedExchange(&cursor_active, 0);
    InterlockedExchange(&mouse_down, 0);
    if (GetCapture() == game_window) ReleaseCapture();
    if (GetForegroundWindow() == game_window) SetCursor(LoadCursorA(NULL, IDC_ARROW));
    native_touch_frame(NULL);
    native_detail_focus(NULL,NULL);
    if (mode==MODE_PREVIEW) {
        native_pose_stop(actor);
        FIELD(int, game, OVERRIDE_CAMERA_ENABLED) = previous_camera_mode;
        FIELD(Camera, game, OVERRIDE_CAMERA) = previous_camera;
        FIELD(uint8_t, game, FINAL_SPRITES_ENABLED) = previous_sprites;
        native_music_set_muted(game,false);
    }
    mis_diag("stop_touch (%s)",mode==MODE_PV?"PV":"preview");
    active = false;
    TRACE("Interaction stopped; restored music streams.\n");
}

__declspec(dllexport) void D3DInit(void *swap_chain, void *device, void *context) {
    (void)swap_chain;
    native_touch_device(device,context);
}

__declspec(dllexport) void OnFrame(void *swap_chain) {
    if (!game) return;
    if (!game_window) {
        EnumWindows(find_game_window, (LPARAM)&game_window);
        if (!game_window) return;
        original_proc = (WNDPROC)SetWindowLongPtrW(game_window, GWLP_WNDPROC, (LONG_PTR)window_proc);
        mis_diag("OnFrame: window found %p, subclass %s", (void*)game_window, original_proc?"ok":"FAILED");
        if (!original_proc) {
            game = NULL;
            return;
        }
    }
    native_touch_guard();
    const int *state = (const int *)(game + GAME_STATE);
    bool in_preview = state[0] == CUSTOMIZATION && state[7] == CUSTOMIZATION_PREVIEW;
    bool in_dressing = state[0] == CUSTOMIZATION;
    const float *preview = in_preview ? preview_head() : NULL;
    int candidate = !in_dressing ? pv_candidate() : -1;
    if (active && mode==MODE_PV && candidate!=pv_slot) {
        if (candidate>=0) mis_diag("pv: target slot %d -> %d",pv_slot,candidate);
        bool poke_mode=touch.poke;
        native_touch_frame(NULL);
        reset_touch_input();
        touch.poke=poke_mode;
        pv_slot=candidate;
    }
    if (!active) pv_slot=candidate;
    const float *head = preview ? preview : candidate>=0 ? slot_head(candidate) : NULL;
    const void *actor=head?(const uint8_t *)head-ROB_HEAD:NULL;
    InterlockedExchange(&preview_available, head != NULL);
    {
        static int last_a=-1,last_b=-1,last_h=-1;
        if (state[0]!=last_a || state[7]!=last_b || (head!=NULL)!=last_h) {
            last_a=state[0]; last_b=state[7]; last_h=(head!=NULL);
            mis_diag("state[0]=%d state[7]=%d in_preview=%d head=%s",state[0],state[7],in_preview,head?"yes":"NULL");
        }
    }
    { static ULONGLONG t; ULONGLONG now=GetTickCount64(); if (in_preview && now-t>3000) { t=now; native_touch_diag(); } }
    LONG key = InterlockedExchange(&next_key, 0);
    if (key) mis_diag("key action received: %ld",(long)key);
    if (key==VK_F5 && active) show_help=!show_help;
    if (preview && (key==VK_F7 || key==KEY_RIG_SETTINGS)) {
        if (!native_touch_open_settings(actor,key==KEY_RIG_SETTINGS)) MessageBeep(MB_ICONEXCLAMATION);
    }
    bool still=mode==MODE_PREVIEW ? in_preview : (!in_dressing && pv_slot>=0);
    if (active && (!still || key == VK_F6 || key == VK_ESCAPE)) {
        stop_touch(actor);
        return;
    }
    if (!active && key == VK_F6 && head) {
        start_touch(head, preview ? MODE_PREVIEW : MODE_PV);
        return; // The next frame uses the native close-up camera.
    }
    if (active) {
        if (mode==MODE_PREVIEW) {
            if (key==KEY_SAVE_POSE && !read_flag(&mouse_down) && !native_pose_save(actor)) MessageBeep(MB_ICONEXCLAMATION);
            if ((key==KEY_NEXT_POSE || key==KEY_PREVIOUS_POSE) && !read_flag(&mouse_down) &&
                native_pose_step(actor,key==KEY_NEXT_POSE?1:-1)) {
                touch.head=(TouchHeadMotion){0};
                touch.torso_velocity=(TouchVec){0};
                touch.zone=ZONE_NONE;
            }
            if (key==VK_F9) show_help=!show_help;
            if (key==VK_F10) show_detail=!show_detail;
            FIELD(uint8_t, game, FINAL_SPRITES_ENABLED) = 0;
            native_music_set_muted(game,true);
        }
        update_touch(swap_chain, mode==MODE_PREVIEW && key == 'T');
        log_vr_hands(current_head());
    }
}
