/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RECOMP_X86_JIT_ENGINE_H
#define RECOMP_X86_JIT_ENGINE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize or reset the x86-32 -> native JIT engine (Unicorn / QEMU TCG)
 * backed by the caller's 64 MiB flat guest RAM buffer (zero-copy).
 *
 * kernel_thunk_base: guest VA of the XBE's kernel thunk table.
 * kernel_thunk_count: number of 32-bit thunk entries at kernel_thunk_base.
 */
int recomp_jit_init(
    uint8_t *guest_ram,
    size_t ram_size,
    uint32_t kernel_thunk_base,
    size_t kernel_thunk_count);

/* Tear down the JIT engine and release all translated code caches. */
void recomp_jit_shutdown(void);

/* Execute guest x86-32 code starting at entry_va until it returns to the
 * host caller (or hits a fatal stop). Re-entrant and cooperative-fiber safe. */
void recomp_jit_call(uint32_t entry_va);

/* Execute a wrapped guest function's original x86-32 body once without
 * re-triggering its wrapper hook on entry_va. */
void recomp_jit_call_unwrapped(uint32_t entry_va);

/* Called by native_fiber.c around cooperative fiber switches so per-fiber
 * x87/SSE/EFLAGS register state in the JIT engine is preserved across fibers. */
void *recomp_jit_fiber_save(void);
void recomp_jit_fiber_restore(void *saved_ctx);

#ifdef __cplusplus
}
#endif

#endif /* RECOMP_X86_JIT_ENGINE_H */
