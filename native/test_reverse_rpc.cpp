#include "vendor/PS2Recomp/ps2xIOP/src/emulator/core/iop_memory.h"
#include "vendor/PS2Recomp/ps2xIOP/src/emulator/core/iop_kernel.h"
#include "vendor/PS2Recomp/ps2xIOP/src/emulator/services/iop_rpc.h"
#include "ps2x/iop/iop_host.h"
#include <cstring>
#include <iostream>
#include <stdexcept>

using namespace ps2x::iop;
using namespace ps2x::iop::detail;
static void check(bool value) { if (!value) throw std::runtime_error("reverse RPC regression"); }
struct Host final : IopHost {
    bool available=false, ready=false; unsigned submissions=0;
    bool findEeRpcServer(uint32_t sid,uint32_t& server,uint32_t& buffer) const override {
        server=0x123000; buffer=0x124000; return available && sid==0x1011;
    }
    bool submitEeRpc(uint32_t sid,uint32_t function,const void* send,uint32_t size,uint32_t receive,uint64_t& token) override {
        check(sid==0x1011 && function==2 && size==4 && receive==4);
        uint32_t word=0; std::memcpy(&word,send,4); check(word==0xabcdef01);
        ++submissions; token=submissions; return true;
    }
    bool pollEeRpc(uint64_t,int32_t& status,std::vector<uint8_t>& receive) override {
        if(!ready) return false; status=0; receive={0x78,0x56,0x34,0x12}; return true;
    }
    bool readGuest(uint32_t,void*,size_t) const override { return false; }
    bool writeGuest(uint32_t,const void*,size_t) override { return false; }
    bool zeroGuest(uint32_t,size_t) override { return false; }
    bool normalizeGuestAddress(uint32_t,uint32_t&) const override { return false; }
    uint32_t allocateIopHandle(IopHandleKind) override { return 0; }
    uint32_t allocateGuest(uint32_t,uint32_t) override { return 0; }
    void freeGuest(uint32_t) override {}
    void audioCommand(uint32_t,uint32_t,GuestBuffer,GuestBuffer) override {}
    std::string hostPath(HostPathKind) const override { return {}; }
    std::string translateGuestPath(std::string_view) const override { return {}; }
    uint64_t openHostFile(std::string_view) override { return 0; }
    bool hostFileSize(uint64_t,uint64_t&) const override { return false; }
    bool readHostFile(uint64_t,uint64_t,void*,size_t,size_t&) override { return false; }
    void closeHostFile(uint64_t) override {}
    int32_t memoryCard(const MemoryCardRequest&) override { return -1; }
    bool hasGuestFunction(uint32_t) const override { return false; }
    bool invokeGuestFunction(uint64_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t*) override { return false; }
    void log(LogLevel,std::string_view) override {}
};
struct Executor final : IopGuestExecutor {
    unsigned callbacks=0;
    uint32_t executeGuestFunction(uint32_t address,uint32_t a0,uint32_t,uint32_t,uint32_t,uint32_t gp) override {
        check(address==0x120080 && a0==0x55 && gp==0x1234); ++callbacks; return 0;
    }
};
int main() {
    Host host; IopMemory memory; IopKernel kernel(memory); IopRpcBridge rpc(host,memory,kernel); Executor executor;
    const uint32_t area=memory.allocate(0x400,16); check(area==0x120000);
    const uint32_t client=area, stack=area+0x100, send=area+0x200, receive=area+0x210;
    IopCpuState cpu{}; cpu.gpr[4]=client; cpu.gpr[5]=0x1011;
    check(rpc.dispatchSifCmdImport(15,cpu)); check(memory.read32(client+0x24)==0);
    host.available=true; check(rpc.dispatchSifCmdImport(15,cpu)); check(memory.read32(client+0x24)==0x123000);
    auto prepare=[&](IopCpuState& call,uint32_t mode) {
        call.gpr[4]=client; call.gpr[5]=2; call.gpr[6]=mode; call.gpr[7]=send;
        call.gpr[28]=0x1234; call.gpr[29]=stack;
        memory.write32(send,0xabcdef01); memory.write32(stack+16,4); memory.write32(stack+20,receive);
        memory.write32(stack+24,4); memory.write32(stack+28,0x120080); memory.write32(stack+32,0x55);
    };
    prepare(cpu,1); check(rpc.dispatchSifCmdImport(16,cpu)); check(cpu.gpr[2]==0 && host.submissions==1);
    cpu.gpr[4]=client; check(rpc.dispatchSifCmdImport(18,cpu)); check(cpu.gpr[2]==1);
    rpc.serviceEeCompletions(executor); check(executor.callbacks==0);
    host.ready=true; rpc.serviceEeCompletions(executor);
    check(memory.read32(receive)==0x12345678 && executor.callbacks==1 && memory.read32(client+4)==0);
    check(rpc.dispatchSifCmdImport(18,cpu)); check(cpu.gpr[2]==0);
    // Blocking calls without an IOP scheduler owner must fail, rather than falsely complete.
    prepare(cpu,0); check(rpc.dispatchSifCmdImport(16,cpu)); check(cpu.gpr[2]==0xffffffff);
    // A real IOP waiter sleeps until the EE response is delivered.
    const uint32_t descriptor=area+0x280;
    memory.write32(descriptor+8,area+0x80); memory.write32(descriptor+12,0x200); memory.write32(descriptor+16,64);
    cpu.gpr[4]=descriptor; check(kernel.dispatchThreadImport(4,cpu,0)); const int id=cpu.gpr[2]; check(id>0);
    cpu.gpr[4]=id; check(kernel.dispatchThreadImport(6,cpu,0)); auto* thread=kernel.beginNextReady(0); check(thread && thread->id==id);
    host.ready=false; prepare(thread->cpu,0); check(rpc.dispatchSifCmdImport(16,thread->cpu)); check(thread->state==IopThreadState::Sleep);
    kernel.endTimeslice(*thread,0xffffffff); rpc.serviceEeCompletions(executor); check(thread->state==IopThreadState::Sleep);
    host.ready=true; rpc.serviceEeCompletions(executor); check(thread->state==IopThreadState::Ready && thread->cpu.gpr[2]==0);
    std::cout << "Reverse RPC: bind, async result/callback, busy status, blocking wake passed\n";
}
