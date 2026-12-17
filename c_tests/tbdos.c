/*
    CP/M-68K BDOS conformance checks for the emulator, against the CP/M-68K Programmer's Guide.
    Covers return values (9, 10, 21, 26), Search For Next (18) taking no FCB, Program Load (59) and
    Set Exception Vector (61) failures leaving the caller's parameter block intact, the vector list
    for 61, Direct BIOS Call (50), Chain To Program (47) rejecting a long name, and the drive functions
    Return Login Vector (24), Set File Attributes (30), Get Disk Parameters (31), Get Disk Free Space (46).
    Prints only failures, then a summary line.
*/

#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

extern "C" long bdos_cpm( long number, long arg0 );
extern struct BasePageCPM * g_base_page;

static int failures = 0;

static void check( bool ok, const char * what, long got )
{
    if ( !ok )
    {
        printf( "FAIL: %s (got %ld)\n", what, got );
        failures++;
    }
}

// trap #2 with any D1, reporting D1 and D2 afterwards. D0 starts as the function number,
// so a function that doesn't set its result returns its own number.

static const long d2_marker = 0x5a5aa5a5;

static long trap2( long function, long d1in, long * d1out = 0, long * d2out = 0 )
{
    register long d0 asm( "d0" ) = function;
    register long d1 asm( "d1" ) = d1in;
    register long d2 asm( "d2" ) = d2_marker;
    asm volatile( "trap #2" : "+d"( d0 ), "+d"( d1 ), "+d"( d2 ) : : "memory" );
    if ( d1out )
        *d1out = d1;
    if ( d2out )
        *d2out = d2;
    return d0;
}

struct FCB
{
    unsigned char dr;
    char n[ 8 ];
    char t[ 3 ];
    unsigned char ex, s1, s2, rc;
    unsigned char d[ 16 ];
    unsigned char cr, r0, r1, r2;
} __attribute__((packed));

static void set_name( FCB & fcb, const char * name, const char * type )
{
    memset( &fcb, 0, sizeof( fcb ) );
    memcpy( fcb.n, name, 8 );
    memcpy( fcb.t, type, 3 );
}

static unsigned char dma[ 128 ];

static void default_dma() { bdos_cpm( 26, (long) g_base_page + 0x80 ); } // nlcpm.c uses the default DMA buffer

static void test_return_values()
{
    long result = trap2( 9, (long) "$" );
    check( 0 == ( result & 0xffff ), "print string returns 0", result );

    unsigned char buffer[ 4 ] = { 0, 0x55, 0x55, 0x55 }; // mx 0: nothing to read
    result = trap2( 10, (long) buffer );
    check( 0 == ( result & 0xffff ) && 0 == buffer[ 1 ], "read console buffer returns 0", result );

    result = trap2( 26, (long) dma );
    check( 0 == ( result & 0xffff ), "set dma address returns 0", result );
    default_dma();
} //test_return_values

static void test_search()
{
    const char * names[] = { "TBDS1.TMP", "TBDS2.TMP", "TBDS3.TMP" };
    for ( int i = 0; i < 3; i++ )
    {
        int fd = open( names[ i ], O_CREAT | O_TRUNC | O_WRONLY, 0666 );
        check( fd >= 0, "create search file", fd );
        write( fd, "x", 1 );
        close( fd );
    }

    FCB pattern;
    set_name( pattern, "TBDS????", "TMP" );
    bdos_cpm( 26, (long) dma );
    int found = 0;
    long result = trap2( 17, (long) &pattern ) & 0xff;
    check( 0 == result, "search for first", result );
    while ( 0xff != result && found < 10 )
    {
        check( 0 == memcmp( dma + 32 * result + 1, "TBDS", 4 ), "search found a matching name", found );
        found++;

        // the guide's Search For Next takes no FCB. Pass garbage, then an unrelated FCB.
        if ( found & 1 )
            result = trap2( 18, 0 ) & 0xff;
        else
        {
            FCB other;
            set_name( other, "ZZZZZZZZ", "ZZZ" );
            result = trap2( 18, (long) &other ) & 0xff;
        }
    }
    check( 3 == found, "search for next ignores D1 and finds all three files", found );
    default_dma();

    for ( int i = 0; i < 3; i++ )
        unlink( names[ i ] );
} //test_search

static void test_write_sequential()
{
    FCB fcb;
    set_name( fcb, "TBDW    ", "TMP" );
    trap2( 19, (long) &fcb ); // delete any leftover copy
    set_name( fcb, "TBDW    ", "TMP" );
    check( 0 == ( 0xff & trap2( 22, (long) &fcb ) ), "make file", 0 );
    bdos_cpm( 26, (long) dma );
    memset( dma, 'A', 128 );
    long result = trap2( 21, (long) &fcb ) & 0xffff;
    check( 0 == result, "write sequential", result );

    // module 64 starts at 32 megabytes, past the last record CP/M-68K allows: no data block (2)
    fcb.s2 = 64;
    fcb.ex = 0;
    fcb.cr = 0;
    result = trap2( 21, (long) &fcb ) & 0xffff;
    check( 2 == result, "write sequential past 32 MB returns 2", result );

    trap2( 16, (long) &fcb ); // close
    default_dma();
    set_name( fcb, "TBDW    ", "TMP" );
    trap2( 19, (long) &fcb );
} //test_write_sequential

struct LPB
{
    unsigned long fcb, low, high, basepage, stack;
    unsigned short flags;
} __attribute__((packed));

static void test_program_load()
{
    FCB fcb;
    set_name( fcb, "TBDNONE ", "68K" ); // never opened
    LPB lpb = { (unsigned long) &fcb, 0x12345678, 0x9abcdef0, 0x11223344, 0x55667788, 0x0102 };
    LPB before = lpb;
    long result = trap2( 59, (long) &lpb ) & 0xffff;
    check( result >= 1 && result <= 3, "program load of an unopened file fails", result );
    check( 0 == memcmp( &lpb, &before, sizeof( lpb ) ), "failed program load leaves the parameter block", lpb.low );
} //test_program_load

struct EPB
{
    unsigned short vector;
    unsigned long newvalue, oldvalue;
} __attribute__((packed));

static void test_exception_vectors()
{
    const unsigned short bad[] = { 0, 1, 12, 31, 34, 35, 40, 63, 64 };
    for ( size_t i = 0; i < sizeof( bad ) / sizeof( bad[ 0 ] ); i++ )
    {
        EPB epb = { bad[ i ], 0x12345678, 0x9abcdef0 };
        long result = trap2( 61, (long) &epb ) & 0xffff;
        check( 0xff == result, "set exception vector rejects a vector not in Table 4-21", bad[ i ] );
        check( bad[ i ] == epb.vector && 0x12345678 == epb.newvalue && 0x9abcdef0 == epb.oldvalue,
               "rejected exception vector leaves the parameter block", epb.vector );
    }

    EPB epb = { 39, 0x00001234, 0 }; // trap 7
    long result = trap2( 61, (long) &epb ) & 0xffff;
    check( 0 == result, "set exception vector 39", result );
    unsigned long original = epb.oldvalue;
    epb.newvalue = original;
    result = trap2( 61, (long) &epb ) & 0xffff;
    check( 0 == result && 0x1234 == epb.oldvalue && 39 == epb.vector, "exception vector 39 returns the old value", epb.oldvalue );
} //test_exception_vectors

struct BPB
{
    unsigned short function;
    unsigned long p1, p2;
} __attribute__((packed));

static void test_direct_bios()
{
    // BIOS 22 sets an exception vector and returns the old one
    BPB bpb = { 22, 38, 0x00002468 }; // trap 6
    long d1 = 0, d2 = 0;
    long original = trap2( 50, (long) &bpb, &d1, &d2 );
    check( (long) &bpb == d1 && d2_marker == d2, "direct bios call preserves D1 and D2", d2 );
    bpb.p2 = original;
    long result = trap2( 50, (long) &bpb );
    check( 0x2468 == result, "direct bios call returns the bios result", result );
} //test_direct_bios

static void test_chain()
{
    // a name too long for 8.3 is rejected and the program continues
    static const char cmd[] = "ABCDEFGHIJKLMNOPQRSTU.68K ARG";
    dma[ 0 ] = (unsigned char) strlen( cmd );
    memcpy( dma + 1, cmd, strlen( cmd ) + 1 );
    bdos_cpm( 26, (long) dma );
    long result = trap2( 47, 0 ) & 0xffff;
    check( 0xff == result, "chain to a too-long program name fails", result );
    default_dma();
} //test_chain

static void test_drive_functions()
{
    long result = trap2( 24, 0 ) & 0xffff;
    check( 1 == result, "login vector is drive A only", result );

    // Get Disk Parameters writes a 16-byte DPB to D1: SPT, BSH, BLM, EXM, res, DSM, DRM, res, CKS, OFF
    unsigned char dpb[ 18 ];
    memset( dpb, 0x55, sizeof( dpb ) );
    result = trap2( 31, (long) dpb ) & 0xffff;
    check( 0 == result, "get disk parameters returns 0", result );
    unsigned bsh = dpb[ 2 ], blm = dpb[ 3 ];
    unsigned dsm = ( dpb[ 6 ] << 8 ) | dpb[ 7 ];
    unsigned drm = ( dpb[ 8 ] << 8 ) | dpb[ 9 ];
    check( blm + 1 == ( 1u << bsh ), "block mask matches the block shift", blm );
    check( dsm > 255 && drm > 0, "disk has blocks and directory entries", dsm );
    check( 0x55 == dpb[ 16 ] && 0x55 == dpb[ 17 ], "get disk parameters writes only 16 bytes", dpb[ 16 ] );

    // Get Disk Free Space puts a longword sector count in the DMA buffer; at most the disk's size
    memset( dma, 0, sizeof( dma ) );
    bdos_cpm( 26, (long) dma );
    result = trap2( 46, 0 ) & 0xffff;
    unsigned long sectors = ( (unsigned long) dma[ 0 ] << 24 ) | ( (unsigned long) dma[ 1 ] << 16 ) | ( dma[ 2 ] << 8 ) | dma[ 3 ];
    check( 0 == result, "get disk free space returns 0", result );
    check( sectors > 0 && sectors <= ( dsm + 1UL ) * ( blm + 1 ), "free sectors fit on the disk", (long) sectors );
    default_dma();

    // Set File Attributes: 0 for a file that exists (attribute bits set in f1 and t1), 0xff otherwise
    int fd = open( "TBDATTR.TMP", O_CREAT | O_TRUNC | O_WRONLY, 0666 );
    write( fd, "x", 1 );
    close( fd );
    FCB fcb;
    set_name( fcb, "TBDATTR ", "TMP" );
    fcb.n[ 0 ] |= 0x80;
    fcb.t[ 0 ] |= 0x80;
    result = trap2( 30, (long) &fcb ) & 0xffff;
    check( 0 == result, "set file attributes on an existing file", result );
    unlink( "TBDATTR.TMP" );
    set_name( fcb, "TBDNONE ", "TMP" );
    result = trap2( 30, (long) &fcb ) & 0xffff;
    check( 0xff == result, "set file attributes on a missing file", result );
} //test_drive_functions

int main()
{
    test_return_values();
    test_search();
    test_write_sequential();
    test_program_load();
    test_exception_vectors();
    test_direct_bios();
    test_chain();
    test_drive_functions();
    if ( failures )
        printf( "tbdos failed %d checks\n", failures );
    else
        printf( "tbdos completed with great success\n" );
    return failures ? 1 : 0;
}
