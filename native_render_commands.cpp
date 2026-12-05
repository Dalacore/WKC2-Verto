// Project-written handlers for commands of SPU image 20 (`zz_raw_job_01294400`),
// the render-command builder. The image interprets a display list: its loop at
// LS 0x1308 fetches each command, takes the 12-bit command id and jumps through
// a table at LS 0x137C. A handler here replaces one table entry's compiled code
// at a hash-pinned boundary (tools/apply_native_render_commands.py) and returns
// to the interpreter loop exactly as the compiled handler does.
//
// Handlers work on the job's local store and register file, so they keep the
// SPU's local-store addressing: a 16-byte access uses the quad that contains
// its address, and a misaligned word wraps within that quad. They decline to
// the compiled reference whenever an LS debug watch is armed.
#include "native_render_spu.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <vector>

namespace {
using namespace wkc_render;
// WKC_NATIVE_RENDER_COMMANDS=0 keeps every command on its compiled handler.
bool native_commands_enabled() {
    static const bool enabled=[]{const char* v=std::getenv("WKC_NATIVE_RENDER_COMMANDS");return !v||std::strcmp(v,"0")!=0;}();
    return enabled;
}
bool debug_watch_armed() {
    return !native_commands_enabled()||g_spu_ls_watch_n!=0||g_spu_smc_watch!=0||g_spu_ls_probe!=0;
}
}

// Command 25 (handler LS 0x1C70, body 0x4870): upload a run of 16-byte table
// entries. The command's halfword at +2 holds count << 4 and is copied to +6;
// the word at +8 is the first slot. Entries follow the 16-byte header and are
// copied to state + 0xB40 + slot * 16, re-reading the count at +6 after each
// entry. A byte at state + 0xAD0 then marks the table dirty.
extern "C" int wkc_native_render_cmd25(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=ctx->gpr[1]._u32[0];
    const std::uint32_t state=ctx->gpr[82]._u32[0],cmd=ctx->gpr[81]._u32[0];
    // The handler links to 0x1C88; the callee saves r80-r82, the link and the
    // stack pointer below its frame and restores them from there on return.
    const std::uint32_t header=word(ctx,cmd,cmd); // read before the saves, as compiled
    ctx->gpr[0]=u128{};ctx->gpr[0]._u32[0]=0x1C88; // spu_link: preferred word only
    spu_ls_write128(ctx,sp-0x10,ctx->gpr[80]);
    spu_ls_write128(ctx,sp-0x20,ctx->gpr[81]);
    spu_ls_write128(ctx,sp-0x30,ctx->gpr[82]);
    spu_ls_write128(ctx,sp+0x10,ctx->gpr[0]);
    spu_ls_write128(ctx,sp-0x50,ctx->gpr[1]);
    {   // copy the count halfword to +6
        std::uint8_t* q=quad(ctx,cmd+6);const unsigned at=(cmd+6)&14u;
        q[at]=std::uint8_t(header>>8);q[at+1]=std::uint8_t(header);
    }
    if((header&0xFFFFu)>>4) {
        const std::uint32_t slot=word(ctx,cmd+8,cmd+8);
        std::uint32_t source=cmd+16,target=state+720u+2064u+(slot<<4);
        std::uint32_t copied=0;
        do {
            ++copied;
            std::memcpy(quad(ctx,target),quad(ctx,source),16);
            source+=16;target+=16;
        } while(((word(ctx,cmd+6,cmd+20)&0xFFFFu)>>4)>copied);
    }
    quad(ctx,state+720u+0x800u)[(sp-80u)&15u]=1;
    ctx->gpr[0]=spu_ls_read128(ctx,sp+0x10);
    ctx->gpr[80]=spu_ls_read128(ctx,sp-0x10);
    ctx->gpr[81]=spu_ls_read128(ctx,sp-0x20);
    ctx->gpr[82]=spu_ls_read128(ctx,sp-0x30);
    return 1;
}

// Command 12 (handler 0x1AE0) first flushes dirty render state (0xAD50), then
// builds the draw (0x9D58). Parts of both run here.
namespace {
// One row of a 4x4 product, as the SPU code computes it:
// (b0*m.x + b2*m.z) + (b1*m.y + b3*m.w), with the SPU's single-precision ops
// and its operand order (`w_first` puts m.w before b3 in that product).
u128 product_row(const u128 b[4],u128 m,bool w_first) {
    const u128 even=spu_fma(b[2],splat(m,2),spu_fm(b[0],splat(m,0)));
    const u128 w=splat(m,3);
    const u128 odd=w_first?spu_fma(w,b[3],spu_fm(b[1],splat(m,1))):spu_fma(b[3],w,spu_fm(b[1],splat(m,1)));
    return spu_fa(even,odd);
}
// Copy `quads` 16-byte rows from `source` to the output cursor, one word at
// a time, advancing the cursor by 16 after each row (as 0xA8E0 and 0x53C8 do).
void emit_rows(spu_context* ctx,std::uint32_t cursor,std::uint32_t to,std::uint32_t source,std::uint32_t quads) {
    for(;quads;--quads,source+=16) {
        for(unsigned k=0;k<16;k+=4)put_word(ctx,to+k,word(ctx,source+k));
        to=word(ctx,cursor)+16;put_word(ctx,cursor,to);
    }
}
}

extern "C" void spu_mfc_issue(spu_context* ctx,std::uint32_t lsa,std::uint32_t ea,std::uint32_t size,
                              std::uint32_t tag,std::uint32_t cmd);
namespace {
// 0x1000, called with the stream block in r3, the LS source in r4 and the
// byte count in r5: append the bytes to that block's output stream. One DMA
// PUT (tag 8) to EA = word 2 of the quad at r3+0x1040 plus word 0 of the quad
// at r3+0x1050, then that word 0 advances by the count. r3 returns the summed
// EA quad, as compiled; the other registers it sets die at its return. A
// misaligned or oversized transfer runs the compiled routine, which halts.
void put_stream(spu_context* ctx,std::uint32_t link) {
    const std::uint32_t base=R(3)._u32[0],lsa=R(4)._u32[0],size=R(5)._u32[0],sp=R(1)._u32[0];
    const u128 lo=load(ctx,base+0x1050);
    const u128 ea_q=spu_a(spu_rotqbyi(load(ctx,base+0x1040),8),lo);
    const std::uint32_t ea=ea_q._u32[0];
    if((lsa&15u)||size>16384u||(size&15u)||(ea&15u)){call_compiled(ctx,0x1000,link);return;}
    R(0)=spu_link(link);
    spu_mfc_issue(ctx,lsa,ea,size,8,32);
    const unsigned k=(sp&12u)>>2;
    store(ctx,base+0x1050,with_word(lo,sp,lo._u32[k]+R(5)._u32[k]));
    R(3)=ea_q;
    ctx->pc=link;
}
}

// 0xA8E0, called from the state flush when the transform block is dirty:
// upload transform constants. With S = state + 720, the block holds three
// matrices: M1 (S + 2944, rows 0-2; row 3 is the constant quad at LS 0xD2D0),
// M2 (S + 2816) and M3 (S + 2880). It forms A = M1, T = M2 * A and
// U = M3 * T on its stack, then walks the upload list in the program block
// (r4): the halfword at +20 counts entries and the one at +22 is the first
// quad of 4-byte entries {kind, constant slot} from +32. Kind 1, 2 or 3
// uploads A, T or U to that slot with SET_TRANSFORM_CONSTANT_LOAD (method
// 0x1EFC, 17 words: slot then 16 floats) at the output cursor; other kinds
// are skipped. A nonempty list first makes sure 1 KB of output space is free
// (compiled 0xFF0, which may flush).
extern "C" int wkc_native_render_transform_constants(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0],prog=R(4)._u32[0];
    // Prologue: callee-saved registers, link and back chain.
    store(ctx,sp-0x10,R(80));store(ctx,sp-0x80,R(87));store(ctx,sp-0x90,R(88));
    store(ctx,sp-0x60,R(85));store(ctx,sp-0x70,R(86));store(ctx,sp+0x10,R(0));
    store(ctx,sp-0x20,R(81));store(ctx,sp-0x30,R(82));store(ctx,sp-0x40,R(83));
    store(ctx,sp-0x50,R(84));store(ctx,sp-0xA0,R(126));store(ctx,sp-0x180,R(1));
    R(80)=R(5);R(87)=R(4);R(88)=spu_il(20);R(86)=spu_a(R(3),spu_il(720));
    R(1)=spu_ai(R(1),-384);
    R(85)=spu_a(R(80),spu_il(4124));                  // 0x9B0: the output cursor block
    const std::uint32_t frame=sp-384,S=R(86)._u32[0],cursor=R(85)._u32[0]+8;
    if(word(ctx,prog+20)!=0) {
        R(3)=R(80);R(4)=spu_il(1024);
        call_compiled(ctx,0xFF0,0xAD48);
    }
    u128 a[4]={load(ctx,S+2944),load(ctx,S+2960),load(ctx,S+2976),load(ctx,0xD2D0)};
    store(ctx,frame+0x50,a[3]);store(ctx,frame+0x40,a[2]);store(ctx,frame+0x20,a[0]);store(ctx,frame+0x30,a[1]);
    u128 t[4],u[4];
    std::uint32_t count=word(ctx,prog+20,prog+34);    // read before the products, as compiled
    const std::uint32_t first=word(ctx,prog+22,prog+36)&0xFFFFu;
    for(int j=0;j<4;++j)t[j]=product_row(a,load(ctx,S+2816+16*j),true);
    for(int j=0;j<4;++j)store(ctx,frame+0x60+16*j,t[j]);
    for(int j=0;j<4;++j)u[j]=product_row(t,load(ctx,S+2880+16*j),false);
    for(int j=0;j<4;++j)store(ctx,frame+0xA0+16*j,u[j]);
    if(count&0xFFFFu) {
        std::uint32_t entry=prog+32+(first<<4);
        for(std::uint32_t i=0;;) {
            const std::uint32_t kind=word(ctx,entry,entry+14)&0xFFFFu;
            std::uint32_t source=kind==2?frame+0x60:kind==3?frame+0xA0:kind==1?frame+0x20:0;
            if(source) {
                const std::uint32_t out=word(ctx,cursor);
                put_word(ctx,out,0x00441EFCu);
                put_word(ctx,out+4,word(ctx,entry+2,entry+16)&0xFFFFu);
                put_word(ctx,cursor,out+8);
                emit_rows(ctx,cursor,out+8,source,4);
                count=word(ctx,prog+20,prog+34);
            }
            if(!((count&0xFFFFu)>++i))break;
            entry+=4;
        }
    }
    // Epilogue.
    R(0)=load(ctx,frame+0x190);R(1)=spu_ai(R(1),384);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);
    R(84)=load(ctx,sp-0x50);R(85)=load(ctx,sp-0x60);R(86)=load(ctx,sp-0x70);R(87)=load(ctx,sp-0x80);
    R(88)=load(ctx,sp-0x90);R(126)=load(ctx,sp-0xA0);
    return 1;
}

// 0x53C8, called from the state flush when the constant table that command 25
// fills is dirty: upload table constants. The upload list is read like
// 0xA8E0's (count at +20, first quad at +22, 4-byte entries from +32); an
// entry of kind k > 4 uploads the run of table rows starting at row k - 4
// (state + 0xAE0 + 16 * (k - 4)) to its constant slot. A byte table at LS
// 0xD4F0 gives each run's length in rows. Rows go out eight at a time with
// SET_TRANSFORM_CONSTANT_LOAD (33 words), then the remainder in one shorter
// load. A nonempty list first makes sure 1 KB of output space is free.
extern "C" int wkc_native_render_table_constants(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0],prog=R(4)._u32[0],state=R(3)._u32[0];
    store(ctx,sp-0x70,R(126));
    R(126)=spu_sf(spu_ila(0x53D8),spu_link(0x53D8));  // position-independent base: 0
    store(ctx,sp-0x10,R(80));store(ctx,sp-0x20,R(81));R(81)=R(5);
    store(ctx,sp-0x30,R(82));store(ctx,sp-0x40,R(83));R(83)=spu_il(20);
    store(ctx,sp-0x50,R(84));R(84)=R(4);store(ctx,sp-0x60,R(85));R(85)=R(3);
    store(ctx,sp-0x90,R(1));store(ctx,sp+0x10,R(0));
    R(1)=spu_ai(R(1),-144);R(82)=spu_ai(R(84),34);
    R(80)=spu_a(R(81),spu_il(4124));                  // 0x9B0: the output cursor block
    const std::uint32_t cursor=R(80)._u32[0]+8;
    if(word(ctx,prog+20,prog+34)&0xFFFFu) {
        R(4)=spu_il(1024);R(3)=R(81);
        call_compiled(ctx,0xFF0,0x5470);
        std::uint32_t count=word(ctx,prog+20,prog+34);
        const std::uint32_t first=word(ctx,prog+22,prog+36)&0xFFFFu;
        const std::uint32_t table=0xD4F0u+R(126)._u32[0];
        if(count&0xFFFFu) {
            std::uint32_t entry=prog+32+(first<<4);
            for(std::uint32_t i=0;;) {
                const std::uint32_t kind=word(ctx,entry,entry+14)&0xFFFFu;
                if(kind>4) {
                    const std::uint32_t row=kind-4,slot=word(ctx,entry+2,entry+16)&0xFFFFu;
                    const std::uint32_t words=std::uint32_t(quad(ctx,table+row)[(table+row)&15])<<2;
                    const std::uint32_t chunks=words>>5,rest=words&31;
                    std::uint32_t source=state+2784+(row<<4);
                    for(std::uint32_t c=0;c<chunks;++c,source+=128) {
                        const std::uint32_t out=word(ctx,cursor);
                        put_word(ctx,out,0x00841EFCu);put_word(ctx,out+4,slot+8*c);
                        for(unsigned k=0;k<64;k+=4)put_word(ctx,out+8+k,word(ctx,source+k));
                        const std::uint32_t half=word(ctx,cursor)+72;
                        for(unsigned k=0;k<64;k+=4)put_word(ctx,half+k,word(ctx,source+64+k));
                        put_word(ctx,cursor,word(ctx,cursor)+136);
                    }
                    if(rest) {
                        const std::uint32_t out=word(ctx,cursor);
                        put_word(ctx,out,(rest+1)<<18|0x1EFCu);put_word(ctx,out+4,slot+8*chunks);
                        put_word(ctx,cursor,out+8);
                        emit_rows(ctx,cursor,out+8,source,rest>>2);
                    }
                    count=word(ctx,prog+20,prog+34);
                }
                if(!((count&0xFFFFu)>++i))break;
                entry+=4;
            }
        }
    }
    const std::uint32_t frame=sp-144;
    R(0)=load(ctx,frame+0xA0);R(1)=spu_ai(R(1),144);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);
    R(84)=load(ctx,sp-0x50);R(85)=load(ctx,sp-0x60);R(126)=load(ctx,sp-0x70);
    return 1;
}

// 0xAD50 (r3 = state, r4 = job frame): flush dirty render state, called before
// each draw command. It waits for DMA tag 7, then, with S = state + 720:
// - byte S+0xA60 set: transform constants (0xA8E0), then clear it;
// - byte S+0x800 set (command 25's table): table constants (0x53C8), clear it;
// - word S+0x33C8 set: clear it and emit one word, (word S+0x17B4) | 2;
// - word S+0x33CC set: clear it and emit the shader block at T = S+0x2FC0.
// The shader block copies, for each of the word-at-T+24 entries at T+28 (8
// bytes: row, count, then count halfword offsets), row `row` of S with its
// halfwords swapped into S+0x1BC0+offset; uploads the fragment program
// (compiled 0x7B0) and stores its address at T; then emits methods 0x1FD8 (1),
// SET_SHADER_PROGRAM (address | 1), 0x1FF4 (word T+4), a texture-coordinate
// control (0xB40 + 4i) for each bit i of the halfword at T+8 with bits from
// the halfwords at T+10 and T+12, and SET_SHADER_CONTROL from T+16..T+20.
// Each output word goes to the cursor at frame+4124+8, which advances.
extern "C" int wkc_native_render_state_flush(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0];
    R(5)=spu_il(720);
    store(ctx,sp-0x30,R(82));R(82)=spu_il(128);
    store(ctx,sp-0x10,R(80));store(ctx,sp-0x20,R(81));R(81)=R(3);
    store(ctx,sp-0x40,R(83));R(83)=spu_il(2);
    store(ctx,sp-0x60,R(85));R(85)=spu_a(R(81),R(5));
    store(ctx,sp-0xA0,R(89));R(89)=R(4);
    store(ctx,sp+0x10,R(0));store(ctx,sp-0x50,R(84));store(ctx,sp-0x70,R(86));store(ctx,sp-0x80,R(87));
    store(ctx,sp-0x90,R(88));store(ctx,sp-0xB0,R(126));store(ctx,sp-0xE0,R(1));
    R(1)=spu_ai(R(1),-224);
    const std::uint32_t frame=sp-224,S=R(85)._u32[0];
    auto wait_tag7=[&] {   // tag mask 1 << 7, wait for all
        spu_wrch(ctx,MFC_WrTagMask,R(82));spu_wrch(ctx,MFC_WrTagUpdate,R(83));R(3)=spu_rdch(ctx,MFC_RdTagStat);
    };
    // A dirty byte is quad byte 0; r80 keeps the compiled test value, whose
    // low byte is what the clear writes (at the stack pointer's byte slot).
    auto dirty=[&](std::uint32_t address) {
        R(80)=spu_xsbh(spu_ceqbi(spu_rotqbyi(load(ctx,address),13),0));
        return (R(80)._u32[0]&0xFFFFu)==0;
    };
    auto clear=[&](std::uint32_t address) {quad(ctx,address)[frame&15]=std::uint8_t(R(80)._u32[0]);};
    wait_tag7();
    if(dirty(S+0xA60)) {
        R(3)=spu_a(R(85),spu_il(11200));R(5)=R(89);R(4)=R(3);R(3)=R(81);   // 0xC3C8 is an identity stub
        call_compiled(ctx,0xA8E0,0xB434);
        clear(S+0xA60);
    }
    if(dirty(S+0x800)) {
        R(3)=spu_a(R(85),spu_il(11200));R(5)=R(89);R(4)=R(3);R(3)=R(81);
        call_compiled(ctx,0x53C8,0xB3FC);
        clear(S+0x800);
    }
    R(80)=spu_il(13256);
    if(word(ctx,S+13256,8)!=0) {
        const std::uint32_t cursor=R(89)._u32[0]+4124+8;
        put_word(ctx,(S+13256)&~15u|((frame+13256)&12u),0);
        wait_tag7();
        const std::uint32_t out=word(ctx,cursor);
        put_word(ctx,out,word(ctx,S+0x17B0,4)|2);
        put_word(ctx,cursor,out+4);
    }
    R(80)=spu_il(13260);
    if(word(ctx,S+13260,12)!=0) {
        R(88)=spu_a(R(89),spu_il(4124));                // 0x9B0
        const std::uint32_t cursor=R(88)._u32[0]+8;
        put_word(ctx,(S+13260)&~15u|((frame+13260)&12u),0);
        R(86)=spu_a(R(85),spu_il(12224));
        const std::uint32_t T=R(86)._u32[0];
        wait_tag7();
        std::uint32_t entries=word(ctx,T+24);
        if(entries) {
            R(87)=u128{};R(82)=spu_ai(R(86),28);R(84)=spu_a(R(85),spu_il(7104));
            for(;;) {
                const std::uint32_t e=R(82)._u32[0];
                const u128 head=load(ctx,e);
                R(83)=spu_andi(spu_rotqby(head,spu_ai(R(82),13)),255);
                R(81)=spu_ai(R(82),14);
                const std::uint32_t row=R(83)._u32[0]<<4;
                const std::uint32_t w[4]={word(ctx,S+row,row),word(ctx,S+row+4),word(ctx,S+row+8),word(ctx,S+row+12)};
                u128 swapped=load(ctx,frame+0x20);
                for(unsigned k=0;k<4;++k)swapped=with_word(swapped,frame+4*k,w[k]<<16|w[k]>>16);
                store(ctx,frame+0x20,swapped);
                if(byte_of(head,e+1)!=0) {
                    R(81)=spu_il(0);R(83)=spu_ila(0xFFFF);R(80)=spu_ai(R(82),2);
                    do {
                        const std::uint32_t at=R(80)._u32[0];
                        const std::uint32_t target=R(84)._u32[0]+(word(ctx,at,at+14)&0xFFFFu),source=frame+32;
                        R(81)=spu_ai(R(81),1);R(80)=spu_ai(R(80),2);
                        if((target|source)&15) {   // memcpy 0xCE90; aligned 16 bytes is one quad
                            R(3)=spu_il(0);R(3)._u32[0]=target;R(4)=spu_ai(R(1),32);R(5)=spu_il(16);
                            call_compiled(ctx,0xCE90,0xAF70);
                        } else std::memcpy(quad(ctx,target),quad(ctx,source),16);
                    } while(byte_of(load(ctx,e),e+1)>R(81)._u32[0]);
                    entries=word(ctx,T+24);
                }
                R(87)=spu_ai(R(87),1);
                if(!(entries>R(87)._u32[0]))break;
                R(82)=spu_ai(R(82),8);
            }
        }
        R(3)=R(89);R(87)=spu_iohl(spu_ilhu(4),0x8E4);R(4)=spu_a(R(85),spu_il(7104));
        R(83)=spu_il(6);R(80)=spu_ai(R(86),18);R(81)=spu_il(7);R(5)=load(ctx,S+13248);
        call_compiled(ctx,0x7B0,0xAFE8);                // fragment program upload; r3 = its address
        std::uint32_t out=word(ctx,cursor);
        put_word(ctx,out,0x00041FD8u);put_word(ctx,out+4,1);put_word(ctx,cursor,out+8);
        put_word(ctx,T,R(3)._u32[0]);
        put_word(ctx,out+8,0x000408E4u);put_word(ctx,out+12,(word(ctx,T)&0x1FFFFFFFu)|1);
        put_word(ctx,cursor,out+16);
        auto bytes=[&](std::uint32_t a) {
            return ls_byte(ctx,a)<<24|ls_byte(ctx,a+1)<<16|ls_byte(ctx,a+2)<<8|ls_byte(ctx,a+3);
        };
        put_word(ctx,out+16,0x00041FF4u);put_word(ctx,out+20,bytes(T+4));
        out+=24;put_word(ctx,cursor,out);
        std::uint32_t enabled=ls_byte(ctx,T+8)<<8|ls_byte(ctx,T+9),bit_b=ls_byte(ctx,T+10)<<8|ls_byte(ctx,T+11);
        std::uint32_t bit_c=ls_byte(ctx,T+12)<<8|ls_byte(ctx,T+13);
        if(enabled) {
            for(std::uint32_t method=2880;enabled;enabled>>=1,bit_b>>=1,bit_c>>=1,method+=4) {
                if(!(enabled&1))continue;
                put_word(ctx,out,0x40000u|method);put_word(ctx,out+4,(bit_b&1)|(bit_c&1)<<4);
                out+=8;
            }
            put_word(ctx,cursor,out);
        }
        const std::uint32_t mode=ls_byte(ctx,T+20);
        put_word(ctx,out,0x00041D60u);
        put_word(ctx,out+4,(mode>1?mode<<24:0x02000000u)|bytes(T+16));
        put_word(ctx,cursor,out+8);
    }
    R(0)=load(ctx,frame+0xF0);R(1)=spu_ai(R(1),224);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);
    R(84)=load(ctx,sp-0x50);R(85)=load(ctx,sp-0x60);R(86)=load(ctx,sp-0x70);R(87)=load(ctx,sp-0x80);
    R(88)=load(ctx,sp-0x90);R(89)=load(ctx,sp-0xA0);R(126)=load(ctx,sp-0xB0);
    return 1;
}

namespace {
u128 word_reg(std::uint32_t v) {u128 r{};r._u32[0]=v;return r;}   // channel writes use the preferred word
void dma(spu_context* ctx,std::uint32_t lsa,std::uint32_t ea,std::uint32_t size,std::uint32_t tag,std::uint32_t command) {
    spu_wrch(ctx,MFC_LSA,word_reg(lsa));spu_wrch(ctx,MFC_EAH,word_reg(0));spu_wrch(ctx,MFC_EAL,word_reg(ea));
    spu_wrch(ctx,MFC_Size,word_reg(size));spu_wrch(ctx,MFC_TagID,word_reg(tag));spu_wrch(ctx,MFC_Cmd,word_reg(command));
}
void wait_tags(spu_context* ctx,std::uint32_t mask) {
    spu_wrch(ctx,MFC_WrTagMask,word_reg(mask));spu_wrch(ctx,MFC_WrTagUpdate,word_reg(2));(void)spu_rdch(ctx,MFC_RdTagStat);
}
// `heqi` on a DMA address that is not 16-byte aligned stops the SPU.
bool misaligned(spu_context* ctx,std::uint32_t ea,unsigned pc) {
    if(!(ea&15))return false;
    std::fprintf(stderr,"[spu] HALT-ASSERT heqi pc=0x%05X img=%d\n",pc,ctx->image_id);
    ctx->status=SPU_STATUS_STOPPED_BY_HALT;spu_halt(ctx);
    return true;
}
// Sixteen bytes stored at any address: the SPU merges them into the two
// quads they touch (read before the cursor update, written high quad first).
struct Spill {std::uint32_t at;u128 low,high;};
Spill spill_begin(spu_context* ctx,std::uint32_t at) {return {at,load(ctx,at),load(ctx,at+16)};}
void spill_end(spu_context* ctx,const Spill& s,const u128& v) {
    const unsigned m=s.at&15;
    std::uint8_t low[16],high[16],bytes[16];
    for(unsigned k=0;k<16;++k){low[k]=std::uint8_t(byte_of(s.low,k));high[k]=std::uint8_t(byte_of(s.high,k));bytes[k]=std::uint8_t(byte_of(v,k));}
    for(unsigned k=0;k<m;++k)high[k]=bytes[16-m+k];
    for(unsigned k=m;k<16;++k)low[k]=bytes[k-m];
    std::memcpy(quad(ctx,s.at+16),high,16);std::memcpy(quad(ctx,s.at),low,16);
}
}

// 0x9D58 (r3 = state, r4 = command, r5 = job frame): build the draws of
// command 12, after the state flush. With S = state + 720 it first refreshes
// three constant blocks whose dirty bytes sit at S+0xA74..0xA76, uploading
// each through the compiled 0x1000 (which returns its address): the three
// rows at S+0xB80 (to S+0xA68), the bone matrices at S+0xBB0 (count at
// S+0xA64, address to S+0xA6C) and, after forming M3 * M2 into S+0xA90, the
// 128 bytes at S+0xA80 (address to S+0xA70). It notes the vertex-attribute
// mask (halfword at S+0x2BD0) and, when state+136 is set, a shader option.
// Then it walks the command's draw records: word +16 counts them, +20 is
// the first record's address (256 bytes each) and +24 the address of 32-byte
// attribute lists; records are fetched three-deep with DMA tag 5. For each
// record it emits SET_VERTEX_DATA_ARRAY_FORMAT and _OFFSET for every listed
// attribute (offsets from word +28), reserves its index data in the command
// stream (compiled 0xE50) when it has any, fills in the state words, the
// base vertex offset and the attribute mask, and writes the record back
// (tag 11). Finally it runs the compiled helpers 0x7C80, 0x2228 and 0x1F8.
extern "C" int wkc_native_render_draw(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0];
    for(int r=80;r<=117;++r)store(ctx,sp-0x10*std::uint32_t(r-79),R(r));
    store(ctx,sp-0x270,R(126));store(ctx,sp+0x10,R(0));store(ctx,sp-0x670,R(1));
    R(82)=R(4);R(86)=spu_a(R(3),spu_il(720));R(105)=R(3);R(90)=R(5);R(106)=spu_il(0);
    R(1)=spu_a(R(1),spu_il(-1648));
    const std::uint32_t frame=sp-1648,S=R(86)._u32[0],state=R(105)._u32[0],cmd=R(82)._u32[0];
    wait_tags(ctx,512);
    R(92)=spu_andi(spu_ai(R(1),159),-128);
    // Each flag test keeps its compiled register; its low byte is what the
    // clear writes, at the stack pointer's byte slot plus the flag's offset.
    auto flag_clear=[&](const u128& q,unsigned offset,const u128& test) {
        return spu_shufb(test,q,spu_cbd(R(1),int(offset)));
    };
    R(80)=spu_xsbh(spu_ceqbi(spu_rotqbyi(load(ctx,S+0xA70),2),0));
    if((R(80)._u32[0]&0xFFFFu)==0) {                  // S+0xA75: the three rows at S+0xB80
        R(3)=R(5);R(5)=spu_il(48);R(4)=spu_a(R(86),spu_il(2944));
        put_stream(ctx,0xA648);
        const u128 q60=load(ctx,S+0xA60),q70=load(ctx,S+0xA70);
        store(ctx,S+0xA60,with_word(q60,frame+8,R(3)._u32[0]));
        store(ctx,S+0xA70,flag_clear(q70,5,R(80)));
    }
    if(byte_of(load(ctx,S+0xA70),6)!=0) {             // S+0xA76: bone matrices
        const std::uint32_t bones=word(ctx,S+0xA60,4);
        std::uint32_t address=0;
        if(bones) {
            R(3)=R(90);R(4)=spu_a(R(86),spu_il(2992));R(5)=spu_il(std::int32_t(48*bones));
            put_stream(ctx,0xA8C8);
            address=R(3)._u32[0];
        }
        store(ctx,S+0xA60,with_word(load(ctx,S+0xA60),frame+12,address));
        store(ctx,S+0xA70,flag_clear(load(ctx,S+0xA70),6,spu_il(0)));
    }
    R(83)=spu_xsbh(spu_ceqbi(spu_rotqbyi(load(ctx,S+0xA70),1),0));
    if((R(83)._u32[0]&0xFFFFu)==0) {                  // S+0xA74: M3 * M2, then the 128-byte block
        R(101)=spu_il(2704);R(100)=spu_il(2816);R(99)=spu_il(2880);
        R(81)=spu_a(R(86),R(101));R(98)=spu_a(R(86),R(100));
        const u128 m3base=spu_a(R(86),R(99));
        R(94)=spu_ila(0x10203);R(91)=spu_iohl(spu_ilhu(0x405),0x607);
        const u128 lane2=spu_iohl(spu_ilhu(0x809),0xA0B),lane3=spu_iohl(spu_ilhu(0xC0D),0xE0F);
        const std::uint32_t m2=R(98)._u32[0],m3=m3base._u32[0];
        R(85)=load(ctx,m2);R(84)=load(ctx,m2+16);
        const u128 b2=load(ctx,m2+32),b3=load(ctx,m2+48);
        const u128 rows[4]={load(ctx,m3),load(ctx,m3+16),load(ctx,m3+32),load(ctx,m3+48)};
        // The compiler kept some of the splatted lanes in callee-saved registers.
        R(97)=spu_shufb(rows[3],rows[3],R(94));R(96)=spu_shufb(rows[3],rows[3],R(91));
        R(95)=spu_shufb(rows[0],rows[0],R(94));R(93)=spu_shufb(rows[0],rows[0],R(91));
        R(89)=spu_shufb(rows[1],rows[1],R(94));R(88)=spu_shufb(rows[1],rows[1],R(91));
        R(87)=spu_shufb(rows[2],rows[2],R(94));R(80)=spu_shufb(rows[2],rows[2],R(91));
        const u128 b[4]={R(85),R(84),b2,b3};
        for(int j=0;j<4;++j) {
            const u128 m=rows[j];
            const u128 odd=spu_fma(b[3],spu_shufb(m,m,lane3),spu_fm(b[1],spu_shufb(m,m,R(91))));
            const u128 even=spu_fma(b[2],spu_shufb(m,m,lane2),spu_fm(b[0],spu_shufb(m,m,R(94))));
            store(ctx,R(81)._u32[0]+16*j,spu_fa(even,odd));
        }
        R(3)=R(90);R(4)=spu_a(R(86),spu_il(2688));R(5)=spu_il(128);
        put_stream(ctx,0xA794);
        const u128 q70=with_word(load(ctx,S+0xA70),frame,R(3)._u32[0]);
        store(ctx,S+0xA70,flag_clear(q70,4,R(83)));
    }
    // Attribute mask and shader option.
    R(109)=spu_il(11200);R(104)=spu_chd(R(1),2);R(108)=spu_il(136);
    R(102)=spu_ai(R(105),136);R(83)=load(ctx,state+136);
    R(107)=load(ctx,S+11216);R(116)=spu_rotqby(R(83),R(102));
    R(103)=spu_rotqby(R(107),spu_a(R(86),R(109)));R(106)=spu_shufb(R(103),R(106),R(104));
    if(R(116)._u32[0]!=0) {
        R(81)=spu_chd(R(1),0);
        R(106)=spu_shufb(spu_ori(spu_rotmi(R(106),-16),1),R(106),R(81));
        R(5)=spu_il(0);R(4)=spu_a(R(90),spu_il(4124));R(3)=spu_ai(R(105),120);
        call_compiled(ctx,0x2228,0xA838);
        const u128 option=spu_rotqby(load(ctx,state+200),spu_ai(R(105),200));
        const u128 mode=spu_rotqby(load(ctx,state+152),spu_ai(R(105),152));
        R(111)=spu_shufb(spu_ori(spu_rotmi(R(106),-16),2),R(106),R(81));
        R(117)=spu_sfi(spu_ceqi(option,0),0);
        R(115)=spu_selb(R(117),spu_xori(R(117),1),spu_ceqi(mode,4));
        R(114)=spu_ceqbi(R(115),0);R(113)=spu_xsbh(R(114));R(112)=spu_ceqhi(R(113),0);
        R(110)=spu_fsm(R(112));R(106)=spu_selb(R(106),R(111),R(110));
    }
    R(117)=spu_a(R(90),spu_il(4124));                // 0x9B0: the output cursor block
    R(84)=spu_ai(R(82),16);
    R(3)=R(105);R(4)=R(117);
    call_compiled(ctx,0x7C80,0x9F10);
    const std::uint32_t cursor=R(117)._u32[0]+8;
    {
        const u128 first=spu_rotqby(load(ctx,cmd+20),spu_ai(R(82),20));
        R(87)=first;
        const std::uint32_t flags=word(ctx,cmd+28);
        R(114)=spu_and(spu_rotqby(load(ctx,cmd+28),spu_ai(R(82),28)),spu_iohl(spu_ilhu(0x7FFF),0xFFFF));
        if(misaligned(ctx,first._u32[0],0x9F60))return 1;
        dma(ctx,R(92)._u32[0],first._u32[0],256,5,64);
        const std::uint32_t lists=word(ctx,cmd+24);
        if(lists) {
            if(misaligned(ctx,lists,0xA7E4))return 1;
            dma(ctx,frame+32+896,lists,32,5,64);
        }
        if(!word(ctx,cmd+16))goto finish;
        R(95)=spu_iohl(spu_ilhu(0xAAAA),0xAAAB);R(96)=spu_iohl(spu_ilhu(0xAAAB),0xAAAA);
        R(108)=spu_il(256);R(113)=spu_il(5);R(112)=spu_il(64);R(82)=spu_il(896);
        R(91)=u128{};R(94)=u128{};R(111)=spu_il(std::int32_t(flags>>31<<31));
        R(104)=spu_and(R(106),spu_ila(0xFFFF));R(115)=spu_a(spu_ai(R(1),32),spu_il(896));
        R(93)=spu_il(32);R(109)=spu_il(2);
    }
    {
        const std::uint32_t buffers=R(92)._u32[0],lists=R(115)._u32[0];
        std::uint32_t slot=0,ea=R(87)._u32[0];
        for(;;) {
            const std::uint32_t next=(slot+1)%3,next_ea=ea+256;
            R(88)=spu_il(std::int32_t(next_ea));
            wait_tags(ctx,32);
            R(83)=spu_il(std::int32_t(next));
            R(81)=spu_a(R(92),spu_il(std::int32_t(slot<<8)));
            const std::uint32_t record=R(81)._u32[0];
            if(misaligned(ctx,next_ea,0xA1E0))return 1;
            dma(ctx,buffers+(next<<8),next_ea,256,5,64);
            const u128 list_q=spu_rotqby(load(ctx,cmd+24),spu_ai(R(84),8));
            if(list_q._u32[0]) {
                R(85)=spu_shlqbyi(spu_rotqmbyi(spu_a(spu_ai(list_q,32),R(94)),-4),4);
                if(misaligned(ctx,R(85)._u32[0],0xA23C))return 1;
                dma(ctx,lists+(next<<5),R(85)._u32[0],32,5,64);
                if(word(ctx,cmd+24)) {
                    const std::uint32_t list=lists+(slot<<5);
                    R(82)=spu_a(R(115),spu_il(std::int32_t(slot<<5)));
                    if(word(ctx,list,list+14)&0xFFFFu) {
                        R(85)=spu_il(0);
                        for(std::uint32_t at=list;;at+=4) {
                            const std::uint32_t out_block=R(90)._u32[0]+4124;
                            const std::uint32_t index=ls_byte(ctx,at+12),mask=R(104)._u32[0];
                            const std::uint32_t format=0x40000u|(5952+4*index),offset=0x40000u|(5760+4*index);
                            u128 v{};
                            v=with_word(v,frame,format);
                            if((index&63)<32&&(mask>>(index&63)&1)) {   // enabled (rotma counts mod 64)
                                const std::uint32_t layout=byte_of(load(ctx,list),list+3)<<8|ls_byte(ctx,at+13)<<4|ls_byte(ctx,at+14);
                                const std::uint32_t base=R(114)._u32[0]+word(ctx,list+4)+ls_byte(ctx,at+15);
                                v=with_word(v,frame+4,layout);v=with_word(v,frame+8,offset);
                                v=with_word(v,frame+12,base|R(111)._u32[0]);
                            } else {                          // disabled: format only
                                v=with_word(v,frame+4,ls_byte(ctx,at+14));v=with_word(v,frame+8,offset);
                            }
                            const std::uint32_t out=word(ctx,out_block+8);
                            const Spill spill=spill_begin(ctx,out);
                            put_word(ctx,out_block+8,out+16);
                            spill_end(ctx,spill,v);
                            R(85)=spu_ai(R(85),1);
                            if(!((word(ctx,list,list+14)&0xFFFFu)>R(85)._u32[0]))break;
                        }
                    }
                }
            }
            // Index data, state words, base vertex offset and attribute mask.
            R(80)=load(ctx,record+0xD0);R(82)=spu_rotqby(R(80),R(81));
            if(R(82)._u32[1]) {
                R(3)=R(90);R(4)=spu_shlqbyi(R(82),4);
                call_compiled(ctx,0xE50,0xA4B8);
                R(97)=spu_rotqmbyi(R(3),-4);R(98)=spu_cdd(R(81),0);R(89)=load(ctx,record+0xD0);
                R(85)=spu_shufb(R(97),R(89),R(98));
                store(ctx,record+0xD0,R(85));
            }
            {
                const u128 q70=load(ctx,S+0xA70),q60=load(ctx,S+0xA60);
                const u128 high_80=spu_andbi(spu_fsmbi(0x1010),-128),high_30=spu_andbi(spu_fsmbi(0x1010),48);
                store(ctx,record+0xA0,spu_shufb(spu_or(spu_rotqmbyi(q70,-4),high_80),load(ctx,record+0xA0),spu_cdd(R(81),0)));
                store(ctx,record+168,spu_shufb(spu_or(spu_rotqmbyi(spu_rotqbyi(q60,8),-4),high_30),load(ctx,record+168),spu_cdd(R(81),8)));
            }
            R(80)=spu_ai(R(81),72);
            {
                const std::uint32_t base=word(ctx,S+0xA60,12);
                if(base==0||word(ctx,record+72)+word(ctx,record+80)==0) {
                    store(ctx,record+72,spu_shufb(spu_il(0),load(ctx,record+72),spu_cdd(R(81),8)));
                    store(ctx,record+0x50,spu_shufb(spu_il(0),load(ctx,record+0x50),spu_cdd(R(81),0)));
                } else {
                    put_word(ctx,record+76,word(ctx,record+76)+base);
                    put_word(ctx,record+84,word(ctx,record+84)+word(ctx,S+0xA60,12));
                }
            }
            store(ctx,record+216,spu_shufb(R(106),load(ctx,record+216),spu_cdd(R(81),8)));
            wait_tags(ctx,2048);
            if(misaligned(ctx,ea,0xA114))return 1;
            dma(ctx,record,ea,256,11,32);
            R(91)=spu_ai(R(91),1);R(94)=spu_ai(R(94),32);
            if(!(word(ctx,cmd+16)>R(91)._u32[0]))break;
            ea=next_ea;slot=next;
        }
    }
finish:
    wait_tags(ctx,32);wait_tags(ctx,2048);
    R(3)=R(105);R(4)=R(117);
    call_compiled(ctx,0x7C80,0xA554);
    if(R(116)._u32[0]) {
        R(5)=R(116);R(4)=spu_a(R(90),spu_il(4124));R(3)=spu_ai(R(105),120);
        call_compiled(ctx,0x2228,0xA570);
    }
    R(3)=R(90);
    call_compiled(ctx,0x1F8,0xA578);
    R(0)=load(ctx,frame+0x680);R(1)=spu_a(R(1),spu_il(1648));
    for(int r=80;r<=117;++r)R(r)=load(ctx,sp-0x10*std::uint32_t(r-79));
    R(126)=load(ctx,sp-0x270);
    return 1;
}

// 0x72C8 (r3 = state, r4 = output cursor block): disable unused vertex
// attributes. For each attribute i of 16, with the mask word at state + 0x2EA0
// (as 0x9D58's halfword at S+0x2BD0): an attribute whose mask bit is set and
// whose word at state + 0x250 + 4i is nonzero is in use and skipped; so is
// one already disabled (word at state + 0x290 + 4i nonzero). Otherwise that
// word becomes 1 and 16 bytes go to the output: SET_VERTEX_DATA_ARRAY_FORMAT
// (0x1740 + 4i) = 2 and SET_VERTEX_DATA_ARRAY_OFFSET (0x1680 + 4i) = 0, the
// fourth word left at 0. The cursor (word at block + 8) is written back once
// at the end. Also called by command 13 (0xB448) and 0x78C0.
namespace {
void vertex_formats(spu_context* ctx) {
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp-0x10,R(80));R(80)=R(3);store(ctx,sp+0x10,R(0));
    store(ctx,sp-0x20,R(81));R(81)=R(4);store(ctx,sp-0x30,R(126));store(ctx,sp-0x50,R(1));
    R(1)=spu_ai(R(1),-80);                            // 0xC3C8 is an identity stub
    const std::uint32_t frame=sp-80,state=R(80)._u32[0],block=R(81)._u32[0];
    std::uint32_t mask=word(ctx,state+11936,state+11920),out=word(ctx,block+8);
    u128 disabled{};disabled._u32[0]=2;disabled._u32[1]=2;disabled._u32[2]=2;   // fsmbi 0x1110 & 2
    for(std::uint32_t i=0,at=state;i<16;++i,at+=4,mask>>=1) {
        if((mask&1)&&word(ctx,at+0x250,at)!=0)continue;
        if(word(ctx,at+0x290,at)!=0)continue;
        put_word(ctx,at+0x290,1);
        u128 v=with_word(disabled,frame,0x40000u|(5952+4*i));
        v=with_word(v,frame+8,0x40000u|(5760+4*i));
        const Spill spill=spill_begin(ctx,out);
        spill_end(ctx,spill,v);
        out+=16;
    }
    put_word(ctx,block+8,out);
    R(0)=load(ctx,frame+0x60);R(1)=spu_ai(R(1),80);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(126)=load(ctx,sp-0x30);
}
}

extern "C" int wkc_native_render_vertex_formats(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    vertex_formats(ctx);
    return 1;
}

// 0x7430 (r3 = state, r4 = command, r5 = job frame), command 10 (handler
// 0x1A80) after the state flush: an indexed draw. With the command at C:
// byte C+16 is the primitive (5 or 6, anything else stops the SPU through
// 0xD030), C+19 the index type (0 = 32-bit), word C+20 the index count and
// word C+24 the index address (bit 31: location). After disabling unused
// vertex attributes (0x72C8) it emits INVALIDATE_VERTEX_FILE (0x1714) = 0,
// SET_INDEX_ARRAY_ADDRESS/_DMA (0x181C) and SET_BEGIN_END (0x1808) = the
// primitive. Indices before the next 128-byte boundary of the index address
// go in one DRAW_INDEX_ARRAY (0x1824) word of their own when there are more
// indices than that; the rest go 256 per word, in runs of at most 2047 words
// per method header, then one word for the remainder, then SET_BEGIN_END = 0.
// The cursor at frame + 4124 + 8 is written after each method. A nonzero byte
// at C+17 then clears the 16 words at state + 0x250 (0x46D8).
extern "C" int wkc_native_render_cmd10(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0];
    {   // An unknown primitive stops the SPU; leave that to the compiled code.
        const std::uint32_t cmd=R(4)._u32[0];
        if(((ls_byte(ctx,cmd+16)-5u)&0xFFu)>1u)return 0;
    }
    store(ctx,sp-0x40,R(126));
    R(14)=spu_ila(0x7440);R(126)=spu_link(0x7440);
    store(ctx,sp+0x10,R(0));store(ctx,sp-0x10,R(80));store(ctx,sp-0x20,R(81));
    R(126)=spu_sf(R(14),R(126));                      // position-independent base: 0
    store(ctx,sp-0x30,R(82));R(81)=R(4);store(ctx,sp-0x60,R(1));R(82)=R(3);
    R(1)=spu_ai(R(1),-96);
    R(80)=spu_a(R(5),spu_il(4124));                   // 0x9B0: the output cursor block
    R(3)=R(82);R(4)=R(80);R(0)=spu_link(0x7480);
    vertex_formats(ctx);
    const std::uint32_t state=R(82)._u32[0],block=R(80)._u32[0],cmd=R(81)._u32[0],cursor=block+8;
    const std::uint32_t head=word(ctx,cmd+16,cmd+13),primitive=head&0xFFu;
    std::uint32_t count=word(ctx,cmd+20);
    const std::uint32_t indices=word(ctx,cmd+24);
    if(((primitive-5u)&0xFFu)>1u) {                   // changed by the writes above
        R(82)=spu_ila(0xD150);R(3)=spu_ilhu(0x100);R(4)=spu_a(R(82),R(126));
        call_compiled(ctx,0xD030,0x74D8);
        spu_halt(ctx);
        return 1;
    }
    const std::uint32_t type=word(ctx,cmd+16,cmd+32)&0xFFu;
    const std::uint32_t address=indices&0x1FFFFFFFu,format=(type<<4)|(indices>>31);
    const std::uint32_t pad=((address+127u)&~127u)-address;
    std::uint32_t first=type?pad>>1:pad>>2;
    std::uint32_t out=word(ctx,cursor);
    put_word(ctx,out,0x00041714u);put_word(ctx,out+4,0);put_word(ctx,cursor,out+8);
    put_word(ctx,out+8,0x0008181Cu);put_word(ctx,out+12,address);put_word(ctx,out+16,format);
    put_word(ctx,cursor,out+20);
    put_word(ctx,out+20,0x00041808u);put_word(ctx,out+24,primitive);
    out+=28;put_word(ctx,cursor,out);
    if(first&&count>first) {                          // up to the 128-byte boundary
        put_word(ctx,out,0x00041824u);put_word(ctx,out+4,(first-1)<<24);
        out+=8;put_word(ctx,cursor,out);
        count-=first;
    } else first=0;
    while(count>0x7FF00u) {
        put_word(ctx,out,0x5FFC1824u);out+=4;put_word(ctx,cursor,out);
        count-=0x7FF00u;
        for(std::uint32_t k=0,at=first;k<2047;++k,at+=256,out+=4)put_word(ctx,out,at|0xFF000000u);
        put_word(ctx,cursor,out);
        first+=0x7FF00u;
    }
    put_word(ctx,out,((count+255u)>>8)<<18|0x40001824u);out+=4;put_word(ctx,cursor,out);
    if(count>256u) {
        do {put_word(ctx,out,first|0xFF000000u);count-=256;first+=256;out+=4;} while(count>256u);
        put_word(ctx,cursor,out);
    }
    if(count) {
        put_word(ctx,out,(count-1)<<24|first);out+=4;put_word(ctx,cursor,out);
    }
    put_word(ctx,out,0x00041808u);put_word(ctx,out+4,0);put_word(ctx,cursor,out+8);
    const bool clear=quad(ctx,cmd+16)[(cmd+33)&15]!=0;
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),96);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(126)=load(ctx,sp-0x40);
    if(clear)for(std::uint32_t k=0;k<64;k+=4)put_word(ctx,state+0x250+k,0);
    return 1;
}

// 0x7B0 (r3 = job frame, r4 = LS source, r5 = byte count), called by the
// state flush to upload the fragment program: reserve count + 512 bytes,
// rounded up to 128, in the ring whose descriptor address is word 0 of the
// quad at frame + 0x1040, PUT the bytes there (tag 7, command 0x22), and
// return the program's offset: its address - ring word 0 + ring word 4.
// Ring descriptor words: +0 base, +8 end, +12 put, +20 EA of the consumer's
// get pointer, +28 cached get, +32/+36 pending reservation (flag, size).
// Reservation (0x5C0 -> 0x438): space after put, or else from base (put
// wraps), else re-read get by DMA (tag 7, up to two reads); with no space
// it spins on the decrementer and tries again. Commit (0x30): put advances,
// wrapping to base at end, and the reservation is cleared. A misaligned
// source or get address, or a size over 16 KB, runs the compiled routine.
namespace {
// 0x438 with r1 = sp (its frame below): the reserved address, or 0. Returns
// false when the SPU stopped.
bool ring_reserve(spu_context* ctx,std::uint32_t ring,std::uint32_t size,const u128& sp_q,u128& result) {
    const std::uint32_t sp=sp_q._u32[0];
    store(ctx,sp-0x120,sp_q);
    const u128 base=spu_rotqbyi(load(ctx,ring),int(ring&15));
    const u128 put=spu_rotqbyi(load(ctx,ring+12),int((ring+12)&15));
    const std::uint32_t end=word(ctx,ring+8),get_ea=word(ctx,ring+20);
    std::uint32_t get=word(ctx,ring+28);
    const std::uint32_t b=base._u32[0],p=put._u32[0],buffer=(sp-288+159)&~127u;
    const bool room_at_end=end-p>size;
    for(unsigned reads=0;;) {
        const u128* at=nullptr;
        if(get>p){if(get-p>size)at=&put;}
        else if(room_at_end)at=&put;
        else if(get-b>size){put_word(ctx,ring+12,b);at=&base;}
        if(at&&at->_u32[0]) {
            put_word(ctx,ring+32,1);put_word(ctx,ring+36,size);
            result=*at;return true;
        }
        if(misaligned(ctx,get_ea,0x4E8))return false;
        ++reads;
        dma(ctx,buffer,get_ea,16,7,64);wait_tags(ctx,128);
        get=word(ctx,buffer);put_word(ctx,ring+28,get);
        if(reads==2){result=u128{};return true;}
    }
}
// 0x5C0 at r1 (r3 = ring quad, r4 = size, r0 = its link): reserve, reading
// the decrementer 25 times between tries while the ring is full. r3 returns
// the address; r0, r80, r81 and r126 come back from its frame. False when
// the SPU stopped.
bool reserve(spu_context* ctx) {
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp-0x10,R(80));R(80)=R(4);store(ctx,sp-0x20,R(81));R(81)=R(3);
    store(ctx,sp+0x10,R(0));store(ctx,sp-0x50,R(1));store(ctx,sp-0x30,R(126));
    const u128 below=spu_ai(R(1),-80);
    u128 address;
    for(;;) {
        if(!ring_reserve(ctx,R(81)._u32[0],R(80)._u32[0],below,address))return false;
        if(address._u32[0])break;
        for(int k=0;k<25;++k)(void)spu_rdch(ctx,SPU_RdDec);
    }
    R(3)=address;
    R(0)=load(ctx,sp+0x10);R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(126)=load(ctx,sp-0x30);
    return true;
}
// 0x30 (r3 = ring, r4 = size): commit a reservation. put advances (to base
// at end) and the pending words +32/+36 clear.
void ring_commit(spu_context* ctx) {
    const std::uint32_t ring=R(3)._u32[0],n=R(4)._u32[0];
    const u128 pending=with_word(load(ctx,ring+32),ring,0);
    const std::uint32_t put=word(ctx,ring+12)+n;
    put_word(ctx,ring+12,put);
    if(word(ctx,ring+8)==put)put_word(ctx,ring+12,word(ctx,ring));
    store(ctx,ring+32,pending);
    put_word(ctx,ring+36,0);
}
// 0xB0 (r3 = ring, r4 = LS address): the address as an offset, r4 - word at
// r3 + word at r3 + 4.
u128 ls_offset(spu_context* ctx,const u128& ring,const u128& address) {
    const u128 base=spu_rotqby(load(ctx,ring._u32[0]),ring);
    const u128 next=spu_ai(ring,4);
    return spu_a(spu_sf(base,address),spu_rotqby(load(ctx,next._u32[0]),next));
}
}

extern "C" int wkc_native_render_fragment_upload(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0],frame=R(3)._u32[0],source=R(4)._u32[0];
    {   // Cases that stop the SPU stay with the compiled routine.
        const std::uint32_t size=(R(5)._u32[0]+512u+127u)&~127u;
        const std::uint32_t ring=load(ctx,frame+0x1040)._u32[0];
        if((source&15)||size>16384u||(word(ctx,ring+20)&15))return 0;
    }
    R(2)=spu_il(512);R(6)=spu_il(7);R(5)=spu_a(R(5),R(2));R(25)=spu_ai(R(5),127);
    R(5)=spu_il(50);store(ctx,sp-0x40,R(83));R(83)=R(3);R(3)=load(ctx,frame+0x1040);
    store(ctx,sp-0x10,R(80));R(80)=spu_andi(R(25),-128);
    store(ctx,sp+0x10,R(0));store(ctx,sp-0x20,R(81));store(ctx,sp-0x30,R(82));R(82)=R(4);
    store(ctx,sp-0x50,R(84));R(4)=R(80);store(ctx,sp-0x70,R(1));R(84)=R(6);
    R(1)=spu_ai(R(1),-112);
    const std::uint32_t size=R(80)._u32[0];
    R(0)=spu_link(0x67C);
    if(!reserve(ctx))return 1;                        // 0x5C0
    const u128 address=R(3);
    R(4)=R(80);R(81)=address;R(3)=load(ctx,frame+0x1040);
    ring_commit(ctx);                                 // 0x30
    store(ctx,frame+0x1040,with_word(load(ctx,frame+0x1040),sp-112+4,address._u32[0]));
    const std::uint32_t ea=address._u32[0];
    if((R(82)._u32[0]&15)||size>16384u||(ea&15)) {
        std::fprintf(stderr,"[spu] HALT-ASSERT heqi pc=0x006F4 img=%d\n",ctx->image_id);
        ctx->status=SPU_STATUS_STOPPED_BY_HALT;spu_halt(ctx);
        return 1;
    }
    dma(ctx,R(82)._u32[0],ea,size,7,34);
    R(4)=R(81);R(3)=load(ctx,frame+0x1040);
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),112);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);R(84)=load(ctx,sp-0x50);
    R(3)=ls_offset(ctx,R(3),R(4));                    // 0xB0: the program's offset
    return 1;
}

// 0x1E78 (r3 = state), called by command 2 (handler 0x1938) and 0x19B0:
// append the 88 bytes at state + 120 to the table at state + 13952, entry
// count at state + 14000. The bytes go as eleven doublewords to entry + 56..
// (entry = 13952 + 88 * count), each read from the quad that holds it, then
// the count advances. A leaf: it saves nothing.
extern "C" int wkc_native_render_cmd2(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t state=R(3)._u32[0];
    const std::uint32_t count=word(ctx,state+14000);
    const std::uint32_t entry=state+13952+count*88u;
    for(std::uint32_t k=0;k<88;k+=8) {
        const std::uint8_t* s=quad(ctx,state+120+k);const unsigned from=(state+120+k)&15;
        std::uint8_t bytes[8];
        for(unsigned b=0;b<8;++b)bytes[b]=s[(from+b)&15];
        const std::uint32_t to=entry+56+k;
        std::memcpy(quad(ctx,to)+(to&8u),bytes,8);
    }
    put_word(ctx,state+14000,count+1);
    return 1;
}

// 0x7C80 (r3 = state, r4 = output cursor block), called by the draw (0x9D58)
// before and after its records: append the 80 bytes of constant methods at
// LS 0xD200 to the output, 16 at a time at any alignment; the cursor (word at
// block + 8) advances by 80. The constants are read before anything is
// written; an output range that holds the cursor runs the compiled routine.
extern "C" int wkc_native_render_draw_methods(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t cursor=R(4)._u32[0]+8,out=word(ctx,cursor);
    const std::uint32_t at=(cursor&SPU_LS_MASK&~15u)-(out&SPU_LS_MASK&~15u);
    if(at<96u||(out&SPU_LS_MASK)>SPU_LS_MASK-96u)return 0;   // the cursor among the written quads, or wrapping
    u128 methods[5];
    for(unsigned k=0;k<5;++k)methods[k]=load(ctx,0xD200+16*k);
    for(unsigned k=0;k<5;++k) {
        const Spill spill=spill_begin(ctx,out+16*k);
        spill_end(ctx,spill,methods[k]);
    }
    put_word(ctx,cursor,out+80);
    return 1;
}

// 0x2228 (r3 = state + 120, r4 = output cursor block, r5 = value), called by
// the draw: when the word at r3 + 16 differs from the value, store the value
// there and emit method 0x183C with it.
extern "C" int wkc_native_render_draw_option(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t at=R(3)._u32[0],cursor=R(4)._u32[0]+8,value=R(5)._u32[0];
    if(word(ctx,at+16,at)==value)return 1;
    put_word(ctx,at+16,value);
    const std::uint32_t out=word(ctx,cursor);
    put_word(ctx,out,0x0004183Cu);put_word(ctx,out+4,value);put_word(ctx,cursor,out+8);
    return 1;
}

// 0xFF0 (r3 = job frame, r4 = bytes needed): make sure the output buffer at
// frame + 4116 has more than r4 bytes free (word +12 limit minus word +16
// cursor). With room it only returns; otherwise the compiled routine flushes
// (0xC40). It writes nothing before that test, so declining is exact.
extern "C" int wkc_native_render_output_space(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const u128 block=spu_a(R(3),spu_il(4116));
    const std::uint32_t b=block._u32[0];
    const std::uint32_t free_bytes=word(ctx,b+12)-word(ctx,b+0x10,b);
    if(!(free_bytes>R(4)._u32[0]))return 0;
    R(2)=spu_il(-1);R(3)=block;R(4)=u128{};R(5)=u128{};
    return 1;
}

// 0xE50 (r3 = job frame, r4 = index bytes), called by the draw for a record
// with index data: flush the output (0xE40 -> 0xC40, compiled), then put the
// indices in the command stream. With P = word 2 of the quad at frame +
// 0x1030 (where the index data goes) and the conversion of 0xB0 (P - word at
// X + word at X + 4, X = word 1 of the quad at frame + 0x1010), it emits a
// JUMP (0x20000000 | offset of P), then, for each 128-byte boundary the data
// crosses, a JUMP at that boundary (W3 = word 3 of that quad, as base)
// past it, and finally sets the cursor past the data. Returns P.
extern "C" int wkc_native_render_index_data(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp-0x10,R(80));R(80)=R(3);store(ctx,sp+0x10,R(0));
    store(ctx,sp-0x20,R(81));R(81)=R(4);store(ctx,sp-0x30,R(82));store(ctx,sp-0x40,R(126));store(ctx,sp-0x60,R(1));
    R(1)=spu_ai(R(1),-96);
    call_compiled(ctx,0xE40,0xE80);
    const std::uint32_t frame=R(80)._u32[0];
    R(82)=spu_rotqbyi(load(ctx,frame+0x1030),8);
    const u128 offset=ls_offset(ctx,spu_rotqbyi(load(ctx,frame+0x1010),4),R(82));   // 0xB0
    const std::uint32_t block=frame+4124,cursor=block+8,data=R(82)._u32[0];
    const std::uint32_t end=data+R(81)._u32[0];
    const std::uint32_t out=word(ctx,cursor);
    put_word(ctx,out,offset._u32[0]|0x20000000u);put_word(ctx,cursor,out+4);
    const std::uint32_t w3=word(ctx,frame+0x1010,12);  // rotqbyi 12: word 3 of that quad
    std::uint32_t boundary=((out+4-w3)+data+128u)&~127u,base;
    if(end>boundary) {
        std::uint32_t rel=boundary-data,jump=offset._u32[0]+rel;
        do {
            const std::uint32_t at=(rel&~3u)+w3;
            boundary+=128;
            put_word(ctx,at,jump|0x20000000u);put_word(ctx,cursor,at+4);
            rel+=128;jump+=128;
        } while(end>boundary);
        base=w3;
    } else base=word(ctx,block);
    put_word(ctx,cursor,base+((end-data)&~3u));
    R(3)=R(82);
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),96);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(126)=load(ctx,sp-0x40);
    return 1;
}

// Render-state setters (r3 = A = state + 120, the cached state; r4 = output
// cursor block; r5 = the value, or for some an LS pointer to it). Each one
// compares with its cached copy and, when it differs, stores the new value
// and emits its method. The plain ones read the cached word from the quad at
// A + q rotated by A + r (as compiled, which matters only when A is not
// 16-byte aligned) and emit one method word with value | extra.
namespace {
void put_half(spu_context* ctx,std::uint32_t address,std::uint32_t v) {
    std::uint8_t* q=quad(ctx,address)+(address&14u);
    q[0]=std::uint8_t(v>>8);q[1]=std::uint8_t(v);
}
// Emit `n` words at the cursor (block + 8), then advance it.
void emit(spu_context* ctx,std::uint32_t block,std::initializer_list<std::uint32_t> words) {
    const std::uint32_t out=word(ctx,block+8);
    std::uint32_t at=out;
    for(std::uint32_t w:words){put_word(ctx,at,w);at+=4;}
    put_word(ctx,block+8,at);
}
void set_plain(spu_context* ctx,unsigned q,unsigned r,unsigned field,std::uint32_t method,std::uint32_t extra) {
    const std::uint32_t a=R(3)._u32[0],block=R(4)._u32[0],v=R(5)._u32[0];
    if(word(ctx,a+q,a+r)==v)return;
    put_word(ctx,a+field,v);
    emit(ctx,block,{method,v|extra});
}
// The byte -> halfword tables at LS 0xD130 (0x2DF0) and 0xD120 (0x2FA0).
std::uint32_t table16(spu_context* ctx,std::uint32_t table,std::uint32_t byte) {
    const std::uint32_t at=table+2*(byte&255u);
    return word(ctx,at,at+14)&0xFFFFu;
}
// 0x23D8: four flag bits of the value, each to its own byte of the method's word.
void set_23d8(spu_context* ctx) {
    const std::uint32_t a=R(3)._u32[0],block=R(4)._u32[0],v=R(5)._u32[0];
    const std::uint32_t e=((v>>3)&1u)|(v&4u?0x100u:0)|(v&2u?0x10000u:0)|(v&1u?0x1000000u:0);
    if(word(ctx,a+28)==v)return;
    put_word(ctx,a+28,v);
    emit(ctx,block,{0x00040324u,e});
}
// 0x24C0: a halfword at A + 72 (read as compiled, rotated by A + 86).
void set_24c0(spu_context* ctx) {
    const std::uint32_t a=R(3)._u32[0],block=R(4)._u32[0],v=R(5)._u32[0];
    if((word(ctx,a+72,a+86)&0xFFFFu)==v)return;
    put_half(ctx,a+72,v);
    emit(ctx,block,{0x00040370u,v});
}
// 0x25F0: the value is stored at A + 36 regardless; with the word at A + 76
// nonzero it becomes a flag (value == 0). Cached at A + 80, emitted | 0x900.
void set_25f0(spu_context* ctx) {
    const std::uint32_t a=R(3)._u32[0],block=R(4)._u32[0],v=R(5)._u32[0];
    const std::uint32_t cached=word(ctx,a+80,a),mode=word(ctx,a+76);
    put_word(ctx,a+36,v);
    const std::uint32_t value=mode==0?v:(v==0?1u:0u);
    if(cached==value)return;
    put_word(ctx,a+80,value);
    emit(ctx,block,{0x00041834u,value|0x900u});
}
// 0x2A00 (r5 = pointer): a signed halfword, cached at A + 44, emitted as
// method 0x0A78 with 0 and the float value * -50 / 256 (the SPU's csflt/fm).
void set_2a00(spu_context* ctx) {
    const std::uint32_t a=R(3)._u32[0],block=R(4)._u32[0],p=R(5)._u32[0];
    const std::uint32_t v=std::uint32_t(std::int32_t(std::int16_t(word(ctx,p,p+14)&0xFFFFu)));
    if(word(ctx,a+44)==v)return;
    u128 value{};value._u32[0]=v;
    const u128 f=spu_fm(spu_csflt(value,147),spu_ilhu(0xC248));
    put_word(ctx,a+44,v);
    emit(ctx,block,{0x00080A78u,0,f._u32[0]});
}
// 0x2E30 (r5 = pointer to four bytes): the word, cached at A + 56; the bytes
// go through the 0xD130 table into method 0x0314 (two words, two halves each).
void set_2e30(spu_context* ctx) {
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp-0x40,R(83));R(83)=R(5);store(ctx,sp-0x50,R(84));R(84)=R(4);
    store(ctx,sp+0x10,R(0));store(ctx,sp-0x10,R(80));store(ctx,sp-0x20,R(81));store(ctx,sp-0x30,R(82));
    store(ctx,sp-0x70,R(1));
    const std::uint32_t a=R(3)._u32[0],block=R(84)._u32[0],p=R(83)._u32[0];
    const std::uint32_t v=word(ctx,p);
    if(word(ctx,a+56)!=v) {
        put_word(ctx,a+56,v);
        const std::uint32_t t0=table16(ctx,0xD130,ls_byte(ctx,p)),t1=table16(ctx,0xD130,ls_byte(ctx,p+1));
        const std::uint32_t t2=table16(ctx,0xD130,ls_byte(ctx,p+2)),t3=table16(ctx,0xD130,ls_byte(ctx,p+3));
        emit(ctx,block,{0x00080314u,t2<<16|t0,t3<<16|t1});
    }
    R(0)=load(ctx,sp+0x10);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);R(84)=load(ctx,sp-0x50);
}
// 0x2FE0 (r5 = pointer to two bytes): the halfword, cached at A + 50; the
// bytes through the 0xD120 table into method 0x0320.
void set_2fe0(spu_context* ctx) {
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp-0x20,R(81));R(81)=R(5);store(ctx,sp-0x30,R(82));store(ctx,sp-0x40,R(83));R(83)=spu_ila(0xFFFF);
    store(ctx,sp-0x50,R(84));R(84)=spu_ai(R(5),14);store(ctx,sp+0x10,R(0));R(82)=R(4);
    store(ctx,sp-0x10,R(80));store(ctx,sp-0x70,R(1));
    const std::uint32_t a=R(3)._u32[0],block=R(82)._u32[0],p=R(81)._u32[0];
    const std::uint32_t v=word(ctx,p,p+14)&0xFFFFu;
    if((word(ctx,a+50,a+64)&0xFFFFu)!=v) {
        put_half(ctx,a+50,v);
        const std::uint32_t t0=table16(ctx,0xD120,ls_byte(ctx,p)),t1=table16(ctx,0xD120,ls_byte(ctx,p+1));
        emit(ctx,block,{0x00040320u,t1<<16|t0});
    }
    R(0)=load(ctx,sp+0x10);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);R(84)=load(ctx,sp-0x50);
}
// 0x35D8 (r5 = pointer to two bytes): the halfword, cached at A + 48; method
// 0x0308 with the first byte | 0x200 and the second.
void set_35d8(spu_context* ctx) {
    const std::uint32_t a=R(3)._u32[0],block=R(4)._u32[0],p=R(5)._u32[0];
    const std::uint32_t v=word(ctx,p,p+14)&0xFFFFu;
    if((word(ctx,a+48,a+14)&0xFFFFu)==v)return;
    put_half(ctx,a+48,v);
    const std::uint32_t out=word(ctx,block+8);
    const std::uint32_t b0=ls_byte(ctx,p),b1=ls_byte(ctx,p+1);
    put_word(ctx,out,0x00080308u);put_word(ctx,out+4,b0|0x200u);put_word(ctx,out+8,b1);
    put_word(ctx,block+8,out+12);
}
// 0x36B0 (r5 = pointer): the word, cached at A + 60; methods 0x031C (the
// word, read again after the store) and 0x037C (0).
void set_36b0(spu_context* ctx) {
    const std::uint32_t a=R(3)._u32[0],block=R(4)._u32[0],p=R(5)._u32[0];
    if(word(ctx,a+60)==word(ctx,p))return;
    put_word(ctx,a+60,word(ctx,p));
    const std::uint32_t out=word(ctx,block+8),v=word(ctx,p);
    put_word(ctx,out,0x0004031Cu);put_word(ctx,out+4,v);put_word(ctx,out+8,0x0004037Cu);put_word(ctx,out+12,0);
    put_word(ctx,block+8,out+16);
}
// 0x2780 (r5 = pointer): the word, cached at A + 52; method 0x0308 with the
// halfword at the pointer | 0x200 and the one after it.
void set_2780(spu_context* ctx) {
    const std::uint32_t a=R(3)._u32[0],block=R(4)._u32[0],p=R(5)._u32[0];
    const std::uint32_t v=word(ctx,p);
    if(word(ctx,a+52)==v)return;
    put_word(ctx,a+52,v);
    const std::uint32_t out=word(ctx,block+8);
    const std::uint32_t first=(word(ctx,p,p+14)|0x01FE0200u)&0xFFFFu,second=word(ctx,p+2,p+16)&0xFFFFu;
    put_word(ctx,out,0x00080308u);put_word(ctx,out+4,first);put_word(ctx,out+8,second);
    put_word(ctx,block+8,out+12);
}
// Texture-unit setters (r3 = state, r4 = cursor block, r5 = unit u, r6 =
// value or pointer). Unit u's cached words sit at T = state + 256 + 16u,
// its methods at 0x1A00 + 32u + k.
std::uint32_t unit_method(std::uint32_t u,std::uint32_t k) {return 0x40000u|(((u&255u)<<5)+k);}
// 0x2AC0: the value, cached at T + 80, method + 6684.
void set_2ac0(spu_context* ctx) {
    const std::uint32_t block=R(4)._u32[0],u=R(5)._u32[0],v=R(6)._u32[0];
    const std::uint32_t t=R(3)._u32[0]+(u<<4)+256;
    if(word(ctx,t+80,t)==v)return;
    put_word(ctx,t+80,v);
    emit(ctx,block,{unit_method(u,6684),v});
}
// 0x2B68 (r6 = pointer to four bytes b0..b3): the word, cached at T + 88;
// method + 6664 with b0 | b1 << 8 | b3 << 12 | b2 << 16.
void set_2b68(spu_context* ctx) {
    const std::uint32_t block=R(4)._u32[0],u=R(5)._u32[0],p=R(6)._u32[0];
    const std::uint32_t t=R(3)._u32[0]+(u<<4)+256,v=word(ctx,p);
    if(word(ctx,t+88)==v)return;
    put_word(ctx,t+88,v);
    const std::uint32_t out=word(ctx,block+8);
    const std::uint8_t* q=quad(ctx,p);
    const std::uint32_t b0=q[p&15],b1=q[(p+1)&15],b2=q[(p+2)&15],b3=q[(p+3)&15];
    put_word(ctx,out,unit_method(u,6664));put_word(ctx,out+4,b0|b1<<8|b3<<12|b2<<16);
    put_word(ctx,block+8,out+8);
}
// 0x2C60 (r6 = pointer: halfword h, bytes b2, b3): the word, cached at
// T + 84; method + 6676 with (h | 0x2000) | b2 << 16 | b3 << 24.
void set_2c60(spu_context* ctx) {
    const std::uint32_t block=R(4)._u32[0],u=R(5)._u32[0],p=R(6)._u32[0];
    const std::uint32_t t=R(3)._u32[0]+(u<<4)+256,v=word(ctx,p);
    if(word(ctx,t+84)==v)return;
    put_word(ctx,t+84,v);
    const std::uint32_t out=word(ctx,block+8);
    const std::uint8_t* q=quad(ctx,p);
    const std::uint32_t h=(word(ctx,p,p+14)&0xFFFFu)|0x2000u,b2=q[(p+2)&15],b3=word(ctx,p,p+16)&0xFFu;
    put_word(ctx,out,unit_method(u,6676));put_word(ctx,out+4,h|b2<<16|b3<<24);
    put_word(ctx,block+8,out+8);
}
void set_1ff0(spu_context* ctx){set_plain(ctx,0,0,0,0x00040304u,0);}
void set_2078(spu_context* ctx){set_plain(ctx,0,4,4,0x00040A74u,0);}
void set_2108(spu_context* ctx){set_plain(ctx,8,8,8,0x00040310u,0);}
void set_2198(spu_context* ctx){set_plain(ctx,12,12,12,0x00040A70u,0);}
void set_2228(spu_context* ctx){set_plain(ctx,16,0,16,0x0004183Cu,0);}
void set_22b0(spu_context* ctx){set_plain(ctx,20,20,20,0x00040A68u,0);}
void set_2340(spu_context* ctx){set_plain(ctx,24,24,24,0x00040A6Cu,0x200u);}
void set_2560(spu_context* ctx){set_plain(ctx,32,0,32,0x00041830u,0x400u);}
void set_26e8(spu_context* ctx){set_plain(ctx,40,40,40,0x00040368u,0x1D00u);}
}
#define WKC_RENDER_SETTER(addr,fn) \
    extern "C" int wkc_native_render_set_##addr(spu_context* ctx) { \
    if(debug_watch_armed())return 0;fn(ctx);return 1;}
WKC_RENDER_SETTER(1ff0,set_1ff0) WKC_RENDER_SETTER(2078,set_2078) WKC_RENDER_SETTER(2108,set_2108)
WKC_RENDER_SETTER(2198,set_2198) WKC_RENDER_SETTER(22b0,set_22b0) WKC_RENDER_SETTER(2340,set_2340)
WKC_RENDER_SETTER(23d8,set_23d8) WKC_RENDER_SETTER(24c0,set_24c0) WKC_RENDER_SETTER(2560,set_2560)
WKC_RENDER_SETTER(25f0,set_25f0) WKC_RENDER_SETTER(26e8,set_26e8) WKC_RENDER_SETTER(2a00,set_2a00)
WKC_RENDER_SETTER(2e30,set_2e30) WKC_RENDER_SETTER(2fe0,set_2fe0) WKC_RENDER_SETTER(35d8,set_35d8)
WKC_RENDER_SETTER(36b0,set_36b0) WKC_RENDER_SETTER(2780,set_2780)
WKC_RENDER_SETTER(2ac0,set_2ac0) WKC_RENDER_SETTER(2b68,set_2b68) WKC_RENDER_SETTER(2c60,set_2c60)
#undef WKC_RENDER_SETTER

// 0x6F28 at r1 (r3 = state S, r4 = cursor block, r5 = attribute record p,
// r6 = format bits, r7 = base offset): enable vertex attribute i = byte p
// (word S + 0x250 + 4i = 1, S + 0x290 + 4i = 0) and emit, as 16 bytes at any
// alignment, SET_VERTEX_DATA_ARRAY_FORMAT (0x1740 + 4i) = (r6 & 255) << 8 |
// byte p+1 << 4 | byte p+2 and _OFFSET (0x1680 + 4i) = (base & 0x7FFFFFFF)
// + byte p+3, with the base's bit 31 as the location.
namespace {
void vertex_array(spu_context* ctx) {
    const std::uint32_t frame=R(1)._u32[0],state=R(3)._u32[0],block=R(4)._u32[0],p=R(5)._u32[0];
    const std::uint32_t bits=R(6)._u32[0]&255u,base=R(7)._u32[0];
    put_word(ctx,state+4*ls_byte(ctx,p)+0x250,1);
    put_word(ctx,state+4*ls_byte(ctx,p)+0x290,0);
    const std::uint32_t out=word(ctx,block+8);
    const std::uint32_t b0=ls_byte(ctx,p),b1=ls_byte(ctx,p+1),b2=ls_byte(ctx,p+2),b3=ls_byte(ctx,p+3);
    u128 v{};
    v=with_word(v,frame,0x40000u|(5952+4*b0));
    v=with_word(v,frame+4,bits<<8|b1<<4|b2);
    v=with_word(v,frame+8,0x40000u|(5760+4*b0));
    v=with_word(v,frame+12,((base&0x7FFFFFFFu)+b3)|(std::int32_t(base)<0?0x80000000u:0));
    const Spill spill=spill_begin(ctx,out);
    put_word(ctx,block+8,out+16);
    spill_end(ctx,spill,v);
}
}
extern "C" int wkc_native_render_set_6f28(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    vertex_array(ctx);
    return 1;
}

// 0x71B8 (r3 = state, r4 = command C, r5 = job frame F), command 5 (handler
// 0x19F0): vertex attribute arrays. After tag 5, the halfword at F+16 counts
// 4-byte records from F+20; each goes to 0x6F28 with the format bits (the
// halfword at F+18) and the base offset word C+12.
extern "C" int wkc_native_render_cmd5(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp-0x10,R(80));R(80)=R(5);store(ctx,sp-0x20,R(81));store(ctx,sp-0x50,R(84));R(81)=spu_ai(R(80),16);
    store(ctx,sp-0x60,R(85));store(ctx,sp-0x70,R(86));R(86)=R(3);store(ctx,sp-0x30,R(82));R(3)=R(80);
    store(ctx,sp+0x10,R(0));store(ctx,sp-0x40,R(83));store(ctx,sp-0x90,R(1));
    R(1)=spu_ai(R(1),-144);
    const std::uint32_t cmd=R(4)._u32[0];
    const u128 base_q=load(ctx,cmd+12);
    wait_tags(ctx,32);
    R(85)=spu_rotqby(base_q,spu_ai(R(4),12));
    R(84)=spu_a(R(3),spu_il(4124));                   // 0x9B0
    const std::uint32_t f=R(81)._u32[0]-16;
    if(word(ctx,f+16,14)&0xFFFFu) {                  // rotqbyi 14: the halfword at the quad's start
        R(80)=spu_ai(R(80),20);R(82)=u128{};R(83)=spu_ila(0xFFFF);
        do {
            const u128 bits=spu_and(R(83),spu_rotqby(load(ctx,f+16),spu_ai(R(81),16)));
            R(3)=R(86);R(4)=R(84);R(5)=R(80);R(6)=bits;R(7)=R(85);
            R(82)=spu_ai(R(82),1);R(80)=spu_ai(R(80),4);
            R(0)=spu_link(0x7280);vertex_array(ctx);
        } while((word(ctx,f+16,f+30)&0xFFFFu)>R(82)._u32[0]);
    }
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),144);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);
    R(84)=load(ctx,sp-0x50);R(85)=load(ctx,sp-0x60);R(86)=load(ctx,sp-0x70);
    return 1;
}

// 0x9090 (r3 = state, r4 = command C), command 18 (handler 0x1B90): set the
// fragment program. With SS = state + 720, after tag 7: when the program
// address word C+16 differs from word 2 of the quad at SS + 0x17B0, store
// it there (word 3 cleared), set the dirty words SS + 13260 and SS + 13264,
// GET the program (word C+20 bytes) to SS + 7104 and its block (word C+28
// bytes from word C+24) to SS + 12224 (tag 7), and note the program size at
// SS + 13248. Word slots follow the stack pointer, as compiled. A size over
// 4 KB / 1 KB or a misaligned transfer stops the SPU: the compiled routine
// runs those.
extern "C" int wkc_native_render_cmd18(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0],cmd=R(4)._u32[0],ss=R(3)._u32[0]+720;
    const std::uint32_t program=word(ctx,cmd+16,cmd);
    {
        const std::uint32_t size=word(ctx,cmd+20),block_size=word(ctx,cmd+28),block_ea=word(ctx,cmd+24);
        if(size>4096u||block_size>1024u||(size&15)||((ss+7104)&15)||(program&15)||
           (block_size&15)||(block_ea&15)||((ss+12224)&15))return 0;
    }
    store(ctx,sp-0x10,R(126));store(ctx,sp+0x10,R(0));store(ctx,sp-0x30,R(1));
    R(126)=spu_sf(spu_ila(0x90C8),spu_link(0x90C8));
    R(1)=spu_ai(R(1),-48);
    const std::uint32_t f=sp-48;
    wait_tags(ctx,128);
    if(word(ctx,ss+0x17B0,8)!=program) {
        const u128 q17b0=load(ctx,ss+0x17B0),q60=load(ctx,ss+13260);
        const u128 flagged=with_word(q60,f+12,1);
        const u128 noted=with_word(with_word(q17b0,f+8,program),f+12,0);
        store(ctx,ss+13260,flagged);
        const u128 q64=load(ctx,ss+13264);
        store(ctx,ss+0x17B0,noted);
        store(ctx,ss+13264,with_word(q64,f+13264,1));
        dma(ctx,ss+7104,program,word(ctx,cmd+20),7,64);
        dma(ctx,ss+12224,word(ctx,cmd+24),word(ctx,cmd+28),7,64);
        store(ctx,ss+13248,with_word(load(ctx,ss+13248),f+13264,word(ctx,cmd+20)));
    }
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),48);R(126)=load(ctx,sp-0x10);
    return 1;
}

// 0x92B8 (r3 = state, r4 = command C), command 16 (handler 0x1B70): set the
// vertex program. With SS = state + 720, after tag 7: when word C+16
// differs from word 1 of the quad at SS + 0x17B0, store it there, set the
// dirty word SS + 13256 and the dirty bytes SS + 0xA60 and SS + 0x800, GET
// word C+28 bytes from word C+24 to SS + 11200 (tag 7) and note word C+20 at
// SS + 13252. A leaf: slots follow the stack pointer, as compiled.
extern "C" int wkc_native_render_cmd16(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t f=R(1)._u32[0],cmd=R(4)._u32[0],ss=R(3)._u32[0]+720;
    {
        const std::uint32_t ea=word(ctx,cmd+24),size=word(ctx,cmd+28);
        if(size>16384u||(size&15)||(ea&15)||((ss+11200)&15))return 0;
    }
    wait_tags(ctx,128);
    const std::uint32_t program=word(ctx,cmd+16,cmd);
    if(word(ctx,ss+0x17B0,4)==program)return 1;
    const u128 q17b0=load(ctx,ss+0x17B0),q56=load(ctx,ss+13256),qa60=load(ctx,ss+0xA60),q800=load(ctx,ss+0x800);
    store(ctx,ss+0x17B0,with_word(q17b0,f+4,program));
    store(ctx,ss+13256,with_word(q56,f+13256,1));
    u128 a=qa60,b=q800;
    {   // byte 3 of r11 = 1 into the stack pointer's byte slot
        std::uint8_t bytes[16];
        for(unsigned k=0;k<16;++k)bytes[k]=std::uint8_t(byte_of(a,k));
        bytes[f&15]=1;std::memcpy(quad(ctx,ss+0xA60),bytes,16);
        for(unsigned k=0;k<16;++k)bytes[k]=std::uint8_t(byte_of(b,k));
        bytes[f&15]=1;std::memcpy(quad(ctx,ss+0x800),bytes,16);
    }
    dma(ctx,ss+11200,word(ctx,cmd+24),word(ctx,cmd+28),7,64);
    store(ctx,ss+13252,with_word(load(ctx,ss+13252),f+4,word(ctx,cmd+20)));
    return 1;
}

// 0x3D98 (r3 = state, r4 = command, r5 = job frame F), command 1 (handler
// 0x1950, also the tail of command 2): after tag 5, the halfword at F+16 is
// a mask of flags and entry (halfword at F+18) of the halfword table at
// F + 2064 their values; flag k set sends bit k of the value to 0x1FF0,
// 0x2078, 0x2108, 0x2198, 0x2228 or 0x22B0. A nonzero count (halfword at
// F+22) of further state records goes on in the compiled loop at 0x3E88,
// which dispatches through a table; the registers are those it expects.
extern "C" int wkc_native_render_cmd1(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0],link=R(0)._u32[0];
    store(ctx,sp-0x70,R(126));R(126)=spu_link(0x3DA8);
    store(ctx,sp+0x10,R(0));store(ctx,sp-0x10,R(80));R(80)=R(5);store(ctx,sp-0x20,R(81));
    R(126)=spu_sf(spu_ila(0x3DA8),R(126));
    store(ctx,sp-0x40,R(83));R(83)=R(3);store(ctx,sp-0x50,R(84));R(3)=spu_ai(R(5),16);
    store(ctx,sp-0x60,R(85));store(ctx,sp-0x30,R(82));store(ctx,sp-0x90,R(1));
    R(1)=spu_ai(R(1),-144);
    R(84)=R(3);                                        // 0x46D0 is an identity stub
    R(85)=spu_a(R(80),spu_il(2064));
    R(80)=spu_a(R(80),spu_il(4124));                  // 0x9B0
    wait_tags(ctx,32);
    const std::uint32_t f=R(84)._u32[0]-16;
    R(81)=spu_rotqby(load(ctx,f+16),spu_ai(R(84),14));
    const std::uint32_t mask=R(81)._u32[0];
    if(mask&0xFFFFu) {
        const std::uint32_t index=word(ctx,f+18,f+32)&0xFFFFu,at=index+R(85)._u32[0];
        const u128 values=spu_rotqby(load(ctx,at),spu_ai(spu_a(spu_il(std::int32_t(index)),R(85)),14));
        R(82)=spu_and(values,spu_ila(0xFFFF));
        const std::uint32_t v=R(82)._u32[0];
        struct {std::uint32_t flag;void (*setter)(spu_context*);std::uint32_t link;} const flags[]={
            {1,set_1ff0,0x4078},{2,set_2078,0x4060},{4,set_2108,0x4040},
            {8,set_2198,0x4020},{16,set_2228,0x40B8},{32,set_22b0,0x4098}};
        for(unsigned k=0;k<6;++k) {
            if(!(mask&flags[k].flag))continue;
            R(3)=spu_ai(R(83),120);R(4)=R(80);R(5)=u128{};R(5)._u32[0]=(v>>k)&1u;
            R(0)=spu_link(flags[k].link);flags[k].setter(ctx);
        }
    }
    if(word(ctx,f+22,f+36)&0xFFFFu) {                 // state records: the compiled loop
        call_compiled(ctx,0x3E88,link);
        return 1;
    }
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),144);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);
    R(84)=load(ctx,sp-0x50);R(85)=load(ctx,sp-0x60);R(126)=load(ctx,sp-0x70);
    return 1;
}

// 0x6208 (r3 = state, r4 = command C, r5 = job frame), command 19 (handler
// 0x1BB0): upload the command's payload as transform constants from slot
// word C+8. The header's size (C+0, low halfword) gives its words from
// C+16; they go out 32 at a time with SET_TRANSFORM_CONSTANT_LOAD (the
// second 16 words after the cursor is read again, as compiled), then the
// remainder in one shorter load, 16 bytes per cursor step (as 0x53C8).
extern "C" int wkc_native_render_cmd19(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0],cmd=R(4)._u32[0];
    store(ctx,sp-0x20,R(81));R(81)=spu_ai(R(4),16);store(ctx,sp-0x30,R(82));R(82)=spu_il(8);
    store(ctx,sp-0x10,R(80));store(ctx,sp-0x40,R(83));store(ctx,sp+0x10,R(0));store(ctx,sp-0x60,R(1));
    R(1)=spu_ai(R(1),-96);
    const std::uint32_t header=word(ctx,cmd,cmd+16),slot=word(ctx,cmd+8);
    const std::uint32_t words=((header&0xFFFFu)>>4)<<2,chunks=words>>5,rest=words&31;
    const std::uint32_t cursor=R(5)._u32[0]+4124+8;   // 0x9B0
    std::uint32_t source=cmd+16;
    if(chunks) {
        std::uint32_t out=word(ctx,cursor);
        for(std::uint32_t c=0;c<chunks;++c,source+=128) {
            put_word(ctx,out,0x00841EFCu);put_word(ctx,out+4,slot+8*c);
            for(unsigned k=0;k<64;k+=4)put_word(ctx,out+8+k,word(ctx,source+k));
            const std::uint32_t half=word(ctx,cursor)+72;
            for(unsigned k=0;k<64;k+=4)put_word(ctx,half+k,word(ctx,source+64+k));
            out=word(ctx,cursor)+136;put_word(ctx,cursor,out);
        }
    }
    if(rest) {
        const std::uint32_t out=word(ctx,cursor);
        put_word(ctx,out,(rest+1)<<18|0x1EFCu);put_word(ctx,out+4,slot+8*chunks);
        put_word(ctx,cursor,out+8);
        emit_rows(ctx,cursor,out+8,source,rest>>2);
    }
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),96);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);
    return 1;
}

// 0x4378 (r3 = state S, r4 = command C, r5 = job frame F), command 13
// (handler 0x1B10): bind texture unit u = word C+16. Unless unit u's cached
// words (at S + 128 + 8u + 80/84) already hold the offset word C+12 or the
// word C+8, it stores both, notes the offset (bit 31 = location) and its
// location in F's texture descriptor at F+16.., and emits the unit's
// methods 0x1A00 + 32u (offset, format), 0x1A18 + 32u, 0x1840 + 4u and
// 0x1A10 + 32u from that descriptor, then 0x1A0C + 32u (0x80060000, the
// tail 0x2D50 with its fixed arguments). Waits for tag 5 twice, as compiled.
extern "C" int wkc_native_render_cmd13(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp-0x20,R(81));R(81)=R(4);store(ctx,sp-0x10,R(80));R(80)=R(5);
    store(ctx,sp-0x30,R(82));R(82)=R(3);store(ctx,sp+0x10,R(0));store(ctx,sp-0x50,R(1));
    R(1)=spu_ai(R(1),-80);
    const std::uint32_t state=R(82)._u32[0],cmd=R(81)._u32[0],f=R(80)._u32[0],block=f+4124;  // 0x9B0
    const std::uint32_t unit0=word(ctx,cmd+16,cmd);
    wait_tags(ctx,32);
    const std::uint32_t offset=word(ctx,cmd+12),t=state+(unit0<<3)+128;
    auto finish=[&] {
        R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),80);
        R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);
    };
    if(word(ctx,t+80,t)==offset||word(ctx,t+84)==word(ctx,cmd+8)){finish();return 1;}
    put_word(ctx,t+80,offset);
    const std::uint32_t location=std::int32_t(offset)<0?1u:0u,address=offset&0x7FFFFFFFu;
    put_word(ctx,t+84,word(ctx,cmd+8));
    wait_tags(ctx,32);
    put_word(ctx,f+36,address);
    quad(ctx,f+30)[(f+30)&15]=std::uint8_t(location);
    const std::uint32_t unit=word(ctx,cmd+16,cmd)&255u,out=word(ctx,block+8);
    const std::uint8_t* d=quad(ctx,f+16);
    const std::uint32_t b16=d[0],b17=d[(f+1)&15],b18=d[(f+2)&15],b19=d[(f+3)&15];
    const std::uint32_t h24=word(ctx,f+24,f+38),h26=word(ctx,f+26,f+40)&0xFFFFu,h28=word(ctx,f+28,f+42);
    const std::uint32_t w32=word(ctx,f+32,f+16),w20=word(ctx,f+20);
    const std::uint32_t format=((location+1)|8u)|b16<<8|b19<<2|b18<<4|b17<<16;
    put_word(ctx,out,0x00080000u|(6656+(unit<<5)));put_word(ctx,out+4,address);put_word(ctx,out+8,format);
    put_word(ctx,block+8,out+12);
    put_word(ctx,out+12,0x40000u|(6680+(unit<<5)));put_word(ctx,out+16,h24<<16|h26);
    put_word(ctx,block+8,out+20);
    put_word(ctx,out+20,0x40000u|(6208+(unit<<2)));put_word(ctx,out+24,h28<<20|w32);
    put_word(ctx,block+8,out+28);
    put_word(ctx,out+28,0x40000u|(6672+(unit<<5)));put_word(ctx,out+32,w20);
    put_word(ctx,block+8,out+36);
    const std::uint32_t unit2=word(ctx,cmd+16,cmd)&255u;
    finish();
    {   // 0x2D50 with r6 = 1, r7 = 0, r8 = 3072, r9 = 0
        const std::uint32_t at=word(ctx,block+8);
        put_word(ctx,at,0x40000u|(6668+(unit2<<5)));put_word(ctx,at+4,0x80060000u);
        put_word(ctx,block+8,at+8);
    }
    return 1;
}

// 0x3110 (r3 = state, r4 = command C, r5 = job frame), command 15 (handler
// 0x1B50): texture unit word C+8. The word at C+16 goes to 0x2AC0; bytes
// C+24..27 (a local) to 0x2B68; the halfword at C+20 and bytes C+22, C+23
// (a local) to 0x2C60.
extern "C" int wkc_native_render_cmd15(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp+0x10,R(0));store(ctx,sp-0x10,R(80));R(80)=R(4);store(ctx,sp-0x40,R(83));R(83)=spu_il(8);
    store(ctx,sp-0x20,R(81));R(81)=spu_ai(R(80),16);store(ctx,sp-0x30,R(82));store(ctx,sp-0x50,R(84));
    store(ctx,sp-0x60,R(85));R(85)=R(3);store(ctx,sp-0x70,R(86));R(3)=R(5);store(ctx,sp-0x80,R(87));
    store(ctx,sp-0xC0,R(1));R(1)=spu_ai(R(1),-192);
    R(87)=spu_cbd(R(1),3);R(86)=spu_cbd(R(1),2);
    R(84)=spu_a(R(3),spu_il(4124));                   // 0x9B0
    const std::uint32_t cmd=R(80)._u32[0],f=R(1)._u32[0];
    R(82)=spu_rotqby(load(ctx,cmd+8),spu_ai(R(80),8));
    auto call=[&](void (*setter)(spu_context*),std::uint32_t link,const u128& r6) {
        R(3)=R(85);R(4)=R(84);R(5)=R(82);R(6)=r6;R(0)=spu_link(link);setter(ctx);
    };
    call(set_2ac0,0x3198,spu_rotqby(load(ctx,cmd+16),R(80)));
    {   // bytes C+24..27 to f + 32
        std::uint8_t* q=quad(ctx,f+0x20);
        const std::uint32_t b24=ls_byte(ctx,cmd+24),b27=ls_byte(ctx,cmd+27),b25=ls_byte(ctx,cmd+25),b26=ls_byte(ctx,cmd+26);
        q[(f+3)&15]=std::uint8_t(b27);q[f&15]=std::uint8_t(b24);q[(f+1)&15]=std::uint8_t(b25);q[(f+2)&15]=std::uint8_t(b26);
    }
    call(set_2b68,0x3210,spu_ai(R(1),32));
    {   // the halfword at C+20 and bytes C+22, C+23 to f + 48
        const std::uint32_t b22=ls_byte(ctx,cmd+22),b23=ls_byte(ctx,cmd+23),h20=word(ctx,cmd+20,cmd+34)&0xFFFFu;
        R(80)=spu_ai(R(80),34);
        std::uint8_t* q=quad(ctx,f+0x30);
        q[(f+2)&15]=std::uint8_t(b22);q[(f+3)&15]=std::uint8_t(b23);
        q[f&14]=std::uint8_t(h20>>8);q[(f&14)+1]=std::uint8_t(h20);
    }
    call(set_2c60,0x3270,spu_ai(R(1),48));
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),192);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);
    R(84)=load(ctx,sp-0x50);R(85)=load(ctx,sp-0x60);R(86)=load(ctx,sp-0x70);R(87)=load(ctx,sp-0x80);
    return 1;
}

// 0x32A0 (r3 = state, r4 = command C, r5 = job frame), command 14 (handler
// 0x1B30): set render state from the command. Bits 7..4 of byte C+16 go to
// 0x2228, 0x2078, 0x2198 and 0x26E8; byte C+17 and the halfword at C+18 (as
// two halfwords in a local) to 0x2780; the halfword at C+20 to 0x2A00; and
// entry (halfword at C+24) of the 6-byte table at LS 0xD480 to 0x2E30
// (bytes 2..5) and 0x2FE0 (bytes 0..1), again through locals.
extern "C" int wkc_native_render_cmd14(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp-0x30,R(82));store(ctx,sp-0x80,R(126));
    R(82)=spu_ila(0x32B8);R(126)=spu_link(0x32B8);
    store(ctx,sp-0x10,R(80));R(80)=R(4);store(ctx,sp+0x10,R(0));store(ctx,sp-0x20,R(81));
    R(126)=spu_sf(R(82),R(126));
    store(ctx,sp-0x40,R(83));R(83)=spu_ai(R(3),120);store(ctx,sp-0x50,R(84));R(3)=R(5);
    store(ctx,sp-0x60,R(85));R(81)=spu_ai(R(80),13);store(ctx,sp-0x70,R(86));R(85)=spu_ai(R(80),16);
    store(ctx,sp-0xE0,R(1));R(1)=spu_ai(R(1),-224);
    R(86)=spu_il(4);R(84)=spu_chd(R(1),0);
    R(3)=spu_a(R(3),spu_il(4124));                    // 0x9B0
    R(82)=R(3);
    const std::uint32_t cmd=R(80)._u32[0],f=R(1)._u32[0];
    auto call=[&](void (*setter)(spu_context*),std::uint32_t link,std::uint32_t value) {
        R(3)=R(83);R(4)=R(82);R(5)=u128{};R(5)._u32[0]=value;R(0)=spu_link(link);setter(ctx);
    };
    auto bit=[&](unsigned b){return (word(ctx,cmd+16,cmd+13)>>b)&1u;};
    call(set_2228,0x3340,bit(7));
    call(set_2078,0x3370,bit(6));
    call(set_2198,0x33A0,bit(5));
    call(set_26e8,0x33D0,bit(4));
    {   // byte C+17 and the halfword at C+18, as two halfwords at f + 64
        const std::uint8_t* c=quad(ctx,cmd+16);
        const std::uint32_t b17=c[(cmd+33)&15],h18=word(ctx,cmd+16,cmd+32)&0xFFFFu;
        std::uint8_t* q=quad(ctx,f+64);
        q[f&14]=0;q[(f&14)+1]=std::uint8_t(b17);
        q[(f+2)&14]=std::uint8_t(h18>>8);q[((f+2)&14)+1]=std::uint8_t(h18);
    }
    R(3)=R(83);R(4)=R(82);R(5)=spu_ai(R(1),64);R(0)=spu_link(0x3410);set_2780(ctx);
    {
        const std::uint32_t h20=word(ctx,cmd+20,cmd+34)&0xFFFFu;
        R(80)=spu_ai(R(80),38);
        put_half(ctx,f+32,h20);
    }
    R(3)=R(83);R(4)=R(82);R(5)=spu_ai(R(1),32);R(0)=spu_link(0x3440);set_2a00(ctx);
    {   // the table entry's bytes into the locals at f + 48 and f + 80
        const std::uint32_t index=word(ctx,cmd+24,cmd+38)&0xFFFFu;
        const std::uint32_t t=0xD480u+R(126)._u32[0]+index*6;
        std::uint32_t b[6];
        for(unsigned k=0;k<6;++k)b[k]=ls_byte(ctx,t+k);
        std::uint8_t* low=quad(ctx,f+0x30);
        low[f&15]=std::uint8_t(b[0]);low[(f+1)&15]=std::uint8_t(b[1]);
        std::uint8_t* high=quad(ctx,f+0x50);
        for(unsigned k=0;k<4;++k)high[(f+k)&15]=std::uint8_t(b[2+k]);
    }
    R(3)=R(83);R(4)=R(82);R(5)=spu_ai(R(1),80);R(0)=spu_link(0x3500);set_2e30(ctx);
    R(3)=R(83);R(4)=R(82);R(5)=spu_ai(R(1),48);R(0)=spu_link(0x3510);set_2fe0(ctx);
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),224);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);
    R(84)=load(ctx,sp-0x50);R(85)=load(ctx,sp-0x60);R(86)=load(ctx,sp-0x70);R(126)=load(ctx,sp-0x80);
    return 1;
}

// 0x3788 (r3 = state, r4 = command, r5 = job frame), command 4 (handler
// 0x19D0): pop the render-state record that command 2 pushed. The count at
// state + 14000 drops by one and the record E = state + 13952 + 88 * count
// feeds every setter, in the compiled order, from E + 56..E + 142.
extern "C" int wkc_native_render_cmd4(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp+0x10,R(0));store(ctx,sp-0x10,R(80));R(80)=R(3);store(ctx,sp-0x20,R(81));R(3)=R(5);
    store(ctx,sp-0x30,R(82));R(81)=spu_ai(R(80),120);store(ctx,sp-0x40,R(83));store(ctx,sp-0x70,R(1));
    R(1)=spu_ai(R(1),-112);
    R(3)=spu_a(R(3),spu_il(4124));                    // 0x9B0
    R(82)=R(3);
    {   // count - 1, and E, computed lane for lane as compiled
        const u128 at=spu_a(R(80),spu_il(14000)),q=load(ctx,at._u32[0]);
        const u128 count=spu_ai(spu_rotqby(q,at),-1);
        put_word(ctx,at._u32[0],count._u32[0]);
        const u128 offset=spu_a(spu_a(spu_mpyh(count,spu_il(88)),spu_mpyui(count,88)),spu_il(13952));
        R(80)=spu_a(R(80),offset);
    }
    const std::uint32_t e=R(80)._u32[0],frame=R(1)._u32[0];
    R(83)=spu_ai(R(80),56);
    auto call=[&](void (*setter)(spu_context*),std::uint32_t link,const u128& value) {
        R(3)=R(81);R(4)=R(82);R(5)=value;R(0)=spu_link(link);setter(ctx);
    };
    // A value: the quad at q rotated by r.
    auto value=[&](std::uint32_t q,std::uint32_t r){return spu_rotqbyi(load(ctx,q),int(r&15));};
    call(set_1ff0,0x3828,value(e+56,e+56));
    call(set_2078,0x3840,value(e+56,e+60));
    call(set_2340,0x3858,value(e+80,e+80));
    call(set_2108,0x3870,value(e+64,e+64));
    call(set_23d8,0x389C,value(e+84,e+84));
    call(set_2198,0x38C8,value(e+68,e+68));
    call(set_2228,0x38E0,value(e+72,e+56));
    call(set_2560,0x38F4,value(e+88,e+56));
    call(set_25f0,0x391C,value(e+92,e+92));
    call(set_22b0,0x3948,value(e+76,e+76));
    call(set_26e8,0x3960,value(e+96,e+96));
    call(set_35d8,0x3970,spu_ai(R(80),104));
    call(set_2e30,0x3980,spu_ai(R(80),112));
    call(set_2fe0,0x3990,spu_ai(R(80),106));
    call(set_36b0,0x39A0,spu_ai(R(80),116));
    put_half(ctx,frame+32,word(ctx,e+100)&0xFFFFu);  // the halfword at E + 102, for 0x2A00
    call(set_2a00,0x39D4,spu_ai(R(1),32));
    R(80)=spu_ai(R(80),142);
    call(set_24c0,0x3A00,spu_and(spu_ila(0xFFFF),value(e+128,e+142)));
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),112);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);
    return 1;
}

// The output flush, 0xC40 (r3 = B = job frame + 4116, r4 = 0), reached from
// 0xFF0 when space runs out, from 0xE50 before index data and from the
// interpreter loop. B holds: +0 the output ring (as 0x7B0's), +4 the
// reservation size, +8.. the cursor block (+8 start, +12 limit, +16 cursor,
// +20 callback), +24/+28 two LS buffers, +32 which one is in use, +36 the
// main-memory address of the current buffer, +40 the previous one.
// - pad the output to 16 bytes and reserve 16 more (0xCCE0, zero words);
// - 0x9C0: wait for tag 6, commit the used bytes to the ring (0x30), PUT them
//   to +36 (tag 6, 0x22), note +36 in +40 and switch buffers (+32);
// - 0x7C0: reserve the next buffer in the ring (0x5C0) and point the cursor
//   block at the other LS buffer;
// - if the new buffer does not follow the old one, PUT a JUMP to its offset
//   (built in a 16-byte block on the stack, 0xCC20 + 0xCCE0) over the 16
//   reserved bytes, and wait for tag 6.
// Cases that would call the cursor block's callback (no room for the padding)
// or stop the SPU (a misaligned cursor, buffer or address, or more than 16 KB)
// run the compiled routine; it writes nothing before those tests.
namespace {
// 0xCCE0 at r1 (r3 = cursor block, r4 = n, r0 = link) on a block with room:
// n zero words at the cursor, which advances.
void pad_words(spu_context* ctx) {
    const std::uint32_t sp=R(1)._u32[0],block=R(3)._u32[0];
    store(ctx,sp-0x50,R(84));R(84)=spu_il(8);store(ctx,sp-0x30,R(82));R(82)=spu_ai(R(3),8);
    const std::uint32_t cursor=word(ctx,block+8);
    store(ctx,sp-0x40,R(83));R(83)=spu_shli(R(4),2);store(ctx,sp-0x10,R(80));store(ctx,sp-0x20,R(81));
    R(80)=R(4);R(81)=R(3);store(ctx,sp+0x10,R(0));store(ctx,sp-0x70,R(1));
    const std::uint32_t n=R(4)._u32[0];
    for(std::uint32_t k=0;k<n;++k)put_word(ctx,cursor+4*k,0);
    put_word(ctx,block+8,cursor+R(83)._u32[0]);
    R(0)=load(ctx,sp+0x10);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);R(84)=load(ctx,sp-0x50);
}
// 0xCC20 at r1 (r3 = cursor block, r4 = offset, r0 = link) on a block with
// room: one JUMP word (0x20000000 | offset) at the cursor.
void jump_word(spu_context* ctx) {
    const std::uint32_t sp=R(1)._u32[0],block=R(3)._u32[0];
    store(ctx,sp-0x30,R(82));R(82)=spu_il(8);store(ctx,sp-0x20,R(81));R(81)=spu_ai(R(3),8);
    const std::uint32_t cursor=word(ctx,block+8);
    store(ctx,sp-0x10,R(80));R(80)=R(3);store(ctx,sp-0x40,R(83));R(83)=R(4);
    store(ctx,sp+0x10,R(0));store(ctx,sp-0x60,R(1));
    put_word(ctx,cursor,R(83)._u32[0]|0x20000000u);put_word(ctx,block+8,cursor+4);
    R(0)=load(ctx,sp+0x10);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);
}
void halt_at(spu_context* ctx,unsigned pc) {
    std::fprintf(stderr,"[spu] HALT-ASSERT heqi pc=0x%05X img=%d\n",pc,ctx->image_id);
    ctx->status=SPU_STATUS_STOPPED_BY_HALT;spu_halt(ctx);
}
// 0x9C0 at r1 (r3 = B, r0 = link). False when the SPU stopped.
bool flush_put(spu_context* ctx) {
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp-0x10,R(80));store(ctx,sp-0x20,R(81));R(81)=R(3);store(ctx,sp-0x30,R(82));R(82)=spu_ai(R(3),8);
    store(ctx,sp-0x40,R(83));R(83)=spu_il(8);store(ctx,sp-0x50,R(126));
    R(126)=spu_sf(spu_ila(0x9F0),spu_link(0x9F0));
    store(ctx,sp+0x10,R(0));store(ctx,sp-0x70,R(1));R(1)=spu_ai(R(1),-112);
    wait_tags(ctx,64);
    const std::uint32_t b=R(81)._u32[0];
    R(80)=spu_sf(spu_rotqby(load(ctx,b+8),R(82)),spu_rotqby(load(ctx,b+16),R(81)));
    // The caller has padded the output to 16 bytes and checked the limit.
    R(80)=spu_andi(spu_ai(R(80),15),-16);
    R(4)=R(80);R(3)=spu_rotqby(load(ctx,b),R(81));
    ring_commit(ctx);                                 // 0x30
    const std::uint32_t start=word(ctx,b+8),ea=word(ctx,b+36),size=R(80)._u32[0];
    if((start&15)||(ea&15)||size>16384u){halt_at(ctx,0xAF4);return false;}
    dma(ctx,start,ea,size,6,34);
    put_word(ctx,b+40,word(ctx,b+36));
    put_word(ctx,b+32,word(ctx,b+32,b)==0?1u:0u);
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),112);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);R(83)=load(ctx,sp-0x40);R(126)=load(ctx,sp-0x50);
    return true;
}
// 0x7C0 at r1 (r3 = B, r0 = link). False when the SPU stopped.
bool next_buffer(spu_context* ctx) {
    const std::uint32_t sp=R(1)._u32[0];
    store(ctx,sp-0x30,R(82));R(82)=spu_il(4);
    const std::uint32_t b=R(3)._u32[0];
    const u128 q0=load(ctx,b);store(ctx,sp-0x20,R(81));R(81)=spu_ai(R(3),4);
    const u128 q4=load(ctx,b+4);store(ctx,sp-0x10,R(80));R(80)=R(3);store(ctx,sp+0x10,R(0));
    R(3)=spu_rotqby(q0,R(3));store(ctx,sp-0x50,R(1));R(1)=spu_ai(R(1),-80);R(4)=spu_rotqby(q4,R(81));
    R(0)=spu_link(0x810);
    if(!reserve(ctx))return false;                    // 0x5C0
    const std::uint32_t address=R(3)._u32[0];
    const u128 q36=load(ctx,b+36),q8=load(ctx,b+8);
    store(ctx,b+36,with_word(q36,b+4,address));
    const std::uint32_t in_use=word(ctx,b+32,b),at=b+4*in_use+24;
    const std::uint32_t buffer=word(ctx,at);
    store(ctx,b+8,with_word(q8,b+8,buffer));
    put_word(ctx,b+12,buffer+word(ctx,b+4));
    put_word(ctx,b+16,buffer);put_word(ctx,b+20,0);
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),80);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);
    return true;
}
}

extern "C" int wkc_native_render_flush(spu_context* ctx) {
    if(debug_watch_armed())return 0;
    if(R(4)._u32[0]&0xFFu)return 0;                   // the other entry (0xE1C)
    const std::uint32_t sp=R(1)._u32[0],b=R(3)._u32[0];
    {   // Tests the compiled routine makes later, on values nothing before them changes.
        const std::uint32_t start=word(ctx,b+8),limit=word(ctx,b+12),cursor=word(ctx,b+16,b);
        const std::uint32_t used=cursor-start;
        if(used&3)return 0;
        const std::uint32_t pad=(used&15)?4-((used&15)>>2):0,padded=cursor+4*pad;
        if((pad&&padded>limit)||padded+16>limit)return 0;
        const std::uint32_t size=(padded+16-start+15)&~15u;
        if((start&15)||(word(ctx,b+36)&15)||size>16384u)return 0;
        if(word(ctx,word(ctx,b)+20)&15)return 0;
    }
    R(2)=spu_ceqbi(R(4),0);store(ctx,sp-0x40,R(83));R(83)=R(3);store(ctx,sp+0x10,R(0));R(4)=spu_xsbh(R(2));
    store(ctx,sp-0x10,R(80));store(ctx,sp-0x20,R(81));store(ctx,sp-0x30,R(82));
    store(ctx,sp-0x50,R(84));store(ctx,sp-0x60,R(85));store(ctx,sp-0xD0,R(1));
    R(1)=spu_ai(R(1),-208);
    const std::uint32_t frame=sp-208;
    R(5)=spu_ai(R(83),8);R(80)=R(5);
    R(84)=spu_sf(spu_rotqby(load(ctx,b+8),R(5)),spu_rotqby(load(ctx,b+16),R(83)));
    if(R(84)._u32[0]&15) {                            // 0xE28: pad to 16 bytes
        R(3)=R(5);R(4)=spu_sfi(spu_rotmi(spu_andi(R(84),15),-2),4);R(0)=spu_link(0xE38);
        pad_words(ctx);
    }
    R(81)=spu_il(36);R(3)=R(80);R(82)=spu_ai(R(83),36);
    R(85)=spu_rotqby(load(ctx,b+36),R(82));
    R(4)=spu_il(4);R(0)=spu_link(0xCD0);
    pad_words(ctx);                                   // 16 bytes for a JUMP
    {
        const u128 cursor=spu_rotqby(load(ctx,b+16),R(83)),start=spu_rotqby(load(ctx,b+8),spu_ai(R(83),8));
        R(80)=spu_a(spu_sf(start,cursor),spu_rotqby(load(ctx,b+36),R(82)));
    }
    R(3)=R(83);R(0)=spu_link(0xD08);
    if(!flush_put(ctx))return 1;
    R(3)=R(83);R(0)=spu_link(0xD10);
    if(!next_buffer(ctx))return 1;
    R(4)=spu_rotqby(load(ctx,b+36),R(82));
    if(R(4)._u32[0]!=R(80)._u32[0]) {                 // not contiguous: JUMP to the new buffer
        R(80)=spu_ai(R(1),48);
        u128 local=load(ctx,frame+0x20);
        local=with_word(local,frame,R(80)._u32[0]);local=with_word(local,frame+4,frame+112);
        const u128 ring=spu_rotqby(load(ctx,b),R(83));
        local=with_word(local,frame+8,R(80)._u32[0]);local=with_word(local,frame+12,0);
        store(ctx,frame+0x20,local);
        R(3)=ls_offset(ctx,ring,R(4));                // 0xB0
        R(4)=R(3);R(3)=spu_ai(R(1),32);R(0)=spu_link(0xD70);
        jump_word(ctx);
        R(3)=spu_ai(R(1),32);R(4)=spu_il(4);R(0)=spu_link(0xD80);
        pad_words(ctx);
        const std::uint32_t ea=spu_a(spu_andi(spu_ai(R(84),15),-16),R(85))._u32[0];
        wait_tags(ctx,64);
        if(ea&15){halt_at(ctx,0xDB8);return 1;}
        dma(ctx,R(80)._u32[0],ea,16,6,34);
        wait_tags(ctx,64);
    }
    R(0)=load(ctx,sp+0x10);R(1)=spu_ai(R(1),208);
    R(80)=load(ctx,sp-0x10);R(81)=load(ctx,sp-0x20);R(82)=load(ctx,sp-0x30);
    R(83)=load(ctx,sp-0x40);R(84)=load(ctx,sp-0x50);R(85)=load(ctx,sp-0x60);
    return 1;
}

// WKC_NATIVE_RENDER_VERIFY=1: run each installed routine's compiled code and
// its C++ on the same state and compare local store, the link, the stack
// pointer and the callee-saved registers. The C++ rerun's DMA writes are
// hidden from the per-transfer hook (a tag wait may complete transfers the
// compiled run already reported); a plain replay checks the C++ transfers.
// Main memory the compiled run read is put back before the rerun, newest
// read first, so a routine that reads, changes and writes back a record sees
// the same input twice.
extern "C" void (*g_spu_put_trace_hook)(uint32_t,uint32_t,int,uint32_t,const uint8_t*);
extern "C" void (*g_spu_get_trace_hook)(uint32_t,uint32_t,int,uint32_t,const uint8_t*);
extern "C" uint8_t* vm_base;
namespace {
struct GetRecord {std::uint32_t ea;std::vector<std::uint8_t> bytes;};
thread_local std::vector<std::vector<GetRecord>*> recorders;   // levels in their compiled run
void (*previous_get_hook)(uint32_t,uint32_t,int,uint32_t,const uint8_t*)=nullptr;
void record_get(uint32_t ea,uint32_t size,int image,uint32_t pc,const uint8_t* bytes) {
    for(auto* r:recorders)r->push_back({ea,std::vector<std::uint8_t>(bytes,bytes+size)});
    if(previous_get_hook)previous_get_hook(ea,size,image,pc,bytes);
}
struct VerifyStats {
    unsigned long long calls=0,mismatched=0;
    ~VerifyStats() {if(calls)std::fprintf(stderr,"[native-render-verify] calls=%llu mismatched=%llu\n",calls,mismatched);}
} verify_stats;
}
extern "C" int wkc_native_render_verify_enabled(void) {
    static const bool on=std::getenv("WKC_NATIVE_RENDER_VERIFY")!=nullptr;
    return on;
}
// Returns 1 when the context holds the C++ result, 2 when the C++ declined and
// it holds the compiled result (either way the routine has returned).
extern "C" int wkc_native_render_verify(spu_context* ctx,void (*reference)(spu_context*),
                                        int (*native)(spu_context*),unsigned entry) {
    // Routines nest (the state flush calls the constant uploads), so each
    // level keeps its own snapshots.
    struct Level {std::vector<std::uint8_t> before,expected;spu_context ctx_before,ctx_expected;std::vector<GetRecord> gets;};
    static thread_local std::deque<Level> levels;   // grows without moving outer levels
    static thread_local unsigned depth=0;
    if(levels.size()<=depth)levels.resize(depth+1);
    struct Nest {Nest(){++depth;}~Nest(){--depth;}} nest;
    Level& level=levels[depth-1];
    auto& before=level.before;auto& expected=level.expected;
    auto& ctx_before=level.ctx_before;auto& ctx_expected=level.ctx_expected;
    before.assign(ctx->ls,ctx->ls+SPU_LS_SIZE);ctx_before=*ctx;
    const std::uint32_t link=R(0)._u32[0];
    if(g_spu_get_trace_hook!=record_get){previous_get_hook=g_spu_get_trace_hook;g_spu_get_trace_hook=record_get;}
    level.gets.clear();recorders.push_back(&level.gets);
    reference(ctx);spu_drain_call(ctx,link);
    recorders.pop_back();
    expected.assign(ctx->ls,ctx->ls+SPU_LS_SIZE);ctx_expected=*ctx;
    std::memcpy(ctx->ls,before.data(),SPU_LS_SIZE);*ctx=ctx_before;
    for(auto g=level.gets.rbegin();g!=level.gets.rend();++g)std::memcpy(vm_base+g->ea,g->bytes.data(),g->bytes.size());
    auto* hook=g_spu_put_trace_hook;g_spu_put_trace_hook=nullptr;
    const int ran=native(ctx);
    if(!ran) {reference(ctx);spu_drain_call(ctx,link);}   // declined: the compiled result, unreported again
    g_spu_put_trace_hook=hook;
    if(!ran)return 2;
    ++verify_stats.calls;
    unsigned bad=0;
    for(std::uint32_t a=0;a<SPU_LS_SIZE;++a)
        if(ctx->ls[a]!=expected[a]&&bad++<4)
            std::fprintf(stderr,"[native-render-verify] %05X: LS %05X C++ %02X compiled %02X\n",entry,a,ctx->ls[a],expected[a]);
    for(int r=0;r<128;++r) {
        if(r>1&&r<80)continue;
        if(std::memcmp(&ctx->gpr[r],&ctx_expected.gpr[r],16)!=0&&bad++<8)
            std::fprintf(stderr,"[native-render-verify] %05X: r%d C++ %08X.%08X compiled %08X.%08X\n",entry,r,
                ctx->gpr[r]._u32[0],ctx->gpr[r]._u32[1],ctx_expected.gpr[r]._u32[0],ctx_expected.gpr[r]._u32[1]);
    }
    if(bad)++verify_stats.mismatched;
    return 1;
}
