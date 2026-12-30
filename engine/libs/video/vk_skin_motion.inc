/* vk_skin_motion.inc -- (pc/skin) the characters' own motion vectors at the composite (vk_skin_motion.h has the pass).
 * Included by rsx_vulkan_backend.c behind the shared passes; vk_skin_pose.inc remembers the draws.
 *
 * Under the characters' vectors come those of things that move in one piece (vk_mover_motion.h), where the title names them.
 *
 * vk_pmv_render: the pieces drawn into the scene's depth since the camera was set, into an RGBA16F image of the
 * scene's size, cleared to "no character here" (w = 0). vk_motion.inc and vk_smaat.inc read it over the camera's vector.
 * The image only grows and is read by pixel, so a scene whose size changes from frame to frame (dynamic resolution) uses
 * its corner. Nothing here runs without a temporal method.
 *
 * Nothing is made in a drawn frame: vk_pmv_prepare makes the pipeline and the image between two frames, as soon as a
 * temporal method is on, at the largest size the scene can have. A scene larger than that image has the camera's
 * vectors for one frame. */
#include "vk_skin_motion.h"
#include "vk_mover_motion.h"

#define VK_PMV_SETS 8u                 /* more than the frames in flight can hold */
static struct {
    int tried, ok;
    VkDescriptorSetLayout sl;
    VkPipelineLayout pl;
    VkDescriptorPool pool;
    VkDescriptorSet set[VK_PMV_SETS];
    VkRenderPass rp;
    VkPipeline pipe, box;              /* box: a moving thing's */
    vk_image img;
    VkFramebuffer fb;
    int fresh;                         /* the image is not in its layout yet */
    u32 askw, askh, badw, badh;        /* a size a frame had no image for; a size there is no memory for */
    u32 n;
} s_pmr;
static struct { u32 n, n_drawn, n_all, frames; float v[TMOV_MAX][32]; } s_rmv;      /* this picture's, there with its composite */

/* rsx_draw_backend.set_mover */
static void vk_eng_set_mover(void* user, const float v[32])
{
    (void)user;
    if (s_pmr.box && s_rmv.n < TMOV_MAX) memcpy(s_rmv.v[s_rmv.n++], v, sizeof s_rmv.v[0]);
}
static int vk_rmv_wanted(void)
{
    static int on = -1;
    if (on < 0) { const char *c = getenv("PS3_UP_CAMERA"), *e = getenv("PS3_PC_MOVER_MV"); on = c && !strcmp(c, "title") && !(e && *e == '0'); }
    return on;
}
/* is there anything that has vectors of its own? */
static int vk_pmv_any(void) { return s_skb.sl && (s_skb.pose || skm_wanted() || vk_rmv_wanted()); }

static int vk_pmr_init(void)
{
    if (s_pmr.tried) return s_pmr.ok;
    s_pmr.tried = 1;
    if (!rsx_hlsl_to_spirv_available()) return 0;
    VkDescriptorSetLayoutBinding b = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo lci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b };
    if (pvkCreateDescriptorSetLayout(s_vk.device, &lci, NULL, &s_pmr.sl) != VK_SUCCESS) return 0;
    const VkDescriptorSetLayout two[2] = { s_pmr.sl, s_skb.sl };
    VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128 };
    VkPipelineLayoutCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2, .pSetLayouts = two,
                                       .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
    if (pvkCreatePipelineLayout(s_vk.device, &pci, NULL, &s_pmr.pl) != VK_SUCCESS) return 0;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_PMV_SETS };
    VkDescriptorPoolCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = VK_PMV_SETS,
                                       .poolSizeCount = 1, .pPoolSizes = &ps };
    if (pvkCreateDescriptorPool(s_vk.device, &dci, NULL, &s_pmr.pool) != VK_SUCCESS) return 0;
    VkDescriptorSetLayout l[VK_PMV_SETS];
    for (u32 i = 0; i < VK_PMV_SETS; i++) l[i] = s_pmr.sl;
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = s_pmr.pool,
                                        .descriptorSetCount = VK_PMV_SETS, .pSetLayouts = l };
    if (pvkAllocateDescriptorSets(s_vk.device, &dai, s_pmr.set) != VK_SUCCESS) return 0;

    VkAttachmentDescription at = { .format = VK_FORMAT_R16G16B16A16_SFLOAT, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_GENERAL, .finalLayout = VK_IMAGE_LAYOUT_GENERAL };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_GENERAL };
    VkSubpassDescription sub = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ref };
    VkRenderPassCreateInfo rci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &at,
                                   .subpassCount = 1, .pSubpasses = &sub };
    if (pvkCreateRenderPass(s_vk.device, &rci, NULL, &s_pmr.rp) != VK_SUCCESS) return 0;

    VkShaderModule vs = vk_pass_module(kPmvVS, RSX_SHADER_STAGE_VERTEX, "characters' motion (vertex)");
    VkShaderModule fs = vs ? vk_pass_module(kPmvFS, RSX_SHADER_STAGE_FRAGMENT, "characters' motion") : VK_NULL_HANDLE;
    for (int box = 0; box < 2 && vs && fs; box++) {
        VkPipelineShaderStageCreateInfo st[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" } };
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
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xFu };
        VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                   .attachmentCount = 1, .pAttachments = &cba };
        const VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dy = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                                .dynamicStateCount = 2, .pDynamicStates = dyn };
        VkGraphicsPipelineCreateInfo gci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st,
            .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps,
            .pRasterizationState = &ras, .pMultisampleState = &ms, .pColorBlendState = &cb,
            .pDynamicState = &dy, .layout = s_pmr.pl, .renderPass = s_pmr.rp, .subpass = 0 };
        if (pvkCreateGraphicsPipelines(s_vk.device, VK_NULL_HANDLE, 1, &gci, NULL, box ? &s_pmr.box : &s_pmr.pipe) != VK_SUCCESS) *(box ? &s_pmr.box : &s_pmr.pipe) = VK_NULL_HANDLE;
        if (box || !vk_rmv_wanted()) break;
        pvkDestroyShaderModule(s_vk.device, vs, NULL); pvkDestroyShaderModule(s_vk.device, fs, NULL);
        vs = vk_pass_module(kRmvVS, RSX_SHADER_STAGE_VERTEX, "moving things (vertex)");
        fs = vs ? vk_pass_module(kRmvFS, RSX_SHADER_STAGE_FRAGMENT, "moving things") : VK_NULL_HANDLE;
    }
    if (vs) pvkDestroyShaderModule(s_vk.device, vs, NULL);
    if (fs) pvkDestroyShaderModule(s_vk.device, fs, NULL);
    if (!s_pmr.pipe) { VK_LOG("[pc-skin] the characters' motion vectors: no pipeline, the camera's vectors only\n"); return 0; }
    s_pmr.ok = 1;
    VK_LOG("[pc-skin] characters' motion vectors ready (RGBA16F at the scene's size)%s\n", s_pmr.box ? ", those of moving things too" : "");
    return 1;
}

static int vk_pmr_image(u32 w, u32 h)
{
    if (s_pmr.img.img && s_pmr.img.w >= w && s_pmr.img.h >= h) return 0;
    const u32 nw = w > s_pmr.img.w ? w : s_pmr.img.w, nh = h > s_pmr.img.h ? h : s_pmr.img.h;
    if (s_pmr.fb) { vk_batch_retire_fb(s_pmr.fb); s_pmr.fb = VK_NULL_HANDLE; }
    if (s_pmr.img.img) vk_destroy_image(&s_pmr.img);
    memset(&s_pmr.img, 0, sizeof s_pmr.img);
    if (vk_create_image(&s_pmr.img, VK_FORMAT_R16G16B16A16_SFLOAT, nw, nh, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT)) { vk_destroy_image(&s_pmr.img); memset(&s_pmr.img, 0, sizeof s_pmr.img); return -1; }
    s_pmr.fresh = 1;
    s_pmr.fb = vk_pass_framebuffer(s_pmr.rp, &s_pmr.img.view, 1, nw, nh);
    return s_pmr.fb ? 0 : -1;
}
/* a temporal method that reads the vectors is on */
static int vk_pmv_want(void) { return s_aat.on || (s_up.on && (vk_live_jitter_on() || s_cam.dbg > 0 || vk_fg_want())); }
/* At the present, after a change of the settings or of the scene's size was applied (the backend's thread, nothing recorded) */
static void vk_pmv_prepare(void)
{
    if (!vk_pmv_any() || !vk_pmv_want() || !vk_pmr_init()) return;
    u32 w, h;
    vk_drs_max_size(&w, &h);
    const u32 sw = vk_res_px_x(s_vk.width), sh = vk_res_px(s_vk.height);
    if (sw > w) w = sw;
    if (sh > h) h = sh;
    if (s_pmr.askw > w) w = s_pmr.askw;
    if (s_pmr.askh > h) h = s_pmr.askh;
    if ((w == s_pmr.badw && h == s_pmr.badh) || !vk_pmr_image(w, h)) return;
    s_pmr.badw = w; s_pmr.badh = h;
    VK_LOG("[pc-skin] no image of %ux%u for the characters' motion vectors: the camera's only\n", w, h);
}

/* Between vk_begin and the vectors' readers, the scene's writes behind a barrier. depth / dview: the scene's depth
 * target, w x h. 0 = no character moved by itself here (the camera's vectors are all there is). */
static VkImageView vk_pmv_render(u32 depth, VkImageView dview, u32 w, u32 h)
{
    u32 n = s_pmv.n;
    const int fresh = s_skb_fno - s_pmv.fno <= 1u && s_pmv.waits == s_batch_waits;   /* the draws' index buffers are still theirs */
    s_pmv.n = 0; s_pmv.on = 0; s_pmv.cur = 0; s_pmv.stamp++;    /* (on again at the next frame's camera) */
    s_skm_on = 0;                                               /* (nor may the next frame's shadows be taken for this one's people) */
    const u32 things = s_rmv.n;
    s_rmv.n = 0;
    if (!(things || (n && fresh)) || !dview || !s_cam.n_cur || !s_cam.n_prev || s_cam.cur[26] > 0.5f) return VK_NULL_HANDLE;
    u32 any = things;
    if (!fresh) n = 0;
    for (u32 i = 0; i < n && !any; i++) any = s_pmv.d[i].depth == depth && s_pmv.d[i].w == w && s_pmv.d[i].h == h;
    if (!any || !s_pmr.ok) return VK_NULL_HANDLE;
    if (!s_pmr.fb || s_pmr.img.w < w || s_pmr.img.h < h) {       /* (vk_pmv_prepare makes it for the next one) */
        if (w > s_pmr.askw) s_pmr.askw = w;
        if (h > s_pmr.askh) s_pmr.askh = h;
        return VK_NULL_HANDLE;
    }
    if (s_pmr.fresh) { s_pmr.fresh = 0; vk_barrier_image(s_pmr.img.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED); }
    const VkDescriptorSet set = s_pmr.set[s_pmr.n++ % VK_PMV_SETS];
    VkDescriptorImageInfo ii = { s_vk.sampler, dview, VK_IMAGE_LAYOUT_GENERAL };
    VkWriteDescriptorSet wr = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
                                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii };
    pvkUpdateDescriptorSets(s_vk.device, 1, &wr, 0, NULL);
    vk_bb_forget();
    vk_barrier_all();
    VkClearValue clear;
    memset(&clear, 0, sizeof clear);
    VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = s_pmr.rp, .framebuffer = s_pmr.fb,
                                  .renderArea = { { 0, 0 }, { w, h } }, .clearValueCount = 1, .pClearValues = &clear };
    pvkCmdBeginRenderPass(s_vk.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport vp = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
    const VkRect2D sc = { { 0, 0 }, { w, h } };
    pvkCmdSetViewport(s_vk.cmd, 0, 1, &vp);
    pvkCmdSetScissor(s_vk.cmd, 0, 1, &sc);
    const VkDescriptorSet sets[2] = { set, s_skb.set };
    pvkCmdBindDescriptorSets(s_vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s_pmr.pl, 0, 2, sets, 0, NULL);
    if (things) {
        pvkCmdBindPipeline(s_vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s_pmr.box);
        for (u32 i = 0; i < things; i++) {
            float pc[32];
            int r[4];
            if (!vk_rmv_consts(s_cam.cur, s_cam.prev, s_rmv.v[i], w, h, pc, r)) continue;
            const VkRect2D at = { { r[0], r[1] }, { (u32)(r[2] - r[0]), (u32)(r[3] - r[1]) } };
            pvkCmdSetScissor(s_vk.cmd, 0, 1, &at);
            pvkCmdPushConstants(s_vk.cmd, s_pmr.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
            pvkCmdDraw(s_vk.cmd, 3, 1, 0, 0);
            s_rmv.n_drawn++;
        }
        pvkCmdSetScissor(s_vk.cmd, 0, 1, &sc);
        s_rmv.n_all += things;
        if (++s_rmv.frames % 600u == 0u) {
            VK_LOG("[up] vectors of moving things: %.1f a picture (%.1f of them in sight) in the last 600 that had any\n", s_rmv.n_all / 600.0, s_rmv.n_drawn / 600.0);
            s_rmv.n_all = s_rmv.n_drawn = 0;
        }
    }
    if (n) pvkCmdBindPipeline(s_vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s_pmr.pipe);
    VkBuffer ib = VK_NULL_HANDLE;
    float org[3] = { 0, 0, 0 };
    int have = 0;
    for (u32 i = 0; i < n; i++) {
        const vk_pmv_draw* d = &s_pmv.d[i];
        if (d->depth != depth || d->w != w || d->h != h) continue;
        if (!have || memcmp(org, d->org, sizeof org)) {          /* (a character's pieces share it) */
            float pc[32];
            memcpy(org, d->org, sizeof org);
            have = vk_pmv_consts(s_cam.cur, s_cam.prev, org, w, h, pc) ? 1 : -1;
            if (have > 0) pvkCmdPushConstants(s_vk.cmd, s_pmr.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
        }
        if (have < 0) continue;
        if (ib != d->ib) { ib = d->ib; pvkCmdBindIndexBuffer(s_vk.cmd, ib, 0, VK_INDEX_TYPE_UINT32); }
        pvkCmdDrawIndexed(s_vk.cmd, d->count, 1, (u32)(d->io / 4u), 0, d->row);
    }
    pvkCmdEndRenderPass(s_vk.cmd);
    vk_bb_forget();
    vk_barrier_all();
    return s_pmr.img.view;
}
/* a new game frame: its camera is set at its first scene draw (vk_eng_set_camera) */
static void vk_pmv_frame(void)
{
    vk_pmv_end(vk_pmv_want());
}
