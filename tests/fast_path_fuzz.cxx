// Run the same saved programs through the fast path and the original decoder.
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

int main( int argc, char ** argv )
{
    if ( argc != 2 ) return 2;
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
