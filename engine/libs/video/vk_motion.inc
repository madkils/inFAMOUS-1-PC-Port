/* [up] Camera motion vectors (upscale.md section 8 step 3), included at the end of
 * vk_postfx.c. One full-screen pass at the internal size: each pixel's depth back
 * to the camera's clip space, through R = inverse(VP_now) * VP_prev (row-vector
 * form, the game's GL clip space), to where it was last frame; out: the screen
 * delta in internal pixels (previous - current, both without this frame's jitter)
 * in an RG16F image. Camera motion only: a moving object gets the camera's vector
 * (the temporal upscalers' reactive mask covers those later); a character drawn
 * from its poses has its own (vk_skin_motion.h), taken over here.
 *
 * PS3RECOMP_UP_MV_DEBUG=1 (a check, not a feature): the frame shown is replaced by
 * red = |now - last frame moved by the vectors| x 4 and green = |now - last frame
 * unmoved| x 4 (luma). Right vectors: red stays dark on still scenery while the
 * camera moves and green shows its edges. =2: the vectors themselves (0.5 = none,
 * 1/8 per pixel). =3: the depth the pass reads, as bands (red = log2 of 1 / (1 - d),
 * green = d): one flat colour means a cleared depth and camera-turn-only vectors.
 *
 * Push constants (MvPC, 128 bytes):
 *   R      the reprojection, row-major as C writes it (GLSL reads it as R^T, so
 *          R_glsl * v is the row-vector product v * R)
 *   S      (sx, sy, sz, oz): the viewport epilogue's scales and z offset (xf[0],
 *          xf[1], xf[2], xf[6]): host NDC = GL NDC * S + offset
 *   O      (ox, oy) now, (ox, oy) last frame, both without jitter (xf[4], xf[5])
 *   J      this frame's jitter in host NDC; w: > 0.5 = check =3, 0.25 = ownTex is there
 *   sz     (w, h, 1/w, 1/h)
 */
static const char kMvVS[] =
    "#version 450\n"
    "void main() {\n" VK_PFX_TRI "}\n";
#define VK_MV_PC \
    "layout(push_constant) uniform MvPC { mat4 R; vec4 S; vec4 O; vec4 J; vec4 sz; } pc;\n"
static const char kMvFS[] =
    "#version 450\n" VK_MV_PC
    "layout(set = 0, binding = 0) uniform sampler2D depthTex;\n"
    "layout(set = 0, binding = 1) uniform sampler2D ownTex;\n"
    "layout(location = 0) out vec4 o;\n"
    "void main() {\n"
    "    vec2 px = gl_FragCoord.xy;\n"
    "    if (pc.J.w > 0.125 && pc.J.w < 0.5) { vec4 c = texelFetch(ownTex, ivec2(px), 0); if (c.w > 0.5) { o = vec4(c.xy, 0.0, 1.0); return; } }\n"   /* (pc/skin) */
    "    float d = texelFetch(depthTex, ivec2(px), 0).r;\n"
    "    if (pc.J.w > 0.5) { float v = 1.0 / max(1.0 - d, 1e-6); o = vec4(fract(log2(v)) * 8.0 - 4.0, clamp(d * 8.0 - 4.0, -4.0, 4.0), 0.0, 1.0); return; }\n"   /* =3: depth bands */
    "    vec2 un = px * pc.sz.zw * 2.0 - 1.0 - pc.J.xy;\n"
    "    vec3 g = vec3((un - pc.O.xy) / pc.S.xy, (d - pc.S.w) / pc.S.z);\n"
    "    vec4 p = pc.R * vec4(g, 1.0);\n"
    "    if (p.w <= 1e-6) { o = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
    "    vec2 prev = (p.xy / p.w) * pc.S.xy + pc.O.zw;\n"
    "    o = vec4((prev - un) * 0.5 * pc.sz.xy, 0.0, 1.0);\n"
    "}\n";
static const char kMvDbgFS[] =
    "#version 450\n" VK_MV_PC
    "layout(set = 0, binding = 0) uniform sampler2D curTex;\n"
    "layout(set = 0, binding = 1) uniform sampler2D prevTex;\n"
    "layout(set = 0, binding = 2) uniform sampler2D mvTex;\n"
    "layout(location = 0) out vec4 o;\n"
    "float L(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
    "void main() {\n"
    "    ivec2 ip = ivec2(gl_FragCoord.xy);\n"
    "    vec3 c = texelFetch(curTex, ip, 0).rgb;\n"
    "    vec2 mv = texelFetch(mvTex, ip, 0).xy;\n"
    "    if (pc.J.z > 0.5) { o = vec4(clamp(0.5 + mv / 8.0, 0.0, 1.0), 0.0, 1.0); return; }   /* =2: the vectors, 0.5 = none, 1/8 per pixel */\n"
    "    vec3 w =textureLod(prevTex, (gl_FragCoord.xy + mv) * pc.sz.zw, 0.0).rgb;\n"
    "    vec3 u = texelFetch(prevTex, ip, 0).rgb;\n"
    "    o = vec4(min(abs(L(c) - L(w)) * 4.0, 1.0), min(abs(L(c) - L(u)) * 4.0, 1.0), 0.0, 1.0);\n"
    "}\n";

/* "New here": where the mask says that a light has just come or gone (vk_postfx_reactive_light), the vector is replaced by one whose place
 * in the last picture is a quarter of a picture beyond the nearer side. There is nothing to read there, so a method that knows no mask
 * takes this picture alone, as it does at the side a turning camera uncovers. The largest of 3 x 3 counts: these methods take the
 * vector of the nearest pixel around, and the old one must not come back that way. S.x: from how strong a mark on */
static const char kMvNewFS[] =
    "#version 450\n" VK_MV_PC
    "layout(set = 0, binding = 0) uniform sampler2D maskTex;\n"
    "layout(location = 0) out vec4 o;\n"
    "void main() {\n"
    "    vec2 px = gl_FragCoord.xy;\n"
    "    float m = 0.0;\n"
    "    for (int i = 0; i < 9; i++)\n"
    "        m = max(m, texelFetch(maskTex, ivec2(clamp(px + vec2(float(i % 3) - 1.0, float(i / 3) - 1.0), vec2(0.5), pc.sz.xy - 0.5)), 0).r);\n"
    "    if (m < pc.S.x) discard;\n"
    "    o = vec4(px.x * 2.0 < pc.sz.x ? -px.x - 0.25 * pc.sz.x : 1.25 * pc.sz.x - px.x, 0.0, 0.0, 1.0);\n"
    "}\n";

#define MV_SETS 8u        /* the vectors' and the mask's sets, used in turn: more than the frames in flight can hold (vk_smaat.inc's
                           * TAA_SETS). With one, a step of the dynamic resolution gave the frame still on the GPU the new step's images. */
static struct {
    int           tried, ok;
    VkRenderPass  rp_rg16f;
    VkPipelineLayout pl;
    VkDescriptorPool pool;
    VkDescriptorSet ds_mv[MV_SETS], ds_dbg;
    VkPipeline    mv, dbg;
    int           fresh_tried;        /* "new here": made when it is first asked for */
    unsigned      fresh_n;
    VkRenderPass  rp_fresh;
    VkDescriptorPool fresh_pool;
    VkDescriptorSet ds_fresh[MV_SETS];
    VkPipeline    fresh;
    pfx_image     img, prev, out;     /* the vectors; debug: last frame's colour, the debug picture */
    int           prev_ok;
    unsigned      n;
} M;

static VkPipeline mv_pipeline(const char* fs_src, VkRenderPass rp, const char* what)
{
    const char* vsp[1] = { kMvVS };
    const char* fsp[1] = { fs_src };
    VkShaderModule vs = pfx_module(vsp, 1, RSX_SHADER_STAGE_VERTEX, what);
    VkShaderModule fs = vs ? pfx_module(fsp, 1, RSX_SHADER_STAGE_FRAGMENT, what) : VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
    if (vs && fs) {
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
        VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dy = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                                .dynamicStateCount = 2, .pDynamicStates = dyn };
        VkGraphicsPipelineCreateInfo gci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st,
            .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps,
            .pRasterizationState = &ras, .pMultisampleState = &ms, .pColorBlendState = &cb,
            .pDynamicState = &dy, .layout = M.pl, .renderPass = rp, .subpass = 0 };
        if (qvkCreateGraphicsPipelines(P.dev, P.cache, 1, &gci, NULL, &pipe) != VK_SUCCESS) pipe = VK_NULL_HANDLE;
    }
    if (vs) qvkDestroyShaderModule(P.dev, vs, NULL);
    if (fs) qvkDestroyShaderModule(P.dev, fs, NULL);
    if (!pipe) ps3_problem("pipeline", "%s: refused", what);
    return pipe;
}

static int mv_init(void)
{
    if (M.tried) return M.ok;
    M.tried = 1;
    if (!P.ok) return 0;
    if (!(M.rp_rg16f = pfx_render_pass(VK_FORMAT_R16G16_SFLOAT, VK_ATTACHMENT_LOAD_OP_DONT_CARE))) return 0;
    VkPushConstantRange pcr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128 };
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                        .setLayoutCount = 1, .pSetLayouts = &P.dsl,
                                        .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
    if (qvkCreatePipelineLayout(P.dev, &plci, NULL, &M.pl) != VK_SUCCESS) return 0;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3u * (MV_SETS + 1u) };
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                        .maxSets = MV_SETS + 1u, .poolSizeCount = 1, .pPoolSizes = &ps };
    if (qvkCreateDescriptorPool(P.dev, &dpci, NULL, &M.pool) != VK_SUCCESS) return 0;
    VkDescriptorSetLayout l2[MV_SETS + 1u];
    VkDescriptorSet s2[MV_SETS + 1u];
    for (uint32_t k = 0; k <= MV_SETS; k++) l2[k] = P.dsl;
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                        .descriptorPool = M.pool, .descriptorSetCount = MV_SETS + 1u, .pSetLayouts = l2 };
    if (qvkAllocateDescriptorSets(P.dev, &dai, s2) != VK_SUCCESS) return 0;
    memcpy(M.ds_mv, s2, sizeof M.ds_mv); M.ds_dbg = s2[MV_SETS];
    if (!(M.mv = mv_pipeline(kMvFS, M.rp_rg16f, "motion vectors"))) return 0;
    M.ok = 1;
    PFX_LOG("[up] camera motion vectors ready (RG16F at the internal size)\n");
    return 1;
}

static void mv_full_pass(VkCommandBuffer cmd, VkPipeline pipe, VkRenderPass rp, const pfx_image* dst,
                         VkDescriptorSet set, const float* pc)
{
    pfx_barrier(cmd);
    VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp,
                                  .framebuffer = dst->fb, .renderArea = { { 0, 0 }, { dst->w, dst->h } } };
    qvkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    qvkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkViewport vp = { 0.0f, 0.0f, (float)dst->w, (float)dst->h, 0.0f, 1.0f };
    VkRect2D sc = { { 0, 0 }, { dst->w, dst->h } };
    qvkCmdSetViewport(cmd, 0, 1, &vp);
    qvkCmdSetScissor(cmd, 0, 1, &sc);
    qvkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, M.pl, 0, 1, &set, 0, NULL);
    qvkCmdPushConstants(cmd, M.pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128, pc);
    qvkCmdDraw(cmd, 3, 1, 0, 0);
    qvkCmdEndRenderPass(cmd);
}

static void mv_copy(VkCommandBuffer cmd, VkImage from, VkImage to, uint32_t w, uint32_t h)
{
    pfx_barrier(cmd);
    VkImageCopy c;
    memset(&c, 0, sizeof c);
    c.srcSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    c.dstSubresource = c.srcSubresource;
    c.extent.width = w; c.extent.height = h; c.extent.depth = 1;
    qvkCmdCopyImage(cmd, from, VK_IMAGE_LAYOUT_GENERAL, to, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
}

/* [drs] the vectors' image per step (vk_postfx_steps) */
static pfx_image s_mv_step[PFX_STEPS], s_mv_other;   /* other: any other size */
static int mv_is_step(void)
{
    for (int k = 0; k < PFX_STEPS; k++) if (M.img.img && s_mv_step[k].img == M.img.img) return 1;
    return 0;
}
static void mv_steps_free(void)
{
    if (mv_is_step()) M.img = s_mv_other;
    memset(&s_mv_other, 0, sizeof s_mv_other);
    for (int k = 0; k < PFX_STEPS; k++) pfx_image_destroy(&s_mv_step[k]);
    M.prev_ok = 0;
}
static void mv_steps_make(VkCommandBuffer cmd)
{
    for (int k = 0; k < s_steps.n; k++)
        if (!s_mv_step[k].img && !pfx_image_make(&s_mv_step[k], VK_FORMAT_R16G16_SFLOAT, s_steps.w[k], s_steps.h[k],
                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, M.rp_rg16f))
            pfx_to_general(cmd, s_mv_step[k].img);
}
static void mv_step_pick(VkCommandBuffer cmd, uint32_t w, uint32_t h)
{
    if (!s_steps.n || (M.img.img && M.img.w == w && M.img.h == h)) return;
    int at = -1;
    for (int k = 0; k < s_steps.n; k++) if (s_steps.w[k] == w && s_steps.h[k] == h) at = k;
    if (at >= 0) {
        mv_steps_make(cmd);
        if (!s_mv_step[at].img) return;
        if (!mv_is_step()) s_mv_other = M.img;
        M.img = s_mv_step[at];
        M.prev_ok = 0;
    } else if (mv_is_step())
        M.img = s_mv_other;
}

static VkImageView s_mv_own;                       /* (pc/skin) */
void vk_postfx_motion_own(VkImageView own) { s_mv_own = own; }
int vk_postfx_motion(VkCommandBuffer cmd, VkImageView depth, VkImage color, VkImageView color_view,
                     uint32_t w, uint32_t h, const float pc[28], int debug, VkImageView* out_view)
{
    if (!mv_init() || !depth) return -1;
    mv_step_pick(cmd, w, h);                      /* [drs] */
    if (M.img.w != w || M.img.h != h) {
        vk_dev_idle(P.dev);
        pfx_image_destroy(&M.img); pfx_image_destroy(&M.prev); pfx_image_destroy(&M.out);
        M.prev_ok = 0;
        if (pfx_image_make(&M.img, VK_FORMAT_R16G16_SFLOAT, w, h,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, M.rp_rg16f)) return -1;
        pfx_to_general(cmd, M.img.img);
    }
    float buf[32];
    memcpy(buf, pc, 28u * sizeof(float));
    buf[26] = debug >= 2 ? 1.0f : 0.0f;
    buf[27] = debug >= 3 ? 1.0f : s_mv_own ? 0.25f : 0.0f;   /* =3: the depth it reads, as bands (a check) */
    buf[28] = (float)w; buf[29] = (float)h; buf[30] = 1.0f / (float)w; buf[31] = 1.0f / (float)h;
    const VkDescriptorSet ds = M.ds_mv[M.n % MV_SETS];
    pfx_write_set(ds, depth, P.point, s_mv_own, P.point, VK_NULL_HANDLE, P.point);
    s_mv_own = VK_NULL_HANDLE;
    mv_full_pass(cmd, M.mv, M.rp_rg16f, &M.img, ds, buf);
    if (out_view) *out_view = M.img.view;
    if (M.n++ == 0u) PFX_LOG("[up] motion vectors: first pass %ux%u%s\n", w, h, debug ? " (PS3RECOMP_UP_MV_DEBUG)" : "");
    if (!debug || !color) return 0;
    /* the check: needs the RGBA8 targets and the debug pipeline */
    if (!M.prev.img) {
        if (pfx_image_make(&M.prev, VK_FORMAT_R8G8B8A8_UNORM, w, h,
                           VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_NULL_HANDLE) ||
            pfx_image_make(&M.out, VK_FORMAT_R8G8B8A8_UNORM, w, h,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, P.rp_rgba8)) return 0;
        pfx_to_general(cmd, M.prev.img); pfx_to_general(cmd, M.out.img);
    }
    if (!M.dbg && !(M.dbg = mv_pipeline(kMvDbgFS, P.rp_rgba8, "motion vector check"))) return 0;
    if (!M.prev_ok) { mv_copy(cmd, color, M.prev.img, w, h); M.prev_ok = 1; }
    pfx_write_set(M.ds_dbg, color_view, P.point, M.prev.view, P.linear, M.img.view, P.point);
    mv_full_pass(cmd, M.dbg, P.rp_rgba8, &M.out, M.ds_dbg, buf);
    mv_copy(cmd, color, M.prev.img, w, h);     /* this frame becomes "last frame" */
    mv_copy(cmd, M.out.img, color, w, h);      /* and the check is what is shown */
    pfx_barrier(cmd);
    return 0;
}

/* [up] the vectors image itself (vk_dlss.cpp wraps image + view) */
VkImage vk_postfx_motion_image(void) { return M.img.img; }

static int mv_fresh_init(void)
{
    if (M.fresh_tried) return M.fresh != VK_NULL_HANDLE;
    M.fresh_tried = 1;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3u * MV_SETS };
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = MV_SETS, .poolSizeCount = 1, .pPoolSizes = &ps };
    VkDescriptorSetLayout l[MV_SETS];
    for (uint32_t k = 0; k < MV_SETS; k++) l[k] = P.dsl;
    if (!(M.rp_fresh = pfx_render_pass(VK_FORMAT_R16G16_SFLOAT, VK_ATTACHMENT_LOAD_OP_LOAD)) ||      /* (goes with the vectors' framebuffer) */
        qvkCreateDescriptorPool(P.dev, &dpci, NULL, &M.fresh_pool) != VK_SUCCESS) return 0;
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = M.fresh_pool,
                                        .descriptorSetCount = MV_SETS, .pSetLayouts = l };
    if (qvkAllocateDescriptorSets(P.dev, &dai, M.ds_fresh) != VK_SUCCESS) return 0;
    M.fresh = mv_pipeline(kMvNewFS, M.rp_fresh, "vectors of new light");
    return M.fresh != VK_NULL_HANDLE;
}
int vk_postfx_motion_fresh(VkCommandBuffer cmd, VkImageView mask, float from)
{
    if (!M.ok || !M.img.img || !mask || !mv_fresh_init()) return 0;
    float buf[32] = { 0 };
    buf[16] = from;
    buf[28] = (float)M.img.w; buf[29] = (float)M.img.h; buf[30] = 1.0f / buf[28]; buf[31] = 1.0f / buf[29];
    const VkDescriptorSet ds = M.ds_fresh[M.fresh_n % MV_SETS];
    pfx_write_set(ds, mask, P.point, VK_NULL_HANDLE, P.point, VK_NULL_HANDLE, P.point);
    mv_full_pass(cmd, M.fresh, M.rp_fresh, &M.img, ds, buf);
    pfx_barrier(cmd);
    if (M.fresh_n++ == 0u) PFX_LOG("[up] light that has just come or gone has the vector of something new, from a mark of %.2f on\n", (double)from);
    return 1;
}

static void mv_shutdown(void)
{
    if (!P.dev) return;
    if (M.fresh) qvkDestroyPipeline(P.dev, M.fresh, NULL);
    if (M.fresh_pool) qvkDestroyDescriptorPool(P.dev, M.fresh_pool, NULL);
    if (M.rp_fresh) qvkDestroyRenderPass(P.dev, M.rp_fresh, NULL);
    pfx_image_destroy(&M.img); pfx_image_destroy(&M.prev); pfx_image_destroy(&M.out);
    if (M.mv)  qvkDestroyPipeline(P.dev, M.mv, NULL);
    if (M.dbg) qvkDestroyPipeline(P.dev, M.dbg, NULL);
    if (M.pool) qvkDestroyDescriptorPool(P.dev, M.pool, NULL);
    if (M.pl) qvkDestroyPipelineLayout(P.dev, M.pl, NULL);
    if (M.rp_rg16f) qvkDestroyRenderPass(P.dev, M.rp_rg16f, NULL);
    memset(&M, 0, sizeof M);
}
