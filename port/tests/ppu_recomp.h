/* A stand-in for the engine's ppu_recomp.h, for the tests in this folder: a small guest memory without pages or watchers. */
#pragma once
#include <stdint.h>
#include <stdlib.h>

union ppu_vr { uint32_t w[4]; };
struct ppu_context { uint64_t gpr[32]; double fpr[32]; ppu_vr vr[32]; uint64_t lr; uint32_t thread_id; };

extern uint8_t* g_mem;                      /* 16 MB from address 0 */
extern int g_writes;                        /* how often it was written to */
static inline uint8_t* mem_at(uint32_t a, uint32_t n) { if (a < 0x10000u || a + n > 0x1000000u) abort(); return g_mem + a; }
static inline uint8_t vm_read8(uint64_t a) { return *mem_at((uint32_t)a, 1); }
static inline uint32_t vm_read32(uint64_t a) { const uint8_t* p = mem_at((uint32_t)a, 4); return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static inline void vm_write32(uint64_t a, uint32_t v)
{
    uint8_t* p = mem_at((uint32_t)a, 4);
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
    g_writes++;
}
static inline void vm_write8(uint64_t a, uint8_t v) { *mem_at((uint32_t)a, 1) = v; g_writes++; }
static inline void vm_write64(uint64_t a, uint64_t v) { vm_write32(a, (uint32_t)(v >> 32)); vm_write32(a + 4, (uint32_t)v); }
