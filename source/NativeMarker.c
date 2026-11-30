#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "NativeMarker.h"

#define DROP(pointer) do { if (pointer) { (pointer)->lpVtbl->Release(pointer); (pointer) = NULL; } } while (0)

static BOOL failed(HRESULT result, const char *operation) {
    if (SUCCEEDED(result)) return FALSE;
    char message[128];
    snprintf(message, sizeof(message), "MikuTouch: %s returned 0x%08lx\n", operation, (unsigned long)result);
    OutputDebugStringA(message);
#ifdef STAGE_PROBE
    FILE *trace = fopen("touch-render-probe.log", "a");
    if (trace) {
        fputs(message, trace);
        fclose(trace);
    }
#endif
    return TRUE;
}

static const char shader[] =
    "cbuffer Params : register(b0) { float4 viewport; float4 mouse; float4 mode; };\n"
    "Texture2D guideText : register(t0); SamplerState guideSampler : register(s0);\n"
    "float4 markerVS(uint id : SV_VertexID) : SV_POSITION {\n"
    "  float2 corner=float2(id==1?3:-1,id==2?3:-1);\n"
    "  float2 pixel=mouse.xy+corner*mouse.z*viewport.z;\n"
    "  return float4(pixel/viewport.xy*float2(2,-2)+float2(-1,1),0,1);\n"
    "}\n"
    "float heart(float2 q) {\n"
    "  q.y=-q.y+.07; float t=dot(q,q)-.60;\n"
    "  return 1-smoothstep(-.12,.11,t*t*t-q.x*q.x*q.y*q.y*q.y);\n"
    "}\n"
    "float digit(float2 p,uint n) {\n"
    "  const uint shapes[10]={31599,11415,29671,29391,23497,31183,31215,29257,31727,31695};\n"
    "  if(any(p<0)||p.x>=3||p.y>=5) return 0;\n"
    "  uint cell=(uint)p.x+3*(uint)p.y;\n"
    "  return ((shapes[n]>>(14-cell))&1) ? 1 : 0;\n"
    "}\n"
    "float4 markerPS(float4 p : SV_POSITION) : SV_TARGET {\n"
    "  float2 v=(p.xy-mouse.xy)/viewport.z; float r=length(v);\n"
    "  if(mode.y>3.5) {\n"
    "    float bounds=mode.x*.5;\n"
    "    float edge=length(max(abs(v)-(bounds-6),0));\n"
    "    float2 uv=saturate(v/(mode.x-4)+.5);\n"
    "    uv=(uv-.5)*float2(min(1,1/mode.w),min(1,mode.w))+.5;\n"
    "    float3 pixel=guideText.Sample(guideSampler,uv).rgb;\n"
    "    float border=smoothstep(3.0,4.6,edge);\n"
    "    return float4(lerp(pixel,float3(.87,.97,1),border),1-smoothstep(5.3,6.3,edge));\n"
    "  }\n"
    "  if(mode.y>2.5) {\n"
    "    float2 size=float2(mode.x,mode.w); float2 uv=v/size+.5;\n"
    "    float roundEdge=length(max(abs(v)-(size*.5-8),0));\n"
    "    float bg=1-smoothstep(7.2,8.4,roundEdge);\n"
    "    float label=guideText.Sample(guideSampler,uv).r;\n"
    "    return float4(lerp(float3(.039,.076,.13),float3(.94,.98,1),label),bg*max(label,.84));\n"
    "  }\n"
    "  if(mode.y>.5 && mode.y<1.5) {\n"
    "    float a=heart(v/(9+4*mouse.w));\n"
    "    float w=heart((v-float2(-2,-2))/(4+2*mouse.w));\n"
    "    return float4(lerp(float3(1,.32,.57),float3(1,.82,.9),w*.73),a*mode.z);\n"
    "  }\n"
    "  if(mode.y>=1.5) {\n"
    "    float a=heart((v+float2(20,0))/8); float2 q=(v-float2(-8,-5))/2;\n"
    "    uint n=(uint)mode.w; float d=0;\n"
    "    if(n>=100) d=max(d,digit(q,n/100));\n"
    "    if(n>=10) d=max(d,digit(q-float2(n>=100?4:0,0),(n/10)%10));\n"
    "    d=max(d,digit(q-float2(n>=100?8:n>=10?4:0,0),n%10));\n"
    "    float2 box=max(abs(v-float2(-6,0))-float2(28,10),0);\n"
    "    float base=(1-smoothstep(3,5,length(box)))*.48;\n"
    "    float3 tint=mode.x>0.5?float3(1,.39,.32):float3(1,.36,.63);\n"
    "    float3 rgb=lerp(float3(.052,.086,.16),lerp(float3(1,.99,1),tint,a),max(a,d));\n"
    "    return float4(rgb,max(max(a,d),base)*mode.z);\n"
    "  }\n"
    "  float ring=1-smoothstep(.8,1.8,abs(r-(11+mouse.w*2)));\n"
    "  float cross=(1-smoothstep(.75,1.7,min(abs(v.x),abs(v.y)))) * smoothstep(13,15,r) * (1-smoothstep(17,19,r));\n"
    "  float center=1-smoothstep(.5,1.35,abs(r-3));\n"
    "  float3 accent=float3(.22,1,.82);\n"
    "  if(mode.x==1) center=max(1-smoothstep(1,2,length(v-float2(3,0))),1-smoothstep(1,2,length(v+float2(3,0))));\n"
    "  if(mode.x==2) { center=1-smoothstep(1.4,2.6,r); accent=float3(1,.74,.43); }\n"
    "  if(mode.x==3 || mode.x==4) { center=1-smoothstep(.9,1.7,abs(v.y+1)+max(abs(v.x)-3,0)); accent=float3(.66,.81,1); }\n"
    "  if(mode.x==5) { center=heart(v/5.7); accent=float3(1,.53,.72); }\n"
    "  if(mode.x==6) { center=1-smoothstep(.8,1.5,abs(abs(v.x)+abs(v.y)-4)); accent=float3(.87,.72,1); }\n"
    "  if(mode.x==7) { center=1-smoothstep(.8,1.8,abs(v.y+abs(v.x)*.8-2)); center*=1-smoothstep(5,7,abs(v.x)); accent=float3(1,.57,.73); }\n"
    "  if(mode.x==8 || mode.x==9) { center=1-smoothstep(1.4,2.6,r); accent=float3(1,.83,.55); }\n"
    "  float inner=max(max(ring,center),cross);\n"
    "  float shadow=(1-smoothstep(1.35,3,abs(r-(11.3+mouse.w*2))))*.45;\n"
    "  return float4(lerp(float3(.025,.1,.13),lerp(float3(.83,.98,1),accent,mouse.w),inner),max(shadow,inner));\n"
    "}\n";

typedef struct { float viewport[4], mouse[4], mode[4]; } Parameters;
enum { GUIDE_WIDTH=390, GUIDE_ROW=34, GUIDE_MAX_ROWS=10 };
static struct {
    ID3D11Device *device;
    ID3D11DeviceContext1 *context;
    ID3DDeviceContextState *state;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11Buffer *constant;
    ID3D11RasterizerState *raster;
    ID3D11BlendState *blend;
    ID3D11ShaderResourceView *guide[5];
    const wchar_t *const *guide_pose[5];
    int guide_height[5];
    ID3D11SamplerState *guide_sampler;
} draw;
static BOOL init_attempted;

/* Guide language from config.toml: [guide] language = "en" (default), "zh" or "both" */
static int guide_language(void) {
    HMODULE self; wchar_t path[MAX_PATH], value[16];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)guide_language,&self)) return 0;
    DWORD length=GetModuleFileNameW(self,path,MAX_PATH);
    wchar_t *slash=length && length<MAX_PATH?wcsrchr(path,L'\\'):NULL;
    if (!slash || (slash-path)+12>=MAX_PATH) return 0;
    lstrcpyW(slash+1,L"config.toml");
    GetPrivateProfileStringW(L"guide",L"language",L"en",value,16,path);
    if (!lstrcmpiW(value,L"zh")) return 1;
    if (!lstrcmpiW(value,L"both")) return 2;
    return 0;
}

static HRESULT compile_shader(const char *entry, const char *profile, ID3DBlob **output) {
    ID3DBlob *errors = NULL;
    HRESULT result = D3DCompile(shader, sizeof(shader)-1, "MikuTouch", NULL, NULL, entry, profile,
                                D3DCOMPILE_OPTIMIZATION_LEVEL2, 0, output, &errors);
    if (errors) OutputDebugStringA((const char *)ID3D10Blob_GetBufferPointer(errors));
    DROP(errors);
    failed(result, entry);
    return result;
}

static ID3D11ShaderResourceView *create_guide(const TouchOverlay *overlay, int *result_height) {
    const wchar_t *const *pose=overlay->pose_label;
    bool torso=overlay->torso_help, skirt=overlay->skirt_help;
    static const wchar_t *const lines[][2]={
        {L"脸颊　按住捏拉 · 右键 / T 轻戳", L"Cheek  Hold and drag · Right click / T toggles poke"},
        {L"鼻尖　轻点 · 长按轻捏会扣好感度", L"Nose  Tap · Holding pinches and costs affinity"},
        {L"头顶　慢拖抚摸 · 停约 0.7 秒握住", L"Crown  Stroke slowly · Hold still to grip"},
        {L"拖动头顶　左右带动 · 向上推 / 向下拉", L"Drag crown  Side to side · Up pushes / down pulls"},
        {L"嘴唇　按住亲吻 · F6 退出 · F5 隐藏提示", L"Lips  Hold to kiss · F6 exit · F5 hide guide"},
        {L"胸部　按住轻拖 · 增加好感度", L"Chest  Hold and drag gently · Gain affinity"},
        {L"F7 衣装设置 · Shift+F7 骨骼映射", L"F7 Outfit settings · Shift+F7 Bone mapping"},
        {L"裙边　点按提放 · 按住轻拖 · F10 小窗", L"Hem  Click or drag · F10 toggles inset"},
        {L"PgDn / PgUp 切姿势 · Ctrl+PgDn 保存", L"PgDn / PgUp Cycle poses · Ctrl+PgDn Save"}
    };
    static const wchar_t *const pv_lines[][2]={
        {L"左键拖动　抓握手脚、头发和衣物", L"Left drag  Grab arms, legs, hair and cloth"},
        {L"胸背倾斜身体 · 髋部拉动骨盆", L"Chest / back leans the body · Hips pull the pelvis"},
        {L"右键切换戳模式 · 按住左键轻戳", L"Right click  Poke mode · Left hold pokes"},
        {L"VR　握持键抓握 · 扳机轻戳", L"VR  Grip to grab · Trigger to poke"},
        {L"F6 退出 · F5 提示 · P 时停 · T 换角色", L"F6 exit · F5 guide · P freeze · T next character"}
    };
    static int language=-1;
    if (language<0) language=guide_language();
    int row_height=language==2?GUIDE_ROW:21;
    int base_rows=torso?7:5, gesture_rows=base_rows+skirt;
    int rows=overlay->pv?5:gesture_rows+(pose?2:0);
    int height=13+rows*row_height;
    BITMAPINFO bitmap={.bmiHeader={.biSize=sizeof(BITMAPINFOHEADER),.biWidth=GUIDE_WIDTH,
        .biHeight=-height,.biPlanes=1,.biBitCount=32,.biCompression=BI_RGB}};
    ID3D11ShaderResourceView *guide=NULL;
    HDC dc=CreateCompatibleDC(NULL);
    if (!dc) return NULL;
    void *pixels=NULL;
    HBITMAP dib=CreateDIBSection(dc,&bitmap,DIB_RGB_COLORS,&pixels,NULL,0);
    HFONT zh=CreateFontW(-15,0,0,0,FW_MEDIUM,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
    HFONT en=CreateFontW(-14,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    if (dib && pixels && zh && en) {
        HGDIOBJ old_bitmap=SelectObject(dc,dib);
        HGDIOBJ old_font=SelectObject(dc,zh);
        memset(pixels,0,GUIDE_WIDTH*height*4);
        SetBkMode(dc,TRANSPARENT);
        for (int i=0;i<rows;i++) {
            const wchar_t *const *line;
            if (overlay->pv) line=pv_lines[i];
            else if (i<base_rows) line=lines[i];
            else if (i<gesture_rows) line=lines[7];
            else line=i==gesture_rows?lines[8]:pose;
            RECT row={12,8+i*row_height,GUIDE_WIDTH-8,height};
            if (language!=0) {
                SelectObject(dc,zh);
                SetTextColor(dc,RGB(255,255,255));
                DrawTextW(dc,line[0],-1,&row,DT_SINGLELINE|DT_NOPREFIX);
                row.top+=15;
            }
            if (language!=1) {
                SelectObject(dc,en);
                SetTextColor(dc,language==0?RGB(255,255,255):RGB(184,184,184));
                DrawTextW(dc,line[1],-1,&row,DT_SINGLELINE|DT_NOPREFIX);
            }
        }
        GdiFlush();
        uint8_t mask[GUIDE_WIDTH*(13+GUIDE_MAX_ROWS*GUIDE_ROW)];
        const uint8_t *raw=pixels;
        for (int i=0;i<GUIDE_WIDTH*height;i++) mask[i]=raw[i*4];
        D3D11_TEXTURE2D_DESC desc={.Width=GUIDE_WIDTH,.Height=height,.MipLevels=1,.ArraySize=1,
            .Format=DXGI_FORMAT_R8_UNORM,.SampleDesc={1,0},.Usage=D3D11_USAGE_IMMUTABLE,.BindFlags=D3D11_BIND_SHADER_RESOURCE};
        D3D11_SUBRESOURCE_DATA init={.pSysMem=mask,.SysMemPitch=GUIDE_WIDTH};
        ID3D11Texture2D *texture=NULL;
        if (SUCCEEDED(ID3D11Device_CreateTexture2D(draw.device,&desc,&init,&texture))) {
            ID3D11Device_CreateShaderResourceView(draw.device,(ID3D11Resource *)texture,NULL,&guide);
            DROP(texture);
        }
        SelectObject(dc,old_font);
        SelectObject(dc,old_bitmap);
    }
    if (en) DeleteObject(en);
    if (zh) DeleteObject(zh);
    if (dib) DeleteObject(dib);
    DeleteDC(dc);
    if (guide) *result_height=height;
    return guide;
}

static void create_guide_sampler(void) {
    D3D11_SAMPLER_DESC sampler={.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR,.AddressU=D3D11_TEXTURE_ADDRESS_CLAMP,
        .AddressV=D3D11_TEXTURE_ADDRESS_CLAMP,.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP,
        .MaxAnisotropy=1,.ComparisonFunc=D3D11_COMPARISON_ALWAYS,.MaxLOD=D3D11_FLOAT32_MAX};
    ID3D11Device_CreateSamplerState(draw.device,&sampler,&draw.guide_sampler);
}

static BOOL create_resources(IDXGISwapChain *chain) {
    if (draw.state) return TRUE;
    if (init_attempted) return FALSE;
    init_attempted=TRUE;
    ID3D11Device1 *device1 = NULL;
    ID3D11DeviceContext *context = NULL;
    if (failed(IDXGISwapChain_GetDevice(chain,&IID_ID3D11Device,(void **)&draw.device), "GetDevice")) return FALSE;
    if (failed(ID3D11Device_QueryInterface(draw.device,&IID_ID3D11Device1,(void **)&device1), "Query Device1")) return FALSE;
    ID3D11Device_GetImmediateContext(draw.device,&context);
    if (!context || failed(ID3D11DeviceContext_QueryInterface(context,&IID_ID3D11DeviceContext1,(void **)&draw.context), "Query Context1")) {
        DROP(context);
        DROP(device1);
        return FALSE;
    }
    DROP(context);
    D3D_FEATURE_LEVEL level = ID3D11Device_GetFeatureLevel(draw.device);
    if (level > D3D_FEATURE_LEVEL_11_1) level = D3D_FEATURE_LEVEL_11_1;
    UINT flags = (ID3D11Device_GetCreationFlags(draw.device) & D3D11_CREATE_DEVICE_SINGLETHREADED)
        ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    ID3DDeviceContextState *state = NULL;
    HRESULT result = ID3D11Device1_CreateDeviceContextState(device1,flags,&level,1,D3D11_SDK_VERSION,
                                                           &IID_ID3D11Device,NULL,&state);
    DROP(device1);
    if (failed(result, "CreateDeviceContextState")) return FALSE;

    D3D11_BUFFER_DESC cb={.ByteWidth=sizeof(Parameters),.Usage=D3D11_USAGE_DEFAULT,.BindFlags=D3D11_BIND_CONSTANT_BUFFER};
    D3D11_RASTERIZER_DESC rs={.FillMode=D3D11_FILL_SOLID,.CullMode=D3D11_CULL_NONE,.DepthClipEnable=TRUE};
    D3D11_BLEND_DESC bs={0};
    bs.RenderTarget[0]=(D3D11_RENDER_TARGET_BLEND_DESC){TRUE,D3D11_BLEND_SRC_ALPHA,D3D11_BLEND_INV_SRC_ALPHA,D3D11_BLEND_OP_ADD,
        D3D11_BLEND_ONE,D3D11_BLEND_INV_SRC_ALPHA,D3D11_BLEND_OP_ADD,D3D11_COLOR_WRITE_ENABLE_ALL};
    ID3DBlob *vs=NULL,*ps=NULL;
    BOOL okay = SUCCEEDED(compile_shader("markerVS","vs_4_0",&vs))
        && SUCCEEDED(compile_shader("markerPS","ps_4_0",&ps))
        && SUCCEEDED(ID3D11Device_CreateVertexShader(draw.device,ID3D10Blob_GetBufferPointer(vs),
            ID3D10Blob_GetBufferSize(vs),NULL,&draw.vs))
        && SUCCEEDED(ID3D11Device_CreatePixelShader(draw.device,ID3D10Blob_GetBufferPointer(ps),
            ID3D10Blob_GetBufferSize(ps),NULL,&draw.ps))
        && SUCCEEDED(ID3D11Device_CreateBuffer(draw.device,&cb,NULL,&draw.constant))
        && SUCCEEDED(ID3D11Device_CreateRasterizerState(draw.device,&rs,&draw.raster))
        && SUCCEEDED(ID3D11Device_CreateBlendState(draw.device,&bs,&draw.blend));
    DROP(vs);
    DROP(ps);
    if (!okay) {
        DROP(state);
        return FALSE;
    }
    create_guide_sampler();
    draw.state=state;
    return TRUE;
}

static void draw_sprite(ID3D11DeviceContext *ctx, Parameters *params) {
    ID3D11DeviceContext_UpdateSubresource(ctx,(ID3D11Resource *)draw.constant,0,NULL,params,0,0);
    ID3D11DeviceContext_Draw(ctx,3,0);
}

static void draw_detail(ID3D11DeviceContext *ctx, float width, float height,
                        ID3D11ShaderResourceView *view, float aspect) {
    if (!draw.guide_sampler) return;
    float size=fminf(.328f*height,.27f*width), scale=height/840.f;
    float margin=14.f*scale, half=size*.5f;
    Parameters params={.viewport={width,height,scale,0},
        .mouse={width-margin-half,height-margin-half,half/scale+2.f,0.f},
        .mode={size/scale,4.f,0.f,aspect}};
    ID3D11DeviceContext_PSSetShaderResources(ctx,0,1,&view);
    ID3D11DeviceContext_PSSetSamplers(ctx,0,1,&draw.guide_sampler);
    draw_sprite(ctx,&params);
}

bool native_marker_draw(void *swap_chain,const TouchOverlay *overlay) {
    bool any=overlay->marker || overlay->help || overlay->score_opacity>0.f || overlay->detail;
    for (int i=0;i<TOUCH_HEART_COUNT;i++) any=any || overlay->hearts[i].active;
    if (!any) return false;
    IDXGISwapChain *chain=swap_chain;
    if (!chain || !create_resources(chain)) return false;
    ID3D11Texture2D *backbuffer=NULL;
    if (FAILED(IDXGISwapChain_GetBuffer(chain,0,&IID_ID3D11Texture2D,(void **)&backbuffer))) return false;
    ID3D11RenderTargetView *target=NULL;
    HRESULT hr=ID3D11Device_CreateRenderTargetView(draw.device,(ID3D11Resource *)backbuffer,NULL,&target);
    if (FAILED(hr)) {
        DROP(backbuffer);
        return false;
    }
    D3D11_TEXTURE2D_DESC image;
    ID3D11Texture2D_GetDesc(backbuffer,&image);
    float w=(float)image.Width, h=(float)image.Height;
    Parameters params={.viewport={w,h,h/840.f,0}};
    ID3D11DeviceContext *ctx=(ID3D11DeviceContext *)draw.context;
    ID3DDeviceContextState *saved=NULL;
    ID3D11DeviceContext1_SwapDeviceContextState(draw.context,draw.state,&saved);
    D3D11_VIEWPORT viewport={0,0,w,h,0,1};
    ID3D11DeviceContext_RSSetViewports(ctx,1,&viewport);
    ID3D11DeviceContext_RSSetState(ctx,draw.raster);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx,D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetConstantBuffers(ctx,0,1,&draw.constant);
    ID3D11DeviceContext_PSSetConstantBuffers(ctx,0,1,&draw.constant);
    ID3D11DeviceContext_OMSetBlendState(ctx,draw.blend,NULL,0xffffffff);
    ID3D11DeviceContext_OMSetRenderTargets(ctx,1,&target,NULL);
    ID3D11DeviceContext_VSSetShader(ctx,draw.vs,NULL,0);
    ID3D11DeviceContext_PSSetShader(ctx,draw.ps,NULL,0);
    if (overlay->detail) draw_detail(ctx,w,h,overlay->detail,overlay->detail_aspect);
    int index=overlay->pv?4:overlay->torso_help+2*overlay->skirt_help;
    if (overlay->help && (!draw.guide[index] || draw.guide_pose[index]!=overlay->pose_label)) {
        ID3D11ShaderResourceView *updated=create_guide(overlay,&draw.guide_height[index]);
        if (updated) {
            DROP(draw.guide[index]);
            draw.guide[index]=updated;
            draw.guide_pose[index]=overlay->pose_label;
        }
    }
    ID3D11ShaderResourceView *guide=draw.guide[index];
    if (overlay->help && guide && draw.guide_sampler) {
        float height=(float)draw.guide_height[index];
        float scale=params.viewport[2];
        params.mouse[0]=(18.f+GUIDE_WIDTH*.5f)*scale;
        params.mouse[1]=h-(17.f+height*.5f)*scale;
        params.mouse[2]=GUIDE_WIDTH*.5f+3.f;
        params.mode[0]=GUIDE_WIDTH; params.mode[1]=3.f; params.mode[3]=height;
        ID3D11DeviceContext_PSSetShaderResources(ctx,0,1,&guide);
        ID3D11DeviceContext_PSSetSamplers(ctx,0,1,&draw.guide_sampler);
        draw_sprite(ctx,&params);
        params.mode[1]=0.f;
    }
    if (overlay->marker) {
        params.mouse[0]=overlay->x*w; params.mouse[1]=overlay->y*h;
        params.mouse[2]=23.f; params.mouse[3]=overlay->gesture!=GESTURE_NONE;
        params.mode[0]=(float)overlay->gesture;
        draw_sprite(ctx,&params);
    }
    for (int i=0;i<TOUCH_HEART_COUNT;i++) {
        const TouchHeart *heart=&overlay->hearts[i];
        if (!heart->active) continue;
        params.mouse[0]=(heart->x+heart->drift*heart->age)*w;
        params.mouse[1]=(heart->y-.064f*heart->age)*h;
        params.mouse[2]=21.f; params.mouse[3]=heart->age;
        params.mode[1]=1.f;
        params.mode[2]=fminf(1.f,heart->age*10.f)*fminf(1.f,(1.1f-heart->age)*3.2f);
        draw_sprite(ctx,&params);
    }
    if (overlay->score_opacity>0.f) {
        params.mouse[0]=w-52.f*h/840.f; params.mouse[1]=35.f*h/840.f;
        params.mouse[2]=42.f; params.mode[1]=2.f;
        params.mode[0]=overlay->affinity_lost;
        params.mode[2]=overlay->score_opacity; params.mode[3]=(float)overlay->affinity;
        draw_sprite(ctx,&params);
    }
    ID3D11DeviceContext_ClearState(ctx);
    ID3D11DeviceContext1_SwapDeviceContextState(draw.context,saved,NULL);
    DROP(saved);
    DROP(target);
    DROP(backbuffer);
    return true;
}
