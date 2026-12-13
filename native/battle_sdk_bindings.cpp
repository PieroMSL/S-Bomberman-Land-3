// Reinstalled when BATTLES.ELF is loaded; no main-ELF addresses are changed here.
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "ps2_stubs.h"
#include "Syscalls/System.h"
#include "runtime/ee_scheduler.h"
#include "ps2x/iop/iop_subsystem.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>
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


// _sceSifLoadModuleBuffer(iopAddress, argLength, args, &result): BATTLES copies each IRX out
// of IRX.MRG into IOP heap with sceSifSetDma and asks LOADFILE to start it from there.
void battleLoadModuleBuffer(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    context->pc = GPR_U32(context, 31);
    const uint32_t iopAddress = GPR_U32(context, 4);
    const uint32_t argumentSize = GPR_U32(context, 5);
    const uint32_t resultAddress = GPR_U32(context, 7);
    const auto* arguments = argumentSize ? guestSpan(ram, GPR_U32(context, 6), argumentSize) : nullptr;
    auto* resultPointer = resultAddress ? guestSpan(ram, resultAddress, 4) : nullptr;
    ps2x::iop::ModuleLoadResult result;
    if (host && argumentSize <= 65536 && (!argumentSize || arguments))
        result = host->loadIopModuleFromIopMemory(iopAddress, arguments, argumentSize);
    if (resultPointer) std::memcpy(resultPointer, &result.startResult, 4);
    SET_GPR_S32(context, 2, result.handled ? result.moduleId : -1);
    std::cerr << "[native:battle-module] iop-buffer=0x" << std::hex << iopAddress << std::dec
              << " id=" << result.moduleId << " start=" << result.startResult << '\n';
}


// sceTtyWrite(buffer, length) sends libc output to the development TTY through SIF and
// waits for the IOP to acknowledge it. Nothing in the game reads that channel back.
void battleTtyWrite(uint8_t* ram, R5900Context* context, PS2Runtime*) {
    context->pc = GPR_U32(context, 31);
    const int32_t length = static_cast<int32_t>(GPR_U32(context, 5));
    const auto* text = length > 0 ? guestSpan(ram, GPR_U32(context, 4), static_cast<uint32_t>(length)) : nullptr;
    if (text) std::cerr.write(reinterpret_cast<const char*>(text), length);
    SET_GPR_S32(context, 2, text ? length : 0);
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


// BATTLES.ELF reads files by the sector numbers listed in CDROM.MAP, which was written
// from the developers' master disc. When the image's files sit elsewhere, translate each
// mapped sector to the same offset of that file as the ISO9660 directory places it.
struct MappedDiscFile { uint32_t mapStart = 0, mapEnd = 0, discStart = 0; };

std::vector<uint8_t> readImageSectors(std::ifstream& image, uint32_t lbn, uint32_t count) {
    std::vector<uint8_t> data(static_cast<size_t>(count) * 2048u);
    image.clear();
    image.seekg(static_cast<std::streamoff>(lbn) * 2048);
    image.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!image) data.clear();
    return data;
}

bool findImageFile(std::ifstream& image, const std::string& mapPath, uint32_t& lbn, uint32_t& size) {
    const auto pvd = readImageSectors(image, 16, 1);
    if (pvd.size() < 2048 || pvd[0] != 1) return false;
    uint32_t dirLbn, dirSize;
    std::memcpy(&dirLbn, &pvd[156 + 2], 4);
    std::memcpy(&dirSize, &pvd[156 + 10], 4);
    std::vector<std::string> parts;
    std::string part;
    for (char c : mapPath) {
        if (c == '\\' || c == '/') { if (!part.empty()) parts.push_back(part); part.clear(); }
        else part.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    if (!part.empty()) parts.push_back(part);
    for (size_t level = 0; level < parts.size(); ++level) {
        const bool last = level + 1 == parts.size();
        std::string want = parts[level];
        if (!last) { if (auto semi = want.find(';'); semi != std::string::npos) want.resize(semi); }
        const auto dir = readImageSectors(image, dirLbn, (dirSize + 2047u) / 2048u);
        bool found = false;
        for (size_t i = 0; i < dir.size() && !found;) {
            const uint8_t length = dir[i];
            if (length == 0) { i = (i / 2048u + 1u) * 2048u; continue; }
            if (i + 33u > dir.size() || i + length > dir.size()) break;
            const uint8_t nameLength = dir[i + 32];
            std::string name(reinterpret_cast<const char*>(&dir[i + 33]), nameLength);
            for (char& c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            if (name == want || (last && name.substr(0, name.find(';')) == want.substr(0, want.find(';')))) {
                std::memcpy(&dirLbn, &dir[i + 2], 4);
                std::memcpy(&dirSize, &dir[i + 10], 4);
                found = true;
            }
            i += length;
        }
        if (!found) return false;
    }
    lbn = dirLbn;
    size = dirSize;
    return true;
}

const std::vector<MappedDiscFile>& mappedDiscFiles() {
    static std::once_flag once;
    static std::vector<MappedDiscFile> files;
    std::call_once(once, [] {
        std::ifstream image(PS2Runtime::getIoPaths().cdImage, std::ios::binary);
        uint32_t mapLbn = 0, mapSize = 0;
        if (!image || !findImageFile(image, "\\CDROM.MAP;1", mapLbn, mapSize)) {
            std::cerr << "[native:battle-disc] CDROM.MAP not found in the image\n";
            return;
        }
        const auto raw = readImageSectors(image, mapLbn, (mapSize + 2047u) / 2048u);
        const std::string text(raw.begin(), raw.begin() + std::min<size_t>(raw.size(), mapSize));
        unsigned moved = 0;
        for (size_t at = text.find("{\""); at != std::string::npos; at = text.find("{\"", at + 2)) {
            const size_t close = text.find('"', at + 2);
            if (close == std::string::npos) break;
            std::string path;
            for (size_t i = at + 2; i < close; ++i) {
                if (text[i] == '\\' && i + 1 < close && text[i + 1] == '\\') ++i;
                path.push_back(text[i]);
            }
            unsigned long start = 0, end = 0;
            if (std::sscanf(text.c_str() + close + 1, ",%luUL,%luUL", &start, &end) != 2 || end < start) continue;
            uint32_t lbn = 0, size = 0;
            if (!findImageFile(image, path, lbn, size)) continue;
            files.push_back({static_cast<uint32_t>(start), static_cast<uint32_t>(end), lbn});
            moved += lbn != start;
        }
        std::cerr << "[native:battle-disc] CDROM.MAP entries=" << files.size() << " relocated=" << moved << '\n';
    });
    return files;
}

uint32_t translateMappedSector(uint32_t sector) {
    // Sectors at or above 0x100000 are the runtime's own search results, not CDROM.MAP entries.
    if (sector >= 0x100000u) return sector;
    for (const auto& file : mappedDiscFiles())
        if (sector >= file.mapStart && sector <= file.mapEnd) return file.discStart + (sector - file.mapStart);
    return sector;
}

void battleReadDisc(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    context->pc = GPR_U32(context, 31);
    const auto sector = GPR_U32(context, 4), count = GPR_U32(context, 5), buffer = GPR_U32(context, 6);
    ps2_stubs::sceCdRead(ram, context, host);
    static unsigned traces = 0;
    if (traces++ < 24)
        std::cerr << "[native:battle-disc] read sector=" << sector << " disc=" << translateMappedSector(sector) << " count=" << count << " buf=0x"
                  << std::hex << buffer << std::dec << " accepted=" << GPR_U32(context, 2)
                  << " callback=0x" << std::hex << battleDiscCallback << std::dec << '\n';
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
    // The EE (sceCdRead) and IOP (STREAM, CSL) both read files through CDROM.MAP sectors.
    ps2x::iop::setCdSectorRemap(translateMappedSector);
    unsigned count = 0;
#define BL3_BATTLE_SDK(Address, Service) bindBattleSdk(Address, battleSdkService<Service>); ++count;
#define BL3_BATTLE_CUSTOM(Address, Service) bindBattleSdk(Address, Service); ++count;
#include "battle_sdk_bindings.inc"
#undef BL3_BATTLE_CUSTOM
#undef BL3_BATTLE_SDK
    std::cerr << "[native:battle-sdk] installed=" << count << std::endl;
}
