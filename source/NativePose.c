#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "MinHook.h"
#include "NativePose.h"

/* Native ROB motion fields and setter for Windows Steam build 11004484. */
enum {
    SET_MOTION = 0x5082e0, CUSTOMIZE_CTRL = 0x67f2b0,
    STRING_ASSIGN = 0x14ba50, MOTION_SET_NAME = 0x44e790, MOTION_COUNT = 0x44e830,
    MOTION_NAME = 0x44e8a0, MOTION_SET_INDEX = 0x44f540, REQUEST_MOTION_SET = 0x44f610,
    MOTION_SET_LOADING = 0x44f700, GET_MOTION_ID = 0x44f820, MOTION_SET_TABLE = 0x16ec068,
    MOTION_SET_STRIDE = 0x30, MOTION_SET_DATA = 0x08, SELECTOR_SET_ID = 588,
    GAME_STATE = 0x0cc61078, CUSTOMIZATION = 7, CUSTOMIZATION_PREVIEW = 36,
    ACTOR_CHARACTER = 0x10, ACTOR_COSTUME = 0x14, ACTOR_EQUIPMENT = 0x30,
    ACTOR_MOTION = 0x6d0, ACTOR_FRAME = 0x6d8, ACTOR_MODULE = 0x80e8,
    CHARACTER_COUNT = 10, MAX_ARCADE_POSES = 512, MAX_CHOICES = 3 + CHARACTER_COUNT + MAX_ARCADE_POSES
};

#define FIELD(type, actor, offset) (*(type const *)((const uint8_t *)(actor) + (offset)))

typedef void (*SetMotion)(void *, int, float, float, uint8_t, uint8_t, int);
typedef bool (*CustomizeCtrl)(void *);
typedef struct { char storage[16]; size_t length, capacity; } GameString;
typedef void (*RequestMotionSet)(int, GameString *);
typedef GameString *(*StringAssign)(GameString *, const char *, size_t);
typedef bool (*MotionSetLoading)(int);
typedef const char *(*GetName)(int);
typedef int (*GetInt)(int);
typedef int (*GetMotionId)(int, int);
typedef struct { int motion, stand; const wchar_t *label[2]; } PreviewPose;
typedef struct {
    int motion, character, costume, frame;
    wchar_t name[10], text[2][32];
    const wchar_t *label[2];
} ArcadePose;

/* Full-body stances in the already-loaded CMN set. Indices match the ROB character order. */
static const PreviewPose preview[CHARACTER_COUNT]={
    {3068,3054,{L"初音未来",L"Miku"}},
    {3070,3056,{L"镜音铃",L"Rin"}},
    {3065,3051,{L"镜音连",L"Len"}},
    {3066,3052,{L"巡音流歌",L"Luka"}},
    {3069,3055,{L"亚北音留",L"Neru"}},
    {3063,3049,{L"弱音白",L"Haku"}},
    {3064,3050,{L"KAITO",L"KAITO"}},
    {3067,3053,{L"MEIKO",L"MEIKO"}},
    {3071,3057,{L"咲音 MEIKO",L"Sakine MEIKO"}},
    {3911,  -1,{L"重音蒂特",L"Teto"}}
};

static const wchar_t *const entry_label[]={L"当前姿势",L"Entry pose"};
static const wchar_t *const outfit_label[]={L"衣装缩略图姿势",L"Outfit thumbnail pose"};
static const wchar_t *const saved_label[]={L"已保存姿势",L"Saved pose"};
static const wchar_t *const stand_label[]={L"角色站姿",L"Character stance"};
static const wchar_t *const character_code[CHARACTER_COUNT]={
    L"MIK",L"RIN",L"LEN",L"LUK",L"NER",L"HAK",L"KAI",L"MEI",L"SAK",L"TET"
};

static SetMotion set_motion;
static CustomizeCtrl customize_ctrl;
static const int *game_state;
static uint8_t *image;
static SRWLOCK selection_lock=SRWLOCK_INIT;
static wchar_t pose_path[MAX_PATH];
static struct {
    wchar_t index_path[MAX_PATH];
    char directory[MAX_PATH*4];
    int set_index, count;
    ArcadePose poses[MAX_ARCADE_POSES];
    ULONGLONG requested_at;
    enum { ARCADE_UNAVAILABLE, ARCADE_IDLE, ARCADE_LOADING, ARCADE_READY } state;
} arcade;
static struct {
    void *actor;
    void *equipment;
    int character, costume, module, original, saved, count, index, pending;
    bool ending;
    float entry_frame;
    wchar_t profile[48];
    struct { int motion; const ArcadePose *arcade_pose; const wchar_t *const *label; } choices[MAX_CHOICES];
} selection;

static bool same_actor(const void *actor) {
    return actor && actor==selection.actor && FIELD(void *,actor,ACTOR_EQUIPMENT)==selection.equipment &&
        FIELD(int,actor,ACTOR_CHARACTER)==selection.character &&
        FIELD(int,actor,ACTOR_COSTUME)==selection.costume && FIELD(int,actor,ACTOR_MODULE)==selection.module;
}

static bool known_pose(int motion) {
    if (motion<0) return false;
    for (int i=0;i<CHARACTER_COUNT;i++)
        if (preview[i].motion==motion || preview[i].stand==motion) return true;
    return false;
}

static int find_choice(int motion) {
    for (int i=0;i<selection.count;i++)
        if (selection.choices[i].motion==motion) return i;
    return -1;
}

static void add_choice(int motion, const ArcadePose *pose, const wchar_t *const label[2]) {
    if (motion<0 || find_choice(motion)>=0 || selection.count>=MAX_CHOICES) return;
    int index=selection.count++;
    selection.choices[index].motion=motion;
    selection.choices[index].arcade_pose=pose;
    selection.choices[index].label=label;
}

static void build_choices(void) {
    selection.count=0;
    add_choice(selection.original,NULL,entry_label);
    const ArcadePose *saved=NULL;
    bool use_arcade=arcade.state!=ARCADE_UNAVAILABLE;
    if (use_arcade) {
        for (int i=0;i<arcade.count;i++) {
            const ArcadePose *pose=&arcade.poses[i];
            if (pose->character==selection.character && pose->costume-1==selection.costume)
                add_choice(pose->motion,pose,outfit_label);
            if (pose->motion==selection.saved) saved=pose;
        }
    }
    if (saved || known_pose(selection.saved)) add_choice(selection.saved,saved,saved_label);
    if (use_arcade) {
        for (int group=0;group<2;group++) {
            for (int i=0;i<arcade.count;i++) {
                const ArcadePose *pose=&arcade.poses[i];
                if ((pose->character!=selection.character)==(group!=0)) add_choice(pose->motion,pose,pose->label);
            }
        }
    }
    if (!known_pose(selection.saved)) add_choice(preview[selection.character].stand,NULL,stand_label);
    for (int i=0;i<CHARACTER_COUNT;i++) add_choice(preview[i].motion,NULL,preview[i].label);
}

static int compare_arcade_outfits(const void *left, const void *right) {
    const ArcadePose *a=left, *b=right;
    return a->character!=b->character ? a->character-b->character : a->costume-b->costume;
}

static bool read_arcade_poses(const wchar_t *path) {
    wchar_t rows[12288];
    DWORD capacity=sizeof(rows)/sizeof(*rows);
    DWORD length=GetPrivateProfileSectionW(L"Outfits",rows,capacity,path);
    if (!length || length>=capacity-2) return false;
    for (wchar_t *row=rows;*row;row+=wcslen(row)+1) {
        wchar_t *separator=wcschr(row,L'=');
        if (!separator || separator-row!=9 || wcsncmp(row+3,L"ITM",3) || arcade.count>=MAX_ARCADE_POSES)
            return false;
        int character=0;
        while (character<CHARACTER_COUNT && wcsncmp(row,character_code[character],3)) character++;
        if (character==CHARACTER_COUNT) return false;
        wchar_t *end;
        long costume=wcstol(row+6,&end,10);
        if (end!=separator || costume<1 || costume>999) return false;
        long motion=wcstol(separator+1,&end,10);
        if (*end || motion<=0) return false;
        ArcadePose *pose=&arcade.poses[arcade.count++];
        wmemcpy(pose->name,row,9);
        pose->name[9]=0;
        pose->motion=(int)motion;
        pose->character=character;
        pose->costume=(int)costume;
        pose->frame=-1;
    }
    length=GetPrivateProfileSectionW(L"Frames",rows,capacity,path);
    if (!length || length>=capacity-2) return false;
    for (wchar_t *row=rows;*row;row+=wcslen(row)+1) {
        wchar_t *separator=wcschr(row,L'=');
        if (!separator || separator-row!=9) return false;
        wchar_t *end;
        long frame=wcstol(separator+1,&end,10);
        if (end==separator+1 || *end || frame<0 || frame>=UINT16_MAX) return false;
        for (int i=0;i<arcade.count;i++) {
            ArcadePose *pose=&arcade.poses[i];
            if (!wcsncmp(pose->name,row,9)) pose->frame=(int)frame;
        }
    }
    qsort(arcade.poses,arcade.count,sizeof(*arcade.poses),compare_arcade_outfits);
    for (int i=0;i<arcade.count;i++) {
        ArcadePose *pose=&arcade.poses[i];
        if (pose->frame<0) return false;
        for (int language=0;language<2;language++) {
            swprintf(pose->text[language],32,language?L"Arcade · %ls %03d":L"街机 · %ls %03d",
                     preview[pose->character].label[language],pose->costume);
            pose->label[language]=pose->text[language];
        }
    }
    return arcade.count>0;
}

static void configure_arcade(const wchar_t *index_path) {
    wchar_t exe[MAX_PATH], archive[MAX_PATH], directory[MAX_PATH];
    DWORD length=GetModuleFileNameW(NULL,exe,MAX_PATH);
    wchar_t *root=length && length<MAX_PATH?wcsrchr(exe,L'\\'):NULL;
    const wchar_t *filename=wcsrchr(index_path,L'\\');
    if (!root || !filename) return;
    size_t root_length=(size_t)(root+1-exe), prefix_length=(size_t)(filename+1-index_path);
    if (prefix_length<=root_length || _wcsnicmp(index_path,exe,root_length)) return;
    memcpy(directory,index_path,prefix_length*sizeof(wchar_t));
    directory[prefix_length]=0;
    int written=swprintf(archive,MAX_PATH,L"%lsmot_ALL_SELECTOR_POSE.farc",directory);
    if (written<0 || written>=MAX_PATH) return;
    DWORD attributes=GetFileAttributesW(archive);
    if (attributes==INVALID_FILE_ATTRIBUTES || (attributes&FILE_ATTRIBUTE_DIRECTORY)) return;
    BOOL substituted=FALSE;
    bool utf8=GetACP()==CP_UTF8;
    if (!WideCharToMultiByte(CP_ACP,utf8?WC_ERR_INVALID_CHARS:WC_NO_BEST_FIT_CHARS,directory+root_length,-1,
                             arcade.directory,sizeof(arcade.directory),NULL,utf8?NULL:&substituted) || substituted) return;
    for (char *p=arcade.directory;*p;p++) if (*p=='\\') *p='/';
    if (read_arcade_poses(index_path)) {
        wcscpy(arcade.index_path,index_path);
        arcade.state=ARCADE_IDLE;
    }
}

static bool selector_order_matches(void) {
    GetName get_set_name=(GetName)(image+MOTION_SET_NAME);
    GetName get_name=(GetName)(image+MOTION_NAME);
    GetInt get_count=(GetInt)(image+MOTION_COUNT);
    GetMotionId get_id=(GetMotionId)(image+GET_MOTION_ID);
    const char *name=get_set_name(SELECTOR_SET_ID);
    if (!name || strcmp(name,"ALL_SELECTOR_POSE")) return false;
    wchar_t order[4096];
    DWORD length=GetPrivateProfileStringW(L"Selector",L"Order",L"",order,4096,arcade.index_path);
    int count=get_count(SELECTOR_SET_ID);
    if (!length || length>=4095 || count<=0) return false;
    const wchar_t *next=order;
    int verified=0;
    for (int i=0;i<count;i++) {
        wchar_t *end;
        unsigned long id=wcstoul(next,&end,10);
        if (end==next || *end!=(i+1<count?L',':L'\0') || id!=(unsigned long)get_id(SELECTOR_SET_ID,i)) return false;
        for (int j=0;j<arcade.count;j++) {
            const ArcadePose *pose=&arcade.poses[j];
            if (id!=(unsigned long)pose->motion) continue;
            const char *motion_name=get_name(pose->motion);
            wchar_t wide[10];
            if (!motion_name || !MultiByteToWideChar(CP_ACP,0,motion_name,-1,wide,10) || wcscmp(wide,pose->name))
                return false;
            verified++;
        }
        next=end+1;
    }
    return verified==arcade.count;
}

static void update_arcade(void) {
    if (arcade.state==ARCADE_IDLE) {
        if (!selector_order_matches()) {
            arcade.state=ARCADE_UNAVAILABLE;
            return;
        }
        GetInt get_set_index=(GetInt)(image+MOTION_SET_INDEX);
        arcade.set_index=get_set_index(SELECTOR_SET_ID);
        if (arcade.set_index<0) {
            arcade.state=ARCADE_UNAVAILABLE;
            return;
        }
        GameString directory={.capacity=15};
        StringAssign assign=(StringAssign)(image+STRING_ASSIGN);
        RequestMotionSet request=(RequestMotionSet)(image+REQUEST_MOTION_SET);
        assign(&directory,arcade.directory,strlen(arcade.directory));
        request(SELECTOR_SET_ID,&directory); /* The native function consumes the game string. */
        arcade.state=ARCADE_LOADING;
        arcade.requested_at=GetTickCount64();
        return;
    }
    if (arcade.state==ARCADE_LOADING) {
        MotionSetLoading loading=(MotionSetLoading)(image+MOTION_SET_LOADING);
        if (loading(SELECTOR_SET_ID)) {
            if (GetTickCount64()-arcade.requested_at>5000) arcade.state=ARCADE_UNAVAILABLE;
            return;
        }
        const uint8_t *table=FIELD(const uint8_t *,image,MOTION_SET_TABLE);
        const uint8_t *record=table?table+arcade.set_index*MOTION_SET_STRIDE:NULL;
        arcade.state=record && FIELD(const void *,record,MOTION_SET_DATA)?ARCADE_READY:ARCADE_UNAVAILABLE;
    }
}

static void remove_unavailable_arcade_poses(void) {
    int current=selection.choices[selection.index].motion;
    int requested=selection.pending>=0?selection.choices[selection.pending].motion:-1;
    bool requested_arcade=selection.pending>=0 && selection.choices[selection.pending].arcade_pose;
    build_choices();
    int index=find_choice(current);
    selection.index=index>=0?index:0;
    selection.pending=requested_arcade && selection.count>1?1:find_choice(requested);
}

static bool update_customize(void *task) {
    bool result=customize_ctrl(task);
    AcquireSRWLockExclusive(&selection_lock);
    if (selection.actor && game_state[0]==CUSTOMIZATION && game_state[7]==CUSTOMIZATION_PREVIEW && same_actor(selection.actor)) {
        if (!selection.ending && (arcade.state==ARCADE_IDLE || arcade.state==ARCADE_LOADING)) {
            update_arcade();
            if (arcade.state==ARCADE_UNAVAILABLE) remove_unavailable_arcade_poses();
        }
        int index=selection.pending;
        if (index>=0) {
            int motion=selection.choices[index].motion;
            const ArcadePose *pose=selection.choices[index].arcade_pose;
            if (!pose || arcade.state==ARCADE_READY) {
                selection.pending=-1;
                /* Apply before the original ROB update while its draw queue is idle. */
                float frame=index==0?selection.entry_frame:pose?(float)pose->frame:0.f;
                set_motion(selection.actor,motion,frame,0.f,1,1,2);
                if (FIELD(int,selection.actor,ACTOR_MOTION)==motion) selection.index=index;
            }
        }
    }
    if (selection.ending) selection.actor=NULL;
    ReleaseSRWLockExclusive(&selection_lock);
    return result;
}

void native_pose_init(uint8_t *game, const wchar_t *path, const wchar_t *arcade_index) {
    image=game;
    game_state=(const int *)(game+GAME_STATE);
    wcscpy(pose_path,path);
    configure_arcade(arcade_index);
    void *target=game+CUSTOMIZE_CTRL;
    if (MH_CreateHook(target,update_customize,(void **)&customize_ctrl)!=MH_OK) return;
    if (MH_EnableHook(target)==MH_OK) set_motion=(SetMotion)(game+SET_MOTION);
    else MH_RemoveHook(target);
}

void native_pose_start(void *actor) {
    AcquireSRWLockExclusive(&selection_lock);
    selection.actor=NULL;
    selection.pending=-1;
    selection.ending=false;
    if (!actor || !set_motion) goto done;
    int character=FIELD(int,actor,ACTOR_CHARACTER), motion=FIELD(int,actor,ACTOR_MOTION);
    void *equipment=FIELD(void *,actor,ACTOR_EQUIPMENT);
    if ((unsigned)character>=CHARACTER_COUNT || motion<0 || !equipment) goto done;

    selection.actor=actor;
    selection.equipment=equipment;
    selection.character=character;
    selection.costume=FIELD(int,actor,ACTOR_COSTUME);
    selection.module=FIELD(int,actor,ACTOR_MODULE);
    selection.original=motion;
    float frame=FIELD(float,actor,ACTOR_FRAME);
    selection.entry_frame=isfinite(frame) && frame>=0.f?frame:0.f;
    if (selection.module>=0)
        swprintf(selection.profile,48,L"Module.%d",selection.module);
    else
        swprintf(selection.profile,48,L"Character.%d.Costume.%d",character,selection.costume);
    selection.saved=pose_path[0]?(int)GetPrivateProfileIntW(selection.profile,L"Motion",-1,pose_path):-1;
    build_choices();
    selection.index=0;
done:
    ReleaseSRWLockExclusive(&selection_lock);
}

bool native_pose_step(const void *actor, int direction) {
    AcquireSRWLockExclusive(&selection_lock);
    bool stepped=same_actor(actor) && !selection.ending && selection.count>=2;
    if (stepped) {
        int index=selection.pending>=0?selection.pending:selection.index;
        selection.pending=(index+direction+selection.count)%selection.count;
    }
    ReleaseSRWLockExclusive(&selection_lock);
    return stepped;
}

bool native_pose_save(const void *actor) {
    AcquireSRWLockExclusive(&selection_lock);
    bool saved=false;
    if (!same_actor(actor) || selection.ending || !pose_path[0] || selection.index==0 || selection.pending>=0) goto done;
    int motion=selection.choices[selection.index].motion;
    if (FIELD(int,actor,ACTOR_MOTION)!=motion) goto done;
    wchar_t number[16];
    swprintf(number,16,L"%d",motion);
    if (!WritePrivateProfileStringW(selection.profile,L"Motion",number,pose_path)) goto done;
    selection.saved=motion;
    build_choices();
    selection.index=find_choice(motion);
    saved=true;
done:
    ReleaseSRWLockExclusive(&selection_lock);
    return saved;
}

void native_pose_stop(const void *actor) {
    AcquireSRWLockExclusive(&selection_lock);
    if (same_actor(actor) && selection.index &&
        FIELD(int,actor,ACTOR_MOTION)==selection.choices[selection.index].motion) {
        selection.pending=0;
        selection.ending=true;
    } else selection.actor=NULL;
    ReleaseSRWLockExclusive(&selection_lock);
}

const wchar_t *const *native_pose_label(void) {
    AcquireSRWLockShared(&selection_lock);
    const wchar_t *const *label=selection.actor?selection.choices[selection.index].label:NULL;
    ReleaseSRWLockShared(&selection_lock);
    return label;
}
