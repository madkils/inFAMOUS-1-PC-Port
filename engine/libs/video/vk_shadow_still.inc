/* vk_shadow_still.inc -- still sun-shadow maps on the card (ps3emu/shadow_still.h). Included by rsx_vulkan_backend.c, behind the
 * passes of vk_eng_depth_restore_draw, whose way this is: a triangle over the target whose fragments write a depth.
 *
 * A map is a D32_SFLOAT image of (64 x tiles x scale)^2, in GENERAL as everything here, both written as a depth buffer (store) and
 * read as a texture (lay). Both ways compare LESS_OR_EQUAL against what the target holds, so the nearer depth stays. */
static const char kVkStillFS[] =
"#version 450\n"
"layout(set = 0, binding = 1) uniform sampler2D from;\n"
"layout(push_constant) uniform P { ivec2 off; int wrap; int fill; float a; float b; } p;\n"
"void main() {\n"
"    if (p.fill != 0) { gl_FragDepth = 1.0; return; }\n"
"    ivec2 q = ivec2(gl_FragCoord.xy) + p.off;\n"
"    if (p.wrap != 0) q -= p.wrap * ivec2(greaterThanEqual(q, ivec2(p.wrap)));\n"
"    float d = texelFetch(from, q, 0).r;\n"
"    gl_FragDepth = d < 1.0 ? clamp(d * p.a + p.b, 0.0, 1.0) : 1.0;   /* 1: nothing there; NaN: the same */\n"
"}\n";
typedef struct { int32_t x, y, wrap, fill; float a, b; } vk_shs_push;

enum { SHS_NEARER, SHS_EMPTY, SHS_LAY, SHS_PIPES };      /* into a map, over a map's tiles, into the game's depth buffer */
static struct {
    int tried, ok;
    u32 tiles, scale;                                   /* of all maps; 0 = not known yet */
    VkRenderPass rp[2];                                 /* a map, the game's depth buffer */
    VkPipelineLayout pl;
    VkShaderModule fs;
    VkPipeline pipe[SHS_PIPES];
    vk_image im[SHST_MAPS];
    VkFramebuffer fb[SHST_MAPS];
} s_shs;

static VkPipeline vk_shs_pipeline(VkRenderPass rp, VkCompareOp op)
{
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = s_lp.vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = s_shs.fs, .pName = "main" } };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                  .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                              .viewportCount = 1, .scissorCount = 1 };
    VkPipelineRasterizationStateCreateInfo ras = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                   .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
                                                   .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineDepthStencilStateCreateInfo ds = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
                                                 .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = op };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                            .dynamicStateCount = 2, .pDynamicStates = dyn };
    VkGraphicsPipelineCreateInfo gci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vps, .pRasterizationState = &ras, .pMultisampleState = &ms, .pDepthStencilState = &ds,
        .pColorBlendState = &cb, .pDynamicState = &dy, .layout = s_shs.pl, .renderPass = rp, .subpass = 0 };
    VkPipeline p = VK_NULL_HANDLE;
    return vk_sc_create_pipeline(&gci, &p, 3) == VK_SUCCESS ? p : VK_NULL_HANDLE;
}

static int vk_shs_init(void)
{
    if (s_shs.tried) return s_shs.ok ? 0 : -1;
    s_shs.tried = 1;
    VkFormatProperties fp;
    pvkGetPhysicalDeviceFormatProperties(s_vk.phys, VK_FORMAT_D32_SFLOAT, &fp);
    const VkFormatFeatureFlags want = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((fp.optimalTilingFeatures & want) != want || !vk_eng_depth_copyable() || vk_pass_init()) return -1;
    const int stencil = (VK_DS_ASPECT & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
    for (int k = 0; k < 2; k++) {
        VkAttachmentDescription att = {
            .format = k ? s_vk.depth_format : VK_FORMAT_D32_SFLOAT, .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = k && stencil ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = k && stencil ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_GENERAL, .finalLayout = VK_IMAGE_LAYOUT_GENERAL };
        VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_GENERAL };
        VkSubpassDescription sub = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .pDepthStencilAttachment = &ref };
        VkRenderPassCreateInfo rci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
                                       .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub };
        if (pvkCreateRenderPass(s_vk.device, &rci, NULL, &s_shs.rp[k]) != VK_SUCCESS) { s_shs.rp[k] = VK_NULL_HANDLE; return -1; }
    }
    /* the passes' set layout, so that their ring of sets serves here too */
    VkPushConstantRange pr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(vk_shs_push) };
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                        .pSetLayouts = &s_lp.set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr };
    if (pvkCreatePipelineLayout(s_vk.device, &plci, NULL, &s_shs.pl) != VK_SUCCESS) { s_shs.pl = VK_NULL_HANDLE; return -1; }
    if (!(s_shs.fs = vk_pass_module(kVkStillFS, RSX_SHADER_STAGE_FRAGMENT, "[shstill] depth"))) return -1;
    if (!(s_shs.pipe[SHS_NEARER] = vk_shs_pipeline(s_shs.rp[0], VK_COMPARE_OP_LESS_OR_EQUAL)) ||
        !(s_shs.pipe[SHS_EMPTY] = vk_shs_pipeline(s_shs.rp[0], VK_COMPARE_OP_ALWAYS)) ||
        !(s_shs.pipe[SHS_LAY] = vk_shs_pipeline(s_shs.rp[1], VK_COMPARE_OP_LESS_OR_EQUAL))) return -1;
    s_shs.ok = 1;
    return 0;
}

static void vk_shs_refuse(const char* why)
{
    if (!g_shst.refused) VK_LOG("[shstill] no still shadow maps: %s\n", why);
    __atomic_store_n(&g_shst.refused, 1u, __ATOMIC_RELEASE);
}
static void vk_shs_fault(const char* what)
{
    static u32 said;
    __atomic_add_fetch(&g_shst.faults, 1u, __ATOMIC_RELAXED);
    if (said++ < 16u) VK_LOG("[shstill] a still shadow map was not stored or laid: %s\n", what);
}

/* How big: three maps (two cascades, and one of them in the game's other box size; a third cascade comes on top) in at most a 24th of the card's memory. The
 * smallest that is of use holds the window and a tile on every side. */
static u32 vk_shs_size(u32 scale)
{
    static const u32 sides[] = { 32u, 24u, 20u, 18u };
    const char* e = getenv("PS3_PC_SHADOW_STILL_TILES");
    VkPhysicalDeviceProperties p;
    pvkGetPhysicalDeviceProperties(s_vk.phys, &p);
    u32 mb = vk_vram_device_local_mb();
    if (!mb) mb = 2048u;
    for (u32 i = 0; i < sizeof sides / sizeof sides[0]; i++) {
        const u32 side = SHST_TILE * sides[i] * scale;
        if (side > p.limits.maxImageDimension2D || side > p.limits.maxFramebufferWidth || side > p.limits.maxFramebufferHeight) continue;
        if (e && *e ? (u32)atoi(e) == sides[i] : 3ull * side * side * 4u <= ((unsigned long long)mb << 20) / 24u) return sides[i];
    }
    return 0;
}
static void vk_shs_drop(u32 k)
{
    if (s_shs.fb[k]) vk_batch_retire_fb(s_shs.fb[k]);
    s_shs.fb[k] = VK_NULL_HANDLE;
    if (s_shs.im[k].img) vk_destroy_image(&s_shs.im[k]);
    memset(&s_shs.im[k], 0, sizeof s_shs.im[k]);
}
/* map k, empty when it is new; 0 = it is there */
static int vk_shs_map(u32 k)
{
    if (s_shs.im[k].img) return 0;
    const u32 side = SHST_TILE * s_shs.tiles * s_shs.scale;
    if (vk_create_image(&s_shs.im[k], VK_FORMAT_D32_SFLOAT, side, side, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_DEPTH_BIT) ||
        !(s_shs.fb[k] = vk_pass_framebuffer(s_shs.rp[0], &s_shs.im[k].view, 1, side, side)) || vk_begin()) { vk_shs_drop(k); return -1; }
    vk_barrier_image(s_shs.im[k].img, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED);
    VkClearDepthStencilValue nothing = { 1.0f, 0 };
    VkImageSubresourceRange r = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
    pvkCmdClearDepthStencilImage(s_vk.cmd, s_shs.im[k].img, VK_IMAGE_LAYOUT_GENERAL, &nothing, 1, &r);
    vk_barrier_all();
    VK_LOG("[shstill] still shadow map %u: %u x %u, %u MB of video memory\n", k, side, side, (u32)((u64)side * side * 4u >> 20));
    return 0;
}
/* the maps' size, asked for by the title or because the shadow maps' scale was changed while the game runs */
static int vk_shs_ready(u32 scale)
{
    if (s_shs.tiles && s_shs.scale == scale) return 0;
    if (vk_shs_init()) { vk_shs_refuse("a pass, a format or the shader compiler is missing"); return -1; }
    const u32 t = vk_shs_size(scale);
    if (!t) { vk_shs_refuse("not enough video memory at this shadow map size"); return -1; }
    for (u32 k = 0; k < SHST_MAPS; k++)
        if (s_shs.im[k].img) { vk_shs_drop(k); __atomic_add_fetch(&g_shst.lost[k], 1u, __ATOMIC_RELEASE); }
    s_shs.tiles = t; s_shs.scale = scale;
    __atomic_store_n(&g_shst.tiles, t, __ATOMIC_RELEASE);
    return 0;
}

static void vk_shs_draw(const vk_shs_push* p, int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    if (x1 <= x0 || y1 <= y0) return;
    VkRect2D sc = { { x0, y0 }, { (u32)(x1 - x0), (u32)(y1 - y0) } };
    pvkCmdSetScissor(s_vk.cmd, 0, 1, &sc);
    pvkCmdPushConstants(s_vk.cmd, s_shs.pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof *p, p);
    pvkCmdDraw(s_vk.cmd, 3, 1, 0, 0);
}
static void vk_shs_begin(VkRenderPass rp, VkFramebuffer fb, u32 w, u32 h, VkDescriptorSet set)
{
    vk_barrier_pass(__FILE__, __LINE__);
    VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
                                  .renderArea = { { 0, 0 }, { w, h } } };
    pvkCmdBeginRenderPass(s_vk.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
    pvkCmdSetViewport(s_vk.cmd, 0, 1, &vp);
    pvkCmdBindDescriptorSets(s_vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s_shs.pl, 0, 1, &set, 0, NULL);
}

/* rsx_draw_backend.shadow_still: depth = the game's depth target, scale = pixels a texel of the game's */
static void vk_eng_shadow_still(void* user, u32 depth, u32 scale, const struct shst_cmd* c)
{
    (void)user;
    const int32_t k = (int32_t)scale;
    if (!vk_batch_on()) { vk_shs_refuse("draws are not batched (PS3RECOMP_VK_BATCH=0)"); return; }
    if (vk_shs_ready(scale)) return;
    if (c->map >= SHST_MAPS || vk_shs_map(c->map)) { vk_shs_refuse("no memory for a map"); return; }
    if (c->op == SHST_ASK) return;
    if (c->tiles != s_shs.tiles) { vk_shs_fault("the maps have another size now"); return; }
    vk_eng_obj* z = vk_eng_get(depth, VK_ENG_DEPTH);
    const int32_t win = (int32_t)SHST_WINDOW * k, side = (int32_t)(SHST_TILE * s_shs.tiles) * k;
    if (!z || z->scaled || !z->im.view || (c->op == SHST_STORE && !z->zv.view) || z->w < (u32)win || z->h < (u32)win) { vk_shs_fault("the depth buffer"); return; }
    if (c->u < 0 || c->v < 0 || c->u * k >= side || c->v * k >= side) { vk_shs_fault("the place in the map"); return; }
    if (s_batch.recording && s_batch.zrgba_pending >= (int)VK_ZRGBA_SETS) vk_batch_flush();
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (c->op == SHST_LAY && !(fb = vk_pass_framebuffer(s_shs.rp[1], &z->im.view, 1, z->w, z->h))) { vk_shs_fault("no framebuffer"); return; }
    if (vk_begin()) { if (fb) pvkDestroyFramebuffer(s_vk.device, fb, NULL); vk_shs_fault("no command buffer"); return; }
    const VkDescriptorSet set = s_lp.zset[(u32)s_batch.zrgba_pending];
    const vk_image* m = &s_shs.im[c->map];
    if (vk_onebar()) vk_barrier_all();                  /* one for both pictures and the pass: the three that follow stay out */
    vk_barrier_image(m->img, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_GENERAL);
    vk_barrier_image(z->im.img, VK_DS_ASPECT, VK_IMAGE_LAYOUT_GENERAL);
    vk_shs_push p = { 0, 0, 0, 0, c->a, c->b };

    if (c->op == SHST_LAY) {
        vk_pass_write_set(set, &s_lp.ssao_ubo, m->view, VK_NULL_HANDLE, VK_NULL_HANDLE);
        vk_shs_begin(s_shs.rp[1], fb, z->w, z->h, set);
        pvkCmdBindPipeline(s_vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s_shs.pipe[SHS_LAY]);
        p.x = c->u * k; p.y = c->v * k; p.wrap = side;
        const int32_t x0 = (c->x0 > 0 ? c->x0 : 0) * k, x1 = c->x1 * k < win ? c->x1 * k : win;
        const int32_t y0 = (c->y0 > 0 ? c->y0 : 0) * k, y1 = c->y1 * k < win ? c->y1 * k : win;
        vk_shs_draw(&p, x0, y0, x1, y1);
        if (x1 > x0 && y1 > y0) vk_zw_note(depth, &(VkRect2D){ { x0, y0 }, { (u32)(x1 - x0), (u32)(y1 - y0) } });
        z->zres = 0;                                    /* [res] a shadow map's own pixels (PS3_VK_ZRES) */
        s_pz.lay++; s_pz.lay_part += x1 > x0 && y1 > y0 ? (double)(x1 - x0) * (double)(y1 - y0) / ((double)win * win) : 0.0;
        pvkCmdEndRenderPass(s_vk.cmd);
        vk_batch_retire_fb(fb);
    } else {
        /* (PS3RECOMP_VK_LOOP_COPY=2: depth is read in the read-only layout, as in vk_eng_depth_snapshot_pass) */
        vk_pass_write_set_l(set, &s_lp.ssao_ubo, z->zv.view, VK_NULL_HANDLE, VK_NULL_HANDLE,
                            s_loop.ro ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL);
        if (s_loop.ro) vk_loop_ro(z->im.img, 1);
        vk_shs_begin(s_shs.rp[0], s_shs.fb[c->map], (u32)side, (u32)side, set);
        /* the tiles that are made anew, in runs along a row */
        const int32_t t = (int32_t)SHST_TILE * k;
        p.fill = 1;
        for (u32 y = 0, bound = 0; y < s_shs.tiles; y++)
            for (u32 x = 0; x < s_shs.tiles; x++) {
                if (!(c->anew[y] >> x & 1u)) continue;
                u32 e = x + 1u;
                while (e < s_shs.tiles && (c->anew[y] >> e & 1u)) e++;
                if (!bound) { bound = 1; pvkCmdBindPipeline(s_vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s_shs.pipe[SHS_EMPTY]); }
                vk_shs_draw(&p, (int32_t)x * t, (int32_t)y * t, (int32_t)e * t, (int32_t)(y + 1u) * t);
                x = e;
            }
        p.fill = 0;
        /* the window's part, in up to four pieces: the map goes on at its other side */
        pvkCmdBindPipeline(s_vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s_shs.pipe[SHS_NEARER]);
        const int32_t x0 = (c->x0 > 0 ? c->x0 : 0) * k, x1 = c->x1 * k < win ? c->x1 * k : win;
        const int32_t y0 = (c->y0 > 0 ? c->y0 : 0) * k, y1 = c->y1 * k < win ? c->y1 * k : win;
        for (int32_t j = 0; j < 2; j++)
            for (int32_t i = 0; i < 2; i++) {
                const int32_t ox = c->u * k - i * side, oy = c->v * k - j * side;       /* window -> map */
                const int32_t ax = x0 + ox > 0 ? x0 + ox : 0, bx = x1 + ox < side ? x1 + ox : side;
                const int32_t ay = y0 + oy > 0 ? y0 + oy : 0, by = y1 + oy < side ? y1 + oy : side;
                p.x = -ox; p.y = -oy;
                vk_shs_draw(&p, ax, ay, bx, by);
            }
        pvkCmdEndRenderPass(s_vk.cmd);
        if (s_loop.ro) vk_loop_ro(z->im.img, 0);
    }
    s_batch.zrgba_pending++;
    vk_barrier_all();
    __atomic_add_fetch(c->op == SHST_LAY ? &g_shst.laid : &g_shst.stored, 1u, __ATOMIC_RELAXED);
}

static void vk_shs_shutdown(void)
{
    const VkDevice d = s_vk.device;
    for (u32 k = 0; k < SHST_MAPS; k++) {
        if (s_shs.fb[k]) pvkDestroyFramebuffer(d, s_shs.fb[k], NULL);
        if (s_shs.im[k].img) vk_destroy_image(&s_shs.im[k]);
    }
    for (u32 k = 0; k < SHS_PIPES; k++) if (s_shs.pipe[k]) pvkDestroyPipeline(d, s_shs.pipe[k], NULL);
    for (u32 k = 0; k < 2u; k++) if (s_shs.rp[k]) pvkDestroyRenderPass(d, s_shs.rp[k], NULL);
    if (s_shs.pl) pvkDestroyPipelineLayout(d, s_shs.pl, NULL);
    if (s_shs.fs) pvkDestroyShaderModule(d, s_shs.fs, NULL);
    memset(&s_shs, 0, sizeof s_shs);
}
