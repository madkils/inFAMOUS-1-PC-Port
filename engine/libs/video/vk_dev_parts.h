/* The optional parts of the Vulkan device: what the port asks for beyond what it cannot do without. A part is the extensions and the
 * feature structs that belong together, and each can be left out by itself: a driver that refuses one of them still gives a device
 * with all the others. (They used to be taken off the end of one list, in an order, so one refusal cost what stood behind it, or
 * took off the wrong one.) What hangs on a part asks vk_parts.on after the device is made.
 *
 * No calls to Vulkan here: `make` and `unmake` are the caller's (rsx_vulkan_backend.c; the test's in tests/test_vk_dev_parts.c). */
#ifndef VK_DEV_PARTS_H
#define VK_DEV_PARTS_H

#include <string.h>
#include <vulkan/vulkan.h>

enum { VK_PARTS_MAX = 16, VK_PART_EXTS = 34, VK_PART_FEATS = 4, VK_PARTS_EXTS = 80 };
typedef struct vk_part {
    const char* name;                    /* for the log: the part, and what is off without it */
    const char* ext[VK_PART_EXTS];       /* the same extension may stand in more than one part */
    void*       feat[VK_PART_FEATS];     /* feature structs for VkDeviceCreateInfo.pNext; their pNext is written here */
    unsigned    n_ext, n_feat;
} vk_part;
typedef struct vk_parts {
    vk_part  p[VK_PARTS_MAX];
    unsigned n;
    unsigned on;                         /* bits: the parts the device was made with */
    unsigned tries;                      /* how often a device was asked for */
} vk_parts;

/* a new part; its number, or -1 when there is no room (then it stays off) */
static inline int vk_parts_add(vk_parts* s, const char* name)
{
    if (s->n >= VK_PARTS_MAX) return -1;
    memset(&s->p[s->n], 0, sizeof s->p[0]);
    s->p[s->n].name = name;
    return (int)s->n++;
}
static inline void vk_part_ext(vk_parts* s, int at, const char* ext)
{
    if (at >= 0 && s->p[at].n_ext < VK_PART_EXTS) s->p[at].ext[s->p[at].n_ext++] = ext;
}
static inline void vk_part_feat(vk_parts* s, int at, void* feat)
{
    if (at >= 0 && s->p[at].n_feat < VK_PART_FEATS) s->p[at].feat[s->p[at].n_feat++] = feat;
}
static inline int vk_part_on(const vk_parts* s, int at) { return at >= 0 && (s->on >> at & 1u); }

/* The extensions (each once, after the `n` that are in `ext` already) and the chain of feature structs for the parts in `mask`. */
static inline unsigned vk_parts_list(vk_parts* s, unsigned mask, const char** ext, unsigned n, unsigned max, void** chain)
{
    void* head = NULL;
    for (unsigned i = 0; i < s->n; i++) {
        if (!(mask >> i & 1u)) continue;
        for (unsigned k = 0; k < s->p[i].n_ext; k++) {
            unsigned j = 0;
            while (j < n && strcmp(ext[j], s->p[i].ext[k])) j++;
            if (j == n && n < max) ext[n++] = s->p[i].ext[k];
        }
        for (unsigned k = 0; k < s->p[i].n_feat; k++) {
            ((VkBaseOutStructure*)s->p[i].feat[k])->pNext = (VkBaseOutStructure*)head;
            head = s->p[i].feat[k];
        }
    }
    *chain = head;
    return n;
}

typedef VkResult (*vk_parts_make)(void* user, unsigned mask);   /* a device with the parts in `mask` */
typedef void (*vk_parts_unmake)(void* user);                    /* ... and away with it again */

/* Make the device with as many of the parts as it takes; s->on says which. `why`: what the driver said to all of them (VK_SUCCESS when
 * it took them). Not VK_SUCCESS: the card gives no device even without any, which takes two tries. One device at a time exists. */
static inline VkResult vk_parts_device(vk_parts* s, vk_parts_make make, vk_parts_unmake unmake, void* user, VkResult* why)
{
    const unsigned all = (1u << s->n) - 1u;
    s->on = all; s->tries = 1;
    VkResult r = make(user, all);
    *why = r;
    if (r == VK_SUCCESS || !s->n) return r;
    s->on = 0; s->tries++;
    if ((r = make(user, 0)) != VK_SUCCESS || s->n == 1) return r;
    unmake(user);
    for (unsigned i = 0; i < s->n; i++) {            /* it is one of them, nearly always */
        s->on = all & ~(1u << i); s->tries++;
        if (make(user, s->on) == VK_SUCCESS) return VK_SUCCESS;
    }
    unsigned have = 0;                               /* more than one: each is kept that the device takes beside those before it */
    int made = 0;
    for (unsigned i = 0; i < s->n; i++) {
        if (made) unmake(user);
        s->tries++;
        made = make(user, have | 1u << i) == VK_SUCCESS;
        if (made) have |= 1u << i;
    }
    s->on = have;
    if (made) return VK_SUCCESS;
    s->tries++;
    return make(user, have);
}

#endif
