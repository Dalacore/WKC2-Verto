// Opt-in synchronous geometry/visibility integration, using descriptor/source
// bytes before SPURS staging. The public algorithms receive owned typed data.
#include "native_geometry_runtime.h"
#include "ps3emu/wkc_pin.h"   // WKC local: WKC_PIN
#include "native_event_flag.h"
#include "job_capture.h"
#include "native_geometry_input.h"
#include "native_geometry_job.h"
#include "native_estimate_interpolation.h"
#include "native_geometry_host_math.h"
#include "native_geometry_negative_product.h"
#include "native_visibility.h"
#include "native_occlusion.h"
#include "native_frustum.h"
#include "native_visibility_interval.h"
#include "spu_helpers.h"
#include "spu_coherency.h"
#include "spu_workload.h"
#include "native_geometry_mapping_cache.h"
#include "native_geometry_order.h"
#include "vm_mapping_epoch.h"
#include "ps3emu/wkc_ab.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <deque>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <chrono>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <immintrin.h>
#include <tlhelp32.h>
#include "ps3emu/wkc_frame_trace.h"   // WKC local: WKC_TRACE_RING marks (kind 14)
#endif

// WKC local (2026-11-26): WKC_TRACE_RING=1 -- image-19 allocation-ring diagnostics, written as kind-14
// point marks into the WKC_TRACE timeline (only while it records; off by default, one cached test).
//   a=10  a commit starts waiting for ring space   (b = producer offset in the ring)
//   a=12  the cursor a waiting commit read changed (b = consumer cursor)
//   a=11  that commit got its space                (b = consumer reads it made)
//   a=13  a write to the consumer cursor           (b = writer's code RVA in WKC2Native.exe;
//   a=14                                            b = the value written; the record's tid = writer)
// a=13/14 come from a hardware write watch (debug register 0) on the cursor, armed on the threads
// alive at the first wait; they name the consumer and time its drains.
namespace ringdiag {
#ifdef _WIN32
bool on() {
    static const bool v=[]{const char* e=std::getenv("WKC_TRACE_RING");return e&&*e=='1';}();
    return v;
}
void mark(unsigned a,unsigned b) {
    if(!on())return;
    const std::uint64_t t=wt_begin();
    if(!t)return;
    wt_shared* s=&g_wkc_private_trace;
    InterlockedIncrement(&s->writers);
    if(__atomic_load_n(&s->on,__ATOMIC_ACQUIRE)==1&&t>=s->base&&t<s->end) {
        const LONG i=InterlockedIncrement(&s->n)-1;
        if(unsigned(i)<s->cap){wt_record r={t,t,WT_LAP,GetCurrentThreadId(),a,b};s->records[i]=r;}
        else InterlockedIncrement(&s->dropped);
    }
    InterlockedDecrement(&s->writers);
}
std::atomic<std::uint32_t> watched{0};
std::uint8_t* watched_host=nullptr;
LONG CALLBACK on_watch(EXCEPTION_POINTERS* ep) {
    if(ep->ExceptionRecord->ExceptionCode!=EXCEPTION_SINGLE_STEP)return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c=ep->ContextRecord;
    if(!(c->Dr6&1u))return EXCEPTION_CONTINUE_SEARCH;
    c->Dr6&=~0xFull;
    std::uint32_t v=0;std::memcpy(&v,watched_host,4);
    mark(13,std::uint32_t(c->Rip-reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))));
    mark(14,_byteswap_ulong(v));
    return EXCEPTION_CONTINUE_EXECUTION;
}
void arm(std::uint8_t* base,std::uint32_t ea) {
    std::uint32_t expected=0;
    if(!on()||(ea&3u)||!watched.compare_exchange_strong(expected,ea))return;
    watched_host=base+ea;
    AddVectoredExceptionHandler(1,on_watch);
    const DWORD self=GetCurrentThreadId(),pid=GetCurrentProcessId();
    unsigned armed=0;
    HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
    THREADENTRY32 te{};te.dwSize=sizeof te;
    if(snap!=INVALID_HANDLE_VALUE&&Thread32First(snap,&te))do {
        if(te.th32OwnerProcessID!=pid||te.th32ThreadID==self)continue;
        HANDLE h=OpenThread(THREAD_GET_CONTEXT|THREAD_SET_CONTEXT|THREAD_SUSPEND_RESUME,FALSE,te.th32ThreadID);
        if(!h)continue;
        if(SuspendThread(h)!=DWORD(-1)) {
            CONTEXT ctx{};ctx.ContextFlags=CONTEXT_DEBUG_REGISTERS;
            if(GetThreadContext(h,&ctx)) {
                ctx.Dr0=reinterpret_cast<DWORD64>(watched_host);
                ctx.Dr7=(ctx.Dr7&~0xF0003ull)|1ull|(1ull<<16)|(3ull<<18);   // L0, write, 4 bytes
                if(SetThreadContext(h,&ctx))++armed;
            }
            ResumeThread(h);
        }
        CloseHandle(h);
    } while(Thread32Next(snap,&te));
    if(snap!=INVALID_HANDLE_VALUE)CloseHandle(snap);
    std::fprintf(stderr,"[ring-diag] write watch on consumer cursor %08X armed on %u threads\n",ea,armed);
}
#else
bool on(){return false;} void mark(unsigned,unsigned){} void arm(std::uint8_t*,std::uint32_t){}
#endif
}  // namespace ringdiag

extern "C" {
extern std::uint8_t* vm_base;
extern void (*g_spu_put_hook)(std::uint32_t,std::uint32_t);
extern int (*g_spu_put_copy_hook)(std::uint32_t,const void*,std::uint32_t);   // WKC local (freeze fix)
extern void (*g_spu_put_trace_hook)(std::uint32_t,std::uint32_t,int,std::uint32_t,const std::uint8_t*);
extern void (*g_spu_job_trace_hook)(const spu_context*,std::uint32_t,std::uint32_t,int);   // WKC local: WKC_GEOM_ROWS=2 probe
extern void (*g_spu_atomic_trace_hook)(std::uint32_t,std::uint32_t,int,std::uint32_t,const std::uint8_t*,std::uint32_t);
#if defined(_WIN32)
extern __declspec(thread) std::uint32_t g_spurs_job_mbox,g_spurs_job_mbox_intr,g_spurs_job_cmd;
extern __declspec(thread) int g_spurs_job_mbox_valid,g_spurs_job_user_events,g_spurs_job_running;
#else
extern __thread std::uint32_t g_spurs_job_mbox,g_spurs_job_mbox_intr,g_spurs_job_cmd;
extern __thread int g_spurs_job_mbox_valid,g_spurs_job_user_events,g_spurs_job_running;
#endif
}

// WKC local (2026-11-25): always-on counters of the image-19 pipeline for a live peek tool. Find
// the block by its magic "WKCGEOM1" (or the symbol wkc_geom_live); all fields are little-endian
// u64, written with relaxed atomics, never reset. Cost: a few increments per job; the timers run
// only on slow paths (a job not yet prepared, a re-copy, a ring-consumer wait).
//   queued, committed      jobs entering / leaving the pipeline (committed natively)
//   fallbacks              jobs run compiled at their commit turn
//   recopied, recopy_us    jobs whose copied sources a later commit wrote, copied and prepared again
//                          serially on the chain thread, and the time that took
//   prepare_waits/_us      commits that waited for a worker's prepare, and the time waited
//   ring_waits, ring_wait_reads  allocation ring consumer waits (the chain spinning until the GPU
//                          consumer frees space) and the decrementer reads spent there
//   window                 the window in force; last_commit_us: QueryPerformanceCounter time of
//                          the latest commit in microseconds (progress check)
extern "C" struct WkcGeomLive {
    char magic[8];
    std::atomic<std::uint64_t> queued,committed,fallbacks,recopied,recopy_us,prepare_waits,prepare_wait_us,
        ring_waits,ring_wait_reads,window,last_commit_us;
} wkc_geom_live{{'W','K','C','G','E','O','M','1'}};

// WKC local (freeze fix): the ring wait the chain is in (or was in last), for the WKC_HANG_DUMP file. Written by the
// committing chain thread on a consumer_wait decision only (relaxed stores); read racily by the hang watchdog.
#include "ps3emu/wkc_hang_dump.h"
struct GeomRingWaitSnap {
    std::atomic<std::uint32_t> job,begin,mapped,end,producer,location,consumer_address,cursor,bytes,wrapped;
    std::atomic<std::uint64_t> since_us,waits,commit_job,commit_us;
};
GeomRingWaitSnap g_geom_ring_wait;
extern "C" void wkc_geom_hang_dump(std::FILE* f) {
    auto ld=[](const auto& a){return a.load(std::memory_order_relaxed);};
    const auto& L=wkc_geom_live;const auto& W=g_geom_ring_wait;
    LARGE_INTEGER c,fq;QueryPerformanceCounter(&c);QueryPerformanceFrequency(&fq);
    const std::uint64_t now=std::uint64_t(c.QuadPart/(fq.QuadPart/1000000));
    std::fprintf(f,"--- image19: queued=%llu committed=%llu fallbacks=%llu recopied=%llu prepare_waits=%llu ring_waits=%llu "
        "ring_wait_reads=%llu window=%llu last commit %llu ms ago\n",(unsigned long long)ld(L.queued),(unsigned long long)ld(L.committed),
        (unsigned long long)ld(L.fallbacks),(unsigned long long)ld(L.recopied),(unsigned long long)ld(L.prepare_waits),
        (unsigned long long)ld(L.ring_waits),(unsigned long long)ld(L.ring_wait_reads),(unsigned long long)ld(L.window),
        (unsigned long long)(ld(L.last_commit_us)?(now-ld(L.last_commit_us))/1000:0));
    const std::uint32_t ca=ld(W.consumer_address);
    const std::uint32_t now_cursor=ca&&!(ca&3u)?_byteswap_ulong([&]{std::uint32_t v;std::memcpy(&v,vm_base+ca,4);return v;}()):0u;
    std::fprintf(f,"--- image19 ring wait: commit job=%08llX (started %llu ms ago) | last wait job=%08X since %llu ms, rounds=%llu: "
        "ring begin=%08X end=%08X mapped=%08X location=%u producer=%08X request=%u wrapped=%u consumer@%08X read=%08X now=%08X\n",
        (unsigned long long)ld(W.commit_job),(unsigned long long)(ld(W.commit_us)?(now-ld(W.commit_us))/1000:0),ld(W.job),
        (unsigned long long)(ld(W.since_us)?(now-ld(W.since_us))/1000:0),(unsigned long long)ld(W.waits),ld(W.begin),ld(W.end),
        ld(W.mapped),ld(W.location),ld(W.producer),ld(W.bytes),ld(W.wrapped),ca,ld(W.cursor),now_cursor);
}

namespace {
using namespace wkc::geometry;
std::uint64_t live_now_us() {
#ifdef _WIN32
    LARGE_INTEGER c,f;QueryPerformanceCounter(&c);QueryPerformanceFrequency(&f);
    return std::uint64_t(c.QuadPart/(f.QuadPart/1000000));
#else
    return std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}
void live_add(std::atomic<std::uint64_t>& c,std::uint64_t n=1) {c.fetch_add(n,std::memory_order_relaxed);}
namespace gi=wkc::geometry::input;
namespace gj=wkc::geometry::job;
namespace ga=wkc::geometry::allocation;
using Byte=std::uint8_t;
constexpr unsigned native_tag=20,native_slot=0;
constexpr int declined=SPU_NATIVE_JOB_DECLINED,completed=SPU_NATIVE_JOB_COMPLETED,fatal=SPU_NATIVE_JOB_FATAL;
std::mutex image19_gate;
std::recursive_mutex put_hook_gate;
thread_local unsigned image19_scope_depth=0;
thread_local wkc::geometry::mapping::ScopedCache image19_mapping_cache;
spu_native_job_hook_fn previous_native=nullptr;
spu_job_scope_begin_fn previous_begin=nullptr;
spu_job_scope_end_fn previous_end=nullptr;
void (*previous_put)(std::uint32_t,std::uint32_t)=nullptr;
void (*previous_trace)(std::uint32_t,std::uint32_t,int,std::uint32_t,const Byte*)=nullptr;
void (*previous_atomic)(std::uint32_t,std::uint32_t,int,std::uint32_t,const Byte*,std::uint32_t)=nullptr;
// While a compiled fallback runs on this thread: the guest ranges it writes.
thread_local std::vector<wkc::geometry::order::ByteRange>* fallback_writes=nullptr;
// WKC local (2026-11-26): WKC_GEOM_ROWS=1 admits the recovered image-19 save-frame palette rows
// (native_geometry_input.h detail::root_frame_row); DEFAULT ON (unset = 1, =0 off) since N5. =2 verifies: every job that uses
// one runs natively against a dry backend (no guest write), then compiled for real, and every
// guest write (PUT data, atomic line stores) is compared byte for byte, in order.
unsigned rows_mode() {
    static const unsigned mode=[]{const char* e=std::getenv("WKC_GEOM_ROWS");
        const unsigned m=e&&*e?unsigned(std::strtoul(e,nullptr,10)):1u;return m>2?2u:m;}();
    return mode;
}
// WKC local (2026-11-26): WKC_GEOM_WIDE_POS, same 0/1/2 meaning, for position controls outside
// -12..5 (native_vertex_decode.h VertexDecodeSpec::window_controls).
unsigned wide_mode() {
    static const unsigned mode=[]{const char* e=std::getenv("WKC_GEOM_WIDE_POS");
        const unsigned m=e&&*e?unsigned(std::strtoul(e,nullptr,10)):1u;return m>2?2u:m;}();
    return mode;
}
bool verify_converted(const gi::AdapterMetadata& m) {
    return (m.used_frame_rows&&rows_mode()==2)||(m.used_wide_positions&&wide_mode()==2);
}
struct VerifyWrite {std::uint8_t kind;std::uint32_t ea;std::vector<Byte> bytes;}; // kind 0 PUT, 1 atomic line store, 2 GETLLAR read
thread_local std::vector<VerifyWrite>* verify_writes=nullptr;
bool enabled=false,installed=false,diagnostics=false;
bool event_flag_jobs=true; // WKC_NATIVE_EVENT_FLAG=0 keeps image 21 compiled
void drain_pipeline_this_thread()noexcept;
void note_drain_cause(unsigned cause)noexcept;
struct Census {
    std::atomic<std::uint64_t> seen{0},admitted{0},complete{0},decline{0},fatal{0};
} census;
bool sample(std::uint64_t n) {return n<=8||(n&&(n&(n-1))==0);}
void log_result(const char* stage,unsigned reason,int result,std::uint32_t ea,
                unsigned vertices=0,unsigned indices=0) noexcept {
    if(!diagnostics&&result!=fatal)return;
    const auto count=result==completed?++census.complete:result==fatal?++census.fatal:++census.decline;
    if((diagnostics&&sample(count))||result==fatal)
        std::fprintf(stderr,"[native-geometry-job] %s reason=%u result=%d job=%08X vertices=%u indices=%u "
            "seen=%llu admitted=%llu completed=%llu declined=%llu fatal=%llu\n",stage,reason,result,ea,
            vertices,indices,(unsigned long long)census.seen.load(),(unsigned long long)census.admitted.load(),
            (unsigned long long)census.complete.load(),(unsigned long long)census.decline.load(),
            (unsigned long long)census.fatal.load());
}

// The guest producer owns submitted descriptor/input/output mappings through
// job return, as in the SDK's synchronous MFC path. VirtualQuery admits exact
// requested ranges and demand-commits their reserved 64KiB guest pages using
// the SDK's first-DMA paging policy. It is not a GPU cache or
// arbitrary concurrent-unmapping proof; this route performs full physical
// overwrites and preserves the same installed GCM notifications as SDK PUT.
bool vm_range(std::uint32_t ea,std::size_t bytes,bool writing) noexcept {
    if(!vm_base||!bytes||std::uint64_t(ea)+bytes>0x100000000ull)return false;
#ifdef _WIN32
    wkc::geometry::mapping::WindowsBackend mapping{vm_base};
    return image19_mapping_cache.check(vm_base,ea,bytes,writing,mapping);
#else
    (void)writing;return false; // The live mapping adapter is currently Windows-only.
#endif
}
void log_vm_region(const char* label,std::uint32_t ea,std::uint64_t bytes)noexcept {
    if(!diagnostics)return;
#ifdef _WIN32
    for(unsigned endpoint=0;endpoint<2;++endpoint) {
        const auto coordinate=std::uint64_t(ea)+(endpoint&&bytes?bytes-1:0);
        MEMORY_BASIC_INFORMATION info{};
        const auto queried=coordinate<0x100000000ull&&vm_base?
            VirtualQuery(vm_base+coordinate,&info,sizeof(info)):0;
        std::fprintf(stderr,"[native-geometry-job] %s endpoint=%u ea=%08llX bytes=%llu query=%llu "
            "region=%p size=%llu state=%08lX protect=%08lX type=%08lX allocation=%p\n",label,
            endpoint,(unsigned long long)coordinate,(unsigned long long)bytes,(unsigned long long)queried,
            info.BaseAddress,(unsigned long long)info.RegionSize,info.State,info.Protect,info.Type,info.AllocationBase);
    }
#else
    (void)label;(void)ea;(void)bytes;
#endif
}
bool acquire_bytes(std::uint32_t ea,std::size_t bytes,std::vector<Byte>& output) {
    if(!vm_range(ea,bytes,false))return false;
    // Reuse the caller's capacity; resize has the strong guarantee and every
    // byte is overwritten. The same coherency lock excludes atomic/MFC writers
    // during each owned copy. The submitted-job producer contract excludes
    // unsynchronized edits.
    output.resize(bytes);
    spu_lockline_lock();std::memcpy(output.data(),vm_base+ea,bytes);spu_lockline_unlock();
    return true;
}
struct OwnedSources {
    std::vector<Byte> descriptor;
    std::array<std::vector<Byte>,gi::dma_slot_count> payloads;
    gi::ConstructorPlan plan;
    bool acquire(std::uint32_t ea,std::uint32_t descriptor_size,unsigned& reason) {
        const auto size=descriptor_size?descriptor_size:256u;
        if(size<220||size>1024||!acquire_bytes(ea,size,descriptor)){reason=1;return false;}
        const auto* d=descriptor.data();
        if(gi::detail::be16(d+10)!=gi::dma_slot_count*8||gi::detail::be32(d)||
           gi::detail::be32(d+12)||gi::detail::be32(d+32)||gi::detail::be32(d+36)) {
            reason=2;return false;
        }
        for(unsigned slot=0;slot<gi::dma_slot_count;++slot) {
            const auto* entry=d+48+slot*8;
            const auto bytes=gi::detail::be32(entry)&0x7fffu,source=gi::detail::be32(entry+4);
            if(!bytes||!source)continue;
            if((source&15u)||!acquire_bytes(source,bytes,payloads[slot])){reason=3+slot;return false;}
        }
        gi::ConstructorContract contract;
        contract.root=gi::RootLayout::image19_custom_geometry_v1;contract.image_id=19;
        contract.dma_tag=native_tag;contract.allocator_slot=native_slot;
        // Current SDK initializer and reuse/dirty-clear paths establish these
        // zeros. The selected image19 root preserves save cells 101..103 before
        // skinning; no LS/register payload is read to manufacture this proof.
        contract.initialized_untouched_workspace=true;contract.preserved_zero_cell_mask=7;
        // The constructor resets preserved inputs; this selected root retains
        // the bounded initialized-zero, descriptor and staging palette rows.
        // The adapter derives their owned values, without reading a save frame.
        contract.selected_root_palette_rows=true;
        const auto status=gi::plan_spurs_constructor(descriptor,payloads[16],contract,plan);
        if(status==gi::ConstructorStatus::ready){plan.platform.compatibility.root_frame_rows=rows_mode()!=0;plan.platform.compatibility.wide_position_controls=wide_mode()!=0;}
        reason=100u+unsigned(status);return status==gi::ConstructorStatus::ready;
    }
    void reset() {descriptor.clear();for(auto& payload:payloads)payload.clear();plan={};}
    gi::StagedInputs spans()const {
        gi::StagedInputs staged;staged.descriptor=descriptor;
        for(unsigned slot=0;slot<gi::dma_slot_count;++slot)
            staged.slots[slot]={payloads[slot],plan.slot_begins[slot]};
        return staged;
    }
};

u128 pack(const Float4& value) {u128 result;std::memcpy(&result,value.data(),16);return result;}
Float4 unpack(u128 value) {Float4 result;std::memcpy(result.data(),&value,16);return result;}
// Admission checks host mode once for the whole job. These ordinary arithmetic
// and comparison operations use our typed C++ policy without SDK mode dispatch.
// Extended negative-product arithmetic uses our typed compatibility policy.
struct RuntimeMath:HostGeometryMath {
    static Float4 negative_multiply_add(const Float4& a,const Float4& b,const Float4& c){return negative_product::vector(a,b,c);}
};
struct PositionMath:RuntimeMath {
    static Float4 multiply_add(const Float4& a,const Float4& b,const Float4& c) {
        return OrderedHostPositionStreamMath<HostScalarMath>::multiply_add(a,b,c);
    }
};
struct NormalMath:RuntimeMath {
    static Float4 multiply(const Float4& a,const Float4& b) {
        return OrderedHostCofactorMath<HostScalarMath>::multiply(a,b);
    }
};
struct CofactorMath:NormalMath {
    static Float4 multiply_subtract(const Float4& a,const Float4& b,const Float4& c) {
        return OrderedHostCofactorMath<HostScalarMath>::multiply_subtract(a,b,c);
    }
};
struct ReciprocalSquareRoot {
    Float4 operator()(const Float4& value)const {
        return FusedEstimateInterpolation{}(value,unpack(spu_frsqest(pack(value))));
    }
};
struct Reciprocal {
    Float4 operator()(const Float4& value)const {
        return FusedEstimateInterpolation{}(value,unpack(spu_frest(pack(value))));
    }
};
struct PositionConversion {
    Float4 operator()(const std::array<std::int32_t,3>& value)const {
        u128 raw{};for(unsigned lane=0;lane<3;++lane)raw._s32[lane]=value[lane];
        auto result=unpack(spu_csflt(raw,143));result[3]=1.f;return result;
    }
};
template<unsigned Immediate> struct SignedConversion {
    std::array<std::int32_t,4> operator()(const Float4& value)const {
        const auto raw=spu_cflts(pack(value),Immediate);
        std::array<std::int32_t,4> result;std::memcpy(result.data(),&raw,16);return result;
    }
};
struct HostPolicies {
    using DecodeMath=RuntimeMath;
    using PositionSkinMath=PositionMath;
    using GeometrySkinMath=RuntimeMath;
    using NormalMath=::NormalMath;
    using CofactorMath=::CofactorMath;
    using ProjectionMath=RuntimeMath;
    using PackingMath=RuntimeMath;
    ReciprocalSquareRoot decode_reciprocal,normal_reciprocal;
    Reciprocal projection_estimate;
    PositionConversion position_conversion;
    SignedConversion<170> screen_conversion;
    SignedConversion<171> subpixel_conversion;
    SignedConversion<142> normal_conversion;
    SkinningStreamPolicy skinning_policy{};
    HostPolicies() {
        const u128 zero{};skinning_policy.convert_weights.zero=spu_cuflt_mode(&zero,155)._f32[0];
        // make_input declines bootstrap direction aliases before this policy
        // exists. Initial pending-group directions cannot feed admitted reads.
        skinning_policy.initial_reciprocal_lengths={};
    }
};

struct Range {std::uint32_t begin;std::uint64_t end;};
bool contains(Range range,std::uint32_t ea,std::size_t bytes) {
    return ea>=range.begin&&std::uint64_t(ea)+bytes<=range.end;
}
class GeometryJobBackend {
public:
    GeometryJobBackend(const gj::Config& config,const pipeline::PayloadLayout& payload)
        :config_(config),payload_(payload),base_(vm_base) {}
    ~GeometryJobBackend() {
        if(dry_)return;   // dry tokens are placeholders
        if(slot_token_)spu_native_release_reservation(slot_token_);
        if(global_token_)spu_native_release_reservation(global_token_);
    }
    bool preflight() {
        if(config_.command_destination) {
            const auto bytes=config_.packet_quadwords?unsigned(config_.packet_quadwords)*16u:4u;
            if(!vm_range(config_.command_destination,bytes,true))return false;
            publication_={config_.command_destination,std::uint64_t(config_.command_destination)+bytes};
        }
        if(payload_.empty_geometry)return true;
        if(config_.allocator_control&2u)
            return admit_geometry(config_.allocator_control&~3u,config_.allocator_control&1u);
        const auto slot=std::uint64_t(config_.allocator_control)+128u+(std::uint64_t(config_.allocator_slot)<<7);
        return slot<=0xffffffffu&&vm_range(config_.allocator_control&~127u,128,true)&&
            vm_range(std::uint32_t(slot)&~127u,128,true);
    }
    bool failed()const noexcept{return failed_;}
    unsigned failure_reason()const noexcept{return failure_reason_;}
    // Pipelined commits record every guest range this backend writes.
    void record_writes(std::vector<wkc::geometry::order::ByteRange>* writes)noexcept{writes_=writes;}
    std::optional<std::uint32_t> read_machine_status() {return irq_?1u:0u;}
    void set_interrupts(bool value) {irq_=value;}
    void fence() {architectural_fence();}
    std::optional<ga::AllocationLineReceipt> get_locked_line(std::uint32_t ea,ga::AllocationLineKind kind) {
        require(vm_base==base_&&vm_range(ea&~127u,128,true),10);
        auto& token=kind==ga::AllocationLineKind::slot?slot_token_:global_token_;
        ga::AllocationLine bytes{};std::uint64_t next=0;int status=4;
        if(dry_) {   // the lines as they were before the compiled job ran; no reservation
            const auto line=ea&~127u,index=(line-dry_base_)/128u;
            require(line>=dry_base_&&index<dry_lines_->size()&&((dry_valid_>>index)&1u),11);
            std::copy((*dry_lines_)[index].begin(),(*dry_lines_)[index].end(),bytes.begin());token=1;
        } else {
            if(token){spu_native_release_reservation(token);token=0;}
            status=spu_native_getllar(ea&~127u,bytes.data(),&next);
            require(status==4&&next,11);token=next;
        }
        if(kind==ga::AllocationLineKind::slot)slot_line_=bytes;
        else {
            const auto begin=ga::allocation_word(bytes,12);
            const auto end=begin+payload_.reservation_bytes;
            const auto limit=ga::allocation_word(bytes,8),location=ga::allocation_word(bytes,16);
            if(begin&&std::uint64_t(begin)+payload_.reservation_bytes<=0xffffffffull&&end<=limit) {
                const bool admitted=admit_geometry(begin,location);
                if(!admitted&&enabled) {
                    std::fprintf(stderr,"[native-geometry-job] global-admit-failed control=%08X line=%08X "
                        "old=%08X candidate_end=%08X limit=%08X reservation=%u index_bytes=%u vertex_bytes=%u "
                        "location=%08X line32=",config_.allocator_control,ea&~127u,begin,end,limit,
                        payload_.reservation_bytes,payload_.index_dma_bytes,payload_.vertex_dma_bytes,location);
                    for(unsigned offset=0;offset<32;offset+=4)
                        std::fprintf(stderr,"%s%08X",offset?" ":"",ga::allocation_word(bytes,offset));
                    std::fputc('\n',stderr);
                }
                require(admitted,12);
            }
        }
        return ga::AllocationLineReceipt{bytes,std::uint32_t(status),token};
    }
    // WKC local (WKC_GEOM_ROWS=2): record every guest write instead of making it, and read the
    // allocator lines from a snapshot taken before the compiled job ran (lines[i] = base+128*i).
    void set_dry(std::vector<VerifyWrite>* log,const std::array<std::array<Byte,128>,8>* lines,
                 std::uint32_t base,unsigned valid)noexcept{dry_=log;dry_lines_=lines;dry_base_=base;dry_valid_=valid;}
    std::optional<std::uint32_t> put_conditional(std::uint32_t ea,const ga::AllocationLine& bytes,
                                               std::uint64_t token) {
        require(vm_base==base_&&vm_range(ea&~127u,128,true)&&token==global_token_,13);
        if(dry_) {
            dry_->push_back({1,ea&~127u,std::vector<Byte>(bytes.begin(),bytes.end())});
            global_token_=0;return 0u;
        }
        const auto status=spu_native_putllc(ea&~127u,bytes.data(),token);
        if(status==0)record(ea&~127u,128);
        // PUTLLC consumes its ticket for both success and conflict receipts.
        if(status>=0)global_token_=0;
        require(status==0||status==1,14);return std::uint32_t(status);
    }
    std::optional<std::uint32_t> put_unconditional(std::uint32_t ea,const ga::AllocationLine& bytes,
                                                 std::uint64_t token) {
        require(vm_base==base_&&vm_range(ea&~127u,128,true)&&token==slot_token_,15);
        if(dry_){dry_->push_back({1,ea&~127u,std::vector<Byte>(bytes.begin(),bytes.end())});return 2u;}
        const auto status=spu_native_putlluc(ea&~127u,bytes.data());record(ea&~127u,128);
        require(status==2,16);return 2u;
    }
    std::optional<ga::RingConsumerReceipt> get_consumer(std::uint32_t ea,unsigned tag) {
        auto value=read4(ea,tag);
        const ga::RingState ring{ga::allocation_word(slot_line_,0),ga::allocation_word(slot_line_,4),
            ga::allocation_word(slot_line_,8),ga::allocation_word(slot_line_,12),
            ga::allocation_word(slot_line_,16),ga::allocation_word(slot_line_,20)};
        auto decision=ga::decide_ring_reservation(ring,{payload_.reservation_bytes},{value});
        // Dry run after the compiled job: the consumer may now sit inside the range that job
        // reserved. The reserved address depends on the ring state only; model an idle consumer.
        // Whether the compiled job got ring space is known from its writes (dry_ring_: 1 = it
        // stored the slot line, 2 = it did not): model an idle or a blocking consumer to match.
        if(dry_&&dry_ring_==1&&decision.kind==ga::RingDecisionKind::consumer_wait) {
            value=ring.producer;decision=ga::decide_ring_reservation(ring,{payload_.reservation_bytes},{value});
            require(decision.kind!=ga::RingDecisionKind::consumer_wait,18);
        }
        if(dry_&&dry_ring_==2&&decision.kind==ga::RingDecisionKind::reserved) {
            value=ring.producer+1u;decision=ga::decide_ring_reservation(ring,{payload_.reservation_bytes},{value});
            require(++dry_waits_<64,19);
        }
        if(decision.kind==ga::RingDecisionKind::reserved)
            require(admit_geometry(decision.allocation.effective_address,decision.allocation.location),17);
        if(decision.kind==ga::RingDecisionKind::consumer_wait&&!dry_) {   // WKC local (freeze fix): hang-dump snapshot
            auto& W=g_geom_ring_wait;constexpr auto r=std::memory_order_relaxed;
            if(!ring_snap_waiting_){ring_snap_waiting_=true;W.since_us.store(live_now_us(),r);W.waits.store(0,r);
                W.job.store(std::uint32_t(W.commit_job.load(r)),r);}
            W.begin.store(ring.begin,r);W.mapped.store(ring.mapped_base,r);W.end.store(ring.end,r);W.producer.store(ring.producer,r);
            W.location.store(ring.location,r);W.consumer_address.store(ea,r);W.cursor.store(value,r);
            W.bytes.store(payload_.reservation_bytes,r);W.wrapped.store(decision.wrapped?1u:0u,r);W.waits.fetch_add(1,r);
        } else ring_snap_waiting_=false;
        if(ringdiag::on()) {   // WKC local: WKC_TRACE_RING (timing only)
            ++ring_reads_;
            if(decision.kind==ga::RingDecisionKind::consumer_wait) {
                if(!ring_waiting_){ring_waiting_=true;ring_reads_=1;ring_last_=value;
                    ringdiag::mark(10,ring.producer);ringdiag::mark(12,value);ringdiag::arm(vm_base,ea);}
                else if(value!=ring_last_){ring_last_=value;ringdiag::mark(12,value);}
            } else if(ring_waiting_) {
                ring_waiting_=false;if(value!=ring_last_)ringdiag::mark(12,value);ringdiag::mark(11,ring_reads_);
            }
        }
        return ga::RingConsumerReceipt{value};
    }
    bool wait_decrementer_reads(unsigned count) {
        live_add(wkc_geom_live.ring_waits);live_add(wkc_geom_live.ring_wait_reads,count);   // WKC local
        // WKC local (G3, 2026-11-25): WKC_GEOM_RING_YIELD=<n> gives up the CPU (SwitchToThread)
        // on every ring-consumer wait after the first n of one commit, so a chain spinning for the
        // GPU consumer can't starve the threads it waits on. 0 (default) never yields, as before.
        // Timing only: the decrementer reads and the GETs are unchanged.
        static const unsigned yield_after=[]{const char* e=std::getenv("WKC_GEOM_RING_YIELD");
            return e&&*e?unsigned(std::strtoul(e,nullptr,10)):0u;}();
        if(yield_after&&++ring_rounds_>yield_after) {
#ifdef _WIN32
            SwitchToThread();
#else
            std::this_thread::yield();
#endif
        }
        // The SDK decrementer reads host performance-counter state. Perform the
        // actual count of host timer reads; only the next GET yields a receipt.
#ifdef _WIN32
        LARGE_INTEGER tick{};for(unsigned i=0;i<count;++i)QueryPerformanceCounter(&tick);
#else
        for(unsigned i=0;i<count;++i)std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
        return true;
    }
    void architectural_fence() noexcept {std::atomic_thread_fence(std::memory_order_seq_cst);}
    bool interrupts_enabled()const noexcept{return irq_;}
    void set_interrupts_enabled(bool value)noexcept {irq_=value;}
    void put(std::span<const Byte> source,std::uint32_t ea,unsigned tag,Byte command)noexcept {
        if(failed_)return;
        if(command!=0x20||!contains(geometry_,ea,source.size())){mark_failure(20);return;}
        put_bytes(source,ea,tag,0x49e8);
    }
    std::optional<std::array<Byte,4>> get_location0_fenced(std::uint32_t ea,unsigned tag) {
        require(contains(geometry_,ea,4),21);architectural_fence();
        const bool enabled=irq_;irq_=false;
        auto value=read4(ea,tag);irq_=enabled;
        if(dry_)for(auto w=dry_->rbegin();w!=dry_->rend();++w)   // the dry run's own earlier PUT
            if(w->kind==0&&ea>=w->ea&&std::uint64_t(ea)+4<=std::uint64_t(w->ea)+w->bytes.size()) {
                value=gi::detail::be32(w->bytes.data()+(ea-w->ea));break;
            }
        return std::array<Byte,4>{Byte(value>>24),Byte(value>>16),Byte(value>>8),Byte(value)};
    }
    void put_fenced(std::span<const Byte> source,std::uint32_t ea,unsigned tag)noexcept {
        if(failed_)return;
        if(!contains(publication_,ea,source.size())){mark_failure(22);return;}
        architectural_fence();put_bytes(source,ea,tag,0x3040);
    }
    bool complete_tag(unsigned tag) {
        require(!failed_&&vm_base==base_&&tag<32,23);
        // Every accepted native atomic, GET and PUT above consumed its source
        // synchronously. This is source completion, never GPU completion.
        architectural_fence();return true;
    }
private:
    unsigned ring_rounds_=0;   // WKC local (G3): ring-consumer waits in this commit
    bool ring_snap_waiting_=false;   // WKC local (freeze fix): inside one consumer wait (hang-dump snapshot)
    bool ring_waiting_=false;std::uint32_t ring_reads_=0,ring_last_=0;   // WKC local: WKC_TRACE_RING
    void mark_failure(unsigned reason)noexcept {failed_=true;failure_reason_=reason;}
    void record(std::uint32_t ea,std::size_t bytes) {if(writes_)writes_->push_back({ea,std::uint64_t(ea)+bytes});}
    void require(bool condition,unsigned reason) {
        if(!condition){mark_failure(reason);throw std::runtime_error("native geometry backend admission");}
    }
    bool admit_geometry(std::uint32_t ea,unsigned location) {
        if(location>1)return true; // Let the coordinator reject its typed record.
        const auto bytes=std::uint64_t(payload_.index_dma_bytes)+payload_.vertex_dma_bytes+(location==0?4u:0u);
        const char* failure=(ea&3u)?"unaligned":!bytes?"empty":
            std::uint64_t(ea)+bytes>0x100000000ull?"effective-wrap":
            !vm_range(ea,std::size_t(bytes),true)?"uncommitted-or-protected":nullptr;
        if(failure) {
            if(diagnostics)std::fprintf(stderr,"[native-geometry-job] geometry-admit-failed reason=%s ea=%08X "
                "bytes=%llu location=%u\n",failure,ea,(unsigned long long)bytes,location);
            log_vm_region("geometry-admit-region",ea,bytes);return false;
        }
        geometry_={ea,std::uint64_t(ea)+bytes};return true;
    }
    std::uint32_t read4(std::uint32_t ea,unsigned tag) {
        require(vm_base==base_&&tag<32&&!(ea&3u)&&vm_range(ea,4,false),24);
        std::array<Byte,4> bytes{};
        spu_lockline_lock();std::memcpy(bytes.data(),base_+ea,4);spu_lockline_unlock();
        return gi::detail::be32(bytes.data());
    }
    void put_bytes(std::span<const Byte> source,std::uint32_t ea,unsigned tag,std::uint32_t pc)noexcept {
        const auto size=source.size();
        const auto host=reinterpret_cast<std::uintptr_t>(source.data());
        const auto vm=reinterpret_cast<std::uintptr_t>(base_);
        if(vm_base!=base_||tag>=32||(ea&3u)||source.empty()||
           (size!=4&&(size<16||size>16384||(size&15u)))||!vm_range(ea,size,true)||
           (std::uint64_t(host)<std::uint64_t(vm)+0x100000000ull&&std::uint64_t(host)+size>vm)) {
            mark_failure(25);return;
        }
        if(dry_){dry_->push_back({0,ea,std::vector<Byte>(source.begin(),source.end())});return;}
        spu_lockline_lock();
        // WKC local (freeze fix): park-safe copy for the command packet (pc 0x3040, put_fenced: it replaces its hole's park
        // word last). The vertex / index payloads (0x49e8) go to the geometry ring, which the RSX reads as data, never as
        // commands: no park word can be there, so they keep the plain copy (no scan on the chain's hot path).
        if(!(pc==0x3040&&g_spu_put_copy_hook&&g_spu_put_copy_hook(ea,source.data(),std::uint32_t(size))))std::memcpy(base_+ea,source.data(),size);
        record(ea,size);
        const auto last=std::uint32_t(std::uint64_t(ea)+size-1)&~127u;
        for(auto line=ea&~127u;;line+=128) {
            if(spu_coh_is_reserved(line))spu_coh_notify_write(line);
            if(line==last)break;
        }
        spu_lockline_unlock();
        // Same physical-copy/coherence -> installed GCM PUT hook -> trace order
        // as current synchronous MFC. Hook wrappers serialize mixed issuers.
        if(g_spu_put_hook)g_spu_put_hook(ea,std::uint32_t(size));
        if(g_spu_put_trace_hook)g_spu_put_trace_hook(ea,std::uint32_t(size),19,pc,source.data());
    }
    gj::Config config_;
    pipeline::PayloadLayout payload_;
    Byte* base_;
    ga::AllocationLine slot_line_{};
    Range geometry_{0,0},publication_{0,0};
    std::uint64_t slot_token_=0,global_token_=0;
    // The intercepted root enters with IRQ disabled. Native callbacks model
    // that standalone state; no fabricated context or emulated status is used.
    bool irq_=false,failed_=false;
    unsigned failure_reason_=0;
    std::vector<wkc::geometry::order::ByteRange>* writes_=nullptr;
    std::vector<VerifyWrite>* dry_=nullptr;
    const std::array<std::array<Byte,128>,8>* dry_lines_=nullptr;std::uint32_t dry_base_=0;unsigned dry_valid_=0;
public:
    unsigned dry_ring_=0,dry_waits_=0;
};

void put_hook(std::uint32_t ea,std::uint32_t bytes) {
    if(fallback_writes)fallback_writes->push_back({ea,std::uint64_t(ea)+bytes});
    if(verify_writes&&vm_base)verify_writes->push_back({0,ea,std::vector<Byte>(vm_base+ea,vm_base+ea+bytes)});
    std::lock_guard<std::recursive_mutex> lock(put_hook_gate);
    if(previous_put)previous_put(ea,bytes);
}
void trace_hook(std::uint32_t ea,std::uint32_t bytes,int image,std::uint32_t pc,const Byte* source) {
    wkc::job_capture::put(ea,bytes,image,pc,source);
    std::lock_guard<std::recursive_mutex> lock(put_hook_gate);
    if(previous_trace)previous_trace(ea,bytes,image,pc,source);
}
// Every atomic line command but GETLLAR (0xD0) may store its 128-byte line.
void atomic_hook(std::uint32_t cmd,std::uint32_t ea,int image,std::uint32_t pc,const Byte* line,std::uint32_t status) {
    if(fallback_writes&&cmd!=0xD0u)fallback_writes->push_back({ea&~127u,std::uint64_t(ea&~127u)+128u});
    // A PUTLLC that lost its reservation (status bit 0) stored nothing.
    if(verify_writes&&cmd!=0xD0u&&line&&!(cmd==0xB4u&&(status&1u)))
        verify_writes->push_back({1,ea&~127u,std::vector<Byte>(line,line+128)});
    if(verify_writes&&cmd==0xD0u)verify_writes->push_back({2,ea&~127u,{}});   // GETLLAR: which lines it read
    if(previous_atomic)previous_atomic(cmd,ea,image,pc,line,status);
}
void refresh_put_hooks() {
    // Guest cellGcmInit can install its PUT observer after main's initial
    // registration. Refresh at every dispatch boundary, before either native
    // execution or fallback. Preserve its latest callback and never chain self.
    std::lock_guard<std::recursive_mutex> lock(put_hook_gate);
    bool rebound=false;
    if(g_spu_put_hook!=put_hook){previous_put=g_spu_put_hook;g_spu_put_hook=put_hook;rebound=true;}
    if(g_spu_put_trace_hook!=trace_hook){previous_trace=g_spu_put_trace_hook;g_spu_put_trace_hook=trace_hook;rebound=true;}
    if(rebound&&diagnostics)std::fprintf(stderr,"[native-geometry-job] rebound chained PUT observers at dispatch\n");
}
struct ScopeLease {void* previous=nullptr;bool active=false;int image=0;};
thread_local ScopeLease current_scope;
[[noreturn]] void scope_abort()noexcept {
    std::fputs("[native-geometry-job] fatal scope callback failure; refusing C-boundary unwind\n",stderr);
    std::abort();
}
void* scope_begin(int image,std::uint32_t ea,std::uint32_t bytes)noexcept {
    if(image!=19){note_drain_cause(unsigned(image)&31u);drain_pipeline_this_thread();}
    wkc::job_capture::begin(image,ea,bytes);
    try {
        refresh_put_hooks();
        if(image!=19&&image!=23)return previous_begin?previous_begin(image,ea,bytes):nullptr;
        // The SDK dispatches one synchronous job at a time on each worker.
        // Reuse its thread-local scope record without allocation or C unwind.
        if(current_scope.active||image19_scope_depth)scope_abort();
        // Only image19 owns a shared slot0 allocator. Visibility requests own
        // their inputs/output and require no process-wide compute lock.
        if(image==19)image19_gate.lock();current_scope.active=true;current_scope.image=image;++image19_scope_depth;
        // The producer pins submitted mappings until this job returns. Retain
        // positive checks across jobs only within the runtime mapping epoch;
        // protection changes and VM teardown/recreation invalidate this cache.
        image19_mapping_cache.begin_lifetime(vm_base,vm_mapping_epoch_read());
        current_scope.previous=previous_begin?previous_begin(image,ea,bytes):nullptr;
        return &current_scope;
    } catch(...) {scope_abort();}
}
void scope_end(int image,std::uint32_t ea,std::uint32_t bytes,void* token)noexcept {
    wkc::job_capture::end(image);
    try {
        if(image!=19&&image!=23){if(previous_end)previous_end(image,ea,bytes,token);return;}
        if(token!=&current_scope||!current_scope.active||current_scope.image!=image||image19_scope_depth!=1)scope_abort();
        if(previous_end)previous_end(image,ea,bytes,current_scope.previous);
        image19_mapping_cache.suspend();current_scope={};--image19_scope_depth;if(image==19)image19_gate.unlock();
    } catch(...) {scope_abort();}
}
// Image23 selection modes own the entire finite query, including ordered record and
// header publication. They do not construct a guest context or local store.
struct VisibilityMath {
    static Float4 scalar(float a){return {a,a,a,a};}
    static float add(float a,float b){return HostGeometryMath::add(scalar(a),scalar(b))[0];}
    static float subtract(float a,float b){return HostGeometryMath::subtract(scalar(a),scalar(b))[0];}
    static float multiply(float a,float b){return HostGeometryMath::multiply(scalar(a),scalar(b))[0];}
    static float fused_multiply_add(float a,float b,float c){return HostGeometryMath::multiply_add(scalar(a),scalar(b),scalar(c))[0];}
    static float negative_multiply_subtract(float a,float b,float c){return negative_product::scalar(a,b,c);}
    static float interpolated_reciprocal_sqrt(float a){const auto value=pack(scalar(a));return unpack(spu_fi(value,spu_frsqest(value)))[0];}
    static bool greater(float a,float b){return a>b;}
};
struct VisibilityRange {std::uint32_t ea;std::size_t bytes;};
bool overlaps(VisibilityRange a,VisibilityRange b) {
    return a.bytes&&b.bytes&&std::uint64_t(a.ea)<std::uint64_t(b.ea)+b.bytes&&
        std::uint64_t(b.ea)<std::uint64_t(a.ea)+a.bytes;
}
void visibility_log(unsigned mode,int result,std::size_t records=0)noexcept {
    if(!diagnostics)return;
    static std::atomic<std::uint64_t> complete{0},decline{0};
    const auto count=result==completed?++complete:++decline;
    if(sample(count))std::fprintf(stderr,"[native-visibility-job] mode=%u result=%d records=%zu completed=%llu declined=%llu\n",
        mode,result,records,(unsigned long long)complete.load(),(unsigned long long)decline.load());
}
// WKC local (r26): WKC_VIS_FAST (default 1, =0 off) -- a query record's 32-byte bounds and 48-byte matrix are
// copied into stack bytes under one SPU line-lock hold after both vm_range checks (acquire_bytes took the lock
// twice and allocated two vectors per record). Same bytes; =0 keeps the acquire_bytes path.
struct BoxBytes {
    Byte b[48];
    const Byte* data()const{return b;}
};
bool vis_fast_enabled() {
    static const bool on=[]{const char* e=std::getenv("WKC_VIS_FAST");return !(e&&*e=='0');}();
    return on;
}
bool read_box(std::uint32_t bound_ea,std::uint32_t matrix_ea,BoxBytes& bounds,BoxBytes& matrix) {
    if(vis_fast_enabled()) {
        if(!vm_range(bound_ea,32,false)||!vm_range(matrix_ea,48,false))return false;
        spu_lockline_lock();
        std::memcpy(bounds.b,vm_base+bound_ea,32);std::memcpy(matrix.b,vm_base+matrix_ea,48);
        spu_lockline_unlock();
        return true;
    }
    std::vector<Byte> bb,mb;
    if(!acquire_bytes(bound_ea,32,bb)||!acquire_bytes(matrix_ea,48,mb))return false;
    std::memcpy(bounds.b,bb.data(),32);std::memcpy(matrix.b,mb.data(),48);
    return true;
}
int execute_visibility(std::uint32_t ea,std::uint32_t descriptor_size) {
    namespace v=wkc::visibility;namespace oc=v::occlusion;using Kernel=oc::Kernel<VisibilityMath>;
    bool external=false;unsigned mode=0;
    try {
        if(!image19_scope_depth)return declined;
        std::vector<Byte> descriptor,input,query,records;
        const auto size=descriptor_size?descriptor_size:256u;
        if(size!=256||!acquire_bytes(ea,size,descriptor))return declined;
        const auto* d=descriptor.data();mode=gi::detail::be32(d+60);
        if(mode<1||mode>4){visibility_log(mode,declined);return declined;}
        // One staged input, exact registered image23 binary, no cache/high-EA
        // or unclassified descriptor lanes. Other constructors keep fallback.
        if(gi::detail::be32(d)||gi::detail::be16(d+8)*16u!=11856u||gi::detail::be16(d+10)!=8||
           gi::detail::be32(d+12)||gi::detail::be32(d+32)||gi::detail::be32(d+36)||
           gi::detail::be32(d+56)||gi::detail::be32(d+64)||gi::detail::be32(d+72)||
           gi::detail::be32(d+80)||gi::detail::be32(d+88)||gi::detail::be32(d+92))return declined;
        const auto input_bytes=gi::detail::be32(d+48)&0x7fffu,input_ea=gi::detail::be32(d+52);
        const auto query_ea=gi::detail::be32(d+76),output_ea=gi::detail::be32(d+84);
        const unsigned minimum_input[]{0,128,80,16,144};
        if(input_bytes<minimum_input[mode]||!input_ea||(input_ea&15u)||(query_ea&15u)||
           output_ea<0x10000u||(output_ea&15u)||
           !acquire_bytes(input_ea,input_bytes,input)||!acquire_bytes(query_ea,16,query))return declined;
        const auto align=[](std::uint64_t n){return(n+1023u)&~std::uint64_t(1023u);};
        const auto stack=gi::detail::be16(d+28)?std::uint64_t(gi::detail::be16(d+28))*16u:8192u;
        const auto scratch=align(11856)+align(gi::detail::be32(d+20))+align(gi::detail::be32(d+24));
        const auto end=scratch+align(std::uint64_t(gi::detail::be16(d+30))*16u+stack);
        const auto entry_sp=(end-32u)&~std::uint64_t(15u);
        const unsigned frame_bytes[]{0,0x1470,0x33e0,0x1350,0x1430};
        const auto frame=frame_bytes[mode];
        // The SDK initializer/reuse dirty-clear contract establishes zero
        // workspace. The selected roots touch only their count halfword before
        // emitting this header; their other spills/DMAs do not overlap it.
        if(gi::detail::be32(d+20)<((input_bytes+15u)&~15u)||end>0x3fbc0u||
           end<32u+frame||entry_sp-frame<scratch)return declined;
        const auto count=gi::detail::be16(query.data());
        if(std::uint64_t(query_ea)+16u+std::size_t(count)*16u>0x100000000ull)return declined;
        if(count&&!acquire_bytes(query_ea+16u,std::size_t(count)*16u,records))return declined;
        const VisibilityRange query_range{query_ea,16u+std::size_t(count)*16u};
        const VisibilityRange maximum_output{output_ea,16u+std::size_t(count)*16u};
        // Snapshot semantics equal the original streamed reads only for
        // disjoint output or backward/in-place compaction of query records.
        if(std::uint64_t(query_ea)+query_range.bytes>0x100000000ull||
           std::uint64_t(output_ea)+maximum_output.bytes>0xffffffffull||
           (overlaps(maximum_output,query_range)&&output_ea>query_ea)||
           overlaps(maximum_output,{ea,size})||overlaps(maximum_output,{input_ea,input_bytes}))return declined;
        std::vector<v::Write> writes;
        if(mode==3) {
            v::Request request;request.input_mask=gi::detail::be16(input.data());request.query_count=count;
            request.records=records.data();request.record_bytes=records.size();request.output_ea=output_ea;
            request.raw_threshold_units=gi::detail::be32(d+68);
            request.header_origin=v::HeaderOrigin::constructor_zeroed_untouched_workspace;
            v::Plan plan;if(v::plan(request,plan)!=v::Status::complete)return declined;writes=std::move(plan.writes);
        } else if(mode==2) {
            if(g_spu_float_mode!=SPU_FLOAT_HOST)return declined;
            const auto value=[](const Byte* p){return std::bit_cast<float>(gi::detail::be32(p));};
            oc::QueryColumns columns;
            for(unsigned column=0;column<4;++column)for(unsigned lane=0;lane<3;++lane)columns[column][lane]=value(input.data()+column*16+lane*4);
            const auto n=gi::detail::be32(input.data()+64),quad_ea=gi::detail::be32(input.data()+68);
            // Zero submits a malformed zero-length GET in the compiled route;
            // do not silently reinterpret that constructor as a native empty set.
            if(!n||n>128||(quad_ea&15u)||overlaps(maximum_output,{quad_ea,std::size_t(n)*64u}))return declined;
            std::vector<Byte> quad_bytes;if(!acquire_bytes(quad_ea,std::size_t(n)*64u,quad_bytes))return declined;
            std::vector<oc::OccluderCorners> quads(n);
            for(unsigned q=0;q<n;++q)for(unsigned corner=0;corner<4;++corner)for(unsigned lane=0;lane<3;++lane)
                quads[q][corner][lane]=value(quad_bytes.data()+q*64+corner*16+lane*4);
            oc::PreparedScene scene;if(!Kernel::prepare_scene(columns,quads,scene))return declined;
            unsigned accepted=0;
            for(unsigned i=0;i<count;++i) {
                const auto* record=records.data()+i*16;const auto bound_ea=gi::detail::be32(record+8),matrix_ea=gi::detail::be32(record+12);
                if((bound_ea&15u)||(matrix_ea&15u)||overlaps(maximum_output,{bound_ea,32})||overlaps(maximum_output,{matrix_ea,48}))return declined;
                BoxBytes bounds_bytes;BoxBytes matrix_bytes;   // WKC local (r26): WKC_VIS_FAST
                if(!read_box(bound_ea,matrix_ea,bounds_bytes,matrix_bytes))return declined;
                oc::Bounds bounds;oc::AffineRows matrix;
                for(unsigned lane=0;lane<3;++lane){bounds.center[lane]=value(bounds_bytes.data()+lane*4);bounds.half_size[lane]=value(bounds_bytes.data()+16+lane*4);}
                for(unsigned row=0;row<3;++row)for(unsigned lane=0;lane<4;++lane)matrix[row][lane]=value(matrix_bytes.data()+row*16+lane*4);
                if(Kernel::visible(scene,Kernel::prepare_box(columns,matrix,bounds))) {
                    v::Write write;write.ea=output_ea+(++accepted)*16u;std::memcpy(write.bytes.data(),record,16);writes.push_back(write);
                }
            }
            if(count&&output_ea+(accepted+1u)*16u<=std::uint32_t(gi::detail::be32(d+68)<<4))return declined;
            v::Write header;header.ea=output_ea;header.bytes[0]=Byte(accepted>>8);header.bytes[1]=Byte(accepted);writes.push_back(header);
        } else {
            if(g_spu_float_mode!=SPU_FLOAT_HOST)return declined;
            namespace f=v::frustum;namespace in=v::interval;
            using Frustum=f::Kernel<VisibilityMath>;using Interval=in::Kernel<VisibilityMath>;
            const auto value=[](const Byte* p){return std::bit_cast<float>(gi::detail::be32(p));};
            f::Input frustum;in::Input interval;
            for(unsigned vector=0;vector<4;++vector)for(unsigned lane=0;lane<4;++lane) {
                const auto a=value(input.data()+vector*16+lane*4);
                const auto b=value(input.data()+64+vector*16+lane*4);
                frustum.plane_rows[vector][lane]=a;interval.axis_columns[vector][lane]=a;
                frustum.transform_columns[vector][lane]=b;interval.transform_columns[vector][lane]=b;
            }
            if(mode==4){interval.lower=value(input.data()+128);interval.upper=value(input.data()+132);}
            // Each request prepares fixed planes/axis once, then transforms its
            // owned objects. Preserve four-component arithmetic and strict
            // interval comparisons, including their nonfinite behavior.
            f::PreparedScene planes;in::PreparedScene axis;
            if(mode==1)planes=Frustum::prepare_scene(frustum);
            else axis=Interval::prepare_scene(interval);
            unsigned accepted=0;
            for(unsigned i=0;i<count;++i) {
                const auto* record=records.data()+i*16;
                const auto bound_ea=gi::detail::be32(record+8),matrix_ea=gi::detail::be32(record+12);
                if((bound_ea&15u)||(matrix_ea&15u)||overlaps(maximum_output,{bound_ea,32})||
                   overlaps(maximum_output,{matrix_ea,48}))return declined;
                BoxBytes bounds_bytes;BoxBytes matrix_bytes;   // WKC local (r26): WKC_VIS_FAST
                if(!read_box(bound_ea,matrix_ea,bounds_bytes,matrix_bytes))return declined;
                f::Bounds bounds;f::AffineRows matrix;
                for(unsigned lane=0;lane<4;++lane) {
                    bounds.center[lane]=value(bounds_bytes.data()+lane*4);
                    bounds.half_size[lane]=value(bounds_bytes.data()+16+lane*4);
                }
                for(unsigned row=0;row<3;++row)for(unsigned lane=0;lane<4;++lane)
                    matrix[row][lane]=value(matrix_bytes.data()+row*16+lane*4);
                const bool keep=mode==1?Frustum::visible(planes,Frustum::prepare_box(planes,bounds,matrix)):
                    Interval::visible(axis,bounds,matrix);
                if(keep) {
                    v::Write write;write.ea=output_ea+(++accepted)*16u;
                    std::memcpy(write.bytes.data(),record,16);writes.push_back(write);
                }
            }
            if(count&&output_ea+(accepted+1u)*16u<=std::uint32_t(gi::detail::be32(d+68)<<4))return declined;
            v::Write header;header.ea=output_ea;header.bytes[0]=Byte(accepted>>8);header.bytes[1]=Byte(accepted);writes.push_back(header);
        }
        // Resolve all mappings before the first external effect. Admission may
        // decline; publication never falls back after a partial write.
        for(const auto& write:writes)if(!vm_range(write.ea,16,true))return declined;
        for(const auto& write:writes) {
            external=true;spu_lockline_lock();std::memcpy(vm_base+write.ea,write.bytes.data(),16);
            const auto line=write.ea&~127u;if(spu_coh_is_reserved(line))spu_coh_notify_write(line);
            spu_lockline_unlock();
            if(g_spu_put_hook)g_spu_put_hook(write.ea,16);
            const unsigned logical_pc[]{0,0x05a0,0x27f8,0x16b8,0x0290};
            if(g_spu_put_trace_hook)g_spu_put_trace_hook(write.ea,16,23,logical_pc[mode],write.bytes.data());
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);
        // Preserve the manager's per-thread completion state. These modes send
        // no user event or mailbox; the chain resumes synchronous continuation.
        g_spurs_job_mbox=g_spurs_job_mbox_intr=0;g_spurs_job_mbox_valid=0;
        g_spurs_job_user_events=0;g_spurs_job_running=0;
        g_spurs_job_cmd=gi::detail::be32(vm_base+query_ea)>>16;
        visibility_log(mode,completed,writes.size()-1);return completed;
    } catch(...) {visibility_log(mode,external?fatal:declined);return external?fatal:declined;}
}

// Pipelined image19 jobs.
//
// The chain thread copies each job's sources and adapts its input, then a
// worker runs the pure-compute prepare while the chain moves on. Commits
// (allocator lines, ring wait, exports, publication) stay on the chain thread
// in job order: inside the next image19 scope once more than `window` jobs
// wait, or at a drain point. Drain points are every other image's job
// (scope_begin), every non-job chain command and walker exit (SDK patch 0128).
// Each commit records the guest ranges it wrote; a job whose sources were
// written by a commit made after its copy is copied and prepared again.
// A job that cannot complete natively before any external effect runs the
// compiled job at its own commit turn, as the serial path would have.
// WKC_GEOM_PIPELINE=<workers> overrides the worker count (0 = serial);
// WKC_GEOM_PIPELINE_VERIFY=1 re-prepares every 64th job serially and aborts
// on any difference in the logical outputs.
namespace go=wkc::geometry::order;
// WKC_GEOM_WINDOW=<n> sets how many queued jobs the chain keeps ahead of its
// commits (default 32; WK2D's was 8). WKC_AB_GEOM_WINDOW=<n> (private A/B)
// uses n only while the WKC_AB_GATE file is absent.
// WKC local (2026-11-25): in Balandor (~720-800 image-19 jobs a frame, prepare
// median 29 us but p90 ~165 us) a window of 8 left the chain waiting on one
// slow prepare while the 7 workers idled: 4.2 ms a frame of the image-19 laps
// the render worker waits on. 32 (with WKC_GEOM_WORKER_COPY on) cut the laps
// from 17.1 to 13.8 ms a frame. Commits stay in job order and a job whose
// sources a later-copied commit wrote is copied again, so the output is the same.
std::size_t pipeline_window_now() {
    static const std::size_t base=[]{const char* e=std::getenv("WKC_GEOM_WINDOW");
        const unsigned long n=e?std::strtoul(e,nullptr,10):32ul;return std::size_t(n?n:32ul);}();
    static const std::size_t ab=[]{const char* e=std::getenv("WKC_AB_GEOM_WINDOW");
        return std::size_t(e?std::strtoul(e,nullptr,10):0ul);}();
    return ab&&!g_wkc_ab_off?ab:base;
}
std::atomic<bool> pipeline_on{false};
bool pipeline_verify=false;
// WKC_GEOM_STATS=1: every 4096 commits on a chain thread, print where its
// time went (copy, waiting for prepare, commit) and why the front job was not
// ready (still queued, or still being prepared).
bool pipeline_stats=false;
std::int64_t stats_now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
struct ChainStats {
    std::uint64_t jobs=0,drained=0,waited=0,waited_queued=0;
    std::int64_t copy=0,wait=0,drain_wait=0,commit=0,queue=0,prepare=0;
};
thread_local ChainStats chain_stats;
thread_local bool chain_draining=false;
// Drain causes: 0-31 another image's job, 32 a chain command or walker exit,
// 33 a job the pipeline declined.
constexpr unsigned cause_count=34;
struct DrainCause {std::uint64_t drains=0,jobs=0;std::int64_t wait=0;};
thread_local std::array<DrainCause,cause_count> drain_causes;
thread_local unsigned drain_cause=33;
void note_drain_cause(unsigned cause)noexcept {if(pipeline_stats)drain_cause=cause;}
thread_local bool force_compiled=false;
go::WriteLog commit_log;
struct PipelineCensus {std::atomic<std::uint64_t> queued{0},committed{0},recopied{0},fallbacks{0},verified{0};} pipeline_census;
// WKC_AB_GEOM_CHAIN (private A/B): while the WKC_AB_GATE file exists, every
// job is allocated afresh and idle prepare workers sleep at once.
bool chain_ab_old() {
    static const bool ab=std::getenv("WKC_AB_GEOM_CHAIN")!=nullptr;
    return ab&&g_wkc_ab_off;
}
struct Pending {
    OwnedSources sources;
    gi::AdaptedJob adapted,spare_input;
    gj::Config config{};
    HostPolicies policies;
    std::optional<gj::GeometryJob> job{std::in_place};
    // The last job's output buffers. The worker that prepares this job
    // returns them to its own spare, so prepare reuses their capacity.
    std::optional<pipeline::GeometryOutput> spare_output;
    std::vector<go::ByteRange> reads;
    std::uint64_t copied_after=0;
    std::uint32_t ea=0,descriptor_size=0,binary_ea=0,binary_size=0;
    unsigned mxcsr=0,index=0;
    std::atomic<int> state{0}; // 0 queued, 1 prepared, 2 declined, 3 threw
    // WKC local (2026-11-26): why this job runs compiled (WKC_GEOM_STATS census, WKC_TRACE_LAPS
    // marks 6/7): 1..199 acquire reason, 200+input status, 300+prepare status, 400 commit preflight,
    // 401 commit declined, 499 prepare threw; 0 = not declined.
    unsigned decline=0;
    bool copy_on_worker=false; // WKC local: the worker copies and adapts the sources before preparing
    std::int64_t submitted_ns=0;std::atomic<std::int64_t> started_ns{0},ended_ns{0}; // WKC_GEOM_STATS
    // Ready for another job, keeping every buffer's capacity.
    void reuse() {
        sources.reset();job.emplace();policies=HostPolicies{};reads.clear();config={};
        copied_after=0;ea=descriptor_size=binary_ea=binary_size=0;mxcsr=index=0;copy_on_worker=false;decline=0;
        state.store(0,std::memory_order_relaxed);submitted_ns=0;
        started_ns.store(0,std::memory_order_relaxed);ended_ns.store(0,std::memory_order_relaxed);
    }
};
// Finished jobs on this chain thread, ready for reuse.
thread_local std::vector<std::unique_ptr<Pending>> pending_pool;
std::unique_ptr<Pending> new_pending() {
    if(pending_pool.empty()||chain_ab_old())return std::make_unique<Pending>();
    auto p=std::move(pending_pool.back());pending_pool.pop_back();p->reuse();return p;
}
void recycle_pending(std::unique_ptr<Pending>& p)noexcept {
    if(!p||chain_ab_old()||pending_pool.size()>=32)return;
    try {
        if(p->job&&!p->spare_output)p->spare_output.emplace(p->job->release_geometry());
        pending_pool.push_back(std::move(p));
    } catch(...) {}
}
bool adapt_input(Pending& p);
int prepare_state(Pending& job)noexcept {
    try {
        // WKC local (2026-11-24): a job queued with copy_on_worker adapts its copied sources here
        // (the chain thread copied them). A job whose inputs the native path declines runs compiled
        // at its commit turn, as before.
        if(job.copy_on_worker&&!adapt_input(job))return 2;
        if(job.spare_output){pipeline::recycle_output(std::move(*job.spare_output));job.spare_output.reset();}
        const auto prepared=job.job->prepare(job.adapted.geometry,job.config,job.policies);
        if(prepared==gj::PrepareStatus::ready)return 1;
        job.decline=300u+std::min(unsigned(prepared),98u);return 2;
    }
    catch(...) {job.decline=499;return 3;}
}
class PreparePool {
public:
    void start(unsigned count) {
        // WKC_GEOM_AB_BASE=<n> (private A/B): while the WKC_AB_GATE file
        // exists, only the first n workers take jobs.
        if(const char* base=std::getenv("WKC_GEOM_AB_BASE"))ab_base_=unsigned(std::strtoul(base,nullptr,10));
        // WKC_GEOM_SPIN_US=<n>: how long an idle worker polls for the next
        // job before it sleeps (default 100; 0 sleeps at once). Waking a
        // sleeping worker costs more than a whole copy on the chain thread.
        if(const char* spin=std::getenv("WKC_GEOM_SPIN_US"))spin_us_=unsigned(std::strtoul(spin,nullptr,10));
        for(unsigned i=0;i<count;++i)threads_.emplace_back([this,i]{run(i);});
    }
    void submit(Pending* job) {
        std::unique_lock<std::mutex> lock(mutex_);
        if(stopping_||threads_.empty()) {
            lock.unlock();
            job->state.store(prepare_state(*job),std::memory_order_release); // stopped: prepare here
            return;
        }
        queue_.push_back(job);queued_.store(true,std::memory_order_release);
        // A polling worker takes the job without a wakeup. A benched worker
        // may take the one wakeup: wake them all then.
        const bool wake=sleepers_&&(chain_ab_old()||queue_.size()>unsigned(pollers_.load(std::memory_order_acquire)));
        lock.unlock();
        if(ab_base_!=~0u)ready_.notify_all(); else if(wake)ready_.notify_one();
    }
    void wait(Pending* job) {
        if(chain_ab_old()) {
            for(int spin=0;spin<4000;++spin){if(job->state.load(std::memory_order_acquire))return;_mm_pause();}
        } else {
            // The chain has nothing else to do; a sleep would add a wakeup.
            // WKC local (G2, 2026-11-25): WKC_GEOM_CHAIN_SPIN_US=<n> spins n us instead of 2000
            // before blocking (timing only; for A/B under CPU oversubscription).
            static const unsigned spin_us=[]{const char* e=std::getenv("WKC_GEOM_CHAIN_SPIN_US");
                return e&&*e?unsigned(std::strtoul(e,nullptr,10)):2000u;}();
            const auto until=std::chrono::steady_clock::now()+std::chrono::microseconds(spin_us);
            for(unsigned spin=1;;++spin) {
                if(job->state.load(std::memory_order_acquire))return;
                _mm_pause();
                if(!(spin&63u)&&std::chrono::steady_clock::now()>=until)break;
            }
        }
        std::unique_lock<std::mutex> lock(mutex_);
        done_.wait(lock,[job]{return job->state.load(std::memory_order_acquire)!=0;});
    }
    // Stop admission, let workers finish everything queued, then join them.
    void stop() {
        {std::lock_guard<std::mutex> lock(mutex_);if(stopping_)return;stopping_=true;}
        ready_.notify_all();
        for(auto& thread:threads_)if(thread.joinable())thread.join();
    }
private:
    bool benched(unsigned id)const {return id>=ab_base_&&g_wkc_ab_off;}
    // Poll for queued work until it appears or spin_us_ passes.
    void poll() {
        pollers_.fetch_add(1,std::memory_order_acq_rel);
        const auto until=std::chrono::steady_clock::now()+std::chrono::microseconds(spin_us_);
        for(unsigned spin=1;!queued_.load(std::memory_order_acquire);++spin) {
            _mm_pause();
            if(!(spin&63u)&&std::chrono::steady_clock::now()>=until)break;
        }
        pollers_.fetch_sub(1,std::memory_order_acq_rel);
    }
    void run(unsigned id) {
        for(;;) {
            wkc_pin_self(-1);   // WKC local: WKC_PIN keeps the workers off CPUs 0-5
            if(spin_us_&&ab_base_==~0u&&!chain_ab_old())poll();
            Pending* job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                ++sleepers_;
                if(ab_base_!=~0u) {
                    while(!ready_.wait_for(lock,std::chrono::milliseconds(2),
                        [this,id]{return stopping_||(!queue_.empty()&&!benched(id));})) {}
                } else ready_.wait(lock,[this]{return stopping_||!queue_.empty();});
                --sleepers_;
                if(queue_.empty())return;
                job=queue_.front();queue_.pop_front();queued_.store(!queue_.empty(),std::memory_order_release);
            }
            // The chain thread's FP environment, including rounding and FTZ/DAZ.
            const unsigned saved=_mm_getcsr();_mm_setcsr(job->mxcsr);
            if(pipeline_stats)job->started_ns.store(stats_now(),std::memory_order_relaxed);
            const int state=prepare_state(*job);
            if(pipeline_stats)job->ended_ns.store(stats_now(),std::memory_order_relaxed);
            _mm_setcsr(saved);
            {std::lock_guard<std::mutex> lock(mutex_);job->state.store(state,std::memory_order_release);}
            done_.notify_all();
        }
    }
    std::mutex mutex_;std::condition_variable ready_,done_;std::deque<Pending*> queue_;
    std::vector<std::thread> threads_;bool stopping_=false;unsigned ab_base_=~0u,spin_us_=100,sleepers_=0;
    std::atomic<bool> queued_{false};std::atomic<int> pollers_{0};
};
// Never destroyed: chain threads may still use it while static destructors run.
PreparePool& prepare_pool=*new PreparePool;
void source_ranges(Pending& p) {
    p.reads.clear();
    p.reads.push_back({p.ea,std::uint64_t(p.ea)+(p.descriptor_size?p.descriptor_size:256u)});
    const auto* d=p.sources.descriptor.data();
    for(unsigned slot=0;slot<gi::dma_slot_count;++slot) {
        const auto* entry=d+48+slot*8;
        const auto bytes=gi::detail::be32(entry)&0x7fffu,source=gi::detail::be32(entry+4);
        if(bytes&&source)p.reads.push_back({source,std::uint64_t(source)+bytes});
    }
}
// Copy sources and adapt input. False leaves the decision to the serial path.
// WKC local: WKC_GEOM_STATS=<path> (anything longer than one character) appends the stats to that
// file instead of stderr, so they survive quiet (log-discarding) research runs.
std::FILE* geom_stats_out() {
    static std::FILE* f=[]{const char* e=std::getenv("WKC_GEOM_STATS");
        std::FILE* o=(e&&std::strlen(e)>1)?std::fopen(e,"a"):nullptr;return o?o:stderr;}();
    return f;
}
// WKC_GEOM_STATS: acquire reason, or 200+input status. WKC local (2026-11-26): shared atomics --
// these were thread_local, and with WKC_GEOM_WORKER_COPY on the input statuses are counted on the
// prepare workers, so the chain thread that prints them never saw any.
std::array<std::atomic<std::uint64_t>,256> decline_reasons{};
// WKC local (2026-11-26): every compiled fallback by Pending::decline -- jobs and host time.
std::array<std::atomic<std::uint64_t>,512> fallback_jobs{},fallback_ns{};
// The first unrecovered palette row of each declined job, by save-frame distance from the frame
// end in quadwords ([0] = no directions, [1] = directions); [d][159] = outside the frame.
std::array<std::array<std::atomic<std::uint64_t>,160>,2> unrecovered_rows{};
// Declined position controls (slot 17 +16/+20/+24, clamped to -64..63), per axis.
std::array<std::array<std::atomic<std::uint64_t>,128>,3> position_controls{};
// WKC local (2026-11-24): split in two. copy_sources reads guest memory (under the global lockline
// lock) and stays on the chain thread; adapt_input works only on the job's own copied bytes and may
// run on a prepare worker (WKC_GEOM_WORKER_COPY).
bool copy_sources(Pending& p) {
    p.copied_after=commit_log.sequence();
    unsigned reason=0;
    if(!p.sources.acquire(p.ea,p.descriptor_size,reason)) {
        p.decline=std::max(1u,std::min(reason,199u));
        if(pipeline_stats)decline_reasons[std::min(reason,199u)].fetch_add(1,std::memory_order_relaxed);
        return false;
    }
    return true;
}
bool adapt_input(Pending& p) {
    const auto status=gi::make_input(p.sources.spans(),p.sources.plan.platform,
        [](float a,float b){return RuntimeMath::greater(a,b);},p.adapted,chain_ab_old()?nullptr:&p.spare_input);
    if(status!=gi::Status::ready) {
        p.decline=200u+std::min(unsigned(status),55u);
        if(pipeline_stats) {
            decline_reasons[200u+std::min(unsigned(status),55u)].fetch_add(1,std::memory_order_relaxed);
            if(status==gi::Status::unrecovered_palette_row) {
                const auto& u=gi::detail::last_unrecovered_row();const auto& l=p.sources.plan.platform.compatibility;
                const auto frame_bytes=u.directions?2224u:1472u;
                const bool in_frame=l.save_frame_end>=frame_bytes&&u.coordinate>=l.save_frame_end-frame_bytes&&u.coordinate<l.save_frame_end;
                unrecovered_rows[u.directions?1:0][in_frame?unsigned((l.save_frame_end-u.coordinate)/16u):159u].fetch_add(1,std::memory_order_relaxed);
            }
            if(status==gi::Status::position_conversion_layout&&p.sources.payloads[17].size()>=28) {
                // WKC local (2026-11-26): which position controls (slot 17 +16/+20/+24) the decode declines.
                const auto* c=p.sources.payloads[17].data();
                for(unsigned axis=0;axis<3;++axis) {
                    const auto v=std::bit_cast<std::int32_t>(gi::detail::be32(c+16+axis*4));
                    position_controls[axis][unsigned(std::clamp(v,-64,63)+64)].fetch_add(1,std::memory_order_relaxed);
                }
                static std::atomic<unsigned> shown_controls{0};
                if(shown_controls++<24) {
                    const auto* h=p.sources.payloads[16].size()>=16?p.sources.payloads[16].data():nullptr;
                    std::fprintf(geom_stats_out(),"[geom-stats] position controls: job=%08X format=%u count=%u bias=%08X %08X %08X "
                        "control=%08X %08X %08X %08X\n",p.ea,h?h[2]:0u,h?gi::detail::be16(h+8):0u,gi::detail::be32(c),
                        gi::detail::be32(c+4),gi::detail::be32(c+8),gi::detail::be32(c+12),gi::detail::be32(c+16),
                        gi::detail::be32(c+20),gi::detail::be32(c+24));
                }
            }
            static std::atomic<unsigned> shown{0};
            if(status==gi::Status::unrecovered_palette_row&&shown++<48) {
                const auto& u=gi::detail::last_unrecovered_row();const auto& l=p.sources.plan.platform.compatibility;
                std::fprintf(geom_stats_out(),"[geom-stats] unrecovered row: job=%08X joint=%u row=%u palette=%zu count=%u directions=%u "
                    "coord=%05llX io=%05X scratch=%05X frame=%05X..%05X frame_end-coord=%lld slots:",p.ea,u.joint,u.row,
                    u.palette_count,u.count,u.directions,(unsigned long long)u.coordinate,l.io_begin,l.scratch_begin,
                    l.save_frame_begin,l.save_frame_end,(long long)l.save_frame_end-(long long)u.coordinate);
                // WKC local (2026-11-26): the slot list went to stderr, the line head to the stats file.
                for(unsigned slot=0;slot<gi::dma_slot_count;++slot)if(!p.sources.payloads[slot].empty())
                    std::fprintf(geom_stats_out()," %u@%05X+%zX",slot,p.sources.plan.slot_begins[slot],p.sources.payloads[slot].size());
                std::fprintf(geom_stats_out(),"%c",10);
            }
        }
        return false;
    }
    const auto& m=p.adapted.metadata;
    p.config={m.allocator_control,m.allocator_slot,m.request_flags,m.publication_destination,m.packet_quadwords,m.dma_tag};
    // WKC local (2026-11-26, A/B only): WKC_GEOM_RING_SPREAD=<n> spreads native jobs over the first n
    // per-SPU geometry rings by job index, as the compiled jobs are spread by their SPU number;
    // native jobs otherwise all use ring 0. 0/unset = off.
    static const unsigned spread=[]{const char* e=std::getenv("WKC_GEOM_RING_SPREAD");
        const unsigned n=e&&*e?unsigned(std::strtoul(e,nullptr,10)):0u;return n>3?3u:n;}();
    if(spread>1)p.config.allocator_slot=p.index%spread;
    source_ranges(p);return true;
}
bool copy_and_adapt(Pending& p) {return copy_sources(p)&&adapt_input(p);}
[[noreturn]] void pipeline_abort(const char* why,std::uint32_t ea)noexcept {
    std::fprintf(stderr,"[native-geometry-job] pipeline: %s job=%08X\n",why,ea);
    std::fflush(stderr);std::abort();
}
bool same_output(const pipeline::GeometryOutput& a,const pipeline::GeometryOutput& b) {
    auto eq=[](const auto& x,const auto& y){return x.size()==y.size()&&(x.empty()||!std::memcmp(x.data(),y.data(),x.size()*sizeof(x[0])));};
    return eq(a.positions,b.positions)&&eq(a.directions[0],b.directions[0])&&eq(a.directions[1],b.directions[1])&&
        eq(a.prepared_palette,b.prepared_palette)&&eq(a.projected,b.projected)&&eq(a.decoded_indices,b.decoded_indices)&&
        eq(a.filtered_indices,b.filtered_indices)&&eq(a.triangle_decisions,b.triangle_decisions)&&
        eq(a.index_payload,b.index_payload)&&eq(a.packed_vertices,b.packed_vertices)&&
        a.payload.logical_index_bytes==b.payload.logical_index_bytes&&a.payload.index_dma_bytes==b.payload.index_dma_bytes&&
        a.payload.logical_vertex_bytes==b.payload.logical_vertex_bytes&&a.payload.vertex_dma_bytes==b.payload.vertex_dma_bytes&&
        a.payload.reservation_bytes==b.payload.reservation_bytes&&a.payload.empty_geometry==b.payload.empty_geometry;
}
thread_local std::deque<std::unique_ptr<Pending>> pipeline_pending;
// Hold slot0 and the mapping cache while committing outside an image19 scope.
struct CommitScope {
    bool own=false;
    CommitScope() {
        if(!(image19_scope_depth&&current_scope.image==19)) {
            own=true;image19_gate.lock();
            image19_mapping_cache.begin_lifetime(vm_base,vm_mapping_epoch_read());
        }
    }
    ~CommitScope() {if(own){image19_mapping_cache.suspend();image19_gate.unlock();}}
};
// Leave the caller's scope (and slot0) so the SDK can open one for a fallback.
struct ScopeSuspend {
    bool active=false,gate=false;ScopeLease saved;unsigned depth=0;
    ScopeSuspend() {
        if(!image19_scope_depth)return;
        active=true;saved=current_scope;depth=image19_scope_depth;gate=current_scope.image==19;
        current_scope={};image19_scope_depth=0;image19_mapping_cache.suspend();
        if(gate)image19_gate.unlock();
    }
    ~ScopeSuspend() {
        if(!active)return;
        if(gate)image19_gate.lock();
        current_scope=saved;image19_scope_depth=depth;
        image19_mapping_cache.begin_lifetime(vm_base,vm_mapping_epoch_read());
    }
};
// WKC_AB_DEFER (private A/B): while the WKC_AB_GATE file exists, a job the
// pipeline can't adapt drains it first, and a fallback's writes count as unknown.
bool defer_ab_old() {
    static const bool ab=std::getenv("WKC_AB_DEFER")!=nullptr;
    return ab&&g_wkc_ab_off;
}
void compiled_fallback(const Pending& job) {
    ++pipeline_census.fallbacks;live_add(wkc_geom_live.fallbacks);
    const unsigned why=std::min(job.decline,511u);
    wt_mark(6,why);   // WKC local: WKC_TRACE_LAPS, compiled fallback starts (b = Pending::decline)
    const auto f0=pipeline_stats?stats_now():0;
    // The compiled job writes guest memory only through MFC PUTs (plain and
    // list) and atomic line stores, which both hooks see on this thread. Log
    // exactly those ranges, so queued copies it didn't touch stay valid.
    std::vector<go::ByteRange> writes;const bool record=!defer_ab_old();
    {
        ScopeSuspend suspend;force_compiled=true;
        if(record)fallback_writes=&writes;
        spu_workload_dispatch_job(vm_base+job.binary_ea,job.binary_size,job.ea,job.descriptor_size);
        fallback_writes=nullptr;force_compiled=false;
    }
    if(record)commit_log.commit(std::move(writes)); else commit_log.commit_unknown();
    if(pipeline_stats) {
        fallback_jobs[why].fetch_add(1,std::memory_order_relaxed);
        fallback_ns[why].fetch_add(std::uint64_t(stats_now()-f0),std::memory_order_relaxed);
    }
    wt_mark(7,why);   // WKC local: WKC_TRACE_LAPS, compiled fallback returned
}
// WKC local (2026-11-26): WKC_GEOM_ROWS=2. The prepared native job runs against a dry backend that
// records each write (allocation line stores, export and publication PUT bytes) without making it;
// then the compiled job runs for real and its writes are recorded the same way (PUT hook: written
// bytes; atomic hook: stored lines). The two ordered lists must match byte for byte. The compiled
// result always stands. WKC_GEOM_ROWS_LOG=<path> receives the counts and the first mismatches.
struct RowsVerifyCensus {std::atomic<std::uint64_t> verified{0},mismatched{0},inconclusive{0},native{0},native_wide{0},alloc_only{0};} rows_census;
std::array<std::atomic<std::uint64_t>,160> probe_equal{},probe_differ{};   // rows_job_hook below
std::FILE* rows_log() {
    static std::FILE* f=[]{const char* e=std::getenv("WKC_GEOM_ROWS_LOG");
        std::FILE* o=(e&&std::strlen(e)>1)?std::fopen(e,"a"):nullptr;return o?o:stderr;}();
    return f;
}
void rows_report(const char* why)noexcept {
    std::fprintf(rows_log(),"[geom-rows] %s verified=%llu mismatched=%llu inconclusive=%llu alloc-line-only=%llu\n",why,
        (unsigned long long)rows_census.verified.load(),(unsigned long long)rows_census.mismatched.load(),
        (unsigned long long)rows_census.inconclusive.load(),(unsigned long long)rows_census.alloc_only.load());
    std::fprintf(rows_log(),"[geom-rows]   frame cells bound/stored equal by qw:");
    for(unsigned qw=0;qw<160;++qw)if(probe_equal[qw]||probe_differ[qw])
        std::fprintf(rows_log()," %u:%llu/%llu",qw,(unsigned long long)probe_equal[qw].load(),(unsigned long long)probe_differ[qw].load());
    std::fputc('\n',rows_log());
    std::fflush(rows_log());
}
void rows_dump(const char* label,const std::vector<VerifyWrite>& list) {
    std::fprintf(rows_log(),"[geom-rows]   %s writes=%zu:",label,list.size());
    for(const auto& w:list)std::fprintf(rows_log()," %s@%08X+%zu",w.kind?"line":"put",w.ea,w.bytes.size());
    std::fputc('\n',rows_log());
}
// Value-level check of the literal frame rows: when the compiled job returns, its local store still
// holds the save frame (no later call of the root reaches that depth); compare each cell the
// adapter bound for this job with what the compiled job stored there.
struct RowsProbe {unsigned qw;std::uint32_t coordinate;std::array<std::uint32_t,4> words;};
thread_local std::vector<RowsProbe>* rows_probe=nullptr;

void (*previous_job_hook)(const spu_context*,std::uint32_t,std::uint32_t,int)=nullptr;
void rows_job_hook(const spu_context* ctx,std::uint32_t ea,std::uint32_t size,int phase) {
    if(phase==1&&rows_probe&&ctx&&ctx->ls)for(const auto& p:*rows_probe) {
        bool same=p.coordinate+16<=SPU_LS_SIZE;
        for(unsigned lane=0;same&&lane<4;++lane)same=gi::detail::be32(ctx->ls+p.coordinate+lane*4)==p.words[lane];
        if(same)++probe_equal[p.qw];
        else if(++probe_differ[p.qw]<=3) {
            std::fprintf(rows_log(),"[geom-rows] probe differs qw=%u coord=%05X bound=%08X %08X %08X %08X stored=%08X %08X %08X %08X\n",
                p.qw,p.coordinate,p.words[0],p.words[1],p.words[2],p.words[3],gi::detail::be32(ctx->ls+p.coordinate),
                gi::detail::be32(ctx->ls+p.coordinate+4),gi::detail::be32(ctx->ls+p.coordinate+8),gi::detail::be32(ctx->ls+p.coordinate+12));
        }
    }
    if(previous_job_hook)previous_job_hook(ctx,ea,size,phase);
}
void verify_rows_job(Pending& q) {
    std::vector<VerifyWrite> native,compiled;
    std::vector<RowsProbe> probes;
    if(q.adapted.metadata.used_frame_rows) {
        static std::once_flag hook_once;
        std::call_once(hook_once,[]{previous_job_hook=g_spu_job_trace_hook;g_spu_job_trace_hook=rows_job_hook;});
        const auto& a=q.adapted.metadata;const auto& l=q.sources.plan.platform.compatibility;const auto& g=q.adapted.geometry;
        for(unsigned j=unsigned(a.palette_count);j<g.palette_bindings.size();++j)for(unsigned r=0;r<3;++r) {
            const auto& b=g.palette_bindings[j][r];
            if(b.source!=pipeline::PaletteRowSource::literal)continue;
            const std::uint32_t c=a.slots[3].staged_begin+j*48u+r*16u;
            if(c<l.save_frame_begin||c>=l.save_frame_end)continue;
            RowsProbe p{(l.save_frame_end-c)/16u,c,{}};
            for(unsigned lane=0;lane<4;++lane)p.words[lane]=std::bit_cast<std::uint32_t>(b.literal[lane]);
            if(p.qw<160)probes.push_back(p);
        }
    }
    // The compiled job picks its ring slot by the SPU number it is given (SPURS_JOB_SPU_COUNT
    // rotation); the native job uses slot 0. Snapshot the allocator lines, run the compiled job,
    // take its slot from the lines it read, then dry-run the native job on that slot and snapshot.
    const std::uint32_t base=q.config.allocator_control&~127u;
    std::array<std::array<Byte,128>,8> lines{};unsigned valid=0;
    {
        CommitScope scope;
        for(unsigned i=0;i<lines.size();++i)if(std::uint64_t(base)+128u*(i+1)<=0xffffffffull&&vm_range(base+128u*i,128,false))valid|=1u<<i;
        spu_lockline_lock();
        for(unsigned i=0;i<lines.size();++i)if((valid>>i)&1u)std::memcpy(lines[i].data(),vm_base+base+128u*i,128);
        spu_lockline_unlock();
    }
    q.decline=402;   // the census counts verify runs of converted jobs under their own reason
    verify_writes=&compiled;rows_probe=probes.empty()?nullptr:&probes;
    try {compiled_fallback(q);} catch(...) {verify_writes=nullptr;rows_probe=nullptr;throw;}
    verify_writes=nullptr;rows_probe=nullptr;
    gj::Config config=q.config;
    for(const auto& w:compiled)if(w.kind==2&&w.ea>base&&w.ea<base+128u*lines.size()){config.allocator_slot=(w.ea-base)/128u-1u;break;}
    compiled.erase(std::remove_if(compiled.begin(),compiled.end(),[](const VerifyWrite& w){return w.kind==2;}),compiled.end());
    bool native_ok=true;
    {
        CommitScope scope;
        gj::GeometryJob job;HostPolicies policies;
        if(job.prepare(q.adapted.geometry,config,policies)!=gj::PrepareStatus::ready)native_ok=false;
        else {
            GeometryJobBackend backend(config,job.geometry().payload);backend.set_dry(&native,&lines,base,valid);
            const std::uint32_t slot_line=base+128u+(config.allocator_slot<<7);
            backend.dry_ring_=std::any_of(compiled.begin(),compiled.end(),
                [slot_line](const VerifyWrite& w){return w.kind==1&&w.ea==slot_line;})?1u:2u;
            if(!backend.preflight())native_ok=false;
            else try {
                for(;;) {
                    const auto progress=job.advance(backend);
                    if(progress==gj::Progress::complete)break;
                    if(backend.failed()||progress!=gj::Progress::progressed){native_ok=false;break;}
                }
            } catch(...) {native_ok=false;}
        }
    }
    if(!native_ok){++rows_census.inconclusive;return;}
    std::size_t at=0;
    while(at<native.size()&&at<compiled.size()&&native[at].kind==compiled[at].kind&&
          native[at].ea==compiled[at].ea&&native[at].bytes==compiled[at].bytes)++at;
    if(at==native.size()&&at==compiled.size()) {
        const auto n=++rows_census.verified;
        if(n<=4||!(n&16383u))rows_report("progress");
        return;
    }
    // Allocation lines alone differ, every PUT (exports, packet) identical: the compiled job's ring
    // decision depended on the GPU consumer at its own time, which the dry run can only model.
    {
        std::vector<const VerifyWrite*> a,b;
        for(const auto& w:native)if(w.kind==0)a.push_back(&w);
        for(const auto& w:compiled)if(w.kind==0)b.push_back(&w);
        bool same=a.size()==b.size();
        for(std::size_t i=0;same&&i<a.size();++i)same=a[i]->ea==b[i]->ea&&a[i]->bytes==b[i]->bytes;
        if(same) {
            const auto n=++rows_census.alloc_only;
            if(n<=4) {
                std::fprintf(rows_log(),"[geom-rows] allocation-line-only difference #%llu job=%08X (all %zu PUTs identical)\n",
                    (unsigned long long)n,q.ea,a.size());
                rows_dump("native",native);rows_dump("compiled",compiled);
            }
            return;
        }
    }
    const auto m=++rows_census.mismatched;
    if(m<=16) {
        const auto& a=q.adapted.metadata;const auto& l=q.sources.plan.platform.compatibility;
        std::fprintf(rows_log(),"[geom-rows] MISMATCH #%llu job=%08X vertices=%u indices=%u palette=%zu header=",
            (unsigned long long)m,q.ea,q.adapted.geometry.decode.vertices,q.adapted.geometry.index_count,a.palette_count);
        for(const auto b:a.original_header)std::fprintf(rows_log(),"%02X",b);
        std::fprintf(rows_log()," flags=%08X io=%05X scratch=%05X frame=%05X..%05X rows=%d wide=%d controls=%d,%d,%d first-diff-write=%zu\n",
            a.request_flags,l.io_begin,l.scratch_begin,l.save_frame_begin,l.save_frame_end,int(a.used_frame_rows),
            int(a.used_wide_positions),q.adapted.geometry.decode.position_control[0],q.adapted.geometry.decode.position_control[1],
            q.adapted.geometry.decode.position_control[2],at);
        rows_dump("native",native);rows_dump("compiled",compiled);
        if(at<native.size()&&at<compiled.size()) {
            const auto& x=native[at];const auto& y=compiled[at];std::size_t off=0;
            while(off<x.bytes.size()&&off<y.bytes.size()&&x.bytes[off]==y.bytes[off])++off;
            std::fprintf(rows_log(),"[geom-rows]   write %zu %s@%08X first differing byte +%zu (ea %08zX)\n",at,
                y.kind?"line":"put",y.ea,off,std::size_t(y.ea)+off);
            const auto from=off&~std::size_t(15);
            for(const auto* w:{&x,&y}) {
                std::fprintf(rows_log(),"[geom-rows]   %s +%zu:",w==&x?"native  ":"compiled",from);
                for(std::size_t i=from;i<from+48&&i<w->bytes.size();++i)std::fprintf(rows_log(),"%s%02X",i%4?"":" ",w->bytes[i]);
                std::fputc('\n',rows_log());
            }
        }
        // Which out-of-palette rows the adapter bound for this job.
        const auto& g=q.adapted.geometry;std::fprintf(rows_log(),"[geom-rows]   bindings:");
        for(unsigned j=unsigned(a.palette_count);j<g.palette_bindings.size();++j)
            for(unsigned r=0;r<3;++r) {
                const auto& b=g.palette_bindings[j][r];
                if(b.source==pipeline::PaletteRowSource::unavailable)continue;
                std::fprintf(rows_log()," j%u.%u:%u/%u",j,r,unsigned(b.source),b.vertex);
                if(b.source==pipeline::PaletteRowSource::literal)
                    for(const auto f:b.literal)std::fprintf(rows_log(),"%s%08X",&f==b.literal.data()?"=":",",std::bit_cast<std::uint32_t>(f));
            }
        std::fputc('\n',rows_log());
    }
    rows_report("mismatch");
}
void commit_front() {
    auto owned=std::move(pipeline_pending.front());pipeline_pending.pop_front();
    struct Recycle {std::unique_ptr<Pending>& p;~Recycle(){recycle_pending(p);}} recycle{owned};
    if(pipeline_stats) {
        auto& st=chain_stats;const bool ready=owned->state.load(std::memory_order_acquire)!=0;
        const bool queued=!ready&&!owned->started_ns.load(std::memory_order_relaxed);
        const auto w0=stats_now();prepare_pool.wait(owned.get());const auto waited=stats_now()-w0;
        ++st.jobs;st.wait+=waited;if(!ready)++st.waited;if(queued)++st.waited_queued;
        if(chain_draining){++st.drained;st.drain_wait+=waited;auto& c=drain_causes[drain_cause];++c.jobs;c.wait+=waited;}
        const auto s0=owned->started_ns.load(std::memory_order_relaxed),e0=owned->ended_ns.load(std::memory_order_relaxed);
        if(s0&&e0){st.queue+=s0-owned->submitted_ns;st.prepare+=e0-s0;}
        if((st.jobs&4095u)==0) {
            const double n=double(st.jobs),us=1000.0*n;
            std::fprintf(geom_stats_out(),"[geom-stats] jobs=%llu per job us: copy=%.1f wait=%.1f commit=%.1f queue=%.1f prepare=%.1f "
                "| waited=%.0f%% (still queued %.0f%%) drained=%.0f%% drain-wait=%.1f recopied=%llu fallbacks=%llu\n",(unsigned long long)st.jobs,
                st.copy/us,st.wait/us,st.commit/us,st.queue/us,st.prepare/us,100.0*st.waited/n,100.0*st.waited_queued/n,
                100.0*st.drained/n,st.drained?st.drain_wait/(1000.0*st.drained):0.0,
                (unsigned long long)pipeline_census.recopied.load(),(unsigned long long)pipeline_census.fallbacks.load());
            for(unsigned i=0;i<cause_count;++i)if(drain_causes[i].drains)
                std::fprintf(geom_stats_out(),"[geom-stats]   drain cause %u: drains=%llu jobs=%llu wait=%.0f us\n",i,
                    (unsigned long long)drain_causes[i].drains,(unsigned long long)drain_causes[i].jobs,drain_causes[i].wait/1000.0);
            for(unsigned i=0;i<decline_reasons.size();++i)if(const auto n=decline_reasons[i].exchange(0,std::memory_order_relaxed))
                std::fprintf(geom_stats_out(),"[geom-stats]   declined reason %u: %llu\n",i,(unsigned long long)n);
            // WKC local (2026-11-26): cumulative since start -- every compiled fallback by reason, and
            // the first unrecovered palette row of each declined job by frame distance.
            for(unsigned i=0;i<fallback_jobs.size();++i)if(const auto n=fallback_jobs[i].load(std::memory_order_relaxed))
                std::fprintf(geom_stats_out(),"[geom-stats]   fallback reason %u: jobs=%llu ms=%.1f\n",i,(unsigned long long)n,
                    double(fallback_ns[i].load(std::memory_order_relaxed))/1e6);
            if(rows_mode()||wide_mode())std::fprintf(geom_stats_out(),"[geom-stats]   converted: native rows=%llu wide=%llu verified=%llu mismatched=%llu inconclusive=%llu\n",
                (unsigned long long)rows_census.native.load(),(unsigned long long)rows_census.native_wide.load(),(unsigned long long)rows_census.verified.load(),
                (unsigned long long)rows_census.mismatched.load(),(unsigned long long)rows_census.inconclusive.load());
            for(unsigned d=0;d<2;++d)for(unsigned q=0;q<160;++q)if(const auto n=unrecovered_rows[d][q].load(std::memory_order_relaxed))
                std::fprintf(geom_stats_out(),"[geom-stats]   unrecovered first row dirs=%u frame_end-%u qw: %llu\n",d,q,(unsigned long long)n);
            for(unsigned a=0;a<3;++a)for(unsigned v=0;v<128;++v)if(const auto n=position_controls[a][v].load(std::memory_order_relaxed))
                std::fprintf(geom_stats_out(),"[geom-stats]   declined position control axis=%u value=%d: %llu\n",a,int(v)-64,(unsigned long long)n);
            std::fflush(geom_stats_out());
            st=ChainStats{};drain_causes={};
        }
    } else if(owned->state.load(std::memory_order_acquire)) {
    } else {   // WKC local: count and time the commits that wait for a prepare
        const auto w0=live_now_us();prepare_pool.wait(owned.get());
        live_add(wkc_geom_live.prepare_waits);live_add(wkc_geom_live.prepare_wait_us,live_now_us()-w0);
    }
    if(commit_log.written_since(owned->copied_after,owned->reads)) {
        ++pipeline_census.recopied;
        const auto r0=live_now_us();live_add(wkc_geom_live.recopied);
        struct RecopyTime {std::uint64_t r0;~RecopyTime(){live_add(wkc_geom_live.recopy_us,live_now_us()-r0);}} recopy_time{r0};
        auto fresh=new_pending();
        fresh->ea=owned->ea;fresh->descriptor_size=owned->descriptor_size;fresh->index=owned->index;
        fresh->binary_ea=owned->binary_ea;fresh->binary_size=owned->binary_size;
        if(!copy_and_adapt(*fresh)){compiled_fallback(*fresh);return;}
        fresh->state=prepare_state(*fresh);owned=std::move(fresh);
    }
    Pending& q=*owned;
    g_geom_ring_wait.commit_job.store(q.ea,std::memory_order_relaxed);   // WKC local (freeze fix)
    g_geom_ring_wait.commit_us.store(live_now_us(),std::memory_order_relaxed);
    if(q.state.load()!=1){compiled_fallback(q);return;}
    if(verify_converted(q.adapted.metadata)){verify_rows_job(q);return;}
    if(pipeline_verify&&(q.index&63u)==0) {
        HostPolicies policies;gj::GeometryJob serial;++pipeline_census.verified;
        if(serial.prepare(q.adapted.geometry,q.config,policies)!=gj::PrepareStatus::ready||
           !same_output(serial.geometry(),q.job->geometry()))pipeline_abort("verify mismatch",q.ea);
    }
    std::vector<go::ByteRange> writes;bool fallback=false;
    const auto c0=pipeline_stats?stats_now():0;
    struct CommitTime {std::int64_t c0;~CommitTime(){if(pipeline_stats)chain_stats.commit+=stats_now()-c0;}} commit_time{c0};
    {
        CommitScope scope;
        GeometryJobBackend backend(q.config,q.job->geometry().payload);backend.record_writes(&writes);
        if(!backend.preflight()){fallback=true;q.decline=400;}
        else for(;;) {
            const auto progress=q.job->advance(backend);
            if(backend.failed()||progress==gj::Progress::failed)pipeline_abort("backend failure",q.ea);
            if(progress==gj::Progress::complete)break;
            if(progress==gj::Progress::declined) {
                if(q.job->external_effects_started())pipeline_abort("decline after external effects",q.ea);
                fallback=true;q.decline=401;break;
            }
            if(progress==gj::Progress::pending)pipeline_abort("unexpected pending",q.ea);
        }
    } // backend tokens and slot0 are released before any fallback
    if(fallback){compiled_fallback(q);return;}
    commit_log.commit(std::move(writes));
    if(q.adapted.metadata.used_frame_rows)++rows_census.native;
    if(q.adapted.metadata.used_wide_positions)++rows_census.native_wide;
    if(chain_ab_old())pipeline::recycle_output(q.job->release_geometry());
    const auto committed=++pipeline_census.committed;
    live_add(wkc_geom_live.committed);wkc_geom_live.last_commit_us.store(live_now_us(),std::memory_order_relaxed);
    if(diagnostics&&sample(committed))
        std::fprintf(stderr,"[native-geometry-job] pipeline queued=%llu committed=%llu recopied=%llu fallbacks=%llu verified=%llu\n",
            (unsigned long long)pipeline_census.queued.load(),(unsigned long long)committed,
            (unsigned long long)pipeline_census.recopied.load(),(unsigned long long)pipeline_census.fallbacks.load(),
            (unsigned long long)pipeline_census.verified.load());
}
void drain_pipeline_this_thread()noexcept {
    if(pipeline_pending.empty())return;
    if(pipeline_stats)++drain_causes[drain_cause].drains;
    chain_draining=true;
    try {while(!pipeline_pending.empty())commit_front();}
    catch(...) {pipeline_abort("exception while committing",0);}
    chain_draining=false;
}
extern "C" void wkc_chain_drain(void) {
    note_drain_cause(32);
    drain_pipeline_this_thread();
}
thread_local unsigned pipeline_index=0;
// WKC local (2026-11-24): the prepare workers adapt each job's copied sources (make_input), which
// was most of the chain's ~5.7 us "copy" per job; in Balandor (~1,600 jobs a frame) the chain's
// serial work bounds each image-19 lap the render thread waits on. The guest bytes are still read
// on the chain thread: copying them on 7+ workers convoyed on the global lockline spin lock
// (3 fps). Measured neutral in Balandor (36.2 vs 36.5 ms frames) while the window of 8 kept the
// chain waiting on prepares; with the window of 32 the chain's own work bounds the laps again, and
// moving the adapt off it is part of the 17.1 -> 13.8 ms (2026-11-25). Default ON;
// WKC_GEOM_WORKER_COPY=0 adapts on the chain thread again.
bool worker_copy_enabled() {
    static const bool on=[]{const char* e=std::getenv("WKC_GEOM_WORKER_COPY");return !(e&&*e=='0');}();
    return on&&!chain_ab_old();
}
// Queue the job and report completion; nullopt asks for the serial path.
std::optional<int> pipelined_hook(std::uint32_t ea,std::uint32_t descriptor_size) {
    auto p=new_pending();p->ea=ea;p->descriptor_size=descriptor_size;
    const auto* header=vm_base+ea; // CellSpursJobHeader: binary EA (low 3 bits flags), size>>4
    p->binary_ea=std::uint32_t(((std::uint64_t(gi::detail::be32(header))<<32)|gi::detail::be32(header+4))&~7ull);
    p->binary_size=((gi::detail::be32(header+8)>>16)&0xFFFFu)<<4;
    p->mxcsr=_mm_getcsr();
    bool copy_declined=false;
    if(worker_copy_enabled()&&!defer_ab_old()) {
        if(copy_sources(*p)) {
            p->copy_on_worker=true;p->index=pipeline_index++;
            if(pipeline_stats)p->submitted_ns=stats_now();
            prepare_pool.submit(p.get());pipeline_pending.push_back(std::move(p));++pipeline_census.queued;live_add(wkc_geom_live.queued);wkc_geom_live.window.store(pipeline_window_now(),std::memory_order_relaxed);
            while(pipeline_pending.size()>pipeline_window_now())commit_front();
            return completed;
        }
        copy_declined=true;
    }
    const auto c0=pipeline_stats?stats_now():0;
    if(copy_declined||!copy_and_adapt(*p)) {
        if(defer_ab_old()){recycle_pending(p);note_drain_cause(33);drain_pipeline_this_thread();return std::nullopt;}
        // Inputs the native job doesn't take: run the compiled job at its
        // commit turn, as a declined prepare does, instead of draining now.
        p->state.store(2,std::memory_order_relaxed);p->index=pipeline_index++;
        pipeline_pending.push_back(std::move(p));++pipeline_census.queued;live_add(wkc_geom_live.queued);wkc_geom_live.window.store(pipeline_window_now(),std::memory_order_relaxed);
        while(pipeline_pending.size()>pipeline_window_now())commit_front();
        return completed;
    }
    if(pipeline_stats){p->submitted_ns=stats_now();chain_stats.copy+=p->submitted_ns-c0;}
    p->index=pipeline_index++;
    prepare_pool.submit(p.get());pipeline_pending.push_back(std::move(p));++pipeline_census.queued;live_add(wkc_geom_live.queued);wkc_geom_live.window.store(pipeline_window_now(),std::memory_order_relaxed);
    while(pipeline_pending.size()>pipeline_window_now())commit_front();
    return completed;
}
int execute_native_hook(int image,std::uint32_t ea,std::uint32_t descriptor_size) {
    if(image==23&&enabled)return execute_visibility(ea,descriptor_size);
    if(image==21&&enabled&&event_flag_jobs)return wkc::event_flag::execute_job(ea,descriptor_size);
    if(image!=19||!enabled||g_spu_float_mode!=SPU_FLOAT_HOST)
        return previous_native?previous_native(image,ea,descriptor_size):declined;
    if(diagnostics)++census.seen;
    if(!image19_scope_depth){log_result("missing-scope",0,declined,ea);return declined;}
    if(force_compiled)return declined; // nested dispatch from a pipelined fallback
    if(pipeline_on.load(std::memory_order_relaxed)) {
        try {if(const auto queued=pipelined_hook(ea,descriptor_size))return *queued;}
        catch(...) {pipeline_abort("exception while queueing",ea);}
    }
    bool external=false;
    try {
        // One reused source set per thread; a nested call uses its own.
        thread_local OwnedSources reused_sources;thread_local bool reused_busy=false;
        std::optional<OwnedSources> local_sources;OwnedSources* owner;
        const bool reuse=!reused_busy;
        if(reuse){reused_busy=true;reused_sources.reset();owner=&reused_sources;}
        else owner=&local_sources.emplace();
        struct Release{bool& busy;bool held;~Release(){if(held)busy=false;}} release{reused_busy,reuse};
        OwnedSources& sources=*owner;unsigned reason=0;
        if(!sources.acquire(ea,descriptor_size,reason)){log_result("acquire",reason,declined,ea);return declined;}
        gi::AdaptedJob adapted;
        const auto input_status=gi::make_input(sources.spans(),sources.plan.platform,
            [](float a,float b){return RuntimeMath::greater(a,b);},adapted);
        if(input_status!=gi::Status::ready){log_result("input",unsigned(input_status),declined,ea);return declined;}
        // WKC_GEOM_ROWS=2 verifies only in the pipeline; the serial path runs such jobs compiled.
        if(verify_converted(adapted.metadata)){log_result("rows-verify-serial",0,declined,ea);return declined;}
        const auto& metadata=adapted.metadata;
        const gj::Config config{metadata.allocator_control,metadata.allocator_slot,metadata.request_flags,
            metadata.publication_destination,metadata.packet_quadwords,metadata.dma_tag};
        gj::GeometryJob job;HostPolicies policies;
        const auto prepared=job.prepare(adapted.geometry,config,policies);
        if(prepared!=gj::PrepareStatus::ready){log_result("prepare",unsigned(prepared),declined,ea);return declined;}
        GeometryJobBackend backend(config,job.geometry().payload);
        if(!backend.preflight()){log_result("mapping",0,declined,ea);return declined;}
        if(diagnostics)++census.admitted;
        for(;;) {
            const auto progress=job.advance(backend);external=job.external_effects_started();
            if(backend.failed()||progress==gj::Progress::failed) {
                log_result("backend",backend.failed()?backend.failure_reason():unsigned(job.failure()),fatal,ea);
                return fatal; // Synchronous sources and native tickets clean up; never replay.
            }
            if(progress==gj::Progress::complete) {
                log_result("complete",0,completed,ea,unsigned(job.geometry().positions.size()),
                    unsigned(job.geometry().filtered_indices.size()));
                pipeline::recycle_output(job.release_geometry());return completed;
            }
            if(progress==gj::Progress::declined) {
                const auto result=external?fatal:declined;log_result("advance",0,result,ea);return result;
            }
            // Current backend receipts are synchronous. A future asynchronous
            // backend must retain this ticket and owned job instead of polling
            // or destroying them here.
            if(progress==gj::Progress::pending){log_result("unexpected-pending",0,fatal,ea);return fatal;}
        }
    } catch(...) {
        const auto result=external?fatal:declined;log_result("exception",0,result,ea);return result;
    }
}
int native_hook(int image,std::uint32_t ea,std::uint32_t descriptor_size)noexcept {
    // execute_native_hook's local owners clean up before a fatal reaches here.
    // The current chain walker ignores negative dispatch returns; continuing
    // after partial publication would expose corrupted work to later jobs.
    const int result=execute_native_hook(image,ea,descriptor_size);
    if(result==fatal) {
        std::fputs("[native-geometry-job] unrecoverable partial job; stopping before chain continuation\n",stderr);
        std::abort();
    }
    return result;
}
}

void wkc2_init_native_geometry_jobs() {
    if(installed)return;
    const auto* setting=std::getenv("WKC_NATIVE_GEOMETRY_JOB");enabled=setting&&std::strcmp(setting,"1")==0;
    if(const char* flag=std::getenv("WKC_NATIVE_EVENT_FLAG"))event_flag_jobs=std::strcmp(flag,"0")!=0;
    if(!enabled)return;
    const auto* diagnostic_setting=std::getenv("WKC_NATIVE_GEOMETRY_DIAGNOSTICS");
    diagnostics=diagnostic_setting&&std::strcmp(diagnostic_setting,"1")==0;
    previous_native=g_spu_native_job_hook;previous_begin=g_spu_job_scope_begin;previous_end=g_spu_job_scope_end;
    previous_put=g_spu_put_hook;previous_trace=g_spu_put_trace_hook;
    g_spu_native_job_hook=native_hook;g_spu_job_scope_begin=scope_begin;g_spu_job_scope_end=scope_end;
    g_spu_put_hook=put_hook;g_spu_put_trace_hook=trace_hook;installed=true;
    wkc::job_capture::configure();
    previous_atomic=g_spu_atomic_trace_hook;g_spu_atomic_trace_hook=atomic_hook;
    if(wkc_hang_dump_armed())wkc_hang_dumper_add(wkc_geom_hang_dump);   // WKC local (freeze fix)
    // Pipeline workers: WKC_GEOM_PIPELINE=<n> (0 = serial), default by core count.
    const unsigned cores=std::thread::hardware_concurrency();
    unsigned workers=cores>=16?7u:cores>=8?3u:cores>=4?1u:0u;
    if(const char* requested=std::getenv("WKC_GEOM_PIPELINE"))workers=unsigned(std::strtoul(requested,nullptr,10));
    if(workers) {
        pipeline_verify=std::getenv("WKC_GEOM_PIPELINE_VERIFY")!=nullptr;
        pipeline_stats=std::getenv("WKC_GEOM_STATS")!=nullptr;
        prepare_pool.start(workers);g_spu_job_chain_drain=wkc_chain_drain;pipeline_on=true;
        std::atexit([]{prepare_pool.stop();});
    }
    if(diagnostics)std::fprintf(stderr,"[native-geometry-job] installed image19 host geometry and image23 selection owned routes; "
        "native/fallback slot0 gate and chained PUT hooks active; pipeline workers=%u\n",workers);
}
