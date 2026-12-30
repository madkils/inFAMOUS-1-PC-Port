/* rsx_wide_places.inc -- where a draw of the HUD or of a page belongs in a picture that is not 16:9 (PS3RECOMP_WIDE_FILL=3; included by
 * rsx_draw_engine.c, and by engine/tests/test_wide_places.c with recorded boxes). Only numbers come in and go out: a draw's box in the
 * 16:9 (-1 .. 1), the title's word (ps3emu/title_hud.h), whether the world runs.
 *
 * In play, what lives at one side of the 16:9 goes towards that side of the picture, all of it together: the health with its ring, line,
 * ink and name. The title says which pieces may go and how far (THUD_ASK); where they are is seen here. A box that reaches the outer eighth,
 * stays in its own third (or lies in the very corner) and within the 16:9 begins a corner's group (what reaches past the screen, blood and dirt, would make it as
 * large as the screen); what touches the group is part of it, and so is a chain of small pieces that hangs on it (the line of energy,
 * past the middle of the screen when it is long). Worked out at the end of a frame for the next one.
 *
 * A page (map, powers, pause, a message) stands in the middle as one thing: nothing of it goes to a side. Position cannot tell its pieces
 * from the HUD's, for the legend of the map lies where the small map was; the time can. A page is there while the world stands, or while a
 * sheet is drawn: a textured layer from side to side that is not as high as the screen. A piece that was not there before is the page's.
 * It counts from the page's first frame: the game slides its pages in and out while the world still runs. The HUD's own pieces go on being
 * where they were, so nothing jumps while they fade out and in.
 *
 * The background of a page is one piece of the title's in many parts: strips from side to side, half sheets, dirt. So is the blood round the
 * screen in play. The part from side to side is made as wide as the picture, so all the others that cross the 16:9's edge are, too, whether
 * they stand still or not; pinned, they ended there with a straight line. Other pieces of a page that stick out a little (ink round a box, a
 * portrait) stay in their place and are drawn without that edge.
 *
 * PS3RECOMP_WIDE_PAGES=0: without the pages and all that is said of them; the boxes alone decide. */

#define WP_BOXES 384u
#define WP_KEEP 2000u                     /* ms of play a piece, a group or a text is remembered without being seen */
#define WP_PAGE_MS 300u                   /* a page is over so long after its last sheet */
#define WP_RUN_MS 20000u                  /* the world runs under a sheet, a card at a mission's end: longer than this and it is no page */
enum { WP_PIN = 0, WP_CUT = 3, WP_CAMERA = 5, WP_WHOLE = 8 };   /* `filled` in the HUD block; a layer's own number comes with the draw */

typedef struct {
    float cb[4];                          /* x0 x1 y0 y1 */
    u32 word, tex_mask;
    int layer;                            /* what to give back for a draw that fills */
    int matrix, ui, shape;                /* has a matrix; is a UI quad; eng_wide_vp_shape, for a draw the title says nothing of */
} wp_draw;

typedef struct { float box[4]; u32 since, seen; u8 end, page, sheet; } wp_piece;     /* since: a frame + 1; end: 0, or corner + 1; sheet: a part of it went from side to side */
static struct {
    u32 frame, clock, hold_since, run;    /* clock: ms of play */
    u64 ns, sheet_ns;
    int wide, world, page, closed;        /* page: one is there; closed: nothing new joins a side */
    float box[WP_BOXES][4]; u16 id[WP_BOXES]; u8 corner[WP_BOXES], in[WP_BOXES]; u32 n;     /* this frame's; in: corner + 1 */
    struct { float box[4]; u32 seen; int on; } group[4];                                    /* bit 0: right or upper, bit 1: the half across that */
    struct { float box[4]; u32 seen; } text[8];
    wp_piece piece[THUD_ID_MASK + 1u];    /* by the title's number */
} s_wp;
static int s_wp_pages = 1, s_wp_log;

static int wp_touch(const float* a, const float* b)
{
    return a[0] <= b[1] + 0.04f && a[1] >= b[0] - 0.04f && a[2] <= b[3] + 0.12f && a[3] >= b[2] - 0.12f;
}
static int wp_within(const float* a, const float* b, float x, float y)
{
    return a[0] >= b[0] - x && a[1] <= b[1] + x && a[2] >= b[2] - y && a[3] <= b[3] + y;
}
static void wp_join(float* a, const float* b)
{
    if (b[0] < a[0]) a[0] = b[0];
    if (b[1] > a[1]) a[1] = b[1];
    if (b[2] < a[2]) a[2] = b[2];
    if (b[3] > a[3]) a[3] = b[3];
}
static int wp_small(const float* b) { return b[1] - b[0] < 0.15f && b[3] - b[2] < 0.25f; }

/* the last frame's boxes: the corners' groups */
static void wp_groups(u32 frame)
{
    static u32 s_said[4];
    static u16 queue[WP_BOXES];
    for (u32 c = 0; c < 4u; c++) {
        float u[4] = { 9.0f, -9.0f, 9.0f, -9.0f }; int any = 0;
        for (u32 i = 0; i < s_wp.n; i++)                             /* (a chain's pieces do not make the group larger) */
            if (s_wp.corner[i] == c && s_wp.in[i] == c + 1u && (!s_wp_pages || !wp_small(s_wp.box[i]) || fabsf(s_wp.box[i][0] + s_wp.box[i][1]) > 1.2f)) { wp_join(u, s_wp.box[i]); any = 1; }
        for (int more = any; more;) {
            more = 0;
            for (u32 i = 0; i < s_wp.n; i++)
                if (s_wp.corner[i] == c && !s_wp.in[i] && wp_touch(s_wp.box[i], u)) {
                    s_wp.in[i] = (u8)(c + 1u); more = 1;
                    if (!s_wp_pages || !wp_small(s_wp.box[i])) wp_join(u, s_wp.box[i]);
                }
        }
        if (any) {
            if (s_wp_log && (!s_wp.group[c].on || frame - s_said[c] > 600u)) {
                s_said[c] = frame;
                fprintf(stderr, "[hud] frame %u: the pieces at the %s side, %s: x %.2f .. %.2f, y %.2f .. %.2f of the 16:9\n", frame, c & 1u ? "right (upper)" : "left (lower)",
                        c & 2u ? "upper (right) half" : "lower (left) half", (double)u[0], (double)u[1], (double)u[2], (double)u[3]);
            }
            memcpy(s_wp.group[c].box, u, sizeof u); s_wp.group[c].seen = s_wp.clock; s_wp.group[c].on = 1;
        }
        else if (s_wp.clock - s_wp.group[c].seen > WP_KEEP) s_wp.group[c].on = 0;
    }
    if (!s_wp_pages) return;
    /* the chains: small pieces one beside the other, each looked at once */
    u32 have = 0, open = 0;
    for (u32 i = 0; i < s_wp.n; i++) if (wp_small(s_wp.box[i])) { if (s_wp.in[i]) queue[have++] = (u16)i; else open++; }
    for (u32 q = 0; q < have && open; q++) {
        const u32 a = queue[q];
        for (u32 i = 0; i < s_wp.n; i++) {
            if (s_wp.in[i] || !wp_small(s_wp.box[i]) || !wp_touch(s_wp.box[i], s_wp.box[a])) continue;
            wp_piece* p = &s_wp.piece[s_wp.id[i]];
            s_wp.in[i] = s_wp.in[a]; queue[have++] = (u16)i; open--;
            p->end = s_wp.in[a]; p->seen = s_wp.clock;
        }
    }
}

/* before a frame's first draw */
static void wp_frame(u32 frame, u64 ns, int world, int wide)
{
    if (wide != s_wp.wide) { memset(&s_wp, 0, sizeof s_wp); s_wp.wide = wide; }         /* the picture has another shape: other sides */
    const u64 gone = (ns - s_wp.ns) / 1000000u;
    const u32 dt = gone > 100u ? 100u : (u32)gone;
    if (!s_wp.closed) s_wp.clock += dt;
    if (s_wp.n && !(s_wp.page && s_wp.hold_since == s_wp.frame)) wp_groups(frame);      /* (the frame in which a page began is no measure) */
    s_wp.n = 0; s_wp.frame = frame; s_wp.ns = gone > 100u ? ns : s_wp.ns + gone * 1000000u; s_wp.world = world;      /* (what is left of a millisecond counts next time) */
    const int sheet = s_wp.sheet_ns && ns - s_wp.sheet_ns < (u64)WP_PAGE_MS * 1000000u, page = sheet || !world;
    if (page && !s_wp.page) { s_wp.hold_since = frame; s_wp.run = 0; }
    if (page) s_wp.run = world ? s_wp.run + dt : 0u;
    s_wp.page = page;
    s_wp.closed = page && s_wp.run < WP_RUN_MS;
}
static void wp_note(const float* b, u32 corner, u32 id, u32 in)
{
    if (s_wp.n >= WP_BOXES) return;
    memcpy(s_wp.box[s_wp.n], b, sizeof s_wp.box[0]); s_wp.id[s_wp.n] = (u16)id;
    s_wp.corner[s_wp.n] = (u8)corner; s_wp.in[s_wp.n++] = (u8)in;
}
static u32 wp_corner(const float* b, int wide)
{
    const u32 x = b[0] + b[1] > 0.0f, y = b[2] + b[3] > 0.0f;
    return wide ? x | y << 1 : y | x << 1;
}
/* within the screen: only such a piece may say where a group is */
static int wp_inside(const float* b)
{
    static const float screen[4] = { -1.0f, 1.0f, -1.0f, 1.0f };
    return !s_wp_pages || wp_within(b, screen, 0.1f, 0.1f);
}

/* a piece that may go is drawn: 1 = it is a page's */
static int wp_of_page(wp_piece* p, const float* b)
{
    if (!p->since || s_wp.clock - p->seen > WP_KEEP || (p->page && !s_wp.closed)) { p->since = s_wp.frame + 1u; p->end = p->page = 0; memcpy(p->box, b, sizeof p->box); }
    p->seen = s_wp.clock;
    if (!s_wp.closed) { wp_join(p->box, b); return 0; }
    if (!s_wp_pages) return 0;
    if (p->page) return 1;
    if (p->since > s_wp.hold_since) { p->page = 1; p->end = 0; return 1; }
    return !wp_within(b, p->box, 0.15f, 0.15f);      /* another piece with the same number */
}

/* the way a piece goes: -1, 0, 1 */
static int wp_side(wp_piece* p, const float* b, u32 id, int wide)
{
    const u32 at = wp_corner(b, wide), c = p->end ? p->end - 1u : at, e = c & 1u;
    const float lo = b[wide ? 0 : 2], hi = b[wide ? 1 : 3];
    const float outer = e ? hi : -lo, inner = e ? lo : -hi;
    if (s_wp.closed) return p->end && wp_within(b, p->box, 0.15f, 0.15f) ? (e ? 1 : -1) : 0;
    /* how near to the middle: a long line of energy ends past it, in small pieces; words that begin at the side are something else */
    const int bead = wp_small(b), middle = inner < (p->end ? (bead && s_wp_pages ? -0.6f : -0.25f) : hi - lo < 0.2f ? -0.05f : 0.1f);
    /* in a tall picture what stands in the middle of a line (words, a hint) is no corner's */
    const float up = b[2] + b[3] > 0.0f ? b[2] : -b[3], high = b[2] + b[3] > 0.0f ? b[3] : -b[2];     /* (a wide one that lies in the very corner, too) */
    const int first = !middle && outer > 0.75f && (inner > (wp_inside(b) ? 0.3f : 0.1f) || (s_wp_pages && wide && inner > 0.1f && up > 0.3f && high > 0.75f)) && (wide || b[0] > 0.0f || b[1] < 0.0f);
    const int goes = !middle && (first || p->end || (s_wp.group[c].on && wp_touch(b, s_wp.group[c].box)));
    if (wp_inside(b) && (!middle || bead)) wp_note(b, at, id, (first && at == c) || (goes && bead) ? c + 1u : 0u);
    if (!goes) { if (inner < -0.6f) p->end = 0; return 0; }          /* (it has gone to the other side) */
    p->end = (u8)(c + 1u);
    return e ? 1 : -1;
}

/* a text (or another small thing) of which the title says nothing: it goes with the group in whose box it stands, the name under the health.
 * marked: it stands at something in the world */
static int wp_text(const float* b, int wide)
{
    if (b[1] - b[0] > 0.6f || b[3] - b[2] > 0.25f) return -1;
    const u32 c = wp_corner(b, wide);
    if (!s_wp.group[c].on) return -1;
    u32 k = 8u, old = 0u;
    for (u32 i = 0; i < 8u && k == 8u; i++) {
        if (s_wp.text[i].seen && wp_within(b, s_wp.text[i].box, 0.01f, 0.01f) && s_wp.clock - s_wp.text[i].seen <= WP_KEEP) k = i;
        if (s_wp.text[i].seen < s_wp.text[old].seen) old = i;
    }
    if (s_wp.closed) return k < 8u ? (int)c : -1;
    if (!wp_within(b, s_wp.group[c].box, 0.04f, 0.12f)) return -1;
    if (k == 8u) memcpy(s_wp.text[k = old].box, b, sizeof s_wp.text[0].box);
    s_wp.text[k].seen = s_wp.clock ? s_wp.clock : 1u;
    return (int)c;
}
static int eng_wide_marked(const float* c, int inside);

/* a draw after the composite: how it fills (0: it stays 16:9), and *move, how much of the free side it is moved by */
static int wp_place(const wp_draw* d, int* move)
{
    const int wide = s_wp.wide;
    static int s_reach;                                              /* how far the pieces at a side go, as the title said last */
    const float* const cb = d->cb;
    const u32 word = d->word, id = word >> THUD_ID_SHIFT & THUD_ID_MASK;
    const int told = (word & THUD_TOLD) != 0, asks = told && (word & THUD_ASK), reach = (int)(s16)(word & 0xFFFFu);
    const u32 more = d->tex_mask & (d->tex_mask - 1u);               /* more than one texture; three are a film's */
    const int film = (more & (more - 1u)) != 0u;
    const int across = cb[0] <= -0.98f && cb[1] >= 0.98f, down = cb[2] <= -0.98f && cb[3] >= 0.98f;
    wp_piece* const p = asks ? &s_wp.piece[id] : NULL;
    *move = asks ? 0 : reach;
    if (s_wp_pages && p && d->tex_mask && !film && across) {
        p->sheet = 1;
        if (!s_wp.page && !down) {                                   /* not as high as the screen: a page's */
            s_wp.page = s_wp.closed = 1; s_wp.hold_since = s_wp.frame; s_wp.run = 0;
            if (s_wp_log) fprintf(stderr, "[hud] frame %u: a page, its background is piece %03X\n", s_wp.frame, id);
        }
        if (!down) s_wp.sheet_ns = s_wp.ns;
    }
    const int page = p && wp_of_page(p, cb);
    if ((wide ? across : down || (across && (cb[2] <= -0.98f || cb[3] >= 0.98f))) && !(word & THUD_WHOLE) &&
        ((told && !film) || !more || (across && down && s_wp.world)))
        return d->layer;
    if (!asks && reach) {                                            /* the title has said where it goes: what touches it goes along */
        if (!s_wp.closed && wp_inside(cb)) { const u32 c = wp_corner(cb, wide); if ((c & 1u) == (reach > 0)) wp_note(cb, c, 0u, c + 1u); }
        return WP_PIN;
    }
    if (asks) s_reach = reach;
    if (d->matrix && !page && eng_wide_marked(cb, 0)) return WP_WHOLE;
    const float from = cb[wide ? 0 : 2], to = cb[wide ? 1 : 3];
    const int lo = from < -1.001f, hi = to > 1.001f;
    if (lo != hi && s_wp_pages && p && p->sheet && !(word & THUD_WHOLE)) return d->layer;
    if (page) {
        return lo != hi && d->matrix && from + to > -1.8f && from + to < 1.8f && (lo ? -from : to) < 1.25f ? WP_WHOLE : WP_PIN;
    }
    if (lo != hi) {
        if (word & THUD_EDGE) {
            if (to - from >= 1.0f && !(word & THUD_WHOLE)) return d->layer;      /* half the screen and more: moved, it would leave a hole */
            *move = hi ? THUD_MOVE_MAX : -THUD_MOVE_MAX;
            return WP_PIN;
        }
        if (d->ui && !told) return WP_CUT;
    }
    if (asks && reach) *move = wp_side(p, cb, id, wide) * reach;
    else if (!told && s_wp_pages) {
        if (d->shape == 1) return WP_CAMERA;                         /* the world's own: smoke, sparks. Its places are the whole picture's */
        if (d->shape == 2 && s_reach) {
            const int c = wp_text(cb, wide);
            if (c >= 0 && !eng_wide_marked(cb, 1)) *move = c & 1 ? s_reach : -s_reach;
        }
    }
    return WP_PIN;
}
