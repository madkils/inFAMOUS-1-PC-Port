/* A driver that refuses optional parts of the device: it gets a device with all the others (vk_dev_parts.h). No Vulkan, no GPU.
 * python -I one_file_win.py test_vk_dev_parts.c -I <Vulkan-Headers>/include */
#include <stdio.h>
#include <stdlib.h>
#include "../vk_dev_parts.h"

static int bad;
#define CK(c, ...) do { if (!(c) && bad++ < 20) { printf("FAILED line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { vk_parts* s; const char* refused[8]; unsigned no[8], n_no; int dead, live, made, gone; const char* ext[VK_PARTS_EXTS]; unsigned n_ext; void* chain; } card;
static VkResult make(void* u, unsigned mask)
{
    card* c = (card*)u;
    CK(!c->live, "two devices at once");
    if (c->dead) return VK_ERROR_INITIALIZATION_FAILED;
    c->ext[0] = "swapchain";
    c->n_ext = vk_parts_list(c->s, mask, c->ext, 1, VK_PARTS_EXTS, &c->chain);
    for (unsigned k = 0; k < c->n_no; k++) if ((mask & c->no[k]) == c->no[k]) return VK_ERROR_FEATURE_NOT_PRESENT;   /* these parts together */
    for (unsigned k = 0; k < 8 && c->refused[k]; k++) for (unsigned i = 0; i < c->n_ext; i++) if (!strcmp(c->ext[i], c->refused[k])) return VK_ERROR_EXTENSION_NOT_PRESENT;
    c->live = 1; c->made++;
    return VK_SUCCESS;
}
static void unmake(void* u) { card* c = (card*)u; CK(c->live, "no device to take away"); c->live = 0; c->gone++; }

static VkBaseOutStructure f[24];
static void parts(vk_parts* s, unsigned n)
{
    static char name[16][32];
    memset(s, 0, sizeof *s);
    for (unsigned i = 0; i < n; i++) {
        snprintf(name[i], sizeof name[i], "e%u", i);
        const int p = vk_parts_add(s, name[i]);
        vk_part_ext(s, p, name[i]);
        if (i == 0 || i == 2) vk_part_ext(s, p, "shared");
        if (i == 1) vk_part_ext(s, p, "swapchain");
        vk_part_feat(s, p, &f[i]);
        if (i == 3) vk_part_feat(s, p, &f[20]);
    }
}
static void look(const card* c, unsigned on)      /* what the last device was asked for */
{
    unsigned want = 0, chained = 0, twice = 0, n = 0;
    for (unsigned i = 0; i < c->s->n; i++) if (on >> i & 1u) want |= 1u << i | (i == 3 ? 1u << 20 : 0u);
    for (const VkBaseOutStructure* b = (const VkBaseOutStructure*)c->chain; b && n < 64; b = b->pNext, n++) {
        if (chained >> (b - f) & 1u) twice = 1;
        chained |= 1u << (b - f);
    }
    CK(chained == want && !twice && n < 64, "chain %x, wanted %x", chained, want);
    for (unsigned i = 0; i < c->n_ext; i++) for (unsigned j = 0; j < i; j++) CK(strcmp(c->ext[i], c->ext[j]), "%s twice", c->ext[i]);
    for (unsigned i = 0; i < c->s->n; i++) {
        unsigned in = 0;
        for (unsigned j = 0; j < c->n_ext; j++) in += !strcmp(c->ext[j], c->s->p[i].name);
        CK(in == (on >> i & 1u), "extension of part %u: %u times", i, in);
    }
}
static unsigned run(card* c, unsigned n, VkResult want)
{
    static vk_parts s;
    VkResult why;
    parts(&s, n);
    c->s = &s;
    const VkResult r = vk_parts_device(&s, make, unmake, c, &why);
    CK(r == want, "result %d, not %d", (int)r, (int)want);
    CK(c->live == (r == VK_SUCCESS) && c->made == c->gone + c->live, "made %d, taken away %d, there %d", c->made, c->gone, c->live);
    if (r == VK_SUCCESS) look(c, s.on);
    return s.on;
}

int main(void)
{
    enum { N = 12 };
    const unsigned all = (1u << N) - 1u;
    { card c = { 0 }; CK(run(&c, N, VK_SUCCESS) == all && c.s->tries == 1, "nothing refused: %u tries", c.s->tries); }
    { card c = { 0 }; CK(run(&c, 0, VK_SUCCESS) == 0, "no parts at all"); }
    { card c = { 0 }; c.dead = 1; run(&c, N, VK_ERROR_INITIALIZATION_FAILED); CK(c.s->tries == 2, "a dead card took %u tries", c.s->tries); }
    char nm[8][8];
    for (unsigned i = 0; i < N; i++) {                                    /* each by itself: all the others stay */
        card c = { 0 }; snprintf(nm[0], 8, "e%u", i); c.refused[0] = nm[0];
        const unsigned on = run(&c, N, VK_SUCCESS);
        CK(on == (all & ~(1u << i)), "part %u refused: %x stay", i, on);
        CK(c.s->tries <= 2 + N, "%u tries", c.s->tries);
    }
    for (unsigned i = 0; i < N; i++) for (unsigned j = 0; j < i; j++) {   /* two */
        card c = { 0 }; snprintf(nm[0], 8, "e%u", i); snprintf(nm[1], 8, "e%u", j); c.refused[0] = nm[0]; c.refused[1] = nm[1];
        const unsigned on = run(&c, N, VK_SUCCESS);
        CK(on == (all & ~(1u << i) & ~(1u << j)), "parts %u and %u refused: %x stay", i, j, on);
    }
    for (unsigned i = 0; i < N; i++) for (unsigned j = 0; j < i; j++) {   /* two that do not go together: one of them stays */
        card c = { 0 }; c.no[c.n_no++] = 1u << i | 1u << j;
        const unsigned on = run(&c, N, VK_SUCCESS);
        CK(__builtin_popcount(on) == N - 1, "%u with %u refused: %x stay", i, j, on);
    }
    { card c = { 0 }; c.refused[0] = "shared"; CK(run(&c, N, VK_SUCCESS) == (all & ~5u), "an extension of two parts"); }
    srand(1);
    for (int k = 0; k < 20000; k++) {                                     /* any: what stays is taken, and nothing more would be */
        card c = { 0 }; const unsigned n = 1u + (unsigned)rand() % VK_PARTS_MAX;
        c.n_no = 1u + (unsigned)rand() % 5u;
        for (unsigned q = 0; q < c.n_no; q++) { c.no[q] = 1u << (unsigned)rand() % n; if (rand() % 3 == 0) c.no[q] |= 1u << (unsigned)rand() % n; }
        const unsigned on = run(&c, n, VK_SUCCESS);
        for (unsigned i = 0; i < n; i++) if (!(on >> i & 1u)) {
            int ok = 1;
            for (unsigned q = 0; q < c.n_no; q++) ok &= ((on | 1u << i) & c.no[q]) != c.no[q];
            CK(!ok, "part %u was left out though the device takes it (%x of %u)", i, on, n);
        }
    }
    { vk_parts s; memset(&s, 0, sizeof s); int p = 0; for (int i = 0; i < 20; i++) p = vk_parts_add(&s, "x"); vk_part_ext(&s, p, "y"); vk_part_feat(&s, p, f);
      CK(p == -1 && s.n == VK_PARTS_MAX && !vk_part_on(&s, p), "no room"); }
    printf(bad ? "%d FAILED\n" : "test_vk_dev_parts: ok\n", bad);
    return bad ? 1 : 0;
}
