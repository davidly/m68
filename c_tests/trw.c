#include <stdio.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>

void show_error( const char * str )
{
    printf( "error: %s, errno: %d\n", str, errno );
    exit( 1 );
}

#if ( defined( __linux__ ) || defined( __mc68000__ ) ) && !defined( WATCOM ) && !defined( CPM68K )
#include <stdint.h>
#ifdef __mc68000__
#include <linuxem.h>
#ifndef SYS__llseek
#define SYS__llseek emulator_sys__llseek
#endif
extern "C" long syscall( long number, ... );
#else
#include <sys/syscall.h>
#endif

static void check_file_syscalls( int fd )
{
    // Check the position without writing a large file. _llseek returns zero
    // and writes the position to memory, unlike the 64-bit lseek syscall.
#if defined( SYS__llseek )
    int64_t position = -1;
    if ( syscall( SYS__llseek, fd, 1, 29, &position, SEEK_SET ) != 0 || position != INT64_C( 4294967325 ) )
        show_error( "_llseek lost a high word or returned nonzero status" );
    if ( syscall( SYS__llseek, fd, 0, 0, &position, -1 ) != -1 || position != INT64_C( 4294967325 ) )
        show_error( "failed _llseek changed the output" );
#elif defined( __LP64__ )
    if ( syscall( SYS_lseek, fd, INT64_C( 4294967325 ), SEEK_SET ) != INT64_C( 4294967325 ) ||
         syscall( SYS_lseek, fd, -INT64_C( 4294967325 ), SEEK_CUR ) != 0 )
        show_error( "lseek lost a signed 64-bit offset" );
#endif
    if ( lseek( fd, 0, SEEK_SET ) != 0 ) show_error( "rewind before writev" );

    // Include an empty vector in the middle and verify the total and byte order.
    struct part { const char * data; size_t length; };
    const part parts[] = { { "abc", 3 }, { 0, 0 }, { "DE", 2 }, { "fg", 2 } };
    if ( syscall( SYS_writev, fd, 0, 0 ) != 0 ) show_error( "empty writev" );
    if ( syscall( SYS_writev, fd, parts, 1025 ) != -1 || errno != EINVAL )
        show_error( "writev accepted too many vectors" );
    if ( syscall( SYS_writev, fd, parts, 4 ) != 7 ) show_error( "writev byte count" );
    char bytes[ 7 ];
    if ( lseek( fd, 0, SEEK_SET ) != 0 || read( fd, bytes, sizeof( bytes ) ) != 7 ||
         memcmp( bytes, "abcDEfg", 7 ) || lseek( fd, 0, SEEK_SET ) != 0 )
        show_error( "writev contents" );
#if defined( SYS_statx ) && !defined( __mc68000__ )
    // Linux statx uses the same 256-byte layout on both word sizes. Read the
    // published offsets independently of any host or emulator struct.
    uint64_t data[33];
    memset( data, 0xa5, sizeof( data ) );
    if ( syscall( SYS_statx, -100, "trw.dat", 0, 0x200 /* STATX_SIZE */, data ) != 0 )
        show_error( "statx size request" );
    uint32_t mask;
    memcpy( &mask, data, sizeof( mask ) );
    if ( !( mask & 0x200 ) || data[5] != 7 || data[31] || data[32] != UINT64_C( 0xa5a5a5a5a5a5a5a5 ) )
        show_error( "statx layout or size" );
    if ( syscall( SYS_statx, fd, "", 0x1000 /* AT_EMPTY_PATH */, 0x7ff, data ) || data[5] != 7 )
        show_error( "statx by descriptor" );
    if ( syscall( SYS_statx, fd, "", 0, 0x7ff, data ) != -1 || errno != ENOENT || data[5] != 7 )
        show_error( "failed statx changed the output" );
#endif
}
#endif

#define BUF_ELEMENTS 32
static short buf[ BUF_ELEMENTS ];
#define BUF_SIZE ( sizeof( buf ) )

int main()
{
    int i, j, result;
    long int seek_offset, file_offset;

#if 1
    printf( "O_CREATE %x\n", O_CREAT );
    printf( "O_RDWR %x\n", O_RDWR );
    printf( "O_TRUNC %x\n", O_TRUNC );
    //printf( "S_IRWXU %x\n", S_IRWXU );
    //printf( "S_IRWXG %x\n", S_IRWXU );
    //printf( "S_IRWXO %x\n", S_IRWXO );
#ifndef WATCOM
    fflush( stdout );
#endif
#endif

    int fd = open( "trw.dat", O_CREAT | O_RDWR | O_TRUNC, 0x1ff );
    if ( -1 == fd )
        show_error( "unable to create data file" );

#if ( defined( __linux__ ) || defined( __mc68000__ ) ) && !defined( WATCOM ) && !defined( CPM68K )
    check_file_syscalls( fd );
#endif
    int buf_bytes = sizeof( buf );

    for ( i = 0; i < 4096; i++ )
    {
        for ( j = 0; j < BUF_ELEMENTS; j++ )
            buf[ j ] = i;

        result = write( fd, (char *) buf, buf_bytes );
        if ( buf_bytes != result )
            show_error( "unable to write to file" );
    }

#ifndef WATCOM
    fdatasync( fd );
#endif
    fsync( fd );
    close( fd );

    fd = open( "trw.dat", O_RDONLY );
    if ( -1 == fd )
        show_error( "unable to open data file read only" );

    for ( i = 0; i < 4096; i++ )
    {
        memset( buf, 0x69, buf_bytes );
        result = read( fd, (char *) buf, buf_bytes );
        if ( buf_bytes != result )
        {
            printf( "result: %d, i %d\n", result, i );
            show_error( "unable to read from file at point A" );
        }

        for ( j = 0; j < BUF_ELEMENTS; j++ )
        {
            if ( buf[ j ] != i )
            {
                printf( "i %x, j %x, buf[j] %04x\n", i, j, buf[j] );
                show_error( "data read from file isn't what was expected (should be i) at point A" );
            }
        }
    }

    close( fd );

    fd = open( "trw.dat", O_RDWR );
    if ( -1 == fd )
        show_error( "unable to open data file read/write" );

    for ( i = 0; i < 4096; i++ )
    {
        if ( 0 == ( i % 8 ) )
        {
            seek_offset = (long int) i * BUF_SIZE;
            file_offset = lseek( fd, seek_offset, 0 );
            if ( file_offset != seek_offset )
            {
                printf( "file_offset %ld, seek_offset %ld\n", file_offset, seek_offset );
                show_error( "lseek location not as expected" );
            }

            for ( j = 0; j < BUF_ELEMENTS; j++ )
                buf[ j ] = i + 0x4000;

            result = write( fd, (char *) buf, buf_bytes );
            if ( buf_bytes != result )
                show_error( "unable to write to file after lseek" );
        }
    }

    close( fd );

    fd = open( "trw.dat", O_RDONLY );
    if ( -1 == fd )
        show_error( "unable to open data file read only" );

    for ( i = 4095; i >= 0; i-- )
    {
        seek_offset = (long int) i * BUF_SIZE;
        file_offset = lseek( fd, seek_offset, 0 );
        if ( file_offset != seek_offset )
        {
            printf( "file_offset %ld, seek_offset %ld\n", file_offset, seek_offset );
            show_error( "lseek location not as expected" );
        }

        result = read( fd, (char *) buf, buf_bytes );
        if ( buf_bytes != result )
            show_error( "unable to read from file after lseek" );

        for ( j = 0; j < BUF_ELEMENTS; j++ )
        {
            if ( 0 == ( i % 8 ) )
            {
                if ( buf[ j ] != i + 0x4000 )
                    show_error( "data read from file isn't what was expected at point B" );
            }
            else
            {
                if ( buf[ j ] != i )
                    show_error( "data read from file isn't what was expected at point C" );
            }
        }
    }

    close( fd );

#if 0
    result = remove( "trw.dat" );
    if ( 0 != result )
        show_error( "can't unlink test file" );
#endif

    printf( "trw completed with great success\n" );
    return 0;
}

