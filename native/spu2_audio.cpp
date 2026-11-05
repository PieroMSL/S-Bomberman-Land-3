// Integration of KillzoneRecomp kzspu2 (GPL-3.0+); see vendor/audio/sources.json.
#include "vendor/audio/kzspu2/include/kzspu2.h"
#include "ps2x/iop/iop_host_spu2.h"
#include "raylib.h"
#include <cstring>
#include <stdexcept>
#include <iostream>
#include <cstdlib>

namespace {
AudioStream stream{};
void advance(uint64_t cycle) {
    kzspu2Advance(cycle);
    static uint64_t next = 36864000;
    if (std::getenv("BL3_RPC_AUDIT") && cycle >= next) {
        next = cycle + 36864000;
        const auto s = kzspu2GetStatus(false);
        std::cerr << "[spu2] cycle=" << cycle << " irq=" << s.irqCount
                  << " dma=" << s.dmaCount[0] << ',' << s.dmaCount[1]
                  << " frames=" << s.framesMixed << " output-overrun=" << s.framesDropped << '\n';
    }
}
void samples(void* output, unsigned frames) {
    auto* pcm = static_cast<int16_t*>(output);
    const auto copied = kzspu2ReadSamples(pcm, frames);
    std::memset(pcm + copied * 2u, 0, (frames - copied) * 4u);
}
void dma(int core, uint16_t* ram, uint32_t madr, uint32_t halfwords, bool write, uint64_t cycle) {
    if (write) kzspu2DmaWrite(core, ram, halfwords, madr, cycle);
    else kzspu2DmaRead(core, ram, halfwords, madr, cycle);
}
}
void initializeOriginalSpu2() {
    KzSpu2Config config{};
    config.irq = [](void*) { ps2x::iop::iopSpu2RaiseIrq(); };
    config.dmaComplete = [](void*, int core) { ps2x::iop::iopSpu2DmaComplete(core); };
    if (!kzspu2Init(config)) throw std::runtime_error("SPU2 initialization failed");
    ps2x::iop::IopHostSpu2 hooks{};
    hooks.read16 = kzspu2Read16; hooks.write16 = kzspu2Write16;
    hooks.dmaStart = dma; hooks.dmaMadr = kzspu2DmaMadr;
    hooks.advance = advance; hooks.nextEvent = kzspu2NextEventCycle;
    ps2x::iop::iopSetHostSpu2(hooks);
    if (!IsAudioDeviceReady()) throw std::runtime_error("Audio device needed for SPU2 stream");
    stream = LoadAudioStream(48000, 16, 2);
    SetAudioStreamCallback(stream, samples);
    PlayAudioStream(stream);
}
void shutdownOriginalSpu2() {
    StopAudioStream(stream); UnloadAudioStream(stream);
    const auto s = kzspu2GetStatus(false);
    std::cerr << "[spu2] frames=" << s.framesMixed << " irq=" << s.irqCount
              << " dma=" << s.dmaCount[0] << ',' << s.dmaCount[1]
              << " output-overrun=" << s.framesDropped << '\n';
    ps2x::iop::iopSetHostSpu2({});
    kzspu2Shutdown();
}
