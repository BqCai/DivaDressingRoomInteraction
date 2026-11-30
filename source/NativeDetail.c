#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <string.h>
#include "MinHook.h"
#include "NativeDetail.h"

enum {
    DISPLAY_DRAW=0x45b8d0, OPAQUE_DRAW_RETURN=0x4da5c8,
    TONE_MAP=0x4a4220, TONE_MAP_RETURN=0x4a63d8,
    SCENE_CAMERA=0x4d5090, VIEW_MATRIX=0x4ccdc0, PROJ_MATRIX=0x4cce30,
    VIEW_PROJ_MATRIX=0x4ccfb0, CAMERA_FRUSTUM=0x4cd1a0, CAMERA_SIZE=0x1b4,
    SET_TARGET=0x2bfc60, SET_VIEWPORT=0x2bfca0, CLEAR_COLOR=0x2bfcc0, CLEAR_DEPTH=0x2bfd50,
    UPDATE_STATE=0x2bf300, COPY_COLOR=0x2c05f0,
    GET_SKIN=0x5bda20, FILTER_SKIN=0x5be2b0, BIND_SKIN=0x5be630, SKIN_QUAD=0x5bd0c0,
    SET_TEXTURE=0x2c0050, SET_SAMPLER=0x2c00b0, SET_VERTEX_SHADER=0x2bfec0,
    SET_PIXEL_SHADER=0x2bffe0, SET_SHADER_NAME=0x460ad0, SKIN_GEOMETRY=19,
    TARGET_CHANGED=0x10000, VIEWPORT_CHANGED=0x8000,
    NATIVE_RGBA8=3, NATIVE_RGBA16F=9,
    GET_RENDER=0x49f8e0, REDUCE_SCENE=0x4a2eb0, FILTER_BLOOM=0x4a3bb0,
    RENDER_SIZE=0x20f8
};

#define GAME_FN(type, offset) ((type)(game_image+(offset)))
#define DROP(ptr) do { if (ptr) { (ptr)->lpVtbl->Release(ptr); (ptr)=NULL; } } while (0)

/* The game records D3D11 work into its command lists on render workers. */
typedef struct {
    int uses;
    void *free_next;
    ID3D11Texture2D *resource;
    ID3D11ShaderResourceView *view;
    uint32_t format, internal_format, flags, width, height, mip_levels;
} RenderTexture;

typedef struct {
    int uses;
    void *free_next;
    int color_count;
    ID3D11RenderTargetView **color;
    ID3D11DepthStencilView *depth;
    RenderTexture *textures[8];
} RenderTarget;

typedef struct { int x, y, width, height; } Viewport;
typedef struct {
    uint8_t **commands;
    void *annotation, *locale;
    RenderTarget *default_target;
    uint32_t flags, update_flags;
    RenderTarget *current_target, *target;
    Viewport current_viewport, viewport;
} RenderState;

_Static_assert(sizeof(RenderTexture)==0x38 && sizeof(RenderTarget)==0x68 && offsetof(RenderState,viewport)==0x48,
               "Unexpected native render layout");

typedef void (*Draw)(void *, int, const void *, int, int, int, int, bool, int, bool);
typedef void (*ToneMap)(void *, void *, RenderTexture **);
typedef void (*SetTarget)(void *, RenderTarget **);
typedef void (*SetViewport)(void *, int, int, int, int);
typedef void (*SetCamera)(void *, const void *);
typedef void (*UpdateState)(RenderState *);

typedef struct {
    uint8_t header[12];
    int16_t width, height;
    uint8_t remaining[0x18];
    RenderTexture *texture;
} TextureHeader;

typedef struct {
    void *vtable;
    TextureHeader *color[4], *depth;
    int unit, level;
    RenderTarget **targets;
} FilterTarget;

typedef struct {
    bool initialized, enabled, downsample;
    FilterTarget targets[4];
    float color[4];
    uint8_t *shader_data;
} SkinFilter;

_Static_assert(sizeof(FilterTarget)==0x40 && sizeof(SkinFilter)==0x120 &&
               offsetof(SkinFilter,shader_data)==0x118, "Unexpected native skin filter layout");

typedef struct {
    RenderTexture texture;
    ID3D11RenderTargetView *color;
    RenderTarget target;
    RenderTarget *target_address;
    TextureHeader header;
} Surface;

typedef struct {
    uint16_t pyramid, reduced, horizontal, vertical, combined;
    uint16_t reduced_refs, horizontal_refs, vertical_refs, combined_ref;
} BloomLayout;

/* The two native render modes have separate reduction and bloom chains. */
static const BloomLayout bloom_layout[]={
    {0x068,0x450,0x5b8,0x6f8,0x888,0x590,0x838,0x860,0x8c8},
    {0x1a8,0x8d0,0xa10,0xb50,0xd08,0xc90,0xcb8,0xce0,0xd48}
};

typedef struct {
    Surface pyramid[3], reduced[5], horizontal[4], vertical[4], combined;
} BloomSurfaces;

static uint8_t *game_image;
static ID3D11Device *device;
static Draw display_draw;
static ToneMap tone_map;
static struct {
    Surface hdr, output, skin[3];
    BloomSurfaces bloom[2];
    ID3D11DepthStencilView *depth;
} detail;
static SRWLOCK focus_lock=SRWLOCK_INIT;
static TouchVec focus;
static bool requested;
static volatile LONG scene_ready, ready;
static volatile LONG64 size_needed;

static RenderTarget *current_target(const RenderState *state) {
    return state->update_flags&TARGET_CHANGED?state->target:state->current_target;
}

static Viewport current_viewport(const RenderState *state) {
    return state->update_flags&VIEWPORT_CHANGED?state->viewport:state->current_viewport;
}

static void select_target(void *context, RenderTarget *target, Viewport view) {
    GAME_FN(SetTarget,SET_TARGET)(context,&target);
    GAME_FN(SetViewport,SET_VIEWPORT)(context,view.x,view.y,view.width,view.height);
}

static void render_skin_filter(void *context, const void *camera, Viewport view, const SkinFilter *original) {
    typedef void (*BindResource)(void *, int, int, void *);
    typedef void (*BindShader)(void *, const void *);
    typedef void (*ClearColor)(void *, const float *);
    typedef void (*ClearDepth)(void *, uint32_t, float, bool);
    typedef void (*SetShaderName)(void *, const char *);
    typedef void (*DrawQuad)(void *, void *, int, int, float, float, float, float, const float *);
    typedef void (*ApplySkin)(const SkinFilter *, void *);
    SkinFilter filter=*original;
    filter.downsample=false;
    for (int i=0;i<3;i++) {
        filter.targets[i].color[0]=&detail.skin[i].header;
        filter.targets[i].targets=&detail.skin[i].target_address;
    }

    select_target(context,&detail.hdr.target,view);
    GAME_FN(ClearColor,CLEAR_COLOR)(context,(const float[4]){filter.color[0],filter.color[1],filter.color[2],0.f});
    GAME_FN(ClearDepth,CLEAR_DEPTH)(context,0,0.f,true);
    GAME_FN(SetShaderName,SET_SHADER_NAME)(context,"SSS_SKIN");
    display_draw(context,SKIN_GEOMETRY,camera,0,-1,0,0,true,-1,true);
    GAME_FN(SetShaderName,SET_SHADER_NAME)(context,NULL);

    /* Downsample this camera's SSS prepass, then run the unmodified native filter. */
    select_target(context,&detail.skin[0].target,(Viewport){0,0,640,360});
    RenderTexture *source=&detail.hdr.texture;
    GAME_FN(BindResource,SET_TEXTURE)(context,0,1,&source);
    GAME_FN(BindResource,SET_SAMPLER)(context,0,1,filter.shader_data);
    GAME_FN(BindShader,SET_VERTEX_SHADER)(context,filter.shader_data+0x20);
    GAME_FN(BindShader,SET_PIXEL_SHADER)(context,filter.shader_data+0x28);
    GAME_FN(DrawQuad,SKIN_QUAD)(filter.shader_data,context,(int)source->width,(int)source->height,
        (float)view.width/(float)source->width,(float)view.height/(float)source->height,0.f,0.f,
        (const float[4]){1.f,1.f,1.f,1.f});
    GAME_FN(ApplySkin,FILTER_SKIN)(&filter,context);
    GAME_FN(ApplySkin,BIND_SKIN)(&filter,context);
}

static bool draw_low_camera(void *context, int type, const void *camera, int first, int count,
                            int a6, int a7, bool mask, int alpha, bool a10, TouchVec target) {
    RenderState *state=*(RenderState **)context;
    RenderTarget *previous=current_target(state);
    Viewport view=current_viewport(state);
    uint8_t **queue=state->commands;
    if (!previous || view.width<=0 || view.height<=0 || queue[1]-queue[2]<0x40000) return false;
    RenderTexture *background=previous->textures[0];
    if (!background || background->format!=NATIVE_RGBA16F) return false;
    if (detail.hdr.texture.width!=background->width || detail.hdr.texture.height!=background->height) {
        InterlockedExchange64(&size_needed,((LONG64)background->width<<32)|background->height);
        return false;
    }

    _Alignas(16) uint8_t alternate[CAMERA_SIZE];
    memcpy(alternate,camera,sizeof(alternate));
    TouchVec eye={target.x,target.y-.14f,target.z+.67f};
    memcpy(alternate,&eye,sizeof(eye));
    memcpy(alternate+0xc,&target,sizeof(target));
    const float fov=.51f;
    memcpy(alternate+0x24,&fov,sizeof(fov));
    const float scale[2]={1.f,1.f}, offset[2]={0.f,0.f};
    typedef void (*CameraMatrix)(void *);
    typedef void (*Projection)(void *, const float *, const float *);
    typedef void (*Frustum)(void *, float);
    GAME_FN(CameraMatrix,VIEW_MATRIX)(alternate);
    GAME_FN(Projection,PROJ_MATRIX)(alternate,scale,offset);
    GAME_FN(CameraMatrix,VIEW_PROJ_MATRIX)(alternate);
    GAME_FN(Frustum,CAMERA_FRUSTUM)(alternate,*(const float *)(alternate+0x2c));
    GAME_FN(SetCamera,SCENE_CAMERA)(context,alternate);

    typedef const SkinFilter *(*GetSkin)(void);
    typedef void (*BindSkin)(const SkinFilter *, void *);
    const SkinFilter *skin=GAME_FN(GetSkin,GET_SKIN)();
    bool filter_skin=skin && skin->initialized && skin->enabled && skin->shader_data;
    if (filter_skin) render_skin_filter(context,alternate,view,skin);

    /* The customization background is already in the game target before the first opaque draw. */
    typedef void (*CopyColor)(void *, RenderTexture **, int, int, RenderTexture **, int, int, int, int);
    RenderTexture *color=&detail.hdr.texture;
    GAME_FN(CopyColor,COPY_COLOR)(context,&color,0,0,&background,0,0,(int)color->width,(int)color->height);
    select_target(context,&detail.hdr.target,view);
    typedef void (*ClearDepth)(void *, uint32_t, float, bool);
    GAME_FN(ClearDepth,CLEAR_DEPTH)(context,0,0.f,true);
    display_draw(context,type,alternate,first,count,a6,a7,mask,alpha,a10);
    display_draw(context,3,alternate,0,-1,0,0,mask,alpha,a10);
    select_target(context,previous,view);
    GAME_FN(SetCamera,SCENE_CAMERA)(context,camera);
    if (filter_skin) GAME_FN(BindSkin,BIND_SKIN)(skin,context);
    GAME_FN(UpdateState,UPDATE_STATE)(state);
    return true;
}

static void draw_scene(void *context, int type, const void *camera, int first, int count,
                       int a6, int a7, bool mask, int alpha, bool a10) {
    if (__builtin_return_address(0)==game_image+OPAQUE_DRAW_RETURN && type==0 && first==0 && camera) {
        AcquireSRWLockShared(&focus_lock);
        if (requested && draw_low_camera(context,type,camera,first,count,a6,a7,mask,alpha,a10,focus))
            InterlockedExchange(&scene_ready,1);
        ReleaseSRWLockShared(&focus_lock);
    }
    display_draw(context,type,camera,first,count,a6,a7,mask,alpha,a10);
}

static void bind_bloom_surfaces(uint8_t *render, size_t target_offset, size_t reference_offset,
                               Surface *surfaces, int count) {
    FilterTarget *targets=(FilterTarget *)(render+target_offset);
    TextureHeader **references=reference_offset?(TextureHeader **)(render+reference_offset):NULL;
    for (int i=0;i<count;i++) {
        if (!surfaces[i].texture.view) continue;
        targets[i].color[0]=&surfaces[i].header;
        targets[i].targets=&surfaces[i].target_address;
        targets[i].level=0;
        if (references) references[i]=&surfaces[i].header;
    }
}

static void grade_low_camera(const void *render, void *context) {
    /* Keep the game's color settings and shaders, with independent image-space bloom inputs. */
    _Alignas(16) uint8_t camera_render[RENDER_SIZE];
    memcpy(camera_render,render,sizeof(camera_render));
    for (int i=0;i<2;i++) {
        const BloomLayout *layout=&bloom_layout[i];
        BloomSurfaces *bloom=&detail.bloom[i];
        bind_bloom_surfaces(camera_render,layout->pyramid,0,bloom->pyramid,3);
        bind_bloom_surfaces(camera_render,layout->reduced,layout->reduced_refs,bloom->reduced,5);
        bind_bloom_surfaces(camera_render,layout->horizontal,layout->horizontal_refs,bloom->horizontal,4);
        bind_bloom_surfaces(camera_render,layout->vertical,layout->vertical_refs,bloom->vertical,4);
        bind_bloom_surfaces(camera_render,layout->combined,layout->combined_ref,&bloom->combined,1);
    }

    typedef void (*Reduce)(void *, void *, RenderTexture **);
    typedef void (*Bloom)(void *, void *);
    RenderTexture *hdr=&detail.hdr.texture;
    GAME_FN(Reduce,REDUCE_SCENE)(camera_render,context,&hdr);
    GAME_FN(Bloom,FILTER_BLOOM)(camera_render,context);
    GAME_FN(SetTarget,SET_TARGET)(context,&detail.output.target_address);
    tone_map(camera_render,context,&hdr);
}

static void process_color(void *render, void *context, RenderTexture **source) {
    if (__builtin_return_address(0)==game_image+TONE_MAP_RETURN) {
        AcquireSRWLockShared(&focus_lock);
        if (requested && InterlockedExchange(&scene_ready,0)) {
            RenderState *state=*(RenderState **)context;
            RenderTarget *previous=current_target(state);
            Viewport view=current_viewport(state);
            uint8_t **queue=state->commands;
            if (previous && queue[1]-queue[2]>0x50000) {
                grade_low_camera(render,context);
                select_target(context,previous,view);
                GAME_FN(UpdateState,UPDATE_STATE)(state);
                InterlockedExchange(&ready,1);
            }
        }
        ReleaseSRWLockShared(&focus_lock);
    }
    tone_map(render,context,source);
}

void mis_diag(const char *fmt, ...);
void native_detail_init(uint8_t *image) {
    const uint8_t prologue[]={0x40,0x55,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
    const uint8_t tone_prologue[]={0x48,0x8b,0xc4,0x48,0x89,0x58,0x20,0x55};
    if (memcmp(image+DISPLAY_DRAW,prologue,sizeof(prologue))!=0 ||
        memcmp(image+OPAQUE_DRAW_RETURN-5,"\xe8\x08\x13\xf8\xff",5)!=0 ||
        memcmp(image+TONE_MAP,tone_prologue,sizeof(tone_prologue))!=0 ||
        memcmp(image+TONE_MAP_RETURN-5,"\xe8\x48\xde\xff\xff",5)!=0) { mis_diag("detail_init: prologue mismatch (detail inset disabled)"); return; }
    if (MH_CreateHook(image+DISPLAY_DRAW,draw_scene,(void **)&display_draw)!=MH_OK ||
        MH_CreateHook(image+TONE_MAP,process_color,(void **)&tone_map)!=MH_OK) return;
    game_image=image;
    if (MH_QueueEnableHook(image+DISPLAY_DRAW)!=MH_OK || MH_QueueEnableHook(image+TONE_MAP)!=MH_OK ||
        MH_ApplyQueued()!=MH_OK) game_image=NULL;
}

static void release_surface(Surface *surface) {
    DROP(surface->texture.view);
    DROP(surface->texture.resource);
    DROP(surface->color);
    memset(surface,0,sizeof(*surface));
}

static void release_detail_surfaces(void) {
    InterlockedExchange(&ready,0);
    InterlockedExchange(&scene_ready,0);
    release_surface(&detail.hdr);
    release_surface(&detail.output);
    DROP(detail.depth);
    for (int i=0;i<3;i++) release_surface(&detail.skin[i]);
    for (int i=0;i<2;i++) {
        BloomSurfaces *bloom=&detail.bloom[i];
        for (int j=0;j<3;j++) release_surface(&bloom->pyramid[j]);
        for (int j=0;j<5;j++) release_surface(&bloom->reduced[j]);
        for (int j=0;j<4;j++) {
            release_surface(&bloom->horizontal[j]);
            release_surface(&bloom->vertical[j]);
        }
        release_surface(&bloom->combined);
    }
}

static HRESULT create_surface(Surface *surface, UINT width, UINT height, DXGI_FORMAT format, uint32_t native_format) {
    D3D11_TEXTURE2D_DESC desc={.Width=width,.Height=height,.MipLevels=1,.ArraySize=1,
        .Format=format,.SampleDesc={1,0},
        .BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE};
    RenderTexture *tex=&surface->texture;
    HRESULT hr=ID3D11Device_CreateTexture2D(device,&desc,NULL,&tex->resource);
    if (SUCCEEDED(hr))
        hr=ID3D11Device_CreateRenderTargetView(device,(ID3D11Resource *)tex->resource,NULL,&surface->color);
    if (SUCCEEDED(hr))
        hr=ID3D11Device_CreateShaderResourceView(device,(ID3D11Resource *)tex->resource,NULL,&tex->view);
    if (FAILED(hr)) return hr;
    tex->uses=1;
    tex->format=tex->internal_format=native_format;
    tex->flags=2;
    tex->width=width;
    tex->height=height;
    tex->mip_levels=1;
    surface->target=(RenderTarget){.uses=1,.color_count=1,.color=&surface->color,.textures={tex}};
    surface->target_address=&surface->target;
    surface->header.texture=tex;
    surface->header.width=(int16_t)width;
    surface->header.height=(int16_t)height;
    return hr;
}

static HRESULT create_bloom_surfaces(const uint8_t *render, size_t offset, Surface *surfaces,
                                     int count, bool allow_missing) {
    const FilterTarget *targets=(const FilterTarget *)(render+offset);
    for (int i=0;i<count;i++) {
        release_surface(&surfaces[i]);
        const RenderTarget *target=targets[i].targets?targets[i].targets[0]:NULL;
        const RenderTexture *tex=target?target->textures[0]:NULL;
        if (!tex && allow_missing) continue;
        if (!tex || tex->format!=NATIVE_RGBA16F || !tex->width || !tex->height) return E_FAIL;
        HRESULT hr=create_surface(&surfaces[i],tex->width,tex->height,
                                  DXGI_FORMAT_R16G16B16A16_FLOAT,NATIVE_RGBA16F);
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}

static HRESULT resize_bloom(void) {
    typedef const uint8_t *(*GetRender)(void);
    const uint8_t *render=GAME_FN(GetRender,GET_RENDER)();
    if (!render) return E_FAIL;
    for (int i=0;i<2;i++) {
        const BloomLayout *layout=&bloom_layout[i];
        BloomSurfaces *bloom=&detail.bloom[i];
        HRESULT hr=create_bloom_surfaces(render,layout->pyramid,bloom->pyramid,3,true);
        if (SUCCEEDED(hr)) hr=create_bloom_surfaces(render,layout->reduced,bloom->reduced,5,false);
        if (SUCCEEDED(hr)) hr=create_bloom_surfaces(render,layout->horizontal,bloom->horizontal,4,false);
        if (SUCCEEDED(hr)) hr=create_bloom_surfaces(render,layout->vertical,bloom->vertical,4,false);
        if (SUCCEEDED(hr)) hr=create_bloom_surfaces(render,layout->combined,&bloom->combined,1,false);
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}

static void resize_detail(UINT width, UINT height) {
    InterlockedExchange(&ready,0);
    InterlockedExchange(&scene_ready,0);
    release_surface(&detail.hdr);
    release_surface(&detail.output);
    DROP(detail.depth);
    ID3D11Texture2D *depth=NULL;
    D3D11_TEXTURE2D_DESC desc={.Width=width,.Height=height,.MipLevels=1,.ArraySize=1,
        .Format=DXGI_FORMAT_D24_UNORM_S8_UINT,.SampleDesc={1,0},.BindFlags=D3D11_BIND_DEPTH_STENCIL};
    HRESULT hr=create_surface(&detail.hdr,width,height,DXGI_FORMAT_R16G16B16A16_FLOAT,NATIVE_RGBA16F);
    if (SUCCEEDED(hr)) hr=create_surface(&detail.output,width,height,DXGI_FORMAT_R8G8B8A8_UNORM,NATIVE_RGBA8);
    if (SUCCEEDED(hr)) hr=resize_bloom();
    for (int i=0;SUCCEEDED(hr) && i<3;i++)
        if (!detail.skin[i].texture.view) {
            UINT sw=i==0?640:320, sh=i==0?360:180;
            hr=create_surface(&detail.skin[i],sw,sh,DXGI_FORMAT_R16G16B16A16_FLOAT,NATIVE_RGBA16F);
        }
    if (SUCCEEDED(hr)) hr=ID3D11Device_CreateTexture2D(device,&desc,NULL,&depth);
    if (SUCCEEDED(hr)) hr=ID3D11Device_CreateDepthStencilView(device,(ID3D11Resource *)depth,NULL,&detail.depth);
    DROP(depth);
    detail.hdr.target.depth=detail.depth;
    if (FAILED(hr)) release_detail_surfaces();
}

void native_detail_focus(void *swap_chain, const TouchVec *point) {
    ID3D11Device *present_device=NULL;
    if (game_image && point && swap_chain) {
        IDXGISwapChain *chain=swap_chain;
        HRESULT result=IDXGISwapChain_GetDevice(chain,&IID_ID3D11Device,(void **)&present_device);
        if (FAILED(result)) present_device=NULL;
    }

    AcquireSRWLockExclusive(&focus_lock);
    requested=present_device!=NULL;
    if (requested) {
        /* D3DInit may report a temporary device. Use an owned reference from Present. */
        if (present_device!=device) {
            release_detail_surfaces();
            DROP(device);
            device=present_device;
            present_device=NULL;
        }
        focus=*point;
        /* Present callbacks run after the game's previously recorded commands have been submitted. */
        uint64_t size=(uint64_t)InterlockedExchange64(&size_needed,0);
        if (size) resize_detail((UINT)(size>>32),(UINT)size);
    } else {
        InterlockedExchange(&ready,0);
        InterlockedExchange(&scene_ready,0);
    }
    ReleaseSRWLockExclusive(&focus_lock);
    DROP(present_device);
}

void *native_detail_view(float *aspect) {
    if (!InterlockedCompareExchange(&ready,0,0)) return NULL;
    *aspect=(float)detail.output.texture.width/(float)detail.output.texture.height;
    return detail.output.texture.view;
}
