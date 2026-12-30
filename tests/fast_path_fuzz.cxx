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
        cpu.setui32( 5 * 4, 0x2000 );
        cpu.setui32( 6 * 4, 0x2000 );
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
