/* tbig.c -- validates random and sequential file i/o at cp/m-68k's documented
   32mb (0x3ffff record) file size limit. each 128-byte record is stamped
   with its own record number so misdirected records are caught exactly. */

#include <stdio.h>
#include <fcntl.h>

#ifdef __STDC_VERSION__
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
typedef uint32_t record_word;
#define CREATE_MODE 0600
#else
/* The Aztec compilers have 32-bit longs and their own creat mode. */
typedef unsigned long record_word;
#define CREATE_MODE 2
long lseek();
#endif

#define RECSIZE    128
#define LASTVALID  0x3ffffL     /* highest legal cp/m-68k random record number */
#define TBIG_FILE  "tbig.dat"
#define PAYLOAD_WORDS  ( RECSIZE / sizeof( record_word ) - 1 )
#define PATTERN_WORDS  ( 256 / sizeof( record_word ) + PAYLOAD_WORDS )

/* Initialize the payload in byte order so native word copies preserve it
   on either endian. Keep one aligned pattern for each starting byte phase. */
static record_word patterns[ sizeof( record_word ) ][ PATTERN_WORDS ];
static int little_endian;

long str_to_long( s ) char * s;
{
    long v;
    int neg;

    v = 0L;
    neg = 0;
    if ( '-' == *s )
    {
        neg = 1;
        s++;
    }
    while ( *s >= '0' && *s <= '9' )
    {
        v = v * 10L + (long) ( *s - '0' );
        s++;
    }
    return neg ? -v : v;
}

static void init_patterns()
{
    unsigned int phase, i;
    record_word one;
    unsigned char * bytes;

    one = 1;
    little_endian = *(unsigned char *) &one;
    for ( phase = 0; phase < sizeof( record_word ); phase++ )
    {
        bytes = (unsigned char *) patterns[ phase ];
        for ( i = 0; i < sizeof( patterns[0] ); i++ )
            bytes[ i ] = (unsigned char) ( i + phase );
    }
}

/* Record stamps on disk are always big-endian. The same conversion
   encodes a record number and decodes a stamp read from disk. */
static record_word stamp_order( stamp ) record_word stamp;
{
    if ( !little_endian )
        return stamp;
    return ( stamp << 24 ) | ( ( stamp & 0xff00L ) << 8 ) |
           ( ( stamp >> 8 ) & 0xff00L ) | ( stamp >> 24 );
}

static record_word * record_payload( rec ) long rec;
{
    int first;

    first = ( (int) ( rec & 0xffL ) + sizeof( record_word ) ) & 0xff;
    return &patterns[ first & 3 ][ first >> 2 ];
}

static void fill_record( rec, b ) long rec; record_word * b;
{
    int i;
    record_word * expected;

    *b++ = stamp_order( (record_word) rec );
    expected = record_payload( rec );
    for ( i = PAYLOAD_WORDS; i; i-- )
        *b++ = *expected++;
}

static int check_record( rec, b ) long rec; record_word * b;
{
    int i;
    record_word * expected;

    if ( *b++ != stamp_order( (record_word) rec ) )
        return 0;
    expected = record_payload( rec );
    for ( i = PAYLOAD_WORDS; i; i-- )
        if ( *b++ != *expected++ )
            return 0;
    return 1;
}

static void show_error( str ) char * str;
{
    printf( "error: %s\n", str );
    exit( 1 );
}

static void probe_one( fd, rec, buf ) int fd; long rec; record_word * buf;
{
    long offset, result;

    offset = rec * (long) RECSIZE;
    result = lseek( fd, offset, 0 );
    if ( result != offset )
    {
        printf( "  record %ld (offset %ld): SEEK returned %ld, expected %ld\n", rec, offset, result, offset );
        return;
    }

    result = read( fd, buf, RECSIZE );
    if ( RECSIZE != result )
    {
        printf( "  record %ld (offset %ld): READ FAILED, result %ld\n", rec, offset, result );
        return;
    }

    if ( check_record( rec, buf ) )
        printf( "  record %ld (offset %ld): OK\n", rec, offset );
    else
        printf( "  record %ld (offset %ld): MISMATCH (stamp %lu)\n", rec, offset, (unsigned long) stamp_order( buf[0] ) );
}

int main( argc, argv ) int argc; char * argv[];
{
    long lastrec, rec, ok, bad, offset, seek_result;
    int fd, result;
    record_word buf[ RECSIZE / sizeof( record_word ) ];

    lastrec = LASTVALID;
    if ( argc > 1 )
        lastrec = str_to_long( argv[ 1 ] );

    printf( "tbig: validating %ld records (%ld bytes)\n", lastrec + 1L, ( lastrec + 1L ) * (long) RECSIZE );

    unlink( TBIG_FILE );
    fd = creat( TBIG_FILE, CREATE_MODE );
    if ( -1 == fd )
        show_error( "unable to create data file" );

    init_patterns();
    printf( "writing sequentially" );
    for ( rec = 0; rec <= lastrec; rec++ )
    {
        fill_record( rec, buf );
        result = write( fd, buf, RECSIZE );
        if ( RECSIZE != result )
        {
            printf( "\nwrite failed at record %ld, result %d\n", rec, result );
            show_error( "sequential write failed" );
        }
        if ( 0L == ( rec & 0xffffL ) )
            printf( "." );
    }
    printf( "\n" );

    result = close( fd );
    if ( 0 != result )
        show_error( "close after sequential write failed" );

    fd = open( TBIG_FILE, O_RDONLY );
    if ( -1 == fd )
        show_error( "unable to reopen data file read only" );

    printf( "verifying sequentially" );
    ok = 0L;
    bad = 0L;
    for ( rec = 0; rec <= lastrec; rec++ )
    {
        result = read( fd, buf, RECSIZE );
        if ( RECSIZE != result )
        {
            printf( "\nshort read at record %ld, result %d\n", rec, result );
            bad++;
            continue;
        }
        if ( check_record( rec, buf ) )
            ok++;
        else
        {
            bad++;
            if ( bad <= 10L )
                printf( "\nMISMATCH at record %ld (stamp read back: %lu)\n", rec, (unsigned long) stamp_order( buf[0] ) );
        }
        if ( 0L == ( rec & 0xffffL ) )
            printf( "." );
    }
    printf( "\nsequential verify: %ld ok, %ld bad\n", ok, bad );

    result = close( fd );
    if ( 0 != result )
        show_error( "close after sequential verify failed" );

    fd = open( TBIG_FILE, O_RDONLY );
    if ( -1 == fd )
        show_error( "unable to reopen data file for random probes" );

    printf( "\nrandom access boundary probes:\n" );
    probe_one( fd, 0L, buf );
    probe_one( fd, lastrec / 4L, buf );
    probe_one( fd, lastrec / 2L, buf );
    probe_one( fd, lastrec - 2L, buf );
    probe_one( fd, lastrec - 1L, buf );
    probe_one( fd, lastrec, buf );

    result = close( fd );
    if ( 0 != result )
        show_error( "close after random probes failed" );

    if ( lastrec == LASTVALID )
    {
        printf( "\nprobing one record past the documented 0x3ffff limit (record 0x40000)...\n" );
        fd = open( TBIG_FILE, O_RDWR );
        if ( -1 == fd )
            printf( "  can't reopen for the past-limit probe\n" );
        else
        {
            offset = ( LASTVALID + 1L ) * (long) RECSIZE;
            seek_result = lseek( fd, offset, 0 );
            if ( seek_result != offset )
                printf( "  lseek to record 0x40000 returned %ld, not %ld\n", seek_result, offset );
            else
            {
                fill_record( LASTVALID + 1L, buf );
                result = write( fd, buf, RECSIZE );
                if ( RECSIZE == result )
                    printf( "  write past 0x3ffff SUCCEEDED (allowed here; real cp/m-68k documents this as out of range)\n" );
                else
                    printf( "  write past 0x3ffff failed (result %d)\n", result );
            }
            close( fd );
        }
    }

    unlink( TBIG_FILE );

    if ( 0L == bad )
        printf( "\ntbig completed with great success\n" );
    else
        printf( "\ntbig FAILED: %ld bad records\n", bad );

    return ( 0L == bad ) ? 0 : 1;
}
