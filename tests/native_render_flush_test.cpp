// Image 20's output flush (0xC40, native_render_commands.cpp) against its
// compiled reference on synthetic state, for the branches the captured town
// and field jobs do not reach:
// - a reservation that wraps the ring, so the flush writes a JUMP to the new
//   buffer over the 16 bytes it reserved;
// - a stale cached get pointer, re-read by DMA from main memory;
// - a full ring: both reads find no room, so it reads the decrementer and
//   tries again until another thread frees space;
// - the contiguous case, for comparison.
// Each case runs once through the compiled routine (the C++ declines while an
// LS probe is armed) and once through the C++, from the same local store,
// registers and main memory, and compares local store, the callee-saved
// registers, the link, the stack pointer and the ring's main memory.
#include "spu_context.h"
#include "spu_helpers.h"
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

extern "C" void zz_raw_job_01294400_spu_func_00000C40(spu_context* ctx);
extern "C" int wkc_native_render_flush(spu_context* ctx);
extern "C" uint8_t* vm_base;

// A failed check reports and exits; an assert would stop on the debug CRT's dialog.
#define REQUIRE(c) do {if(!(c)){std::fprintf(stderr,"[render-flush-test] failed: %s (line %d)\n",#c,__LINE__);std::exit(1);}} while(0)

namespace {
constexpr uint32_t kSp=0x30000,kBlock=0x20000,kRing=0x21000,kBuf0=0x22000,kBuf1=0x22400,kLink=0x1980;
constexpr uint32_t kMem=0x20000000,kGetEa=kMem+0x100,kBase=kMem+0x1000,kRingSize=0x800,kMemSize=0x10000;

struct Case {
    const char* name;
    uint32_t used;        // bytes in the current buffer
    uint32_t current;     // the current buffer's address (and the ring's put)
    uint32_t cached_get;  // ring +28
    uint32_t memory_get;  // the consumer's get pointer in main memory
    uint32_t later_get;   // written by another thread after a delay (0: none)
    bool jump;            // expect a JUMP to the new buffer
};

void put32(spu_context* ctx,uint32_t lsa,uint32_t v) {spu_ls_write32(ctx,lsa,v);}
void put_be(uint32_t ea,uint32_t v) {
    uint8_t* p=vm_base+ea;p[0]=uint8_t(v>>24);p[1]=uint8_t(v>>16);p[2]=uint8_t(v>>8);p[3]=uint8_t(v);
}
uint32_t get_be(uint32_t ea) {const uint8_t* p=vm_base+ea;return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];}
u128 quad_of(uint32_t a,uint32_t b,uint32_t c,uint32_t d) {u128 r;r._u32[0]=a;r._u32[1]=b;r._u32[2]=c;r._u32[3]=d;return r;}

void setup(spu_context* ctx,const Case& k) {
    spu_context_init(ctx,0);
    ctx->image_id=20;ctx->status=SPU_STATUS_RUNNING;
    for(uint32_t i=0;i<SPU_LS_SIZE;++i)ctx->ls[i]=uint8_t(i*7+3);
    for(int r=0;r<128;++r)ctx->gpr[r]=quad_of(0x1000u*r+1,0x1000u*r+2,0x1000u*r+3,0x1000u*r+4);
    // The output block B: ring, reservation size, cursor block, buffers.
    put32(ctx,kBlock+0,kRing);put32(ctx,kBlock+4,0x200);
    put32(ctx,kBlock+8,kBuf0);put32(ctx,kBlock+12,kBuf0+0x200);put32(ctx,kBlock+16,kBuf0+k.used);put32(ctx,kBlock+20,0);
    put32(ctx,kBlock+24,kBuf0);put32(ctx,kBlock+28,kBuf1);put32(ctx,kBlock+32,0);
    put32(ctx,kBlock+36,k.current);put32(ctx,kBlock+40,0);
    // The ring (main-memory addresses) with the current buffer still pending.
    put32(ctx,kRing+0,kBase);put32(ctx,kRing+4,0x00100000);put32(ctx,kRing+8,kBase+kRingSize);
    put32(ctx,kRing+12,k.current);put32(ctx,kRing+20,kGetEa);put32(ctx,kRing+28,k.cached_get);
    put32(ctx,kRing+32,1);put32(ctx,kRing+36,0x200);
    for(uint32_t i=0;i<kMemSize;++i)vm_base[kMem+i]=uint8_t(0xC0^i);
    put_be(kGetEa,k.memory_get);
    ctx->gpr[0]=spu_link(kLink);
    ctx->gpr[1]=quad_of(kSp,0,0,0);
    ctx->gpr[3]=quad_of(kBlock,0x11,0x22,0x33);
    ctx->gpr[4]=u128{};
}

// One flush in a nested host frame, as the compiled callers make it.
void run(spu_context* ctx,bool native,const Case& k) {
    std::atomic<bool> go{true};
    std::thread consumer;
    if(k.later_get)consumer=std::thread([&]{Sleep(20);put_be(kGetEa,k.later_get);go=false;});
    g_spu_ls_watch_n=0;g_spu_smc_watch=0;g_spu_ls_probe=native?0:1;   // an armed probe makes the C++ decline
    ctx->host_depth++;
    if(native) {
        const int ran=wkc_native_render_flush(ctx);
        REQUIRE(ran==1);
        ctx->pc=ctx->gpr[0]._u32[0];
    } else zz_raw_job_01294400_spu_func_00000C40(ctx);
    spu_drain_call(ctx,kLink);
    ctx->host_depth--;
    g_spu_ls_probe=0;
    if(consumer.joinable())consumer.join();
    REQUIRE(ctx->status==SPU_STATUS_RUNNING);
}

int check(const Case& k) {
    auto* ctx=static_cast<spu_context*>(std::malloc(sizeof(spu_context)));
    auto* expected=static_cast<spu_context*>(std::malloc(sizeof(spu_context)));
    REQUIRE(ctx&&expected);
    std::vector<uint8_t> memory(kMemSize);
    setup(ctx,k);run(ctx,false,k);
    std::memcpy(expected,ctx,sizeof(spu_context));
    std::memcpy(memory.data(),vm_base+kMem,kMemSize);
    setup(ctx,k);run(ctx,true,k);
    int bad=0;
    for(uint32_t a=0;a<SPU_LS_SIZE;++a)
        if(ctx->ls[a]!=expected->ls_store[a]&&bad++<4)
            std::fprintf(stderr,"[render-flush-test] %s: LS %05X C++ %02X compiled %02X\n",k.name,a,ctx->ls[a],expected->ls_store[a]);
    for(int r=0;r<128;++r) {
        if(r>1&&r<80)continue;
        if(std::memcmp(&ctx->gpr[r],&expected->gpr[r],16)!=0&&bad++<8)
            std::fprintf(stderr,"[render-flush-test] %s: r%d differs\n",k.name,r);
    }
    for(uint32_t i=0;i<kMemSize;++i)
        if(vm_base[kMem+i]!=memory[i]&&bad++<12)
            std::fprintf(stderr,"[render-flush-test] %s: memory %08X C++ %02X compiled %02X\n",k.name,kMem+i,vm_base[kMem+i],memory[i]);
    // The branch the case is for: a JUMP over the reserved bytes, or none.
    const uint32_t padded=(k.used+15)&~15u,jump_at=k.current+padded;
    const bool jumped=(get_be(jump_at)>>29)==1&&get_be(jump_at+4)==0;
    if(jumped!=k.jump) {
        ++bad;std::fprintf(stderr,"[render-flush-test] %s: JUMP %s\n",k.name,jumped?"written, not expected":"missing");
    }
    std::free(ctx);std::free(expected);
    return bad;
}
}

extern "C" int wkc2_test_native_render_flush() {
    REQUIRE(!vm_base);
    vm_base=static_cast<uint8_t*>(VirtualAlloc(nullptr,SIZE_T(0x100000000ull),MEM_RESERVE,PAGE_READWRITE));
    REQUIRE(vm_base);
    REQUIRE(VirtualAlloc(vm_base+kMem,kMemSize,MEM_COMMIT,PAGE_READWRITE));
    // 0x64 used bytes pad to 0x70; with the 16 reserved, 0x80 are committed.
    const Case cases[]={
        {"contiguous",0x64,kBase+0x100,kBase,kBase,0,false},
        {"wrap",0x64,kBase+0x600,kBase+0x400,kBase+0x400,0,true},
        {"stale get",0x64,kBase+0x600,kBase+0x100,kBase+0x400,0,true},
        {"full ring",0x64,kBase+0x600,kBase+0x100,kBase+0x100,kBase+0x400,true},
    };
    int bad=0;
    for(const Case& k:cases) {
        const int n=check(k);
        std::printf("[render-flush-test] %s: %s\n",k.name,n?"MISMATCH":"match");
        bad+=n;
    }
    REQUIRE(VirtualFree(vm_base,0,MEM_RELEASE));vm_base=nullptr;
    if(bad)return 1;
    std::puts("Native output flush matches the compiled routine on the wrap, stale-get and full-ring branches");
    return 0;
}
