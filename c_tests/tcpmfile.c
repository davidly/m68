/*
    File offsets under CP/M-68K, for elfto68k's nlcpm.c library and the emulator's BDOS.
    Checks lseek ranges, file sizes, and BDOS random/sequential record handling against the
    CP/M-68K Programmer's Guide. Prints only failures, then a summary line.
    CP/M sizes are whole 128-byte records; write() pads a partial last record with ^Z.
*/

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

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

static const long max_size = 0x40000L * 128; // 32 megabytes: random records 0 through 0x3ffff

static void write_file( const char * name, const char * data, size_t len )
{
    int fd = open( name, O_CREAT | O_TRUNC | O_WRONLY, 0666 );
    check( fd >= 0, "create", fd );
    check( (long) len == write( fd, data, len ), "write", len );
    close( fd );
}

static long file_length( const char * name )
{
    struct stat st;
    if ( 0 != stat( name, &st ) )
        return -1;
    return st.st_size;
}

static void test_library()
{
    const char * name = "TCPMF.DAT";
    char buf[ 300 ];

    // Sizes, reads and SEEK_END use whole records, so binary data is never cut short.
    write_file( name, "hello", 5 );
    check( 128 == file_length( name ), "stat size of a 5 byte file", file_length( name ) );
    int fd = open( name, O_RDONLY );
    long n = read( fd, buf, sizeof( buf ) );
    check( 128 == n && 0 == memcmp( buf, "hello\x1a", 6 ) && 0x1a == buf[ 127 ], "read of a 5 byte file", n );
    check( 128 == lseek( fd, 0, SEEK_END ), "SEEK_END of a 5 byte file", lseek( fd, 0, SEEK_END ) );
    close( fd );

    // O_APPEND treats the file as text: it writes over the ^Z padding.
    fd = open( name, O_WRONLY | O_APPEND );
    check( 6 == write( fd, " world", 6 ), "append", 0 );
    close( fd );
    fd = open( name, O_RDONLY );
    n = read( fd, buf, sizeof( buf ) );
    check( 128 == n && 0 == memcmp( buf, "hello world\x1a", 12 ), "read after append", n );

    // Positions outside 0 to 32 megabytes fail with EINVAL and leave the offset alone.
    check( 4 == lseek( fd, 4, SEEK_SET ), "SEEK_SET 4", 0 );
    errno = 0;
    n = lseek( fd, -1, SEEK_SET );
    check( -1 == n && EINVAL == errno, "SEEK_SET -1 fails with EINVAL", n );
    n = lseek( fd, -5, SEEK_CUR );
    check( -1 == n && EINVAL == errno, "SEEK_CUR before the start fails", n );
    n = lseek( fd, -129, SEEK_END );
    check( -1 == n && EINVAL == errno, "SEEK_END before the start fails", n );
    check( 4 == lseek( fd, 0, SEEK_CUR ), "offset unchanged after failed seeks", lseek( fd, 0, SEEK_CUR ) );
    check( 1 == read( fd, buf, 1 ) && 'o' == buf[ 0 ], "read after failed seeks", buf[ 0 ] );
    check( max_size == lseek( fd, max_size, SEEK_SET ), "seek to 32 megabytes", 0 );
    errno = 0;
    n = lseek( fd, max_size + 1, SEEK_SET );
    check( -1 == n && EINVAL == errno, "seek past 32 megabytes fails", n );
    close( fd );

    // Writing at the 32 megabyte limit fails without touching the file.
    fd = open( name, O_WRONLY );
    lseek( fd, max_size, SEEK_SET );
    errno = 0;
    n = write( fd, "x", 1 );
    check( -1 == n && EFBIG == errno, "write at 32 megabytes fails with EFBIG", n );
    close( fd );
    check( 128 == file_length( name ), "size unchanged by failed write", file_length( name ) );

    // Reads and writes that straddle records, including ^Z in the middle of the data.
    for ( int i = 0; i < 300; i++ )
        buf[ i ] = (char) ( ( i * 7 ) & 0xff );
    buf[ 150 ] = 0x1a;
    write_file( name, buf, 300 );
    check( 384 == file_length( name ), "size of a 300 byte file is 3 records", file_length( name ) );
    char in[ 300 ];
    fd = open( name, O_RDWR );
    check( 120 == lseek( fd, 120, SEEK_SET ), "seek to 120", 0 );
    n = read( fd, in, 20 );
    check( 20 == n && 0 == memcmp( in, buf + 120, 20 ), "read across a record boundary", n );
    lseek( fd, 250, SEEK_SET );
    n = read( fd, in, 200 );
    check( 134 == n && 0 == memcmp( in, buf + 250, 50 ) && 0x1a == in[ 50 ] && 0x1a == in[ 133 ],
           "read stops at the end of the last record", n );
    lseek( fd, 126, SEEK_SET );
    check( 4 == write( fd, "WXYZ", 4 ), "write across a record boundary", 0 );
    memcpy( buf + 126, "WXYZ", 4 );
    lseek( fd, 0, SEEK_SET );
    n = read( fd, in, 300 );
    check( 300 == n && 0 == memcmp( in, buf, 300 ), "contents after the boundary write", n );
    check( 384 == lseek( fd, 0, SEEK_END ), "SEEK_END is the end of the last record", 0 );
    close( fd );
    unlink( name );
} //test_library

struct FCB
{
    unsigned char dr;
    char n[ 8 ];
    char t[ 3 ];
    unsigned char ex, s1, s2, rc;
    unsigned char d[ 16 ];
    unsigned char cr, r0, r1, r2;
} __attribute__((packed));

static FCB fcb;
static unsigned char dma[ 128 ];

static long record() { return ( (long) fcb.r0 << 16 ) | ( (long) fcb.r1 << 8 ) | fcb.r2; }

static void set_record( long r )
{
    fcb.r0 = (unsigned char) ( r >> 16 );
    fcb.r1 = (unsigned char) ( r >> 8 );
    fcb.r2 = (unsigned char) r;
}

static long bdos( long function, long r = -1 )
{
    if ( r >= 0 )
        set_record( r );
    return bdos_cpm( function, (long) &fcb ) & 0xffff;
}

static void test_bdos()
{
    memset( &fcb, 0, sizeof( fcb ) );
    memcpy( fcb.n, "TCPMR   ", 8 );
    memcpy( fcb.t, "DAT", 3 );
    bdos( 19 ); // delete any leftover copy
    memset( &fcb, 0, sizeof( fcb ) );
    memcpy( fcb.n, "TCPMR   ", 8 );
    memcpy( fcb.t, "DAT", 3 );
    check( 0 == ( 0xff & bdos( 22 ) ), "make file", 0 );
    bdos_cpm( 26, (long) dma ); // set the DMA address

    for ( long r = 0; r < 3; r++ )
    {
        memset( dma, 'A' + r, 128 );
        long result = bdos( 34, r );
        check( 0 == result, "write random", result );
    }

    // Function 36 gives the last record written by Write Random (34).
    set_record( 0 );
    long result = bdos( 36 );
    check( 0 == result && 2 == record(), "set random record after write random", record() );

    // Write Sequential (21) after Write Random rewrites that record; then the position follows it.
    memset( dma, 'X', 128 );
    result = bdos( 21 );
    check( 0 == result, "write sequential", result );
    bdos( 36 );
    check( 3 == record(), "set random record after write sequential", record() );
    result = bdos( 33, 2 );
    check( 0 == result && 'X' == dma[ 0 ], "write sequential rewrote record 2", dma[ 0 ] );

    // Read Random (33) leaves the position on the record read, so Read Sequential (20) rereads it.
    result = bdos( 33, 1 );
    check( 0 == result && 'B' == dma[ 0 ], "read random record 1", dma[ 0 ] );
    bdos( 36 );
    check( 1 == record(), "set random record after read random", record() );
    memset( dma, 0, 128 );
    result = bdos( 20 );
    check( 0 == result && 'B' == dma[ 0 ], "read sequential after read random", dma[ 0 ] );
    bdos( 36 );
    check( 2 == record(), "set random record after read sequential", record() );

    // Records above 0x3ffff are out of range (6); 0x3ffff itself is merely unwritten.
    result = bdos( 33, 0x40000 );
    check( 6 == result, "read random record 0x40000", result );
    result = bdos( 34, 0x40000 );
    check( 6 == result, "write random record 0x40000", result );
    result = bdos( 34, 0xffffff );
    check( 6 == result, "write random record 0xffffff", result );
    result = bdos( 33, 0x3ffff );
    check( 1 == result || 4 == result, "read random unwritten record 0x3ffff", result );

    result = bdos( 35 );
    check( 0 == result && 3 == record(), "compute file size", record() );

    bdos( 16 ); // close
    bdos_cpm( 26, (long) g_base_page + 0x80 ); // nlcpm.c uses the default DMA buffer
    bdos( 19 ); // delete
} //test_bdos

int main()
{
    test_library();
    test_bdos();
    if ( failures )
        printf( "tcpmfile failed %d checks\n", failures );
    else
        printf( "tcpmfile completed with great success\n" );
    return failures ? 1 : 0;
}
