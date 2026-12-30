/* [up] AMD FSR upscaling through AMD's FSR API (FidelityFX SDK 2.4.0, deps/fidelityfx-sdk-2.4.0), Vulkan.
 *
 * The temporal FSR choice ("FSR 3.1" in F2 > Graphics > Upscaler, PS3RECOMP_UPSCALER=fsr3). AMD's signed
 * amd_fidelityfx_loader_vk.dll + amd_fidelityfx_upscaler_vk.dll (beside the exe; rebuild_win.py copies them,
 * licence: deps/fidelityfx-sdk-2.4.0/Kits/FidelityFX/docs/license.md) give the newest provider for this GPU:
 * FSR 3.1.6 on any GPU, FSR 4.1 (machine-learned) on the AMD cards that have it. Loaded at run time
 * (LoadLibrary, AMD's recommended way): without the DLLs, or off Windows, the port's own FSR 2.2.1 dispatcher
 * (vk_fsr2.inc) runs instead, then FSR 1.
 *
 * Inputs are FSR 2's and DLSS's (vk_upscale.inc): the composite's colour at the internal size (RGBA8, the
 * game's gamma-encoded LDR colour: FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE), the scene depth (D32S8 or D32,
 * not inverted, finite), camera motion vectors in render pixels without jitter (motionVectorScale 1, 1), the
 * reactive mask (characters + particles), the jitter in render pixels, the camera's near/far/vertical fov.
 * All images stay in GENERAL (AMD's UNORDERED_ACCESS state); the output is a storage image at the window's
 * size. Guide: Kits/FidelityFX/docs/getting-started/ffx-api.md, techniques/super-resolution-upscaler.md.
 *
 * AMD's Vulkan backend uses fp16 and wave64 shader variants whenever the GPU offers them, so the device is
 * made with shaderFloat16 and subgroupSizeControl on when FSR may run (vk_ffxup_device_features, the backend). */
#define VK_NO_PROTOTYPES
#include "vk_ffxup.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
extern "C" int vk_postfx_upscaler(void);   /* vk_postfx.c */

#if defined(PS3RECOMP_FFXUP) && defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ffx_api.h>
#include <ffx_api_types.h>
#include <vk/ffx_api_vk.h>
#include <ffx_upscale.h>
#include <ffx_framegeneration.h>
#include <vk/ffx_api_framegeneration_vk.h>

#define FFX_LOG(...) do { fprintf(stderr, "[RSX vulkan] [fsr3] " __VA_ARGS__); } while (0)

static struct {
    int tried, ok, failed;
    HMODULE dll;
    PfnFfxCreateContext create;
    PfnFfxDestroyContext destroy;
    PfnFfxQuery query;
    PfnFfxDispatch dispatch;
    PfnFfxConfigure configure;
    VkDevice dev;
    VkPhysicalDevice phys;
    PFN_vkGetDeviceProcAddr gdpa;
    ffxContext ctx;
    unsigned rw, rh, dw, dh;
    int sizes;                         /* made for a size that changes */
    unsigned n, nmsg;
    char version[64];
} F;

static wchar_t s_dir[1024];

static const wchar_t* ffx_exe_dir(void)
{
    if (!s_dir[0]) {
        DWORD n = GetModuleFileNameW(NULL, s_dir, (DWORD)(sizeof s_dir / sizeof s_dir[0]));
        if (n == 0 || n >= sizeof s_dir / sizeof s_dir[0]) { s_dir[0] = 0; return s_dir; }
        for (wchar_t* p = s_dir + wcslen(s_dir); p > s_dir; p--)
            if (p[-1] == L'\\' || p[-1] == L'/') { p[-1] = 0; break; }
    }
    return s_dir;
}
static int ffx_file(const wchar_t* name)
{
    wchar_t p[1100];
    swprintf(p, sizeof p / sizeof p[0], L"%ls\\%ls", ffx_exe_dir(), name);
    const DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* AMD's DLLs beside the exe and not switched off (PS3RECOMP_FFX=0): asked before the device is made */
extern "C" int vk_ffxup_wanted(void)
{
    static int w = -1;
    if (w < 0) {
        const char* e = getenv("PS3RECOMP_FFX");
        w = !(e && *e == '0') && ffx_file(L"amd_fidelityfx_loader_vk.dll") && ffx_file(L"amd_fidelityfx_upscaler_vk.dll");
        if (!w && !(e && *e == '0'))
            FFX_LOG("amd_fidelityfx_loader_vk.dll / amd_fidelityfx_upscaler_vk.dll not beside the exe (%ls): FSR 3.1 off, FSR 2.2 instead\n",
                    ffx_exe_dir());
    }
    return w;
}

static void ffx_msg(uint32_t type, const wchar_t* msg)
{
    if (!msg || F.nmsg >= 40u) return;
    F.nmsg++;
    fprintf(stderr, "[RSX vulkan] [fsr3] amd %s: %ls\n", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", msg);
}

extern "C" int vk_ffxup_init(VkPhysicalDevice phys, VkDevice dev, PFN_vkGetDeviceProcAddr gdpa)
{
    if (F.tried) return F.ok;
    F.tried = 1;
    if (!vk_ffxup_wanted()) return 0;
    wchar_t p[1100];
    swprintf(p, sizeof p / sizeof p[0], L"%ls\\amd_fidelityfx_loader_vk.dll", ffx_exe_dir());
    F.dll = LoadLibraryW(p);
    if (!F.dll) { FFX_LOG("could not load %ls (error %lu)\n", p, (unsigned long)GetLastError()); return 0; }
    F.create = (PfnFfxCreateContext)(void*)GetProcAddress(F.dll, "ffxCreateContext");
    F.destroy = (PfnFfxDestroyContext)(void*)GetProcAddress(F.dll, "ffxDestroyContext");
    F.query = (PfnFfxQuery)(void*)GetProcAddress(F.dll, "ffxQuery");
    F.dispatch = (PfnFfxDispatch)(void*)GetProcAddress(F.dll, "ffxDispatch");
    F.configure = (PfnFfxConfigure)(void*)GetProcAddress(F.dll, "ffxConfigure");
    if (!F.create || !F.destroy || !F.query || !F.dispatch) { FFX_LOG("the loader DLL lacks the FSR API entry points\n"); return 0; }
    F.phys = phys; F.dev = dev; F.gdpa = gdpa;
    /* the versions this GPU + driver + DLLs offer (newest first) */
    {
        VkDeviceContext dc = { dev, phys, gdpa };
        uint64_t count = 8, ids[8] = { 0 };
        const char* names[8] = { 0 };
        ffxQueryDescGetVersions q;
        memset(&q, 0, sizeof q);
        q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        q.device = &dc;
        q.outputCount = &count;
        q.versionIds = ids;
        q.versionNames = names;
        const ffxReturnCode_t r = F.query(NULL, &q.header);
        char list[256] = "";
        for (uint64_t i = 0; r == FFX_API_RETURN_OK && i < count && i < 8; i++) {
            const size_t l = strlen(list);
            snprintf(list + l, sizeof list - l, "%s%s", i ? ", " : "", names[i] ? names[i] : "?");
        }
        FFX_LOG("AMD FSR API loaded; upscalers here: %s (query %u)\n", list[0] ? list : "none listed", (unsigned)r);
    }
    F.ok = 1;
    return 1;
}

extern "C" const char* vk_ffxup_version(void) { return F.version[0] ? F.version : NULL; }
extern "C" int vk_ffxup_ready(void) { return F.ok && !F.failed; }

static FfxApiResource ffx_res(const vk_dlss_image* im, uint32_t usage)
{
    FfxApiResource r;
    memset(&r, 0, sizeof r);
    r.resource = (void*)im->image;
    r.state = FFX_API_RESOURCE_STATE_UNORDERED_ACCESS;   /* VK_IMAGE_LAYOUT_GENERAL */
    r.description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
    r.description.format = ffxApiGetSurfaceFormatVK(im->format);
    r.description.width = im->w;
    r.description.height = im->h;
    r.description.depth = 1;
    r.description.mipCount = 1;
    r.description.flags = FFX_API_RESOURCE_FLAGS_NONE;
    r.description.usage = usage;
    return r;
}

static uint32_t g_max_w, g_max_h;      /* [drs] the largest render size that will come (0 = the input's) */
extern "C" void vk_ffxup_set_max(uint32_t w, uint32_t h) { g_max_w = w; g_max_h = h; }

/* What AMD lets an application change in the running upscaler (ffx_upscale.h, FfxApiConfigureUpscaleKey), under short names:
 * velocity (1): 0 = bright pixels steadier; reactive (1): a factor on our mask; shading (1): more = quicker to believe that a surface has
 * changed its colour, so less of a thin thing's old surroundings stays; added (0.333): how fast a history grows again where the mask or
 * something uncovered took it away; disocclusion (-0.333). */
static const struct { const char* name; uint64_t key; } kDial[] = {
    { "velocity", FFX_API_CONFIGURE_UPSCALE_KEY_FVELOCITYFACTOR }, { "reactive", FFX_API_CONFIGURE_UPSCALE_KEY_FREACTIVENESSSCALE },
    { "shading", FFX_API_CONFIGURE_UPSCALE_KEY_FSHADINGCHANGESCALE }, { "added", FFX_API_CONFIGURE_UPSCALE_KEY_FACCUMULATIONADDEDPERFRAME },
    { "disocclusion", FFX_API_CONFIGURE_UPSCALE_KEY_FMINDISOCCLUSIONACCUMULATION } };
#define DIALS (sizeof kDial / sizeof kDial[0])
static struct { int set; float v; } s_dial[DIALS];
static void ffx_dial(size_t i)
{
    if (!F.ctx || !F.configure) return;
    ffxConfigureDescUpscaleKeyValue c;
    memset(&c, 0, sizeof c);
    c.header.type = FFX_API_CONFIGURE_DESC_TYPE_UPSCALE_KEYVALUE;
    c.key = kDial[i].key;
    c.ptr = s_dial[i].set ? &s_dial[i].v : NULL;            /* (no value: AMD's own) */
    const ffxReturnCode_t r = F.configure(&F.ctx, &c.header);
    if (r != FFX_API_RETURN_OK) FFX_LOG("AMD's library does not take \"%s\" (%u)\n", kDial[i].name, (unsigned)r);
    else if (s_dial[i].set) FFX_LOG("%s = %g\n", kDial[i].name, (double)s_dial[i].v);
}
extern "C" int vk_ffxup_tune(const char* name, float v)
{
    for (size_t i = 0; i < DIALS; i++) {
        if (strcmp(name, kDial[i].name)) continue;
        const int set = v >= -9.0f;
        if (set == s_dial[i].set && (!set || v == s_dial[i].v)) return 1;
        s_dial[i].set = set; s_dial[i].v = v;
        ffx_dial(i);
        return 1;
    }
    return 0;
}
static void ffx_dials(void)                            /* a new context: what was asked for, once also from PS3RECOMP_FFX_TUNE */
{
    static int read;
    if (!read) {
        read = 1;
        const char* e = getenv("PS3RECOMP_FFX_TUNE");
        while (e && *e) {
            char name[24]; float v; int used = 0;
            if (sscanf(e, "%23[a-z]=%f%n", name, &v, &used) != 2) { FFX_LOG("PS3RECOMP_FFX_TUNE: <name>=<value>[,...], not \"%s\"\n", e); break; }
            int known = 0;
            for (size_t i = 0; i < DIALS; i++) if (!strcmp(name, kDial[i].name)) { known = 1; s_dial[i].set = 1; s_dial[i].v = v; }
            if (!known) FFX_LOG("PS3RECOMP_FFX_TUNE: there is no \"%s\"\n", name);
            e += used; if (*e == ',') e++;
        }
    }
    for (size_t i = 0; i < DIALS; i++) if (s_dial[i].set) ffx_dial(i);
}

static void ffx_release(void)
{
    if (F.ctx) { F.destroy(&F.ctx, NULL); F.ctx = NULL; }
}

extern "C" int vk_ffxup_evaluate(VkCommandBuffer cmd, const vk_dlss_image* color, const vk_dlss_image* depth,
                                 const vk_dlss_image* mv, const vk_dlss_image* react, const vk_dlss_image* out,
                                 float jx, float jy, int reset, float frame_ms, float cam_near, float cam_far, float fov_y)
{
    if (!F.ok || F.failed || !color || !depth || !mv || !out) return 0;
    if (depth->format != VK_FORMAT_D32_SFLOAT && depth->format != VK_FORMAT_D32_SFLOAT_S8_UINT) {
        FFX_LOG("scene depth format %d is not a 32-bit float one: FSR 3.1 off, FSR 2.2 instead\n", (int)depth->format);
        F.failed = 1; return 0;
    }
    static int linear = -1;
    static float metre = 1.0f;             /* PS3_UP_METER=<the game's units in a metre> (the title says it): FSR 3 keeps distances as metres in 16 bits */
    if (linear < 0) { const char* e = getenv("PS3RECOMP_FFX_LINEAR"); linear = e && *e == '1';
                      e = getenv("PS3_UP_METER"); const double u = e && *e ? atof(e) : 0.0; if (u > 0.0) metre = (float)(1.0 / u); }
    const uint32_t mw = g_max_w > color->w ? g_max_w : color->w, mh = g_max_h > color->h ? g_max_h : color->h;
    const int sizes = g_max_w != 0u;       /* the dynamic size is on: the picture's size changes without a new context */
    if (!F.ctx || F.sizes != sizes || F.rw != mw || F.rh != mh || F.dw != out->w || F.dh != out->h) {
        ffx_release();
        VkDeviceContext dc = { F.dev, F.phys, F.gdpa };
        ffxCreateContextDescUpscaleVersion ver;
        memset(&ver, 0, sizeof ver);
        ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
        ver.version = FFX_UPSCALER_VERSION;
        ffxCreateBackendVKDesc be;
        memset(&be, 0, sizeof be);
        be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        be.header.pNext = &ver.header;
        be.deviceContext = dc;
        ffxCreateContextDescUpscale cd;
        memset(&cd, 0, sizeof cd);
        cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        cd.header.pNext = &be.header;
        cd.flags = linear ? 0u : (uint32_t)FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;   /* LDR, depth not inverted, finite */
        if (sizes) cd.flags |= (uint32_t)FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
        cd.maxRenderSize.width = mw; cd.maxRenderSize.height = mh;
        cd.maxUpscaleSize.width = out->w; cd.maxUpscaleSize.height = out->h;
        cd.fpMessage = ffx_msg;
        const ffxReturnCode_t r = F.create(&F.ctx, &cd.header, NULL);
        if (r != FFX_API_RETURN_OK || !F.ctx) {
            FFX_LOG("context creation failed (%u): FSR 2.2 instead\n", (unsigned)r);
            F.ctx = NULL; F.failed = 1; return 0;
        }
        F.sizes = sizes; F.rw = mw; F.rh = mh; F.dw = out->w; F.dh = out->h;
        ffxQueryGetProviderVersion pv;
        memset(&pv, 0, sizeof pv);
        pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        if (F.query(&F.ctx, &pv.header) == FFX_API_RETURN_OK && pv.versionName)
            snprintf(F.version, sizeof F.version, "%s", pv.versionName);
        FFX_LOG("context %ux%u -> %ux%u, provider %s (id 0x%llX)%s\n", F.rw, F.rh, F.dw, F.dh,
                F.version[0] ? F.version : "?", (unsigned long long)pv.versionId,
                linear ? ", colour as linear (PS3RECOMP_FFX_LINEAR=1)" : "");
        ffx_dials();
        reset = 1;
    }
    ffxDispatchDescUpscale d;
    memset(&d, 0, sizeof d);
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList = (void*)cmd;
    d.color = ffx_res(color, FFX_API_RESOURCE_USAGE_READ_ONLY);
    d.depth = ffx_res(depth, FFX_API_RESOURCE_USAGE_DEPTHTARGET |
                             (depth->format == VK_FORMAT_D32_SFLOAT_S8_UINT ? FFX_API_RESOURCE_USAGE_STENCILTARGET : 0));
    d.motionVectors = ffx_res(mv, FFX_API_RESOURCE_USAGE_READ_ONLY);
    if (react) d.reactive = ffx_res(react, FFX_API_RESOURCE_USAGE_READ_ONLY);
    d.output = ffx_res(out, FFX_API_RESOURCE_USAGE_UAV);
    d.jitterOffset.x = jx; d.jitterOffset.y = jy;
    d.motionVectorScale.x = 1.0f; d.motionVectorScale.y = 1.0f;   /* render pixels */
    d.renderSize.width = color->w; d.renderSize.height = color->h;
    d.upscaleSize.width = out->w; d.upscaleSize.height = out->h;
    d.enableSharpening = true;
    d.sharpness = 0.6f;
    { const char* e = getenv("PS3RECOMP_FFX_SHARPNESS"); if (e && *e) { d.sharpness = (float)atof(e); d.enableSharpening = d.sharpness > 0.0f; } }
    d.frameTimeDelta = frame_ms > 0.0f ? frame_ms : 16.7f;
    d.preExposure = 1.0f;
    d.reset = reset ? true : false;
    d.cameraNear = cam_near > 0.0f ? cam_near : 0.1f;
    d.cameraFar = cam_far > d.cameraNear ? cam_far : 10000.0f;
    d.cameraFovAngleVertical = fov_y > 0.0f ? fov_y : 1.0f;
    d.viewSpaceToMetersFactor = metre;
    d.flags = linear ? 0u : (uint32_t)FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
    const ffxReturnCode_t r = F.dispatch(&F.ctx, &d.header);
    if (r != FFX_API_RETURN_OK) {
        if (F.n++ < 4u) FFX_LOG("dispatch failed (%u)\n", (unsigned)r);
        return 0;
    }
    if (F.n++ == 0u) FFX_LOG("first frame (%s)\n", F.version[0] ? F.version : "?");
    return 1;
}

/* ---- [fg] frame generation ------------------------------------------------------------------------------------
 * Threads: prepare runs on the RSX thread with the recording worker drained (vk_up_direct); configure and the
 * present run on the worker, behind the frame's own commands. The generated frame is recorded inside AMD's
 * vkQueuePresentKHR (fg_generate) and submitted on the game's queue. */
#define FG_LOG(...) do { fprintf(stderr, "[RSX vulkan] [fg] " __VA_ARGS__); } while (0)
static struct {
    ffxContext sc_ctx, fg_ctx;
    VkSwapchainKHR sc;
    PFN_vkDestroySwapchainFFXAPI destroy_sc;
    PFN_getLastPresentCountFFXAPI count;
    uint32_t w, h, rw, rh, bbfmt;
    uint64_t id;               /* the frame being recorded */
    volatile int prepared, reset;
    int enabled, failed;
    FfxApiResource hudless;
    unsigned nerr, real, off;
    uint64_t shown0; ULONGLONG t0;
    uint64_t shown1; ULONGLONG t1; volatile double fps;   /* the HUD's number, twice a second */
} G;

extern "C" int vk_fg_possible(void)
{
    static int p = -1;
    if (p < 0) p = vk_ffxup_wanted() && ffx_file(L"amd_fidelityfx_framegeneration_vk.dll");
    return p;
}
extern "C" int vk_fg_active(void) { return G.sc_ctx != NULL; }
extern "C" double vk_fg_shown_fps(void) { return G.sc_ctx && G.enabled ? G.fps : 0.0; }

/* One lock per queue, for AMD's library and for us. Its wait for the presents returns once the present queue's
 * semaphore is signalled, which its presenter does BEFORE vkQueuePresentKHR (its own comment: "this should be
 * signaled after present, but this cannot be done in Vulkan"): the vkQueueWaitIdle / vkDeviceWaitIdle that follow
 * then met that present on the same VkQueue, which Vulkan forbids -- the GPU was lost now and then at a change of
 * mode (validation: UNASSIGNED-Threading-MultipleThreads-Write). The library calls the loader's functions through
 * its import table, so these four are replaced there, in memory. */
static struct { int on; VkQueue q[4]; CRITICAL_SECTION cs[4];
                PFN_vkQueueSubmit submit; PFN_vkQueuePresentKHR present; PFN_vkQueueWaitIdle qwait; PFN_vkDeviceWaitIdle dwait; } QL;
static CRITICAL_SECTION* ql_of(VkQueue q)
{
    for (int i = 0; i < 4; i++) if (QL.q[i] == q) return &QL.cs[i];
    return NULL;
}
static void ql_all(int in) { for (int i = 0; i < 4; i++) { if (in) EnterCriticalSection(&QL.cs[i]); else LeaveCriticalSection(&QL.cs[3 - i]); } }
static VKAPI_ATTR VkResult VKAPI_CALL ql_submit(VkQueue q, uint32_t n, const VkSubmitInfo* s, VkFence f)
{
    CRITICAL_SECTION* c = ql_of(q);
    if (c) EnterCriticalSection(c);
    const VkResult r = QL.submit(q, n, s, f);
    if (c) LeaveCriticalSection(c);
    return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL ql_present(VkQueue q, const VkPresentInfoKHR* p)
{
    CRITICAL_SECTION* c = ql_of(q);
    if (c) EnterCriticalSection(c);
    const VkResult r = QL.present(q, p);
    if (c) LeaveCriticalSection(c);
    return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL ql_qwait(VkQueue q)
{
    CRITICAL_SECTION* c = ql_of(q);
    if (c) EnterCriticalSection(c);
    const VkResult r = QL.qwait(q);
    if (c) LeaveCriticalSection(c);
    return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL ql_dwait(VkDevice d) { ql_all(1); const VkResult r = QL.dwait(d); ql_all(0); return r; }
extern "C" VkResult vk_fg_idle(VkDevice d, PFN_vkDeviceWaitIdle real)
{
    if (!QL.on) return real(d);
    ql_all(1); const VkResult r = real(d); ql_all(0);
    return r;
}
static int ql_install(const VkQueue q[4])
{
    if (QL.on) return 1;
    HMODULE m = GetModuleHandleW(L"amd_fidelityfx_framegeneration_vk.dll");
    if (!m) return 0;
    BYTE* b = (BYTE*)m;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew);
    const IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd.VirtualAddress) return 0;
    struct { const char* name; void* mine; void** real; ULONGLONG* slot; } w[4] = {
        { "vkQueueSubmit", (void*)ql_submit, (void**)&QL.submit, NULL }, { "vkQueuePresentKHR", (void*)ql_present, (void**)&QL.present, NULL },
        { "vkQueueWaitIdle", (void*)ql_qwait, (void**)&QL.qwait, NULL }, { "vkDeviceWaitIdle", (void*)ql_dwait, (void**)&QL.dwait, NULL } };
    for (const IMAGE_IMPORT_DESCRIPTOR* d = (const IMAGE_IMPORT_DESCRIPTOR*)(b + dd.VirtualAddress); d->Name; d++) {
        if (_stricmp((const char*)(b + d->Name), "vulkan-1.dll") || !d->OriginalFirstThunk) continue;
        const ULONGLONG* nm = (const ULONGLONG*)(b + d->OriginalFirstThunk);
        ULONGLONG* at = (ULONGLONG*)(b + d->FirstThunk);
        for (; *nm; nm++, at++) {
            if (*nm & IMAGE_ORDINAL_FLAG64) continue;
            const char* n = (const char*)((const IMAGE_IMPORT_BY_NAME*)(b + *nm))->Name;
            for (int i = 0; i < 4; i++) if (!strcmp(n, w[i].name)) w[i].slot = at;
        }
    }
    for (int i = 0; i < 4; i++) if (!w[i].slot) return 0;
    for (int i = 0; i < 4; i++) { QL.q[i] = q[i]; InitializeCriticalSection(&QL.cs[i]); *w[i].real = (void*)*w[i].slot; }
    for (int i = 0; i < 4; i++) {
        DWORD old;
        if (!VirtualProtect(w[i].slot, 8, PAGE_READWRITE, &old)) {      /* all or none */
            while (i-- > 0) if (VirtualProtect(w[i].slot, 8, PAGE_READWRITE, &old)) { *w[i].slot = (ULONGLONG)*w[i].real; VirtualProtect(w[i].slot, 8, old, &old); }
            return 0;
        }
        InterlockedExchange64((volatile LONG64*)w[i].slot, (LONG64)w[i].mine);
        VirtualProtect(w[i].slot, 8, old, &old);
    }
    QL.on = 1;
    return 1;
}

uint32_t g_fg_async_family = 0xFFFFFFFFu;
extern "C" int vk_fg_async(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("PS3RECOMP_FG_ASYNC"); on = e && *e ? atoi(e) : 0;
                  FG_LOG("generation beside the drawing (PS3RECOMP_FG_ASYNC): %d\n", on); }
    return on;
}
static ffxReturnCode_t fg_generate(ffxDispatchDescFrameGeneration* p, void* user)
{
    (void)user;
    if (G.reset) { p->reset = true; G.reset = 0; }
    const ffxReturnCode_t r = F.dispatch(&G.fg_ctx, &p->header);
    if (r != FFX_API_RETURN_OK && G.nerr++ < 8u) FG_LOG("the generation dispatch failed (%u)\n", (unsigned)r);
    return r;
}

extern "C" void vk_fg_wait(void)
{
    if (!G.sc_ctx) return;
    ffxDispatchDescFrameGenerationSwapChainWaitForPresentsVK d;
    memset(&d, 0, sizeof d);
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_FGSWAPCHAIN_WAIT_FOR_PRESENTS_VK;
    F.dispatch(&G.sc_ctx, &d.header);
}

static void fg_config(int on)
{
    ffxConfigureDescFrameGeneration c;
    memset(&c, 0, sizeof c);
    c.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    c.swapChain = (void*)G.sc;
    c.frameGenerationCallback = fg_generate;
    c.frameGenerationEnabled = on != 0;
    c.allowAsyncWorkloads = vk_fg_async() != 0;
    if (on) c.HUDLessColor = G.hudless;
    static int dbg = -1;
    if (dbg < 0) { const char* e = getenv("PS3RECOMP_FRAMEGEN_DEBUG"); dbg = e ? atoi(e) : 0; }
    c.flags = dbg == 1 ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_VIEW : dbg == 2 ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_TEAR_LINES : 0;
    c.onlyPresentGenerated = dbg == 3;
    c.generationRect.width = (int32_t)G.w; c.generationRect.height = (int32_t)G.h;
    c.frameID = G.id;
    const ffxReturnCode_t r = F.configure(&G.fg_ctx, &c.header);
    if (r != FFX_API_RETURN_OK && G.nerr++ < 8u) FG_LOG("configure failed (%u)\n", (unsigned)r);
    G.enabled = on;
}

extern "C" void vk_fg_destroy(void)
{
    if (!G.sc_ctx) return;
    if (G.fg_ctx) { if (G.enabled) fg_config(0); }
    vk_fg_wait();
    if (G.fg_ctx) F.destroy(&G.fg_ctx, NULL);
    F.destroy(&G.sc_ctx, NULL);
    if (G.destroy_sc && G.sc) G.destroy_sc(F.dev, G.sc, NULL, NULL);
    const int failed = G.failed;
    memset(&G, 0, sizeof G);
    G.failed = failed;
}

extern "C" int vk_fg_create(const VkSwapchainCreateInfoKHR* ci, const VkQueue q[4], uint32_t family, vk_fg_swapchain* out)
{
    if (!F.ok || !F.configure || G.failed || G.sc_ctx) return 0;
    ffxCreateContextDescFrameGenerationSwapChainVersionVK ver;
    memset(&ver, 0, sizeof ver);
    ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_VK;
    ver.version = FFX_FRAMEGENERATION_SWAPCHAIN_VK_VERSION;
    ffxCreateContextDescFrameGenerationSwapChainVK d;
    memset(&d, 0, sizeof d);
    d.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK;
    d.header.pNext = &ver.header;
    d.physicalDevice = F.phys; d.device = F.dev;
    VkSwapchainKHR sc = VK_NULL_HANDLE;
    d.swapchain = &sc;
    d.createInfo = *ci;
    d.createInfo.oldSwapchain = VK_NULL_HANDLE;
    d.gameQueue.queue = q[0]; d.gameQueue.familyIndex = family;
    d.asyncComputeQueue.queue = q[3]; d.asyncComputeQueue.familyIndex = g_fg_async_family != 0xFFFFFFFFu ? g_fg_async_family : family;
    d.presentQueue.queue = q[1]; d.presentQueue.familyIndex = family;
    d.imageAcquireQueue.queue = q[2]; d.imageAcquireQueue.familyIndex = family;
    ffxReturnCode_t r = F.create(&G.sc_ctx, &d.header, NULL);
    if (r != FFX_API_RETURN_OK || !G.sc_ctx || !sc) {
        FG_LOG("AMD's swapchain could not be made (%u): frame generation off\n", (unsigned)r);
        if (G.sc_ctx) F.destroy(&G.sc_ctx, NULL);
        G.sc_ctx = NULL; G.failed = 1; return 0;
    }
    G.sc = sc;
    if (!ql_install(q)) {                          /* without it a change of mode can lose the GPU */
        FG_LOG("the queue locks could not be put in: frame generation off\n");
        ffxQueryDescSwapchainReplacementFunctionsVK f0;
        memset(&f0, 0, sizeof f0);
        f0.header.type = FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK;
        F.query(&G.sc_ctx, &f0.header);
        G.destroy_sc = f0.pOutDestroySwapchainFFXAPI;
        vk_fg_destroy(); G.failed = 1; return 0;
    }
    ffxQueryDescSwapchainReplacementFunctionsVK f;
    memset(&f, 0, sizeof f);
    f.header.type = FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK;
    r = F.query(&G.sc_ctx, &f.header);
    G.destroy_sc = f.pOutDestroySwapchainFFXAPI;
    G.count = f.pOutGetLastPresentCountFFXAPI;
    G.w = ci->imageExtent.width; G.h = ci->imageExtent.height;
    G.bbfmt = ffxApiGetSurfaceFormatVK(ci->imageFormat);
    if (r != FFX_API_RETURN_OK || !f.pOutGetSwapchainImagesKHR || !f.pOutAcquireNextImageKHR || !f.pOutQueuePresentKHR) {
        FG_LOG("AMD's swapchain gave no functions (%u): frame generation off\n", (unsigned)r);
        vk_fg_destroy(); G.failed = 1; return 0;
    }
    /* AMD's presenter thread spins on the clock between presents (~half a core on a 6-core CPU, 2026-12-27). Let it sleep and
     * spin only the last timer ticks. PS3RECOMP_FG_SLEEP=1: on; default off (no fps gain proven). */
    {
        const char* e = getenv("PS3RECOMP_FG_SLEEP");
        const int on = e && e[0] == '1';
        ffxReturnCode_t tr = FFX_API_RETURN_OK;
        if (on) {
            FfxApiSwapchainFramePacingTuning tu;
            memset(&tu, 0, sizeof tu);
            tu.safetyMarginInMs = 0.1f; tu.varianceFactor = 0.1f; tu.allowHybridSpin = true; tu.hybridSpinTime = 2;
            tu.allowWaitForSingleObjectOnFence = true;
            ffxConfigureDescFrameGenerationSwapChainKeyValueVK kv;
            memset(&kv, 0, sizeof kv);
            kv.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_KEYVALUE_VK;
            kv.key = FFX_API_CONFIGURE_FG_SWAPCHAIN_KEY_FRAMEPACINGTUNING;
            kv.ptr = &tu;
            tr = F.configure(&G.sc_ctx, &kv.header);
        }
        FG_LOG("presenter thread: %s\n", !on ? "spins (AMD's default)" : tr == FFX_API_RETURN_OK ? "sleeps between presents" : "tuning refused, spins");
    }
    out->sc = sc; out->images = f.pOutGetSwapchainImagesKHR;
    out->acquire = f.pOutAcquireNextImageKHR; out->present = f.pOutQueuePresentKHR;
    FG_LOG("AMD's frame generation swapchain: %ux%u\n", G.w, G.h);
    return 1;
}

static int fg_context(uint32_t rw, uint32_t rh, uint32_t hlfmt)
{
    if (G.fg_ctx && G.rw == rw && G.rh == rh) return 1;
    if (G.fg_ctx) { if (G.enabled) fg_config(0); vk_fg_wait(); F.destroy(&G.fg_ctx, NULL); G.fg_ctx = NULL; }
    VkDeviceContext dc = { F.dev, F.phys, F.gdpa };
    ffxCreateContextDescFrameGenerationVersion ver;
    memset(&ver, 0, sizeof ver);
    ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
    ver.version = FFX_FRAMEGENERATION_VERSION;
    ffxCreateContextDescFrameGenerationHudless hl;
    memset(&hl, 0, sizeof hl);
    hl.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_HUDLESS;
    hl.header.pNext = &ver.header;
    hl.hudlessBackBufferFormat = hlfmt;
    ffxCreateBackendVKDesc be;
    memset(&be, 0, sizeof be);
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    be.header.pNext = &hl.header;
    be.deviceContext = dc;
    ffxCreateContextDescFrameGeneration d;
    memset(&d, 0, sizeof d);
    d.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    d.header.pNext = &be.header;
    d.flags = 0;                       /* LDR, depth not inverted, finite, vectors at the render size, no jitter in them */
    d.displaySize.width = G.w; d.displaySize.height = G.h;
    d.maxRenderSize.width = rw; d.maxRenderSize.height = rh;
    d.backBufferFormat = G.bbfmt;
    const ffxReturnCode_t r = F.create(&G.fg_ctx, &d.header, NULL);
    if (r != FFX_API_RETURN_OK || !G.fg_ctx) {
        FG_LOG("the generation context could not be made (%u): off\n", (unsigned)r);
        G.fg_ctx = NULL; G.failed = 1; return 0;
    }
    G.rw = rw; G.rh = rh;
    ffxQueryGetProviderVersion pv;
    memset(&pv, 0, sizeof pv);
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    F.query(&G.fg_ctx, &pv.header);
    FG_LOG("on: %ux%u scene, %ux%u shown, provider %s\n", rw, rh, G.w, G.h, pv.versionName ? pv.versionName : "?");
    return 1;
}

extern "C" int vk_fg_prepare(VkCommandBuffer cmd, const vk_dlss_image* depth, const vk_dlss_image* mv, const vk_dlss_image* hudless,
                             float jx, float jy, int reset, float ms, float cam_near, float cam_far, float fov_y, const float pose[12])
{
    if (!G.sc_ctx || G.failed || hudless->w != G.w || hudless->h != G.h) return 0;
    /* [drs] made for the largest size that comes: a step of the dynamic size makes no new context */
    if (!fg_context(g_max_w > depth->w ? g_max_w : depth->w, g_max_h > depth->h ? g_max_h : depth->h, ffxApiGetSurfaceFormatVK(hudless->format))) return 0;
    ffxDispatchDescFrameGenerationPrepareV2 d;
    memset(&d, 0, sizeof d);
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
    d.frameID = ++G.id;
    d.commandList = (void*)cmd;
    d.renderSize.width = depth->w; d.renderSize.height = depth->h;
    d.jitterOffset.x = jx; d.jitterOffset.y = jy;
    d.motionVectorScale.x = 1.0f; d.motionVectorScale.y = 1.0f;
    d.frameTimeDelta = ms;
    d.reset = reset != 0;
    d.cameraNear = cam_near; d.cameraFar = cam_far;
    d.cameraFovAngleVertical = fov_y;
    d.viewSpaceToMetersFactor = 0.01f;
    d.depth = ffx_res(depth, FFX_API_RESOURCE_USAGE_DEPTHTARGET |
                             (depth->format == VK_FORMAT_D32_SFLOAT_S8_UINT ? FFX_API_RESOURCE_USAGE_STENCILTARGET : 0));
    d.motionVectors = ffx_res(mv, FFX_API_RESOURCE_USAGE_READ_ONLY);
    memcpy(d.cameraPosition, pose, 12); memcpy(d.cameraUp, pose + 3, 12);
    memcpy(d.cameraRight, pose + 6, 12); memcpy(d.cameraForward, pose + 9, 12);
    const ffxReturnCode_t r = F.dispatch(&G.fg_ctx, &d.header);
    if (r != FFX_API_RETURN_OK) {
        if (G.nerr++ < 8u) FG_LOG("prepare failed (%u)\n", (unsigned)r);
        return 0;
    }
    G.hudless = ffx_res(hudless, FFX_API_RESOURCE_USAGE_READ_ONLY);
    if (reset) G.reset = 1;
    G.prepared = 1;
    return 1;
}

extern "C" void vk_fg_configure(void)
{
    if (!G.sc_ctx) return;
    const int on = G.prepared && G.fg_ctx;     /* a frame without a scene (menu, movie, loading): shown as it is */
    G.prepared = 0;
    if (G.fg_ctx && (on || G.enabled)) { if (on && !G.enabled) G.reset = 1; fg_config(on); }
    G.real++; if (!on) G.off++;
    const ULONGLONG now = GetTickCount64();
    if (!G.t1) { G.t1 = now; G.shown1 = G.count ? G.count(G.sc) : 0; }
    else if (now - G.t1 >= 500u) {
        const uint64_t s = G.count ? G.count(G.sc) : 0;
        G.fps = on ? (double)(s - G.shown1) * 1000.0 / (double)(now - G.t1) : 0.0;
        G.t1 = now; G.shown1 = s;
    }
    if (!G.t0) { G.t0 = now; G.shown0 = G.count ? G.count(G.sc) : 0; G.real = G.off = 0; }
    else if (now - G.t0 >= 5000u) {
        const uint64_t s = G.count ? G.count(G.sc) : 0;
        const double k = 1000.0 / (double)(now - G.t0);
        FG_LOG("game %.1f fps, shown %.1f fps (%u of %u frames without generation)\n",
               G.real * k, (double)(s - G.shown0) * k, G.off, G.real);
        G.t0 = now; G.shown0 = s; G.real = G.off = 0;
    }
}

extern "C" void vk_ffxup_shutdown(void)
{
    vk_fg_destroy();
    ffx_release();
    if (F.dll) FreeLibrary(F.dll);
    memset(&F, 0, sizeof F);
}

#else   /* built without the SDK, or not Windows: FSR 2.2.1 (vk_fsr2.inc) is the temporal FSR */
extern "C" int vk_ffxup_wanted(void) { return 0; }
extern "C" int vk_ffxup_init(VkPhysicalDevice p, VkDevice d, PFN_vkGetDeviceProcAddr g) { (void)p; (void)d; (void)g; return 0; }
extern "C" int vk_ffxup_ready(void) { return 0; }
extern "C" const char* vk_ffxup_version(void) { return NULL; }
extern "C" int vk_ffxup_evaluate(VkCommandBuffer c, const vk_dlss_image* a, const vk_dlss_image* z, const vk_dlss_image* m,
                                 const vk_dlss_image* k, const vk_dlss_image* o, float x, float y, int r, float f,
                                 float n, float fa, float fv)
{ (void)c; (void)a; (void)z; (void)m; (void)k; (void)o; (void)x; (void)y; (void)r; (void)f; (void)n; (void)fa; (void)fv; return 0; }
extern "C" void vk_ffxup_shutdown(void) {}
extern "C" void vk_ffxup_set_max(uint32_t w, uint32_t h) { (void)w; (void)h; }
extern "C" int vk_ffxup_tune(const char* name, float v) { (void)name; (void)v; return 0; }
uint32_t g_fg_async_family = 0xFFFFFFFFu;
extern "C" int vk_fg_async(void) { return 0; }
extern "C" int vk_fg_possible(void) { return 0; }
extern "C" int vk_fg_create(const VkSwapchainCreateInfoKHR* c, const VkQueue q[4], uint32_t f, vk_fg_swapchain* o) { (void)c; (void)q; (void)f; (void)o; return 0; }
extern "C" void vk_fg_destroy(void) {}
extern "C" VkResult vk_fg_idle(VkDevice d, PFN_vkDeviceWaitIdle real) { return real(d); }
extern "C" void vk_fg_wait(void) {}
extern "C" int vk_fg_active(void) { return 0; }
extern "C" int vk_fg_prepare(VkCommandBuffer c, const vk_dlss_image* d, const vk_dlss_image* m, const vk_dlss_image* h, float x, float y,
                             int r, float ms, float n, float f, float v, const float p[12])
{ (void)c; (void)d; (void)m; (void)h; (void)x; (void)y; (void)r; (void)ms; (void)n; (void)f; (void)v; (void)p; return 0; }
extern "C" void vk_fg_configure(void) {}
extern "C" double vk_fg_shown_fps(void) { return 0.0; }
#endif
