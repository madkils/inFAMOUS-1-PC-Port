/* The order in which a view draws its parts.
 *
 * Each view sorts its list of parts {material, piece} by four numbers: the material's class (+0x324), the piece, the material's
 * subclass (+0x328) and its number (+0x32C). The game calls the C library's qsort, and that a function for each two parts, which
 * goes through both parts to both materials each time. Here the four numbers are fetched once for each part.
 *
 * Many parts have the same four numbers, and which of them comes first shows (what lies in one plane, what is transparent). So the steps
 * are those of the library: quick sort with the middle of nine, parts like the middle one kept together, insertion below 33, heap sort
 * when it goes too deep. */
#include "game_functions.h"

namespace game {
namespace {

enum : uint32_t { kMostParts = 4096, kByInsertion = 32, kComparePart = 0x000B0608 };

struct Part {
    uint64_t first, second;                                      /* class and piece, subclass and number: in order as they are */
    uint32_t part;
};
Part s_parts[kMostParts];

PC_INLINE int compare(const Part* a, const Part* b)
{
    if (a->first != b->first) return a->first < b->first ? -1 : 1;
    return a->second < b->second ? -1 : a->second != b->second;
}
PC_INLINE void swap(Part* a, Part* b) { const Part t = *a; *a = *b; *b = t; }
PC_INLINE void rotate(Part* a, Part* b, Part* d) { const Part t = *a; *a = *d; *d = *b; *b = t; }      /* a gets d, d gets b, b gets a */
PC_INLINE void order3(Part* a, Part* b, Part* d)
{
    if (compare(b, a) < 0) swap(a, b);
    if (compare(d, b) < 0) swap(b, d);
    if (compare(b, a) < 0) swap(a, b);
}

void sink(Part* all, uint32_t i, uint32_t count)
{
    uint32_t at = i, child = 2 * i + 2;
    if (child > count) return;
    for (; child <= count; child = 2 * at + 2) {                 /* to the bottom, always the larger one goes up */
        if (child == count || compare(all + child, all + child - 1) < 0) child--;
        swap(all + at, all + child);
        at = child;
    }
    while (i < at) {                                             /* and up again to where it belongs */
        const uint32_t above = (at - 1) >> 1;
        if (compare(all + at, all + above) <= 0) break;
        swap(all + above, all + at);
        at = above;
    }
}
void heapSort(Part* all, uint32_t count)
{
    for (uint32_t i = count >> 1; i;) sink(all, --i, count);
    do {
        count--;
        swap(all, all + count);
        sink(all, 0, count);
    } while (count != 1);
}

void sort(Part* begin, uint32_t count, uint32_t limit)
{
    while (count > kByInsertion) {
        if (UNLIKELY(!limit)) { heapSort(begin, count); return; }
        Part *const end = begin + count, *const last = end - 1, *middle = begin + (count >> 1);
        if (count - 1 <= 40) order3(begin, middle, last);
        else {
            const uint32_t step = ((count - 1) >> 3) + 1;
            order3(begin, begin + step, begin + 2 * step);
            order3(middle - step, middle, middle + step);
            order3(last - 2 * step, last - step, last);
            order3(begin + step, middle, last - step);
        }
        Part *same = middle, *over = middle + 1;                 /* same..over: like the middle one */
        while (same > begin && !compare(same - 1, same)) same--;
        while (over < end && !compare(over, same)) over++;
        Part *left = same, *right = over;                        /* left..same: smaller, over..right: larger */
        for (;;) {
            for (; right < end; right++) {
                const int c = compare(same, right);
                if (c > 0) break;
                if (!c) swap(over++, right);
            }
            for (; left > begin; left--) {
                const int c = compare(left - 1, same);
                if (c > 0) break;
                if (!c) swap(--same, left - 1);
            }
            if (left == begin) {
                if (right == end) break;
                if (over == right) swap(over, same);
                else rotate(right, same, over);
                right++;
                same++;
                over++;
            } else if (right == end) {
                left--;
                same--;
                over--;
                if (left == same) swap(same, over);
                else rotate(left, over, same);
            } else swap(right++, --left);
        }
        const uint32_t before = (uint32_t)(same - begin), behind = (uint32_t)(end - over);
        limit = (limit >> 1) + (limit >> 2);
        if (before > behind) {
            sort(over, behind, limit);
            count = before;
        } else {
            sort(begin, before, limit);
            begin = over;
            count = behind;
        }
    }
    for (uint32_t i = 1; i < count; i++) {
        const Part one = begin[i];
        uint32_t to = i;
        while (to && compare(&one, begin + to - 1) < 0) { begin[to] = begin[to - 1]; to--; }
        begin[to] = one;
    }
}

}   /* namespace */

/* 0044A5A8 qsort: list, how many, bytes of each, how to compare. Here only the parts of a view, on the main thread. */
bool parts_sort(ppu_context* c)
{
    const Addr list = argInt(c, 3);
    const uint32_t count = argInt(c, 4);
    if (load32(argInt(c, 6)) != kComparePart || argInt(c, 5) != 4 || !mainThread(c) || count > kMostParts) {
        if (g_checking) return false;
        c->gpr[7] = c->gpr[6]; c->gpr[6] = c->gpr[5]; c->gpr[5] = c->gpr[4];      /* (not a refusal: there are fifty others who sort) */
        callFunction(c, func_00449FC0, (uint32_t)c->lr);
        return true;
    }
    if (count < 2) return true;
    enum : uint32_t { kAhead = 12, kHalf = 0x40000000 };
    uint32_t far = 0;                                            /* the game subtracts: numbers further apart than 31 bits hold would be the wrong way round */
    const auto number = [&](Addr at) -> uint64_t { const uint32_t v = load32(at) + kHalf; far |= v; return v; };
    for (uint32_t i = 0; i < count && i < 2 * kAhead; i++) prefetch(load32(list + 4 * i));
    for (uint32_t i = 0; i < count; i++) {
        if (i + 2 * kAhead < count) prefetch(load32(list + 4 * (i + 2 * kAhead)));
        if (i + kAhead < count) prefetch(load32(load32(list + 4 * (i + kAhead))) + 0x324);
        const Addr part = load32(list + 4 * i), material = load32(part);
        s_parts[i].first = number(material + 0x324) << 32 | number(part + 4);
        s_parts[i].second = number(material + 0x328) << 32 | number(material + 0x32C);
        s_parts[i].part = part;
    }
    if (UNLIKELY(far >> 31)) return false;
    sort(s_parts, count, count);
    for (uint32_t i = 0; i < count; i++) store32(list + 4 * i, s_parts[i].part);
    return true;
}

}   /* namespace game */
