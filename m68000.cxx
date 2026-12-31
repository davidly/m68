/*
    Motorola 68000 emulator
    Written by David Lee in April 2025

    Useful: https://en.wikipedia.org/wiki/Motorola_68000
            http://goldencrystal.free.fr/M68kOpcodes-v2.3.pdf
            https://web.njit.edu/~rosensta/classes/architecture/252software/code.pdf
            https://en.wikipedia.org/wiki/SREC_(file_format)
            http://www.retroarchive.org/docs/cpm68_prog_guide_pt1.pdf

    notes:  -- trap 0 (32) maps to linux-equivalent system calls
            -- trap 2 (34) maps to cp/m 68k bdos functions
            -- trap 3 (35) maps to cp/m 68k bios functions
            -- trap 15 (47) maps to a couple m68k system calls
*/

#include <stdint.h>
#include <memory.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <limits.h>
#include <utility>

#include <djltrace.hxx>

#include "m68000.hxx"

using namespace std;
using namespace std::chrono;

#if defined( __GNUC__ ) && !defined( __APPLE__ ) && !defined( __clang__ )     // bogus warning in g++ (Ubuntu 11.4.0-1ubuntu1~22.04) 11.4.0
#pragma GCC diagnostic ignored "-Wformat="
#endif

static uint32_t g_State = 0; // 32 instead of 8 bits is faster with the msft compiler

const uint32_t stateTraceInstructions = 1;
const uint32_t stateEndEmulation = 2;

bool m68000::trace_instructions( bool t )
{
    bool previous = ( 0 != ( g_State & stateTraceInstructions ) );
    if ( t )
        g_State |= stateTraceInstructions;
    else
        g_State &= ~stateTraceInstructions;
    return previous;
} //trace_instructions

void m68000::end_emulation() { g_State |= stateEndEmulation; }

static inline uint16_t get_bit16( uint16_t x, uint32_t bit_number )
{
    assert( bit_number < 16 );
    return ( ( x >> bit_number ) & 1 );
} //get_bit16

static inline uint32_t get_bit32( uint32_t x, uint32_t bit_number )
{
    assert( bit_number < 32 );
    return ( ( x >> bit_number ) & 1 );
} //get_bit32

static inline uint16_t get_bits16( uint16_t x, uint16_t lowbit, uint16_t len )
{
    uint16_t val = ( x >> lowbit );
    assert( 16 != len ); // the next line of code wouldn't work but there are no callers that do this
    return ( val & ( ( 1 << len ) - 1 ) );
} //get_bits16

static inline bool sign16( uint16_t w ) { return( 0 != ( 0x8000 & w ) ); }

static inline uint32_t address_register_delta( uint16_t reg, uint16_t size )
{
    return ( 7 == reg && 0 == size ) ? 2 : ( 1u << size );
}

const char * m68000::render_flags()
{
    static char flags[ 8 ] = { 0 };

    flags[ 0 ] = flag_t() ? 'T' : 't';
    flags[ 1 ] = flag_s() ? 'S' : 's';
    flags[ 2 ] = flag_c() ? 'C' : 'c';
    flags[ 3 ] = flag_v() ? 'V' : 'v';
    flags[ 4 ] = flag_z() ? 'Z' : 'z';
    flags[ 5 ] = flag_n() ? 'N' : 'n';
    flags[ 6 ] = flag_x() ? 'X' : 'x';

    return flags;
} //render_flags

// PC-relative operands use the address of the first extension word,
// even when the full format consumes additional displacements.
template <bool format>
uint32_t m68000::indexed_address( uint32_t base_value, const char * base_name, char * text, size_t capacity )
{
    // 16 bits: 15        14-12       11                10-9   8       7-0
    //          1=a, 0=d  0-7 Xn reg  1=l, 0=w from Xn  scale  format  signed 8-bit displacement (brief format)
    // 68000: unscaled index, brief format.
    // 68020: scale 00=x1, 01=x2, 10=x4, 11=x8. Bit 8 selects brief (0) or full (1) format.
    // In full format bits 7-0 control base and index suppression, displacements and memory indirection.

    pc += 2;
    uint16_t ext = getui16( pc );
    unsigned n = ( ext >> 12 ) & 7, scale = ( ext >> 9 ) & 3;
    uint32_t index = ( ext & 0x8000 ) ? aregs[ n ] : dregs[ n ].l;

    if ( !( ext & 0x800 ) )
        index = (int16_t) index;
    index <<= scale;

    char name[ 12 ];
    if ( format )
        snprintf( name, sizeof( name ), "%c%u.%c*%u", ( ext & 0x8000 ) ? 'a' : 'd', n, ( ext & 0x800 ) ? 'l' : 'w', 1u << scale );

    if ( !( ext & 0x100 ) )
    {
        if ( format )
            snprintf( text, capacity, "(%d,%s,%s)", (int8_t) ext, base_name, name );
        return base_value + index + (int8_t) ext;
    }

    unsigned bd = ( ext >> 4 ) & 3, indirect = ext & 7;
    if ( !bd || ( ext & 8 ) || 4 == indirect )
        unhandled();

    auto displacement = [ & ]( unsigned size ) -> uint32_t
    {
        if ( 2 == size )
        {
            pc += 2;
            return (int16_t) getui16( pc );
        }
        if ( 3 == size )
        {
            pc += 4;
            return getui32( pc - 2 );
        }
        return 0;
    };

    uint32_t inner = displacement( bd ), outer = displacement( indirect & 3 );

    if ( ext & 0x80 )
        base_value = 0;
    if ( ext & 0x40 )
        index = 0;

    if ( format )
    {
        const char * b = ( ext & 0x80 ) ? "0" : base_name;
        const char * x = ( ext & 0x40 ) ? "0" : name;
        if ( !indirect )
            snprintf( text, capacity, "(%d,%s,%s)", (int32_t) inner, b, x );
        else
            snprintf( text, capacity, indirect < 4 ? "([%d,%s,%s],%d)" : "([%d,%s],%s,%d)",
                      (int32_t) inner, b, x, (int32_t) outer );
        return 0; // tracing only
    }

    base_value += inner;
    if ( !indirect )
        return base_value + index;
    if ( indirect < 4 )
        return getui32( base_value + index ) + outer;
    return getui32( base_value ) + index + outer;
} //indexed_address

const char * m68000::effective_string( uint16_t ea_mode, uint16_t ea_reg, uint16_t op_size )
{
    static char ea[ 64 ];
    ea[0] = 0;

    switch ( ea_mode )
    {
        case 0: // Data register Dn
        {
            snprintf( ea, _countof( ea ), "d%u", ea_reg );
            break;
        }
        case 1: // Address register An
        {
            snprintf( ea, _countof( ea ), "a%u", ea_reg );
            break;
        }
        case 2: // Address (An)
        {
            snprintf( ea, _countof( ea ), "(a%u)", ea_reg );
            break;
        }
        case 3: // Address with postincrement (An)+
        {
            snprintf( ea, _countof( ea ), "(a%u)+", ea_reg );
            break;
        }
        case 4: // Address with predecrement -(An)
        {
            snprintf( ea, _countof( ea ), "-(a%u)", ea_reg );
            break;
        }
        case 5: // Address with displacement (d16, An)
        {
            pc += 2;
            int16_t displacement = (int16_t) getui16( pc );
            snprintf( ea, _countof( ea ), "%d(a%u)", displacement, ea_reg );
            break;
        }
        case 6: // Address with index (d8, An, Xn)
        {
            char base_name[] = { 'a', (char) ( '0' + ea_reg ), 0 };
            indexed_address<true>( aregs[ ea_reg ], base_name, ea, sizeof( ea ) );
            break;
        }
        case 7: // several
        {
            switch ( ea_reg )
            {
                case 0: // absolute short (xxx).w
                {
                    pc += 2;
                    uint32_t address = (int16_t) getui16( pc );
                    snprintf( ea, _countof( ea ), "(#$%x)", address );
                    break;
                }
                case 1: // absolute long (xxx).l
                {
                    uint32_t address = getui32( pc + 2 );
                    pc += 4;
                    snprintf( ea, _countof( ea ), "(#$%x)", address );
                    break;
                }
                case 2: // ( d16, pc )
                {
                    pc += 2;
                    int32_t displacement = (int32_t) (int16_t) getui16( pc );
                    snprintf( ea, _countof( ea ), "(#%d,pc)", displacement );
                    break;
                }
                case 3: // program counter with index. ( d8, PC, Dn )
                {
                    indexed_address<true>( pc + 2, "pc", ea, sizeof( ea ) );
                    break;
                }
                case 4: // immediate #imm
                {
                    uint32_t address;
                    if ( op_size < 2 )
                    {
                        pc += 2;
                        address = (int16_t) getui16( pc );
                    }
                    else
                    {
                        address = getui32( pc + 2 );
                        pc += 4;
                    }
                    snprintf( ea, _countof( ea ), "#$%x", address );
                    break;
                }
                default:
                    unhandled();
            }
            break;
        }
        default:
            unhandled();
    }

    return ea;
} //effective_string

// Bit zero is the most significant bit. Register fields wrap at 32 bits.
// A memory field may begin before the effective address and touch five bytes.
void m68000::bit_field()
{
    unsigned mode = ( op >> 3 ) & 7, reg = op & 7, kind = ( op >> 8 ) & 7;
    bool write = 2 == kind || 4 == kind || 6 == kind || 7 == kind;

    if ( 1 == mode || 3 == mode || 4 == mode || ( 7 == mode && reg > ( write ? 1u : 3u ) ) )
        unhandled();

    pc += 2;
    unsigned ext = getui16( pc ), dn = ( ext >> 12 ) & 7;
    int32_t offset = ( ext & 0x800 ) ? (int32_t) dregs[ ( ext >> 6 ) & 7 ].l : (int32_t) ( ( ext >> 6 ) & 31 );
    unsigned width = ( ext & 32 ? dregs[ ext & 7 ].l : ext ) & 31;
    if ( !width )
        width = 32;

    uint32_t mask = UINT32_MAX >> ( 32 - width ), address = 0;
    uint64_t data = 0;
    unsigned count = 0, shift;

    if ( mode )
    {
        address = effective_address( mode, reg, 0 ) + ( offset >> 3 );
        count = ( ( offset & 7 ) + width + 7 ) / 8;
        shift = count * 8 - ( offset & 7 ) - width;
        for ( unsigned i = 0; i < count; ++i )
            data = ( data << 8 ) | getui8( address + i );
    }
    else
    {
        uint32_t v = dregs[ reg ].l;
        data = ( (uint64_t) v << 32 ) | v;
        offset &= 31;
        shift = 64 - offset - width;
    }

    uint32_t field = ( 7 == kind ? dregs[ dn ].l : (uint32_t) ( data >> shift ) ) & mask;
    set_nzcv32( field << ( 32 - width ) );

    switch( kind )
    {
        case 0: // BFTST
            return;
        case 1: // BFEXTU
            dregs[ dn ].l = field;
            return;
        case 2: // BFCHG
            field ^= mask;
            break;
        case 3: // BFEXTS
            dregs[ dn ].l = flag_n() ? field | ~mask : field;
            return;
        case 4: // BFCLR
            field = 0;
            break;
        case 5: // BFFFO
        {
            unsigned n = 0;
            while ( n < width && !( field & ( 1u << ( width - 1 - n ) ) ) )
                ++n;
            dregs[ dn ].l = (uint32_t) offset + n;
            return;
        }
        case 6: // BFSET
            field = mask;
            break;
        case 7: // BFINS
            break;
    }

    uint64_t bits = (uint64_t) mask << shift, value = (uint64_t) field << shift;

    if ( mode )
    {
        data = ( data & ~bits ) | value;
        for ( unsigned i = count; i; --i )
        {
            setui8( address + i - 1, (uint8_t) data );
            data >>= 8;
        }
    }
    else
        dregs[ reg ].l = ( dregs[ reg ].l & ~(uint32_t) ( bits | ( bits >> 32 ) ) ) | (uint32_t) ( value | ( value >> 32 ) );
} //bit_field

always_inlined uint32_t m68000::effective_address( uint16_t ea_mode, uint16_t ea_reg, uint16_t op_size )
{
    switch ( ea_mode & 7 ) // mask to help msc to generate better code
    {
        case 0: // Data register Dn
        {
            if ( 0 == op_size )
                return dregs[ ea_reg ].b;
            if ( 1 == op_size )
                return dregs[ ea_reg ].w;
            return dregs[ ea_reg ].l;
        }
        case 1: // Address register An
        case 2: // Address (An)
        {
            return aregs[ ea_reg ];
        }
        case 3: // Address with postincrement (An)+
        {
            uint32_t result = aregs[ ea_reg ];
            uint32_t delta = ( ( 7 == ea_reg ) && ( 0 == op_size ) ) ? 2 : ( 1 << op_size ); // keep stack pointer 2-byte aligned
            aregs[ ea_reg ] += delta;
            return result;
        }
        case 4: // Address with predecrement -(An)
        {
            uint32_t delta = ( ( 7 == ea_reg ) && ( 0 == op_size ) ) ? 2 : ( 1 << op_size ); // keep stack pointer 2-byte aligned
            aregs[ ea_reg ] -= delta;
            return aregs[ ea_reg ];
        }
        case 5: // Address with displacement (d16, An)
        {
            pc += 2;
            return (uint32_t) ( aregs[ ea_reg ] + (int16_t) getui16( pc ) );
        }
        case 6: // Address with index ( d8, An, Xn )
        {
            return indexed_address<false>( aregs[ ea_reg ] );
        }
        case 7: // several
        {
            switch ( ea_reg )
            {
                case 0: // absolute short (xxx).w
                {
                    pc += 2;
                    return (int16_t) getui16( pc );
                }
                case 1: // absolute long (xxx).l
                {
                    uint32_t address = getui32( pc + 2 );
                    pc += 4;
                    return address;
                }
                case 2: // Program counter with displacement ( d16, pc )
                {
                    pc += 2;
                    return pc + (int16_t) getui16( pc );
                }
                case 3: // program counter with index. ( d8, pc, Xn )
                {
                    return indexed_address<false>( pc + 2 );
                }
                case 4: // immediate #imm
                {
                    uint32_t address;
                    if ( op_size < 2 )
                    {
                        pc += 2;
                        address = (int16_t) getui16( pc );
                    }
                    else
                    {
                        address = getui32( pc + 2 );
                        pc += 4;
                    }
                    return address;
                }
                default:
                    unhandled();
            }
        }
        default:
            unhandled();
    }

    assume_false;
} //effective_address

inline uint32_t m68000::effective_value32( uint16_t ea_mode, uint16_t ea_reg, uint32_t x )
{
    if ( ea_mode <= 1 || ( 7 == ea_mode && 4 == ea_reg ) )
        return x;
    return getui32( x );
} //effective_value32

inline uint16_t m68000::effective_value16( uint16_t ea_mode, uint16_t ea_reg, uint32_t x )
{
    if ( ea_mode <= 1 || ( 7 == ea_mode && 4 == ea_reg ) )
        return (uint16_t) x;
    return getui16( x );
} //effective_value16

inline uint8_t m68000::effective_value8( uint16_t ea_mode, uint16_t ea_reg, uint32_t x )
{
    if ( ea_mode <= 1 || ( 7 == ea_mode && 4 == ea_reg ) )
        return (uint8_t) x;
    return getui8( x );
} //effective_value8

static const char * condition_string( uint16_t c )
{
    switch( c )
    {
        case  0: return "t"; // T -- normal branch. also dbt
        case  1: return "f"; // F -- subroutine. also dbf
        case  2: return "hi"; // higher
        case  3: return "ls"; // lower or same
        case  4: return "cc"; // carry clear
        case  5: return "cs"; // carry set
        case  6: return "ne"; // not equal
        case  7: return "eq"; // equal
        case  8: return "vc"; // overflow clear
        case  9: return "vs"; // overflow set
        case 10: return "pl"; // plus
        case 11: return "mi"; // minus
        case 12: return "ge"; // greater than or equal
        case 13: return "lt"; // less than
        case 14: return "gt"; // greater than
        case 15: return "le"; // less than or equal
        default:
        {
            assert( false );
            return "???";
        }
    }
} //condition_string

static const char * movem_a7_d0( uint16_t x ) // 0..15 == a7..d0. predecrement mode
{
    static char ac[ 16 * 3 ];
    size_t len = 0;

    for ( int i = 15; i >= 0; i-- )
    {
        if ( get_bit16( x, (uint16_t) i ) )
        {
            if ( 0 != len )
                ac[ len++ ] = '/';

            if ( i >= 8 )
            {
                ac[ len++ ] = 'd';
                ac[ len++ ] = '0' + 15 - (char) i;
            }
            else
            {
                ac[ len++ ] = 'a';
                ac[ len++ ] = '0' + 7 - (char) i;
            }
        }
    }

    ac[ len ] = 0;
    return ac;
} //movem_a7_d0

static const char * movem_d0_a7( uint16_t x ) // 0..15 == d0..a7. post-increment and control modes
{
    static char ac[ 16 * 3 ];
    size_t len = 0;

    for ( int i = 15; i >= 0; i-- )
    {
        if ( get_bit16( x, (uint16_t) i ) )
        {
            if ( 0 != len )
                ac[ len++ ] = '/';

            if ( i >= 8 )
            {
                ac[ len++ ] = 'a';
                ac[ len++ ] = '0' + (char) i - 8;
            }
            else
            {
                ac[ len++ ] = 'd';
                ac[ len++ ] = '0' + (char) i;
            }
        }
    }

    ac[ len ] = 0;
    return ac;
} //movem_d0_a7

void m68000::trace_state( uint16_t hi4, uint16_t op_reg, uint16_t op_mode, uint16_t op_size, uint16_t ea_mode, uint16_t ea_reg )
{
    uint32_t save_pc = pc; // pc needs to move ahead for some cases of accumulating addressing modes.
    static const char * previous_symbol = 0;
    uint32_t offset;
    const char * symbol_name = emulator_symbol_lookup( pc, offset );
    if ( symbol_name == previous_symbol )
        symbol_name = "";
    else
        previous_symbol = symbol_name;

    char symbol_offset[40];
    symbol_offset[ 0 ] = 0;

    if ( 0 != symbol_name[ 0 ] )
    {
        if ( 0 != offset )
            snprintf( symbol_offset, _countof( symbol_offset ), " + %x", offset );
        strcat( symbol_offset, "\n            " );
    }

    tracer.Trace( "pc %8x %s%s op %5x %8x %s", pc, symbol_name, symbol_offset, op, getui32( pc + 2 ), render_flags() );

    static char acregs[ 16 * 16 + 10 ]; // way too much.
    acregs[ 0 ] = 0;
    int len = 0;
    for ( int r = 0; r < 8; r++ )
        if ( 0 != dregs[ r ].l )
            len += snprintf( & acregs[ len ], 16, "d%u:%x ", r, dregs[ r ].l );
    for ( int r = 0; r < 8; r++ )
        if ( 0 != aregs[ r ] )
            len += snprintf( & acregs[ len ], 16, "a%u:%x ", r, aregs[ r ] );
    tracer.Trace( " %s==> ", acregs );

    switch( hi4 )
    {
        case 0: // many math and cmp instructions
        {
            uint16_t bits11_6 = opbits( 6, 6 );
            uint16_t bits11_8 = bits11_6 >> 2;

            if ( 0x06c0 == ( op & 0xffc0 ) )
            {
                if ( ea_mode < 2 )
                    tracer.Trace( "rtm %c%u\n", ea_mode ? 'a' : 'd', ea_reg );
                else
                {
                    pc += 2;
                    unsigned count = getui16( pc ) & 255;
                    tracer.Trace( "callm #%u, %s\n", count, effective_string( ea_mode, ea_reg, 2 ) );
                }
            }
            else if ( 0x0cfc == op || 0x0efc == op )
            {
                unsigned a = getui16( pc + 2 ), b = getui16( pc + 4 );
                tracer.Trace( "cas2.%c d%u:d%u,d%u:d%u,(%c%u):(%c%u)\n", get_size( ( op_reg & 3 ) - 1 ),
                              a & 7, b & 7, ( a >> 6 ) & 7, ( b >> 6 ) & 7,
                              ( a & 0x8000 ) ? 'a' : 'd', ( a >> 12 ) & 7,
                              ( b & 0x8000 ) ? 'a' : 'd', ( b >> 12 ) & 7 );
            }
            else if ( 0x08c0 == ( op & 0xf9c0 ) && ( op & 0x600 ) )
            {
                pc += 2;
                unsigned ext = getui16( pc ), size = ( op_reg & 3 ) - 1;
                tracer.Trace( "cas.%c d%u,d%u,%s\n", get_size( size ), ext & 7, ( ext >> 6 ) & 7,
                              effective_string( ea_mode, ea_reg, size ) );
            }
            else if ( 0x00c0 == ( op & 0xf9c0 ) && 3 != op_reg )
            {
                pc += 2;
                uint16_t ext = getui16( pc );
                tracer.Trace( "%s.%c %s, %c%u\n", ( ext & 0x800 ) ? "chk2" : "cmp2", "bwl"[ op_reg ],
                              effective_string( ea_mode, ea_reg, op_reg ), ( ext & 0x8000 ) ? 'a' : 'd', ( ext >> 12 ) & 7 );
            }
            else if ( 0x003c == op ) // ori to CCR
                tracer.Trace( "ori #%x, ccr\n", getui16( pc + 2 ) & 0xff );
            else if ( 0x007c == op ) // ori to SR
                tracer.Trace( "ori #%x, ssr\n", getui16( pc + 2 ) );
            else if ( 0x023c == op ) // andi to CCR
                tracer.Trace( "andi #%x, ccr\n", getui16( pc + 2 ) & 0xff );
            else if ( 0x027c == op ) // andi to SR
                tracer.Trace( "andi #%x, ssr\n", getui16( pc + 2 ) );
            else if ( 0x0a3c == op ) // eori to CCR
                tracer.Trace( "eori #%x, ccr\n", getui16( pc + 2 ) & 0xff );
            else if ( 0x0a7c == op ) // eori to SR
                tracer.Trace( "eori #%x, ssr\n", getui16( pc + 2 ) );
            else if ( 0 == bits11_8 ) // ori
            {
                uint32_t val = ( 2 == op_size ) ? getui32( pc + 2 ) : ( 1 == op_size ) ? getui16( pc + 2 ) : ( getui16( pc + 2 ) & 0xff );
                pc += ( 2 == op_size ) ? 4 : 2;
                if ( 1 == ea_mode ) // this is invalid on the 68000
                    unhandled();
                tracer.Trace( "ori.%c #%u, %s\n", get_size( op_size ), val, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( 0xa == bits11_8 ) // eori
            {
                uint32_t val = ( 2 == op_size ) ? getui32( pc + 2 ) : ( 1 == op_size ) ? getui16( pc + 2 ) : ( getui16( pc + 2 ) & 0xff );
                pc += ( 2 == op_size ) ? 4 : 2;
                tracer.Trace( "eori.%c #%u, %s\n", get_size( op_size ), val, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( 2 == bits11_8 ) // andi
            {
                uint32_t val = ( 2 == op_size ) ? getui32( pc + 2 ) : ( 1 == op_size ) ? getui16( pc + 2 ) : ( getui16( pc + 2 ) & 0xff );
                pc += ( 2 == op_size ) ? 4 : 2;
                tracer.Trace( "andi.%c #%d, %s\n", get_size( op_size ), val, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( 0xc == bits11_8 ) // cmpi
            {
                uint32_t val = ( 2 == op_size ) ? getui32( pc + 2 ) : ( 1 == op_size ) ? getui16( pc + 2 ) : ( getui16( pc + 2 ) & 0xff );
                pc += ( 2 == op_size ) ? 4 : 2;
                tracer.Trace( "cmpi.%c #%d, %s\n", get_size( op_size ), val, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( 4 == bits11_8 ) // subi
            {
                uint32_t val = ( 2 == op_size ) ? getui32( pc + 2 ) : ( 1 == op_size ) ? getui16( pc + 2 ) : ( getui16( pc + 2 ) & 0xff );
                pc += ( 2 == op_size ) ? 4 : 2;
                tracer.Trace( "subi.%c #%d, %s\n", get_size( op_size ), val, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( 6 == bits11_8 ) // addi
            {
                uint32_t val = ( 2 == op_size ) ? getui32( pc + 2 ) : ( 1 == op_size ) ? getui16( pc + 2 ) : ( getui16( pc + 2 ) & 0xff );
                pc += ( 2 == op_size ) ? 4 : 2;
                tracer.Trace( "addi.%c #%d, %s\n", get_size( op_size ), val, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( opbit( 8 ) && 1 == ea_mode ) // movep
            {
                pc += 2;
                if ( 0 == opbit( 7 ) )
                    tracer.Trace( "movep.%c (%u,a%u), d%u\n", opbit( 6 ) ? 'l' : 'w', getui16( pc ), ea_reg, op_reg );
                else
                    tracer.Trace( "movep.%c d%u, (%u,a%u)\n", opbit( 6 ) ? 'l' : 'w', op_reg, getui16( pc ), ea_reg );
            }
            else if ( 0x20 == bits11_6 ) // btst using address
            {
                pc += 2;
                uint16_t bit_number = ( 0xff & getui16( pc ) );
                tracer.Trace( "btst #%u, %s\n", bit_number, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( 4 == op_mode ) // btst using register
            {
                op_size = 2; // always 32-bit
                tracer.Trace( "btst d%u, %s\n", op_reg, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( 0x22 == bits11_6 ) // bclr using address
            {
                pc += 2;
                uint8_t bitnum = getui16( pc ) & 0xff;
                bitnum %= ( 0 == ea_mode ) ? 32 : 8;
                op_size = 0; // always a byte operation
                tracer.Trace( "bclr.%c #%u, %s\n", ( 0 == ea_mode ) ? 'l' : 'b', bitnum, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( 6 == op_mode ) // bclr using register
                tracer.Trace( "bclr.%c d%u, %s\n", ( 0 == ea_mode ) ? 'l' : 'b', op_reg, effective_string( ea_mode, ea_reg, op_size ) );
            else if ( 0x21 == bits11_6 ) // bchg using address
            {
                pc += 2;
                uint8_t bitnum = getui16( pc ) & 0xff;
                bitnum %= ( 0 == ea_mode ) ? 32 : 8;
                op_size = 0; // always a byte operation
                tracer.Trace( "bchg #%u, %s\n", bitnum, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( 5 == op_mode ) // bchg using rgister
                tracer.Trace( "bchg d%u, %s\n", op_reg, effective_string( ea_mode, ea_reg, op_size ) );
            else if ( 0x23 == bits11_6 ) // bset using address
            {
                pc += 2;
                uint8_t bitnum = getui16( pc ) & 0xff;
                bitnum %= ( 0 == ea_mode ) ? 32 : 8;
                op_size = 0; // always a byte operation
                tracer.Trace( "bset #%u, %s\n", bitnum, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( 7 == op_mode ) // bset using register
                tracer.Trace( "bset d%u, %s\n", op_reg, effective_string( ea_mode, ea_reg, op_size ) );
            else
                unhandled();
            break;
        }
        case 1: // move.b
        case 2: // move.l + movea.l
        case 3: // move.w + movea.w
        {
            uint16_t moves = opbits( 12, 2 );
            op_size = ( 1 == moves ) ? 0 : ( 3 == moves ) ? 1 : 2; // map moves to s
            if ( 1 == op_mode ) // movea.l or movea.w
                tracer.Trace( "movea.%c %s, a%u\n", get_size( op_size ), effective_string( ea_mode, ea_reg, op_size ), op_reg );
            else // move.b / move.w / move.l
            {
                const char * psrc = effective_string( ea_mode, ea_reg, op_size );
                tracer.Trace( "move.%c %s", get_size( op_size ), psrc );
                const char * pdst = effective_string( op_mode, op_reg, op_size );
                tracer.Trace( ", %s\n", pdst );
            }
            break;
        }
        case 4:
        {
            if ( 0x4c00 == ( op & 0xffc0 ) )
            {
                pc += 2;
                unsigned ext = getui16( pc );
                tracer.Trace( "mul%c.l %s,", ( ext & 0x800 ) ? 's' : 'u', effective_string( ea_mode, ea_reg, 2 ) );
                if ( ext & 0x400 )
                    tracer.Trace( "d%u:", ext & 7 );
                tracer.Trace( "d%u\n", ( ext >> 12 ) & 7 );
            }
            else if ( 0x42c0 == ( op & 0xffc0 ) )
                tracer.Trace( "move ccr,%s\n", effective_string( ea_mode, ea_reg, 1 ) );
            else if ( 0x49c0 == ( op & 0xfff8 ) )
                tracer.Trace( "extb.l d%u\n", ea_reg );
            else if ( 0x4808 == ( op & 0xfff8 ) )
                tracer.Trace( "link.l a%u, #%d\n", ea_reg, (int32_t) getui32( pc + 2 ) );
            else if ( 0x4e74 == op )
                tracer.Trace( "rtd #%d\n", (int16_t) getui16( pc + 2 ) );
            else if ( 0x4848 == ( op & 0xfff8 ) )
                tracer.Trace( "bkpt #%u\n", ea_reg );
            else if ( 0x4e73 == op ) // rte
                tracer.Trace( "rte\n" );
            else if ( 0x4e75 == op ) // rts
                tracer.Trace( "rts\n" );
            else if ( 0x4e76 == op ) // trapv
                tracer.Trace( "trapv\n" );
            else if ( 0x4e77 == op ) // rtr
                tracer.Trace( "rtr\n" );
            else if ( 0x4e70 == op ) // reset
                tracer.Trace( "reset\n" );
            else if ( 0x4e72 == op ) // stop
                tracer.Trace( "stop\n" );
            else if ( 0x4e71 == op ) // nop
                tracer.Trace( "nop\n" );
            else if ( 0x4afc == op ) // illegal
                tracer.Trace( "illegal\n" );
            else
            {
                uint16_t bits11_3 = opbits( 3, 9 );
                uint16_t bits11_4 = bits11_3 >> 1;
                uint32_t bits11_6 = bits11_4 >> 2;
                uint32_t bits11_7 = bits11_6 >> 1;
                uint32_t bits11_8 = bits11_7 >> 1;

                if ( 3 == bits11_6 ) // move from sr
                {
                    op_size = 1;
                    tracer.Trace( "move sr, %s\n", effective_string( ea_mode, ea_reg, op_size ) );
                }
                else if ( 0x13 == bits11_6 ) // move to ccr
                {
                    op_size = 1;
                    tracer.Trace( "move %s, ccr\n", effective_string( ea_mode, ea_reg, op_size ) );
                }
                else if ( 0x1b == bits11_6 ) // move to sr
                {
                    op_size = 1;
                    tracer.Trace( "move %s, sr\n", effective_string( ea_mode, ea_reg, op_size ) );
                }
                else if ( 4 == bits11_8 ) // neg
                    tracer.Trace( "neg.%c %s\n", get_size( op_size ), effective_string( ea_mode, ea_reg, op_size ) );
                else if ( 0xe4 == bits11_4 ) // trap
                    tracer.Trace( "trap %#u + 32 = %#u\n", op & 0xf, ( op & 0xf ) + 32 );
                else if ( 0x11 == bits11_7 && 0 == ea_mode ) // ext
                    tracer.Trace( "ext.%c d%u\n", opbit( 6 ) ? 'l' : 'w', ea_reg );
                else if ( 0xa == bits11_8 && 3 != op_size ) // tst. size 3 is tas
                    tracer.Trace( "tst.%c, %s\n", get_size( op_size ), effective_string( ea_mode, ea_reg, op_size ) );
                else if ( 0x1ca == bits11_3 ) // link
                    tracer.Trace( "link a%u, #%d\n", ea_reg, (int32_t) (int16_t) getui16( pc + 2 ) );
                else if ( 0x1cb == bits11_3 ) // unlk
                    tracer.Trace( "unlk a%u\n", ea_reg );
                else if ( 0x21 == bits11_6 && 0 == ea_mode ) // swap
                    tracer.Trace( "swap d%u\n", ea_reg );
                else if ( 0x21 == bits11_6 ) // pea
                    tracer.Trace( "pea %s\n", effective_string( ea_mode, ea_reg, op_size ) );
                else if ( 0x3a == bits11_6 ) // jsr
                {
                    tracer.Trace( "jsr %s  ;  ", effective_string( ea_mode, ea_reg, op_size ) );
                    uint8_t * pb = (uint8_t *) getmem( aregs[ 7 ] );
                    tracer.Trace( "%02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n", pb[0], pb[1], pb[2], pb[3], pb[4], pb[5], pb[6], pb[7], pb[8], pb[9] );
                }
                else if ( 0x3b == bits11_6 ) // jmp
                    tracer.Trace( "jmp %s\n", effective_string( ea_mode, ea_reg, op_size ) );
                else if ( 0x22 == ( 0x2e & bits11_6 ) ) // movem
                {
                    bool memory_to_register = opbit( 10 );
                    bool size_long = opbit( 6 );
                    char size_c = size_long ? 'l' : 'w';
                    pc += 2;
                    if ( 4 == ea_mode && !memory_to_register ) // pre decrement, register to memory
                        tracer.Trace( "movem.%c %s, -(a%u)\n", size_c, movem_a7_d0( getui16( pc ) ), ea_reg );
                    else if ( 3 == ea_mode && memory_to_register ) // post increment, memory to register
                        tracer.Trace( "movem.%c (a%u)+, %s\n", size_c, ea_reg, movem_d0_a7( getui16( pc ) ) );
                    else if ( memory_to_register ) // list, ea   == memory to register
                    {
                        const char * pregs = movem_d0_a7( getui16( pc ) ); // control mode is always d0..a7 == 0..15
                        tracer.Trace( "movem.%c %s, %s\n", size_c, effective_string( ea_mode, ea_reg, op_size ), pregs );
                    }
                    else // ea, list   == register to memory
                    {
                        const char * pregs = movem_d0_a7( getui16( pc ) ); // control mode is always d0..a7
                        tracer.Trace( "movem.%c %s, %s\n", size_c, pregs, effective_string( ea_mode, ea_reg, op_size ) );
                    }
                }
                else if ( 7 == ( 7 & bits11_6 ) ) // lea
                    tracer.Trace( "lea %s, a%u\n", effective_string( ea_mode, ea_reg, op_size ), op_reg );
                else if ( opbit( 8 ) && !opbit( 6 ) ) // chk
                {
                    op_size = opbit( 7 ) ? 1 : 2;
                    tracer.Trace( "chk.%c %s, d%u\n", opbit( 7 ) ? 'w' : 'l', effective_string( ea_mode, ea_reg, op_size ), op_reg );
                }
                else if ( 2 == bits11_8 && 3 != op_size ) // clr. size 3 is move from ccr on the 68010+
                    tracer.Trace( "clr.%c %s\n", get_size( op_size ), effective_string( ea_mode, ea_reg, op_size ) ); // documentation is ambiguous, but apparently only .w is supported
                else if ( 0 == bits11_8 ) // negx
                    tracer.Trace( "negx.%c %s\n", get_size( op_size ), effective_string( ea_mode, ea_reg, op_size ) );
                else if ( 6 == bits11_8 ) // not
                    tracer.Trace( "not.%c %s\n", get_size( op_size ), effective_string( ea_mode, ea_reg, op_size ) );
                else if ( 0x31 == bits11_6 ) // divu.l / divs.l / divul.l / divsl.l (68020+)
                {
                    pc += 2;
                    uint16_t extension = getui16( pc );
                    uint16_t dr = extension & 7;
                    uint16_t dq = ( extension >> 12 ) & 7;
                    char sign = ( extension & 0x800 ) ? 's' : 'u';
                    if ( extension & 0x400 )
                        tracer.Trace( "div%c.l %s, d%u:d%u\n", sign, effective_string( ea_mode, ea_reg, 2 ), dr, dq );
                    else if ( dr == dq )
                        tracer.Trace( "div%c.l %s, d%u\n", sign, effective_string( ea_mode, ea_reg, 2 ), dq );
                    else
                        tracer.Trace( "div%cl.l %s, d%u:d%u\n", sign, effective_string( ea_mode, ea_reg, 2 ), dr, dq );
                }
                else if ( 0xe6 == bits11_4 ) // move usp
                {
                    if ( opbit( 3 ) )
                        tracer.Trace( "move usp, a%u\n", ea_reg );
                    else
                        tracer.Trace( "move a%u, usp\n", ea_reg );
                }
                else if ( 0x20 == bits11_6 ) // nbcd
                {
                    op_size = 0;
                    tracer.Trace( "nbcd %s\n", effective_string( ea_mode, ea_reg, op_size ) );
                }
                else if ( 0x2b == bits11_6 ) // tas
                    tracer.Trace( "tas %s\n", effective_string( ea_mode, ea_reg, 0 ) );
                else
                    unhandled();
            }
            break;
        }
        case 5: // addq / subq / Scc / DBcc
        {
            if ( 3 == op_size && 7 == ea_mode && ea_reg >= 2 && ea_reg <= 4 )
            {
                unsigned cc = opbits( 8, 4 );
                tracer.Trace( "trap%s", cc < 2 ? ( cc ? "f" : "t" ) : condition_string( cc ) );
                if ( 2 == ea_reg )
                    tracer.Trace( ".w #%x", getui16( pc + 2 ) );
                if ( 3 == ea_reg )
                    tracer.Trace( ".l #%x", getui32( pc + 2 ) );
                tracer.Trace( "\n" );
            }
            else if ( 1 == ea_mode && 3 == op_size ) // DBcc
            {
                uint16_t condition = opbits( 8, 4 );
                int16_t displacement = (int16_t) getui16( pc + 2 );
                tracer.Trace( "db%s d%u, %d\n", condition_string( condition ), ea_reg, displacement + 2 );
            }
            else if ( 3 == op_size ) // Scc
            {
                uint16_t condition = opbits( 8, 4 );
                op_size = 0; // size is always byte
                tracer.Trace( "s%s %s\n", condition_string( condition ), effective_string( ea_mode, ea_reg, op_size ) );
            }
            else if ( opbit( 8 ) ) // subq
            {
                uint32_t data = op_reg;
                if ( 0 == data )
                    data = 8;
                tracer.Trace( "subq.%c #%u, %s\n", get_size( op_size ), data, effective_string( ea_mode, ea_reg, op_size ) );
            }
            else // addq
            {
                uint32_t data = op_reg;
                if ( 0 == data )
                    data = 8;
                tracer.Trace( "addq.%c #%u, %s\n", get_size( op_size ), data, effective_string( ea_mode, ea_reg, op_size ) );
            }
            break;
        }
        case 6: // bra / bsr / bcc
        {
            uint16_t condition = opbits( 8, 4 );
            int32_t displacement = (int8_t) op;
            if ( !displacement )
                displacement = (int16_t) getui16( pc + 2 );
            else if ( -1 == displacement )
                displacement = (int32_t) getui32( pc + 2 );
            tracer.Trace( "b%s %d\n", condition_string( condition ), (int32_t) ( 2u + displacement ) );
            break;
        }
        case 7: // moveq
        {
            if ( opbit( 8 ) )
                unhandled();  // it's not a 68000 instruction if this bit is set

            uint32_t data = (int8_t) opbits( 0, 8 );
            tracer.Trace( "moveq #%d, d%u\n", data, op_reg );
            break;
        }
        case 8: // divu / divs / sbcd / or
        {
            uint16_t bits8_4 = opbits( 4, 5 );

            if ( 0x10 == bits8_4 ) // sbcd
            {
                if ( opbit( 3 ) ) // address register mode
                    tracer.Trace( "sbcd -(a%u), -(a%u)\n", ea_reg, op_reg );
                else // data register mode
                    tracer.Trace( "sbcd d%u, d%u\n", ea_reg, op_reg );
            }
            else if ( ( 5 == op_mode || 6 == op_mode ) && ea_mode <= 1 )
                tracer.Trace( ea_mode ? "%s -(a%u), -(a%u), #%x\n" : "%s d%u, d%u, #%x\n",
                              5 == op_mode ? "pack" : "unpk", ea_reg, op_reg, getui16( pc + 2 ) );
            else if ( 3 == op_mode ) // divu
            {
                op_size = 1; // word operation
                tracer.Trace( "divu.w %s, d%u\n", effective_string( ea_mode, ea_reg, op_size ), op_reg );
            }
            else if ( 7 == op_mode ) // divs
            {
                op_size = 1; // word operation
                tracer.Trace( "divs.w %s, d%u\n", effective_string( ea_mode, ea_reg, op_size ), op_reg );
            }
            else // or
            {
                if ( opbit( 8 ) )
                    tracer.Trace( "or.%c d%u, %s\n", get_size( op_size ), op_reg, effective_string( ea_mode, ea_reg, op_size ) );
                else
                    tracer.Trace( "or.%c %s, d%u\n", get_size( op_size ), effective_string( ea_mode, ea_reg, op_size ), op_reg );
            }
            break;
        }
        case 0x9: // sub / subx / suba
        {
            if ( 3 == op_size ) // suba
            {
                op_size = opbit( 8 ) ? 2 : 1;
                tracer.Trace( "suba.%c %s, a%u\n", opbit( 8 ) ? 'l' : 'w', effective_string( ea_mode, ea_reg, op_size ), op_reg );
            }
            else if ( 0 == opbits( 4, 2 ) && opbit( 8 ) ) // subx
            {
                if ( opbit( 3 ) ) // true if both operands are memory with a register predecrement mode, false if both are d registers
                    tracer.Trace( "subx.%c -(a%u), -(a%u)\n", get_size( op_size ), ea_reg, op_reg );
                else
                    tracer.Trace( "subx.%c d%u, d%u\n", get_size( op_size ), ea_reg, op_reg );
            }
            else // sub
            {
                if ( 0 == ( op_mode & 4 ) ) // // Dn - <ea> => Dn
                    tracer.Trace( "sub.%c %s, d%u\n", get_size( op_size ), effective_string( ea_mode, ea_reg, op_size ), op_reg );
                else // <ea> - Dn => <ea>
                    tracer.Trace( "sub.%c d%u, %s\n", get_size( op_size ), op_reg, effective_string( ea_mode, ea_reg, op_size ) );
            }
            break;
        }
        case 0xa: // unimplemented instruction a-line trap (macOS used this for system calls)
        {
            tracer.Trace( "a line\n" );
            break;
        }
        case 0xb: // eor, cmpm, cmp, cmpa
        {
            if ( 3 == op_size ) // cmpa
            {
                uint16_t bit8 = opbit( 8 );
                op_size = bit8 ? 2 : 1;
                tracer.Trace( "cmpa.%c %s, a%u\n", bit8 ? 'l' : 'w', effective_string( ea_mode, ea_reg, op_size ), op_reg );
            }
            else if ( op_mode <= 2 ) // cmp
                tracer.Trace( "cmp.%c %s, d%u\n", ( 0 == op_mode ) ? 'b' : ( 1 == op_mode ) ? 'w' : 'l', effective_string( ea_mode, ea_reg, op_size ), op_reg );
            else if ( 1 == ea_mode ) // cmpm
                tracer.Trace( "cmpm.%c (a%u)+, (a%u)+\n", get_size( op_size ), ea_reg, op_reg );
            else // eor
                tracer.Trace( "eor.%c d%u, %s\n", get_size( op_size ), op_reg, effective_string( ea_mode, ea_reg, op_size ) );
            break;
        }
        case 0xc: // mulu / muls / abcd / exg / and
        {
            uint16_t bit8 = op_mode >> 2; // opbit( 8 );
            uint16_t bits5_4 = ea_mode >> 1;

            if ( 4 == op_mode && 0 == bits5_4 ) // abcd
            {
                if ( opbit( 3 ) ) // address register mode
                    tracer.Trace( "abcd -(a%u), -(a%u)\n", ea_reg, op_reg );
                else // data register mode
                    tracer.Trace( "abcd d%u, d%u\n", ea_reg, op_reg );
            }
            else if ( 3 == op_mode ) // mulu
            {
                op_size = 1;
                tracer.Trace( "mulu.w %s, d%u\n", effective_string( ea_mode, ea_reg, op_size ), op_reg );
            }
            else if ( 7 == op_mode ) // muls
            {
                op_size = 1;
                tracer.Trace( "muls.w %s, d%u\n", effective_string( ea_mode, ea_reg, op_size ), op_reg );
            }
            else if ( bit8 && 0 == bits5_4 ) // exg
            {
                uint16_t the_op_mode = opbits( 3, 5 );
                if ( 8 == the_op_mode )
                    tracer.Trace( "exg d%u, d%u\n", op_reg, ea_reg );
                else if ( 9 == the_op_mode )
                    tracer.Trace( "exg d%u, a%u\n", op_reg, ea_reg );
                else if ( 0x11 == the_op_mode )
                    tracer.Trace( "exg a%u, a%u\n", op_reg, ea_reg );
                else
                    unhandled();
            }
            else // and
            {
                if ( bit8 )
                    tracer.Trace( "and.%c d%u, %s\n", get_size( op_size ), op_reg, effective_string( ea_mode, ea_reg, op_size ) );
                else
                    tracer.Trace( "and.%c %s, d%u\n", get_size( op_size ), effective_string( ea_mode, ea_reg, op_size ), op_reg );
            }
            break;
        }
        case 0xd: // add / addx / adda
        {
            if ( 3 == op_size ) // adda
            {
                op_size = opbit( 8 ) ? 2 : 1;
                tracer.Trace( "adda.%c %s, a%u\n", opbit( 8 ) ? 'l' : 'w', effective_string( ea_mode, ea_reg, op_size ), op_reg );
            }
            else if ( 0 == opbits( 4, 2 ) && opbit( 8 ) ) // addx
            {
                if ( opbit( 3 ) ) // true if both operands are memory with a register predecrement mode, false if both are d registers
                    tracer.Trace( "addx.%c -(a%u), -(a%u)\n", get_size( op_size ), ea_reg, op_reg );
                else
                    tracer.Trace( "addx.%c d%u, d%u\n", get_size( op_size ), ea_reg, op_reg );
            }
            else // add
            {
                if ( 0 != ( op_mode & 4 ) ) // Dn + <ea> => ea
                    tracer.Trace( "add.%c d%u, %s\n", get_size( op_size ), op_reg, effective_string( ea_mode, ea_reg, op_size ) );
                else // <ea> + Dn => Dn
                    tracer.Trace( "add.%c %s, d%u\n", get_size( op_size ), effective_string( ea_mode, ea_reg, op_size ), op_reg );
            }
            break;
        }
        case 0xe: // asl / asr / lsl / lsr / ROXL / ROXR / ROL / ROR
        {
            char cdir = opbit( 8 ) ? 'l' : 'r';

            if ( 3 == op_size && op_reg > 3 )
            {
                static const char * names[] = { "bftst", "bfextu", "bfchg", "bfexts", "bfclr", "bfffo", "bfset", "bfins" };
                unsigned kind = ( op >> 8 ) & 7;
                pc += 2;
                unsigned ext = getui16( pc ), width = ext & 31;
                tracer.Trace( "%s ", names[ kind ] );
                if ( 7 == kind )
                    tracer.Trace( "d%u,", ( ext >> 12 ) & 7 );
                tracer.Trace( "%s{", effective_string( ea_mode, ea_reg, 0 ) );
                if ( ext & 0x800 )
                    tracer.Trace( "d%u:", ( ext >> 6 ) & 7 );
                else
                    tracer.Trace( "%u:", ( ext >> 6 ) & 31 );
                if ( ext & 32 )
                    tracer.Trace( "d%u}", ext & 7 );
                else
                    tracer.Trace( "%u}", width ? width : 32 );
                if ( 1 == kind || 3 == kind || 5 == kind )
                    tracer.Trace( ",d%u", ( ext >> 12 ) & 7 );
                tracer.Trace( "\n" );
            }
            else if ( 0 == op_reg && 3 == op_size ) // ASd memory
                tracer.Trace( "as%c.w %s\n", cdir, effective_string( ea_mode, ea_reg, op_size ) );
            else if ( 1 == op_reg && 3 == op_size ) // LSd memory
                tracer.Trace( "ls%c.w %s\n", cdir, effective_string( ea_mode, ea_reg, op_size ) );
            else if ( 2 == op_reg && 3 == op_size ) // ROXd memory
                tracer.Trace( "rox%c.w %s\n", cdir, effective_string( ea_mode, ea_reg, op_size ) );
            else if ( 3 == op_reg && 3 == op_size ) // ROd memory
                tracer.Trace( "ro%c.w %s\n", cdir, effective_string( ea_mode, ea_reg, op_size ) );
            else
            {
                uint16_t bits4_3 = opbits( 3, 2 );
                const char * shift_type;

                if ( 0 == bits4_3 ) // ASd
                    shift_type = "as";
                else if ( 1 == bits4_3 ) // LSd
                    shift_type = "ls";
                else if ( 2 == bits4_3 ) // ROXd
                    shift_type = "rox";
                else // if ( 3 == bits4_3 ) // ROd
                    shift_type = "ro";

                if ( opbit( 5 ) )
                    tracer.Trace( "%s%c.%c d%u, d%u\n", shift_type, cdir, get_size( op_size ), op_reg, ea_reg );
                else // immediate
                {
                    uint16_t shift = ( 0 == op_reg ) ? 8 : op_reg; // only used if is_imm
                    tracer.Trace( "%s%c.%c #%u, d%u\n", shift_type, cdir, get_size( op_size ), shift, ea_reg );
                }
            }
            break;
        }
        case 0xf: // unimplemented instruction f-line trap
        {
            tracer.Trace( "f line\n" );
            break;
        }
        default:
            unhandled();
    }

    //tracer.Trace( "28408c0: " ); tracer.TraceBinaryData( getmem( 0x28408c0 ), 4, 4 );

    pc = save_pc;
} //trace_state

template < typename T, typename W > inline void m68000::set_flags( T a, T b, T result, W result_wide, bool setx, bool xbehavior, bool addition )
{
    // test bits with constant masks rather than shifting them into place; on cpus like the 68000 a shift costs a cycle per bit

    assert( sizeof( W ) == ( 2 * sizeof( T ) ) );
    const T signbit = (T) ( (T) 1 << ( sizeof( T ) * 8 - 1 ) );

    T overflow = addition ? (T) ( ~( a ^ b ) & ( a ^ result ) )  // operands have the same sign, which differs from the result
                          : (T) ( ( a ^ b ) & ( a ^ result ) );  // operands have different signs and the result's sign differs from a
    bool carry = ( 0 != ( result_wide & ( ( (W) signbit ) << 1 ) ) );

    uint16_t flags = 0;
    if ( 0 != ( result & signbit ) )
        flags |= 0x0008;
    if ( 0 != ( overflow & signbit ) )
        flags |= 0x0002;
    if ( carry )
        flags |= setx ? 0x0011 : 0x0001;

    uint16_t mask = setx ? 0x001b : 0x000b; // x (if set), n, v, c

    if ( xbehavior ) // addx, subx, negx: z is cleared if the result is non-zero, otherwise unchanged
    {
        if ( 0 != result )
            mask |= 0x0004;
    }
    else
    {
        mask |= 0x0004;
        if ( 0 == result )
            flags |= 0x0004;
    }

    sr = (uint16_t) ( ( sr & ~mask ) | flags );
} //set_flags

template <typename T> using double_width_t =
    typename std::conditional<sizeof(T) == 1, uint16_t,
    typename std::conditional<sizeof(T) == 2, uint32_t,
    typename std::conditional<sizeof(T) == 4, uint64_t,
    uint64_t >::type>::type>::type;

template <typename T> always_inlined T m68000::do_add( T a, T b, bool setx, bool addx )
{
    double_width_t<T> result_wide = (double_width_t<T>) a + (double_width_t<T>) b + ( addx ? (double_width_t<T>) flag_x() : 0 );
    T result = (T) result_wide;

    set_flags( a, b, result, result_wide, setx, addx, true );

    return result;
} //do_add

template <typename T> always_inlined T m68000::do_sub( T a, T b, bool setx, bool subx )
{
    double_width_t<T> result_wide = (double_width_t<T>) a - (double_width_t<T>) b - ( subx ? (double_width_t<T>) flag_x() : 0 );
    T result = (T) result_wide;

    set_flags( a, b, result, result_wide, setx, subx, false );

    return result;
} //do_sub

// Apply decimal corrections to the binary result, including the carry
// between nibbles. Z is sticky across a multi-byte operation.
uint8_t m68000::bcd_add( uint8_t a, uint8_t b )
{
    unsigned x = flag_x();
    unsigned raw = a + b + x;
    unsigned adjusted = raw + ( ( a & 15 ) + ( b & 15 ) + x > 9 ? 6 : 0 );
    bool carry = adjusted > 0x9f;
    uint8_t result = adjusted + ( carry ? 0x60 : 0 );
    setflags_cx( carry );
    setflag_n( result & 0x80 );
    setflag_v( ( ~raw & result & 0x80 ) != 0 );
    if ( result ) setflag_z( false );
    return result;
}

uint8_t m68000::bcd_sub( uint8_t a, uint8_t b )
{
    int x = flag_x();
    int raw = a - b - x;
    int adjusted = raw - ( ( a & 15 ) < ( b & 15 ) + x ? 6 : 0 );
    bool borrow = raw < 0;
    uint8_t result = adjusted - ( borrow ? 0x60 : 0 );
    setflags_cx( adjusted < 0 );
    setflag_n( result & 0x80 );
    setflag_v( ( raw & ~result & 0x80 ) != 0 );
    if ( result ) setflag_z( false );
    return result;
}

// bit N of entry c is set when condition c is true for NZVC == N (the low 4 bits of sr)

static const uint16_t condition_table[ 16 ] =
{
    0xffff, // t  -- normal branch. also, dbt
    0x0000, // f  -- subroutine. also, dbf
    0x0505, // hi -- !c && !z
    0xfafa, // ls -- c || z
    0x5555, // cc -- !c
    0xaaaa, // cs -- c
    0x0f0f, // ne -- !z
    0xf0f0, // eq -- z
    0x3333, // vc -- !v
    0xcccc, // vs -- v
    0x00ff, // pl -- !n
    0xff00, // mi -- n
    0xcc33, // ge -- n == v
    0x33cc, // lt -- n != v
    0x0c03, // gt -- !z && ( n == v )
    0xf3fc, // le -- z || ( n != v )
};

inline bool m68000::check_condition( uint16_t c )
{
    return ( 0 != ( 1 & ( condition_table[ c & 0xf ] >> ( sr & 0xf ) ) ) );
} //check_condition

static const char * get_vector( uint16_t vector )
{
    switch( vector )
    {
        case  0: return "(not a vector) reset sp";
        case  1: return "(not a vector) reset pc";
        case  2: return "bus error";
        case  3: return "address error";
        case  4: return "illegal instruction";
        case  5: return "division by zero";
        case  6: return "chk instruction out of bounds";
        case  7: return "trapv / trapcc";
        case 14: return "format error";
        case  8: return "privilege violation";
        case  9: return "trace";
        case 10: return "unimplemented instruction line A"; // macos system calls
        case 11: return "unimplemented instruction line F";
        default: return "unknown";
    }
    assume_false;
} //get_vector

bool m68000::handle_trap( uint16_t vector, uint32_t pc_return )
{
    if ( 0 != base ) // likely running an .elf executable built with a modern compiler; not cpm 68k.
    {
        tracer.Trace( "base isn't 0 so no trap vectors are available\n" );
        return false;
    }

    if ( 5 == vector && 0 == getui32( vector * 4 ) ) // if divide by 0 and no vector is available, let the poor app run. real CPUs don't do this.
    {
        tracer.Trace( "divide by 0 but no handler is available, so ignoring\n" );
        return false;
    }

    if ( 0 == getui32( vector * 4 ) )
    {
        tracer.Trace( "no trap handler for %u == %s\n", vector, get_vector( vector ) );
        printf( "no trap handler for %u == %s\n", vector, get_vector( vector ) );
        emulator_hard_termination( *this, "trap vector entry is null.", vector );
    }

    // On a word divide trap, clear NZVC before stacking SR. Leave the
    // application fallback unchanged when no vector is installed.
    if ( 5 == vector && ( op & 0xf0c0 ) == 0x80c0 )
        sr &= ~0xf;
    uint16_t original_sr = sr;
    set_supervisor_state();
    setflag_t( false );
    push( pc_return );
    push16( original_sr );
    pc = getui32( vector * 4 );
    tracer.Trace( "invoked trap %u == %s\n", vector, get_vector( vector ) );
    return true;
} //handle_trap

static inline bool msb_width( uint32_t v, uint8_t width )
{
    assert( 8 == width || 16 == width || 32 == width );
    const uint32_t mask = ( 32 == width ) ? 0x80000000 : ( 16 == width ) ? 0x8000 : 0x80;
    return ( 0 != ( v & mask ) );
} //msb_width

static inline bool asl_sign_changed( uint32_t orig, uint8_t width, uint32_t count ) // did the sign change at any point during the ASL?
{
    if ( 0 == count )
        return false;
    if ( count >= width )
        return ( 0 != orig );
    const uint32_t n = count + 1;
    const uint32_t top = orig >> ( width - n );
    const uint32_t mask = ( 32 == n ) ? 0xffffffffu : ( ( 1u << n ) - 1u );
    return ( 0 != top && mask != top );
} //asl_sign_changed

static inline uint32_t do_lsl( uint32_t value, uint8_t width, uint32_t count, bool &last_out )
{
    if ( 0 == count )
        return value;

    if ( count >= width )
    {
        last_out = ( count == width ) && ( 0 != ( value & 1 ) );
        return 0;
    }

    last_out = ( 0 != ( ( value >> ( width - count ) ) & 1 ) );
    return ( value << count );
} //do_lsl

static inline uint32_t do_lsr( uint32_t value, uint8_t width, uint32_t count, bool &last_out )
{
    if ( 0 == count )
        return value;

    if ( count >= width )
    {
        last_out = ( count == width ) && msb_width( value, width );
        return 0;
    }

    last_out = ( 0 != ( ( value >> ( count - 1 ) ) & 1 ) );
    return ( value >> count );
} //do_lsr

static inline uint32_t do_asr( uint32_t value, uint8_t width, uint32_t count, bool &last_out )
{
    if ( 0 == count )
        return value;

    uint32_t width_mask = ( 32 == width ) ? 0xffffffff : ( 16 == width ) ? 0xffff : 0xff;
    const bool sign = msb_width( value, width );
    if ( count >= width )
    {
        last_out = sign;
        return sign ? width_mask : 0;
    }

    last_out = ( 0 != ( ( value >> ( count - 1 ) ) & 1 ) );
    uint32_t result = ( value >> count );
    if ( sign )
        result |= ( width_mask & ~( ( 1u << ( width - count ) ) - 1u ) );
    return result;
} //do_asr

static inline uint32_t do_rol( uint32_t value, uint8_t width, uint32_t count, bool &carry )
{
    const uint32_t n = ( count % width );
    if ( 0 == n )
    {
        if ( 0 != count )
            carry = ( 0 != ( value & 1 ) );
        return value;
    }

    uint32_t result = ( ( value << n ) | ( value >> ( width - n ) ) );
    carry = ( 0 != ( result & 1 ) );
    return result;
} //do_rol

static inline uint32_t do_ror( uint32_t value, uint8_t width, uint32_t count, bool &carry )
{
    const uint32_t n = ( count % width );
    if ( 0 == n )
    {
        if ( 0 != count )
            carry = msb_width( value, width );
        return value;
    }

    uint32_t result = ( ( value >> n ) | ( value << ( width - n ) ) );
    carry = msb_width( result, width );
    return result;
} //do_ror

static inline uint32_t do_roxl( uint32_t value, uint8_t width, uint32_t count, bool &x )
{
    const uint32_t ring = width + 1;
    const uint32_t n = ( count % ring );
    if ( 0 == n )
        return value;

    const uint64_t mask = ( 1ull << ring ) - 1;
    uint64_t ext = ( ( (uint64_t) value ) << 1 ) | ( x ? 1 : 0 );
    ext &= mask;

    uint64_t rot = ( ( ext << n ) | ( ext >> ( ring - n ) ) ) & mask;
    x = ( 0 != ( rot & 1ull ) );
    return (uint32_t) ( ( rot >> 1 ) );
} //do_roxl

static inline uint32_t do_roxr( uint32_t value, uint8_t width, uint32_t count, bool &x )
{
    const uint32_t ring = width + 1;
    const uint32_t n = ( count % ring );
    if ( 0 == n )
        return value;

    const uint64_t mask = ( 1ull << ring ) - 1;
    uint64_t ext = ( ( (uint64_t) ( x ? 1ull : 0ull ) ) << width ) | (uint64_t) value;
    ext &= mask;

    uint64_t rot = ( ( ext >> n ) | ( ext << ( ring - n ) ) ) & mask;
    x = ( 0 != ( ( rot >> width ) & 1ull ) );
    return (uint32_t) rot;
} //do_roxr

void m68000::save_rotate( uint16_t ea_reg, uint16_t op_size, uint32_t result ) // don't modify upper bits for 8 and 16 bit rotations
{
    if ( 0 == op_size )
    {
        dregs[ ea_reg ].b = (uint8_t) result;
        set_nz8( (uint8_t) result );
    }
    else if ( 1 == op_size )
    {
        dregs[ ea_reg ].w = (uint16_t) result;
        set_nz16( (uint16_t) result );
    }
    else
    {
        dregs[ ea_reg ].l = result;
        set_nz32( result );
    }
} //save_rotate

// CAS and CAS2 run as a single guest instruction. Read both operands before
// updating either, since the address and data registers may overlap.
void m68000::compare_and_swap()
{
    unsigned size = ( ( op >> 9 ) & 3 ) - 1;
    bool pair = 0x0cfc == op || 0x0efc == op;
    unsigned count = pair ? 2 : 1;
    uint16_t ext[ 2 ];
    uint32_t address[ 2 ], data[ 2 ];

    for ( unsigned i = 0; i < count; ++i )
    {
        pc += 2;
        ext[ i ] = getui16( pc );
        if ( pair )
        {
            unsigned n = ext[ i ] >> 12;
            address[ i ] = n < 8 ? dregs[ n ].l : aregs[ n - 8 ];
        }
        else
        {
            unsigned mode = ( op >> 3 ) & 7, reg = op & 7;
            if ( mode < 2 || ( 7 == mode && reg > 1 ) )
                unhandled();
            address[ i ] = effective_address( mode, reg, size );
        }
    }

    for ( unsigned i = 0; i < count; ++i )
    {
        if ( 0 == size )
            data[ i ] = getui8( address[ i ] );
        else if ( 1 == size )
            data[ i ] = getui16( address[ i ] );
        else
            data[ i ] = getui32( address[ i ] );
    }

    for ( unsigned i = 0; i < count; ++i )
    {
        const auto & compare = dregs[ ext[ i ] & 7 ];
        if ( 0 == size )
            do_sub( (uint8_t) data[ i ], compare.b, false, false );
        else if ( 1 == size )
            do_sub( (uint16_t) data[ i ], compare.w, false, false );
        else
            do_sub( data[ i ], compare.l, false, false );

        if ( !flag_z() )
        {
            // The first operand wins if both compare registers are identical.
            for ( int j = (int) count - 1; j >= 0; --j )
            {
                auto & dest = dregs[ ext[ j ] & 7 ];
                if ( 0 == size )
                    dest.b = (uint8_t) data[ j ];
                else if ( 1 == size )
                    dest.w = (uint16_t) data[ j ];
                else
                    dest.l = data[ j ];
            }
            return;
        }
    }

    for ( unsigned i = 0; i < count; ++i )
    {
        uint32_t value = dregs[ ( ext[ i ] >> 6 ) & 7 ].l;
        if ( 0 == size )
            setui8( address[ i ], (uint8_t) value );
        else if ( 1 == size )
            setui16( address[ i ], (uint16_t) value );
        else
            setui32( address[ i ], value );
    }
} //compare_and_swap

// A type-zero module shares the caller's stack. An access-level change
// requires external hardware, which this application emulator lacks.
void m68000::module_control()
{
    unsigned mode = ( op >> 3 ) & 7, reg = op & 7;
    uint32_t sp = aregs[ 7 ], start = pc;

    auto format_error = [ & ]()
    {
        if ( !handle_trap( 14, start ) )
            emulator_hard_termination( *this, "unsupported module format", start );
    };

    if ( mode < 2 ) // RTM
    {
        unsigned flags = getui16( sp );
        if ( flags & 0x7f00 )
            return format_error();
        unsigned ccr = getui16( sp + 2 ) & 31, count = getui16( sp + 4 ) & 255;
        uint32_t caller = ( flags & 0x8000 ) ? getui32( sp + 20 ) : sp + 24;
        ( mode ? aregs[ reg ] : dregs[ reg ].l ) = getui32( sp + 16 );
        aregs[ 7 ] = caller + count;
        sr = ( sr & ~31 ) | ccr;
        pc = getui32( sp + 12 );
        return;
    }

    if ( 3 == mode || 4 == mode || ( 7 == mode && reg > 3 ) )
        unhandled();

    pc += 2;
    unsigned count = getui16( pc ) & 255;
    uint32_t desc = effective_address( mode, reg, 2 );
    uint32_t control = getui32( desc );
    if ( control & 0x7f00ffff )
        return format_error();

    uint32_t entry = getui32( desc + 4 ), data = getui32( desc + 8 );
    unsigned n = getui16( entry ) >> 12;
    uint32_t & rn = n < 8 ? dregs[ n ].l : aregs[ n - 8 ];
    uint32_t frame = sp - 24;

    setui16( frame, ( control >> 16 ) & 0x8000 );
    setui16( frame + 2, sr & 31 );
    setui32( frame + 4, count << 16 );
    setui32( frame + 8, desc );
    setui32( frame + 12, pc + 2 );
    setui32( frame + 16, rn );
    if ( control & 0x80000000 )
        setui32( frame + 20, sp );

    rn = data;
    aregs[ 7 ] = frame;
    pc = entry + 2;
} //module_control

#ifdef _WIN32
__declspec(noinline)
#endif
void m68000::unhandled()
{
    printf( "unhandled op %x\n", op );
    tracer.Trace( "unhandled op %x\n", op );
    handle_trap( 4, pc ); // 4 is illegal instruction.
    emulator_hard_termination( *this, "opcode not handled:", op ); // there won't be a a handler for gcc apps so terminate
} //unhandled

#if defined( NDEBUG ) && !defined( M68_NO_FAST_PATH )
// Condition codes while run_fast runs. run_fast keeps these in a local the compiler can hold
// in registers, so instructions don't each wait on the previous one's read-modify-write of sr.
// C and V are computed as bits; N and Z are left in the values they come from. sr is updated
// only when run_fast returns or an instruction needs it.
struct m68000::fast_flags
{
    uint32_t n;  // N is bit 31
    uint32_t z;  // Z is set when this is 0
    uint32_t cv; // V in bit 1, C in bit 0
    uint32_t x;  // X in its sr position (0x10)

    void load( uint16_t sr )
    {
        n = ( sr & 8 ) ? 0x80000000 : 0;
        z = ( sr & 4 ) ? 0 : 1;
        cv = sr & 3;
        x = sr & 0x10;
    }

    uint32_t nzvc() const { return ( ( n >> 31 ) << 3 ) | ( ( 0 == z ) ? 4 : 0 ) | cv; }

    void store( uint16_t & sr ) const { sr = (uint16_t) ( ( sr & ~0x1f ) | x | nzvc() ); }

    bool condition( uint16_t c ) const
    {
        // Test only the lazy flags each condition needs, without packing NZVC.
        switch ( c & 0xf )
        {
            case 0: return true;
            case 1: return false;
            case 2: return 0 != z && 0 == ( cv & 1 ); // hi
            case 3: return 0 == z || 0 != ( cv & 1 ); // ls
            case 4: return 0 == ( cv & 1 ); // cc
            case 5: return 0 != ( cv & 1 ); // cs
            case 6: return 0 != z; // ne
            case 7: return 0 == z; // eq
            case 8: return 0 == ( cv & 2 ); // vc
            case 9: return 0 != ( cv & 2 ); // vs
            case 10: return 0 == ( n >> 31 ); // pl
            case 11: return 0 != ( n >> 31 ); // mi
            case 12: return ( n >> 31 ) == ( cv >> 1 ); // ge
            case 13: return ( n >> 31 ) != ( cv >> 1 ); // lt
            case 14: return 0 != z && ( n >> 31 ) == ( cv >> 1 ); // gt
            default: return 0 == z || ( n >> 31 ) != ( cv >> 1 ); // le
        }
    }

    template <typename T> static uint32_t sign_extend( T value )
    {
        return ( 1 == sizeof( T ) ) ? (uint32_t) (int32_t) (int8_t) value : ( 2 == sizeof( T ) ) ? (uint32_t) (int32_t) (int16_t) value : (uint32_t) value;
    }

    template <typename T> void logic( T value ) // V and C cleared; X unchanged
    {
        n = sign_extend<T>( value );
        z = value;
        cv = 0;
    }

    template <typename T> T add( T left, T right ) // also sets X
    {
        const T result = (T) ( left + right );
        const uint32_t carry = ( result < left );
        const uint32_t overflow = sign_extend<T>( (T) ( ~( left ^ right ) & ( left ^ result ) ) ) >> 31;
        n = sign_extend<T>( result );
        z = result;
        cv = ( overflow << 1 ) | carry;
        x = carry << 4;
        return result;
    }

    template <typename T> T sub( T left, T right, bool setx ) // cmp leaves X alone
    {
        const T result = (T) ( left - right );
        const uint32_t borrow = ( left < right );
        const uint32_t overflow = sign_extend<T>( (T) ( ( left ^ right ) & ( left ^ result ) ) ) >> 31;
        n = sign_extend<T>( result );
        z = result;
        cv = ( overflow << 1 ) | borrow;
        if ( setx )
            x = borrow << 4;
        return result;
    }

    template <typename T> T addx( T left, T right ) // Z is cleared if the result is non-zero, otherwise unchanged
    {
        const T in = (T) ( x >> 4 );
        const T result = (T) ( left + right + in );
        const uint32_t carry = in ? ( result <= left ) : ( result < left );
        const uint32_t overflow = sign_extend<T>( (T) ( ~( left ^ right ) & ( left ^ result ) ) ) >> 31;
        n = sign_extend<T>( result );
        z |= result;
        cv = ( overflow << 1 ) | carry;
        x = carry << 4;
        return result;
    }

    template <typename T> T subx( T left, T right )
    {
        const T in = (T) ( x >> 4 );
        const T result = (T) ( left - right - in );
        const uint32_t borrow = in ? ( left <= right ) : ( left < right );
        const uint32_t overflow = sign_extend<T>( (T) ( ( left ^ right ) & ( left ^ result ) ) ) >> 31;
        n = sign_extend<T>( result );
        z |= result;
        cv = ( overflow << 1 ) | borrow;
        x = borrow << 4;
        return result;
    }

    void shift( uint32_t result, bool overflow, bool last ) // a 32-bit shift by 1-8 bits
    {
        n = result;
        z = result;
        cv = ( (uint32_t) overflow << 1 ) | (uint32_t) last;
        x = (uint32_t) last << 4;
    }
};

// Sized helpers for the fast path. sizeof( T ) is a compile-time constant, so each folds to one access.

template <typename T> always_inlined T m68000::fast_read( uint16_t mode, uint16_t reg )
{
    const uint16_t size = ( 1 == sizeof( T ) ) ? 0 : ( 2 == sizeof( T ) ) ? 1 : 2;
    const uint32_t ea = effective_address( mode, reg, size );
    if ( 1 == sizeof( T ) )
        return (T) effective_value8( mode, reg, ea );
    if ( 2 == sizeof( T ) )
        return (T) effective_value16( mode, reg, ea );
    return (T) effective_value32( mode, reg, ea );
} //fast_read

template <typename T> always_inlined T m68000::fast_load( uint32_t address )
{
    if ( 1 == sizeof( T ) )
        return (T) getui8( address );
    if ( 2 == sizeof( T ) )
        return (T) getui16( address );
    return (T) getui32( address );
} //fast_load

template <typename T> always_inlined void m68000::fast_store( uint32_t address, T value )
{
    if ( 1 == sizeof( T ) )
        setui8( address, (uint8_t) value );
    else if ( 2 == sizeof( T ) )
        setui16( address, (uint16_t) value );
    else
        setui32( address, (uint32_t) value );
} //fast_store

template <typename T> always_inlined T m68000::fast_dreg( uint16_t reg )
{
    if ( 1 == sizeof( T ) )
        return (T) dregs[ reg ].b;
    if ( 2 == sizeof( T ) )
        return (T) dregs[ reg ].w;
    return (T) dregs[ reg ].l;
} //fast_dreg

template <typename T> always_inlined void m68000::fast_set_dreg( uint16_t reg, T value ) // upper bits are unchanged
{
    if ( 1 == sizeof( T ) )
        dregs[ reg ].b = (uint8_t) value;
    else if ( 2 == sizeof( T ) )
        dregs[ reg ].w = (uint16_t) value;
    else
        dregs[ reg ].l = (uint32_t) value;
} //fast_set_dreg

// Instructions whose operand size is T. The caller has already rejected size 3 encodings and the
// forms below that it leaves to the general decoder. Returns false before changing any state
// except op, which the general decoder sets again.

template <unsigned H, typename T> always_inlined bool m68000::fast_sized( uint16_t raw, fast_flags & f )
{
    const uint16_t reg = raw & 7, mode = ( raw >> 3 ) & 7, opm = ( raw >> 6 ) & 7, dn = ( raw >> 9 ) & 7;
    const uint16_t size = ( 1 == sizeof( T ) ) ? 0 : ( 2 == sizeof( T ) ) ? 1 : 2;
    const bool readable = ( 7 != mode ) || ( reg <= 4 );          // mode 7 registers 5-7 don't exist
    const bool alterable = ( mode >= 2 ) && ( 7 != mode || reg <= 1 ); // alterable memory
    fast_note_op( raw, mode, reg, f );

    switch ( H )
    {
        case 1: case 2: case 3: // move / movea; the caller rejects movea.b and An sources for move.b
        {
            if ( !readable || ( 7 == opm && dn > 1 ) )
                return false;
            fast_note_op( raw, opm, dn, f );
            const T value = fast_read<T>( mode, reg );
            if ( 1 == opm )
                aregs[ dn ] = ( 2 == sizeof( T ) ) ? (uint32_t) (int16_t) value : (uint32_t) value;
            else
            {
                if ( 0 == opm )
                    fast_set_dreg<T>( dn, value );
                else
                    fast_store<T>( effective_address( opm, dn, size ), value );
                f.logic<T>( value );
            }
            return true;
        }
        case 4: // the caller passes only clr, neg, not and tst
        {
            const uint16_t kind = ( raw >> 8 ) & 15;
            if ( 0xa == kind ) // tst
            {
                if ( !readable )
                    return false;
                f.logic<T>( fast_read<T>( mode, reg ) );
            }
            else if ( 2 == kind ) // clr
            {
                if ( 0 == mode )
                    fast_set_dreg<T>( reg, 0 );
                else if ( alterable )
                    fast_store<T>( effective_address( mode, reg, size ), 0 );
                else
                    return false;
                f.logic<T>( 0 );
            }
            else if ( 0 != mode )
                return false;
            else if ( 4 == kind ) // neg Dn
                fast_set_dreg<T>( reg, f.sub<T>( 0, fast_dreg<T>( reg ), true ) );
            else // not Dn
            {
                const T value = (T) ~fast_dreg<T>( reg );
                fast_set_dreg<T>( reg, value );
                f.logic<T>( value );
            }
            return true;
        }
        case 5: // addq / subq
        {
            const T data = (T) ( dn ? dn : 8 );
            const bool sub = 0 != ( raw & 0x100 );
            if ( 0 == mode )
            {
                const T value = fast_dreg<T>( reg );
                fast_set_dreg<T>( reg, sub ? f.sub<T>( value, data, true ) : f.add<T>( value, data ) );
            }
            else if ( 1 == mode ) // all 32 bits and no flags whatever the size
                aregs[ reg ] = sub ? aregs[ reg ] - (uint32_t) data : aregs[ reg ] + (uint32_t) data;
            else if ( alterable )
            {
                const uint32_t address = effective_address( mode, reg, size );
                const T value = fast_load<T>( address );
                fast_store<T>( address, sub ? f.sub<T>( value, data, true ) : f.add<T>( value, data ) );
            }
            else
                return false;
            return true;
        }
        case 8: case 0xc: // or / and <ea>,Dn
        {
            if ( !readable || 1 == mode )
                return false;
            const T value = fast_read<T>( mode, reg );
            const T result = ( 8 == H ) ? (T) ( fast_dreg<T>( dn ) | value ) : (T) ( fast_dreg<T>( dn ) & value );
            fast_set_dreg<T>( dn, result );
            f.logic<T>( result );
            return true;
        }
        case 9: case 0xd: // sub / add; the caller rejects -(Ay),-(Ax) subx and addx
        {
            const bool add = ( 0xd == H );
            if ( opm <= 2 ) // <ea> op Dn => Dn
            {
                if ( !readable )
                    return false;
                const T value = fast_read<T>( mode, reg );
                const T d = fast_dreg<T>( dn );
                fast_set_dreg<T>( dn, add ? f.add<T>( d, value ) : f.sub<T>( d, value, true ) );
            }
            else if ( 0 == mode ) // addx / subx Dy,Dx
            {
                const T d = fast_dreg<T>( dn ), s = fast_dreg<T>( reg );
                fast_set_dreg<T>( dn, add ? f.addx<T>( d, s ) : f.subx<T>( d, s ) );
            }
            else if ( alterable ) // Dn op <ea> => <ea>
            {
                const uint32_t address = effective_address( mode, reg, size );
                const T value = fast_load<T>( address ), d = fast_dreg<T>( dn );
                fast_store<T>( address, add ? f.add<T>( value, d ) : f.sub<T>( value, d, true ) );
            }
            else
                return false;
            return true;
        }
        case 0xb: // cmp <ea>,Dn
        {
            if ( !readable )
                return false;
            const T value = fast_read<T>( mode, reg );
            f.sub<T>( fast_dreg<T>( dn ), value, false );
            return true;
        }
        default: // groups that don't use sized forms
            break;
    }
    return false;
} //fast_sized

template <unsigned H> always_inlined bool m68000::fast_sized( uint16_t size, uint16_t raw, fast_flags & f )
{
    if ( 0 == size )
        return fast_sized<H, uint8_t>( raw, f );
    if ( 1 == size )
        return fast_sized<H, uint16_t>( raw, f );
    return fast_sized<H, uint32_t>( raw, f );
} //fast_sized

// Reserved indexed extensions can trap. Materialize the opcode and flags
// before decoding them so the exception handler sees the correct state.
always_inlined void m68000::fast_note_op( uint16_t raw, uint16_t mode, uint16_t reg, fast_flags & f )
{
    if ( 6 == mode || ( 7 == mode && 3 == reg ) )
    {
        op = raw;
        f.store( sr );
    }
} //fast_note_op

// lea / pea / jmp / jsr operands
always_inlined bool m68000::fast_control( uint16_t raw, fast_flags & f )
{
    const uint16_t reg = raw & 7, mode = ( raw >> 3 ) & 7;
    if ( !( 2 == mode || mode >= 5 ) || ( 7 == mode && reg > 3 ) )
        return false;
    fast_note_op( raw, mode, reg, f );
    return true;
} //fast_control

// adda / suba / cmpa source: a word is sign-extended
always_inlined bool m68000::fast_address_source( uint16_t raw, uint32_t & value, fast_flags & f )
{
    const uint16_t reg = raw & 7, mode = ( raw >> 3 ) & 7;
    if ( 7 == mode && reg > 4 )
        return false;
    fast_note_op( raw, mode, reg, f );
    if ( raw & 0x100 )
        value = fast_read<uint32_t>( mode, reg );
    else
        value = (uint32_t) (int16_t) fast_read<uint16_t>( mode, reg );
    return true;
} //fast_address_source

// Handle common instructions whose top 4 bits are H before the general decoder extracts
// all opcode fields. Return false without changing state for anything left to that decoder.
template <unsigned H> always_inlined bool m68000::fast_group( uint16_t raw, fast_flags & f )
{
    const uint16_t src = raw & 7;
    const uint16_t sm = ( raw >> 3 ) & 7;
    const uint16_t opm = ( raw >> 6 ) & 7;
    const uint16_t size = opm & 3;
    const uint16_t dst = ( raw >> 9 ) & 7;

    switch ( H )
    {
        case 0:
            if ( ( raw & 0xff38 ) == 0x0c00 && 3 != size ) // cmpi.b/.w/.l #imm,Dn
            {
                if ( 0 == size )
                    f.sub<uint8_t>( dregs[src].b, (uint8_t) getui16( pc + 2 ), false );
                else if ( 1 == size )
                    f.sub<uint16_t>( dregs[src].w, getui16( pc + 2 ), false );
                else
                    f.sub<uint32_t>( dregs[src].l, getui32( pc + 2 ), false );
                pc += ( 2 == size ) ? 4 : 2;
            }
            else if ( ( raw & 0xfff8 ) == 0x0280 ) // andi.l #imm,Dn
            {
                dregs[src].l &= getui32( pc + 2 );
                f.logic<uint32_t>( dregs[src].l );
                pc += 4;
            }
            else return false;
            break;
        case 1: // move.b
            if ( 1 == sm || 1 == opm || !fast_sized<H, uint8_t>( raw, f ) ) return false;
            break;
        case 2: // move.l / movea.l
            if ( !fast_sized<H, uint32_t>( raw, f ) ) return false;
            break;
        case 3: // move.w / movea.w
            if ( !fast_sized<H, uint16_t>( raw, f ) ) return false;
            break;
        case 4:
        {
            const uint16_t kind = ( raw >> 8 ) & 15;
            if ( ( raw & 0xfff8 ) == 0x4840 ) // swap Dn
            {
                uint32_t value = dregs[src].l;
                value = ( value << 16 ) | ( value >> 16 );
                dregs[src].l = value;
                f.logic<uint32_t>( value );
            }
            else if ( raw == 0x4e75 ) // rts
            {
                pc = pop();
                return true;
            }
            else if ( ( raw & 0xffc0 ) == 0x4e80 ) // jsr
            {
                if ( !fast_control( raw, f ) ) return false;
                const uint32_t target = effective_address( sm, src, 2 );
                push( pc + 2 );
                pc = target;
                return true;
            }
            else if ( ( raw & 0xffc0 ) == 0x4ec0 ) // jmp
            {
                if ( !fast_control( raw, f ) ) return false;
                pc = effective_address( sm, src, 2 );
                return true;
            }
            else if ( ( raw & 0xf1c0 ) == 0x41c0 ) // lea
            {
                if ( !fast_control( raw, f ) ) return false;
                aregs[dst] = effective_address( sm, src, 2 );
            }
            else if ( ( raw & 0xffc0 ) == 0x4840 ) // pea
            {
                if ( !fast_control( raw, f ) ) return false;
                push( effective_address( sm, src, 2 ) );
            }
            else if ( ( raw & 0xfff8 ) == 0x4e50 ) // link
            {
                push( aregs[src] - ( src == 7 ? 4 : 0 ) );
                aregs[src] = aregs[7];
                pc += 2;
                aregs[7] += (int32_t) (int16_t) getui16( pc );
            }
            else if ( ( raw & 0xfff8 ) == 0x4e58 ) // unlk
            {
                aregs[7] = aregs[src];
                aregs[src] = pop();
            }
            else if ( ( raw & 0xfff8 ) == 0x4880 ) // ext.w
            {
                dregs[src].w = (int8_t) dregs[src].b;
                f.logic<uint16_t>( dregs[src].w );
            }
            else if ( ( raw & 0xfff8 ) == 0x48c0 ) // ext.l
            {
                dregs[src].l = (int16_t) dregs[src].w;
                f.logic<uint32_t>( dregs[src].l );
            }
            else if ( 3 != size && ( 2 == kind || 4 == kind || 6 == kind || 0xa == kind ) ) // clr, neg, not, tst
            {
                if ( !fast_sized<H>( size, raw, f ) ) return false;
            }
            else return false;
            break;
        }
        case 5:
            if ( ( raw & 0xfff8 ) == 0x51c8 ) // dbra Dn,disp
            {
                pc += 2;
                --dregs[src].w;
                if ( dregs[src].w != 0xffff ) pc += (int16_t)getui16( pc );
                else pc += 2;
                return true;
            }
            if ( 3 == size || !fast_sized<H>( size, raw, f ) ) return false; // addq / subq
            break;
        case 6: // bra, bsr, bcc
        {
            if ( 0xff == ( raw & 0xff ) )
                return false; // long branch in the general decoder
            int16_t displacement = (int8_t)raw;
            const bool word = displacement == 0;
            if ( word ) displacement = (int16_t)getui16( pc + 2 );
            const uint16_t condition = ( raw >> 8 ) & 15;
            if ( condition == 1 )
            {
                push( pc + ( word ? 4 : 2 ) );
                pc += 2 + displacement;
            }
            else if ( f.condition( condition ) ) pc += 2 + displacement;
            else pc += word ? 4 : 2;
            return true;
        }
        case 7:
            if ( raw & 0x0100 ) return false;
            dregs[dst].l = (int8_t)raw;
            f.logic<uint32_t>( dregs[dst].l );
            break;
        case 8: // or <ea>,Dn
        case 0xc: // and <ea>,Dn / exg
            if ( opm <= 2 )
            {
                if ( !fast_sized<H>( size, raw, f ) ) return false;
            }
            else if ( 0xc != H ) return false;
            else if ( 5 == opm && 0 == sm ) std::swap( dregs[dst].l, dregs[src].l );
            else if ( 5 == opm && 1 == sm ) std::swap( aregs[dst], aregs[src] );
            else if ( 6 == opm && 1 == sm ) std::swap( dregs[dst].l, aregs[src] );
            else return false;
            break;
        case 9: // sub / subx / suba
        case 0xd: // add / addx / adda
            if ( 3 == size )
            {
                uint32_t value;
                if ( !fast_address_source( raw, value, f ) ) return false;
                if ( 0xd == H ) aregs[dst] += value;
                else aregs[dst] -= value;
            }
            else if ( ( opm >= 4 && 1 == sm ) || !fast_sized<H>( size, raw, f ) ) return false;
            break;
        case 0xb: // cmp / cmpa, leaving eor and cmpm to the decoder
            if ( 3 == size )
            {
                uint32_t value;
                if ( !fast_address_source( raw, value, f ) ) return false;
                f.sub<uint32_t>( aregs[dst], value, false );
            }
            else if ( opm > 2 || !fast_sized<H>( size, raw, f ) ) return false;
            break;
        case 0xe:
        {
            if ( ( raw & 0xe0 ) != 0x80 || ( raw & 0x18 ) > 8 ) return false;
            const unsigned shift = dst ? dst : 8;
            const uint32_t value = dregs[src].l;
            const bool arith = ( raw & 8 ) == 0;
            bool last;
            uint32_t result;
            bool overflow = false;
            if ( raw & 0x100 )
            {
                result = do_lsl( value, 32, shift, last );
                overflow = arith && asl_sign_changed( value, 32, shift );
            }
            else
                result = arith ? do_asr( value, 32, shift, last ) : do_lsr( value, 32, shift, last );
            dregs[src].l = result;
            f.shift( result, overflow, last );
            break;
        }
        default: return false;
    }
    pc += 2;
    return true;
}
#endif

#if defined( NDEBUG ) && !defined( M68_NO_FAST_PATH )
// Run instructions until one needs the general decoder, then return its opcode. The caller
// only enters here when tracing and pending traps/stops are inactive. This is kept out of
// run() so the compiler allocates registers for this small loop on its own, and with GNU
// compilers each group ends with its own dispatch so the branch predictor sees which group
// usually follows which.
not_inlined uint16_t m68000::run_fast( uint64_t & instructions )
{
    uint64_t count = 0;
    uint16_t raw = getui16( pc );
    fast_flags f;
    f.load( sr );

#if defined( __GNUC__ )
    static const void * const groups[ 16 ] = { &&g0, &&g1, &&g2, &&g3, &&g4, &&g5, &&g6, &&g7,
                                               &&g8, &&g9, &&g10, &&g11, &&g12, &&g13, &&g14, &&g15 };
    #define FAST_GROUP( n ) g##n: if ( !fast_group<n>( raw, f ) ) goto done; \
                            count++; raw = getui16( pc ); goto *groups[ raw >> 12 ];
    goto *groups[ raw >> 12 ];
    FAST_GROUP( 0 ) FAST_GROUP( 1 ) FAST_GROUP( 2 ) FAST_GROUP( 3 ) FAST_GROUP( 4 ) FAST_GROUP( 5 ) FAST_GROUP( 6 ) FAST_GROUP( 7 )
    FAST_GROUP( 8 ) FAST_GROUP( 9 ) FAST_GROUP( 10 ) FAST_GROUP( 11 ) FAST_GROUP( 12 ) FAST_GROUP( 13 ) FAST_GROUP( 14 ) FAST_GROUP( 15 )
    #undef FAST_GROUP
done:
#else
    for ( ;; )
    {
        bool handled;
        switch ( raw >> 12 )
        {
            case 0: handled = fast_group<0>( raw, f ); break;
            case 1: handled = fast_group<1>( raw, f ); break;
            case 2: handled = fast_group<2>( raw, f ); break;
            case 3: handled = fast_group<3>( raw, f ); break;
            case 4: handled = fast_group<4>( raw, f ); break;
            case 5: handled = fast_group<5>( raw, f ); break;
            case 6: handled = fast_group<6>( raw, f ); break;
            case 7: handled = fast_group<7>( raw, f ); break;
            case 8: handled = fast_group<8>( raw, f ); break;
            case 9: handled = fast_group<9>( raw, f ); break;
            case 0xb: handled = fast_group<0xb>( raw, f ); break;
            case 0xc: handled = fast_group<0xc>( raw, f ); break;
            case 0xd: handled = fast_group<0xd>( raw, f ); break;
            case 0xe: handled = fast_group<0xe>( raw, f ); break;
            default: handled = false; break; // a-line and f-line traps
        }
        if ( !handled )
            break;
        count++;
        raw = getui16( pc );
    }
#endif

    f.store( sr );
    instructions += count;
    return raw;
} //run_fast
#endif

uint64_t m68000::run()
{
    tracer.Trace( "code at pc %x:\n", pc );
    tracer.TraceBinaryData( getmem( pc ), 128, 4 );

    // T, S, interrupt priority and XNZVC are the only writable SR bits on a 68000.
    constexpr uint16_t srMask = 0xa71f;
    uint64_t instructions = 0;

    for ( ;; )
    {
        #ifndef NDEBUG
            if ( enforce_pc_sp_constraints )
            {
                if ( aregs[ 7 ] > ( stack_top + 0x1000 ) ) // cut some slack to read argc/argv etc
                    emulator_hard_termination( *this, "stack pointer is above the top of its starting point:", aregs[ 7 ] );

                if ( pc < base )
                    emulator_hard_termination( *this, "pc is lower than memory:", pc );

                if ( pc >= ( base + mem_size - stack_size ) )
                    emulator_hard_termination( *this, "pc is higher than it should be:", pc );
            }

            if ( 0 != ( aregs[ 7 ] & 1 ) ) // to avoid alignment faults
                emulator_hard_termination( *this, "the stack pointer isn't 2-byte aligned:", aregs[ 7 ] );

            if ( 0 != ( pc & 1 ) ) // to avoid alignment faults
                emulator_hard_termination( *this, "the pc isn't 2-byte aligned:", pc );
        #endif

        // fetch and decode the opcode. few instructions use all of these, but it's simpler to decode all at once.
        // 15 14 13 12   11 10 09   08 07     06   05 04  03    02 01 00
        // ----hi4----   -op_reg-      -op_size-   -ea_mode-    -ea_reg-
        //                          --op_mode---

        uint16_t hi4, ea_reg, ea_mode, op_mode, op_size, op_reg;
        #if defined( NDEBUG ) && !defined( M68_NO_FAST_PATH )
            // Only the general decoder can change T. While tracing, execute
            // exactly one instruction before checking for a trace exception.
            op = ( 0 == g_State && !flag_t() ) ? run_fast( instructions ) : getui16( pc );
        #else
            op = getui16( pc );
        #endif
        hi4 = op;
        ea_reg = hi4 & 7;
        hi4 >>= 3;
        ea_mode = hi4 & 7;
        hi4 >>= 3;
        op_mode = hi4 & 7;
        op_size = op_mode & 3;  // this is generally accurate, but instructions like move have size elsewhere and must update op_size for effective_address( ea_mode, ea_reg, op_size ) to work
        hi4 >>= 3;
        op_reg = hi4 & 7;
        hi4 >>= 3;

        if ( 0 != g_State )     // 3.5% of runtime on this check
        {
            if ( g_State & stateEndEmulation )
            {
                g_State &= ~stateEndEmulation;
                break;
            }

            if ( g_State & stateTraceInstructions )
                trace_state( hi4, op_reg, op_mode, op_size, ea_mode, ea_reg );
        }

        // Sample T before any SR writes. A completed branch or instruction
        // trap can still trace. Illegal and privileged instructions abort.
        const bool trace_after = flag_t();
        instructions++;

        switch ( hi4 )                   // 16% of runtime setting up for the switch
        {
            case 0: // many math and cmp instructions. I coded the below as a switch() on the second highest nibble and that was slower
            {
                uint16_t bits11_6 = opbits( 6, 6 );
                uint16_t bits11_8 = bits11_6 >> 2;

                if ( 0x003c == op ) // ori to CCR
                {
                    pc += 2;
                    sr |= ( getui16( pc ) & 0x1f );
                }
                else if ( 0x007c == op ) // ori to SR
                {
                    if ( !flag_s() )
                        if ( handle_trap( 8, pc ) ) // not in supervisor state
                            continue;

                    pc += 2;
                    sr |= getui16( pc ) & srMask;
                    perhaps_restore_usermode_state();
                }
                else if ( 0x023c == op ) // andi to CCR
                {
                    pc += 2;
                    sr &= ( 0xff00 | ( getui16( pc ) & 0xff ) );
                }
                else if ( 0x027c == op ) // andi to SR
                {
                    if ( !flag_s() )
                        if ( handle_trap( 8, pc ) ) // not in supervisor state
                            continue;

                    pc += 2;
                    sr &= getui16( pc );
                    perhaps_restore_usermode_state();
                }
                else if ( 0x0a3c == op ) // eori to CCR
                {
                    pc += 2;
                    sr ^= ( getui16( pc ) & 0x1f );
                }
                else if ( 0x0a7c == op ) // eori to SR
                {
                    if ( !flag_s() )
                        if ( handle_trap( 8, pc ) ) // not in supervisor state
                            continue;

                    pc += 2;
                    sr ^= getui16( pc ) & srMask;
                    perhaps_restore_usermode_state();
                }
                else if ( 0x06c0 == ( op & 0xffc0 ) )
                {
                    module_control();
                    goto completed;
                }
                else if ( 0x08c0 == ( op & 0xf9c0 ) && ( op & 0x600 ) )
                    compare_and_swap();
                else if ( 0x00c0 == ( op & 0xf9c0 ) && 3 != op_reg ) // CMP2 / CHK2
                {
                    if ( ea_mode < 2 || 3 == ea_mode || 4 == ea_mode || ( 7 == ea_mode && ea_reg > 3 ) )
                        unhandled();
                    pc += 2;
                    uint16_t ext = getui16( pc ), n = ( ext >> 12 ) & 7;
                    uint32_t address = effective_address( ea_mode, ea_reg, op_reg );
                    auto bound = [ & ]( uint32_t a ) -> int32_t
                    {
                        if ( 0 == op_reg )
                            return (int8_t) getui8( a );
                        if ( 1 == op_reg )
                            return (int16_t) getui16( a );
                        return (int32_t) getui32( a );
                    };

                    int32_t lo = bound( address ), hi = bound( address + ( 1u << op_reg ) );
                    int32_t value = (int32_t) dregs[ n ].l;
                    if ( ext & 0x8000 )
                        value = (int32_t) aregs[ n ];
                    else if ( 0 == op_reg )
                        value = (int8_t) value;
                    else if ( 1 == op_reg )
                        value = (int16_t) value;
                    bool outside = lo <= hi ? value < lo || value > hi : value < lo && value > hi;
                    setflag_z( value == lo || value == hi );
                    setflag_c( outside );
                    if ( outside && ( ext & 0x800 ) && handle_trap( 6, pc + 2 ) )
                        goto completed;
                }
                else if ( 0 == opbit( 8 ) && 8 != bits11_8 && ( 3 == op_size || 1 == ea_mode ) )
                {
                    // Remaining immediate operations reject size 3 and An destinations.
                    unhandled();
                }
                else if ( 0 == bits11_8 ) // ori
                {
                    pc += 2;
                    if ( 0 == ea_mode )
                    {
                        if ( 0 == op_size )
                        {
                            dregs[ ea_reg ].b |= (uint8_t) getui16( pc );
                            set_nzcv8( dregs[ ea_reg ].b );
                        }
                        else if ( 1 == op_size )
                        {
                            dregs[ ea_reg ].w |= getui16( pc );
                            set_nzcv16( dregs[ ea_reg ].w );
                        }
                        else
                        {
                            uint32_t imm = getui32( pc );
                            pc += 2;
                            dregs[ ea_reg ].l |= imm;
                            set_nzcv32( dregs[ ea_reg ].l );
                        }
                    }
                    else
                    {
                        if ( 0 == op_size )
                        {
                            uint8_t imm = (uint8_t) getui16( pc );
                            uint32_t dst = effective_address( ea_mode, ea_reg, op_size );
                            imm |= getui8( dst );
                            setui8( dst, imm );
                            set_nzcv8( imm );
                        }
                        else if ( 1 == op_size )
                        {
                            uint16_t imm = getui16( pc );
                            uint32_t dst = effective_address( ea_mode, ea_reg, op_size );
                            imm |= getui16( dst );
                            setui16( dst, imm );
                            set_nzcv16( imm );
                        }
                        else
                        {
                            uint32_t imm = getui32( pc );
                            pc += 2;
                            uint32_t dst = effective_address( ea_mode, ea_reg, op_size );
                            imm |= getui32( dst );
                            setui32( dst, imm );
                            set_nzcv32( imm );
                        }
                    }
                }
                else if ( 2 == bits11_8 ) // andi
                {
                    pc += 2;
                    if ( 0 == ea_mode )
                    {
                        if ( 0 == op_size )
                        {
                            dregs[ ea_reg ].b &= (uint8_t) getui16( pc );
                            set_nzcv8( dregs[ ea_reg ].b );
                        }
                        else if ( 1 == op_size )
                        {
                            dregs[ ea_reg ].w &= getui16( pc );
                            set_nzcv16( dregs[ ea_reg ].w );
                        }
                        else
                        {
                            uint32_t imm = getui32( pc );
                            pc += 2;
                            dregs[ ea_reg ].l &= imm;
                            set_nzcv32( dregs[ ea_reg ].l );
                        }
                    }
                    else
                    {
                        if ( 0 == op_size )
                        {
                            uint8_t imm = (uint8_t) getui16( pc );
                            uint32_t dst = effective_address( ea_mode, ea_reg, op_size );
                            imm &= getui8( dst );
                            setui8( dst, imm );
                            set_nzcv8( imm );
                        }
                        else if ( 1 == op_size )
                        {
                            uint16_t imm = getui16( pc );
                            uint32_t dst = effective_address( ea_mode, ea_reg, op_size );
                            imm &= getui16( dst );
                            setui16( dst, imm );
                            set_nzcv16( imm );
                        }
                        else
                        {
                            uint32_t imm = getui32( pc );
                            pc += 2;
                            uint32_t dst = effective_address( ea_mode, ea_reg, op_size );
                            imm &= getui32( dst );
                            setui32( dst, imm );
                            set_nzcv32( imm );
                        }
                    }
                }
                else if ( 0xa == bits11_8 ) // eori
                {
                    pc += 2;
                    if ( 0 == ea_mode )
                    {
                        if ( 0 == op_size )
                        {
                            dregs[ ea_reg ].b ^= (uint8_t) getui16( pc );
                            set_nzcv8( dregs[ ea_reg ].b );
                        }
                        else if ( 1 == op_size )
                        {
                            dregs[ ea_reg ].w ^= getui16( pc );
                            set_nzcv16( dregs[ ea_reg ].w );
                        }
                        else
                        {
                            uint32_t imm = getui32( pc );
                            pc += 2;
                            dregs[ ea_reg ].l ^= imm;
                            set_nzcv32( dregs[ ea_reg ].l );
                        }
                    }
                    else
                    {
                        if ( 0 == op_size )
                        {
                            uint8_t imm = (uint8_t) getui16( pc );
                            uint32_t dst = effective_address( ea_mode, ea_reg, op_size );
                            imm ^= getui8( dst );
                            setui8( dst, imm );
                            set_nzcv8( imm );
                        }
                        else if ( 1 == op_size )
                        {
                            uint16_t imm = getui16( pc );
                            uint32_t dst = effective_address( ea_mode, ea_reg, op_size );
                            imm ^= getui16( dst );
                            setui16( dst, imm );
                            set_nzcv16( imm );
                        }
                        else
                        {
                            uint32_t imm = getui32( pc );
                            pc += 2;
                            uint32_t dst = effective_address( ea_mode, ea_reg, op_size );
                            imm ^= getui32( dst );
                            setui32( dst, imm );
                            set_nzcv32( imm );
                        }
                    }
                }
                else if ( 0xc == bits11_8 ) // cmpi
                {
                    pc += 2;
                    if ( 0 == op_size )
                    {
                        uint8_t imm = (uint8_t) getui16( pc );
                        uint8_t val = effective_value8( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) ); // mode 7 reg 4 imm is illegal
                        do_sub( val, imm, false, false );
                    }
                    else if ( 1 == op_size )
                    {
                        uint16_t imm = getui16( pc );
                        uint16_t val = effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) ); // mode 7 reg 4 imm is illegal
                        do_sub( val, imm, false, false );
                    }
                    else
                    {
                        uint32_t imm = getui32( pc );
                        pc += 2;
                        uint32_t val = effective_value32( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                        do_sub( val, imm, false, false );
                    }
                }
                else if ( 4 == bits11_8 ) // subi
                {
                    pc += 2;
                    if ( 0 == op_size )
                    {
                        uint8_t imm = getui16( pc ) & 0xff;
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        uint8_t val = effective_value8( ea_mode, ea_reg, address );
                        uint8_t result = do_sub( val, imm, true, false );
                        if ( 0 == ea_mode )
                            dregs[ ea_reg ].b = result;
                        else
                            setui8( address, result );
                    }
                    else if ( 1 == op_size )
                    {
                        uint16_t imm = getui16( pc );
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        uint16_t val = effective_value16( ea_mode, ea_reg, address );
                        uint16_t result = do_sub( val, imm, true, false );
                        if ( 0 == ea_mode )
                            dregs[ ea_reg ].w = result;
                        else
                            setui16( address, result );
                    }
                    else
                    {
                        uint32_t imm = getui32( pc );
                        pc += 2;
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        uint32_t val = effective_value32( ea_mode, ea_reg, address );
                        uint32_t result = do_sub( val, imm, true, false );
                        if ( 0 == ea_mode )
                            dregs[ ea_reg ].l = result;
                        else
                            setui32( address, result );
                    }
                }
                else if ( 6 == bits11_8 ) // addi
                {
                    pc += 2;
                    if ( 0 == op_size )
                    {
                        uint8_t imm = getui16( pc ) & 0xff;
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        uint8_t val = effective_value8( ea_mode, ea_reg, address );
                        uint8_t result = do_add( val, imm, true, false );
                        if ( 0 == ea_mode )
                            dregs[ ea_reg ].b = result;
                        else
                            setui8( address, result );
                    }
                    else if ( 1 == op_size )
                    {
                        uint16_t imm = getui16( pc );
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        uint16_t val = effective_value16( ea_mode, ea_reg, address );
                        uint16_t result = do_add( val, imm, true, false );
                        if ( 0 == ea_mode )
                            dregs[ ea_reg ].w = result;
                        else
                            setui16( address, result );
                    }
                    else
                    {
                        uint32_t imm = getui32( pc );
                        pc += 2;
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        uint32_t val = effective_value32( ea_mode, ea_reg, address );
                        uint32_t result = do_add( val, imm, true, false );
                        if ( 0 == ea_mode )
                            dregs[ ea_reg ].l = result;
                        else
                            setui32( address, result );
                    }
                }
                else if ( opbit( 8 ) && 1 == ea_mode ) // movep
                {
                    pc += 2;
                    int32_t displacement = (int32_t) (int16_t) getui16( pc );
                    uint32_t address = aregs[ ea_reg ] + displacement;
                    if ( 0 == opbit( 7 ) ) // memory to register
                    {
                        if ( opbit( 6 ) ) // long
                        {
                            uint32_t val = getui8( address ) << 24;
                            address += 2;
                            val |= getui8( address ) << 16;
                            address += 2;
                            val |= getui8( address ) << 8;
                            address += 2;
                            val |= getui8( address );
                            dregs[ op_reg ].l = val;
                        }
                        else
                        {
                            uint16_t val = getui8( address ) << 8;
                            address += 2;
                            val |= getui8( address );
                            dregs[ op_reg ].w = val;
                        }
                    }
                    else // register to memory
                    {
                        uint32_t val = dregs[ op_reg ].l;
                        if ( opbit( 6 ) ) // long
                        {
                            setui8( address, val >> 24 );
                            address += 2;
                            setui8( address, 0xff & ( val >> 16 ) );
                            address += 2;
                        }
                        setui8( address, 0xff & ( val >> 8 ) );
                        address += 2;
                        setui8( address, 0xff & val );
                    }
                }
                else if ( 0x20 == bits11_6 || 4 == op_mode ) // btst
                {
                    uint32_t bitnum;

                    if ( 0x20 == bits11_6 )
                    {
                        pc += 2;
                        bitnum = getui16( pc ) & 0xff;
                    }
                    else
                        bitnum = dregs[ op_reg ].l;

                    if ( 0 == ea_mode )
                    {
                        bitnum %= 32;
                        setflag_z( 0 == ( ( 1u << bitnum ) & dregs[ ea_reg ].l ) );
                    }
                    else
                    {
                        bitnum %= 8;
                        uint8_t val = effective_value8( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                        setflag_z( 0 == ( ( 1u << bitnum ) & val ) );
                    }
                }
                else if ( 0x22 == bits11_6 || 6 == op_mode ) // bclr
                {
                    uint32_t bitnum;

                    if ( 0x22 == bits11_6 )
                    {
                        pc += 2;
                        bitnum = getui16( pc ) & 0xff;;
                    }
                    else
                        bitnum = dregs[ op_reg ].l;

                    if ( 0 == ea_mode )
                    {
                        bitnum %= 32;
                        setflag_z( 0 == get_bit32( dregs[ ea_reg ].l, bitnum ) );
                        dregs[ ea_reg ].l &= ( ~ ( 1u << bitnum ) );
                    }
                    else
                    {
                        bitnum %= 8;
                        op_size = 0; // always 1 byte when ea_mode <> 0
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        uint8_t val = effective_value8( ea_mode, ea_reg, address );
                        setflag_z( 0 == get_bit16( val, bitnum ) );
                        val &= ( ~ ( 1u << bitnum ) );
                        setui8( address, val );
                    }
                }
                else if ( 0x21 == bits11_6 || 5 == op_mode ) // bchg
                {
                    uint32_t bitnum;

                    if ( 0x21 == bits11_6 )
                    {
                        pc += 2;
                        bitnum = getui16( pc ) & 0xff;;
                    }
                    else
                        bitnum = dregs[ op_reg ].l;

                    if ( 0 == ea_mode )
                    {
                        bitnum %= 32;
                        setflag_z( 0 == get_bit32( dregs[ ea_reg ].l, bitnum ) );
                        if ( flag_z() )
                            dregs[ ea_reg ].l |= ( 1u << bitnum );
                        else
                            dregs[ ea_reg ].l &= ( ~ ( 1u << bitnum ) );
                    }
                    else
                    {
                        bitnum %= 8;
                        op_size = 0; // always a byte operation
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        uint8_t val = effective_value8( ea_mode, ea_reg, address );
                        setflag_z( 0 == get_bit16( val, bitnum ) );
                        if ( flag_z() )
                            val |= ( 1u << bitnum );
                        else
                            val &= ( ~ ( 1u << bitnum ) );
                        setui8( address, val );
                    }
                }
                else if ( 0x23 == bits11_6 || 7 == op_mode ) // bset
                {
                    uint32_t bitnum;

                    if ( 0x23 == bits11_6 )
                    {
                        pc += 2;
                        bitnum = getui16( pc ) & 0xff;;
                    }
                    else
                        bitnum = dregs[ op_reg ].l;

                    if ( 0 == ea_mode )
                    {
                        bitnum %= 32;
                        setflag_z( 0 == get_bit32( dregs[ ea_reg ].l, bitnum ) );
                        dregs[ ea_reg ].l |= ( 1u << bitnum );
                    }
                    else
                    {
                        bitnum %= 8;
                        op_size = 0; // always a byte operation
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        uint8_t val = effective_value8( ea_mode, ea_reg, address );
                        setflag_z( 0 == get_bit16( val, bitnum ) );
                        val |= ( 1u << bitnum );
                        setui8( address, val );
                    }
                }
                else
                    unhandled();

                break;
            }
            case 1: // move.b
            case 2: // move.l + movea.l
            case 3: // move.w + movea.w
            {
                op_size = ( 1 == hi4 ) ? 0 : ( 3 == hi4 ) ? 1 : 2; // map move size to op_size

                if ( 1 == op_mode ) // movea.l / movea.w
                {
                    if ( 2 == op_size )
                        aregs[ op_reg ] = effective_value32( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                    else
                        aregs[ op_reg ] = (int16_t) effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                }
                else // move.l / move.w / move.b
                {
                    uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                    if ( 0 == op_mode )
                    {
                        if ( 0 == op_size )
                        {
                            uint8_t src = effective_value8( ea_mode, ea_reg, address );
                            dregs[ op_reg ].b = src;
                            set_nzcv8( src );
                        }
                        else if ( 1 == op_size )
                        {
                            uint16_t src = effective_value16( ea_mode, ea_reg, address );
                            dregs[ op_reg ].w = src;
                            set_nzcv16( src );
                        }
                        else
                        {
                            uint32_t src = effective_value32( ea_mode, ea_reg, address );
                            dregs[ op_reg ].l = src;
                            set_nzcv32( src );
                        }
                    }
                    else if ( 1 == op_mode )
                        unhandled(); // aregs[ op_reg ] = effective_value32( ea_mode, ea_reg, address );
                    else
                    {
                        if ( 0 == op_size )
                        {
                            uint8_t src = effective_value8( ea_mode, ea_reg, address );
                            uint32_t dst = effective_address( op_mode, op_reg, op_size );
                            setui8( dst, src );
                            set_nzcv8( src );
                        }
                        else if ( 1 == op_size )
                        {
                            uint16_t src = effective_value16( ea_mode, ea_reg, address );
                            uint32_t dst = effective_address( op_mode, op_reg, op_size );
                            setui16( dst, src );
                            set_nzcv16( src );
                        }
                        else
                        {
                            uint32_t src = effective_value32( ea_mode, ea_reg, address );
                            uint32_t dst = effective_address( op_mode, op_reg, op_size );
                            setui32( dst, src );
                            set_nzcv32( src );
                        }
                    }
                }
                break;
            }
            case 4:
            {
                if ( 0x49c0 == ( op & 0xfff8 ) ) // EXTB.L
                {
                    dregs[ ea_reg ].l = (int8_t) dregs[ ea_reg ].b;
                    set_nzcv32( dregs[ ea_reg ].l );
                }
                else if ( 0x4c00 == ( op & 0xffc0 ) ) // MULU.L / MULS.L
                {
                    if ( 1 == ea_mode || ( 7 == ea_mode && ea_reg > 4 ) )
                        unhandled();
                    pc += 2;
                    unsigned ext = getui16( pc ), lo = ( ext >> 12 ) & 7, hi = ext & 7;
                    uint32_t x = dregs[ lo ].l;
                    uint32_t y = effective_value32( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, 2 ) );
                    bool sign = 0 != ( ext & 0x800 );
                    uint64_t product = sign ? (uint64_t) ( (int64_t) (int32_t) x * (int32_t) y ) : (uint64_t) x * y;
                    set_nzcv32( (uint32_t) product );
                    if ( ext & 0x400 )
                    {
                        dregs[ hi ].l = (uint32_t) ( product >> 32 );
                        setflag_n( 0 != ( product >> 63 ) );
                        setflag_z( 0 == product );
                    }
                    else
                        setflag_v( sign ? product != (uint64_t) (int64_t) (int32_t) product : product > UINT32_MAX );
                    dregs[ lo ].l = (uint32_t) product;
                }
                else if ( 0x42c0 == ( op & 0xffc0 ) ) // MOVE from CCR
                {
                    if ( 1 == ea_mode || ( 7 == ea_mode && ea_reg > 1 ) )
                        unhandled();
                    if ( 0 == ea_mode )
                        dregs[ ea_reg ].w = sr & 31;
                    else
                        setui16( effective_address( ea_mode, ea_reg, 1 ), sr & 31 );
                }
                else if ( 0x4808 == ( op & 0xfff8 ) ) // LINK.L
                {
                    uint32_t displacement = getui32( pc + 2 );
                    push( aregs[ ea_reg ] - ( 7 == ea_reg ? 4 : 0 ) );
                    aregs[ ea_reg ] = aregs[ 7 ];
                    aregs[ 7 ] += displacement;
                    pc += 4;
                }
                else if ( 0x4e74 == op ) // RTD
                {
                    int16_t displacement = (int16_t) getui16( pc + 2 );
                    pc = pop();
                    aregs[ 7 ] += displacement;
                    goto completed;
                }
                else if ( 0x4e75 == op ) // rts
                {
                    pc = pop();
                    goto completed;
                }
                else if ( 0x4e73 == op ) // rte
                {
                    if ( !flag_s() )
                        if ( handle_trap( 8, pc ) ) // not in supervisor state
                            continue;

                    sr = pop16() & srMask;
                    pc = pop(); // pop from the supervisor stack
                    perhaps_restore_usermode_state();
                    goto completed;
                }
                else if ( 0x4e76 == op ) // trapv
                {
                    if ( flag_v() && handle_trap( 7, pc + 2 ) )
                        goto completed;
                }
                else if ( 0x4e77 == op ) // rtr
                {
                    sr = ( ( sr & 0xff00 ) | ( pop16() & 0x1f ) );
                    pc = pop();
                    goto completed;
                }
                else if ( 0x4e70 == op ) // reset
                {
                    if ( !flag_s() && handle_trap( 8, pc ) )
                        continue;

                    // do nothing. should assert -----RESET line for 124 clock periods but no other impact
                }
                else if ( 0x4e72 == op ) // stop
                {
                    if ( !flag_s() )
                        if ( handle_trap( 8, pc ) ) // not in supervisor state
                            continue;

                    bool was_super = flag_s();
                    pc += 2;
                    sr = getui16( pc ) & srMask;
                    if ( was_super )
                        perhaps_restore_usermode_state();

                    // At this point the cpu should wait for a interrupt or reset exception to resume running.
                    // That won't happen with this emulator, so just exit the app.
                    // One of the the gnu cc compilers I'm using invokes this instruction in exit(). make a linux standard exit call.

                    dregs[ 1 ].l = dregs[ 0 ].l; // exit code. probably not really there but it's worth a try
                    dregs[ 0 ].l = 93; // exit syscall
                    emulator_invoke_svc( *this );
                }
                else if ( 0x4e71 == op ) {} // nop
                else if ( 0x4afc == op || 0x4848 == ( op & 0xfff8 ) ) // ILLEGAL or unacknowledged BKPT
                {
                    if ( handle_trap( 4, pc ) ) // likely DDT's breakpoint. Want to return to this location after the interrupt restores the original instruction.
                        continue;
                }
                else
                {
                    uint16_t bits11_3 = opbits( 3, 9 );
                    uint16_t bits11_4 = bits11_3 >> 1;
                    uint32_t bits11_6 = bits11_4 >> 2;
                    uint32_t bits11_7 = bits11_6 >> 1;
                    uint32_t bits11_8 = bits11_7 >> 1;

                    if ( 3 == bits11_6 ) // move from sr. Unpriviledged. Popek and Goldberg be damned.
                    {
                        if ( 0 == ea_mode )
                            dregs[ ea_reg ].w = sr;
                        else
                        {
                            op_size = 1;
                            setui16( effective_address( ea_mode, ea_reg, op_size ), sr );
                        }
                    }
                    else if ( 0x13 == bits11_6 ) // move to ccr
                    {
                        op_size = 1;
                        sr = ( sr & 0xff00 ) | ( 0x1f & effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) ) );
                    }
                    else if ( 0x1b == bits11_6 ) // move to sr
                    {
                        if ( !flag_s() )
                            if ( handle_trap( 8, pc ) ) // not in supervisor state
                                continue;

                        op_size = 1;
                        sr = srMask & effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                        perhaps_restore_usermode_state();
                    }
                    else if ( 0xa == bits11_8 && 3 != op_size ) // tst. size 3 is tas, handled below
                    {
                        uint32_t val = effective_address( ea_mode, ea_reg, op_size );

                        if ( 0 == op_size )
                            set_nzcv8( effective_value8( ea_mode, ea_reg, val ) );
                        else if ( 1 == op_size )
                            set_nzcv16( effective_value16( ea_mode, ea_reg, val ) );
                        else
                            set_nzcv32( effective_value32( ea_mode, ea_reg, val ) );
                    }
                    else if ( 4 == bits11_8 ) // neg
                    {
                        if ( 0 == ea_mode )
                        {
                            if ( 0 == op_size )
                                dregs[ ea_reg ].b = do_sub( (uint8_t) 0, dregs[ ea_reg ].b, true, false );
                            else if ( 1 == op_size )
                                dregs[ ea_reg ].w = do_sub( (uint16_t) 0, dregs[ ea_reg ].w, true, false );
                            else
                                dregs[ ea_reg ].l = do_sub( (uint32_t) 0, dregs[ ea_reg ].l, true, false );
                        }
                        else
                        {
                            uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                            if ( 0 == op_size )
                                setui8( address, do_sub( (uint8_t) 0, effective_value8( ea_mode, ea_reg, address ), true, false ) );
                            else if ( 1 == op_size )
                                setui16( address, do_sub( (uint16_t) 0, effective_value16( ea_mode, ea_reg, address ), true, false ) );
                            else
                                setui32( address, do_sub( (uint32_t) 0, effective_value32( ea_mode, ea_reg, address ), true, false ) );
                        }
                    }
                    else if ( 0xe4 == bits11_4 ) // trap
                    {
                        uint16_t vector = op & 0xf;
                        if ( 0 == vector )
                            emulator_invoke_svc( *this ); // linux-style syscall
                        else if ( 2 == vector )
                        {
                            uint32_t oldpc = pc;
                            emulator_invoke_68k_trap2( *this ); // digital research cp/m 68k bdos vector
                            if ( pc != oldpc ) // likely chained to a new program via bdos function 47
                                continue;
                        }
                        else if ( 3 == vector )
                            emulator_invoke_68k_trap3( *this ); // digital research cp/m 68k bios vector
                        else if ( 15 == vector )
                        {
                            emulator_invoke_68k_trap15( *this ); // 68k emulator
                            pc += 2;
                        }
                        else
                        {
                            if ( handle_trap( vector + 0x20, pc + 2 ) )
                                goto completed;
                        }
                    }
                    else if ( 0x11 == bits11_7 && 0 == ea_mode ) // ext
                    {
                        if ( 3 == op_mode )
                        {
                            dregs[ ea_reg ].l = (int16_t) dregs[ ea_reg ].w;
                            set_nzcv32( dregs[ ea_reg ].l );
                        }
                        else if ( 2 == op_mode )
                        {
                            dregs[ ea_reg ].w = (int8_t) dregs[ ea_reg ].b;
                            set_nzcv16( dregs[ ea_reg ].w );
                        }
                        else
                            unhandled();
                    }
                    else if ( 0x1ca == bits11_3 ) // link
                    {
                        // LINK A7 saves the already decremented stack pointer.
                        push( aregs[ ea_reg ] - ( ea_reg == 7 ? 4 : 0 ) );
                        aregs[ ea_reg ] = aregs[ 7 ];
                        pc += 2;
                        int32_t offset = (int32_t) (int16_t) getui16( pc );
                        aregs[ 7 ] += offset;
                    }
                    else if ( 0x1cb == bits11_3 ) // unlk
                    {
                        aregs[ 7 ] = aregs[ ea_reg ];
                        aregs[ ea_reg ] = pop();
                    }
                    else if ( 0x3a == bits11_6 ) // jsr
                    {
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        push( pc + 2 );
                        pc = address;
                        goto completed;
                    }
                    else if ( 0x3b == bits11_6 ) // jmp
                    {
                        pc = effective_address( ea_mode, ea_reg, op_size );
                        goto completed;
                    }
                    else if ( 0x21 == bits11_6 && 0 == ea_mode ) // swap
                    {
                        uint16_t highpart = dregs[ ea_reg ].l >> 16;
                        dregs[ ea_reg ].l = ( dregs[ ea_reg ].l << 16 ) | highpart;
                        set_nzcv32( dregs[ ea_reg ].l );
                    }
                    else if ( 0x21 == bits11_6 ) // pea
                        push( effective_address( ea_mode, ea_reg, op_size ) );
                    else if ( 0x22 == ( 0x2e & bits11_6 ) ) // movem
                    {
                        bool memory_to_register = opbit( 10 );
                        bool size_long = opbit( 6 );
                        pc += 2;
                        uint16_t mask = getui16( pc );
                        uint16_t bit = 1;

                        if ( size_long )
                        {
                            if ( 4 == ea_mode && !memory_to_register ) // pre decrement, register to memory
                            {
                                uint32_t initial_address = aregs[ ea_reg ];
                                for ( uint16_t i = 0; i < 16; i++ )
                                {
                                    if ( mask & bit )
                                    {
                                        aregs[ ea_reg ] -= 4;
                                        if ( i >= 8 )
                                            setui32( aregs[ ea_reg ], dregs[ 15 - i ].l );
                                        else
                                        {
                                            uint16_t areg = 7 - i;
                                            setui32( aregs[ ea_reg ], ( areg == ea_reg ) ? initial_address : aregs[ areg ] );
                                        }
                                    }
                                    bit <<= 1;
                                }
                            }
                            else if ( 3 == ea_mode && memory_to_register ) // post increment, memory to register
                            {
                                uint32_t address = aregs[ ea_reg ];
                                for ( uint16_t i = 0; i < 16; i++ )
                                {
                                    if ( mask & bit )
                                    {
                                        if ( i >= 8 )
                                        {
                                            uint16_t areg = i - 8;
                                            if ( areg != ea_reg )
                                                aregs[ areg ] = getui32( address );
                                        }
                                        else
                                            dregs[ i ].l = getui32( address );
                                        address += 4;
                                    }
                                    bit <<= 1;
                                }
                                aregs[ ea_reg ] = address;
                            }
                            else if ( memory_to_register ) // some ea including (d16,An), memory to register
                            {
                                uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                                for ( uint16_t i = 0; i < 16; i++ )
                                {
                                    if ( mask & bit )
                                    {
                                        if ( i >= 8 )
                                            aregs[ i - 8 ] = getui32( address );
                                        else
                                            dregs[ i ].l = getui32( address );
                                        address += 4;
                                    }
                                    bit <<= 1;
                                }
                            }
                            else // movem list, ea, register to memory
                            {
                                uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                                for ( uint16_t i = 0; i < 16; i++ )
                                {
                                    if ( mask & bit )
                                    {
                                        if ( i >= 8 )
                                            setui32( address, aregs[ i - 8 ] );
                                        else
                                            setui32( address, dregs[ i ].l );
                                        address += 4;
                                    }
                                    bit <<= 1;
                                }
                            }
                        }
                        else // word
                        {
                            if ( 4 == ea_mode && !memory_to_register ) // pre decrement, register to memory
                            {
                                uint32_t initial_address = aregs[ ea_reg ];
                                for ( uint16_t i = 0; i < 16; i++ )
                                {
                                    if ( mask & bit )
                                    {
                                        aregs[ ea_reg ] -= 2;
                                        if ( i >= 8 )
                                            setui16( aregs[ ea_reg ], dregs[ 15 - i ].w );
                                        else
                                        {
                                            uint16_t areg = 7 - i;
                                            uint32_t value = ( areg == ea_reg ) ? initial_address : aregs[ areg ];
                                            setui16( aregs[ ea_reg ], (uint16_t) value );
                                        }
                                    }
                                    bit <<= 1;
                                }
                            }
                            else if ( 3 == ea_mode && memory_to_register ) // post increment, memory to register
                            {
                                uint32_t address = aregs[ ea_reg ];
                                for ( uint16_t i = 0; i < 16; i++ )
                                {
                                    if ( mask & bit )
                                    {
                                        if ( i >= 8 )
                                        {
                                            uint16_t areg = i - 8;
                                            if ( areg != ea_reg )
                                                aregs[ areg ] = (int16_t) getui16( address );
                                        }
                                        else
                                            dregs[ i ].l = (int16_t) getui16( address );
                                        address += 2;
                                    }
                                    bit <<= 1;
                                }
                                aregs[ ea_reg ] = address;
                            }
                            else if ( memory_to_register ) // some ea including (d16,An), memory to register
                            {
                                uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                                for ( uint16_t i = 0; i < 16; i++ )
                                {
                                    if ( mask & bit )
                                    {
                                        if ( i >= 8 )
                                            aregs[ i - 8 ] = (int16_t) getui16( address );
                                        else
                                            dregs[ i ].l = (int16_t) getui16( address );
                                        address += 2;
                                    }
                                    bit <<= 1;
                                }
                            }
                            else // movem list, ea, register to memory
                            {
                                uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                                for ( uint16_t i = 0; i < 16; i++ )
                                {
                                    if ( mask & bit )
                                    {
                                        if ( i >= 8 )
                                            setui16( address, (uint16_t) aregs[ i - 8 ] );
                                        else
                                            setui16( address, dregs[ i ].w );
                                        address += 2;
                                    }
                                    bit <<= 1;
                                }
                            }
                        }
                    }
                    else if ( 7 == ( 7 & bits11_6 ) ) // lea
                        aregs[ op_reg ] = effective_address( ea_mode, ea_reg, op_size );
                    else if ( opbit( 8 ) && !opbit( 6 ) ) // chk
                    {
                        if ( opbit( 7 ) ) // word
                        {
                            op_size = 1;
                            int16_t val = (int16_t) effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                            int16_t dval = (int16_t) dregs[ op_reg ].w;
                            setflag_z( dval == 0 );
                            setflag_v( false );
                            setflag_c( false );
                            if ( ( dval < 0 ) || ( dval > val ) )
                            {
                                setflag_n( dval < 0 );
                                if ( handle_trap( 6, pc + 2 ) )
                                    goto completed;
                            }
                        }
                        else // long. The documentation is ambiguous, but apparently only .w is supported. long is a 68020+ instruction
                        {
                            op_size = 2;
                            int32_t val = (int32_t) effective_value32( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                            int32_t dval = (int32_t) dregs[ op_reg ].l;
                            if ( ( dval < 0 ) || ( dval > val ) )
                            {
                                setflag_n( dval < 0 );
                                if ( handle_trap( 6, pc + 2 ) )
                                    goto completed;
                            }
                        }
                    }
                    else if ( 2 == bits11_8 && 3 != op_size ) // clr. size 3 is move from ccr on the 68010+
                    {
                        if ( 0 == ea_mode )
                        {
                            if ( 0 == op_size )
                                dregs[ ea_reg ].b = 0;
                            else if ( 1 == op_size )
                                dregs[ ea_reg ].w = 0;
                            else
                                dregs[ ea_reg ].l = 0;
                        }
                        else
                        {
                            uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                            if ( 0 == op_size )
                                setui8( address, 0 );
                            else if ( 1 == op_size )
                                setui16( address, 0 );
                            else
                                setui32( address, 0 );
                        }
                        set_nzcv32( 0 );
                    }
                    else if ( 0 == bits11_8 ) // negx
                    {
                        if ( 0 == ea_mode )
                        {
                            bool original_z = flag_z();
                            if ( 0 == op_size )
                            {
                                dregs[ ea_reg ].b = do_sub( (uint8_t) 0, dregs[ ea_reg ].b, true, true );
                                setflag_z( ( 0 != dregs[ ea_reg ].b ) ? false : original_z );
                            }
                            else if ( 1 == op_size )
                            {
                                dregs[ ea_reg ].w = do_sub( (uint16_t) 0, dregs[ ea_reg ].w, true, true );
                                setflag_z( ( 0 != dregs[ ea_reg ].w ) ? false : original_z );
                            }
                            else
                            {
                                dregs[ ea_reg ].l = do_sub( (uint32_t) 0, dregs[ ea_reg ].l, true, true );
                                setflag_z( ( 0 != dregs[ ea_reg ].l ) ? false : original_z );
                            }
                        }
                        else
                        {
                            uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                            if ( 0 == op_size )
                                setui8( address, do_sub( (uint8_t) 0, effective_value8( ea_mode, ea_reg, address ), true, true ) );
                            else if ( 1 == op_size )
                                setui16( address, do_sub( (uint16_t) 0, effective_value16( ea_mode, ea_reg, address ), true, true ) );
                            else
                                setui32( address, do_sub( (uint32_t) 0, effective_value32( ea_mode, ea_reg, address ), true, true ) );
                        }
                    }
                    else if ( 6 == bits11_8 ) // not
                    {
                        if ( 0 == ea_mode )
                        {
                            if ( 0 == op_size )
                            {
                                dregs[ ea_reg ].b = ~dregs[ ea_reg ].b;
                                set_nzcv8( dregs[ ea_reg ].b );
                            }
                            else if ( 1 == op_size )
                            {
                                dregs[ ea_reg ].w = ~dregs[ ea_reg ].w;
                                set_nzcv16( dregs[ ea_reg ].w );
                            }
                            else
                            {
                                dregs[ ea_reg ].l = ~dregs[ ea_reg ].l;
                                set_nzcv32( dregs[ ea_reg ].l );
                            }
                        }
                        else
                        {
                            uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                            if ( 0 == op_size )
                            {
                                uint8_t val = ~getui8( address );
                                set_nzcv8( val );
                                setui8( address, val );
                            }
                            else if ( 1 == op_size )
                            {
                                uint16_t val = ~getui16( address );
                                set_nzcv16( val );
                                setui16( address, val );
                            }
                            else
                            {
                                uint32_t val = ~getui32( address );
                                set_nzcv32( val );
                                setui32( address, val );
                            }
                        }
                    }
                    else if ( 0x31 == bits11_6 ) // divu.l / divs.l / divul.l / divsl.l (68020+)
                    {
                        // extension word: bits 14-12 Dq, bit 11 signed, bit 10 64-bit dividend in Dr:Dq, bits 2-0 Dr.
                        // the quotient goes to Dq and the remainder to Dr. with a 32-bit dividend, Dr == Dq means
                        // divu.l / divs.l, which keep just the quotient. on overflow V is set and the registers are unchanged.

                        pc += 2;
                        uint16_t extension = getui16( pc );
                        uint16_t dq = get_bits16( extension, 12, 3 );
                        uint16_t dr = extension & 7;
                        bool is_signed = get_bit16( extension, 11 );
                        bool is_64 = get_bit16( extension, 10 );
                        op_size = 2; // the divisor is a long. the size field holds 1
                        uint32_t divisor = effective_value32( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                        if ( 0 == divisor )
                        {
                            if ( handle_trap( 5, pc + 2 ) )
                                goto completed;

                            dregs[ dr ].l = 0; // just be nice to bad apps
                            dregs[ dq ].l = 0;
                        }
                        else
                        {
                            bool overflow = false;
                            uint32_t quotient = 0, remainder = 0;
                            uint64_t dividend64 = ( ( (uint64_t) dregs[ dr ].l ) << 32 ) | dregs[ dq ].l;

                            if ( is_signed )
                            {
                                int64_t dividend = is_64 ? (int64_t) dividend64 : (int64_t) (int32_t) dregs[ dq ].l;
                                int64_t sdivisor = (int32_t) divisor;
                                if ( INT64_MIN == dividend && -1 == sdivisor )
                                    overflow = true;
                                else
                                {
                                    int64_t q = dividend / sdivisor;
                                    overflow = ( q > INT32_MAX || q < INT32_MIN );
                                    quotient = (uint32_t) q;
                                    remainder = (uint32_t) ( dividend % sdivisor ); // has the sign of the dividend
                                }
                            }
                            else
                            {
                                uint64_t dividend = is_64 ? dividend64 : (uint64_t) dregs[ dq ].l;
                                uint64_t q = dividend / divisor;
                                overflow = ( q > UINT32_MAX );
                                quotient = (uint32_t) q;
                                remainder = (uint32_t) ( dividend % divisor );
                            }

                            setflag_v( overflow );
                            if ( !overflow )
                            {
                                if ( dr != dq )
                                    dregs[ dr ].l = remainder;
                                dregs[ dq ].l = quotient;
                                set_nz32( quotient );
                            }
                        }

                        setflag_c( false );
                    }
                    else if ( 0xe6 == bits11_4 ) // move usp
                    {
                        if ( !flag_s() && handle_trap( 8, pc ) )
                            continue;

                        if ( opbit( 3 ) )
                            aregs[ ea_reg ] = usp;
                        else
                            usp = aregs[ ea_reg ];
                    }
                    else if ( 0x20 == bits11_6 ) // nbcd
                    {
                        if ( 0 == ea_mode )
                            dregs[ ea_reg ].b = bcd_sub( 0, dregs[ ea_reg ].b );
                        else
                        {
                            op_size = 0;
                            uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                            setui8( address, bcd_sub( 0, effective_value8( ea_mode, ea_reg, address ) ) );
                        }
                    }
                    else if ( 0x2b == bits11_6 ) // tas
                    {
                        op_size = 0; // byte operation. the size field holds 3

                        if ( 0 == ea_mode )
                        {
                            set_nzcv8( dregs[ ea_reg ].b );
                            dregs[ ea_reg ].b |= 0x80;
                        }
                        else
                        {
                            uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                            uint8_t val = effective_value8( ea_mode, ea_reg, address );
                            set_nzcv8( val );
                            setui8( address, val | 0x80 );
                        }
                    }
                    else
                        unhandled();
                }
                break;
            }
            case 5: // addq / subq / Scc / DBcc
            {
                if ( 3 == op_size && 7 == ea_mode && ea_reg >= 2 && ea_reg <= 4 ) // TRAPcc
                {
                    pc += 2 == ea_reg ? 2 : 3 == ea_reg ? 4 : 0;
                    if ( check_condition( opbits( 8, 4 ) ) && handle_trap( 7, pc + 2 ) )
                        goto completed;
                }
                else if ( 1 == ea_mode && 3 == op_size ) // DBcc
                {
                    pc += 2;
                    uint16_t condition = opbits( 8, 4 );
                    if ( !check_condition( condition ) )
                    {
                        dregs[ ea_reg ].w--;
                        if ( 0xffff != dregs[ ea_reg ].w )
                        {
                            int16_t displacement = (int16_t) getui16( pc );
                            pc += displacement;
                            goto completed;
                        }
                    }
                }
                else if ( 3 == op_size ) // Scc
                {
                    op_size = 0; // size is always byte
                    uint8_t value = check_condition( opbits( 8, 4 ) ) ? 0xff : 0;
                    if ( 0 == ea_mode )
                        dregs[ ea_reg ].b = value;
                    else
                        setui8( effective_address( ea_mode, ea_reg, op_size ), value );
                }
                else if ( opbit( 8 ) ) // subq
                {
                    uint32_t data = ( 0 == op_reg ) ? 8 : op_reg;

                    if ( 0 == ea_mode )
                    {
                        if ( 0 == op_size )
                            dregs[ ea_reg ].b = do_sub( dregs[ ea_reg ].b, (uint8_t) data, true, false );
                        else if ( 1 == op_size )
                            dregs[ ea_reg ].w = do_sub( dregs[ ea_reg ].w, (uint16_t) data, true, false );
                        else
                            dregs[ ea_reg ].l = do_sub( dregs[ ea_reg ].l, data, true, false );
                    }
                    else if ( 1 == ea_mode )
                        aregs[ ea_reg ] -= data;
                    else
                    {
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        if ( 0 == op_size )
                            setui8( address, do_sub( getui8( address ), (uint8_t) data, true, false ) );
                        else if ( 1 == op_size )
                            setui16( address, do_sub( getui16( address ), (uint16_t) data, true, false ) );
                        else
                            setui32( address, do_sub( getui32( address ), data, true, false ) );
                    }
                }
                else // addq
                {
                    uint32_t data = ( 0 == op_reg ) ? 8 : op_reg;

                    if ( 0 == ea_mode )
                    {
                        if ( 0 == op_size )
                            dregs[ ea_reg ].b = do_add( dregs[ ea_reg ].b, (uint8_t) data, true, false );
                        else if ( 1 == op_size )
                            dregs[ ea_reg ].w = do_add( dregs[ ea_reg ].w, (uint16_t) data, true, false );
                        else
                            dregs[ ea_reg ].l = do_add( dregs[ ea_reg ].l, data, true, false );
                    }
                    else if ( 1 == ea_mode )
                        aregs[ ea_reg ] += data;
                    else
                    {
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        if ( 0 == op_size )
                            setui8( address, do_add( getui8( address ), (uint8_t) data, true, false ) );
                        else if ( 1 == op_size )
                            setui16( address, do_add( getui16( address ), (uint16_t) data, true, false ) );
                        else
                            setui32( address, do_add( getui32( address ), data, true, false ) );
                    }
                }
                break;
            }
            case 6: // bra / bsr / bcc
            {
                uint16_t condition = opbits( 8, 4 );
                int32_t displacement = (int8_t) op;
                unsigned length = 2;
                if ( !displacement )
                {
                    displacement = (int16_t) getui16( pc + 2 );
                    length = 4;
                }
                else if ( -1 == displacement )
                {
                    displacement = (int32_t) getui32( pc + 2 );
                    length = 6;
                }
                if ( 1 == condition )
                    push( pc + length );
                pc += ( 1 == condition || check_condition( condition ) ) ? 2u + displacement : length;
                goto completed;
            }
            case 7: // moveq
            {
                if ( opbit( 8 ) )
                    unhandled();

                uint32_t data = (int8_t) ( op & 0xff );
                dregs[ op_reg ].l = data;
                set_nzcv32( data );
                break;
            }
            case 8: // divu / divs / sbcd / or
            {
                uint16_t bits8_4 = opbits( 4, 5 );

                if ( 0x10 == bits8_4 ) // sbcd
                {
                    if ( opbit( 3 ) ) // address register predecrement mode
                    {
                        aregs[ ea_reg ] -= address_register_delta( ea_reg, 0 );
                        uint8_t source = getui8( aregs[ ea_reg ] );
                        aregs[ op_reg ] -= address_register_delta( op_reg, 0 );
                        setui8( aregs[ op_reg ], bcd_sub( getui8( aregs[ op_reg ] ), source ) );
                    }
                    else // data register mode
                        dregs[ op_reg ].b = bcd_sub( dregs[ op_reg ].b, dregs[ ea_reg ].b );
                }
                else if ( ( 5 == op_mode || 6 == op_mode ) && ea_mode <= 1 ) // PACK / UNPK
                {
                    pc += 2;
                    uint16_t adjustment = getui16( pc );
                    if ( 5 == op_mode )
                    {
                        uint16_t w = ea_mode ? getui16( effective_address( 4, ea_reg, 1 ) ) : dregs[ ea_reg ].w;
                        w += adjustment;
                        uint8_t b = ( ( w >> 4 ) & 0xf0 ) | ( w & 15 );
                        if ( ea_mode )
                            setui8( effective_address( 4, op_reg, 0 ), b );
                        else
                            dregs[ op_reg ].b = b;
                    }
                    else
                    {
                        uint8_t b = ea_mode ? getui8( effective_address( 4, ea_reg, 0 ) ) : dregs[ ea_reg ].b;
                        uint16_t w = ( ( ( b & 0xf0 ) << 4 ) | ( b & 15 ) ) + adjustment;
                        if ( ea_mode )
                            setui16( effective_address( 4, op_reg, 1 ), w );
                        else
                            dregs[ op_reg ].w = w;
                    }
                }
                else if ( 3 == op_mode ) // divu
                {
                    op_size = 1; // word operation
                    uint32_t dividend = dregs[ op_reg ].l;
                    uint16_t divisor = effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                    if ( 0 == divisor )
                    {
                        if ( handle_trap( 5, pc + 2 ) )
                            goto completed;

                        dregs[ op_reg ].l = 0; // just be nice
                    }
                    else
                    {
                        uint32_t quotient = dividend / (uint32_t) divisor;
                        if ( quotient > USHRT_MAX )
                            setflag_v( true );
                        else
                        {
                            setflag_v( false );
                            uint16_t remainder = (uint16_t) ( dividend % divisor );
                            dregs[ op_reg ].l = ( quotient & 0xffff ) | ( ( (uint32_t) remainder ) << 16 );
                            set_nz16( (uint16_t) quotient );
                        }
                    }
                    setflag_c( false );
                }
                else if ( 7 == op_mode ) // divs
                {
                    op_size = 1; // word operation
                    int32_t dividend = (int32_t) dregs[ op_reg ].l;
                    int16_t divisor = (int16_t) effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                    if ( 0 == divisor )
                    {
                        if ( handle_trap( 5, pc + 2 ) )
                            goto completed;
                        dregs[ op_reg ].l = 0;
                    }
                    else
                    {
                        if ( INT32_MIN == dividend && -1 == divisor )
                            setflag_v( true );
                        else
                        {
                            int32_t quotient = dividend / (int32_t) divisor;
                            if ( quotient > SHRT_MAX || quotient < SHRT_MIN )
                                setflag_v( true );
                            else
                            {
                                setflag_v( false );
                                int16_t remainder = ( dividend % (int32_t) divisor );
                                dregs[ op_reg ].l = ( quotient & 0xffff ) | ( ( (uint32_t) remainder ) << 16 );
                                set_nz16( (uint16_t) quotient );
                            }
                        }
                    }
                    setflag_c( false );
                }
                else // or
                {
                    uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                    if ( opbit( 8 ) ) // Dn | <ea> => <ea>
                    {
                        if ( 0 == op_size )
                        {
                            uint8_t val = effective_value8( ea_mode, ea_reg, address );
                            val |= dregs[ op_reg ].b;
                            set_nzcv8( val );
                            setui8( address, val );
                        }
                        else if ( 1 == op_size )
                        {
                            uint16_t val = effective_value16( ea_mode, ea_reg, address );
                            val |= dregs[ op_reg ].w;
                            set_nzcv16( val );
                            setui16( address, val );
                        }
                        else
                        {
                            uint32_t val = effective_value32( ea_mode, ea_reg, address );
                            val |= dregs[ op_reg ].l;
                            set_nzcv32( val );
                            setui32( address, val );
                        }
                    }
                    else // <ea> | Dn => Dn
                    {
                        if ( 0 == op_size )
                        {
                            dregs[ op_reg ].b |= effective_value8( ea_mode, ea_reg, address );
                            set_nzcv8( dregs[ op_reg ].b );
                        }
                        else if ( 1 == op_size )
                        {
                            dregs[ op_reg ].w |= effective_value16( ea_mode, ea_reg, address );
                            set_nzcv16( dregs[ op_reg ].w );
                        }
                        else
                        {
                            dregs[ op_reg ].l |= effective_value32( ea_mode, ea_reg, address );
                            set_nzcv32( dregs[ op_reg ].l );
                        }
                    }
                }
                break;
            }
            case 0x9: // sub / subx / suba
            {
                if ( 3 == op_size ) // suba
                {
                    if ( opbit( 8 ) ) // long
                    {
                        op_size = 2;
                        aregs[ op_reg ] -= effective_value32( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                    }
                    else // word
                    {
                        op_size = 1;
                        aregs[ op_reg ] -= (int16_t) effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                    }
                }
                else if ( 0 == opbits( 4, 2 ) && opbit( 8 ) ) // subx
                {
                    if ( opbit( 3 ) ) // true if both operands are memory with a register predecrement mode, false if both are d registers
                    {
                        if ( 0 == op_size )
                        {
                            aregs[ ea_reg ] -= address_register_delta( ea_reg, op_size );
                            uint8_t source = getui8( aregs[ ea_reg ] );
                            aregs[ op_reg ] -= address_register_delta( op_reg, op_size );
                            setui8( aregs[ op_reg ], do_sub( getui8( aregs[ op_reg ] ), source, true, true ) );
                        }
                        else if ( 1 == op_size )
                        {
                            aregs[ ea_reg ] -= 2;
                            uint16_t source = getui16( aregs[ ea_reg ] );
                            aregs[ op_reg ] -= 2;
                            setui16( aregs[ op_reg ], do_sub( getui16( aregs[ op_reg ] ), source, true, true ) );
                        }
                        else
                        {
                            aregs[ ea_reg ] -= 4;
                            uint32_t source = getui32( aregs[ ea_reg ] );
                            aregs[ op_reg ] -= 4;
                            setui32( aregs[ op_reg ], do_sub( getui32( aregs[ op_reg ] ), source, true, true ) );
                        }
                    }
                    else
                    {
                        if ( 0 == op_size )
                            dregs[ op_reg ].b = do_sub( dregs[ op_reg ].b, dregs[ ea_reg ].b, true, true );
                        else if ( 1 == op_size )
                            dregs[ op_reg ].w = do_sub( dregs[ op_reg ].w, dregs[ ea_reg ].w, true, true );
                        else
                            dregs[ op_reg ].l = do_sub( dregs[ op_reg ].l, dregs[ ea_reg ].l, true, true );
                    }
                }
                else // sub
                {
                    uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                    if ( 0 == ( op_mode & 4 ) ) // Dn - <ea> => Dn
                    {
                        if ( 0 == op_size ) // byte
                            dregs[ op_reg ].b = do_sub( dregs[ op_reg ].b, effective_value8( ea_mode, ea_reg, address ), true, false );
                        else if ( 1 == op_size ) // word
                            dregs[ op_reg ].w = do_sub( dregs[ op_reg ].w, effective_value16( ea_mode, ea_reg, address ), true, false );
                        else // long
                            dregs[ op_reg ].l = do_sub( dregs[ op_reg ].l, effective_value32( ea_mode, ea_reg, address ), true, false );
                    }
                    else // <ea> - Dn => <ea>
                    {
                        if ( 0 == op_size ) // byte
                        {
                            uint8_t val = effective_value8( ea_mode, ea_reg, address );
                            uint8_t result = do_sub( val, dregs[ op_reg ].b, true, false );

                            if ( 0 == ea_mode )
                                dregs[ ea_reg ].b = result;
                            else if ( 1 == ea_mode )
                                aregs[ ea_reg ] = result;
                            else
                                setui8( address, result );
                        }
                        else if ( 1 == op_size ) // word
                        {
                            uint16_t val = effective_value16( ea_mode, ea_reg, address );
                            uint16_t result = do_sub( val, dregs[ op_reg ].w, true, false );

                            if ( 0 == ea_mode )
                                dregs[ ea_reg ].w = result;
                            else if ( 1 == ea_mode )
                                aregs[ ea_reg ] = result;
                            else
                                setui16( address, result );
                        }
                        else // long
                        {
                            uint32_t val = effective_value32( ea_mode, ea_reg, address );
                            uint32_t result = do_sub( val, dregs[ op_reg ].l, true, false );

                            if ( 0 == ea_mode )
                                dregs[ ea_reg ].l = result;
                            else if ( 1 == ea_mode )
                                aregs[ ea_reg ] = result;
                            else
                                setui32( address, result );
                        }
                    }
                }
                break;
            }
            case 0xa: // unimplemented instruction a-line trap (macOS used this for system calls)
            {
                emulator_invoke_68k_trap10( *this, op );
                break;
            }
            case 0xb: // eor, cmpm, cmp, cmpa
            {
                if ( 3 == op_size ) // cmpa
                {
                    uint32_t source;
                    uint16_t bit8 = op_mode >> 2; // opbit( 8 );
                    if ( bit8 )
                    {
                        op_size = 2;
                        source = effective_value32( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                    }
                    else
                    {
                        op_size = 1;
                        source = (int16_t) effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                    }
                    do_sub( aregs[ op_reg ], source, false, false );
                }
                else if ( op_mode <= 2 ) // cmp
                {
                    uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                    if ( 0 == op_mode )
                        do_sub( dregs[ op_reg ].b, effective_value8( ea_mode, ea_reg, address ), false, false );
                    else if ( 1 == op_mode )
                        do_sub( dregs[ op_reg ].w, effective_value16( ea_mode, ea_reg, address ), false, false );
                    else
                        do_sub( dregs[ op_reg ].l, effective_value32( ea_mode, ea_reg, address ), false, false );
                }
                else if ( 1 == ea_mode ) // cmpm
                {
                    if ( 0 == op_size )
                    {
                        uint8_t source = getui8( aregs[ ea_reg ] );
                        aregs[ ea_reg ] += address_register_delta( ea_reg, op_size );
                        uint8_t destination = getui8( aregs[ op_reg ] );
                        aregs[ op_reg ] += address_register_delta( op_reg, op_size );
                        do_sub( destination, source, false, false );
                    }
                    else if ( 1 == op_size )
                    {
                        uint16_t source = getui16( aregs[ ea_reg ] );
                        aregs[ ea_reg ] += 2;
                        uint16_t destination = getui16( aregs[ op_reg ] );
                        aregs[ op_reg ] += 2;
                        do_sub( destination, source, false, false );
                    }
                    else
                    {
                        uint32_t source = getui32( aregs[ ea_reg ] );
                        aregs[ ea_reg ] += 4;
                        uint32_t destination = getui32( aregs[ op_reg ] );
                        aregs[ op_reg ] += 4;
                        do_sub( destination, source, false, false );
                    }
                }
                else // eor
                {
                    if ( 0 == ea_mode )
                    {
                        if ( 0 == op_size )
                        {
                            dregs[ ea_reg ].b ^= dregs[ op_reg ].b;
                            set_nzcv8( dregs[ ea_reg ].b );
                        }
                        else if ( 1 == op_size )
                        {
                            dregs[ ea_reg ].w ^= dregs[ op_reg ].w;
                            set_nzcv16( dregs[ ea_reg ].w );
                        }
                        else
                        {
                            dregs[ ea_reg ].l ^= dregs[ op_reg ].l;
                            set_nzcv32( dregs[ ea_reg ].l );
                        }
                    }
                    else
                    {
                        uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                        if ( 0 == op_size )
                        {
                            uint8_t val = dregs[ op_reg ].b ^ effective_value8( ea_mode, ea_reg, address );
                            set_nzcv8( val );
                            setui8( address, val );
                        }
                        else if ( 1 == op_size )
                        {
                            uint16_t val = dregs[ op_reg ].w ^ effective_value16( ea_mode, ea_reg, address );
                            set_nzcv16( val );
                            setui16( address, val );
                        }
                        else
                        {
                            uint32_t val = dregs[ op_reg ].l ^ effective_value32( ea_mode, ea_reg, address );
                            set_nzcv32( val );
                            setui32( address, val );
                        }
                    }
                }
                break;
            }
            case 0xc: // mulu / muls / abcd / exg / and
            {
                uint16_t bit8 = op_mode >> 2; // opbit( 8 );
                uint16_t bits5_4 = ea_mode >> 1;

                if ( 4 == op_mode && 0 == bits5_4 ) // abcd
                {
                    if ( opbit( 3 ) ) // address register predecrement mode
                    {
                        aregs[ ea_reg ] -= address_register_delta( ea_reg, 0 );
                        uint8_t source = getui8( aregs[ ea_reg ] );
                        aregs[ op_reg ] -= address_register_delta( op_reg, 0 );
                        setui8( aregs[ op_reg ], bcd_add( source, getui8( aregs[ op_reg ] ) ) );
                    }
                    else // data register mode
                        dregs[ op_reg ].b = bcd_add( dregs[ op_reg ].b, dregs[ ea_reg ].b );
                }
                else if ( 3 == op_mode ) // mulu
                {
                    op_size = 1; // word operation
                    uint32_t left = effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                    uint32_t right = dregs[ op_reg ].w;
                    uint32_t result = left * right;
                    set_nzcv32( result );
                    dregs[ op_reg ].l = result;
                }
                else if ( 7 == op_mode ) // muls
                {
                    op_size = 1; // word operation
                    int32_t left = (int16_t) effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                    int32_t right = (int16_t) dregs[ op_reg ].w;
                    int32_t result = left * right;
                    set_nzcv32( result );
                    dregs[ op_reg ].l = result;
                }
                else if ( bit8 && 0 == bits5_4 ) // exg
                {
                    uint16_t the_op_mode = opbits( 3, 5 );
                    if ( 8 == the_op_mode )
                        std::swap( dregs[ op_reg ].l, dregs[ ea_reg ].l );
                    else if ( 9 == the_op_mode )
                        std::swap( aregs[ op_reg ], aregs[ ea_reg ] );
                    else if ( 0x11 == the_op_mode )
                        std::swap( dregs[ op_reg ].l, aregs[ ea_reg ] );
                    else
                        unhandled();
                }
                else // and
                {
                    uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                    if ( bit8 ) // Dn & <ea> => <ea>
                    {
                        if ( 0 == op_size )
                        {
                            uint8_t val = effective_value8( ea_mode, ea_reg, address );
                            val &= dregs[ op_reg ].b;
                            set_nzcv8( val );
                            setui8( address, val );
                        }
                        else if ( 1 == op_size )
                        {
                            uint16_t val = effective_value16( ea_mode, ea_reg, address );
                            val &= dregs[ op_reg ].w;
                            set_nzcv16( val );
                            setui16( address, val );
                        }
                        else
                        {
                            uint32_t val = effective_value32( ea_mode, ea_reg, address );
                            val &= dregs[ op_reg ].l;
                            set_nzcv32( val );
                            setui32( address, val );
                        }
                    }
                    else // <ea> & Dn => Dn
                    {
                        if ( 0 == op_size )
                        {
                            dregs[ op_reg ].b &= effective_value8( ea_mode, ea_reg, address );
                            set_nzcv8( dregs[ op_reg ].b );
                        }
                        else if ( 1 == op_size )
                        {
                            dregs[ op_reg ].w &= effective_value16( ea_mode, ea_reg, address );
                            set_nzcv16( dregs[ op_reg ].w );
                        }
                        else
                        {
                            dregs[ op_reg ].l &= effective_value32( ea_mode, ea_reg, address );
                            set_nzcv32( dregs[ op_reg ].l );
                        }
                    }
                }
                break;
            }
            case 0xd: // add / addx / adda
            {
                if ( 3 == op_size ) // adda
                {
                    if ( opbit( 8 ) ) // long
                    {
                        op_size = 2;
                        aregs[ op_reg ] += effective_value32( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                    }
                    else // word
                    {
                        op_size = 1;
                        aregs[ op_reg ] += (int16_t) effective_value16( ea_mode, ea_reg, effective_address( ea_mode, ea_reg, op_size ) );
                    }
                }
                else if ( 0 == opbits( 4, 2 ) && opbit( 8 ) ) // addx
                {
                    if ( opbit( 3 ) ) // true if both operands are memory with a register predecrement mode, false if both are d registers
                    {
                        if ( 0 == op_size )
                        {
                            aregs[ ea_reg ] -= address_register_delta( ea_reg, op_size );
                            uint8_t source = getui8( aregs[ ea_reg ] );
                            aregs[ op_reg ] -= address_register_delta( op_reg, op_size );
                            setui8( aregs[ op_reg ], do_add( getui8( aregs[ op_reg ] ), source, true, true ) );
                        }
                        else if ( 1 == op_size )
                        {
                            aregs[ ea_reg ] -= 2;
                            uint16_t source = getui16( aregs[ ea_reg ] );
                            aregs[ op_reg ] -= 2;
                            setui16( aregs[ op_reg ], do_add( getui16( aregs[ op_reg ] ), source, true, true ) );
                        }
                        else
                        {
                            aregs[ ea_reg ] -= 4;
                            uint32_t source = getui32( aregs[ ea_reg ] );
                            aregs[ op_reg ] -= 4;
                            setui32( aregs[ op_reg ], do_add( getui32( aregs[ op_reg ] ), source, true, true ) );
                        }
                    }
                    else // both are d registers
                    {
                        if ( 0 == op_size )
                            dregs[ op_reg ].b = do_add( dregs[ op_reg ].b, dregs[ ea_reg ].b, true, true );
                        else if ( 1 == op_size )
                            dregs[ op_reg ].w = do_add( dregs[ op_reg ].w, dregs[ ea_reg ].w, true, true );
                        else
                            dregs[ op_reg ].l = do_add( dregs[ op_reg ].l, dregs[ ea_reg ].l, true, true );
                    }
                }
                else // add
                {
                    uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                    if ( 0 != ( op_mode & 4 ) ) // Dn + <ea> => ea
                    {
                        if ( 0 == op_size ) // byte
                            setui8( address, do_add( effective_value8( ea_mode, ea_reg, address ), dregs[ op_reg ].b, true, false ) );
                        else if ( 1 == op_size ) // word
                            setui16( address, do_add( effective_value16( ea_mode, ea_reg, address ), dregs[ op_reg ].w, true, false ) );
                        else
                            setui32( address, do_add( effective_value32( ea_mode, ea_reg, address ), dregs[ op_reg ].l, true, false ) );
                    }
                    else // <ea> + Dn => Dn
                    {
                        if ( 0 == op_size ) // byte
                            dregs[ op_reg ].b = do_add( dregs[ op_reg ].b, effective_value8( ea_mode, ea_reg, address ), true, false );
                        else if ( 1 == op_size ) // word
                            dregs[ op_reg ].w = do_add( dregs[ op_reg ].w, effective_value16( ea_mode, ea_reg, address ), true, false );
                        else
                            dregs[ op_reg ].l = do_add( dregs[ op_reg ].l, effective_value32( ea_mode, ea_reg, address ), true, false );
                    }
                }
                break;
            }
            case 0xe: // ASd / LSd / ROXd / ROd
            {
                if ( 3 == op_size && op_reg > 3 )
                {
                    bit_field();
                    break;
                }
                if ( 3 == op_size ) // memory rotate
                {
                    if ( ea_mode <= 1 )
                        unhandled();

                    op_size = 1; // memory rotations are always Word
                    uint32_t address = effective_address( ea_mode, ea_reg, op_size );
                    uint16_t value = effective_value16( ea_mode, ea_reg, address );
                    bool original_signed = sign16( value );

                    if ( 0 == op_reg || 1 == op_reg ) // ASd / LSd memory
                    {
                        bool is_asd = ( 0 == op_reg );

                        if ( opbit( 8 ) ) // left. ASL / LSL memory
                        {
                            setflags_cx( original_signed );
                            value <<= 1;
                        }
                        else // right. ASR / LSR memory
                        {
                            setflags_cx( value & 1 );
                            value >>= 1;
                            if ( is_asd && original_signed )
                                value |= 0x8000;
                        }
                        if ( is_asd )
                            setflag_v( original_signed != sign16( value ) );
                        else
                            setflag_v( false );
                    }
                    else // ROd / ROXd memory
                    {
                        assert( 2 == op_reg || 3 == op_reg );
                        bool is_rox = ( 2 == op_reg );
                        bool original_x = flag_x();

                        if ( opbit( 8 ) ) // left. ROL / ROXL memory
                        {
                            if ( is_rox )
                                setflags_cx( sign16( value ) );
                            else // ROL
                                setflag_c( original_signed );

                            value <<= 1;
                            if ( ( is_rox && original_x ) || ( !is_rox && original_signed ) )
                                value |= 1;
                        }
                        else // right. ROR / ROXR memory
                        {
                            setflag_c( value & 1 );
                            if ( is_rox )
                                setflag_x( value & 1 );

                            value >>= 1;
                            if ( ( is_rox && original_x ) || ( !is_rox && flag_c() ) )
                                value |= 0x8000;
                        }
                        setflag_v( false );
                    }

                    set_nz16( value );
                    setui16( address, value );
                }
                else // register rotate
                {
                    uint16_t bits4_3 = ea_mode & 3;
                    uint32_t shift = opbit( 5 ) ? ( dregs[op_reg].l & 0x3f ) : ( 0 == op_reg ) ? 8 : op_reg;
                    uint8_t width = 8 << op_size;
                    uint32_t value;
                    if ( 0 == op_size )
                        value = dregs[ ea_reg ].b;
                    else if ( 1 == op_size )
                        value = dregs[ ea_reg ].w;
                    else
                        value = dregs[ ea_reg ].l;

                    if ( bits4_3 <= 1 ) // ASd / LSd
                    {
                        const bool is_arith = ( 0 == bits4_3 );
                        bool last = false;

                        if ( opbit( 8 ) ) // left: ASL / LSL
                        {
                            save_rotate( ea_reg, op_size, do_lsl( value, width, shift, last ) );
                            setflag_v( is_arith ? asl_sign_changed( value, width, shift ) : false );
                        }
                        else // right: ASR / LSR
                        {
                            save_rotate( ea_reg, op_size, is_arith ? do_asr( value, width, shift, last ) : do_lsr( value, width, shift, last ) );
                            setflag_v( false );
                        }

                        if ( 0 == shift )
                            setflag_c( false );
                        else
                            setflags_cx( last );
                    }
                    else if ( 2 == bits4_3 ) // ROXd
                    {
                        bool x = flag_x();
                        save_rotate( ea_reg, op_size, opbit( 8 ) ? do_roxl( value, width, shift, x ) : do_roxr( value, width, shift, x ) );
                        setflag_v( false );
                        if ( 0 == shift )
                            setflag_c( x );
                        else
                            setflags_cx( x );
                    }
                    else // bits4_3 == 3 : ROd
                    {
                        bool c = false;
                        save_rotate( ea_reg, op_size, opbit( 8 ) ? do_rol( value, width, shift, c ) : do_ror( value, width, shift, c ) );
                        setflag_v( false );
                        setflag_c( c );
                    }
                }
                break;
            }
            case 0xf: // unimplemented instruction f-line trap
            {
                if ( handle_trap( 11, pc ) )
                    continue;
                break;
            }
            default:
                unhandled();
        } // switch

        pc += 2;
completed:
        if ( trace_after && !( g_State & stateEndEmulation ) )
            handle_trap( 9, pc );
    } // for

    return instructions;
} //run
