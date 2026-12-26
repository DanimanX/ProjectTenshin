/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "x86_jit_engine.h"

#include "runtime.h"
#include "stop_report.h"

extern "C" {
#include "cri_adxm_adapter.h"
#include "free_camera_adapter.h"
#include "kernel_abi.h"
#include "menu_quit.h"
#include "program_manual.h"
}

#include <unicorn/unicorn.h>

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

constexpr uint32_t kThunkPageBase = 0xFE000000u;
constexpr uint32_t kThunkPageSize = 0x00010000u; /* 64 KiB */
constexpr uint32_t kReturnSentinel = 0xFE00F000u;
constexpr uint32_t kMaxKernelOrdinal = 0x0FFFu;

constexpr uint32_t kNv2aMmioBase = 0xFD000000u;
constexpr uint32_t kNv2aMmioSize = 0x01000000u;
constexpr uint32_t kApuMmioBase  = 0xFE800000u;
constexpr uint32_t kApuMmioSize  = 0x00080000u;
constexpr uint32_t kOhciMmioBase = 0xFED00000u;
constexpr uint32_t kOhciMmioSize = 0x00001000u;

/* All DOA3 USA 3.0 manual library / adapter entry points (from program_forwards.c).
 * Each entry's first byte in guest RAM is patched with 0xCC (INT3) so QEMU TCG
 * compiles all game code into uninstrumented native AArch64/x86_64 machine code
 * and only traps when entering a replaced library or kernel boundary. */
constexpr uint32_t kManualHookAddresses[] = {
    /* XAPILIB 3911 Fibers */
    0x00164f50u, 0x00164fdcu, 0x00164fefu, 0x0016502eu,
    /* D3D8 3925 Frame / Present / Clear / Gamma */
    0x001b0e00u, 0x001b3390u, 0x001b1130u, 0x001b5850u,
    /* XAPILIB 3911 XPP Input */
    0x001e5d4cu, 0x001e6953u, 0x001e6958u, 0x001e697au,
    0x001e6e3au, 0x001e6eafu, 0x001e6ebbu, 0x001e70adu, 0x001e711eu,
    /* D3D8 3925 Miniport / KickOff */
    0x001b88c0u, 0x001bb770u, 0x001bb1f3u, 0x001bb256u,
    0x001bb595u, 0x001bb66au, 0x001ba7d8u, 0x001bb8a8u,
    0x001bba96u, 0x001b8890u,
    /* DirectSound 3936 APIs */
    0x001c7fd9u, 0x001c760du, 0x001c7392u, 0x001c73aeu,
    0x001c73d5u, 0x001c740au, 0x001c743fu, 0x001c7457u,
    0x001c7ea9u, 0x001c6b7cu, 0x001c7477u, 0x001c7493u,
    0x001c74b3u, 0x001c74d7u, 0x001c750cu, 0x001c7541u,
    0x001c7565u, 0x001c7585u, 0x001c75a1u, 0x001c75c1u,
    0x001c75ddu, 0x001c7afbu, 0x001c7b17u, 0x001c7b33u,
    0x001c7b57u, 0x001c7b6fu, 0x001c6b92u, 0x001c6b72u, 0x001c6b77u,
    /* CRI ADXM & Sofdec color conversion */
    0x0016a650u, 0x0016a570u, 0x0016a5e0u, 0x001779d0u,
    /* D3D8 3925 Draw / State / Texture / Vertex Shader / Tile */
    0x001b3760u, 0x001b38a0u, 0x001b3940u, 0x001b1cc0u,
    0x001b45f0u, 0x001b4230u, 0x001b1ea0u, 0x001b2390u,
    0x001b2470u, 0x001b2520u, 0x001b25d0u, 0x001b2600u,
    0x001b2800u, 0x001b3040u, 0x001b30b0u, 0x001b3130u,
    0x001b32f0u, 0x001b1f30u,
    /* Hand-written DOA3 collision & auto-save adapters */
    0x000a1380u, 0x000a9ac0u, 0x0008d180u, 0x000a40e0u,
    0x00021930u,
};

struct WrappedHook {
    uint32_t address;
    void (*wrapper)(void);
};

static void wrap_adxf_get_pt_stat(void)
{
    recomp_cri_adxm_server_step();
    recomp_jit_call_unwrapped(0x00169150u);
}

static void wrap_adxf_get_stat(void)
{
    recomp_cri_adxm_server_step();
    recomp_jit_call_unwrapped(0x00168de0u);
}

static void wrap_free_camera_build(void)
{
    recomp_free_camera_build([]() { recomp_jit_call_unwrapped(0x0002a540u); });
}

static void wrap_menu_quit_build(void)
{
    recomp_menu_quit_build([]() { recomp_jit_call_unwrapped(0x000c8010u); });
}

static void wrap_menu_quit_entry(void)
{
    recomp_menu_quit_entry([]() { recomp_jit_call_unwrapped(0x000c83a0u); });
}

static void wrap_menu_quit_mode(void)
{
    recomp_menu_quit_mode([]() { recomp_jit_call_unwrapped(0x000c7fc0u); });
}

static void wrap_menu_quit_help(void)
{
    recomp_menu_quit_help([]() { recomp_jit_call_unwrapped(0x000559f0u); });
}

static void wrap_menu_quit_draw(void)
{
    recomp_menu_quit_draw([]() { recomp_jit_call_unwrapped(0x0006d140u); });
}

static void wrap_menu_quit_update(void)
{
    recomp_menu_quit_update([]() { recomp_jit_call_unwrapped(0x000d0060u); });
}

constexpr WrappedHook kWrappedHooks[] = {
    {0x00169150u, wrap_adxf_get_pt_stat},
    {0x00168de0u, wrap_adxf_get_stat},
    {0x0002a540u, wrap_free_camera_build},
    {0x000c8010u, wrap_menu_quit_build},
    {0x000c83a0u, wrap_menu_quit_entry},
    {0x000c7fc0u, wrap_menu_quit_mode},
    {0x000559f0u, wrap_menu_quit_help},
    {0x0006d140u, wrap_menu_quit_draw},
    {0x000d0060u, wrap_menu_quit_update},
};

enum TrapKind {
    TRAP_NONE = 0,
    TRAP_INT3,
    TRAP_WRAPPED,
    TRAP_KERNEL_ALIAS,
    TRAP_FAULT,
};

struct JitEngineState {
    uc_engine *uc = nullptr;
    uint8_t *ram = nullptr;
    size_t ram_size = 0;
    uint8_t *thunk_page = nullptr;
    std::vector<uc_hook> hooks;
    TrapKind trap_kind = TRAP_NONE;
    uint32_t trap_va = 0;
    uint32_t skip_wrap_va = 0;
    uint8_t orig_adxf_pt_stat = 0;
    uint8_t orig_adxf_stat = 0;
    int call_depth = 0;
    bool trace = false;
};

static JitEngineState g_jit;

static const int kGprIds[8] = {
    UC_X86_REG_EAX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_EBX,
    UC_X86_REG_ESI, UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_ESP,
};

inline void sync_gprs_to_uc()
{
    void *vals[8] = {
        &recomp_runtime.registers.eax, &recomp_runtime.registers.ecx,
        &recomp_runtime.registers.edx, &recomp_runtime.registers.ebx,
        &recomp_runtime.registers.esi, &recomp_runtime.registers.edi,
        &recomp_runtime.registers.ebp, &recomp_runtime.registers.esp,
    };
    uc_reg_write_batch(g_jit.uc, const_cast<int *>(kGprIds), vals, 8);
}

inline void sync_gprs_from_uc()
{
    void *vals[8] = {
        &recomp_runtime.registers.eax, &recomp_runtime.registers.ecx,
        &recomp_runtime.registers.edx, &recomp_runtime.registers.ebx,
        &recomp_runtime.registers.esi, &recomp_runtime.registers.edi,
        &recomp_runtime.registers.ebp, &recomp_runtime.registers.esp,
    };
    uc_reg_read_batch(g_jit.uc, const_cast<int *>(kGprIds), vals, 8);
}

static void (*lookup_wrapped(uint32_t va))(void)
{
    for (const auto &entry : kWrappedHooks) {
        if (entry.address == va) return entry.wrapper;
    }
    return nullptr;
}

static void hook_intr(uc_engine *uc, uint32_t intno, void *)
{
    uint32_t eip = 0;
    uc_reg_read(uc, UC_X86_REG_EIP, &eip);
    if (intno == 3u) {
        /* x86 INT3 (0xCC) is a trap; EIP points to the byte immediately after 0xCC. */
        g_jit.trap_kind = TRAP_INT3;
        g_jit.trap_va = eip - 1u;
        uc_emu_stop(uc);
        return;
    }
    std::fprintf(stderr,
        "recomp jit: unexpected x86 interrupt %u at eip=0x%08" PRIx32 "\n",
        intno, eip);
    g_jit.trap_kind = TRAP_FAULT;
    g_jit.trap_va = eip;
    uc_emu_stop(uc);
}

static void hook_wrapped_code(uc_engine *uc, uint64_t address, uint32_t, void *)
{
    const uint32_t va = static_cast<uint32_t>(address);
    if (g_jit.skip_wrap_va == va) {
        g_jit.skip_wrap_va = 0u;
        return;
    }
    g_jit.trap_kind = TRAP_WRAPPED;
    g_jit.trap_va = va;
    uc_emu_stop(uc);
}

static bool hook_mem_invalid(
    uc_engine *uc,
    uc_mem_type type,
    uint64_t address,
    int size,
    int64_t value,
    void *)
{
    const uint32_t addr32 = static_cast<uint32_t>(address);
    /* Direct call/jmp to an unpatched 0x8000xxxx encoded kernel thunk. */
    if (type == UC_MEM_FETCH_PROT && (addr32 & 0xffff0000u) == 0x80000000u) {
        g_jit.trap_kind = TRAP_KERNEL_ALIAS;
        g_jit.trap_va = addr32;
        uc_emu_stop(uc);
        return true;
    }
    uint32_t eip = 0;
    uc_reg_read(uc, UC_X86_REG_EIP, &eip);
    sync_gprs_from_uc();
    std::fprintf(stderr,
        "recomp jit: invalid mem access type=%d addr=0x%08" PRIx32
        " size=%d val=0x%llx eip=0x%08" PRIx32
        " eax=0x%08" PRIx32 " ecx=0x%08" PRIx32 " edx=0x%08" PRIx32
        " ebx=0x%08" PRIx32 " esi=0x%08" PRIx32 " edi=0x%08" PRIx32
        " ebp=0x%08" PRIx32 " esp=0x%08" PRIx32 "\n",
        static_cast<int>(type), addr32, size,
        static_cast<unsigned long long>(value), eip,
        recomp_runtime.registers.eax, recomp_runtime.registers.ecx,
        recomp_runtime.registers.edx, recomp_runtime.registers.ebx,
        recomp_runtime.registers.esi, recomp_runtime.registers.edi,
        recomp_runtime.registers.ebp, recomp_runtime.registers.esp);
    g_jit.trap_kind = TRAP_FAULT;
    g_jit.trap_va = addr32;
    uc_emu_stop(uc);
    return false;
}

static uint64_t mmio_read_cb(uc_engine *, uint64_t offset, unsigned size, void *user_data)
{
    const uint32_t base = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(user_data));
    const uint32_t addr = base + static_cast<uint32_t>(offset);
    if (base == kNv2aMmioBase) {
        return 0u;
    }
    if (size == 4u) {
        return *recomp_memory_u32(addr);
    }
    uint32_t val = 0u;
    std::memcpy(&val, recomp_memory(addr, size), size);
    return val;
}

static void mmio_write_cb(uc_engine *, uint64_t offset, unsigned size, uint64_t value, void *user_data)
{
    const uint32_t base = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(user_data));
    const uint32_t addr = base + static_cast<uint32_t>(offset);
    if (base == kNv2aMmioBase) {
        return;
    }
    if (size == 4u) {
        *recomp_memory_u32(addr) = static_cast<uint32_t>(value);
        /* Commit staged OHCI/APU write immediately. */
        (void)*recomp_memory_u32(0u);
        return;
    }
    const uint32_t v32 = static_cast<uint32_t>(value);
    std::memcpy(recomp_memory(addr, size), &v32, size);
}

static void enable_x86_sse_and_fpu(uc_engine *uc)
{
    /* Enable x87 FPU + SSE1 (Coppermine Pentium III):
     * CR0: clear EM (bit 2) and TS (bit 3), set MP (bit 1) and NE (bit 5).
     * CR4: set OSFXSR (bit 9) and OSXMMEXCPT (bit 10). */
    uint32_t cr0 = 0;
    uint32_t cr4 = 0;
    uc_reg_read(uc, UC_X86_REG_CR0, &cr0);
    uc_reg_read(uc, UC_X86_REG_CR4, &cr4);
    cr0 = (cr0 & ~((1u << 2) | (1u << 3))) | (1u << 1) | (1u << 5);
    cr4 |= (1u << 9) | (1u << 10);
    uc_reg_write(uc, UC_X86_REG_CR0, &cr0);
    uc_reg_write(uc, UC_X86_REG_CR4, &cr4);

    /* Default x87 control word (0x037F) and MXCSR (0x1F80: all masked, RN). */
    uint16_t fpucw = 0x037Fu;
    uint32_t mxcsr = 0x1F80u;
    uc_reg_write(uc, UC_X86_REG_FPCW, &fpucw);
    uc_reg_write(uc, UC_X86_REG_MXCSR, &mxcsr);
}

static void run_jit_loop(uint32_t entry_va, bool skip_initial_wrap)
{
    if (g_jit.uc == nullptr) {
        recomp_stop(2, "jit:not-initialized");
        return;
    }

    /* Preserve full x86 CPU state (x87/XMM/EFLAGS) on recursive host->guest calls. */
    uc_context *saved_nested = nullptr;
    if (g_jit.call_depth > 0) {
        if (uc_context_alloc(g_jit.uc, &saved_nested) == UC_ERR_OK) {
            uc_context_save(g_jit.uc, saved_nested);
        }
    }
    ++g_jit.call_depth;

    /* Replace a 0u return slot with kReturnSentinel so guest RET traps cleanly
     * instead of executing PCR data at 0x00000000. */
    uint32_t *ret_slot = recomp_memory_u32(recomp_runtime.registers.esp);
    if (ret_slot != nullptr && *ret_slot == 0u) {
        *ret_slot = kReturnSentinel;
    }

    uint32_t pc = entry_va;
    if (skip_initial_wrap) {
        g_jit.skip_wrap_va = entry_va;
    }

    for (;;) {
        if (pc == 0u || pc == kReturnSentinel) {
            break;
        }

        /* Fast path: if pc itself is a kernel thunk or manual adapter, invoke directly. */
        if (pc >= kThunkPageBase && pc < kThunkPageBase + kMaxKernelOrdinal) {
            const uint32_t ordinal = pc - kThunkPageBase;
            const uint32_t encoded = 0x80000000u | ordinal;
            RecompFunction fn = recomp_lookup_kernel(encoded);
            if (fn == nullptr) {
                const char *name = recomp_kernel_ordinal_name(ordinal);
                std::fprintf(stderr,
                    "recomp jit: unimplemented kernel ordinal %" PRIu32 " (%s)\n",
                    ordinal, name ? name : "unknown");
                recomp_stop(2, "import:%s", name ? name : "unknown");
                break;
            }
            const uint32_t ret_addr = *recomp_memory_u32(recomp_runtime.registers.esp);
            recomp_last_dispatch_address = encoded;
            fn();
            pc = ret_addr;
            continue;
        }

        if (RecompFunction manual = recomp_lookup_manual(pc); manual != nullptr) {
            const uint32_t ret_addr = *recomp_memory_u32(recomp_runtime.registers.esp);
            recomp_last_dispatch_address = pc;
            manual();
            pc = ret_addr;
            continue;
        }

        if (!skip_initial_wrap) {
            if (auto wrapper = lookup_wrapped(pc); wrapper != nullptr) {
                const uint32_t ret_addr = *recomp_memory_u32(recomp_runtime.registers.esp);
                recomp_last_dispatch_address = pc;
                wrapper();
                pc = ret_addr;
                continue;
            }
        }
        skip_initial_wrap = false;

        g_jit.trap_kind = TRAP_NONE;
        g_jit.trap_va = 0u;
        sync_gprs_to_uc();

        const uc_err err = uc_emu_start(g_jit.uc, pc, 0u, 0u, 0u);
        sync_gprs_from_uc();

        if (g_jit.trap_kind == TRAP_INT3) {
            const uint32_t va = g_jit.trap_va;
            if (va == kReturnSentinel) {
                break;
            }
            if (va >= kThunkPageBase && va < kThunkPageBase + kMaxKernelOrdinal) {
                const uint32_t ordinal = va - kThunkPageBase;
                const uint32_t encoded = 0x80000000u | ordinal;
                RecompFunction fn = recomp_lookup_kernel(encoded);
                if (fn == nullptr) {
                    const char *name = recomp_kernel_ordinal_name(ordinal);
                    std::fprintf(stderr,
                        "recomp jit: unimplemented kernel ordinal %" PRIu32 " (%s)\n",
                        ordinal, name ? name : "unknown");
                    recomp_stop(2, "import:%s", name ? name : "unknown");
                    break;
                }
                const uint32_t ret_addr = *recomp_memory_u32(recomp_runtime.registers.esp);
                recomp_last_dispatch_address = encoded;
                fn();
                pc = ret_addr;
                continue;
            }
            if (va == 0x00169150u || va == 0x00168de0u) {
                /* CRI ADXF_GetPtStat / ADXF_GetStat poll wrapper without UC_HOOK_CODE:
                 * advance ADXM server, single-step original instruction, re-arm INT3. */
                recomp_cri_adxm_server_step();
                const uint8_t orig = (va == 0x00169150u) ? g_jit.orig_adxf_pt_stat : g_jit.orig_adxf_stat;
                g_jit.ram[va] = orig;
                (void)uc_ctl_remove_cache(g_jit.uc, va, va + 1u);
                sync_gprs_to_uc();
                (void)uc_emu_start(g_jit.uc, va, 0u, 0u, 1u);
                sync_gprs_from_uc();
                g_jit.ram[va] = 0xCCu;
                (void)uc_ctl_remove_cache(g_jit.uc, va, va + 1u);
                uint32_t next_eip = 0u;
                uc_reg_read(g_jit.uc, UC_X86_REG_EIP, &next_eip);
                pc = next_eip;
                continue;
            }
            if (RecompFunction manual = recomp_lookup_manual(va); manual != nullptr) {
                const uint32_t ret_addr = *recomp_memory_u32(recomp_runtime.registers.esp);
                recomp_last_dispatch_address = va;
                manual();
                pc = ret_addr;
                continue;
            }
            std::fprintf(stderr,
                "recomp jit: unexpected INT3 at 0x%08" PRIx32 "\n", va);
            recomp_stop(2, "jit:int3:0x%08" PRIx32, va);
            break;
        }

        if (g_jit.trap_kind == TRAP_KERNEL_ALIAS) {
            const uint32_t encoded = g_jit.trap_va;
            const uint32_t ordinal = encoded & 0xffffu;
            RecompFunction fn = recomp_lookup_kernel(encoded);
            if (fn == nullptr) {
                const char *name = recomp_kernel_ordinal_name(ordinal);
                std::fprintf(stderr,
                    "recomp jit: unimplemented kernel ordinal %" PRIu32 " (%s)\n",
                    ordinal, name ? name : "unknown");
                recomp_stop(2, "import:%s", name ? name : "unknown");
                break;
            }
            const uint32_t ret_addr = *recomp_memory_u32(recomp_runtime.registers.esp);
            recomp_last_dispatch_address = encoded;
            fn();
            pc = ret_addr;
            continue;
        }

        if (g_jit.trap_kind == TRAP_WRAPPED) {
            const uint32_t va = g_jit.trap_va;
            auto wrapper = lookup_wrapped(va);
            if (wrapper == nullptr) {
                pc = va;
                g_jit.skip_wrap_va = va;
                continue;
            }
            const uint32_t ret_addr = *recomp_memory_u32(recomp_runtime.registers.esp);
            recomp_last_dispatch_address = va;
            wrapper();
            pc = ret_addr;
            continue;
        }

        if (err != UC_ERR_OK || g_jit.trap_kind == TRAP_FAULT) {
            uint32_t eip = 0;
            uc_reg_read(g_jit.uc, UC_X86_REG_EIP, &eip);
            std::fprintf(stderr,
                "recomp jit: emulation error %d (%s) at eip=0x%08" PRIx32 "\n",
                static_cast<int>(err), uc_strerror(err), eip);
            recomp_stop(2, "jit:err:%d:0x%08" PRIx32, static_cast<int>(err), eip);
            break;
        }

        uint32_t next_eip = 0;
        uc_reg_read(g_jit.uc, UC_X86_REG_EIP, &next_eip);
        pc = next_eip;
    }

    --g_jit.call_depth;
    if (saved_nested != nullptr) {
        uc_context_restore(g_jit.uc, saved_nested);
        uc_context_free(saved_nested);
    }
}

} // namespace

extern "C" {

int recomp_jit_init(
    uint8_t *guest_ram,
    size_t ram_size,
    uint32_t kernel_thunk_base,
    size_t kernel_thunk_count)
{
    recomp_jit_shutdown();

    if (guest_ram == nullptr || ram_size != RECOMP_XBOX_RAM_SIZE) {
        std::fprintf(stderr, "recomp jit: invalid guest RAM buffer\n");
        return -1;
    }

    uc_err err = uc_open(UC_ARCH_X86, UC_MODE_32, &g_jit.uc);
    if (err != UC_ERR_OK) {
        std::fprintf(stderr, "recomp jit: uc_open failed: %s\n", uc_strerror(err));
        return -1;
    }

    /* Xbox uses an Intel Pentium III (Coppermine) with MMX + SSE1. */
    (void)uc_ctl_set_cpu_model(g_jit.uc, UC_CPU_X86_PENTIUM3);

    g_jit.ram = guest_ram;
    g_jit.ram_size = ram_size;
    g_jit.call_depth = 0;
    g_jit.skip_wrap_va = 0u;
    g_jit.trace = std::getenv("RECOMP_JIT_TRACE") != nullptr;

    /* Zero-copy map of 64 MiB flat guest RAM + cached & physical aliases. */
    err = uc_mem_map_ptr(g_jit.uc, 0x00000000u, ram_size, UC_PROT_ALL, guest_ram);
    if (err != UC_ERR_OK) {
        std::fprintf(stderr, "recomp jit: map RAM failed: %s\n", uc_strerror(err));
        recomp_jit_shutdown();
        return -1;
    }
    err = uc_mem_map_ptr(g_jit.uc, RECOMP_XBOX_CACHED_ALIAS, ram_size,
                         UC_PROT_READ | UC_PROT_WRITE, guest_ram);
    if (err != UC_ERR_OK) {
        std::fprintf(stderr, "recomp jit: map cached alias failed: %s\n", uc_strerror(err));
        recomp_jit_shutdown();
        return -1;
    }
    err = uc_mem_map_ptr(g_jit.uc, RECOMP_XBOX_PHYSICAL_ALIAS, ram_size,
                         UC_PROT_READ | UC_PROT_WRITE, guest_ram);
    if (err != UC_ERR_OK) {
        std::fprintf(stderr, "recomp jit: map physical alias failed: %s\n", uc_strerror(err));
        recomp_jit_shutdown();
        return -1;
    }

    /* Map 64 KiB page-aligned trampoline/sentinel page filled with 0xCC (INT3). */
    void *aligned_thunk = nullptr;
#ifdef _WIN32
    aligned_thunk = _aligned_malloc(kThunkPageSize, 4096u);
#else
    if (posix_memalign(&aligned_thunk, 4096u, kThunkPageSize) != 0) aligned_thunk = nullptr;
#endif
    if (aligned_thunk == nullptr) {
        std::fprintf(stderr, "recomp jit: thunk page allocation failed\n");
        recomp_jit_shutdown();
        return -1;
    }
    g_jit.thunk_page = static_cast<uint8_t *>(aligned_thunk);
    std::memset(g_jit.thunk_page, 0xCC, kThunkPageSize);
    err = uc_mem_map_ptr(g_jit.uc, kThunkPageBase, kThunkPageSize,
                         UC_PROT_READ | UC_PROT_EXEC, g_jit.thunk_page);
    if (err != UC_ERR_OK) {
        std::fprintf(stderr, "recomp jit: map thunk page failed: %s\n", uc_strerror(err));
        recomp_jit_shutdown();
        return -1;
    }

    /* Map NV2A, MCPX APU, and USB0 OHCI MMIO windows. */
    (void)uc_mmio_map(g_jit.uc, kNv2aMmioBase, kNv2aMmioSize,
                      mmio_read_cb, reinterpret_cast<void *>(static_cast<uintptr_t>(kNv2aMmioBase)),
                      mmio_write_cb, reinterpret_cast<void *>(static_cast<uintptr_t>(kNv2aMmioBase)));
    (void)uc_mmio_map(g_jit.uc, kApuMmioBase, kApuMmioSize,
                      mmio_read_cb, reinterpret_cast<void *>(static_cast<uintptr_t>(kApuMmioBase)),
                      mmio_write_cb, reinterpret_cast<void *>(static_cast<uintptr_t>(kApuMmioBase)));
    (void)uc_mmio_map(g_jit.uc, kOhciMmioBase, kOhciMmioSize,
                      mmio_read_cb, reinterpret_cast<void *>(static_cast<uintptr_t>(kOhciMmioBase)),
                      mmio_write_cb, reinterpret_cast<void *>(static_cast<uintptr_t>(kOhciMmioBase)));

    /* Rewrite encoded kernel function thunks (0x8000xxxx) in the XBE thunk
     * table to point into our INT3 trampoline page (0xFE000000 | ordinal). */
    size_t patched_thunks = 0;
    for (size_t i = 0; i < kernel_thunk_count; ++i) {
        const uint32_t slot = kernel_thunk_base + static_cast<uint32_t>(i * 4u);
        if (slot + 4u > ram_size) break;
        uint32_t val = 0;
        std::memcpy(&val, guest_ram + slot, sizeof val);
        if ((val & 0xffff0000u) == 0x80000000u) {
            const uint32_t ordinal = val & 0xffffu;
            if (ordinal <= kMaxKernelOrdinal) {
                const uint32_t trampoline = kThunkPageBase + ordinal;
                std::memcpy(guest_ram + slot, &trampoline, sizeof trampoline);
                ++patched_thunks;
            }
        }
    }

    /* Patch first byte of every active manual adapter address with 0xCC (INT3). */
    size_t patched_manuals = 0;
    for (uint32_t va : kManualHookAddresses) {
        if (va < ram_size && recomp_lookup_manual(va) != nullptr) {
            guest_ram[va] = 0xCCu;
            ++patched_manuals;
        }
    }

    enable_x86_sse_and_fpu(g_jit.uc);

    /* Register interrupt + invalid memory hooks. */
    uc_hook h = 0;
    uc_hook_add(g_jit.uc, &h, UC_HOOK_INTR, reinterpret_cast<void *>(hook_intr), nullptr, 1, 0);
    g_jit.hooks.push_back(h);
    uc_hook_add(g_jit.uc, &h, UC_HOOK_MEM_INVALID, reinterpret_cast<void *>(hook_mem_invalid), nullptr, 1, 0);
    g_jit.hooks.push_back(h);

    /* Patch the 2 CRI ADXF poll functions with INT3 (zero UC_HOOK_CODE so QEMU TCG
     * retains 100% full AArch64 TB-to-TB block chaining across all game functions). */
    g_jit.orig_adxf_pt_stat = guest_ram[0x00169150u];
    guest_ram[0x00169150u] = 0xCCu;
    g_jit.orig_adxf_stat = guest_ram[0x00168de0u];
    guest_ram[0x00168de0u] = 0xCCu;

    std::fprintf(stderr,
        "recomp jit: Unicorn x86-32 TCG ready (thunks=%zu, manuals=%zu, adxf_traps=2, full_tcg_chaining=1)\n",
        patched_thunks, patched_manuals);
    return 0;
}

void recomp_jit_shutdown(void)
{
    if (g_jit.uc != nullptr) {
        for (uc_hook h : g_jit.hooks) {
            uc_hook_del(g_jit.uc, h);
        }
        g_jit.hooks.clear();
        uc_close(g_jit.uc);
        g_jit.uc = nullptr;
    }
    if (g_jit.thunk_page != nullptr) {
#ifdef _WIN32
        _aligned_free(g_jit.thunk_page);
#else
        std::free(g_jit.thunk_page);
#endif
        g_jit.thunk_page = nullptr;
    }
    g_jit.ram = nullptr;
    g_jit.ram_size = 0;
    g_jit.call_depth = 0;
}

void recomp_jit_call(uint32_t entry_va)
{
    run_jit_loop(entry_va, false);
}

void recomp_jit_call_unwrapped(uint32_t entry_va)
{
    run_jit_loop(entry_va, true);
}

void *recomp_jit_fiber_save(void)
{
    if (g_jit.uc == nullptr) return nullptr;
    uc_context *ctx = nullptr;
    if (uc_context_alloc(g_jit.uc, &ctx) != UC_ERR_OK) return nullptr;
    if (uc_context_save(g_jit.uc, ctx) != UC_ERR_OK) {
        uc_context_free(ctx);
        return nullptr;
    }
    return ctx;
}

void recomp_jit_fiber_restore(void *saved_ctx)
{
    if (saved_ctx == nullptr) return;
    uc_context *ctx = static_cast<uc_context *>(saved_ctx);
    if (g_jit.uc != nullptr) {
        uc_context_restore(g_jit.uc, ctx);
    }
    uc_context_free(ctx);
}

/* Satisfies program_adapters.c when linking without AOT generated code. */
RecompFunction recomp_lookup(uint32_t)
{
    return nullptr;
}

} /* extern "C" */
