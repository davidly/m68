/* tlseek.c -- the cp/m-68k runtime's lseek accepts only positions from 0 to the
   documented 32mb file size limit, leaves the offset alone when it refuses one,
   and write stops at that limit, reporting any bytes it stored before it. */

#include <stdio.h>
#include <fcntl.h>
#include <errno.h>

#ifdef __STDC_VERSION__
#include <unistd.h>
#else
long lseek();
#endif

#define TLSEEK_FILE "tlseek.dat"
#define MAXSIZE 33554432L       /* 0x40000 records of 128 bytes */

static int failures = 0;

static void check( ok, what, got ) int ok; char * what; long got;
{
    if ( !ok )
    {
        printf( "FAIL: %s (got %ld)\n", what, got );
        failures++;
    }
}

int main()
{
    int fd;
    long n;
    char buf[ 8 ];

    unlink( TLSEEK_FILE );
    fd = open( TLSEEK_FILE, O_CREAT | O_TRUNC | O_RDWR, 0666 );
    check( fd >= 0, "open", (long) fd );
    check( 5 == write( fd, "hello", 5 ), "write", 0L );

    n = lseek( fd, 4L, 0 );
    check( 4L == n, "seek to 4", n );
    errno = 0;
    n = lseek( fd, -1L, 0 );
    check( -1L == n && EINVAL == errno, "SEEK_SET -1 fails with EINVAL", n );
    n = lseek( fd, -5L, 1 );
    check( -1L == n, "SEEK_CUR before the start fails", n );
    n = lseek( fd, -129L, 2 );
    check( -1L == n, "SEEK_END before the start fails", n );
    n = lseek( fd, 0L, 1 );
    check( 4L == n, "offset unchanged after failed seeks", n );
    buf[ 0 ] = 0;
    n = read( fd, buf, 1 );
    check( 1L == n && 'o' == buf[ 0 ], "read after failed seeks", (long) buf[ 0 ] );

    n = lseek( fd, MAXSIZE, 0 );
    check( MAXSIZE == n, "seek to 32 megabytes", n );
    n = lseek( fd, MAXSIZE + 1, 0 );
    check( -1L == n, "seek past 32 megabytes fails", n );
    n = write( fd, "x", 1 );
    check( -1L == n, "write at 32 megabytes fails", n );
    n = lseek( fd, 0L, 2 );
    check( 128L == n, "size unchanged by the failed write", n );

    /* a write that runs into the limit stores what fits and reports it */
    lseek( fd, MAXSIZE - 1, 0 );
    n = write( fd, "abc", 3 );
    check( 1L == n, "write running past 32 megabytes is partial", n );
    n = lseek( fd, 0L, 2 );
    check( MAXSIZE == n, "file is now 32 megabytes", n );

    close( fd );
    unlink( TLSEEK_FILE );

    if ( failures )
        printf( "tlseek failed %d checks\n", failures );
    else
        printf( "tlseek completed with great success\n" );
    return failures ? 1 : 0;
}
