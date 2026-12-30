/*
 * (2026-12-23) The present's scaling and the frame's passes after a resolution change in the F2 menu: the images they read
 * are destroyed, and a new view may get a destroyed one's handle. No set may go on naming the old one. No GPU: the few Vulkan
 * calls are the test's own. Built and run by test_vk_postfx_views_win.py; with an argument vk_postfx_views_gone is not called
 * (what the game did before) and the checks must fail. Exit 0 = ok.
 * Also (the last part of main): a step of the dynamic resolution with a temporal upscaler, two frames on the GPU: the set that the
 * frame before reads keeps that frame's pictures (motion vectors, reactive mask).
 * And the last pass straight into the window's picture (PS3_VK_DIRECT_OUT): only when it fills the window, the picture's
 * change of layout in front of it, and no view left of a swapchain that is gone.
 */
#include "../vk_postfx.c"

void ps3_problem(const char* kind, const char* fmt, ...) { (void)kind; (void)fmt; }
int  vk_image_ahead_take(VkFormat f, uint32_t w, uint32_t h, VkImageUsageFlags u, VkImage* i, VkDeviceMemory* m, VkImageView* v)
{ (void)f; (void)w; (void)h; (void)u; (void)i; (void)m; (void)v; return 0; }
void vk_image_ahead_note(VkFormat f, uint32_t w, uint32_t h, VkImageUsageFlags u, int made) { (void)f; (void)w; (void)h; (void)u; (void)made; }

/* a view's handle is a number below 64; it lives as image s_live[handle], 0 = destroyed */
static unsigned s_live[64], s_serial; static int t_bad, t_binds;
static struct { VkDescriptorSet set; unsigned view, serial, used; } s_w[64]; static unsigned t_frame = 100;   /* used: the frame that bound it last */ static int s_nw;
#define CHECK(c, ...) do { if (!(c)) { t_bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static VkImageView view_new(void)           /* the lowest free one: a driver's allocator does the same */
{
    for (unsigned k = 1; k < 64; k++) if (!s_live[k]) { s_live[k] = ++s_serial; return (VkImageView)(uintptr_t)k; }
    abort();
}
static void view_free(VkImageView v) { s_live[(uintptr_t)v] = 0; }

static uintptr_t t_next = 0x5000;
static VkResult VKAPI_PTR t_image(VkDevice d, const VkImageCreateInfo* i, const VkAllocationCallbacks* a, VkImage* o) { (void)d; (void)i; (void)a; *o = (VkImage)++t_next; return VK_SUCCESS; }
static void VKAPI_PTR t_req(VkDevice d, VkImage i, VkMemoryRequirements* r) { (void)d; (void)i; r->size = 256; r->alignment = 256; r->memoryTypeBits = 1; }
static VkResult VKAPI_PTR t_alloc(VkDevice d, const VkMemoryAllocateInfo* i, const VkAllocationCallbacks* a, VkDeviceMemory* o) { (void)d; (void)i; (void)a; *o = (VkDeviceMemory)++t_next; return VK_SUCCESS; }
static VkResult VKAPI_PTR t_bind(VkDevice d, VkImage i, VkDeviceMemory m, VkDeviceSize o) { (void)d; (void)i; (void)m; (void)o; return VK_SUCCESS; }
static VkResult VKAPI_PTR t_view(VkDevice d, const VkImageViewCreateInfo* i, const VkAllocationCallbacks* a, VkImageView* o) { (void)d; (void)i; (void)a; *o = view_new(); return VK_SUCCESS; }
static void VKAPI_PTR t_dview(VkDevice d, VkImageView v, const VkAllocationCallbacks* a) { (void)d; (void)a; view_free(v); }
static void VKAPI_PTR t_dimage(VkDevice d, VkImage v, const VkAllocationCallbacks* a) { (void)d; (void)v; (void)a; }
static void VKAPI_PTR t_free(VkDevice d, VkDeviceMemory v, const VkAllocationCallbacks* a) { (void)d; (void)v; (void)a; }
static VkResult VKAPI_PTR t_fb(VkDevice d, const VkFramebufferCreateInfo* i, const VkAllocationCallbacks* a, VkFramebuffer* o) { (void)d; (void)i; (void)a; *o = (VkFramebuffer)++t_next; return VK_SUCCESS; }
static VkImageView t_win_view; static VkImage t_win_of;   /* the last view made, and its picture */
static VkResult VKAPI_PTR t_view_w(VkDevice d, const VkImageViewCreateInfo* i, const VkAllocationCallbacks* a, VkImageView* o)
{ const VkResult r = t_view(d, i, a, o); if ((uintptr_t)i->image >= 0x900 && (uintptr_t)i->image < 0x940) { t_win_view = *o; t_win_of = i->image; } return r; }
static void VKAPI_PTR t_dfb(VkDevice d, VkFramebuffer v, const VkAllocationCallbacks* a) { (void)d; (void)v; (void)a; }
static VkResult VKAPI_PTR t_idle(VkDevice d) { (void)d; t_frame += 8; return VK_SUCCESS; }   /* nothing is on the GPU any more */
static void VKAPI_PTR t_sets(VkDevice d, uint32_t n, const VkWriteDescriptorSet* w, uint32_t c, const VkCopyDescriptorSet* p)
{
    (void)d; (void)n; (void)c; (void)p;     /* binding 0: the picture a pass reads */
    int k = 0; while (k < s_nw && s_w[k].set != w[0].dstSet) k++;
    if (k == s_nw) s_nw++;
    CHECK(!s_w[k].used || s_w[k].used + 1u < t_frame, "a set of the frame on the GPU is written (view %u, now %u)", s_w[k].view, (unsigned)(uintptr_t)w[0].pImageInfo->imageView);
    s_w[k].set = w[0].dstSet; s_w[k].view = (unsigned)(uintptr_t)w[0].pImageInfo->imageView; s_w[k].serial = s_live[s_w[k].view];
}
static void VKAPI_PTR t_bset(VkCommandBuffer c, VkPipelineBindPoint p, VkPipelineLayout l, uint32_t f, uint32_t n, const VkDescriptorSet* s, uint32_t dn, const uint32_t* dy)
{
    (void)c; (void)p; (void)l; (void)f; (void)n; (void)dn; (void)dy; t_binds++;
    for (int k = 0; k < s_nw; k++) if (s_w[k].set == s[0]) {
        s_w[k].used = t_frame;
        CHECK(s_w[k].serial && s_live[s_w[k].view] == s_w[k].serial, "a pass reads a destroyed picture (view %u: written as %u, now %u)", s_w[k].view, s_w[k].serial, s_live[s_w[k].view]);
        return; }
    CHECK(0, "a set nobody wrote");
}
static VkImage t_taken;                     /* the window's picture made ready for the last pass */
static void VKAPI_PTR t_barrier(VkCommandBuffer c, VkPipelineStageFlags a, VkPipelineStageFlags b, VkDependencyFlags f, uint32_t n, const VkMemoryBarrier* m, uint32_t bn, const VkBufferMemoryBarrier* bm, uint32_t in, const VkImageMemoryBarrier* im)
{
    (void)c; (void)f; (void)n; (void)m; (void)bn; (void)bm;
    for (uint32_t k = 0; k < in; k++) if ((uintptr_t)im[k].image >= 0x900 && (uintptr_t)im[k].image < 0x940) {
        CHECK((a & (VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT)) && (b & (VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT)),
              "the window's picture is not taken behind the acquire's wait");
        CHECK(im[k].oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && im[k].newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && n == 1, "its layout, or no barrier for what the pass reads");
        t_taken = im[k].image;
    }
}
static VkRenderPass t_rp;                   /* the last pass's */
static void VKAPI_PTR t_begin(VkCommandBuffer c, const VkRenderPassBeginInfo* i, VkSubpassContents s) { (void)c; (void)s; t_rp = i->renderPass; }
static void VKAPI_PTR t_end(VkCommandBuffer c) { (void)c; }
static void VKAPI_PTR t_pipe(VkCommandBuffer c, VkPipelineBindPoint p, VkPipeline q) { (void)c; (void)p; (void)q; }
static void VKAPI_PTR t_vp(VkCommandBuffer c, uint32_t f, uint32_t n, const VkViewport* v) { (void)c; (void)f; (void)n; (void)v; }
static void VKAPI_PTR t_sc(VkCommandBuffer c, uint32_t f, uint32_t n, const VkRect2D* v) { (void)c; (void)f; (void)n; (void)v; }
static void VKAPI_PTR t_push(VkCommandBuffer c, VkPipelineLayout l, VkShaderStageFlags s, uint32_t o, uint32_t n, const void* p) { (void)c; (void)l; (void)s; (void)o; (void)n; (void)p; }
static void VKAPI_PTR t_draw(VkCommandBuffer c, uint32_t a, uint32_t b, uint32_t d, uint32_t e) { (void)c; (void)a; (void)b; (void)d; (void)e; }

static void VKAPI_PTR t_disp(VkCommandBuffer c, uint32_t x, uint32_t y, uint32_t z) { (void)c; (void)x; (void)y; (void)z; }

static int old;
static VkImageView disp, lo;                /* the display image's view; the split's input */
/* vk_live_rebuild: both destroyed, the GPU idle, and made anew */
static void change(void)
{
    t_frame += 8;                           /* (the GPU idle) */
    if (!old) vk_postfx_views_gone();
    view_free(disp); view_free(lo);
    disp = view_new(); lo = view_new();
}
static int present(uint32_t w, uint32_t h)
{
    VkImage out = VK_NULL_HANDLE; uint32_t ow = 0, oh = 0;
    return vk_postfx_apply((VkCommandBuffer)(uintptr_t)17, (VkImage)(uintptr_t)18, disp, w, h, 1920, 1080, &out, &ow, &oh);
}
static int split(uint32_t w, uint32_t h)
{
    VkImage out = VK_NULL_HANDLE; uint32_t ow = 0, oh = 0;
    return vk_postfx_apply_split((VkCommandBuffer)(uintptr_t)17, (VkImage)(uintptr_t)19, lo, w, h, 1920, 1080, &out, &ow, &oh);
}
static int window(uint32_t w, uint32_t h, uint32_t ww, uint32_t wh, unsigned img, unsigned idx)
{
    VkImage out = VK_NULL_HANDLE; uint32_t ow = 0, oh = 0;
    t_taken = VK_NULL_HANDLE; t_rp = VK_NULL_HANDLE; t_frame += 8;
    return vk_postfx_apply_window((VkCommandBuffer)(uintptr_t)17, (VkImage)(uintptr_t)18, disp, w, h, ww, wh, (VkImage)(uintptr_t)img, idx, &out, &ow, &oh);
}
static unsigned views(void) { unsigned n = 0; for (unsigned k = 1; k < 64; k++) n += s_live[k] != 0; return n; }

int main(int argc, char** argv)
{
    (void)argv; old = argc > 1;
    qvkCreateImage = t_image; qvkGetImageMemoryRequirements = t_req; qvkAllocateMemory = t_alloc; qvkBindImageMemory = t_bind;
    qvkCreateImageView = t_view; qvkDestroyImageView = t_dview; qvkDestroyImage = t_dimage; qvkFreeMemory = t_free;
    qvkCreateFramebuffer = t_fb; qvkDestroyFramebuffer = t_dfb; qvkDeviceWaitIdle = t_idle; qvkUpdateDescriptorSets = t_sets;
    qvkCmdBindDescriptorSets = t_bset; qvkCmdPipelineBarrier = t_barrier; qvkCmdBeginRenderPass = t_begin; qvkCmdEndRenderPass = t_end;
    qvkCmdBindPipeline = t_pipe; qvkCmdSetViewport = t_vp; qvkCmdSetScissor = t_sc; qvkCmdPushConstants = t_push; qvkCmdDraw = t_draw;
    P.ok = 1; P.dev = (VkDevice)(uintptr_t)16; P.mp.memoryTypeCount = 1; P.mp.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    P.rp_rg8 = P.rp_rgba8 = P.rp_rgba8_clear = (VkRenderPass)(uintptr_t)20;
    for (int k = 0; k < PS_COUNT; k++) P.pipe[k] = (VkPipeline)(uintptr_t)(30 + k);
    for (int k = 0; k < DS_COUNT; k++) P.ds[k] = (VkDescriptorSet)(uintptr_t)(100 + k);
    vk_postfx_set_aa(VK_POSTFX_AA_FXAA);    /* (SMAA's lookup textures are not the matter here) */
    disp = view_new(); lo = view_new();

    /* AA at the composite, the present only scales: 720p in a 1080p window, 1080p (nothing to scale), 720p again */
    vk_postfx_hud_after(1);
    CHECK(present(1280, 720) == 1, "720p is not scaled to the window"); CHECK(present(1280, 720) == 1, "the second frame");
    change(); CHECK(present(1920, 1080) == 0, "1080p is scaled in a 1080p window");
    change(); CHECK(present(1280, 720) == 1, "720p again is not scaled"); CHECK(present(1280, 720) == 1, "its second frame");
    /* the split by FSR 1, another upscaler for a while (it does not come here), FSR 1 again at the same size */
    CHECK(split(1280, 720) == 1, "the split's chain did not run");
    change();
    change(); CHECK(split(1280, 720) == 1, "the split's chain did not run again"); CHECK(split(1280, 720) == 1, "its second frame");
    CHECK(t_binds >= 8, "only %d passes", t_binds);
    /* the ladder of two steps, 1280x720 and 960x540: frame after frame, no wait between them */
    qvkCmdDispatch = t_disp;
    M.tried = M.ok = 1; M.rp_rg16f = (VkRenderPass)(uintptr_t)21; M.mv = (VkPipeline)(uintptr_t)50;
    F2R.tried = 1; F2R.pipe = (VkPipeline)(uintptr_t)51; F2R.bits = 0x80u; F2R.value = 0.6f; F2R.fx = 1.0f;
    for (unsigned k = 0; k < MV_SETS; k++) { M.ds_mv[k] = (VkDescriptorSet)(uintptr_t)(200 + k); F2R.set[k] = (VkDescriptorSet)(uintptr_t)(220 + k); }
    const uint32_t sw[2] = { 1280, 960 }, sh[2] = { 720, 540 };
    const VkImageView in[2] = { view_new(), view_new() }, zv[2] = { view_new(), view_new() }, sv[2] = { view_new(), view_new() };
    vk_postfx_steps(2, sw, sh, in);
    const float pc[28] = { 0 };
    t_frame += 8;
    const int binds = t_binds;
    for (unsigned f = 0; f < 40; f++, t_frame++) {
        const int q = (int)(f / 3u & 1u);
        VkImageView mv = VK_NULL_HANDLE, rv = VK_NULL_HANDLE; VkImage ri = VK_NULL_HANDLE;
        CHECK(!vk_postfx_motion((VkCommandBuffer)(uintptr_t)17, zv[q], VK_NULL_HANDLE, VK_NULL_HANDLE, sw[q], sh[q], pc, 0, &mv) && mv, "no motion vectors");
        CHECK(vk_postfx_reactive((VkCommandBuffer)(uintptr_t)17, sv[q], VK_NULL_HANDLE, sw[q], sh[q], &ri, &rv) && rv, "no mask");
    }
    CHECK(t_binds == binds + 80, "%d passes for 40 frames", t_binds - binds);
    /* the last pass into the window's picture (0x900.. = a swapchain's) */
    vk_postfx_steps(0, NULL, NULL, NULL);
    qvkCreateImageView = t_view_w;
    const VkRenderPass wrp = (VkRenderPass)(uintptr_t)60;
    W.rp = wrp; W.rp_fmt = VK_FORMAT_B8G8R8A8_UNORM;
    for (int k = 0; k < PS_COUNT; k++) W.pipe[k] = (VkPipeline)(uintptr_t)(70 + k);
    CHECK(window(1280, 720, 1920, 1080, 0x900, 0) == 1 && !t_taken, "drawn into a swapchain nobody named");
    vk_postfx_swapchain(VK_FORMAT_B8G8R8A8_UNORM, 1);
    vk_postfx_set("PS3RECOMP_SHARPEN", "0.3");
    for (int after = 0; after < 2; after++) {       /* the whole chain at the present; and only its scale */
        vk_postfx_hud_after(after);
        (void)window(1280, 720, 1920, 1080, 0x900, 0);
        const unsigned nv = views();
        for (unsigned f = 0; f < 6; f++) {
            CHECK(window(1280, 720, 1920, 1080, 0x900 + f % 3u, f % 3u) == 2, "720p in 1080p: not into the window");
            CHECK((uintptr_t)t_taken == 0x900 + f % 3u && t_rp == wrp, "another picture, or not the last pass");
        }
        CHECK(views() == nv + (after ? 0u : 2u), "%u views for three pictures (before: %u)", views(), nv);
    }
    vk_postfx_hud_after(0);
    CHECK(window(1920, 1080, 1920, 1080, 0x901, 1) == 2 && (uintptr_t)t_taken == 0x901, "the same size: not into the window");
    vk_postfx_set("PS3RECOMP_SHARPEN", "0");
    CHECK(window(1920, 1080, 1920, 1080, 0x902, 2) == 2 && (uintptr_t)t_taken == 0x902, "AA alone: not into the window");
    vk_postfx_set("PS3RECOMP_UPSCALE", "bilinear");
    CHECK(window(1280, 720, 1920, 1080, 0x902, 2) == 1 && !t_taken && t_rp != wrp, "a stretched copy is still to come");
    vk_postfx_set("PS3RECOMP_UPSCALE", "fsr");
    const unsigned all = views();
    t_frame += 8; vk_postfx_swapchain(VK_FORMAT_B8G8R8A8_UNORM, 1);     /* the window changed: another swapchain */
    CHECK(views() == all - 3u, "views of the old swapchain are left (%u of %u)", views(), all);
    CHECK(window(1280, 720, 1920, 1080, 0x910, 0) == 2 && (uintptr_t)t_taken == 0x910 && t_win_of == (VkImage)(uintptr_t)0x910, "not into the new swapchain's picture");
    vk_postfx_swapchain(VK_FORMAT_A2B10G10R10_UNORM_PACK32, 1);
    CHECK(window(1280, 720, 1920, 1080, 0x911, 1) == 1 && !t_taken, "drawn in another format");
    vk_postfx_swapchain(VK_FORMAT_UNDEFINED, 0);
    CHECK(window(1280, 720, 1920, 1080, 0x911, 1) == 1 && !t_taken, "drawn without a window");
    printf(t_bad ? "%d checks failed\n" : "ok\n", t_bad);
    return t_bad != 0;
}
