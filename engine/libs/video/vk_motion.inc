/* [up] Camera motion vectors (upscale.md section 8 step 3), included at the end of
 * vk_postfx.c. One full-screen pass at the internal size: each pixel's depth back
 * to the camera's clip space, through R = inverse(VP_now) * VP_prev (row-vector
 * form, the game's GL clip space), to where it was last frame; out: the screen
 * delta in internal pixels (previous - current, both without this frame's jitter)
 * in an RG16F image. Camera motion only: a moving object or character gets the
 * camera's vector (the temporal upscalers' reactive mask covers those later).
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
 *   J      this frame's jitter in host NDC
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
    "layout(location = 0) out vec4 o;\n"
    "void main() {\n"
    "    vec2 px = gl_FragCoord.xy;\n"
    "    float d = texelFetch(depthTex, ivec2(px), 0).r;\n"
    "    if (pc.J.w > 0.5) { float v = 1.0 / max(1.0 - d, 1e-6); o = vec4(fract(log2(v)) * 8.0 - 4.0, clamp(d * 8.0 - 4.0, -4.0, 4.0), 0.0, 1.0); return; }\n"   /* =3: depth bands */
    "    vec2 un = px * pc.sz.zw * 2.0 - 1.0 - pc.J.xy;\n"
    "    vec3 g = vec3((un - pc.O.xy) / pc.S.xy, (d - pc.S.w) / pc.S.z);\n"
    "    vec4 p = pc.R * vec4(g, 1.0);\n"
    "    if (p.w <= 1e-6) { o = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
    "    vec2 prev = (p.xy / p.w) * pc.S.xy + pc.O.zw;\n"
    "    o = vec4((prev - un) * 0.5 * pc.sz.xy, 0.0, 1.0);\n"
    "}\n";
/* PS3RECOMP_UP_SELF: what moves on its own (stencil & 7: people, cars, the player) gets a vector measured on the
 * picture, out of three passes:
 *   cam   RGBA16F: the camera's vector, the stencil, the luma (this frame's and last frame's are kept)
 *   tile  RG16F, 1/8 size: the best match in last frame round no motion (the player: the camera follows) or round
 *         the camera's vector (the others), among pixels of the same stencil value
 *   final per pixel: the best of that start and the nine tiles round it, on 3x3 pixels
 * J.z = the player's stencil value, J.w > 0.5 = no last frame. */
static const char kMvCamFS[] =
    "#version 450\n" VK_MV_PC
    "layout(set = 0, binding = 0) uniform sampler2D depthTex;\n"
    "layout(set = 0, binding = 1) uniform usampler2D stTex;\n"
    "layout(set = 0, binding = 2) uniform sampler2D colTex;\n"
    "layout(location = 0) out vec4 o;\n"
    "void main() {\n"
    "    vec2 px = gl_FragCoord.xy;\n"
    "    float d = texelFetch(depthTex, ivec2(px), 0).r;\n"
    "    float s = float(texelFetch(stTex, ivec2(px), 0).r);\n"
    "    float l = dot(texelFetch(colTex, ivec2(px), 0).rgb, vec3(0.299, 0.587, 0.114));\n"
    "    if (pc.J.w > 0.5 && (int(s + 0.5) & 7) != 0) {\n"   /* PS3RECOMP_UP_SELF_FILT & 1: 3x3 of the same thing: raw, the cloth's aliasing reads as motion */
    "        ivec2 e = ivec2(pc.sz.xy) - 1; float a = l * 4.0, w = 4.0;\n"
    "        for (int i = 0; i < 9; i++) {\n"
    "            if (i == 4) continue;\n"
    "            ivec2 k = ivec2(i % 3, i / 3) - 1, q = clamp(ivec2(px) + k, ivec2(0), e);\n"
    "            if (abs(float(texelFetch(stTex, q, 0).r) - s) > 0.5) continue;\n"
    "            float g = k.x == 0 || k.y == 0 ? 2.0 : 1.0;\n"
    "            a += g * dot(texelFetch(colTex, q, 0).rgb, vec3(0.299, 0.587, 0.114)); w += g;\n"
    "        }\n"
    "        l = a / w;\n"
    "    }\n"
    "    vec2 un = px * pc.sz.zw * 2.0 - 1.0 - pc.J.xy;\n"
    "    vec4 p = pc.R * vec4((un - pc.O.xy) / pc.S.xy, (d - pc.S.w) / pc.S.z, 1.0);\n"
    "    vec2 mv = p.w <= 1e-6 ? vec2(0.0) : ((p.xy / p.w) * pc.S.xy + pc.O.zw - un) * 0.5 * pc.sz.xy;\n"
    "    o = vec4(mv, s, l);\n"
    "}\n";
/* In the two matching passes O.xy = last frame's jitter less this one's, in pixels: a vector m (without jitter, as the
 * upscalers want it) is looked up at p + m + O.xy, between pixels. */
#define VK_MV_MATCH \
    "layout(set = 0, binding = 0) uniform sampler2D cur;\n" \
    "layout(set = 0, binding = 1) uniform sampler2D prv;\n" \
    "layout(set = 0, binding = 2) uniform sampler2D til;\n" \
    "layout(location = 0) out vec4 o;\n" \
    "ivec2 lim;\n" \
    "int cls(float s) { return int(s + 0.5) & 7; }\n" \
    "bool same(float a, float b) { return abs(a - b) < 0.5; }\n" \
    "float diff(vec4 c, vec2 q) {\n" \
    "    ivec2 n = ivec2(floor(q));\n" \
    "    if (any(lessThan(n, ivec2(0))) || any(greaterThan(n, lim))) return 0.3;\n" \
    "    return abs(c.w - textureLod(prv, q * pc.sz.zw, 0.0).w) + (same(c.z, texelFetch(prv, n, 0).z) ? 0.0 : 0.15);\n" \
    "}\n"
/* (2026-12-24, second form) One vector per 8x8 tile, matched on a 5x5 grid of pixels 4 apart round it (20x20, so that
 * neighbours agree), up to 36 pixels from the start: Cole running sideways moves more than 16 a frame. Then, per pixel, a
 * smooth mean of the near tiles that agree with the vector median of the 5x5 round it. The first form let every pixel take the
 * best of nine: dotted edges and a smeared face. No vectors at all: frame generation showed him twice when he ran. */
static const char kMvTileFS[] =                    /* .xy the vector, .z what is left of the difference */
    "#version 450\n" VK_MV_PC VK_MV_MATCH
    "vec4 px4[25]; vec2 at4[25]; int n = 0;\n"
    "float cost(vec2 m) {\n"                      /* the mean difference counts less: he walks from shade into the sun */
    "    float d[25]; float a = 0.0, r = 0.0, e = 0.0;\n"
    "    for (int i = 0; i < n; i++) {\n"
    "        vec2 q = at4[i] + m; ivec2 k = ivec2(floor(q));\n"
    "        d[i] = 0.0;\n"
    "        if (any(lessThan(k, ivec2(0))) || any(greaterThan(k, lim))) { r += 0.3; continue; }\n"
    "        d[i] = px4[i].w - textureLod(prv, q * pc.sz.zw, 0.0).w; a += d[i];\n"
    "        if (!same(px4[i].z, texelFetch(prv, k, 0).z)) r += 0.15;\n"
    "    }\n"
    "    a /= float(n);\n"
    "    for (int i = 0; i < n; i++) e += abs(d[i] - a);\n"
    "    return (e + r) / float(n) + 0.6 * abs(a);\n"
    "}\n"
    "void main() {\n"
    "    lim = ivec2(pc.sz.xy) - 1;\n"
    "    ivec2 t = ivec2(gl_FragCoord.xy) * 8;\n"
    "    o = vec4(0.0);\n"
    "    if (pc.J.w > 0.5) return;\n"
    "    float id = -1.0; vec2 base = vec2(0.0);\n"
    "    for (int i = 0; i < 16; i++) {\n"         /* whose tile: a character's pixel inside it */
    "        vec4 c = texelFetch(cur, min(t + ivec2(i & 3, i >> 2) * 2 + ((i >> 2) & 1), lim), 0);\n"
    "        if (cls(c.z) == 0) continue;\n"
    "        id = c.z; base = same(id, pc.J.z) ? vec2(0.0) : c.xy; break;\n"
    "    }\n"
    "    if (id < 0.0) return;\n"
    "    for (int i = 0; i < 25; i++) {\n"
    "        ivec2 q = clamp(t + 4 + ivec2(vec2(ivec2(i % 5, i / 5) - 2) * 4.0 * max(1.0, pc.sz.y / 720.0)), ivec2(0), lim);\n"
    "        vec4 c = texelFetch(cur, q, 0);\n"
    "        if (!same(c.z, id)) continue;\n"
    "        px4[n] = c; at4[n] = vec2(q) + 0.5 + pc.O.xy; n++;\n"
    "    }\n"
    "    if (n < 4) return;\n"
    "    base = clamp(base, vec2(-256.0), vec2(256.0));\n"
    "    float b = cost(base), bc = b - 0.004; vec2 best = base;\n"
    "    if (pc.O.z > 0.5 && pc.O.z < 1.5) bc = min(bc, b * 0.75);\n"   /* PS3RECOMP_UP_SELF_FILT & 2: a move has to match clearly better than none */
    "    if (cls(id) == 4 || bc < 0.004) { o = vec4(base, b, 1.0); return; }\n"
    "    float st = 3.0 * max(1.0, pc.sz.y / 720.0);\n"   /* the reach goes with the picture's size */
    "    for (int y = -8; y <= 8; y++) for (int x = -12; x <= 12; x++) {\n"
    "        vec2 m = vec2(x, y) * st;\n"
    "        float k = cost(base + m) + 0.0004 * length(m);\n"
    "        if (k < bc) { bc = k; best = base + m; }\n"
    "    }\n"
    "    for (float s = 2.0; s > 0.2; s *= 0.5) {\n"  /* 2, 1, 1/2, 1/4 of a pixel */
    "        vec2 b1 = best;\n"
    "        for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) {\n"
    "            vec2 m = b1 + vec2(x, y) * s;\n"
    "            float k = cost(m) + 0.0004 * length(m - base);\n"
    "            if (k < bc) { bc = k; best = m; }\n"
    "        }\n"
    "    }\n"
    "    if (pc.O.z > 0.5 && pc.O.z < 1.5 && best == base) bc = b;\n"
    "    o = vec4(best, max(min(bc, b), 0.0), 1.0);\n"
    "}\n";
static const char kMvOwnFS[] =
    "#version 450\n" VK_MV_PC VK_MV_MATCH
    "void main() {\n"
    "    lim = ivec2(pc.sz.xy) - 1;\n"
    "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "    vec4 c = texelFetch(cur, p, 0);\n"
    "    float id = c.z;\n"
    "    o = vec4(c.xy, 0.0, 1.0);\n"
    "    if (cls(id) == 0) return;\n"
    "    if (same(id, pc.J.z)) o.xy = vec2(0.0);\n"
    "    if (pc.J.w > 0.5 || cls(id) == 4) return;\n"  /* cars and loose things keep the camera's vector: exact while they stand (nearly
                                                      * all do), and measured it came out in blotches; the mask covers the moving ones */
    "    vec2 base = o.xy;\n"
    "    ivec2 ts = textureSize(til, 0) - 1;\n"
    "    vec2 f = (vec2(p) + 0.5) / 8.0 - 0.5; ivec2 near = ivec2(floor(f + 0.5));\n"
    "    vec2 v[25]; float w[25], g[25]; int n = 0;\n"
    "    for (int k = 0; k < 25; k++) {\n"
    "        ivec2 q = near + ivec2(k % 5 - 2, k / 5 - 2);\n"
    "        if (any(lessThan(q, ivec2(0))) || any(greaterThan(q, ts))) continue;\n"
    "        vec4 a = texelFetch(til, q, 0);\n"
    "        if (a.w < 0.5) continue;\n"
    "        vec2 d = vec2(q) - f; float e = exp(-a.z * 25.0) + 1e-3;\n"   /* the median over 5x5, the mean over the near ones */
    "        v[n] = a.xy; w[n] = e * exp(-dot(d, d) / 4.0); g[n] = e * exp(-dot(d, d) / 1.2); n++;\n"
    "    }\n"
    "    if (n == 0) return;\n"
    "    vec2 med = v[0]; float mc = 1e9;\n"       /* the vector median, by the weights */
    "    for (int i = 0; i < n; i++) { float s = 0.0; for (int j = 0; j < n; j++) s += w[j] * length(v[i] - v[j]); if (s < mc) { mc = s; med = v[i]; } }\n"
    "    vec2 a = vec2(0.0); float ws = 0.0, sp = 0.0, sw = 0.0;\n"
    "    for (int i = 0; i < n; i++) { vec2 e = v[i] - med; float k = g[i] * exp(-dot(e, e) / 8.0); a += v[i] * k; ws += k; sp += w[i] * min(length(e), 8.0); sw += w[i]; }\n"
    "    vec2 m = a / ws - base;\n"
    "    float ok = smoothstep(0.35, 1.0, length(m));\n"   /* standing (breathing): no vector of its own */
    "    if (pc.O.z < 1.5) ok *= max(smoothstep(0.8, 2.0, length(m) / (sp / sw + 0.15)), smoothstep(1.25, 2.5, length(m)));\n"   /* (29/12) a small move is real when the tiles round it agree (a running leg's need not: over 2.5 pixels it always counts); the drawing's aliasing at a small size: each its own way */
    "    o.xy = base + m * ok;\n"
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

static struct {
    int           tried, ok;
    VkRenderPass  rp_rg16f;
    VkPipelineLayout pl;
    VkDescriptorPool pool;
    VkDescriptorSet ds_mv, ds_dbg;    /* this pass's, out of the ring: */
    VkDescriptorSet ring[40]; unsigned ri;   /* a set still read by a frame in flight is never rewritten (it was: the
                                       * validation layer's 03047, every frame) */
    VkPipeline    mv, dbg;
    pfx_image     img, prev, out;     /* the vectors; debug: last frame's colour, the debug picture */
    int           prev_ok;
    VkRenderPass  rp_cam;             /* PS3RECOMP_UP_SELF's three passes */
    VkPipeline    p_cam, p_tile, p_own;
    pfx_image     cam[2], tile;
    unsigned      cam_n;              /* frames into cam[] since they were made */
    int           own_off, own_ok;    /* own_ok: this frame's tiles are made (the reactive mask reads them) */
    float         jx, jy;             /* last frame's jitter in pixels */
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
    if (!pipe) PFX_LOG("[up] %s pipeline failed\n", what);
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
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 120 };
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                        .maxSets = 40, .poolSizeCount = 1, .pPoolSizes = &ps };
    if (qvkCreateDescriptorPool(P.dev, &dpci, NULL, &M.pool) != VK_SUCCESS) return 0;
    VkDescriptorSetLayout l2[40];
    for (int i = 0; i < 40; i++) l2[i] = P.dsl;
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                        .descriptorPool = M.pool, .descriptorSetCount = 40, .pSetLayouts = l2 };
    if (qvkAllocateDescriptorSets(P.dev, &dai, M.ring) != VK_SUCCESS) return 0;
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

/* PS3RECOMP_UP_SELF=<stencil value>: the player's pixels (inFamous 1: 7; its launcher sets it), and the measured
 * vectors (kMvCamFS) on: the standing scenery's vector dragged the history off the body and drew an outline round it. */
static int mv_self(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("PS3RECOMP_UP_SELF"); v = e && *e ? (int)(strtoul(e, NULL, 0) & 255u) : 0;
                 if (v) PFX_LOG("[up] motion vectors: the player is stencil %d (PS3RECOMP_UP_SELF)\n", v); }
    return v;
}
/* the three passes into M.img; 0 = done, else the camera's vectors for everything */
static int mv_own(VkCommandBuffer cmd, VkImageView depth, VkImageView stencil, VkImageView color, uint32_t w, uint32_t h, float buf[32])
{
    if (M.own_off || !stencil || !color || !mv_self()) return -1;
    if (!M.p_own) {
        if (!(M.rp_cam = pfx_render_pass(VK_FORMAT_R16G16B16A16_SFLOAT, VK_ATTACHMENT_LOAD_OP_DONT_CARE)) ||
            !(M.p_cam = mv_pipeline(kMvCamFS, M.rp_cam, "motion: camera")) ||
            !(M.p_tile = mv_pipeline(kMvTileFS, M.rp_cam, "motion: match")) ||
            !(M.p_own = mv_pipeline(kMvOwnFS, M.rp_rg16f, "motion: own"))) { M.own_off = 1; return -1; }
    }
    if (M.cam[0].w != w || M.cam[0].h != h) {      /* (the caller waited for the device: the same sizes as M.img) */
        const VkImageUsageFlags us = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        pfx_image_destroy(&M.cam[0]); pfx_image_destroy(&M.cam[1]); pfx_image_destroy(&M.tile);
        M.cam_n = 0;
        if (pfx_image_make(&M.cam[0], VK_FORMAT_R16G16B16A16_SFLOAT, w, h, us, M.rp_cam) ||
            pfx_image_make(&M.cam[1], VK_FORMAT_R16G16B16A16_SFLOAT, w, h, us, M.rp_cam) ||
            pfx_image_make(&M.tile, VK_FORMAT_R16G16B16A16_SFLOAT, (w + 7u) / 8u, (h + 7u) / 8u, us, M.rp_cam)) { M.own_off = 1; return -1; }
        pfx_to_general(cmd, M.cam[0].img); pfx_to_general(cmd, M.cam[1].img); pfx_to_general(cmd, M.tile.img);
    }
    const unsigned k = M.ri & 7u;
    const pfx_image* now = &M.cam[M.cam_n & 1u];
    const pfx_image* was = &M.cam[(M.cam_n + 1u) & 1u];
    static int filt = -1;
    if (filt < 0) { const char* e = getenv("PS3RECOMP_UP_SELF_FILT"); filt = e && *e ? atoi(e) : 0;
                    PFX_LOG("[up] motion: match filter %d (PS3RECOMP_UP_SELF_FILT: 1 = smoothed luma, 2 = clear wins only)\n", filt); }
    if ((filt & 8) && (time(NULL) & 1)) { M.cam_n = 0; return -1; }   /* a test: on one second, off the next */
    buf[26] = (float)mv_self(); buf[27] = filt & 1 ? 1.0f : 0.0f;
    pfx_write_set(M.ring[16u + k], depth, P.point, stencil, P.point, color, P.point);
    mv_full_pass(cmd, M.p_cam, M.rp_cam, now, M.ring[16u + k], buf);
    buf[27] = M.cam_n ? 0.0f : 1.0f; buf[22] = !(filt & 128) ? 2.0f : filt & 2 ? 1.0f : 0.0f;   /* 128 = with the agreement test (29/12: calmer standing, no better running; off) */
    /* the picture's y runs against the jitter's (as DLSS and FSR take it): with its sign wrong every frame's jitter read
     * as the whole body moving up or down, and he shimmered (28/12). FILT & 16 = the old sign, 64 = it by the second */
    const int oldy = (filt & 16) || ((filt & 64) && (time(NULL) & 1));
    const float jx = buf[24] * (filt & 32 ? -0.5f : 0.5f) * (float)w, jy = buf[25] * (oldy ? 0.5f : -0.5f) * (float)h;
    buf[20] = M.jx - jx; buf[21] = M.jy - jy;      /* O.xy: not the camera's any more */
    M.jx = jx; M.jy = jy;
    pfx_write_set(M.ring[24u + k], now->view, P.point, was->view, P.linear, VK_NULL_HANDLE, P.point);
    mv_full_pass(cmd, M.p_tile, M.rp_cam, &M.tile, M.ring[24u + k], buf);
    pfx_write_set(M.ring[32u + k], now->view, P.point, was->view, P.linear, M.tile.view, P.point);
    mv_full_pass(cmd, M.p_own, M.rp_rg16f, &M.img, M.ring[32u + k], buf);
    if (M.cam_n++ == 0u) PFX_LOG("[up] motion vectors: people, cars and the player measured on the picture (%ux%u tiles)\n", M.tile.w, M.tile.h);
    return 0;
}
int vk_postfx_motion(VkCommandBuffer cmd, VkImageView depth, VkImageView stencil, VkImage color, VkImageView color_view,
                     uint32_t w, uint32_t h, const float pc[28], int debug, VkImageView* out_view)
{
    if (!mv_init() || !depth) return -1;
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
    buf[26] = 0.0f;
    buf[27] = debug >= 3 ? 1.0f : 0.0f;   /* =3: the depth it reads, as bands (a check) */
    buf[28] = (float)w; buf[29] = (float)h; buf[30] = 1.0f / (float)w; buf[31] = 1.0f / (float)h;
    const int own = M.own_ok = debug < 3 && !mv_own(cmd, depth, stencil, color_view, w, h, buf);
    M.ds_mv = M.ring[M.ri & 7u]; M.ds_dbg = M.ring[8u + (M.ri & 7u)]; M.ri++;
    if (!own) {
    buf[27] = debug >= 3 ? 1.0f : 0.0f;
    pfx_write_set(M.ds_mv, depth, P.point, VK_NULL_HANDLE, P.point, VK_NULL_HANDLE, P.point);
    mv_full_pass(cmd, M.mv, M.rp_rg16f, &M.img, M.ds_mv, buf);
    }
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
    buf[26] = debug >= 2 ? 1.0f : 0.0f;
    mv_full_pass(cmd, M.dbg, P.rp_rgba8, &M.out, M.ds_dbg, buf);
    mv_copy(cmd, color, M.prev.img, w, h);     /* this frame becomes "last frame" */
    mv_copy(cmd, M.out.img, color, w, h);      /* and the check is what is shown */
    pfx_barrier(cmd);
    return 0;
}

/* [up] the vectors image itself (vk_dlss.cpp wraps image + view) */
VkImage vk_postfx_motion_image(void) { return M.img.img; }

static void mv_shutdown(void)
{
    if (!P.dev) return;
    pfx_image_destroy(&M.img); pfx_image_destroy(&M.prev); pfx_image_destroy(&M.out);
    if (M.mv)  qvkDestroyPipeline(P.dev, M.mv, NULL);
    if (M.dbg) qvkDestroyPipeline(P.dev, M.dbg, NULL);
    pfx_image_destroy(&M.cam[0]); pfx_image_destroy(&M.cam[1]); pfx_image_destroy(&M.tile);
    if (M.p_cam)  qvkDestroyPipeline(P.dev, M.p_cam, NULL);
    if (M.p_tile) qvkDestroyPipeline(P.dev, M.p_tile, NULL);
    if (M.p_own)  qvkDestroyPipeline(P.dev, M.p_own, NULL);
    if (M.rp_cam) qvkDestroyRenderPass(P.dev, M.rp_cam, NULL);
    if (M.pool) qvkDestroyDescriptorPool(P.dev, M.pool, NULL);
    if (M.pl) qvkDestroyPipelineLayout(P.dev, M.pl, NULL);
    if (M.rp_rg16f) qvkDestroyRenderPass(P.dev, M.rp_rg16f, NULL);
    memset(&M, 0, sizeof M);
}
