// Reinstalled when BATTLES.ELF is loaded; no main-ELF addresses are changed here.
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "ps2_stubs.h"
#include "Syscalls/System.h"
#include "runtime/ee_scheduler.h"
#include <cstring>
#include <iostream>
#include <stdexcept>

extern const uint32_t bank_BATTLES_g_ps2RecompiledFunctionTableBase;
extern const uint32_t bank_BATTLES_g_ps2RecompiledFunctionTableEnd;
extern PS2Runtime::RecompiledFunction bank_BATTLES_g_ps2RecompiledFunctionTable[];

namespace {
uint32_t battleDiscCallback = 0;

template<PS2Runtime::RecompiledFunction Service>
void battleSdkService(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    context->pc = GPR_U32(context, 31);
    Service(ram, context, host);
}

uint8_t* guestSpan(uint8_t* ram, uint32_t address, uint32_t size) {
    if (!ram || !address) return nullptr;
    if (ps2IsScratchpadAddress(address)) {
        const auto offset = ps2ScratchpadOffset(address);
        return offset <= PS2_SCRATCHPAD_SIZE && size <= PS2_SCRATCHPAD_SIZE - offset
                   ? getMemPtr(ram, address) : nullptr;
    }
    if ((address >= 0x40000000u && address < 0x80000000u) || address >= 0xc0000000u) return nullptr;
    const auto offset = address & 0x1fffffffu;
    return offset <= PS2_RAM_SIZE && size <= PS2_RAM_SIZE - offset ? ram + offset : nullptr;
}

void battleLoadModule(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    context->pc = GPR_U32(context, 31);
    const uint32_t resultAddress = GPR_U32(context, 7);
    auto* resultPointer = resultAddress ? guestSpan(ram, resultAddress, 4) : nullptr;
    const uint32_t argumentSize = GPR_U32(context, 5);
    const auto* arguments = argumentSize ? guestSpan(ram, GPR_U32(context, 6), argumentSize) : nullptr;
    ps2x::iop::ModuleLoadResult result;
    std::string path;
    for (uint32_t i = 0; i < 1024; ++i) {
        const auto* value = guestSpan(ram, GPR_U32(context, 4) + i, 1);
        if (!value) { path.clear(); break; }
        if (!*value) break;
        path.push_back(static_cast<char>(*value));
    }
    // The two SDK wrappers select LOADFILE command zero; other protocols need their own adapters.
    if (host && GPR_U32(context, 8) == 0 && !path.empty() && path.size() < 1024 &&
        argumentSize <= 65536 && (!argumentSize || arguments) && (!resultAddress || resultPointer))
        result = host->loadIopModule(path, arguments, argumentSize);
    if (resultPointer) std::memcpy(resultPointer, &result.startResult, 4);
    SET_GPR_S32(context, 2, result.handled ? result.moduleId : -1);
    std::cerr << "[native:battle-module] " << path << " id=" << result.moduleId
              << " start=" << result.startResult << '\n';
}

void battleLayerSearchFile(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    context->pc = GPR_U32(context, 31);
    const uint32_t destination = GPR_U32(context, 4);
    if (GPR_U32(context, 6) || !guestSpan(ram, destination, 36)) {
        SET_GPR_S32(context, 2, 0);
        return;
    }
    ps2_stubs::sceCdSearchFile(ram, context, host);
    if (GPR_U32(context, 2)) {
        const uint32_t flags = 0;
        std::memcpy(guestSpan(ram, destination + 32, 4), &flags, 4);
    }
}

void battleSetDiscCallback(uint8_t*, R5900Context* context, PS2Runtime*) {
    const auto previous = battleDiscCallback;
    battleDiscCallback = GPR_U32(context, 4);
    SET_GPR_U32(context, 2, previous);
    context->pc = GPR_U32(context, 31);
}

void battleReadDisc(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    context->pc = GPR_U32(context, 31);
    ps2_stubs::sceCdRead(ram, context, host);
    if (!GPR_U32(context, 2) || !battleDiscCallback) return;
    GuestInvocation invocation{};
    invocation.kind = GuestInvocationKind::HleCall;
    invocation.context = *context;
    invocation.context.pc = battleDiscCallback;
    SET_GPR_U32(&invocation.context, 4, 1u);
    SET_GPR_U32(&invocation.context, 29, host->eeScheduler().invocationStackTop());
    SET_GPR_U32(&invocation.context, 31, 0u);
    host->eeScheduler().invokeCurrent(std::move(invocation));
}

void bindBattleSdk(uint32_t address, PS2Runtime::RecompiledFunction function) {
    if ((address & 3u) || address < bank_BATTLES_g_ps2RecompiledFunctionTableBase ||
        address >= bank_BATTLES_g_ps2RecompiledFunctionTableEnd)
        throw std::runtime_error("BATTLES SDK address is outside its native code table");
    bank_BATTLES_g_ps2RecompiledFunctionTable[(address-bank_BATTLES_g_ps2RecompiledFunctionTableBase)/4] = function;
}
}

void installBattleSdkBindings() {
    battleDiscCallback = 0;
    unsigned count = 0;
#define BL3_BATTLE_SDK(Address, Service) bindBattleSdk(Address, battleSdkService<Service>); ++count;
#define BL3_BATTLE_CUSTOM(Address, Service) bindBattleSdk(Address, Service); ++count;
#include "battle_sdk_bindings.inc"
#undef BL3_BATTLE_CUSTOM
#undef BL3_BATTLE_SDK
    std::cerr << "[native:battle-sdk] installed=" << count << std::endl;
}
