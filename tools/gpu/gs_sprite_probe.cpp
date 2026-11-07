// Standalone hardware proof; not installed as the game's raster backend.
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#include "../../native/vendor/PS2Recomp/ps2xRuntime/include/runtime/gs/ps2_gs_psmct32.h"
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
using Microsoft::WRL::ComPtr;
static void check(HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("D3D11 failure: " + std::to_string(static_cast<unsigned>(hr))); }
static constexpr char shader[] = R"(
RWByteAddressBuffer vram : register(u0);
cbuffer Sprite : register(b0) { uint x0,y0,x1,y1,base,width,color,mask; };
static const uint blocks[32]={0,1,4,5,16,17,20,21,2,3,6,7,18,19,22,23,8,9,12,13,24,25,28,29,10,11,14,15,26,27,30,31};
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
}
)";
struct Sprite { uint32_t x0,y0,x1,y1,base,width,color,mask; };
int main() try {
 ComPtr<IDXGIFactory1> factory; check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
 ComPtr<IDXGIAdapter1> adapter;
 for(UINT i=0;;++i) {
  ComPtr<IDXGIAdapter1> candidate;
  HRESULT hr=factory->EnumAdapters1(i,&candidate);
  if(hr==DXGI_ERROR_NOT_FOUND)throw std::runtime_error("NVIDIA hardware adapter not found");
  check(hr); DXGI_ADAPTER_DESC1 desc{}; check(candidate->GetDesc1(&desc));
  if(desc.VendorId==0x10de && !(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)) {
   adapter=candidate; std::wcout<<L"Hardware: "<<desc.Description<<L'\n'; break;
  }
 }
 ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
 D3D_FEATURE_LEVEL level{}; const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_0};
 check(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,levels,1,D3D11_SDK_VERSION,&device,&level,&context));
 ComPtr<ID3DBlob> code,errors;
 HRESULT hr=D3DCompile(shader,sizeof(shader)-1,"gs_ct32_sprite",nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&code,&errors);
 if(FAILED(hr) && errors)std::cerr<<static_cast<const char*>(errors->GetBufferPointer()); check(hr);
 ComPtr<ID3D11ComputeShader> compute; check(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&compute));
 std::vector<uint32_t> reference(4*1024*1024/4,0x12345678u);
 D3D11_BUFFER_DESC desc{}; desc.ByteWidth=static_cast<UINT>(reference.size()*4); desc.Usage=D3D11_USAGE_DEFAULT;
 desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS; desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
 D3D11_SUBRESOURCE_DATA initial{}; initial.pSysMem=reference.data();
 ComPtr<ID3D11Buffer> memory; check(device->CreateBuffer(&desc,&initial,&memory));
 D3D11_UNORDERED_ACCESS_VIEW_DESC view{}; view.Format=DXGI_FORMAT_R32_TYPELESS; view.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
 view.Buffer.NumElements=static_cast<UINT>(reference.size()); view.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;
 ComPtr<ID3D11UnorderedAccessView> uav; check(device->CreateUnorderedAccessView(memory.Get(),&view,&uav));
 D3D11_BUFFER_DESC constants{}; constants.ByteWidth=sizeof(Sprite); constants.Usage=D3D11_USAGE_DEFAULT; constants.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
 ComPtr<ID3D11Buffer> cb; check(device->CreateBuffer(&constants,nullptr,&cb));
 context->CSSetShader(compute.Get(),nullptr,0); auto raw=uav.Get(); context->CSSetUnorderedAccessViews(0,1,&raw,nullptr);
 auto constant=cb.Get(); context->CSSetConstantBuffers(0,1,&constant);
 const std::array<Sprite,4> sprites={{{3,1,83,42,0,10,0x80ff0000,0}, {17,12,139,79,33,11,0x4050a0ff,0xff000000},
                                    {0,0,640,448,512,10,0x80112233,0x0000ff00}, {9,5,95,67,16383,2,0xaabbccdd,0}}};
 for(const auto& sprite:sprites) {
  context->UpdateSubresource(cb.Get(),0,nullptr,&sprite,0,0);
  context->Dispatch((sprite.x1-sprite.x0+7)/8,(sprite.y1-sprite.y0+7)/8,1);
  for(uint32_t y=sprite.y0;y<sprite.y1;++y)for(uint32_t x=sprite.x0;x<sprite.x1;++x) {
   auto at=(GSPSMCT32::addrPSMCT32(sprite.base,sprite.width,x,y)&0x3fffffu)/4;
   reference[at]=(reference[at]&sprite.mask)|(sprite.color&~sprite.mask);
  }
 }
 raw=nullptr; context->CSSetUnorderedAccessViews(0,1,&raw,nullptr);
 desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.MiscFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
 ComPtr<ID3D11Buffer> staging; check(device->CreateBuffer(&desc,nullptr,&staging)); context->CopyResource(staging.Get(),memory.Get());
 D3D11_MAPPED_SUBRESOURCE mapped{}; check(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));
 const bool equal=std::memcmp(reference.data(),mapped.pData,reference.size()*4)==0; context->Unmap(staging.Get(),0);
 if(!equal)throw std::runtime_error("GPU output differs from CPU CT32 reference");
 std::cout<<"PASS: 4 CT32 sprite draws; full 4 MiB VRAM matches CPU, including masks, page crossings and wrap.\n";
 return 0;
} catch(const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
