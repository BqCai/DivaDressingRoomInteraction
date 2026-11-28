#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include "NativeMarker.h"
#include "NativeDetail.h"
#include "NativeMusic.h"
#include "NativeTouch.h"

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
    OVERRIDE_CAMERA_ENABLED = 0x0cc2b7c0,
    OVERRIDE_CAMERA = 0x0cc2b7c8,
    FINAL_SPRITES_ENABLED = 0x017582de,
    SET_NPR_STYLE = 0x004d8c70,
    NPR_STYLE = 0x017594e4,
    NPR_CHARACTER_OVERRIDE = 0x014abe00,
    ROB_ACTORS = 0x0175d750,
    ROB_STRIDE = 0x8118,
    ROB_HEAD = 0x2420
};

typedef struct { float x, y, z; } Position;
typedef struct { Position eye, target; } Camera;
typedef void (*SetInt)(int);

static uint8_t *game;
static HWND game_window;
static WNDPROC original_proc;
static volatile LONG next_key, preview_available, touch_enabled, cursor_active;
static volatile LONG mouse_coords = -1, mouse_press, mouse_press_coords, mouse_release=-1, mouse_down, mouse_toggle;
static Camera previous_camera;
static int previous_camera_mode, previous_npr_override, previous_style;
static uint8_t previous_sprites;
static bool active, show_help=true, show_detail, f8_was_down, f10_was_down;
static ULONGLONG last_f8_action, last_f10_action;
enum { BLUSH_AFFINITY = 12, MAX_AFFINITY = 100, KEY_RIG_SETTINGS = 0x100 + VK_F7 };
static wchar_t affinity_path[MAX_PATH];

#define FN(type, offset) ((type)(game + (offset)))
#define FIELD(type, object, offset) (*(type *)((uint8_t *)(object) + (offset)))
#define LENGTH(array) ((int)(sizeof(array) / sizeof((array)[0])))

typedef enum {
    ZONE_NONE, ZONE_LEFT, ZONE_RIGHT, ZONE_CROWN, ZONE_LIPS,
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
    bool poke, hand_right, gripping;
    ContactZone zone;
    LONG press;
    ULONGLONG frame_time;
    float start_x, start_y, offset_x, offset_y, last_x, last_y;
    float drag_x, drag_y, torso_drag_x, torso_drag_y, pressure, idle_hold, hold_time, stroke_time, next_reward;
    float smile, purse, squint, wink, brow, grip, badge, comfort, blush, blush_linger, blush_peak;
    SkirtControl skirt;
    TouchHeadMotion head;
    TouchVec torso_velocity;
    TouchHeart hearts[TOUCH_HEART_COUNT];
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

static void use_future_tone(void) {
    FIELD(int, game, NPR_CHARACTER_OVERRIDE) = 0;
    if (FIELD(int, game, NPR_STYLE) != 0) FN(SetInt, SET_NPR_STYLE)(0);
}

static float limit(float value, float low, float high) {
    return fminf(high, fmaxf(low, value));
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
    const Camera *camera;
    float sine, cosine, lens, aspect;
} TouchCamera;

typedef struct {
    TouchVec world;
    float x, y, depth, rx, ry;
} TouchTarget;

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
    float dx=point.x-camera->camera->eye.x, dy=point.y-camera->camera->eye.y, dz=point.z-camera->camera->eye.z;
    float depth=-(camera->sine*dy+camera->cosine*dz);
    if (!(depth>.4f && depth<20.f)) return false;
    float scale=camera->lens/depth;
    target->world=point;
    target->x=.5f+dx*scale/camera->aspect;
    target->y=.5f-(camera->cosine*dy-camera->sine*dz)*scale;
    target->depth=depth;
    return true;
}

static TouchVec unproject(const TouchCamera *view, float x, float y, float depth) {
    float vertical=depth/view->lens;
    float up=(.5f-y)*vertical;
    return (TouchVec){view->camera->eye.x+(x-.5f)*vertical*view->aspect,
                      view->camera->eye.y+up*view->cosine-depth*view->sine,
                      view->camera->eye.z-up*view->sine-depth*view->cosine};
}

static bool project_targets(const TouchCamera *view, const float *head, TouchTarget targets[ZONE_COUNT]) {
    if (!head || view->lens<=0.f) return false;
    static const struct {float front, side, up, width, height;} position[ZONE_COUNT] = {
        {0}, {.074f,-.039f,-.064f,.032f,.033f}, {.074f,.039f,-.064f,.032f,.033f},
        {.030f,0.f,.121f,.082f,.048f}, {.092f,0.f,-.092f,.025f,.015f}
    };
    for (int i=ZONE_LEFT;i<=ZONE_LIPS;i++) {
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
        if (patch->normal.y*view->sine+patch->normal.z*view->cosine<min_facing) continue;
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
                goal[state->side==HEM_POSITIVE]=(TouchVec){
                    limit(dx*scale,-.066f,.066f),height*view->cosine,-height*view->sine};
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
    if (facing.y*view->sine+facing.z*view->cosine<.31f) return ZONE_NONE;
    if (target_distance(&targets[ZONE_LIPS],x,y) < 1.f) return ZONE_LIPS;
    float left=target_distance(&targets[ZONE_LEFT],x,y), right=target_distance(&targets[ZONE_RIGHT],x,y);
    return left<right ? (left<1.f ? ZONE_LEFT : ZONE_NONE) : (right<1.f ? ZONE_RIGHT : ZONE_NONE);
}

static TouchGesture gesture_for(ContactZone zone) {
    if (zone==ZONE_CROWN) return touch.gripping ? GESTURE_GRIP : GESTURE_PET;
    if (zone==ZONE_LIPS) return GESTURE_KISS;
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
    TRACE("Affection %u (gesture %d)\n",affinity,gesture);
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
                            const TouchTarget *target, bool gentle_motion, float dt) {
    bool pet=gesture==GESTURE_PET && contact, grip=gesture==GESTURE_GRIP && contact;
    bool pinch=gesture==GESTURE_PINCH && contact, poke=gesture==GESTURE_POKE && contact;
    bool kiss=gesture==GESTURE_KISS && contact, torso_hold=gesture==GESTURE_TORSO_HOLD && contact;
    if (contact) touch.hold_time+=dt;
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
    touch.smile=ease(touch.smile,pinch?.37f:poke?.32f:torso_hold?.26f:0.f,11.f,dt);
    touch.purse=ease(touch.purse,kiss?pulse:0.f,kiss?10.f:12.f,dt);
    touch.squint=ease(touch.squint,kiss?.98f:pinch?.13f:0.f,12.f,dt);
    float wink_side=touch.zone==ZONE_LEFT?-1.f:1.f;
    touch.wink=ease(touch.wink,pinch?wink_side*.64f:poke?wink_side*.74f:0.f,16.f,dt);
    touch.brow=ease(touch.brow,pinch?.58f:poke?.66f:0.f,13.f,dt);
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
    float shift_x=scalp?sideways*.015f:pinch?limit(dx*.10f,-.007f,.007f):0.f;
    float shift_y=scalp?-.004f:0.f;
    float shift_z=kiss?.019f*pulse:depth*.038f;
    touch.head.shift.x=ease(touch.head.shift.x,shift_x,9.f,dt);
    touch.head.shift.y=ease(touch.head.shift.y,shift_y,9.f,dt);
    touch.head.shift.z=ease(touch.head.shift.z,shift_z,8.f,dt);
    float yaw=sideways*(grip?.51f:.36f);
    float roll=-sideways*(grip?.15f:.10f);
    float pitch=scalp?.060f+depth*(grip?.29f:.225f):kiss?-.102f*pulse:0.f;
    touch.head.roll=ease(touch.head.roll,roll,9.f,dt);
    touch.head.yaw=ease(touch.head.yaw,yaw,10.f,dt);
    touch.head.pitch=ease(touch.head.pitch,pitch,9.f,dt);
}

static void update_touch(void *swap_chain, bool toggle) {
    RECT bounds;
    if (!GetClientRect(game_window,&bounds) || bounds.right<1 || bounds.bottom<1) return;
    LONG coords=read_flag(&mouse_coords), pressed=read_flag(&mouse_press);
    bool foreground=GetForegroundWindow()==game_window;
    bool down=foreground && read_flag(&mouse_down);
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

    const float *head=preview_head();
    Camera *cam=(Camera *)(game+OVERRIDE_CAMERA);
    const void *actor=head?(const uint8_t *)head-ROB_HEAD:NULL;
    float angle=atan2f(cam->eye.y-cam->target.y,cam->eye.z-cam->target.z);
    float fov=FIELD(float,game,CAMERA_FOV);
    TouchCamera view={cam,sinf(angle),cosf(angle),fov>10.f && fov<100.f?.5f/tanf(fov*.00872664626f):0.f,aspect};
    if (head) {
        touch.head.pivot=head_local(head,-.026f,0.f,-.158f);
        touch.head.torso_pivot=native_touch_torso_pivot(actor,head_local(head,-.05f,0.f,-.30f));
    }
    TouchTarget targets[ZONE_COUNT]={0};
    bool tracked=project_targets(&view,head,targets);
    TouchSurface torso[2];
    float min_facing;
    bool torso_available=tracked && native_touch_torso_surfaces(actor,torso,&min_facing) &&
        project_torso(&view,torso,min_facing,targets);
    TouchVec hem[SKIRT_HEM_POINTS], raised[SKIRT_HEM_POINTS];
    bool skirt_available=tracked && native_touch_skirt_hem(actor,hem,raised);
    if (!skirt_available) touch.skirt=(SkirtControl){0};
    bool skirt_hover=inside && skirt_available &&
        (skirt_hit(&view,raised,x,y)!=HEM_MISS || skirt_hit(&view,hem,x,y)!=HEM_MISS);
    if (torso_zone(touch.zone) && !torso_available) touch.zone=ZONE_NONE;
    ContactZone hover=inside && tracked && !skirt_hover ?
        locate_touch(&view,head,targets,torso_available,x,y) : ZONE_NONE;
    if (pressed!=touch.press) {
        touch.press=pressed;
        LONG click=read_flag(&mouse_press_coords);
        float click_x=GET_X_LPARAM(click)/width, click_y=GET_Y_LPARAM(click)/height;
        bool skirt_click=foreground && skirt_available &&
            press_skirt(&view,hem,raised,click_x,click_y);
        touch.zone=down && !skirt_click?hover:ZONE_NONE;
        touch.start_x=x; touch.start_y=y;
        touch.hold_time=0.f; touch.idle_hold=0.f; touch.stroke_time=0.f; touch.next_reward=.57f;
        touch.gripping=false;
        touch.hand_right=torso_zone(touch.zone)?touch.zone==ZONE_TORSO_RIGHT:x>=.5f;
        if (touch.zone!=ZONE_NONE) {
            touch.offset_x=x-targets[touch.zone].x;
            touch.offset_y=y-targets[touch.zone].y;
        }
        TRACE("Contact %d (%.3f, %.3f)\n",touch.zone,x,y);
    }
    if (skirt_available)
        update_skirt(&view,down,foreground && read_flag(&mouse_release)==touch.press,x,y,dt);
    TouchTarget *target=&targets[touch.zone];
    bool contact=down && tracked && touch.zone!=ZONE_NONE && target->rx>0.f;
    float vertical=tracked?(contact?target->depth:targets[ZONE_RIGHT].depth)/view.lens:1.f;
    float dx=contact?(x-touch.start_x)*vertical*aspect:0.f;
    float dy=contact?(touch.start_y-y)*vertical:0.f;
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
    if (!down) touch.gripping=false;
    TouchGesture gesture=gesture_for(touch.zone);
    update_skirt_reaction(&targets[ZONE_RIGHT],dt);
    update_reaction(gesture,contact,dx,dy,speed,target,native_touch_uses_gentle_motion(actor),dt);
    bool cheek=gesture==GESTURE_PINCH || gesture==GESTURE_POKE;
    touch.pressure=ease(touch.pressure,contact && cheek?1.f:0.f,contact?19.f:11.f,dt);
    touch.drag_x=ease(touch.drag_x,contact && gesture==GESTURE_PINCH?limit(dx*.41f,-.023f,.023f):0.f,19.f,dt);
    touch.drag_y=ease(touch.drag_y,contact && gesture==GESTURE_PINCH?limit(dy*.41f,-.018f,.018f):0.f,19.f,dt);
    if (tracked) project_targets(&view,head,targets);

    TouchVec hand={0},normal={0,.64f,.77f},hand_along={0},torso_delta={0};
    if (torso_available && torso_zone(touch.zone)) {
        const TouchSurface *patch=&torso[touch.zone==ZONE_TORSO_RIGHT];
        torso_delta=(TouchVec){patch->right.x*touch.torso_drag_x+patch->up.x*touch.torso_drag_y,
            patch->right.y*touch.torso_drag_x+patch->up.y*touch.torso_drag_y,
            patch->right.z*touch.torso_drag_x+patch->up.z*touch.torso_drag_y};
    }
    if (contact && gesture!=GESTURE_KISS) {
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
            hand.z+=.016f*view.cosine;
            hand.y+=.016f*view.sine;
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
                sx=target->x+touch.offset_x+touch.drag_x/(vertical*aspect);
                sy=target->y+touch.offset_y-touch.drag_y/vertical;
                depth=target->depth-.017f;
            }
            hand=unproject(&view,sx,sy,depth);
        }
    }
    NativeTouchFrame frame={
        .actor=actor,.hand_contact=hand,.surface_normal=normal,.hand_along=hand_along,.camera_back={0.f,view.sine,view.cosine},
        .torso_delta=torso_delta,
        .head=touch.head,.drag_x=touch.drag_x,.drag_y=touch.drag_y,.pressure=touch.pressure,
        .contact_x=limit(touch.offset_x*vertical*aspect*.42f,-.012f,.012f),
        .contact_y=limit(-touch.offset_y*vertical*.42f,-.009f,.009f),
        .smile=fmaxf(touch.smile,touch.skirt.shyness*.48f),.purse=touch.purse,
        .squint=fmaxf(touch.squint,touch.skirt.shyness*.29f),.wink=touch.wink,
        .brow=touch.brow,.grip=touch.grip,.cheek=(int)touch.zone-ZONE_LEFT,
        .comfort=touch.comfort,.blush=touch.blush,
        .gesture=gesture,.hand=contact && gesture!=GESTURE_KISS,.right_side=touch.hand_right,.contact=contact,
        .torso_right=touch.zone==ZONE_TORSO_RIGHT,.skirt_time=touch.skirt.time,.skirt_release=touch.skirt.release,
        .skirt_drag={touch.skirt.offset[0],touch.skirt.offset[1]},.shyness=touch.skirt.shyness
    };
    bool hand_visible=frame.hand && native_touch_hand_drawn();
    native_touch_frame(&frame);
    touch.badge=fmaxf(0.f,touch.badge-dt);
    TouchOverlay overlay={.x=x,.y=y,.score_opacity=limit(touch.badge/.43f,0.f,1.f),
        .gesture=(skirt_hover || touch.skirt.dragging)?GESTURE_SKIRT:gesture_for(hover),
        .marker=foreground && (inside || down) && !hand_visible && !(contact && gesture==GESTURE_KISS),
        .help=show_help,.torso_help=torso_available,.skirt_help=skirt_available,
        .affinity=affinity};
    TouchVec detail;
    native_detail_focus(show_detail && skirt_available && native_touch_skirt_detail(actor,&detail)?&detail:NULL);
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

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM key, LPARAM flags) {
    if (message==WM_KEYDOWN || (message==WM_SYSKEYDOWN && key==VK_F10)) {
        bool active = read_flag(&touch_enabled) != 0;
        bool available = read_flag(&preview_available) != 0;
        if ((available && (key == VK_F7 || key == VK_F8)) ||
            (active && (key == 'T' || key == VK_ESCAPE || key == VK_F9 || key == VK_F10))) {
            if (!(flags & (1L << 30))) {
                LONG action=key==VK_F7 && GetKeyState(VK_SHIFT)<0?KEY_RIG_SETTINGS:(LONG)key;
                InterlockedExchange(&next_key,action);
            }
            return 0;
        }
    }
    if (read_flag(&touch_enabled)) {
        if (key==VK_F10 && (message==WM_KEYUP || message==WM_SYSKEYUP)) return 0;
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
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || pe->Signature != IMAGE_NT_SIGNATURE
        || pe->FileHeader.TimeDateStamp != 1666920875 || pe->OptionalHeader.SizeOfImage != 0x23e73000
        || memcmp(image + SET_GAME_STATE, state_prologue, sizeof(state_prologue))) return;
    wchar_t rig_path[MAX_PATH];
    mod_file(rig_path,L"interaction-rigs.ini");
    if (!native_touch_init(image,rig_path)) return;
    native_detail_init(image);
    game = image;
    mod_file(affinity_path,L"affinity.ini");
#ifdef STAGE_PROBE
    trace_file = fopen("dressing-probe.log", "w");
    AddVectoredExceptionHandler(1,log_exception);
    TRACE("Initialized\n");
#endif
}

static void start_touch(const float *head) {
    if (affinity_path[0]) {
        unsigned saved=GetPrivateProfileIntW(L"Interaction",L"Affinity",0,affinity_path);
        affinity=saved>MAX_AFFINITY?MAX_AFFINITY:saved;
        if (saved>MAX_AFFINITY) save_affinity();
    }
    previous_camera_mode = FIELD(int, game, OVERRIDE_CAMERA_ENABLED);
    previous_camera = FIELD(Camera, game, OVERRIDE_CAMERA);
    bool skirt_camera=native_touch_has_stock_skirt((const uint8_t *)head-ROB_HEAD);
    float x=head[3], y=head[7]-(skirt_camera?.32f:.22f), z=head[11];
    FIELD(Camera, game, OVERRIDE_CAMERA) = (Camera){{x, y+.12f, z+(skirt_camera?1.77f:1.50f)}, {x,y,z}};
    FIELD(int, game, OVERRIDE_CAMERA_ENABLED) = 1;
    previous_sprites = FIELD(uint8_t, game, FINAL_SPRITES_ENABLED);
    FIELD(uint8_t, game, FINAL_SPRITES_ENABLED) = 0;
    previous_npr_override = FIELD(int, game, NPR_CHARACTER_OVERRIDE);
    previous_style = FIELD(int, game, NPR_STYLE);
    use_future_tone();
    native_music_set_muted(game,true);
    memset(&touch, 0, sizeof(touch));
    touch.press = read_flag(&mouse_press);
    InterlockedExchange(&mouse_down, 0);
    InterlockedExchange(&mouse_toggle, 0);
    POINT cursor;
    if (GetCursorPos(&cursor) && ScreenToClient(game_window, &cursor))
        InterlockedExchange(&mouse_coords, (LONG)MAKELPARAM(cursor.x, cursor.y));
    active = true;
    InterlockedExchange(&touch_enabled, 1);
    TRACE("Interaction started; muted music streams.\n");
}

static void stop_touch(bool in_preview) {
    InterlockedExchange(&touch_enabled, 0);
    InterlockedExchange(&cursor_active, 0);
    InterlockedExchange(&mouse_down, 0);
    if (GetCapture() == game_window) ReleaseCapture();
    if (GetForegroundWindow() == game_window) SetCursor(LoadCursorA(NULL, IDC_ARROW));
    native_touch_frame(NULL);
    native_detail_focus(NULL);

    FIELD(int, game, OVERRIDE_CAMERA_ENABLED) = previous_camera_mode;
    FIELD(Camera, game, OVERRIDE_CAMERA) = previous_camera;
    FIELD(uint8_t, game, FINAL_SPRITES_ENABLED) = previous_sprites;
    if (in_preview) {
        FN(SetInt, SET_NPR_STYLE)(previous_style);
        FIELD(int, game, NPR_CHARACTER_OVERRIDE) = previous_npr_override;
    }
    native_music_set_muted(game,false);
    active = false;
    TRACE("Interaction stopped; restored music streams.\n");
}

__declspec(dllexport) void D3DInit(void *swap_chain, void *device, void *context) {
    (void)swap_chain;
    native_touch_device(device,context);
    native_detail_device(device);
}

__declspec(dllexport) void OnFrame(void *swap_chain) {
    if (!game) return;
    if (!game_window) {
        EnumWindows(find_game_window, (LPARAM)&game_window);
        if (!game_window) return;
        original_proc = (WNDPROC)SetWindowLongPtrW(game_window, GWLP_WNDPROC, (LONG_PTR)window_proc);
        if (!original_proc) {
            game = NULL;
            return;
        }
    }
    const int *state = (const int *)(game + GAME_STATE);
    bool in_preview = state[0] == CUSTOMIZATION && state[7] == CUSTOMIZATION_PREVIEW;
    const float *head = in_preview ? preview_head() : NULL;
    InterlockedExchange(&preview_available, head != NULL);
    LONG key = InterlockedExchange(&next_key, 0);
    bool f8_down=(GetAsyncKeyState(VK_F8)&0x8000)!=0;
    bool f10_down=(GetAsyncKeyState(VK_F10)&0x8000)!=0;
    if (!key && head && GetForegroundWindow()==game_window) {
        if (f8_down && !f8_was_down) key=VK_F8;
        else if (active && f10_down && !f10_was_down) key=VK_F10;
    }
    f8_was_down=f8_down;
    f10_was_down=f10_down;
    if (key==VK_F8 || key==VK_F10) {
        ULONGLONG now=GetTickCount64();
        ULONGLONG *last=key==VK_F8?&last_f8_action:&last_f10_action;
        // A keyboard press can reach both the window procedure and the frame sampler.
        if (*last && now-*last<160) key=0;
        else *last=now;
    }
    if (head && (key==VK_F7 || key==KEY_RIG_SETTINGS)) {
        const void *actor=(const uint8_t *)head-ROB_HEAD;
        if (!native_touch_open_settings(actor,key==KEY_RIG_SETTINGS)) MessageBeep(MB_ICONEXCLAMATION);
    }
    if (active && (!in_preview || key == VK_F8 || key == VK_ESCAPE)) {
        stop_touch(in_preview);
        return;
    }
    if (!active && key == VK_F8 && head) {
        start_touch(head);
        return; // The next frame uses the native close-up camera.
    }
    if (active) {
        if (key==VK_F9) show_help=!show_help;
        if (key==VK_F10) show_detail=!show_detail;
        use_future_tone();
        FIELD(uint8_t, game, FINAL_SPRITES_ENABLED) = 0;
        native_music_set_muted(game,true);
        update_touch(swap_chain, key == 'T');
    }
}
