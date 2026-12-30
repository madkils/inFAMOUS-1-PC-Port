/* Numbers: the C library's sine, arc tangent and rounding, the game's random numbers and turns.
 *
 * The C library's functions are series of a few terms, each step rounded to float: another library's results differ in
 * the last bit now and then, so these are the PS3's own steps. A product of two floats is exact in double; "a*b + c in
 * one step" is therefore the sum in double, then the rounding to float, with FMA3 and without it, as in the translated
 * code. */
#include "game_functions.h"
#include "math3d.h"

namespace game {
namespace {

PC_INLINE float step(float a, float b, float c) { return (float)((double)a * (double)b + (double)c); }        /* a*b + c */
PC_INLINE float stepBack(float a, float b, float c) { return (float)((double)a * (double)b - (double)c); }    /* a*b - c */

/* a float argument; false: no float, or not finite (the C library notes an error for some of these) */
PC_INLINE bool argFloat(const ppu_context* c, int r, float* f)
{
    const double d = c->fpr[r];
    *f = (float)d;
    return LIKELY((double)*f == d && __builtin_fabsf(*f) <= 3.40282347e+38f);
}
PC_INLINE void returnFloat(ppu_context* c, float f) { c->fpr[1] = (double)f; }

constexpr float kSmall = 0x1p-12f;                               /* below this an angle is its own sine */

/* x mod y for y > 0, exact, with the sign of x; false: too many times y for this way.
 * times * y has at most 28 + 24 bits, and what is left has 24: both exact in double. The quotient is only ever rounded up
 * to a whole number, never down past one. */
PC_INLINE bool remainder(float x, float y, float* r)
{
    const double a = __builtin_fabs((double)x), b = (double)y;
    const double times = _mm_cvtsd_f64(_mm_round_sd(_mm_setzero_pd(), _mm_set_sd(a / b), _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC));
    if (UNLIKELY(!(times < 0x1p28))) return false;
    double rest = a - times * b;
    if (rest < 0.0) rest += b;
    *r = __builtin_copysignf((float)rest, x);
    return true;
}

/* The random numbers (ISAAC): {a, b, c, 256 words, how many of the results are used, 256 results} */
constexpr Addr kRandom = 0x00967BB0;
enum : uint32_t { kRandomUsed = 0x40C, kRandomResults = 0x410 };
uint32_t nextRandom(ppu_context* c)
{
    uint32_t used = load32(kRandom + kRandomUsed);
    if (UNLIKELY(used > 255)) {                                  /* the next 256 */
        c->gpr[3] = kRandom;
        callFunction(c, func_00387450, 0x00387604);
        used = load32(kRandom + kRandomUsed);
    }
    store32(kRandom + kRandomUsed, used + 1);
    return load32(kRandom + kRandomResults + used * 4);
}

}   /* namespace */

/* 00445BB0 sin(f1 + r4 quarter turns): r4 = 0 the sine, 1 the cosine */
bool sine_float(ppu_context* c)
{
    float x;
    if (!argFloat(c, 1, &x)) return false;
    const uint32_t quarters = argInt(c, 4);
    if (x == 0.0f) { if (quarters) returnFloat(c, 1.0f); return true; }
    if (UNLIKELY((double)x < -40.7 || (double)x > 40.7) && !remainder(x, fromBits(0x40C90FDB), &x)) return false;
    const float q = x * fromBits(0x3F22F983);                    /* 2 / pi */
    const int32_t n = q > 0.0f ? _mm_cvttss_si32(_mm_set_ss(q + 0.5f)) : _mm_cvttss_si32(_mm_set_ss(q - 0.5f));
    const float g = step((float)n, fromBits(0xB3A22169), step((float)n, fromBits(0xBFC90FDA), x));
    const uint32_t k = ((uint32_t)n & 3) + quarters;
    float r;
    if (-kSmall < g && g < kSmall) {
        r = k & 1 ? 1.0f : g;
    } else {
        const float g2 = g * g;
        if (k & 1) r = step(g2, stepBack(g2, step(g2, fromBits(0xBAB24993), fromBits(0x3D2AA036)), fromBits(0x3EFFFFDF)), 1.0f);
        else r = step(g * g2, stepBack(g2, step(g2, fromBits(0xB94C8C6E), fromBits(0x3C088342)), fromBits(0x3E2AAAA1)), g);
    }
    returnFloat(c, k & 2 ? -r : r);
    return true;
}

/* 00444270 atan2(f1 = y, f2 = x) */
bool arc_tangent2_float(ppu_context* c)
{
    float y, x;
    if (!argFloat(c, 1, &y) || !argFloat(c, 2, &x)) return false;
    /* which eighth of the turn: 1 the series starts from pi / 6, 2 from the other axis, 4 from behind, 8 below */
    static const uint32_t kStart[8] = {0, 0x3F060A92, 0x3FC90FDB, 0x3F860A92, 0x3FC90FDB, 0x40060A92, 0x40490FDB, 0x40278D36};
    uint32_t part = 0;
    if (bitsOf(y) >> 31) { part = 8; y = -y; }
    if (bitsOf(x) >> 31) { part ^= 6; x = -x; }
    float t;
    if (x >= y) t = x == 0.0f ? 0.0f : y / x;
    else { part ^= 2; t = x / y; }
    if (t > fromBits(0x3E8930A3)) {
        const float root3 = fromBits(0x3FDDB3D7);
        part |= 1;
        t = stepBack(t, root3, 1.0f) / (t + root3);
    }
    if (t < -kSmall || t > kSmall) {
        const float t2 = t * t, t3 = t * t2;
        t = step(t3, fromBits(0x3F03D56A), t) / step(t2, step(t2, fromBits(0x3DA9942B), fromBits(0x3F592AB8)), 1.0f);
    }
    if (part & 2) t = -t;
    t += fromBits(kStart[part & 7]);
    returnFloat(c, part & 8 ? -t : t);
    return true;
}

/* 00444738 floor(f1) */
bool floor_float(ppu_context* c)
{
    float x;
    if (!argFloat(c, 1, &x)) return false;
    returnFloat(c, first(_mm_floor_ss(_mm_setzero_ps(), _mm_set_ss(x))));
    return true;
}

/* 00387640 a random whole number from r3 to r4 */
bool random_int(ppu_context* c)
{
    const uint32_t lo = argInt(c, 3), many = argInt(c, 4) - lo + 1;
    if (UNLIKELY(!many)) return false;
    returnInt(c, (int32_t)(nextRandom(c) % many + lo));
    return true;
}

/* 003876A8 a random number between f1 and f2 */
bool random_float(ppu_context* c)
{
    float lo, hi;
    if (!argFloat(c, 1, &lo) || !argFloat(c, 2, &hi)) return false;
    if (lo == hi) return true;                                   /* (and none is used up) */
    const float scale = (hi - lo) * 0x1p-32f;
    if (UNLIKELY(!(__builtin_fabsf(scale) <= 1.0e30f))) return false;
    returnFloat(c, step((float)(double)nextRandom(c), scale, lo));
    return true;
}

/* 003885C0 an angle, brought between -pi and pi */
bool angle_wrap(ppu_context* c)
{
    float x;
    if (!argFloat(c, 1, &x)) return false;
    const float half = fromBits(0x40490FDB), turn = fromBits(0x40C90FDB);
    if (x < -half || x > half) {
        float r;
        if (UNLIKELY(!remainder(x + half, turn, &r))) return false;
        x = (r >= 0.0f ? r : r + turn) - half;
    }
    returnFloat(c, x);
    return true;
}

/* 0037F948 the matrix that turns by f1 around the axis v2 (r3 = to) */
bool matrix_from_axis(ppu_context* c)
{
    float angle;
    const Vec axis = w0(argVec(c, 2));
    if (!argFloat(c, 1, &angle) || !(__builtin_fabsf(angle) < 1e6f) || !finite(axis)) return false;
    /* both at once, on the vector unit: the C library's series, but each step rounded only once (mulAdd) */
    const float q = angle * fromBits(0x3F22F983);
    const int32_t n = _mm_cvttss_si32(_mm_set_ss(q + __builtin_copysignf(0.5f, q)));
    const float g = -mulAdd((float)n, fromBits(0x33A22169), mulAdd((float)n, fromBits(0x3FC90FDA), -angle));
    const float g2 = g * g;
    const float s = mulAdd(mulAdd(mulAdd(g2, fromBits(0xB94C8C6E), fromBits(0x3C088342)), g2, fromBits(0xBE2AAAA1)), g2 * g + 0.0f, g);
    const float k = mulAdd(mulAdd(mulAdd(g2, fromBits(0xBAB24993), fromBits(0x3D2AA036)), g2, fromBits(0xBEFFFFDF)), g2, 1.0f);
    const float sine = (n & 2 ? -1.0f : 1.0f) * (n & 1 ? k : s), cosine = ((n + 1) & 2 ? -1.0f : 1.0f) * (n & 1 ? s : k);

    const Vec across = mul(axis, splat(sine)), back = sub(zero(), across), co = _mm_set_ss(cosine);
    const Wide rest = widenSplat(sub(one(), splat(cosine)));
    /* cos, z, -y   -z, cos, x   y, -x, cos */
    const Vec x = _mm_blend_ps(_mm_blend_ps(co, _mm_shuffle_ps(across, across, _MM_SHUFFLE(3, 3, 2, 3)), 2), _mm_shuffle_ps(back, back, _MM_SHUFFLE(3, 1, 3, 3)), 4);
    const Vec y = _mm_blend_ps(_mm_blend_ps(_mm_shuffle_ps(co, co, _MM_SHUFFLE(1, 1, 0, 1)), _mm_shuffle_ps(back, back, _MM_SHUFFLE(3, 3, 3, 2)), 1),
                               _mm_shuffle_ps(across, across, _MM_SHUFFLE(3, 0, 3, 3)), 4);
    const Vec z = _mm_blend_ps(_mm_blend_ps(_mm_shuffle_ps(co, co, _MM_SHUFFLE(1, 0, 1, 1)), _mm_shuffle_ps(across, across, _MM_SHUFFLE(3, 3, 3, 1)), 1),
                               _mm_shuffle_ps(back, back, _MM_SHUFFLE(3, 3, 0, 3)), 2);
    const Mat4 m = {mulAdd(widen(mul(axis, lane<0>(axis))), rest, widen(x)), mulAdd(widen(mul(axis, lane<1>(axis))), rest, widen(y)),
                    mulAdd(widen(mul(axis, lane<2>(axis))), rest, widen(z)), _mm_setr_ps(0, 0, 0, 1)};
    if (!numbers(m)) return false;
    const Addr to = argInt(c, 3);
    storeMat4(to, m);
    returnAddr(c, to);
    return true;
}

}   /* namespace game */
