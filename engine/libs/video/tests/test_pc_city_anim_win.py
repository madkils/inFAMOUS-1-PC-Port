"""(city) Textures that move, in the static city's vertex programs (CITY_HLSL_ANIM of pc_city_hlsl.h) against the draw list job's own
functions (natives/spu/jobmod_e8de8458194f.c, set_animations). No game, no GPU: the shader's text is plain enough to be C++.
Then a vertex program with every kind of constant made there goes through glslang.

    python -I test_pc_city_anim_win.py [--out <dir>] [--deps <folder with glslang-install>] [--n <rounds>]
"""
import argparse, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import test_rsx_draw_delta_win as dw  # noqa: E402

JOB = os.path.join(os.path.dirname(dw.TK), "natives", "spu", "jobmod_e8de8458194f.c")


def between(t, a, b):
    i = t.index(a)
    return t[i:t.index(b, i)]


JOB_HEAD = r"""
#include <immintrin.h>
#include <stdint.h>
#include <string.h>
#include "spu_helpers.h"
#define INLINE static inline __attribute__((always_inline))
#define unlikely(x) __builtin_expect(!!(x), 0)
#define NATIVE_BSWAP _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)
enum { F_ONE = 0x3F800000, F_HALF = 0x3F000000 };
typedef struct { const uint8_t *object, *instance; uint32_t in, swapped; uint8_t ls[4096]; uint8_t out[512][16]; } job_t;
static void halt(job_t* j) { (void)j; }
INLINE uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
INLINE uint32_t rd32(const job_t* j, uint32_t a) { return be32(j->ls + a); }
INLINE uint32_t in32(const job_t* j, uint32_t off) { return rd32(j, j->in + off); }
INLINE int32_t in_reg(const job_t* j, uint32_t off) { return (int32_t)in32(j, off); }
INLINE void put(uint8_t* p, uint32_t i, uint32_t v) { v = __builtin_bswap32(v); memcpy(p + i * 4, &v, 4); }
INLINE void put_vec(uint8_t* p, uint32_t i, __m128i v) { _mm_storeu_si128((__m128i*)(p + i * 16), _mm_shuffle_epi8(v, NATIVE_BSWAP)); }
INLINE uint8_t* constants(job_t* j, uint32_t reg, uint32_t n) { (void)n; return j->out[reg]; }
INLINE void set_texture_full(job_t* j, uint32_t unit, uint32_t at) { (void)j; (void)unit; (void)at; }
INLINE __m128i xyz_mask(void) { return _mm_setr_epi32(-1, -1, -1, 0); }
INLINE __m128i greater(__m128i a, __m128i b) { return spu__xl(spu_fcgt_lean(spu__xs(a), spu__xs(b))); }
"""
JOB_TAIL = r"""
static void w32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
/* one animation: its number, its eight words, the clock -> two rows */
void job_anim(uint32_t op, const uint32_t p[8], uint32_t own, const uint32_t clock[4], float out[2][4])
{
    static job_t j;
    uint8_t object[32] = { 0, (uint8_t)own }, instance[32] = { 0 };
    memset(&j, 0, sizeof j);
    j.object = object; j.instance = instance; j.in = 1024;
    w32(object + 4, 1);
    w32(j.ls + j.in + IN_ANIM_N, 1); w32(j.ls + j.in + IN_ANIM, op); w32(j.ls + j.in + IN_UNIT_B, ~0u);
    w32(j.ls + j.in + IN_REG_A, 8); w32(j.ls + j.in + IN_REG_D, 8); w32(j.ls + j.in + IN_REG_FRAME, 10); w32(j.ls + j.in + IN_REG_LIGHT, 12);
    w32(j.ls + j.in + IN_TIME, clock[0]); w32(j.ls + j.in + IN_BLEND, clock[1]); w32(j.ls + j.in + IN_COLOUR, clock[2]); w32(j.ls + j.in + IN_FADE, clock[3]);
    for (int i = 0; i < 8; i++) w32(j.ls + 4 + 4 * i, p[i]);
    set_animations(&j, 0);
    for (int r = 0; r < 2; r++) for (int k = 0; k < 4; k++) { const uint32_t v = be32(j.out[8 + r] + 4 * k); memcpy(&out[r][k], &v, 4); }
}
"""
SHADER = r"""
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
typedef unsigned int uint;
struct float4 { float x, y, z, w; float4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {} };
static float asfloat(uint v) { float f; memcpy(&f, &v, 4); return f; }
static uint word(float f) { uint v; memcpy(&v, &f, 4); return v; }
static float max(float a, float b) { return a > b ? a : b; }
using std::trunc;
%s
extern "C" { void job_anim(uint32_t op, const uint32_t p[8], uint32_t own, const uint32_t clock[4], float out[2][4]); extern char* vs_text(const char** why); }
static uint64_t s = 0x9E3779B97F4A7C15ull;
static uint rnd(void) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (uint)(s >> 32); }
static float in(float a, float b) { return a + (b - a) * (float)(rnd() & 0xFFFFFF) / 16777216.0f; }
static float apart(float a, float b, float turn) { float d = fabsf(a - b); if (turn > 0) d = fminf(d, fabsf(turn - d)); return d; }
int main(int argc, char** argv)
{
    const int n = argc > 1 ? atoi(argv[1]) : 200000;
    static const char* const name[6] = { "scroll", "scroll in steps", "scroll without rests", "swing", "", "sheet" };
    int bad = 0, alone = 0;
    for (int op = 0; op < 8; op++) {
        if (op > 3 && op < 7) continue;
        double most = 0, sum = 0; int jumps = 0;
        for (int i = 0; i < n; i++) {
            const float now = in(0, i & 1 ? 60.0f : 7200.0f), blend = now + 17.0f;
            const uint own = rnd() & 255u;
            float p[8] = { 0 }; uint raw[8]; uint32_t w[8];
            if (op < 3) {
                p[0] = rnd() & 3 ? in(-2, 2) : 0; p[1] = rnd() & 3 ? in(-2, 2) : 0;
                p[3] = rnd() & 1 ? in(0.05f, 4) : 0; p[4] = in(0.05f, 2); p[5] = in(0.05f, 2);
                p[6] = (float)(1 + rnd() %% 16); p[7] = (float)(1 + rnd() %% 16);
            } else if (op == 3) { for (int k = 0; k < 6; k++) p[k] = in(0, k & 1 ? 2.0f : 0.7f); }
            else { p[0] = in(0.5f, 8); p[1] = in(0.5f, 24); p[2] = (float)(1 + rnd() %% 8); p[3] = (float)(1 + rnd() %% 8); }
            for (int k = 0; k < 8; k++) w[k] = word(p[k]);
            const int flag = op < 3 && (rnd() & 1);
            if (op < 3) w[2] = (uint)flag;
            const uint32_t clock[4] = { word(now), word(blend), 0x40C0FF80u, word(0.4f) };
            float a[2][4];
            job_anim((uint32_t)op, w, own, clock, a);
            const float4 P = op < 3 ? float4(p[0], p[1], op == 2 ? 0.0f : p[3], flag ? 1.0f : 0.0f) : float4(p[0], p[1], p[2], p[3]);
            const float4 Q = op == 3 ? float4(p[4], p[5], 0, 0) : float4(op == 2 ? 1.0f : p[4], op == 2 ? 1.0f : p[5], op == 1 ? p[6] : 0.0f, op == 1 ? p[7] : 0.0f);
            const float4 r = op < 3 ? ct_scroll(P, Q, now, own) : op == 3 ? ct_swing(P, Q, now, 0u) : ct_play(P, blend, own);
            const float4 r2 = op == 3 ? ct_swing(P, Q, now, 1u) : float4(a[1][0], a[1][1], a[1][2], a[1][3]);
            const float turn = op < 3 ? 1.0f : 0.0f;
            double d = apart(r.x, a[0][0], turn); d = fmax(d, apart(r.y, a[0][1], turn)); d = fmax(d, apart(r.z, a[0][2], 0)); d = fmax(d, apart(r.w, a[0][3], 0));
            d = fmax(d, apart(r2.x, a[1][0], 0)); d = fmax(d, apart(r2.y, a[1][1], 0)); d = fmax(d, apart(r2.z, a[1][2], 0)); d = fmax(d, apart(r2.w, a[1][3], 0));
            /* a number that jumps (a grid, a sheet, the end of a rest) may do so at the very next moment: one of two moments has to fit */
            const double fine = 2e-3 + 4e-6 * now;          /* (the last bits of a phase: the job's own steps are as large) */
            if (d > fine) {
                double best = d;
                for (int q = -1; q <= 1; q += 2) {
                    const float e = (float)q * 4e-7f * (now + 20.0f) * (op == 3 ? 1 : 8);
                    const float4 o = op < 3 ? ct_scroll(P, Q, now + e, own) : op == 3 ? ct_swing(P, Q, now + e, 0u) : ct_play(P, blend + e, own);
                    best = fmin(best, fmax(apart(o.x, a[0][0], turn), apart(o.y, a[0][1], turn)));
                }
                if (best <= 2 * fine) { jumps++; continue; }
                if (alone++ < 12) printf("%%s: own %%u now %%g P %%g %%g %%g %%g Q %%g %%g %%g %%g: %%g %%g %%g %%g, the job has %%g %%g %%g %%g\n", name[op > 3 ? 5 : op], own, now, P.x, P.y, P.z, P.w, Q.x, Q.y, Q.z, Q.w,
                                       r.x, r.y, r.z, r.w, a[0][0], a[0][1], a[0][2], a[0][3]);
                continue;
            }
            if (d > most) most = d;
            sum += d;
        }
        printf("%%-22s %%d rounds: apart %%.2g at most, %%.2g in the mean; %%d jumped a moment earlier or later\n", name[op > 3 ? 5 : op], n, most, sum / n, jumps);
    }
    if (alone > n / 5000) bad++;                             /* (one moment at the end of a round, where the job itself is wrong) */
    printf("%%d rounds fit at no moment nearby, %%d may\n", alone, n / 5000);
    /* the vertex program */
    const char* why = nullptr;
    char* vs = vs_text(&why);
    if (!vs) { printf("no vertex program: %%s\n", why ? why : "?"); return 1; }
    glslang::InitializeProcess();
    {
        glslang::TShader S(EShLangVertex);
        S.setStrings(&vs, 1); S.setEntryPoint("main"); S.setSourceEntryPoint("main");
        S.setEnvInput(glslang::EShSourceHlsl, EShLangVertex, glslang::EShClientVulkan, 100);
        S.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0); S.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
        const EShMessages m = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules | EShMsgReadHlsl);
        const bool ok = S.parse(GetDefaultResources(), 100, false, m);
        glslang::TProgram P; P.addShader(&S);
        if (!ok || !P.link(m)) { printf("the vertex program is refused:\n%%s\n%%s\n%%s\n", S.getInfoLog(), P.getInfoLog(), vs); bad++; }
        else printf("the vertex program with every kind of constant: fine\n");
    }
    glslang::FinalizeProcess();
    free(vs);
    printf(bad ? "FAILED: %%d\n" : "all fits\n", bad);
    return bad != 0;
}
"""
PROGRAM = r"""
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pc_city_hlsl.h"
char* vs_text(const char** why)
{
    static const char vs[] =
        "cbuffer VPConst : register(b0) {\n    float4 vp_c[512];\n    float4 vp_posscale;\n    float4 vp_posoffset;\n};\n"
        "struct VSInput {\n    float4 a0:ATTR0;\n    float4 a8:ATTR8;\n};\n"
        "struct VSOutput {\n    float4 pos:SV_Position;\n    float4 t0:TEXCOORD0; float4 t1:TEXCOORD1;\n    float4 t8:TEXCOORD8; float4 t9:TEXCOORD9;\n};\n"
        "VSOutput main(VSInput input) {\n    VSOutput Out; float4 o[2]; float4 v[2];\n    v[0]=input.a0; v[1]=input.a8;\n"
        "    o[0] = v[0].x * vp_c[0] + v[0].y * vp_c[1] + v[0].z * vp_c[2] + vp_c[3];\n"
        "    o[1] = v[1] + vp_c[10] + vp_c[11] + vp_c[12] + vp_c[13] + vp_c[14] + vp_c[20] + vp_c[21] + vp_c[22] + vp_c[30] + vp_c[40];\n"
        "    Out.t0 = o[1]; Out.t1 = o[1]; Out.t8 = o[1]; Out.t9 = o[1];\n"
        "    float4 _p = o[0];\n    Out.pos = float4(_p.xyz * vp_posscale.xyz + _p.w * vp_posoffset.xyz, _p.w);\n"
        "    return Out;\n}\n";
    static const struct { uint16_t slot; uint8_t kind, row; } K[] = { { 0, CITY_C_MVP, 0 }, { 1, CITY_C_MVP, 1 }, { 2, CITY_C_MVP, 2 }, { 3, CITY_C_MVP, 3 }, { 10, CITY_C_SCROLL, 0 },
        { 11, CITY_C_SWING, 2 }, { 12, CITY_C_SWING2, 2 }, { 13, CITY_C_PLAY, 4 }, { 14, CITY_C_TINT, 5 }, { 20, CITY_C_LIGHT, 0 }, { 21, CITY_C_LIGHT, 1 }, { 22, CITY_C_LIGHT, 2 },
        { 30, CITY_C_CLASS, 0 }, { 40, CITY_C_MATERIAL, 6 } };
    static struct city_shader S; static struct city_layout L = { 2, 24, { { 0, CITY_F_FLOAT32X3, 0, 0 }, { 8, CITY_F_FLOAT32X3, 12, 0 } } };
    for (uint32_t i = 0; i < sizeof K / sizeof *K; i++) { S.slot[S.ncon] = K[i].slot; S.con[S.ncon].kind = K[i].kind; S.con[S.ncon++].row = K[i].row; }
    S.flags = 1; S.nclass = city_vrows_of(&S).all;
    struct city_vs_info info;
    return city_vs_hlsl(vs, &S, &L, &info, why);
}
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.normpath(os.path.join(HERE, *[".."] * 4, "work", "tmp", "pc_city_anim_test")))
    ap.add_argument("--deps", default=os.path.join(dw.ROOT, "deps"))
    ap.add_argument("--n", default="200000")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    job = open(JOB, encoding="utf-8").read()
    enum = between(job, "    IN_LIGHTS       = 0xC0", "};")
    text = JOB_HEAD + "enum {\n" + enum + "};\n" + between(job, "typedef struct { int32_t q, r; } quot_t;", "/* ----") + \
        between(job, "/* Single numbers (all four lanes the same)", "/* ------") + \
        between(job, "/* How far a scroll has come at time t", "/* ------") + JOB_TAIL
    hl = open(os.path.join(dw.TK, "libs", "video", "pc_city_hlsl.h"), encoding="utf-8").read().replace("\r\n", "\n")
    macro = between(hl, "#define CITY_HLSL_ANIM", "\n\n")
    anim = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', re.sub(r"/\*.*?\*/", "", macro))).replace("\\n", "\n")
    src = {"job.c": text, "shader.cpp": SHADER % anim, "program.c": PROGRAM}
    gl = os.path.join(a.deps, "glslang-install")
    inc = ["-I" + os.path.join(dw.TK, i) for i in dw.INC] + ["-imsvc" + os.path.join(gl, "include")]
    base = ["/nologo", "/DWIN32", "/D_WINDOWS", "/O2", "/DNDEBUG", "-MD", "-w", "/arch:AVX2", "/clang:-ffp-contract=off"]
    jobs = []
    for n, t in src.items():
        with open(os.path.join(a.out, n), "w", encoding="utf-8", newline="\n") as f:
            f.write(t)
        jobs.append((os.path.join(a.out, n), ["-std:c++20", "/EHsc"] if n.endswith(".cpp") else ["/std:c17"]))
    objs = dw.compile_all(jobs, base, inc, a.out)
    libs = [os.path.join(gl, "lib", n) for n in ("glslang.lib", "MachineIndependent.lib", "GenericCodeGen.lib", "OSDependent.lib", "SPIRV.lib", "glslang-default-resource-limits.lib")]
    exe = dw.link(os.path.join(a.out, "test_pc_city_anim.exe"), objs, [f for f in libs if os.path.exists(f)] + ["kernel32.lib", "user32.lib"])
    p = subprocess.run([exe, a.n], capture_output=True, text=True, timeout=600)
    print((p.stdout + p.stderr)[-12000:])
    sys.exit(p.returncode)


if __name__ == "__main__":
    main()
