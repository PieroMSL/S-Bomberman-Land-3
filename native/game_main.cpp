#include <cmath>
#include <array>
#include "ps2_runtime.h"
#include "Syscalls/System.h"
#include "ps2_runtime_macros.h"
#include "ps2_stubs.h"
#include "runtime/ee_scheduler.h"
#include <exception>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <cctype>
#include <thread>
#include <process.h>
#include <cstring>
#include <string>
#include <vector>
#include "Stubs/Pad.h"
#include "runtime/bl3_present_filter.h"

// Hot wrappers check diagnostics flags; the environment is fixed at startup, so read each one once.
#define BL3_CACHED_ENV(name) ([]() -> const char * { static const char *const cachedValue = std::getenv(name); return cachedValue; }())

// Diagnostic input uses the existing PAD override; normal launches retain physical input.
// Guest VSync count, so diagnostic input can be logged and replayed in game time (independent of host speed).
// Diagnostic only: read from the input thread without synchronization.
static PS2Runtime *g_diagnosticRuntime = nullptr;
static uint32_t diagnosticPadReads() {
    return g_diagnosticRuntime ? static_cast<uint32_t>(g_diagnosticRuntime->eeScheduler().currentVSyncTick()) : 0u;
}

// BL3_INPUT_SCRIPT=<file>: lines "<hex buttons> <guest VSyncs>", replayed in game time (independent of host speed).
static std::jthread startDiagnosticScript() {
    const char* path = std::getenv("BL3_INPUT_SCRIPT");
    if (!path) return {};
    return std::jthread([path = std::string(path)](std::stop_token stop) {
        std::ifstream input(path);
        std::vector<std::pair<unsigned, uint32_t>> steps;
        unsigned buttons; uint32_t reads;
        while (input >> std::hex >> buttons >> std::dec >> reads) steps.emplace_back(buttons, reads);
        size_t index = 0;
        uint32_t start = diagnosticPadReads();
        if (!steps.empty()) ps2_stubs::setPadOverrideState(static_cast<uint16_t>(steps[0].first), 128, 128, 128, 128);
        while (!stop.stop_requested() && index < steps.size()) {
            const uint32_t now = diagnosticPadReads();
            if (now - start >= steps[index].second) {
                start = now;
                if (++index < steps.size()) {
                    ps2_stubs::setPadOverrideState(static_cast<uint16_t>(steps[index].first), 128, 128, 128, 128);
                    std::fprintf(stderr, "[pad-script] step=%zu buttons=0x%04x vsync=%u\n", index, steps[index].first, now);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::fprintf(stderr, "[pad-script] done steps=%zu\n", steps.size());
        ps2_stubs::clearPadOverrideState();
    });
}

// Diagnostic only (second line of BL3_INPUT_FILE: "warp <id> <zone> <map> <entrance>").
// Files the same request as 0x1813A0, the routine doors and story scripts use to
// change map, so every zone goes through the game's own loader.
// "mini <id> <kind> <a> <b>" files the request of 0x181000, which story scripts use to
// start a minigame of MINIGAME.BIN (kinds 1 to 74).
static void requestDiagnosticStart(bool minigame, unsigned zone, unsigned map, int entrance) {
    if (!g_diagnosticRuntime) return;
    uint8_t* ram = g_diagnosticRuntime->memory().getRDRAM();
    const auto read = [ram](uint32_t a) { uint32_t v; std::memcpy(&v, ram + (a & 0x1fffffcu), 4); return v; };
    const uint32_t table = read(0x339ba0u), count = read(0x339ba4u) & 0xffffu;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t node = read(table + i * 4u);
        for (int guard = 0; node && guard < 4096; ++guard, node = read(node + 4u)) {
            if (read(node + 0x58u) != 9u) continue;
            uint8_t* state = ram + (read(node + 0x24u) & 0x1fffffcu);
            if (minigame) {
                std::memcpy(state + 0x34, &zone, 4);
                std::memcpy(state + 0x38, &map, 4);
                std::memcpy(state + 0x3c, &entrance, 4);
                state[0x30] = 1;
                std::fprintf(stderr, "[diag-mini] kind=%u a=%u b=%d vsync=%u\n", zone, map, entrance, diagnosticPadReads());
                return;
            }
            std::memcpy(state + 0x20, &zone, 4);
            std::memcpy(state + 0x28, &map, 4);
            std::memcpy(state + 0x2c, &entrance, 4);
            state[0x1c] = 1;
            std::fprintf(stderr, "[diag-warp] zone=%u map=%u entrance=%d vsync=%u\n", zone, map, entrance, diagnosticPadReads());
            return;
        }
    }
    std::fprintf(stderr, "[diag-warp] no story state\n");
}

static std::jthread startDiagnosticInput() {
    const char* path = std::getenv("BL3_INPUT_FILE");
    if (!path) return {};
    return std::jthread([path = std::string(path)](std::stop_token stop) {
        unsigned previous = 0x10000u, lastWarp = 0;
        while (!stop.stop_requested()) {
            std::ifstream input(path);
            unsigned buttons;
            if (input >> std::hex >> buttons && buttons <= 0xffffu) {
                ps2_stubs::setPadOverrideState(static_cast<uint16_t>(buttons), 128, 128, 128, 128);
                if (previous != buttons) {
                    std::fprintf(stderr, "[pad-replay] buttons=0x%04x vsync=%u\n", buttons, diagnosticPadReads());
                    previous = buttons;
                }
                std::string word;
                unsigned id, zone, map;
                int entrance;
                if (input >> word >> std::dec >> id >> zone >> map >> entrance && (word == "warp" || word == "mini") && id != lastWarp) {
                    lastWarp = id;
                    requestDiagnosticStart(word == "mini", zone, map, entrance);
                }
            } else {
                ps2_stubs::clearPadOverrideState();
                previous = 0x10000u;
            }
            input.close();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        ps2_stubs::clearPadOverrideState();
    });
}
void initializeOriginalSpu2();
void shutdownOriginalSpu2();
void FUN_00146290_0x146290(uint8_t*, R5900Context*, PS2Runtime*);
// Complete body recovered from the older full generation (0x265810-0x2659D0).
void sub_00265810_0x265810(uint8_t*, R5900Context*, PS2Runtime*);
#define BL3_FLOW(Address, Symbol) void Symbol(uint8_t*, R5900Context*, PS2Runtime*);
#include "flow_bindings.inc"
#undef BL3_FLOW

struct FlowBinding { uint32_t address; PS2Runtime::RecompiledFunction function; };
static constexpr FlowBinding flowBindings[] = {
#define BL3_FLOW(Address, Symbol) {Address, Symbol},
#include "flow_bindings.inc"
#undef BL3_FLOW
};
// New attraction fragments overlap existing story functions. Their internal
// branches can leave the fragment without a dispatcher entry (e.g. 18b15c
// resumes into a fragment that exits at 18b180 or 18b250). Keep native
// continuations in these bodies, while still adding missing entry points.
static bool preserveStoryResume(uint32_t pc) {
    return (pc >= 0x18b080u && pc < 0x18b2c8u) ||
           (pc >= 0x18ede0u && pc < 0x18ee60u) ||
           (pc >= 0x1958b0u && pc < 0x195940u) ||
           (pc >= 0x195980u && pc < 0x195a44u) ||
           (pc >= 0x195c90u && pc < 0x195cc8u) ||
           (pc >= 0x1966d0u && pc < 0x196734u) ||
           (pc >= 0x197050u && pc < 0x1970c8u) ||
           (pc >= 0x1978a0u && pc < 0x1979f8u) ||
           (pc >= 0x197a00u && pc < 0x197b68u) ||
           (pc >= 0x197b70u && pc < 0x197c30u);
}

static void installFlowBindings(PS2Runtime& runtime) {
    for (const auto& binding : flowBindings) {
        if (preserveStoryResume(binding.address) && runtime.hasFunction(binding.address))
            continue;
        runtime.replaceFunction(binding.address, binding.function);
    }
}

// SLPM_626.43, 20e710..20e730. The return delay slot stores the new
// 16-bit state, but v1 retains the full ADDIU result on rollover.
static void attractionReturn(uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    SET_GPR_S32(ctx, 1, 0x3a0000);
    WRITE16(0x3a12f6u, 0);
    const uint32_t next = READ16(0x3a12f4u) + 1u;
    SET_GPR_S32(ctx, 3, static_cast<int32_t>(next));
    WRITE16(0x3a12f4u, static_cast<uint16_t>(next));
    ctx->pc = GPR_U32(ctx, 31);
}

// KART has two adjacent tail calls. The generated 3f3980 entry sets a0
// to one and returns before reaching the story entry at 3f3990 (a0 = 0).
extern const uint32_t bank_KART_g_ps2RecompiledFunctionTableBase;
extern const uint32_t bank_KART_g_ps2RecompiledFunctionTableEnd;
extern PS2Runtime::RecompiledFunction bank_KART_g_ps2RecompiledFunctionTable[];
static void kartFromStory(uint8_t*, R5900Context* ctx, PS2Runtime*) {
    SET_GPR_U64(ctx, 4, 0);
    ctx->pc = 0x3f38e0u;
}

static auto& kartSlot(uint32_t pc) {
    if (pc < bank_KART_g_ps2RecompiledFunctionTableBase ||
        pc >= bank_KART_g_ps2RecompiledFunctionTableEnd || (pc & 3u))
        throw std::runtime_error("Invalid KART entry");
    return bank_KART_g_ps2RecompiledFunctionTable[(pc - bank_KART_g_ps2RecompiledFunctionTableBase) / 4];
}

// KART's resource switches jump into uncompiled LUI/B/ORI triples.
// Read the two immediates from the active overlay, then resume at JR ra.
static void kartResourceCase(uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    const uint32_t pc = ctx->pc;
    const uint32_t hi = READ32(pc);
    const uint32_t branch = READ32(pc + 4u);
    const uint32_t lo = READ32(pc + 8u);
    if ((hi >> 16) != 0x3c02u || (branch >> 16) != 0x1000u || (lo >> 16) != 0x3442u)
        throw std::runtime_error("Unexpected KART resource case");
    SET_GPR_S32(ctx, 2, static_cast<int32_t>((hi << 16) | (lo & 0xffffu)));
    ctx->pc = pc + 8u + (branch & 0xffffu) * 4u;
}

static void installKartResourceCases() {
    struct Cases { uint32_t first, fallback; };
    for (const auto& range : {
        Cases{0x3b9758u, 0x3b98ccu}, Cases{0x3b9908u, 0x3b9a7cu},
        Cases{0x3b9ab8u, 0x3b9c98u}, Cases{0x3b9d38u, 0x3b9e28u},
        Cases{0x3b9f58u, 0x3ba048u}, Cases{0x3d8568u, 0x3d85f8u},
        Cases{0x3d86e8u, 0x3d879cu}, Cases{0x3dfb08u, 0x3dfb80u}}) {
        for (uint32_t pc = range.first; pc < range.fallback; pc += 12u)
            if (!kartSlot(pc)) kartSlot(pc) = kartResourceCase;
        if (!kartSlot(range.fallback))
            kartSlot(range.fallback) = [](uint8_t*, R5900Context* ctx, PS2Runtime*) {
                SET_GPR_S32(ctx, 2, -1);
                ctx->pc += 4u;
            };
    }
}

extern const uint32_t bank_MINIGAME_g_ps2RecompiledFunctionTableBase;
extern const uint32_t bank_MINIGAME_g_ps2RecompiledFunctionTableEnd;
extern PS2Runtime::RecompiledFunction bank_MINIGAME_g_ps2RecompiledFunctionTable[];

// The timer queue (137660 -> 140098) calls the second of two adjacent
// tail calls. Unlike the first, it loads f12 from the event payload.
static void minigameTimer(uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
    const uint32_t bits = READ32(GPR_U32(ctx, 4));
    std::memcpy(&ctx->f[12], &bits, sizeof(bits));
    SET_GPR_S32(ctx, 4, (ctx->pc == 0x4519f0u ? 20 : 19));
    ctx->pc = 0x3f74c0u;
}

static void installMinigameTimers() {
    for (uint32_t pc : {0x406080u, 0x4519f0u}) {
        if (pc < bank_MINIGAME_g_ps2RecompiledFunctionTableBase ||
            pc >= bank_MINIGAME_g_ps2RecompiledFunctionTableEnd)
            throw std::runtime_error("Invalid MINIGAME timer address");
        auto& slot = bank_MINIGAME_g_ps2RecompiledFunctionTable[
            (pc - bank_MINIGAME_g_ps2RecompiledFunctionTableBase) / 4];
        if (!slot) slot = minigameTimer;
    }
}

// In BOMHOUSE these aligned LUI/J/ADDIU callbacks follow an earlier
// return in the same generated body. Only install them in that overlay.
extern const uint32_t bank_BOMHOUSE_g_ps2RecompiledFunctionTableBase;
extern const uint32_t bank_BOMHOUSE_g_ps2RecompiledFunctionTableEnd;
extern PS2Runtime::RecompiledFunction bank_BOMHOUSE_g_ps2RecompiledFunctionTable[];

struct HouseCallback { uint32_t pc, next, setter; };
static constexpr HouseCallback houseCallbacks[] = {
    {0x3c5580u, 0x3c5570u, 0x1499f0u},
    {0x3c7ca0u, 0x3c7c90u, 0x1499e0u},
    {0x3e2f80u, 0x3e2c30u, 0x1499f0u},
    {0x3e2f90u, 0x3e2f80u, 0x1499f0u},
};

static void houseTransition(uint8_t*, R5900Context* ctx, PS2Runtime*) {
    for (const auto& step : houseCallbacks) {
        if (ctx->pc != step.pc) continue;
        SET_GPR_S32(ctx, 4, static_cast<int32_t>(step.next));
        ctx->pc = step.setter;  // tail call, preserve caller's ra
        return;
    }
    throw std::runtime_error("Unexpected BOMHOUSE callback");
}

static void installHouseCallbacks() {
    for (const auto& step : houseCallbacks) {
        if (step.pc < bank_BOMHOUSE_g_ps2RecompiledFunctionTableBase ||
            step.pc >= bank_BOMHOUSE_g_ps2RecompiledFunctionTableEnd)
            throw std::runtime_error("BOMHOUSE callback outside code bank");
        auto& slot = bank_BOMHOUSE_g_ps2RecompiledFunctionTable[
            (step.pc - bank_BOMHOUSE_g_ps2RecompiledFunctionTableBase) / 4];
        if (!slot) slot = houseTransition;
    }
}

// Overlay callbacks and switch cases that the generated banks leave out
// (tools/add_missing_entries.py). They only fill empty table entries.
#define BL3_BANK(Bank, Address, Symbol) void Symbol(uint8_t*, R5900Context*, PS2Runtime*);
#include "bank_bindings.inc"
#undef BL3_BANK

struct BankBinding {
    PS2Runtime::RecompiledFunction* table;
    const uint32_t* base;
    const uint32_t* end;
    uint32_t address;
    PS2Runtime::RecompiledFunction function;
};
static const BankBinding bankBindings[] = {
#define BL3_BANK(Bank, Address, Symbol) {bank_##Bank##_g_ps2RecompiledFunctionTable, \
    &bank_##Bank##_g_ps2RecompiledFunctionTableBase, &bank_##Bank##_g_ps2RecompiledFunctionTableEnd, Address, Symbol},
#include "bank_bindings.inc"
#undef BL3_BANK
};

// BL3_BATTLE_IO_TRACE=1: log the archive reads of BATTLES.ELF (fread 0x18ff30, seek/open callers by ra)
// and stop at the first memcpy larger than the console's RAM.
extern const uint32_t bank_BATTLES_g_ps2RecompiledFunctionTableBase;
extern PS2Runtime::RecompiledFunction bank_BATTLES_g_ps2RecompiledFunctionTable[];
static PS2Runtime::RecompiledFunction battleRead, battleCopy;
static void installBattleReadTrace(PS2Runtime& runtime) {
    if (!std::getenv("BL3_BATTLE_IO_TRACE")) return;
    const auto slot = [](uint32_t pc) -> PS2Runtime::RecompiledFunction& {
        return bank_BATTLES_g_ps2RecompiledFunctionTable[(pc - bank_BATTLES_g_ps2RecompiledFunctionTableBase) / 4];
    };
    battleRead = slot(0x18ff30u);
    battleCopy = slot(0x295abcu);
    runtime.replaceFunction(0x18ff30u, [](uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
        if (ctx->pc == 0x18ff30u)
            std::fprintf(stderr, "[battle-io] read buffer=0x%x size=0x%x count=0x%x handle=0x%x ra=0x%x\n", GPR_U32(ctx, 4),
                         GPR_U32(ctx, 5), GPR_U32(ctx, 6), GPR_U32(ctx, 7), GPR_U32(ctx, 31));
        battleRead(rdram, ctx, runtime);
    });
    runtime.replaceFunction(0x295abcu, [](uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime) {
        if (ctx->pc == 0x295abcu && GPR_U32(ctx, 6) > PS2_RAM_SIZE) {
            const uint32_t frame = GPR_U32(ctx, 30), file = READ32(frame + 0x14u);
            std::fprintf(stderr, "[battle-io] bad copy to=0x%x from=0x%x bytes=0x%x ra=0x%x frame=0x%x file=0x%x\n",
                         GPR_U32(ctx, 4), GPR_U32(ctx, 5), GPR_U32(ctx, 6), GPR_U32(ctx, 31), frame, file);
            for (uint32_t i = 0; i < 0xc0u; i += 4u)
                std::fprintf(stderr, "%08x%c", READ32((file & 0x1ffffffu) + i), i % 32u == 28u ? '\n' : ' ');
            for (uint32_t i = 0; i < 0x200u; i += 4u)
                std::fprintf(stderr, "%08x%c", READ32(frame + i), i % 32u == 28u ? '\n' : ' ');
            throw std::runtime_error("BATTLES memcpy larger than RAM");
        }
        battleCopy(rdram, ctx, runtime);
    });
}

static void installBankBindings() {
    for (const auto& binding : bankBindings) {
        if (binding.address < *binding.base || binding.address >= *binding.end || (binding.address & 3u))
            throw std::runtime_error("Overlay entry outside its code bank");
        auto& slot = binding.table[(binding.address - *binding.base) / 4];
        if (!slot) slot = binding.function;
        else if (slot != binding.function) throw std::runtime_error("Overlay entry already registered");
    }
}

static void installSceneStateBindings(PS2Runtime& runtime) {
    installHouseCallbacks();
    installMinigameTimers();
    installKartResourceCases();
    installBankBindings();
    if (!runtime.hasFunction(0x20e710u))
        runtime.replaceFunction(0x20e710u, attractionReturn);
    if (!kartSlot(0x3f3990u)) kartSlot(0x3f3990u) = kartFromStory;

    // Preserve the complete original body and every scheduler resume address.
    for (uint32_t pc : {0x265810u, 0x265828u, 0x26585cu, 0x265890u,
                       0x26589cu, 0x2658b4u, 0x2658c0u, 0x2658c8u,
                       0x2658e0u, 0x265910u, 0x26593cu, 0x26594cu,
                       0x265984u, 0x2659a0u, 0x2659acu})
        runtime.replaceFunction(pc, sub_00265810_0x265810);
}

void FUN_00140060_0x140060(uint8_t*, R5900Context*, PS2Runtime*);
void FUN_001400d0_0x1400d0(uint8_t*, R5900Context*, PS2Runtime*);
static void traceCallbackInit(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    if (BL3_CACHED_ENV("BL3_TRACE") && GPR_U32(context, 4) == 0x36f15cu)
        std::cerr << "[native:callback-init] buffer=0x" << std::hex << GPR_U32(context, 5)
                  << " count=" << GPR_U32(context, 6) << " caller=0x" << GPR_U32(context, 31) << std::dec << '\n';
    FUN_001400d0_0x1400d0(ram, context, host);
}
static void traceCallbackList(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    if (BL3_CACHED_ENV("BL3_TRACE")) {
        const uint32_t object = GPR_U32(context, 4), slot = GPR_U32(context, 5) & 0xffffu;
        uint32_t base = 0, head = 0;
        std::memcpy(&base, getMemPtr(ram, object), 4);
        std::memcpy(&head, getMemPtr(ram, base + slot * 16 + 8), 4);
        if (head && ((head & 3) || head < 0x100000u || head >= PS2_RAM_SIZE))
            std::cerr << "[native:callbacks] object=0x" << std::hex << object << " base=0x" << base
                      << " head=0x" << head << std::dec << " slot=" << slot << '\n';
        if (head && ((head & 3) || head < 0x100000u || head >= PS2_RAM_SIZE))
            if (const char* path = ([] { static const char *cached = std::getenv("BL3_EVENT_DUMP"); return cached; }())) {
                std::ofstream dump(path, std::ios::binary);
                dump.write(reinterpret_cast<const char*>(ram), PS2_RAM_SIZE);
            }
    }
    FUN_00140060_0x140060(ram, context, host);
}

template<PS2Runtime::RecompiledFunction Service>
static void sdkService(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    context->pc = GPR_U32(context, 31);
    Service(ram, context, host);
    if constexpr (Service == ps2_stubs::sceMcGetInfo || Service == ps2_stubs::sceMcSync || Service == ps2_stubs::sceMcGetDir) {
        if (BL3_CACHED_ENV("BL3_TRACE")) {
            static unsigned calls = 0;
            if (calls++ < 16u || calls % 256u == 0u)
                std::fprintf(stderr, "[mc-transition] service=%s return=%d a0=0x%x a1=0x%x a2=0x%x\n",
                    Service == ps2_stubs::sceMcGetInfo ? "GetInfo" : Service == ps2_stubs::sceMcSync ? "Sync" : "GetDir",
                    static_cast<int32_t>(GPR_U32(context,2)),GPR_U32(context,4),GPR_U32(context,5),GPR_U32(context,6));
        }
    }
}

static void gameEndOfHeap(uint8_t*, R5900Context* context, PS2Runtime* host) {
    // entry reserves a 0x40000 stack below 32 MiB; 13c820 requests
    // 0x1b12700 bytes from sbrk(0x49d900), plus malloc metadata.
    // Host SDK scratch must not share that game's untracked malloc arena.
    constexpr uint32_t gameLimit = 0x01fc0000u;
    if (host->guestHeapBase() != gameLimit)
        host->configureGuestHeap(gameLimit, 0x01fd0000u);
    SET_GPR_U32(context, 2, gameLimit);
    context->pc = GPR_U32(context, 31);
}

static void battleEndOfHeap(uint8_t*, R5900Context* context, PS2Runtime* host) {
    // BATTLES.ELF: SetupHeap(0x573b98, -1) with the main stack at 0x01ff0000..0x02000000, so sbrk
    // owns everything up to the stack. Host SDK scratch goes to RAM reserved for the kernel,
    // below the callback stacks (PS2Runtime::excludeAsyncCallbackStacksAbove).
    constexpr uint32_t scratchBase = 0x00020000u;
    if (host->guestHeapBase() != scratchBase)
        host->configureGuestHeap(scratchBase, 0x00080000u);
    SET_GPR_U32(context, 2, 0x01ff0000u);
    context->pc = GPR_U32(context, 31);
}

static void registerRpc(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    // This EE SDK passes arguments 5..7 in t0..t2, not in the o32 stack slots.
    const uint32_t scratch = host->guestMalloc(32u, 16u);
    if (!scratch) throw std::runtime_error("SIF RPC registration scratch exhausted");
    R5900Context call = *context;
    R5900Context* callContext = &call;
    SET_GPR_U32(&call, 29, scratch);
    for (unsigned i = 0; i < 3; ++i) {
        const uint32_t value = GPR_U32(context, 8 + i);
        std::memcpy(getMemPtr(ram, scratch + 16u + i * 4u), &value, 4);
    }
    ps2_stubs::sceSifRegisterRpc(ram, &call, host);
    SET_GPR_U32(context, 2, GPR_U32(callContext, 2));
    if (BL3_CACHED_ENV("BL3_RPC_AUDIT"))
        std::cerr << "[rpc-audit] registered sid=0x" << std::hex << GPR_U32(context, 5)
                  << " handler=0x" << GPR_U32(context, 6) << std::dec << '\n';
    context->pc = GPR_U32(context, 31);
    host->guestFree(scratch);
}

// This SDK's private load-module entry additionally returns the IRX start result through a3.
static void loadModule(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    const auto resultAddress = GPR_U32(context, 7);
    const auto argumentSize = GPR_U32(context, 5);
    std::string path;
    for (uint32_t i = 0; i < 1024; ++i) {
        const auto byte = *getMemPtr(ram, GPR_U32(context, 4) + i);
        if (!byte) break;
        path.push_back(static_cast<char>(byte));
    }
    ps2x::iop::ModuleLoadResult result;
    if (!path.empty() && path.size() < 1024 && argumentSize <= 65536) {
        std::vector<uint8_t> arguments(argumentSize);
        for (uint32_t i = 0; i < argumentSize; ++i)
            arguments[i] = *getMemPtr(ram, GPR_U32(context, 6) + i);
        result = host->loadIopModule(path, arguments.data(), argumentSize);
    }
    if (resultAddress)
        std::memcpy(getMemPtr(ram, resultAddress), &result.startResult, sizeof(result.startResult));
    SET_GPR_S32(context, 2, result.handled ? result.moduleId : -1);
    context->pc = GPR_U32(context, 31);
    std::cerr << "[native:module] " << path << " id=" << result.moduleId
              << " start=" << result.startResult << '\n';
}

static void layerSearchFile(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    context->pc = GPR_U32(context, 31);
    // This disc has one layer. Its SDK returns a 36-byte extended sceCdlFILE.
    if (GPR_U32(context, 6) != 0) {
        std::cerr << "[native:disc] Unsupported nonzero disc layer\n";
        SET_GPR_S32(context, 2, 0);
        return;
    }
    const auto destination = GPR_U32(context, 4);
    ps2_stubs::sceCdSearchFile(ram, context, host);
    if (GPR_U32(context, 2)) {
        const uint32_t flags = 0;
        std::memcpy(getMemPtr(ram, destination + 32), &flags, sizeof(flags));
    }
}

static uint32_t discCallback = 0;
static void setDiscCallback(uint8_t*, R5900Context* context, PS2Runtime*) {
    const uint32_t previous = discCallback;
    discCallback = GPR_U32(context, 4);
    SET_GPR_U32(context, 2, previous);
    context->pc = GPR_U32(context, 31);
    std::cerr << "[native:disc] callback=0x" << std::hex << discCallback << std::dec << '\n';
}

static void readDisc(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    const auto sector = GPR_U32(context, 4), count = GPR_U32(context, 5);
    context->pc = GPR_U32(context, 31);
    ps2_stubs::sceCdRead(ram, context, host);
    static unsigned traces = 0;
    if (traces++ < 24)
        std::cerr << "[native:disc] read sector=" << sector << " count=" << count
                  << " accepted=" << GPR_U32(context, 2) << '\n';
    if (!GPR_U32(context, 2) || !discCallback) return;
    // The host read is synchronous; deliver the SDK's Read completion before the caller waits.
    GuestInvocation invocation{};
    invocation.kind = GuestInvocationKind::HleCall;
    invocation.context = *context;
    invocation.context.pc = discCallback;
    SET_GPR_U32(&invocation.context, 4, 1u);
    SET_GPR_U32(&invocation.context, 29, host->eeScheduler().invocationStackTop());
    SET_GPR_U32(&invocation.context, 31, 0u);
    host->eeScheduler().invokeCurrent(std::move(invocation));
}

static int testInterruptMask() {
    auto ownedRuntime = std::make_unique<PS2Runtime>();
    auto& runtime = *ownedRuntime;
    installFlowBindings(runtime);
    installSceneStateBindings(runtime);
    for (const auto& binding : flowBindings)
        if (!runtime.hasFunction(binding.address))
            throw std::runtime_error("Recovered guest entry is not registered: " + std::to_string(binding.address));
    for (uint32_t entry : {0x156520u, 0x235f40u, 0x2562d0u, 0x145d3cu, 0x146284u, 0x23be38u,
                           0x199060u, 0x199070u, 0x199078u, 0x199084u,
                           0x1c7760u, 0x1c7778u, 0x1c7784u, 0x265810u, 0x265984u,
                           0x26cad0u, 0x26cb10u, 0x26cd70u, 0x26cde0u, 0x277ac4u})
        if (!runtime.hasFunction(entry)) throw std::runtime_error("Original startup worker/callback/fragment entry is not registered");
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    R5900Context context{};
    for (uint32_t pc : {0x18b0f4u, 0x18b104u, 0x18b138u, 0x18b148u, 0x18b15cu})
        if (runtime.lookupFunction(pc) != runtime.lookupFunction(0x18b080u))
            throw std::runtime_error("Story resume redirected to a partial function");
    {
        // Minigolf scales the ball shadow by 1 - 1/height using the game's software doubles. Their sign
        // tests need the whole 64-bit register; a 32-bit test turned small heights into a huge black shadow.
        auto softDouble = [&](uint32_t entry, double left, double right) {
            R5900Context test{};
            uint64_t a = 0, b = 0;
            std::memcpy(&a, &left, sizeof a);
            std::memcpy(&b, &right, sizeof b);
            SET_GPR_U64((&test), 4, a);
            SET_GPR_U64((&test), 5, b);
            SET_GPR_U32((&test), 29, 0x1f00000u);
            SET_GPR_U32((&test), 31, 0x123450u);
            test.pc = entry;
            for (int step = 0; test.pc != 0x123450u; ++step) {
                if (step == 1000 || !runtime.hasFunction(test.pc))
                    throw std::runtime_error("Software double routine did not return");
                runtime.lookupFunction(test.pc)(ram.data(), &test, &runtime);
            }
            const uint64_t bits = GPR_U64((&test), 2);
            double result = 0;
            std::memcpy(&result, &bits, sizeof result);
            return result;
        };
        for (double height : {0.0009765625, 0.0213, 0.125, 0.37, 0.93, 1.0, 1.7, 3.0, 42.5, 900.0}) {
            const double inverse = softDouble(0x11a918u, 1.0, height);
            const double scale = softDouble(0x11a628u, 1.0, inverse);
            if (std::abs(inverse - 1.0 / height) > 1e-12 / height ||
                std::abs(scale - (1.0 - 1.0 / height)) > 1e-12 * (1.0 + 1.0 / height))
                throw std::runtime_error("Software double 1 - 1/h is wrong for h=" + std::to_string(height) +
                                         ": " + std::to_string(scale));
        }
    }
    {
        R5900Context test{};
        SET_GPR_U32((&test), 31, 0x123450u);
        SET_GPR_U32((&test), 4, 1u);
        test.pc = 0x3f3990u;
        if (!kartSlot(test.pc) || !kartSlot(0x3f38e0u) || !kartSlot(0x4140c0u))
            throw std::runtime_error("KART callback missing");
        kartSlot(test.pc)(ram.data(), &test, &runtime);
        if (test.pc != 0x3f38e0u || GPR_U64((&test), 4) || GPR_U32((&test), 31) != 0x123450u)
            throw std::runtime_error("KART story entry failed");
        constexpr uint32_t firstCase[] = {0x3c02001au, 0x1000001du, 0x344241b3u};
        test.pc = 0x3dfb08u;
        std::memcpy(ram.data() + test.pc, firstCase, sizeof(firstCase));
        kartSlot(test.pc)(ram.data(), &test, &runtime);
        if (test.pc != 0x3dfb84u || !kartSlot(test.pc) || GPR_U32((&test), 2) != 0x1a41b3u)
            throw std::runtime_error("KART resource switch failed");
        test.pc = 0x20e710u;
        std::memset(ram.data() + 0x3a12f4u, 0xff, 4);
        runtime.lookupFunction(test.pc)(ram.data(), &test, &runtime);
        uint32_t state;
        std::memcpy(&state, ram.data() + 0x3a12f4u, 4);
        if (state || GPR_U32((&test), 3) != 0x10000u || test.pc != 0x123450u)
            throw std::runtime_error("Attraction return failed");
    }
    auto& scheduler = runtime.eeScheduler();
    scheduler.bindMainContextForSyscall(context, ram.data());
    for (bool dmac : {false, true}) {
        // The scheduler starts with all causes enabled, matching its normal reset path.
        if (scheduler.setIrqCauseEnabled(dmac, 2, false) != 1 ||
            scheduler.setIrqCauseEnabled(dmac, 2, false) != 0 ||
            scheduler.setIrqCauseEnabled(dmac, 2, true) != 1 ||
            scheduler.setIrqCauseEnabled(dmac, 2, true) != 0 ||
            scheduler.setIrqCauseEnabled(dmac, 32, true) != -1)
            throw std::runtime_error("Interrupt mask transition test failed");
        const int restore = scheduler.setIrqCauseEnabled(dmac, 2, false);
        if (restore != 1 || scheduler.setIrqCauseEnabled(dmac, 2, restore != 0) != 1)
            throw std::runtime_error("Nested interrupt restore test failed");
    }
    const int semaphore = scheduler.createSemaphore(0, 1, 0, 0);
    auto* testContext = &context;
    {
        const auto savedPaths = PS2Runtime::getIoPaths();
        auto testPaths = savedPaths;
        testPaths.mcRoot = std::filesystem::temp_directory_path() /
            ("bl3-mc-create-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        if (!std::filesystem::create_directory(testPaths.mcRoot))
            throw std::runtime_error("Cannot isolate memory card self-check");
        PS2Runtime::setIoPaths(testPaths);
        ps2_stubs::sceMcInit(ram.data(), testContext, &runtime);
        std::memcpy(ram.data() + 0x1000, "/create-test", 13);
        const auto file = testPaths.mcRoot / "create-test";
        for (int pass = 0; pass < 2; ++pass) {
            SET_GPR_U32(testContext, 4, 0);
            SET_GPR_U32(testContext, 5, 0);
            SET_GPR_U32(testContext, 6, 0x1000);
            SET_GPR_U32(testContext, 7, 0x200);
            ps2_stubs::sceMcOpen(ram.data(), testContext, &runtime);
            SET_GPR_U32(testContext, 5, 0x1100);
            SET_GPR_U32(testContext, 6, 0x1104);
            ps2_stubs::sceMcSync(ram.data(), testContext, &runtime);
            int32_t fd;
            std::memcpy(&fd, ram.data() + 0x1104, 4);
            if (fd < 0) throw std::runtime_error("libmc O_CREAT without access bits failed");
            SET_GPR_U32(testContext, 4, fd);
            ps2_stubs::sceMcClose(ram.data(), testContext, &runtime);
            if (!pass) std::ofstream(file, std::ios::binary) << "keep";
            else if (std::filesystem::file_size(file) != 4)
                throw std::runtime_error("libmc O_CREAT truncated existing save");
        }
        ps2_stubs::sceMcEnd(ram.data(), testContext, &runtime);
        PS2Runtime::setIoPaths(savedPaths);
        std::filesystem::remove(file);
        std::filesystem::remove(testPaths.mcRoot);
    }
    SET_GPR_U32(testContext, 4, semaphore);
    SET_GPR_U32(testContext, 5, 0x100u);
    ps2_syscalls::ReferSemaStatus(ram.data(), &context, &runtime);
    uint32_t status[2]{};
    std::memcpy(status, ram.data() + 0x100, sizeof(status));
    if (GPR_U32(testContext, 2) != static_cast<uint32_t>(semaphore) || status[0] != 0 || status[1] != 1)
        throw std::runtime_error("Semaphore status identity/count test failed");
    for (uint32_t port = 0; port < 2; ++port)
        for (uint32_t slot = 0; slot < 4; ++slot) {
            SET_GPR_U32(testContext, 4, port);
            SET_GPR_U32(testContext, 5, slot);
            SET_GPR_U32(testContext, 6, 0x200 + (port * 4 + slot) * 256);
            ps2_stubs::scePadPortOpen(ram.data(), testContext, &runtime);
            if (GPR_U32(testContext, 2) != 1) throw std::runtime_error("Multitap slot open failed");
        }
    SET_GPR_U32(testContext, 4, 0);
    SET_GPR_U32(testContext, 5, 0);
    ps2_stubs::scePadGetDmaStr(ram.data(), testContext, &runtime);
    if (GPR_U32(testContext, 2) != 0x200) throw std::runtime_error("Multitap slots share DMA state");
    SET_GPR_U32(testContext, 6, 4);
    SET_GPR_U32(testContext, 7, static_cast<uint32_t>(-1));
    ps2_stubs::scePadInfoMode(ram.data(), testContext, &runtime);
    if (GPR_U32(testContext, 2) != 2) throw std::runtime_error("Pad capability table must expose digital and analog");
    SET_GPR_U32(testContext, 7, 1);
    ps2_stubs::scePadInfoMode(ram.data(), testContext, &runtime);
    if (GPR_U32(testContext, 2) != 7) throw std::runtime_error("Pad analog capability must exist before mode negotiation");
    ps2_stubs::scePadGetState(ram.data(), testContext, &runtime);
    if (GPR_U32(testContext, 2) != 0) throw std::runtime_error("No host sample must report disconnected");
    SET_GPR_U32(testContext, 6, 1);
    ps2_stubs::scePadSetMainMode(ram.data(), testContext, nullptr);
    ps2_stubs::scePadEnterPressMode(ram.data(), testContext, nullptr);
    SET_GPR_U32(testContext, 6, 0x1000);
    ps2_stubs::scePadRead(ram.data(), testContext, nullptr);
    if (GPR_U32(testContext, 2) != 1 || ram[0x1001] != 0x79)
        throw std::runtime_error("DS2 pressure reads must identify the 18-byte payload as 0x79");
    SET_GPR_U32(testContext, 5, 4);
    ps2_stubs::scePadPortOpen(ram.data(), testContext, &runtime);
    if (GPR_U32(testContext, 2) != 0) throw std::runtime_error("Invalid multitap slot accepted");
    auto& memory = runtime.memory();
    if (!memory.initialize()) throw std::runtime_error("VIF test memory initialization failed");
    std::vector<std::vector<uint8_t>> gifPackets;
    memory.setGifPacketCallback([&](const uint8_t* bytes, uint32_t size) {
        gifPackets.emplace_back(bytes, bytes + size);
    });
    std::vector<uint8_t> vif;
    auto append = [&](uint64_t value, size_t size) {
        const auto offset = vif.size();
        vif.resize(offset + size);
        std::memcpy(vif.data() + offset, &value, size);
    };
    append(0x50000001u, 4); // DIRECT: an IMAGE tag whose payload follows in a later DIRECT.
    append((2ull << 58) | 0x8002u, 8);
    append(0, 8);
    append(0, 4); // A VIF NOP must not be mistaken for pixel data.
    append(0x51000002u, 4);
    const size_t pixels = vif.size();
    for (unsigned i = 0; i < 32; ++i) vif.push_back(static_cast<uint8_t>(0x80 + i));
    append(0x50000002u, 4);
    append(0x1000000000008001ull, 8);
    append(0xe, 8);
    append(0, 8);
    append(0x61, 8); // GS FINISH after the image must survive VIF decoding.
    memory.processVIF1Data(vif.data(), static_cast<uint32_t>(vif.size()));
    if (gifPackets.size() != 3 || gifPackets[1].size() != 48 || gifPackets[2].size() != 32 ||
        std::memcmp(gifPackets[1].data() + 16, vif.data() + pixels, 32) || gifPackets[2][24] != 0x61)
        throw std::runtime_error("VIF DIRECT image continuation/FINISH regression test failed");
    // END tags keep TADR, advance MADR and signal one completion even without payload.
    memory.consumeCompletedDmacCauses();
    for (uint32_t qwc : {0u, 1u}) {
        memory.write32(0x8000u, 0x70000000u | qwc);
        for (uint32_t at = 0x8004u; at < 0x8020u; at += 4u) memory.write32(at, 0u);
        memory.write32(0x10009030u, 0x8000u);
        memory.write32(0x10009020u, 0u);
        memory.write32(0x10009000u, 0x105u);
        const auto causes = memory.consumeCompletedDmacCauses();
        if (memory.m_ioRegisters[0x10009000u] & 0x100u ||
            memory.read32(0x10009030u) != 0x8000u ||
            memory.read32(0x10009010u) != 0x8010u + qwc * 16u ||
            !(memory.read32(0x1000e010u) & 2u) || causes != std::vector<uint32_t>{1u})
            throw std::runtime_error("VIF1 END chain completion/register/interrupt test failed");
    }
    // The first story frame contains 10,621 tags. Its completion must wake the VIF1 worker.
    constexpr uint32_t chainStart = 0x10000u;
    constexpr uint32_t chainEnd = chainStart + (10621u - 1u) * 16u;
    for (uint32_t tag = chainStart; tag < chainEnd; tag += 16u)
        memory.write32(tag, 0x10000000u); // CNT with no payload.
    memory.write32(chainEnd, 0x70000000u);
    memory.write32(0x1000e010u, 2u);
    memory.write32(0x10009030u, chainStart);
    memory.write32(0x10009000u, 0x1c5u);
    if ((memory.read32(0x10009000u) & 0x100u) ||
        memory.read32(0x10009030u) != chainEnd ||
        !(memory.read32(0x1000e010u) & 2u) ||
        memory.consumeCompletedDmacCauses() != std::vector<uint32_t>{1u})
        throw std::runtime_error("Long VIF1 DMA chain did not complete");
    memory.m_ioRegisters[0x10009000u] = 0x100u;
    if (memory.read32(0x10009000u) != 0x100u || memory.read32(0x10009000u) != 0x100u)
        throw std::runtime_error("Reading VIF1 CHCR must not finish DMA");
    memory.m_ioRegisters[0x10009000u] = 0;
    std::cout << "Kernel/PAD/VIF continuation, DMA END and 10,621-tag VIF1 checks passed.\n";
    return 0;
}


// LoadExecPS2(path, argc, argv) replaces the running program. The host equivalent is to stop
// this runtime and start the executable again on the named ELF; SetupThread hands the new
// program argv[0]=path followed by the caller's arguments, as the PS2 kernel does.
static std::vector<std::string> pendingExec;

static std::string guestString(uint8_t* ram, uint32_t address) {
    std::string text;
    for (uint32_t i = 0; address && i < 256; ++i) {
        const uint8_t* c = getMemPtr(ram, address + i);
        if (!c || !*c) break;
        text.push_back(static_cast<char>(*c));
    }
    return text;
}

static void loadExecProgram(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    const std::string path = guestString(ram, GPR_U32(context, 4));
    const int32_t argc = static_cast<int32_t>(GPR_U32(context, 5));
    const uint32_t argv = GPR_U32(context, 6);
    pendingExec = {path};
    for (int32_t i = 0; i < argc && i < 15; ++i) {
        const uint8_t* slot = getMemPtr(ram, argv + static_cast<uint32_t>(i) * 4u);
        uint32_t pointer = 0;
        if (slot) std::memcpy(&pointer, slot, 4);
        pendingExec.push_back(guestString(ram, pointer));
    }
    std::cerr << "[native:loadexec] path=" << path << " argc=" << argc;
    for (size_t i = 1; i < pendingExec.size(); ++i) std::cerr << " \"" << pendingExec[i] << '"';
    std::cerr << std::endl;
    context->pc = GPR_U32(context, 31);
    host->requestStop();
}

static std::wstring quotedArgument(const std::wstring& value) {
    return L"\"" + value + L"\"";
}

// Starts the program LoadExecPS2 named and returns its exit code, or -1 if it cannot start.
static int runPendingExec(const std::filesystem::path& executable, const std::filesystem::path& elf,
                          const std::filesystem::path& disc) {
    std::string name = pendingExec.front();
    if (const auto slash = name.find_last_of("\\/:"); slash != std::string::npos) name = name.substr(slash + 1);
    if (const auto version = name.find(';'); version != std::string::npos) name.resize(version);
    const auto target = elf.parent_path() / name;
    if (name.empty() || !std::filesystem::is_regular_file(target)) {
        std::cerr << "[native:loadexec] program not found: " << target << '\n';
        return -1;
    }
    std::vector<std::wstring> owned = {quotedArgument(executable.wstring()), quotedArgument(target.wstring()),
                                       quotedArgument(disc.wstring())};
    for (const auto& argument : pendingExec)
        owned.push_back(quotedArgument(std::filesystem::path(argument).wstring()));
    std::vector<const wchar_t*> arguments;
    for (const auto& argument : owned) arguments.push_back(argument.c_str());
    arguments.push_back(nullptr);
    std::cerr << "[native:loadexec] starting " << target << std::endl;
    std::cout.flush();
    const intptr_t code = _wspawnv(_P_WAIT, executable.wstring().c_str(), arguments.data());
    return code < 0 ? -1 : static_cast<int>(code);
}

// Development builds pass the extracted game's ELF; packaged builds use data/ beside the executable.
bool resolveGameCode(const uint8_t*, uint32_t, PS2Runtime::RecompiledFunction&);

static int testHouseCallbacks(const char* path) {
    auto host = std::make_unique<PS2Runtime>();
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    std::ifstream input(path, std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(ram.data() + 0x3b8180u), 234112))
        throw std::runtime_error("Cannot load BOMHOUSE.BIN");
    installHouseCallbacks();
    auto word = [&](uint32_t pc) {
        uint32_t value;
        std::memcpy(&value, ram.data() + pc, sizeof(value));
        return value;
    };
    constexpr uint32_t root = 0xa50000u, object = 0xa571c0u, gp = 0x33fef0u;
    std::memcpy(ram.data() + gp - 0x6348u, &root, 4);
    std::memcpy(ram.data() + root + 0x20u, &object, 4);
    for (const auto& step : houseCallbacks) {
        const uint32_t expected[] = {0x3c040000u | ((step.next + 0x8000u) >> 16),
            0x08000000u | (step.setter >> 2), 0x24840000u | (step.next & 0xffffu)};
        if (std::memcmp(ram.data() + step.pc, expected, sizeof(expected)))
            throw std::runtime_error("Unexpected BOMHOUSE instructions");
        PS2Runtime::RecompiledFunction fn = nullptr, next = nullptr;
        if (!resolveGameCode(ram.data(), step.pc, fn) || !fn ||
            !resolveGameCode(ram.data(), step.next, next) || !next)
            throw std::runtime_error("Unregistered BOMHOUSE callback");
        R5900Context context{};
        auto* ctx = &context;
        ctx->pc = step.pc;
        SET_GPR_U32(ctx, 28, gp);
        SET_GPR_U32(ctx, 31, 0x14979cu);
        ram[object + 0x2d] = 0;
        fn(ram.data(), ctx, host.get());
        if (ctx->pc != step.setter) throw std::runtime_error("Invalid BOMHOUSE tail call");
        host->lookupFunction(ctx->pc)(ram.data(), ctx, host.get());
        if (ctx->pc != 0x14979cu || word(object + 0x18) != step.next ||
            ram[object + 0x2d] != (step.setter == 0x1499f0u))
            throw std::runtime_error("Invalid BOMHOUSE transition");
    }
    std::cout << "BOMHOUSE: 4 original callback and return checks passed.\n";
    return 0;
}

// Exercise the actual compiled switches against the original overlay and its
// RAM fingerprint, including the two-player variants and out-of-range path.
static int testMinigameTables(const char* path) {
    auto host = std::make_unique<PS2Runtime>();
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    std::ifstream input(path, std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(ram.data() + 0x3b8180u), 939776))
        throw std::runtime_error("Cannot load MINIGAME.BIN");
    auto dispatch = [&](R5900Context* ctx) {
        PS2Runtime::RecompiledFunction fn = nullptr;
        if (!resolveGameCode(ram.data(), ctx->pc, fn) || !fn)
            throw std::runtime_error("Missing MINIGAME function");
        fn(ram.data(), ctx, host.get());
    };
    installMinigameTimers();
    for (uint32_t pc : {0x406080u, 0x4519f0u}) {
        R5900Context context{};
        auto* ctx = &context;
        ctx->pc = pc;
        constexpr float time = 27.5f;
        std::memcpy(ram.data() + 0xaba1e0u, &time, sizeof(time));
        SET_GPR_U32(ctx, 4, 0xaba1e0u);
        SET_GPR_U32(ctx, 31, 0x1400a0u);
        dispatch(ctx);
        if (ctx->pc != 0x3f74c0u || ctx->f[12] != time ||
            GPR_U32(ctx, 4) != (pc == 0x4519f0u ? 20u : 19u) ||
            GPR_U32(ctx, 31) != 0x1400a0u || !host->hasFunction(0x1331a0u))
            throw std::runtime_error("Invalid MINIGAME timer callback");
    }
    struct Switch { uint32_t start, resume, first, fallback; };
    for (auto table : {Switch{0x3f8ba0u, 0x3f8f50u, 0x4941b0u, 0u},
                       Switch{0x3f8f90u, 0x3f9334u, 0x100fu, 0xffffffffu},
                       Switch{0x3f9380u, 0x3f9754u, 0x1005u, 0xffffffffu}}) {
        for (unsigned i = 0; i <= 75; ++i) {
            for (unsigned variant : {0u, 1u}) {
                R5900Context context{};
                auto* ctx = &context;
                ctx->pc = table.start;
                SET_GPR_U32(ctx, 4, i);
                SET_GPR_U32(ctx, 5, variant);
                SET_GPR_U32(ctx, 31, 0x3fdf60u);
                dispatch(ctx);
                const auto value = GPR_U32(ctx, 2);
                if (ctx->pc != table.resume || (!i && value != table.first) ||
                    (i == 75 && value != table.fallback))
                    throw std::runtime_error("Invalid MINIGAME switch result");
                dispatch(ctx);
                if (ctx->pc != 0x3fdf60u)
                    throw std::runtime_error("Invalid MINIGAME return");
            }
        }
    }
    std::cout << "MINIGAME: 2 timers and 456 switch and return checks passed.\n";
    return 0;
}

// Runs the original event queue (0x140060) with 0x1cdb10 as its callback, the call that closed
// the game on zone changes, and checks the three calls it makes and its return to 0x1400a0.
static std::vector<std::array<uint32_t, 5>> eventCalls;
static int testEventCallbacks() {
    auto host = std::make_unique<PS2Runtime>();
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    installFlowBindings(*host);
    installSceneStateBindings(*host);
    constexpr uint32_t targets[] = {0x107774u, 0x1077a4u, 0x1077c8u, 0x120048u, 0x142fe0u, 0x1c4230u, 0x1cdb10u, 0x1cdb28u, 0x1cdb34u, 0x1cdb48u,
                                    0x1f1d30u, 0x1f3aa0u, 0x1f41b0u, 0x1f6e80u, 0x1fa650u};
    for (const uint32_t target : targets)
        if (!host->hasFunction(target)) throw std::runtime_error("Unregistered event callback");
    // MMI exchanges used by BATTLES.ELF (matrix code): even elements swap, odd ones stay.
    const __m128i halves = _mm_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7), words = _mm_setr_epi32(0, 1, 2, 3);
    const auto same = [](__m128i a, __m128i b) { return _mm_movemask_epi8(_mm_cmpeq_epi8(a, b)) == 0xffff; };
    if (!same(PS2_PEXEW(words), _mm_setr_epi32(2, 1, 0, 3)) || !same(PS2_PROT3W(words), _mm_setr_epi32(1, 2, 0, 3)) ||
        !same(PS2_PEXEH(halves), _mm_setr_epi16(2, 1, 0, 3, 6, 5, 4, 7)))
        throw std::runtime_error("MMI exchange semantics");
    const __m128i upper = _mm_setr_epi16(10, 11, 12, 13, 14, 15, 16, 17);
    if (!same(PS2_PINTH(upper, halves), _mm_setr_epi16(0, 14, 1, 15, 2, 16, 3, 17)))
        throw std::runtime_error("PINTH semantics");
    // The R5900 FPU only rounds toward zero; out-of-range values saturate.
    if (FPU_CVT_W_S(2.75f) != 2 || FPU_CVT_W_S(-2.75f) != -2 || FPU_CVT_W_S(3.0e9f) != INT32_MAX ||
        FPU_CVT_W_S(-3.0e9f) != INT32_MIN)
        throw std::runtime_error("CVT.W.S semantics");
    const auto record = [](uint8_t*, R5900Context* ctx, PS2Runtime*) {
        eventCalls.push_back({ctx->pc, GPR_U32(ctx, 4), GPR_U32(ctx, 5), GPR_U32(ctx, 6), GPR_U32(ctx, 31)});
        ctx->pc = GPR_U32(ctx, 31);
    };
    for (const auto& binding : bankBindings)
        if (binding.table[(binding.address - *binding.base) / 4] != binding.function)
            throw std::runtime_error("Overlay entry not installed");
    for (const uint32_t callee : {0x126668u, 0x1270d8u, 0x1cd1d0u}) host->replaceFunction(callee, record);

    constexpr uint32_t queue = 0xa00000u, slots = 0xa00100u, node = 0xa00200u, object = 0x896730u;
    constexpr uint32_t stack = 0x1fbfe00u, finish = 0x140300u;
    const auto store = [&](uint32_t address, uint32_t value) { std::memcpy(ram.data() + address, &value, 4); };
    store(queue, slots);
    store(slots + 8u, node);
    store(node + 4u, 0x1cdb10u);
    store(node + 8u, object);
    R5900Context context{};
    auto* ctx = &context;
    ctx->pc = 0x140060u;
    SET_GPR_U32(ctx, 4, queue);
    SET_GPR_U32(ctx, 16, 0x1234u);
    SET_GPR_U32(ctx, 29, stack);
    SET_GPR_U32(ctx, 31, finish);
    host->lookupFunction(ctx->pc)(ram.data(), ctx, host.get());

    // 0x1cdb10 runs with the queue's 0x40-byte frame and its own 0x60-byte frame.
    constexpr uint32_t local = stack - 0x40u - 0x60u + 0x20u;
    if (eventCalls.size() != 3 || eventCalls[0][0] != 0x126668u || eventCalls[0][1] != local ||
        eventCalls[0][4] != 0x1cdb28u || eventCalls[1][0] != 0x1270d8u || eventCalls[1][1] != local ||
        eventCalls[1][2] != object + 0x1f0u || eventCalls[1][4] != 0x1cdb34u ||
        eventCalls[2] != std::array<uint32_t, 5>{0x1cd1d0u, object, local, 9u, 0x1cdb48u})
        throw std::runtime_error("Invalid calls from 0x1cdb10");
    if (ctx->pc != finish || GPR_U32(ctx, 29) != stack || GPR_U32(ctx, 16) != 0x1234u)
        throw std::runtime_error("Event queue did not return after 0x1cdb10");
    std::cout << "Event queue: 0x1cdb10 call, return to 0x1400a0, 15 callback entries and "
              << std::size(bankBindings) << " overlay entries passed.\n";
    return 0;
}

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--test-house") return testHouseCallbacks(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--test-minigames") return testMinigameTables(argv[2]);
        if (argc == 2 && std::string_view(argv[1]) == "--test-interrupts") return testInterruptMask();
        if (argc == 2 && std::string_view(argv[1]) == "--test-filter") return bl3TestPresentFilter();
        if (argc == 2 && std::string_view(argv[1]) == "--test-events") return testEventCallbacks();
        const auto executable = std::filesystem::absolute(argv[0]);
        const auto data = executable.parent_path() / "data";
        std::filesystem::path project;
        for (auto parent = executable.parent_path(); !parent.empty(); parent = parent.parent_path()) {
            if (std::filesystem::is_regular_file(parent / "BombermanLand3JPN.iso") &&
                std::filesystem::is_regular_file(parent / "work/original/SLPM_626.43")) { project = parent; break; }
            if (parent == parent.parent_path()) break;
        }
        const auto elf = argc > 1 ? std::filesystem::absolute(argv[1]) :
            (!project.empty() ? project / "work/original/SLPM_626.43" : data / "SLPM_626.43");
        const auto disc = argc > 2 ? std::filesystem::absolute(argv[2]) :
            (!project.empty() ? project / "BombermanLand3JPN.iso" : std::filesystem::path{});
        if (disc.empty() || !std::filesystem::is_regular_file(disc))
            throw std::runtime_error("No se encuentra la ISO japonesa original. Use Lanzar Bomberman Land 3.cmd.");
        auto paths = PS2Runtime::getIoPaths();
        paths.cdImage = disc;
        paths.mcRoot = executable.parent_path() / "saves";
        PS2Runtime::setIoPaths(paths);
        std::cerr << "[native:launch] exe=" << executable << " elf=" << elf << " iso=" << disc << '\n';
        if (!std::filesystem::is_regular_file(elf)) {
            std::cerr << "No se encuentran los datos de Bomberman Land 3: " << elf << '\n';
            return 2;
        }
        // Arguments after the ELF and the disc are the guest's argv, given by LoadExecPS2.
        if (argc > 3) {
            std::vector<std::string> guestArguments;
            for (int i = 3; i < argc; ++i) guestArguments.emplace_back(argv[i]);
            ps2_syscalls::setBootArguments(std::move(guestArguments));
        }
        {
        PS2Runtime runtime;
        runtime.setMissingFunctionPolicy(PS2Runtime::MissingFunctionPolicy::Stop);
        if (!runtime.initialize("Bomberman Land 3 - Desarrollo")) {
            std::cerr << "No se pudo iniciar gráficos o audio.\n";
            return 3;
        }
        initializeOriginalSpu2();
        if (!runtime.loadELF(elf.string())) {
            std::cerr << "No se pudieron cargar los datos del juego.\n";
            return 4;
        }
        std::string initialName = elf.filename().string();
        for (char& c : initialName) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (initialName == "BATTLES.ELF") {
            runtime.replaceFunction(0x002a90c8u, loadExecProgram);
            runtime.replaceFunction(0x002a0000u, battleEndOfHeap);
            installBattleReadTrace(runtime);
        }
        if (initialName != "BATTLES.ELF") {
        // 0x112308 is the game's exec(path, argc, argv) wrapper that ends in LoadExecPS2 (0x108ce0).
        runtime.replaceFunction(0x00112308u, loadExecProgram);
        runtime.replaceFunction(0x00109080u, gameEndOfHeap);
        runtime.replaceFunction(0x001073e8u, sdkService<ps2_stubs::sceMpegIsEnd>);
        // Exact missing eight-byte original function, generated with ps2xRecomp.
        runtime.replaceFunction(0x00146290u, FUN_00146290_0x146290);
        // Scene-state function reached through the object vtable at 0x149794. The
        // code-range export split it into fragments, so the complete recovered body
        // is registered explicitly.
        installFlowBindings(runtime);
        installSceneStateBindings(runtime);
        // This SDK installs these address-taken helpers using SetSyscall(0x83/0x5a).
        // Their original bodies implement the same word search and copy services.
        runtime.replaceFunction(0x00111dd0u, [](uint8_t* ram, R5900Context* context, PS2Runtime* host) {
            ps2_syscalls::FindAddress(ram, context, host);
            context->pc = GPR_U32(context, 31);
        });
        runtime.replaceFunction(0x00111d98u, [](uint8_t* ram, R5900Context* context, PS2Runtime* host) {
            ps2_syscalls::Copy(ram, context, host);
            context->pc = GPR_U32(context, 31);
        });
        // Verified SDK signatures use the host's SIF/RPC transport rather than polling physical IOP flags.
        runtime.replaceFunction(0x0010b218u, sdkService<ps2_stubs::sceSifInitCmd>);
        runtime.replaceFunction(0x0010b498u, sdkService<ps2_stubs::sceSifExitCmd>);
        runtime.replaceFunction(0x0010b690u, sdkService<ps2_stubs::sceSifSendCmd>);
        runtime.replaceFunction(0x0010b8e8u, sdkService<ps2_stubs::sceSifInitRpc>);
        runtime.replaceFunction(0x0010bd00u, sdkService<ps2_stubs::sceSifGetOtherData>);
        runtime.replaceFunction(0x0010bf58u, sdkService<ps2_stubs::sceSifBindRpc>);
        runtime.replaceFunction(0x0010c128u, sdkService<ps2_syscalls::sceSifCallRpc>);
        runtime.replaceFunction(0x0010c318u, sdkService<ps2_stubs::sceSifCheckStatRpc>);
        runtime.replaceFunction(0x0010c358u, sdkService<ps2_stubs::sceSifSetRpcQueue>);
        runtime.replaceFunction(0x0010c3f0u, registerRpc);
        runtime.replaceFunction(0x0010ff08u, sdkService<ps2_stubs::sceSifInitIopHeap>);
        runtime.replaceFunction(0x0010ff90u, sdkService<ps2_stubs::sceSifAllocIopHeap>);
        // Without these two the sound code never gave its banks back and IOP memory filled up after ~38 map changes.
        runtime.replaceFunction(0x00110080u, sdkService<ps2_stubs::sceSifFreeSysMemory>);
        runtime.replaceFunction(0x001100f8u, sdkService<ps2_stubs::sceSifFreeIopHeap>);
        runtime.replaceFunction(0x001105e8u, sdkService<ps2_stubs::sceSifLoadFileReset>);
        runtime.replaceFunction(0x00110c30u, loadModule);
        runtime.replaceFunction(0x001111b8u, sdkService<ps2_stubs::sceSifResetIop>);
        runtime.replaceFunction(0x001112f8u, sdkService<ps2_stubs::sceSifIsAliveIop>);
        runtime.replaceFunction(0x00111320u, sdkService<ps2_stubs::sceSifSyncIop>);
        runtime.replaceFunction(0x00111358u, sdkService<ps2_stubs::sceSifRebootIop>);
        // RPC SCMD 0x22 is the disc mode selector in libcdvd.
        runtime.replaceFunction(0x00114b60u, sdkService<ps2_stubs::sceCdMmode>);
        // SID 0x8000059a and its packet layout match libcdvd's sceCdDiskReady.
        runtime.replaceFunction(0x00114968u, sdkService<ps2_stubs::sceCdDiskReady>);
        // SCMD 3, with a four-byte response, is sceCdGetDiskType.
        runtime.replaceFunction(0x00115148u, sdkService<ps2_stubs::sceCdGetDiskType>);
        runtime.replaceFunction(0x00113ec8u, layerSearchFile);
#define BL3_SDK(Address, Name) runtime.replaceFunction(Address, sdkService<ps2_stubs::Name>);
#include "reviewed_sdk_bindings.inc"
#undef BL3_SDK
        runtime.replaceFunction(0x00113930u, setDiscCallback);
        runtime.replaceFunction(0x00114c28u, readDisc);
        runtime.replaceFunction(0x00140060u, traceCallbackList);
        runtime.replaceFunction(0x001400d0u, traceCallbackInit);
        }
        // loadELF configures host/cd roots and resets mcRoot; restore the launcher contract afterwards.
        paths = PS2Runtime::getIoPaths();
        paths.cdImage = disc;
        paths.mcRoot = executable.parent_path() / "saves";
        PS2Runtime::setIoPaths(paths);
        auto diagnosticInput = startDiagnosticInput();
        g_diagnosticRuntime = &runtime;
        auto diagnosticScript = startDiagnosticScript();
        runtime.run();
        shutdownOriginalSpu2();
        }  // The window, GPU and audio close here, before LoadExecPS2 starts the next program.
        if (!pendingExec.empty()) return runPendingExec(executable, elf, disc);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Error de ejecución: " << error.what() << '\n';
        return 1;
    }
}
