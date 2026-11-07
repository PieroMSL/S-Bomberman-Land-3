#include "runtime/gs/gs_d3d11_backend.h"

#include "runtime/gs/gs_cpu_backend.h"
#include "runtime/gs/ps2_gs_common.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

using Microsoft::WRL::ComPtr;

namespace
{
constexpr UINT kVramSize = 4u * 1024u * 1024u;

constexpr char kSpriteShader[] = R"(
RWByteAddressBuffer vram : register(u0);
cbuffer Sprite : register(b0) { uint x0,y0,x1,y1,base,width,color,mask,zbase,zvalue,writeZ,pad; };
static const uint blocks[32]={0,1,4,5,16,17,20,21,2,3,6,7,18,19,22,23,8,9,12,13,24,25,28,29,10,11,14,15,26,27,30,31};
static const uint zblocks[32]={24,25,28,29,8,9,12,13,26,27,30,31,10,11,14,15,16,17,20,21,0,1,4,5,18,19,22,23,2,3,6,7};
static const uint columns[64]={0,1,4,5,8,9,12,13,2,3,6,7,10,11,14,15,16,17,20,21,24,25,28,29,18,19,22,23,26,27,30,31,32,33,36,37,40,41,44,45,34,35,38,39,42,43,46,47,48,49,52,53,56,57,60,61,50,51,54,55,58,59,62,63};
[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID) {
 uint x=x0+id.x,y=y0+id.y;
 if(x>=x1 || y>=y1)return;
 uint page=(base>>5)+(y>>5)*max(width,1)+(x>>6);
 uint block=(base&31)+blocks[((y>>3)&3)*8+((x>>3)&7)];
 uint at=((page<<13)+((block>>5)<<13)+(block&31)*256+columns[(y&7)*8+(x&7)]*4)&0x3fffff;
 uint old=vram.Load(at);
 vram.Store(at,(old&mask)|(color&~mask));
 if(writeZ!=0) {
  uint zpage=(zbase>>5)+(y>>5)*max(width,1)+(x>>6);
  uint zb=(zbase&31)+zblocks[((y>>3)&3)*8+((x>>3)&7)];
  uint za=((zpage<<13)+((zb>>5)<<13)+(zb&31)*256+columns[(y&7)*8+(x&7)]*4)&0x3fffff;
  vram.Store(za,zvalue);
 }
}
)";

struct SpriteCommand
{
    uint32_t x0, y0, x1, y1, base, width, color, mask;
    uint32_t zbase, zvalue, writeZ, pad;
};

void Check(HRESULT result)
{
    if (FAILED(result))
        throw std::runtime_error("D3D11 GS error: " + std::to_string(static_cast<unsigned>(result)));
}

class GSD3D11Backend final : public GSRasterBackend
{
public:
    void Initialize(uint8_t *vram, uint32_t size) override
    {
        m_vram = vram;
        m_cpu.Initialize(vram, size);
        if (!vram || size < kVramSize)
            return;
        try
        {
            CreateDevice();
            m_available = true;
            std::cerr << "[gs:gpu] D3D11 rasterizer active on NVIDIA hardware\n";
        }
        catch (const std::exception &error)
        {
            std::cerr << "[gs:gpu] hardware initialization failed: " << error.what()
                      << "; using CPU GS\n";
            m_available = false;
        }
    }

    void Reset() override
    {
        EnsureCpu();
        m_cpu.Reset();
        m_cpuDirty = true;
    }

    void Submit(const GSPrimitiveBatch &batch) override
    {
        SpriteCommand sprite{};
        if (m_available && MakeSprite(batch, sprite))
        {
            EnsureGpu();
            m_context->UpdateSubresource(m_constants.Get(), 0, nullptr, &sprite, 0, 0);
            m_context->Dispatch((sprite.x1 - sprite.x0 + 7u) / 8u,
                                (sprite.y1 - sprite.y0 + 7u) / 8u, 1u);
            m_gpuDirty = true;
            ++m_gpuDraws;
            if (m_gpuDraws == 1u)
                std::cerr << "[gs:gpu] first CT32 sprite rasterized on GPU ("
                          << (sprite.x1 - sprite.x0) << 'x'
                          << (sprite.y1 - sprite.y0) << ")\n";
            return;
        }
        EnsureCpu();
        m_cpu.Submit(batch);
        m_cpuDirty = true;
    }

    void LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut) override
    {
        EnsureCpu();
        m_cpu.LoadClut(tex0, texclut);
    }
    void BeginTransfer(const GSTransferCommand &command) override
    {
        EnsureCpu();
        m_cpu.BeginTransfer(command);
        m_cpuDirty = true;
    }
    void UploadImage(const uint8_t *data, uint32_t size) override
    {
        EnsureCpu();
        m_cpu.UploadImage(data, size);
        m_cpuDirty = true;
    }
    void Flush() override
    {
        if (m_available && m_gpuDirty)
            m_context->Flush();
        m_cpu.Flush();
    }
    void TextureFlush() override
    {
        EnsureCpu();
        m_cpu.TextureFlush();
    }
    void Sync(GSSyncReason reason) override
    {
        EnsureCpu();
        m_cpu.Sync(reason);
    }
    PresentationFrame Present(const GSPresentationRequest &request) override
    {
        EnsureCpu();
        return m_cpu.Present(request);
    }
    bool ClearFramebuffer(const GSContext &context, uint32_t rgba) override
    {
        EnsureCpu();
        const bool result = m_cpu.ClearFramebuffer(context, rgba);
        m_cpuDirty = true;
        return result;
    }
    uint32_t ConsumeLocalToHostBytes(uint8_t *dst, uint32_t size) override
    {
        EnsureCpu();
        return m_cpu.ConsumeLocalToHostBytes(dst, size);
    }
    uint32_t ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const override
    {
        const_cast<GSD3D11Backend *>(this)->EnsureCpu();
        return m_cpu.ReadVram(psm, base, bw, x, y);
    }
    void WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value) override
    {
        EnsureCpu();
        m_cpu.WriteVram(psm, base, bw, x, y, value);
        m_cpuDirty = true;
    }
    void SnapshotVram(std::vector<uint8_t> &out) const override
    {
        const_cast<GSD3D11Backend *>(this)->EnsureCpu();
        m_cpu.SnapshotVram(out);
    }
    GSTransferSnapshot GetTransferSnapshot() const override
    {
        const_cast<GSD3D11Backend *>(this)->EnsureCpu();
        return m_cpu.GetTransferSnapshot();
    }

private:
    void CreateDevice()
    {
        ComPtr<IDXGIFactory1> factory;
        Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0;; ++i)
        {
            ComPtr<IDXGIAdapter1> candidate;
            const HRESULT result = factory->EnumAdapters1(i, &candidate);
            if (result == DXGI_ERROR_NOT_FOUND)
                throw std::runtime_error("NVIDIA adapter not found");
            Check(result);
            DXGI_ADAPTER_DESC1 desc{};
            Check(candidate->GetDesc1(&desc));
            if (desc.VendorId == 0x10deu && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            {
                adapter = candidate;
                break;
            }
        }
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        D3D_FEATURE_LEVEL actual{};
        Check(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                                &level, 1, D3D11_SDK_VERSION,
                                &m_device, &actual, &m_context));
        ComPtr<ID3DBlob> bytecode, errors;
        const HRESULT compiled = D3DCompile(kSpriteShader, sizeof(kSpriteShader) - 1u,
                                            "gs_sprite", nullptr, nullptr, "main", "cs_5_0",
                                            D3DCOMPILE_ENABLE_STRICTNESS, 0,
                                            &bytecode, &errors);
        if (FAILED(compiled) && errors)
            std::cerr << static_cast<const char *>(errors->GetBufferPointer()) << '\n';
        Check(compiled);
        Check(m_device->CreateComputeShader(bytecode->GetBufferPointer(),
                                            bytecode->GetBufferSize(), nullptr, &m_shader));

        D3D11_BUFFER_DESC buffer{};
        buffer.ByteWidth = kVramSize;
        buffer.Usage = D3D11_USAGE_DEFAULT;
        buffer.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        buffer.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        Check(m_device->CreateBuffer(&buffer, nullptr, &m_memory));
        D3D11_UNORDERED_ACCESS_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R32_TYPELESS;
        view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        view.Buffer.NumElements = kVramSize / 4u;
        view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        Check(m_device->CreateUnorderedAccessView(m_memory.Get(), &view, &m_uav));

        buffer.BindFlags = 0;
        buffer.MiscFlags = 0;
        buffer.Usage = D3D11_USAGE_STAGING;
        buffer.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Check(m_device->CreateBuffer(&buffer, nullptr, &m_staging));
        buffer = {};
        buffer.ByteWidth = sizeof(SpriteCommand);
        buffer.Usage = D3D11_USAGE_DEFAULT;
        buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        Check(m_device->CreateBuffer(&buffer, nullptr, &m_constants));
        m_context->CSSetShader(m_shader.Get(), nullptr, 0);
        auto *constant = m_constants.Get();
        m_context->CSSetConstantBuffers(0, 1, &constant);
    }

    static bool MakeSprite(const GSPrimitiveBatch &batch, SpriteCommand &out)
    {
        const auto &state = batch.state;
        const auto &ctx = state.context;
        if (batch.vertexCount < 2u || state.prim.type != GS_PRIM_SPRITE ||
            state.prim.tme || state.prim.abe || state.prim.fge ||
            ctx.frame.psm != GS_PSM_CT32 ||
            (!ctx.zbuf.zmask && ctx.zbuf.psm != GS_PSM_Z32) ||
            (ctx.test & 1u) != 0u || ((ctx.test >> 14u) & 1u) != 0u ||
            ((ctx.test >> 17u) & 3u) != 1u)
            return false;
        const int ofx = ctx.xyoffset.ofx >> 4;
        const int ofy = ctx.xyoffset.ofy >> 4;
        const int vx0 = static_cast<int>(batch.vertices[0].x) - ofx;
        const int vy0 = static_cast<int>(batch.vertices[0].y) - ofy;
        const int vx1 = static_cast<int>(batch.vertices[1].x) - ofx;
        const int vy1 = static_cast<int>(batch.vertices[1].y) - ofy;
        const int left = std::min(vx0, vx1);
        const int top = std::min(vy0, vy1);
        const int right = left + std::max(1, std::abs(vx1 - vx0)) - 1;
        const int bottom = top + std::max(1, std::abs(vy1 - vy0)) - 1;
        if (right < ctx.scissor.x0 || left > ctx.scissor.x1 ||
            bottom < ctx.scissor.y0 || top > ctx.scissor.y1)
            return false;
        const int x0 = std::max(left, static_cast<int>(ctx.scissor.x0));
        const int y0 = std::max(top, static_cast<int>(ctx.scissor.y0));
        const int x1 = std::min(right, static_cast<int>(ctx.scissor.x1)) + 1;
        const int y1 = std::min(bottom, static_cast<int>(ctx.scissor.y1)) + 1;
        if (x0 < 0 || y0 < 0 || x1 > 2048 || y1 > 2048 ||
            static_cast<uint64_t>(x1 - x0) * (y1 - y0) < 2048u)
            return false;
        const auto &v = batch.vertices[1];
        out = {static_cast<uint32_t>(x0), static_cast<uint32_t>(y0),
               static_cast<uint32_t>(x1), static_cast<uint32_t>(y1),
               GSInternal::framePageBaseToBlock(ctx.frame.fbp),
               std::max(ctx.frame.fbw, 1u),
               static_cast<uint32_t>(v.r) | (static_cast<uint32_t>(v.g) << 8u) |
                   (static_cast<uint32_t>(v.b) << 16u) |
                   (static_cast<uint32_t>(v.a | ((ctx.fba & 1u) ? 0x80u : 0u)) << 24u),
               ctx.frame.fbmsk,
               GSInternal::framePageBaseToBlock(ctx.zbuf.zbp),
               static_cast<uint32_t>(v.z),
               ctx.zbuf.zmask ? 0u : 1u, 0u};
        return true;
    }

    void EnsureGpu()
    {
        if (m_cpuDirty)
        {
            ID3D11UnorderedAccessView *none = nullptr;
            m_context->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
            m_context->UpdateSubresource(m_memory.Get(), 0, nullptr, m_vram, 0, 0);
            m_cpuDirty = false;
        }
        auto *view = m_uav.Get();
        m_context->CSSetUnorderedAccessViews(0, 1, &view, nullptr);
    }

    void EnsureCpu()
    {
        if (!m_available || !m_gpuDirty)
            return;
        ID3D11UnorderedAccessView *none = nullptr;
        m_context->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
        m_context->CopyResource(m_staging.Get(), m_memory.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        Check(m_context->Map(m_staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
        std::memcpy(m_vram, mapped.pData, kVramSize);
        m_context->Unmap(m_staging.Get(), 0);
        m_gpuDirty = false;
        m_cpu.TextureFlush();
    }

    GSCpuBackend m_cpu;
    uint8_t *m_vram = nullptr;
    bool m_available = false;
    bool m_cpuDirty = true;
    bool m_gpuDirty = false;
    uint64_t m_gpuDraws = 0;
    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<ID3D11ComputeShader> m_shader;
    ComPtr<ID3D11Buffer> m_memory;
    ComPtr<ID3D11Buffer> m_staging;
    ComPtr<ID3D11Buffer> m_constants;
    ComPtr<ID3D11UnorderedAccessView> m_uav;
};
}

std::unique_ptr<GSRasterBackend> CreateD3D11Backend()
{
    return std::make_unique<GSD3D11Backend>();
}
