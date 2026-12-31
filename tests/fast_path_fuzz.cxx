// Run the same saved programs through the fast path and the original decoder.
#include <initializer_list>
#include "m68000.cxx"

CDJLTrace tracer;
void emulator_invoke_svc( m68000 & cpu ) { cpu.end_emulation(); }
void emulator_invoke_68k_trap15( m68000 & cpu ) { cpu.end_emulation(); }
void emulator_invoke_68k_trap2( m68000 & cpu ) { cpu.end_emulation(); }
void emulator_invoke_68k_trap3( m68000 & cpu ) { cpu.end_emulation(); }
void emulator_invoke_68k_trap10( m68000 & cpu, uint16_t ) { cpu.end_emulation(); }
const char * emulator_symbol_lookup( uint32_t, uint32_t & offset ) { offset = 0; return ""; }
void emulator_hard_termination( m68000 & cpu, const char * message, uint64_t value )
{
    fprintf( stderr, "HARD pc=%x %s %llx\n", cpu.pc, message, (unsigned long long)value );
    exit( 1 );
}

static uint32_t read32( FILE * f )
{
    uint32_t value = 0;
    for ( unsigned i = 0; i < 4; ++i )
    {
        int b = fgetc( f );
        if ( b == EOF ) exit( 2 );
        value |= (uint32_t)b << ( 8 * i );
    }
    return value;
}

static void mix( uint64_t & h, uint64_t value )
{
    h ^= value;
    h *= UINT64_C(1099511628211);
}

// Check architectural results independently of the fast/slow comparison.
// Boot in supervisor mode and end each snippet with MOVE SR,D7 and TRAP #0.
static int cpu_regressions()
{
    unsigned failed = 0;
    auto check = [&]( const char * name, uint32_t actual, uint32_t expected ) {
        if ( actual != expected )
        {
            fprintf( stderr, "%s: got %08x, expected %08x\n", name, actual, expected );
            ++failed;
        }
    };
    vector<uint8_t> memory( 65536 );
    memory[2] = 0xf0; // SSP = $f000
    memory[6] = 0x10; // PC = $1000
    auto run = [&]( std::initializer_list<uint16_t> words, uint32_t d0 = 0, uint32_t d1 = 0 ) {
        m68000 cpu( memory, 0, 0, 0x2000, 0xf000 );
        cpu.dregs[0].l = d0;
        cpu.dregs[1].l = d1;
        cpu.setui32( 4 * 4, 0x2000 );
        cpu.setui32( 5 * 4, 0x2000 );
        cpu.setui32( 6 * 4, 0x2000 );
        cpu.setui32( 7 * 4, 0x2000 );
        cpu.setui32( 14 * 4, 0x2000 );
        cpu.setui32( 8 * 4, 0x2000 );
        cpu.setui32( 9 * 4, 0x2000 );
        cpu.setui32( 33 * 4, 0x2100 );
        cpu.setui16( 0x2100, 0x4e40 );
        cpu.setui16( 0x2000, 0x40c7 );
        cpu.setui16( 0x2002, 0x4e40 );
        unsigned address = 0x1000;
        for ( uint16_t word : words )
        {
            cpu.setui16( address, word );
            address += 2;
        }
        cpu.setui16( address, 0x40c7 );
        cpu.setui16( address + 2, 0x4e40 );
        cpu.run();
        return cpu;
    };

    // Scaled and full indexed LEA. PC is relative to the first extension.
    auto brief = run( { 0x41fb, 0x06fc }, 0xfffe );
    check( "PC word index times eight", brief.aregs[0], 0x1002 - 16 - 4 );
    auto full = run( { 0x41fb, 0x0b30, 0xffff, 0xff80 }, 0x10000 );
    check( "PC long base displacement", full.aregs[0], 0x1002 + 0x20000 - 128 );
    auto suppressed = run( { 0x41f0, 0x01e0, 0xfff0 }, 3 );
    check( "suppressed base and index", suppressed.aregs[0], 0xfffffff0 );
    // Pointer at $3008, index D0.L*4, outer displacement -2.
    memory[0x300a] = 0x52; // big-endian pointer to $5200
    auto pre = run( { 0x207c, 0, 0x3000, 0x43f0, 0x0d22, 0, 0xfffe }, 2 );
    check( "preindexed pointer", pre.aregs[1], 0x51fe );
    auto post = run( { 0x207c, 0, 0x3000, 0x43f0, 0x0d27, 8, 0xffff, 0xfffe }, 2 );
    check( "postindexed pointer", post.aregs[1], 0x5206 );

    // Force a target beyond the range of a 16-bit branch displacement.
    memory.resize( 0x12000 );
    memory[0x11002] = 0x70; // MOVEQ #9,D0
    memory[0x11003] = 9;
    memory[0x11004] = 0x4e;
    memory[0x11005] = 0x40;
    auto farBranch = run( { 0x60ff, 1, 0 } );
    check( "BRA.L high displacement word", farBranch.dregs[0].l, 9 );
    auto bra = run( { 0x60ff, 0, 6, 0x7001, 0x7202 } );
    check( "BRA.L target", bra.dregs[0].l, 0 );
    check( "BRA.L resumed", bra.dregs[1].l, 2 );
    auto bcc = run( { 0x7000, 0x66ff, 0, 6, 0x7205 } );
    check( "BNE.L fallthrough", bcc.dregs[1].l, 5 );
    auto taken = run( { 0x7000, 0x67ff, 0, 6, 0x7205 } );
    check( "BEQ.L taken", taken.dregs[1].l, 0 );
    auto bsr = run( { 0x61ff, 0, 8, 0x7203, 0x6004, 0x7007, 0x4e75 } );
    check( "BSR.L subroutine", bsr.dregs[0].l, 7 );
    check( "BSR.L return address", bsr.getui32( 0xeffc ), 0x1006 );
    check( "BSR.L resumed", bsr.dregs[1].l, 3 );
    auto backward = run( { 0x6002, 0x4e40, 0x60ff, 0xffff, 0xfffc } );
    check( "BRA.L negative displacement", backward.aregs[7], 0xf000 );

    // Eight bits starting at bit 28 wrap around the register boundary.
    auto extract = run( { 0xe9c0, 0x1708 }, 0xa000000b );
    check( "BFEXTU wrap", extract.dregs[1].l, 0xba );
    auto sign = run( { 0xebc0, 0x1708 }, 0xa000000b );
    check( "BFEXTS wrap", sign.dregs[1].l, 0xffffffba );
    auto insert = run( { 0xefc0, 0x1708 }, 0x01234560, 0xcb );
    check( "BFINS wrap", insert.dregs[0].l, 0xb123456c );
    check( "BFINS source flags", insert.dregs[7].w & 15, 8 );
    auto change = run( { 0xeac0, 0x0708 }, 0x01234560 );
    check( "BFCHG wrap", change.dregs[0].l, 0xf123456f );
    check( "BFCHG original flags", change.dregs[7].w & 15, 4 );
    auto first = run( { 0xedc0, 0x1708 }, 0x40000000 );
    check( "BFFFO offset past 31", first.dregs[1].l, 33 );
    auto bfclear = run( { 0xecc0, 0x0021 }, 0xffffffff, 32 );
    check( "BFCLR dynamic width 32", bfclear.dregs[0].l, 0 );
    auto test = run( { 0x44fc, 0x13, 0xe8c0, 0x0001 }, 0x80000000 );
    check( "BFTST preserves X", test.dregs[7].w & 31, 0x18 );
    // Negative dynamic offset, width 32. Preserve the seven surrounding bits.
    auto field = run( { 0x207c, 0, 0x3101, 0xeed0, 0x0800 }, 0xffffffff );
    check( "BFSET leading byte", field.getui8( 0x3100 ), 0x01 );
    check( "BFSET remaining bytes", field.getui32( 0x3101 ), 0xfffffffe );

    auto sum = run( { 0x44fc, 4, 0xc101 }, 0x99, 1 );
    check( "ABCD carry", sum.dregs[0].b, 0 );
    check( "ABCD sticky Z", sum.dregs[7].w, 0x2315 );
    check( "ABCD cleared Z stays clear", run( { 0xc101 }, 0x99, 1 ).dregs[7].w, 0x2311 );
    check( "ABCD correction overflow", run( { 0xc101 }, 0x79, 1 ).dregs[7].w, 0x230a );
    check( "ABCD double nibble carry", run( { 0xc101 }, 0x0f, 0x0f ).dregs[0].b, 0x24 );
    auto invalid = run( { 0xc101 }, 0x69, 0x2d );
    check( "ABCD nibble correction", invalid.dregs[0].b, 0x9c );
    check( "ABCD negative", invalid.dregs[7].w, 0x2308 );
    auto diff = run( { 0x8101 }, 0, 1 );
    check( "SBCD borrow", diff.dregs[0].b, 0x99 );
    check( "SBCD flags", diff.dregs[7].w, 0x2319 );
    auto neg = run( { 0x4800 }, 0x80 );
    check( "NBCD result", neg.dregs[0].b, 0x20 );
    check( "NBCD flags", neg.dregs[7].w, 0x2313 );

    for ( uint16_t op : { 0x003c, 0x0a3c, 0x44fc } )
        check( "CCR reserved bits", run( { op, 0xffff } ).dregs[7].w, 0x231f );
    for ( uint16_t op : { 0x007c, 0x0a7c } )
        check( "SR reserved bits", run( { op, 0x58e0 } ).dregs[7].w, 0x2300 );
    check( "MOVE to SR", run( { 0x46fc, 0x7fff } ).dregs[7].w, 0x271f );
    // Push return address $2000 and a status word with reserved bits set.
    check( "RTE reserved bits", run( { 0x2f3c, 0, 0x2000, 0x3f3c, 0x7fff, 0x4e73 } ).dregs[7].w, 0x271f );
    check( "RTR reserved bits", run( { 0x2f3c, 0, 0x2000, 0x3f3c, 0x7fff, 0x4e77 } ).dregs[7].w, 0x231f );
    auto link = run( { 0x4e57, 0xfff8 } );
    check( "LINK A7 stack", link.aregs[7], 0xeff4 );
    check( "LINK A7 saved value", link.getui32( 0xeffc ), 0xeffc );
    check( "CHK zero", run( { 0x44fc, 0x13, 0x4181 }, 0, 1 ).dregs[7].w, 0x2314 );
    auto chk = run( { 0x44fc, 0x17, 0x4181 }, 0xffff, 5 );
    check( "CHK stacked SR", chk.getui16( 0xeffa ), 0x2318 );
    check( "CHK return PC", chk.getui32( 0xeffc ), 0x1006 );
    for ( uint16_t op : { 0x80fc, 0x81fc } )
    {
        auto div = run( { 0x44fc, 0x1f, op, 0 }, 42 );
        check( "DIV by zero stacked SR", div.getui16( 0xeffa ), 0x2310 );
        check( "DIV by zero return PC", div.getui32( 0xeffc ), 0x1008 );
        check( "DIV by zero dividend", div.dregs[0].l, 42 );
        // Clear vector 5 before dividing to exercise m68's application fallback.
        auto fallback = run( { 0x42b8, 20, op, 0 }, 42 );
        check( "DIV without vector", fallback.dregs[0].l, 0 );
        check( "DIV without vector stack", fallback.aregs[7], 0xf000 );
    }
    // No external debugger supplies a replacement opcode for BKPT.
    for ( uint16_t op = 0x4848; op <= 0x484f; ++op )
    {
        auto bkpt = run( { op } );
        check( "BKPT stack", bkpt.aregs[7], 0xeffa );
        check( "BKPT saved PC", bkpt.getui32( 0xeffc ), 0x1000 );
    }
    // Selected 68020 integer extensions. The harness runs each case
    // through both decoders, checking results independently.
    auto pack = run( { 0x8340, 0xcfd0 }, 0x3432, 0xabcdef00 );
    check( "PACK adjusted", pack.dregs[1].l, 0xabcdef42 );
    auto unpk = run( { 0x8380, 0x3030 }, 0x42, 0xabcd0000 );
    check( "UNPK adjusted", unpk.dregs[1].l, 0xabcd3432 );
    auto mempack = run( { 0x207c, 0, 0x3002, 0x227c, 0, 0x4001, 0x317c, 0x3432, 0xfffe,
                          0x8348, 0xcfd0 } );
    check( "PACK memory", mempack.getui8( 0x4000 ), 0x42 );
    check( "PACK source", mempack.aregs[0], 0x3000 );
    check( "PACK destination", mempack.aregs[1], 0x4000 );
    auto memunpk = run( { 0x207c, 0, 0x4001, 0x227c, 0, 0x3002, 0x117c, 0x0042, 0xffff,
                          0x8388, 0x3030 } );
    check( "UNPK memory", memunpk.getui16( 0x3000 ), 0x3432 );
    check( "UNPK source", memunpk.aregs[0], 0x4000 );
    check( "UNPK destination", memunpk.aregs[1], 0x3000 );
    auto bounds = run( { 0x00f8, 0, 0x100a, 0x40c7, 0x4e40, 0xf010 }, 0x110 );
    check( "CMP2 byte endpoint", bounds.dregs[7].w & 5, 4 );
    auto chk2 = run( { 0x00f8, 0x0800, 0x1008, 0x4e40, 0xf010 }, 17 );
    check( "CHK2 return PC", chk2.getui32( 0xeffc ), 0x1006 );
    check( "CHK2 carry", chk2.getui16( 0xeffa ) & 1, 1 );
    auto extb = run( { 0x49c0 }, 0x80 );
    check( "EXTB.L", extb.dregs[0].l, 0xffffff80 );
    auto linkl = run( { 0x480e, 0xffff, 0xfff0 } );
    check( "LINK.L frame", linkl.aregs[6], 0xeffc );
    check( "LINK.L signed displacement", linkl.aregs[7], 0xefec );
    auto rtd = run( { 0x2f3c, 0, 0x100a, 0x4e74, 0xfffc, 0x7007 } );
    check( "RTD signed displacement", rtd.aregs[7], 0xeffc );
    check( "RTD target", rtd.dregs[0].l, 7 );
    // Long multiply uses D1 as the low result and D2 as the high result.
    auto wideProduct = run( { 0x44fc, 0x1f, 0x4c00, 0x1402 }, 0x10000, 0x10000 );
    check( "MULU.L high", wideProduct.dregs[2].l, 1 );
    check( "MULU.L low", wideProduct.dregs[1].l, 0 );
    check( "MULU.L full flags", wideProduct.dregs[7].w & 31, 0x10 );
    auto negative = run( { 0x4c3c, 0x1c02, 0xffff, 0xfffe }, 0, 3 );
    check( "MULS.L high", negative.dregs[2].l, 0xffffffff );
    check( "MULS.L low", negative.dregs[1].l, 0xfffffffa );
    check( "MULS.L negative", negative.dregs[7].w & 15, 8 );
    auto overflow = run( { 0x4c00, 0x1800 }, 0xffffffff, 0x80000000 );
    check( "MULS.L overflow", overflow.dregs[7].w & 15, 10 );
    auto truncated = run( { 0x4c00, 0x1000 }, 0x10000, 0x10000 );
    check( "MULU.L overflow and zero", truncated.dregs[7].w & 15, 6 );

    auto cas = run( { 0x207c, 0, 0x3201, 0x10bc, 0x00ab, 0x0ad8, 0x0040 }, 0x123400ab, 0xcd );
    check( "CAS.B store", cas.getui8( 0x3201 ), 0xcd );
    check( "CAS.B postincrement", cas.aregs[0], 0x3202 );
    check( "CAS.B equal", cas.dregs[7].w & 15, 4 );
    auto mismatch = run( { 0x0cf8, 0x0040, 0x3200 }, 0x123400ce, 0xffff );
    check( "CAS.W compare register", mismatch.dregs[0].l, 0x123400cd );
    check( "CAS.W unchanged", mismatch.getui16( 0x3200 ), 0xcd );
    check( "CAS.W negative borrow", mismatch.dregs[7].w & 15, 9 );
    auto casLong = run( { 0x0ef8, 0x0040, 0x3200 }, 0xcd0000, 0x12345678 );
    check( "CAS.L replacement", casLong.getui32( 0x3200 ), 0x12345678 );

    // CAS2 D0:D1,D2:D3,(A0):(D4). Make the second comparison fail.
    auto pair = run( { 0x207c, 0, 0x3200, 0x283c, 0, 0x3202, 0x0cfc, 0x8080, 0x40c1 },
                     0xabcd1234, 0x98765679 );
    check( "CAS2.W first compare", pair.dregs[0].l, 0xabcd1234 );
    check( "CAS2.W second compare", pair.dregs[1].l, 0x98765678 );
    check( "CAS2.W mismatch flags", pair.dregs[7].w & 15, 9 );
    check( "CAS2.W no partial store", pair.getui32( 0x3200 ), 0x12345678 );
    auto shared = run( { 0x207c, 0, 0x3200, 0x227c, 0, 0x3202, 0x0cfc, 0x8080, 0x90c0 }, 0xface0000 );
    check( "CAS2.W shared compare register", shared.dregs[0].l, 0xface1234 );
    auto swapped = run( { 0x207c, 0, 0x3200, 0x227c, 0, 0x3204, 0x0efc, 0x8040, 0x9001 }, 0x12345678, 0 );
    check( "CAS2.L first store", swapped.getui32( 0x3200 ), 0 );
    check( "CAS2.L second store", swapped.getui32( 0x3204 ), 0x12345678 );
    check( "CAS2.L equal", swapped.dregs[7].w & 15, 4 );

    auto ccr = run( { 0x44fc, 0x1b, 0x42c0, 0x42f8, 0x3300 }, 0x9876ffff );
    check( "MOVE CCR register", ccr.dregs[0].l, 0x9876001b );
    check( "MOVE CCR memory", ccr.getui16( 0x3300 ), 0x1b );
    auto skipTrap = run( { 0x51fa, 0x4e40, 0x51fb, 0x4e40, 0x4e40, 0x51fc, 0x7009 } );
    check( "TRAPF extension lengths", skipTrap.dregs[0].l, 9 );
    for ( unsigned i = 0; i < 3; ++i )
    {
        auto trapcc = run( { (uint16_t)( 0x50fa + i ), 0, 0 } );
        check( "TRAPcc return PC", trapcc.getui32( 0xeffc ), i == 2 ? 0x1002 : 0x1004 + i * 2 );
    }

    // A type-zero module uses A2 for its data pointer. Its code copies
    // that pointer to D0 before returning and restoring the caller's CCR.
    for ( uint32_t option : { 0u, 0x80000000u } )
    {
        m68000 setup( memory, 0, 0, 0x2000, 0xf000 );
        setup.setui32( 0x3400, option );
        setup.setui32( 0x3404, 0x3500 );
        setup.setui32( 0x3408, 0x3600 );
        setup.setui16( 0x3500, 0xa000 );
        setup.setui16( 0x3502, 0x200a ); // MOVE.L A2,D0
        setup.setui16( 0x3504, 0x06ca ); // RTM A2
        auto module = run( { 0x247c, 0x1234, 0x5678, 0x2f00, 0x44fc, 0x15, 0x06f8, 4, 0x3400 } );
        check( "CALLM module data", module.dregs[0].l, 0x3600 );
        check( "CALLM frame", module.getui32( 0xefe4 ), option | 0x15 );
        check( "CALLM descriptor", module.getui32( 0xefec ), 0x3400 );
        check( "CALLM return PC", module.getui32( 0xeff0 ), 0x1012 );
        if ( option ) check( "CALLM saved SP", module.getui32( 0xeff8 ), 0xeffc );
        check( "RTM data pointer", module.aregs[2], 0x12345678 );
        check( "RTM argument cleanup", module.aregs[7], 0xf000 );
        check( "RTM condition codes", module.dregs[7].w, 0x2315 );
        setup.setui32( 0x3400, option ? 0x01000000 : 0x20000000 );
        auto badModule = run( { 0x06f8, 0, 0x3400 } );
        check( "CALLM format error PC", badModule.getui32( 0xeffc ), 0x1000 );
        check( "CALLM format error stack", badModule.aregs[7], 0xeffa );
    }

    // DIV.L stacks the PC after both the extension and any immediate operand.
    auto divReg = run( { 0x4c41, 0x0002 }, 42, 0 );
    check( "DIVU.L register return PC", divReg.getui32( 0xeffc ), 0x1004 );
    auto divImm = run( { 0x4c7c, 0x0802, 0, 0 }, 42 );
    check( "DIVS.L immediate return PC", divImm.getui32( 0xeffc ), 0x1008 );
    // ORI sets T. Only the first MOVEQ should execute, even with run_fast.
    auto trace = run( { 0x007c, 0x8000, 0x7007, 0x7009 } );
    check( "trace single step", trace.dregs[0].l, 7 );
    check( "trace live SR", trace.dregs[7].w, 0x2300 );
    check( "trace saved SR", trace.getui16( 0xeffa ), 0xa300 );
    check( "trace next PC", trace.getui32( 0xeffc ), 0x1006 );
    auto branch = run( { 0x46fc, 0xa300, 0x6002, 0x7009, 0x700b } );
    check( "trace branch target", branch.getui32( 0xeffc ), 0x1008 );
    check( "trace before branch target executes", branch.dregs[0].l, 0 );
    auto clear = run( { 0x0a7c, 0x8000, 0x027c, 0x7fff, 0x7009 } );
    check( "trace sampled before ANDI", clear.getui32( 0xeffc ), 0x1008 );
    check( "trace saves updated SR", clear.getui16( 0xeffa ), 0x2300 );
    auto trap = run( { 0x007c, 0x8000, 0x4e41 } );
    check( "TRAP before trace", trap.aregs[7], 0xeff4 );
    check( "trace stacked handler", trap.getui32( 0xeff6 ), 0x2100 );
    check( "TRAP return PC", trap.getui32( 0xeffc ), 0x1006 );
    // Return to user mode with T set. Privilege violations abort the
    // instruction and must not generate a second frame for tracing.
    for ( uint16_t op : { 0x4e60, 0x4e68, 0x4e70, 0x4e72, 0x4e73, 0x46fc } )
    {
        auto fault = run( { 0x2f3c, 0, 0x100c, 0x3f3c, 0x8300, 0x4e73, op, 0x2300 } );
        check( "privilege stack", fault.aregs[7], 0xeffa );
        check( "privilege saved SR", fault.getui16( 0xeffa ), 0x8300 );
        check( "privilege fault PC", fault.getui32( 0xeffc ), 0x100c );
        check( "privilege handler SR", fault.dregs[7].w, 0x2300 );
    }
    auto stop = run( { 0x4e72, 0x2300 }, 42 );
    check( "STOP exit syscall", stop.dregs[0].l, 93 );
    check( "STOP exit status", stop.dregs[1].l, 42 );
    return failed ? 1 : 0;
}

int main( int argc, char ** argv )
{
    if ( argc != 2 ) return 2;
    if ( !strcmp( argv[1], "--cpu-tests" ) ) return cpu_regressions();
    FILE * f = fopen( argv[1], "rb" );
    if ( !f ) return 2;
    uint32_t count = read32( f );
    vector<uint8_t> memory( 65536 );
    for ( uint32_t n = 0; n < count; ++n )
    {
        for ( uint32_t i = 0; i < memory.size(); ++i ) memory[i] = (uint8_t)( i * 13 + n * 17 );
        const uint8_t vectors[] = { 0, 0, 0xf0, 0, 0, 0, 0x10, 0 };
        memcpy( memory.data(), vectors, sizeof( vectors ) );
        m68000 cpu( memory, 0, ( n & 1 ) ? 0x1000 : 0, 0x2000, 0xf000 );
        for ( unsigned i = 0; i < 8; ++i ) cpu.dregs[i].l = read32( f );
        for ( unsigned i = 0; i < 8; ++i ) cpu.aregs[i] = read32( f );
        read32( f ); // Initial status is loaded by the guest program.
        cpu.trace_instructions( read32( f ) != 0 );
        uint32_t length = read32( f );
        if ( length > 0x1000 || fread( memory.data() + 0x1000, 1, length, f ) != length ) return 2;
        uint64_t instructions = cpu.run();
        uint64_t hash = UINT64_C(14695981039346656037);
        for ( unsigned i = 0; i < 8; ++i ) mix( hash, cpu.dregs[i].l );
        for ( unsigned i = 0; i < 8; ++i ) mix( hash, cpu.aregs[i] );
        mix( hash, cpu.pc ); mix( hash, instructions ); // The guest saves SR into memory.
        for ( uint8_t value : memory ) mix( hash, value );
        printf( "%016llx\n", (unsigned long long)hash );
    }
    fclose( f );
    return 0;
}
