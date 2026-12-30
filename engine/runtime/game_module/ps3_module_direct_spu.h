/* Windows, the game module's SPU code (tools/build_module.py force-includes it): spu_indirect_branch is the engine's
 * function, through its import slot, as ps3_module_direct.h has it for the PPU code.
 *
 * Here it is needed for more than the saved jmp. The SPU code stores this function's address in the context
 * (g_spu_trampoline_fn) and the engine compares it with its own (spu_drain.c: "the callee has come back"). The address
 * of the stub in ps3_module_imports.c is another one, so the engine's drain never saw a return: it dispatched the return
 * address, which is no function's entry, and the interpreter ran on from the middle of the caller. Only a drain that the
 * inline check in spu_helpers.h did not answer got there: the first one of a process, and calls that end in a transfer. */
#pragma once
struct spu_context;
/* "common": the code's own declarations, void spu_indirect_branch(spu_context*); without an extern, become declarations of
 * the slot that would each define it; ps3_module_imports.c has the definition. */
extern __attribute__((common)) void (*__imp_spu_indirect_branch)(struct spu_context*);
#define spu_indirect_branch (*__imp_spu_indirect_branch)
