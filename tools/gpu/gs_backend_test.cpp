#include "runtime/gs/gs_cpu_backend.h"
#include "runtime/gs/gs_d3d11_backend.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <vector>

int main()
{
    constexpr size_t size = 4u * 1024u * 1024u;
    std::vector<uint8_t> cpuMemory(size, 0x78u);
    std::vector<uint8_t> gpuMemory = cpuMemory;
    GSCpuBackend cpu;
    auto gpu = CreateD3D11Backend();
    cpu.Initialize(cpuMemory.data(), static_cast<uint32_t>(size));
    gpu->Initialize(gpuMemory.data(), static_cast<uint32_t>(size));

    GSPrimitiveBatch draw{};
    draw.vertexCount = 2;
    draw.state.prim.type = GS_PRIM_SPRITE;
    draw.state.context.frame.fbp = 512;
    draw.state.context.frame.fbw = 10;
    draw.state.context.frame.psm = GS_PSM_CT32;
    draw.state.context.frame.fbmsk = 0x00ff0000u;
    draw.state.context.zbuf.zbp = 200;
    draw.state.context.zbuf.psm = GS_PSM_Z32;
    draw.state.context.zbuf.zmask = false;
    draw.state.context.test = 1ull << 17;
    draw.state.context.scissor = {0, 639, 0, 447};
    draw.vertices[0].x = 17;
    draw.vertices[0].y = 12;
    draw.vertices[1].x = 622;
    draw.vertices[1].y = 437;
    draw.vertices[1].r = 0x12;
    draw.vertices[1].g = 0x34;
    draw.vertices[1].b = 0x56;
    draw.vertices[1].a = 0x78;
    draw.vertices[1].z = 0x23456789;
    cpu.Submit(draw);
    gpu->Submit(draw);

    // Force a GPU-to-CPU ownership change before an ordinary CPU draw.
    draw.vertices[0].x = 9;
    draw.vertices[0].y = 5;
    draw.vertices[1].x = 15;
    draw.vertices[1].y = 11;
    draw.state.context.frame.fbmsk = 0u;
    cpu.Submit(draw);
    gpu->Submit(draw);
    std::vector<uint8_t> snapshot;
    gpu->SnapshotVram(snapshot);
    if (cpuMemory != snapshot)
    {
        const auto mismatch = std::mismatch(cpuMemory.begin(), cpuMemory.end(), snapshot.begin());
        std::cerr << "FAIL: VRAM differs at byte " << (mismatch.first - cpuMemory.begin()) << '\n';
        return 1;
    }
    std::cout << "PASS: D3D11 GS sprite and CPU fallback match 4 MiB CPU VRAM\n";
    return 0;
}
