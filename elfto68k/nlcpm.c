/*
    This file provides the BSP layer newlib calls to do OS-specific work.
    It is very much tuned to CP/M 68K running on a 32-bit 68000.
*/

#include <unistd.h>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/times.h>
#include <stdnoreturn.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#include <dirent.h>

#define _countof( X ) ( sizeof( X ) / sizeof( X[0] ) )

template <class T> inline T get_min( T a, T b )
{
    if ( a < b )
        return a;
    return b;
} //get_min

#pragma pack( push, 1 )

struct FCBCPM68K // file control block for cp/m
{
    uint8_t dr;         // drive
    char n[ 8 ];        // filename
    char t[ 3 ];        // file type
    uint8_t ex;         // current extent number. normally set to 0 by user but is in range 0-31
    uint8_t s1;
    uint8_t s2;         // reserved for system use. set to 0 for open/make/search
    uint8_t rc;         // record count, reserved for system use
    uint8_t d[ 16 ];
    uint8_t cr;         // current reacord to be read or written for sequential read/write operations. apps must set approprately.
    uint8_t r0;         // (optional if app is doing random I/O) random record number. most significant byte in r0 then r1 then r2 as a 24-bit record
    uint8_t r1;         // the byte order is the opposite of CP/M 2.2 for 8080 plus r2 is actually used!
    uint8_t r2;

    void set_filename( const char * p )
    {
        // Only touch the first 16 bytes: rename() packs two of these headers into one 32-byte block.
        // Open/make/delete/rename require the drive (0 == default) and extent fields to be zero.
        dr = 0;
        ex = 0;
        s1 = 0;
        s2 = 0;
        rc = 0;
        memset( n, ' ', 8 );
        memset( t, ' ', 3 );
        char * dot = strchr( p, '.' );
        if ( dot )
        {
            memcpy( n, p, (size_t) ( dot - p ) );
            memcpy( t, dot + 1, strlen( dot + 1 ) );
        }
        else
            memcpy( n, p, strlen( p ) );
    }

    void make_filename( char * p )
    {
        for ( int i = 0; i < 8; i++ )
        {
            if ( ' ' == ( 0x7f & n[ i ] ) )
                break;
            *p++ = ( 0x7f & n[ i ] );
        }
        if ( ' ' != t[ 0 ] )
        {
            *p++ = '.';
            for ( int i = 0; i < 3; i++ )
            {
                if ( ' ' == ( 0x7f & t[ i ] ) )
                    break;
                *p++ = ( 0x7f & t[ i ] );
            }
        }
        *p++ = 0;
    }

    // r0 and r1 are a 16-bit count of 128 byte records in CP/M 2.2. For CP/M 68K, reverse the byte ordering and add r2

    uint32_t GetRandomIOOffset() { return ( (uint32_t) this->r0 << 16 ) | ( (uint32_t) this->r1 << 8 ) | this->r2; }

    void SetRandomIOOffset( uint32_t o )
    {
        this->r2 = ( 0xff & o );
        this->r1 = ( 0xff & ( o >> 8 ) );
        this->r0 = ( 0xff & ( o >> 16 ) );
    } //SetRandomIOOffset

    void UpdateSequentialOffset( uint32_t offset )
    {
        cr = (uint8_t) ( ( offset % ( (uint32_t) 16 * 1024 ) ) / (uint32_t) 128 );
        ex = (uint8_t) ( ( offset % ( (uint32_t) 512 * 1024 ) ) / ( (uint32_t) 16 * 1024 ) );
        s2 = (uint8_t) ( offset / ( (uint32_t) 512 * 1024 ) );
        //printf( "  new offset: %u, s2 %u, ex %u, cr %u\n", offset, s2, ex, cr );
    } //UpdateSequentialOffset

    uint32_t GetSequentialOffset()
    {
        uint32_t curr = (uint32_t) cr * 128;
        curr += ( (uint32_t) ex * ( (uint32_t) 16 * 1024 ) );
        curr += ( (uint32_t) s2 * ( (uint32_t) 512 * 1024 ) );
        return curr;
    } //GetSequentialOffset

    void Trace( bool justArg = false ) // justArg is the first 16 bytes at app startup
    {
        printf( "  FCB\n" );
        printf( "    drive:    %#x == %c\n", dr, ( 0 == dr ) ? 'A' : 'A' + dr - 1 );
        printf( "    filename: '%c%c%c%c%c%c%c%c'\n", 0x7f & n[0], 0x7f & n[1], 0x7f & n[2], 0x7f & n[3],
                                                            0x7f & n[4], 0x7f & n[5], 0x7f & n[6], 0x7f & n[7] );
        printf( "    filetype: '%c%c%c'\n", 0x7f & t[0], 0x7f & t[1], 0x7f & t[2] );
        printf( "    R S A:    %d %d %d\n", 0 != ( 0x80 & t[0] ), 0 != ( 0x80 & t[1] ), 0 != ( 0x80 & t[2] ) );
        printf( "    ex:       %d\n", ex );
        printf( "    s1:       %u\n", s1 );
        printf( "    s2:       %u\n", s2 );
        printf( "    rc:       %u\n", rc );
        if ( !justArg )
        {
            printf( "    cr:       %u\n", cr );
            printf( "    r0:       %u\n", r0 );
            printf( "    r1:       %u\n", r1 );
            printf( "    r2:       %u\n", r2 );
        }
    } //Trace
};

struct BasePageCPM // base page for cp/m -- the first 256 bytes in memory for an app
{
    uint32_t lowest_tpa;                // 0
    uint32_t highest_tpa;               // 4
    uint32_t start_text;                // 8
    uint32_t cb_text;                   // c
    uint32_t start_data;                // 10
    uint32_t cb_data;                   // 14
    uint32_t start_bss;                 // 18
    uint32_t cb_bss;                    // 1c
    uint32_t cb_after_bss;              // 20
    uint8_t drive;                      // 24 where the app was loaded
    uint8_t reserved[ 19 ];             // 25 reserved. used for exit trap when an app returns from _start
    FCBCPM68K secondFCB;                // 38
    FCBCPM68K firstFCB;                 // 5c
    uint8_t cb_command_tail;            // 80 also start of default DMA buffer
    uint8_t command_tail[ 127 ];        // 81

    void Trace()
    {
        printf( "base page:\n" );
        printf( "  lowest tpa:       %lx\n", lowest_tpa );
        printf( "  highest tpa:      %lx\n", highest_tpa );
        printf( "  start_text:       %lx\n", start_text );
        printf( "  cb_text:          %lx\n", cb_text );
        printf( "  start_data:       %lx\n", start_data );
        printf( "  cb_data:          %lx\n", cb_data );
        printf( "  start_bss:        %lx\n", start_bss );
        printf( "  cb_bss:           %lx\n", cb_bss );
        printf( "  cb_after_bss:     %lx\n", cb_after_bss );
        printf( "  cb_command_tail:  %x\n",  cb_command_tail );
    }
};

#pragma pack(pop)

struct BasePageCPM * g_base_page = 0;  // 256 bytes below _start. initialized by _start() in startcpm.s
uint32_t g_eh_data = 0;                // C++ eh frame data for __register_frame. initialized by _start() in startcpm.s
char * g_current_brk = 0;              // brk. initialized by _init_nlcpm() at startup
struct FCBCPM68K g_afcb[ 20 ];         // file descriptors index into this array. initialized by _init_nlcpm() at startup
static uint32_t g_aoffsets[ 20 ];      // current file offset for the g_afcb files
static bool g_aappend[ 20 ];           // true if the file was opened with O_APPEND

extern "C" void __attribute__((noreturn)) exit_cpm( int status );
extern "C" long bdos_cpm( long number, long arg0 );
extern "C" pid_t getpid( void ) { return 0x4955; } // IU is the best
extern "C" void _exit( int code ) { exit_cpm( code ); }
extern "C" void __register_frame( uint32_t eh_data );
extern "C" void __libc_fini_array( void );
extern "C" void __deregister_frame( uint32_t eh_data );
extern "C" void __call_exitprocs( int code, void * d ); // newlib: runs atexit() handlers in reverse order

extern "C" int kill( pid_t pid, int sig )
{
    if ( pid != getpid() )
    {
        errno = ESRCH;
        return -1;
    }

    if ( 0 == sig ) // existence check
        return 0;

    // raise()/abort() land here. Report the failure like a shell would rather than claiming success.
    exit_cpm( 128 + sig );
} //kill

extern "C" void _init_nlcpm() // called by _init()
{
    g_current_brk = (char *) ( g_base_page->start_bss + g_base_page->cb_bss );

    if ( 0 != g_eh_data )
        __register_frame( g_eh_data );

    for ( int i = 0; i < _countof( g_afcb ); i++ )
        g_afcb[ i ].n[ 0 ] = 0; // indicate that it's free
} //_init_nlcpm

extern "C" void _fini_nlcpm() // called by _fini()
{
    if ( 0 != g_eh_data )
        __deregister_frame( g_eh_data );
} //_fini_nlcpm

extern "C" int close( int fd );

extern "C" void exit( int status )
{
    // _start calls exit() with main's return value, so this is the single shutdown path.
    // Guard against exit() being called again from an atexit handler or destructor.
    static bool exiting = false;
    if ( !exiting )
    {
        exiting = true;
        __call_exitprocs( status, 0 ); // atexit() handlers, in reverse registration order
        __libc_fini_array();           // static destructors and _fini
        fflush( 0 );                   // write buffered data for every open FILE

        // CP/M only records a file's final size in the directory when it is closed.
        for ( int fd = 3; fd < _countof( g_afcb ); fd++ )
            if ( 0 != g_afcb[ fd ].n[ 0 ] )
                close( fd );
    }

    exit_cpm( status );
} //exit

extern "C" void * sbrk( intptr_t increment )
{
    char * pbase = (char *) g_base_page;

    if ( ( g_current_brk + increment ) <= (char *) ( g_base_page->start_bss + g_base_page->cb_bss + g_base_page->cb_after_bss ) )
    {
        char * oldbrk = g_current_brk;
        g_current_brk += increment;
        return oldbrk;
    }

    errno = ENOMEM;
    return (void *) -1;
} //sbrk

extern "C" long sysconf( int name )
{
    if ( _SC_CLK_TCK == name )
        return 100;

    return -1;
} //sysconf

bool ValidCPMFilename( const char * pc )
{
    if ( 0 == pc[ 0 ] )
        return false;

    if ( !strcmp( pc, "." ) )
        return false;

    if ( !strcmp( pc, ".." ) )
        return false;

    const char * pcinvalid = "<>,;:=?[]%|()/\\ \t\n\r"; // control characters are valid with exceptions
    size_t len = strlen( pcinvalid );
    for ( size_t i = 0; i < len; i++ )
        if ( strchr( pc, pcinvalid[i] ) )
            return false;

    len = strlen( pc );

    if ( len > 12 )
        return false;

    char * pcdot = strchr( pc, '.' );

    if ( !pcdot && ( len > 8 ) )
        return false;

    if ( pcdot && ( ( pcdot - pc ) > 8 ) )
        return false;

    if ( pcdot )
    {
        if ( strchr( pcdot + 1, '.' ) )
            return false;
        if ( strlen( pcdot + 1 ) > 3 )
            return false;
    }

    return true;
} //ValidCPMFilename

uint32_t file_size( FCBCPM68K & fcb )
{
    uint32_t pos = fcb.GetRandomIOOffset(); // bdos 35 destroys the current offset, so save it
    long result = bdos_cpm( 35, (long) & fcb ); // get file size
    if ( 0 != result )
    {
        errno = EINVAL;
        return -1;
    }

    uint32_t size = fcb.GetRandomIOOffset() * 128; // 128 byte granularity on file size in CP/M
    fcb.SetRandomIOOffset( pos ); // restore the position
    return size;
} //file_size

static bool random_read_past_eof( int result ) { return 1 == result || 4 == result; } // unwritten data / unwritten extent

uint32_t append_offset( FCBCPM68K & fcb )
{
    // CP/M only knows sizes in whole 128-byte records. By convention text ends at the first ^Z
    // in the last record, and write() pads partial records with ^Z, so append from there.

    uint32_t size = file_size( fcb );
    if ( (uint32_t) -1 == size || 0 == size )
        return size;

    fcb.SetRandomIOOffset( size / 128 - 1 );
    if ( 0 != bdos_cpm( 33, (long) & fcb ) ) // random read of the last record
        return size;

    uint8_t * pdma = & g_base_page->cb_command_tail;
    for ( uint32_t i = 0; i < 128; i++ )
        if ( 0x1a == pdma[ i ] )
            return size - 128 + i;

    return size;
} //append_offset

extern "C" int open( const char * pathname, int flags, ... )
{
    if ( !ValidCPMFilename( pathname ) )
    {
        errno = EINVAL;
        return -1;
    }

    int fd;
    for ( fd = 3; fd < _countof( g_afcb ); fd++ )
        if ( 0 == g_afcb[ fd ].n[ 0 ] )
            break;

    if ( fd >= _countof( g_afcb ) )
    {
        errno = EMFILE;
        return -1;
    }

    // CP/M has no permissions, so the O_CREAT mode argument is ignored.

    FCBCPM68K & fcb = g_afcb[ fd ];
    memset( & fcb, 0, sizeof( fcb ) );
    fcb.set_filename( pathname );

    // Make never checks for an existing file: on real CP/M it adds a duplicate directory entry.
    // So always try to open first, and delete before making when truncating.

    bool exists = ( 0xff != ( 0xff & bdos_cpm( 15, (long) & fcb ) ) ); // open
    bool make = false;

    if ( exists )
    {
        if ( ( flags & O_CREAT ) && ( flags & O_EXCL ) )
        {
            bdos_cpm( 16, (long) & fcb ); // close
            fcb.n[ 0 ] = 0; // mark this fd as free
            errno = EEXIST;
            return -1;
        }

        if ( flags & O_TRUNC )
        {
            bdos_cpm( 16, (long) & fcb ); // close
            FCBCPM68K del;
            memset( & del, 0, sizeof( del ) );
            del.set_filename( pathname );
            bdos_cpm( 19, (long) & del ); // delete
            make = true;
        }
    }
    else if ( flags & O_CREAT )
        make = true;
    else
    {
        fcb.n[ 0 ] = 0; // mark this fd as free
        errno = ENOENT;
        return -1;
    }

    if ( make )
    {
        memset( & fcb, 0, sizeof( fcb ) );
        fcb.set_filename( pathname );
        if ( 0xff == ( 0xff & bdos_cpm( 22, (long) & fcb ) ) ) // make
        {
            fcb.n[ 0 ] = 0; // mark this fd as free
            errno = ENOSPC;
            return -1;
        }
    }

    g_aoffsets[ fd ] = 0;
    g_aappend[ fd ] = ( 0 != ( flags & O_APPEND ) );
    return fd;
} //open

extern "C" int openat( int dirfd, const char * pathname, int flags, ... )
{
    int mode = 0;

    if ( 0 != ( flags & O_CREAT ) )
    {
        va_list ap;
        va_start( ap, flags );
        mode = va_arg( ap, int );
        va_end( ap );
    }

    return open( pathname, flags, mode ); // no folders so ignore dirfd
} //openat

extern "C" int close( int fd )
{
    if ( fd < 3 || fd >= _countof( g_afcb ) )
    {
        errno = EINVAL;
        return -1;
    }
    if ( 0 == g_afcb[ fd ].n[ 0 ] )
    {
        errno = EINVAL;
        return -1;
    }

    FCBCPM68K & fcb = g_afcb[ fd ];
    int result = bdos_cpm( 16, (long) &fcb );
    if ( 255 == result )
    {
        errno = EINVAL;
        return -1;
    }

    fcb.n[ 0 ] = 0;
    return 0;
} //close

extern "C" off_t lseek( int fd, off_t offset, int whence )
{
    if ( fd < 3 || fd >= _countof( g_afcb ) )
    {
        errno = EINVAL;
        return -1;
    }
    if ( 0 == g_afcb[ fd ].n[ 0 ] )
    {
        errno = EINVAL;
        return -1;
    }

    FCBCPM68K & fcb = g_afcb[ fd ];

    if ( SEEK_SET == whence )
        g_aoffsets[ fd ] = offset;
    else if ( SEEK_CUR == whence )
        g_aoffsets[ fd ] += offset;
    else if ( SEEK_END == whence )
    {
        long result = bdos_cpm( 35, (long) & fcb );
        if ( 0 != result )
        {
            errno = EINVAL;
            return -1;
        }

        uint32_t file_len = fcb.GetRandomIOOffset() * 128;
        g_aoffsets[ fd ] = file_len + offset;
    }
    else
    {
        errno = EINVAL;
        return -1;
    }

    return g_aoffsets[ fd ];
} //lseek

extern "C" _READ_WRITE_RETURN_TYPE write( int fd, const void * buffer, size_t count )
{
    if ( 0 == count )
        return 0;

    if ( 1 == fd || 2 == fd ) // stdout and stderr both go to the console
    {
        for ( size_t i = 0; i < count; i++ )
            bdos_cpm( 2, (uint32_t) ( (char *) buffer )[ i ] );
    }
    else
    {
        if ( fd < 3 ) // only stdin remains; tests expect EACCES
        {
            errno = EACCES;
            return -1;
        }
        if ( fd >= _countof( g_afcb ) )
        {
            errno = EINVAL;
            return -1;
        }
        if ( 0 == g_afcb[ fd ].n[ 0 ] )
        {
            errno = EINVAL;
            return -1;
        }

        FCBCPM68K & fcb = g_afcb[ fd ];
        uint8_t * pdma = & g_base_page->cb_command_tail;
        uint8_t * buf = (uint8_t *) buffer;

        // cp/m can only read and write a single 128-byte record-aligned record at a time.
        // in some cases existing data will need to be read and merged with the write.

        uint32_t remaining = count;

        if ( g_aappend[ fd ] ) // O_APPEND: every write goes to the current end of file
        {
            uint32_t end = append_offset( fcb );
            if ( (uint32_t) -1 == end )
                return -1;
            g_aoffsets[ fd ] = end;
        }

        while ( 0 != remaining )
        {
            uint32_t record = g_aoffsets[ fd ] / 128;
            fcb.SetRandomIOOffset( record );
            uint32_t remainder = g_aoffsets[ fd ] % 128;

            if ( ( 0 != remainder ) || ( remaining < 128 ) ) // read, update, then write a 128 byte record
            {
                int result = bdos_cpm( 33, (long) & fcb ); // random read of record to be updated
                if ( random_read_past_eof( result ) )
                    memset( pdma, 0x1a, 128 ); // new record: pad with ^Z rather than whatever was in the DMA buffer
                else if ( 0 != result )
                {
                    errno = EIO;
                    return -1;
                }

                uint32_t to_copy = 0;
                if ( 0 != remainder )
                {
                    to_copy = get_min( 128 - remainder, remaining );
                    memcpy( pdma + remainder, buf, to_copy );
                    buf += to_copy;
                    remaining -= to_copy;
                }
                else
                {
                    to_copy = remaining;
                    memcpy( pdma, buf, to_copy );
                    buf += to_copy;
                    remaining = 0;
                }

                result = bdos_cpm( 34, (long) & fcb ); // random write
                if ( 0 != result )
                {
                    errno = EINVAL;
                    return -1;
                }

                g_aoffsets[ fd ] += to_copy;
            }
            else // write a 128 byte record
            {
                memcpy( pdma, buf, 128 );
                buf += 128;
                int result = bdos_cpm( 34, (long) & fcb ); // random write
                if ( 0 != result )
                {
                    errno = EINVAL;
                    return -1;
                }
                g_aoffsets[ fd ] += 128;
                remaining -= 128;
            }
        }
    }

    return count;
} //write

extern "C" _READ_WRITE_RETURN_TYPE read( int fd, void * buffer, size_t count )
{
    uint32_t remaining = 0;

    if ( 0 == count )
        return 0;

    if ( 0 == fd )
    {
        // todo: translate simple cp/m characters into linux-style escape sequences for keys like arrow up
        ( (char *) buffer )[ 0 ] = (char) bdos_cpm( 6, 0xff ); // direct consoe i/o. 0xff means block until a character is ready
        return 1;
    }
    else
    {
        if ( fd < 3 || fd >= _countof( g_afcb ) )
        {
            errno = EINVAL;
            return -1;
        }
        if ( 0 == g_afcb[ fd ].n[ 0 ] )
        {
            errno = EINVAL;
            return -1;
        }

        FCBCPM68K & fcb = g_afcb[ fd ];
        uint32_t size = file_size( fcb );
        if ( (uint32_t) -1 == size )
            return -1;
        uint8_t * pdma = & g_base_page->cb_command_tail;
        uint8_t * buf = (uint8_t *) buffer;
        remaining = count;

        while ( 0 != remaining )
        {
            if ( g_aoffsets[ fd ] >= size ) // at or past the end, including after an lseek beyond it
                break;

            uint32_t record = g_aoffsets[ fd ] / 128;
            fcb.SetRandomIOOffset( record );

            uint32_t remainder = g_aoffsets[ fd ] % 128;

            if ( ( 0 != remainder ) || ( remaining < 128 ) )
            {
                int result = bdos_cpm( 33, (long) & fcb ); // random read of record
                if ( random_read_past_eof( result ) )
                    break;
                if ( 0 != result )
                {
                    errno = EIO;
                    return -1;
                }

                uint32_t to_copy = 0;
                if ( 0 != remainder )
                {
                    to_copy = get_min( 128 - remainder, remaining );
                    memcpy( buf, pdma + remainder, to_copy );
                    buf += to_copy;
                    remaining -= to_copy;
                }
                else
                {
                    to_copy = remaining;
                    memcpy( buf, pdma, to_copy );
                    buf += to_copy;
                    remaining = 0;
                }

                g_aoffsets[ fd ] += to_copy;
            }
            else // read a 128 byte record
            {
                int result = bdos_cpm( 33, (long) & fcb ); // random read
                if ( random_read_past_eof( result ) ) // no data in this record; don't return the DMA buffer's contents
                    break;
                if ( 0 != result )
                {
                    errno = EIO;
                    return -1;
                }
                memcpy( buf, pdma, 128 );
                buf += 128;
                g_aoffsets[ fd ] += 128;
                remaining -= 128;
            }
        }
    }

    return count - remaining;
} //read

extern "C" int unlink( const char * pathname )
{
    if ( !ValidCPMFilename( pathname ) )
    {
        errno = EINVAL;
        return -1;
    }

    FCBCPM68K fcb;
    memset( & fcb, 0, sizeof( fcb ) );
    fcb.set_filename( pathname );
    int result = bdos_cpm( 19, (long) & fcb ); // delete file
    if ( 0xff == ( result & 0xff ) )
    {
        errno = EINVAL;
        return -1;
    }

    return 0;
} //unlink

extern "C" ssize_t readlinkat( int dirfd, const char * pathname, char * buf, size_t bufsiz )
{
    ssize_t len = strlen( pathname );
    if ( len < bufsiz )
    {
        strcpy( buf, pathname );
        return len;
    }

    errno = EINVAL;
    return -1;
} //readlinkat

extern "C" int unlinkat( int dirfd, const char * path, int flags )
{
    return unlink( path ); // no folders, so just unlink the file
} //unlinkat

extern "C" int fsync( int fd )
{
    bdos_cpm( 48, 0 ); // flush buffers
    return 0;
} //fsync

extern "C" int fdatasync( int fd )
{
    bdos_cpm( 48, 0 ); // flush buffers
    return 0;
} //fdatasync

extern "C" int stat( const char * pathname, struct stat * statbuf );

extern "C" int fstatat( int fd, const char * path, struct stat * statbuf, int flag )
{
    return stat( path, statbuf ); // no folders or links, so ignore fd and flag like openat/unlinkat
} //fstatat

extern "C" int fstat( int fd, struct stat * statbuf )
{
    if ( fd < 3 || fd >= _countof( g_afcb ) )
    {
        errno = EINVAL;
        return -1;
    }
    if ( 0 == g_afcb[ fd ].n[ 0 ] )
    {
        errno = EINVAL;
        return -1;
    }

    FCBCPM68K & fcb = g_afcb[ fd ];
    memset( statbuf, 0, sizeof( struct stat ) );

    uint32_t pos = fcb.GetRandomIOOffset(); // save the current position because computing file size overwrites it
    long result = bdos_cpm( 35, (long) & fcb ); // compute file size
    if ( 0 != result )
    {
        errno = EINVAL;
        return -1;
    }

    statbuf->st_size = fcb.GetRandomIOOffset() * 128; // only 128-byte granularity
    statbuf->st_mode = S_IFREG | 0x1ff; // regular file. full permissions
    statbuf->st_blksize = 128;

    fcb.SetRandomIOOffset( pos ); // restore the original position
    return 0;
} //fstat

extern "C" int stat( const char * pathname, struct stat * statbuf )
{
    if ( '.' == pathname[ 0 ] && '/' == pathname[ 1 ] )
        pathname += 2;
    else if ( '/' == pathname[ 0 ] )
        pathname++;

    int fd = open( pathname, 0 );
    if ( -1 == fd )
        return -1;

    int result = fstat( fd, statbuf );
    close( fd );
    return result;
} //stat

extern "C" int lstat( const char * path, struct stat * statbuf )
{
    return stat( path, statbuf ); // no links on cp/m
} //lstat

const int fdEnumeration = 100;
static bool g_EnumerationActive = false;
static FCBCPM68K g_fcbEnumeration;

DIR * fdopendir( int fd )
{
    DIR * pd = (DIR *) malloc( sizeof( DIR ) );
    pd->dd_fd = fd; // ownership transfer
    pd->dd_loc = 0;
    pd->dd_seek = 0;
    pd->dd_len = 13;
    pd->dd_buf = (char *) malloc( pd->dd_len );
    pd->dd_size = 0;

    return pd;
} //fdopendir

DIR * opendir( const char * name )
{
    if ( strcmp( name, "." ) && strcmp( name, "/" ) ) // cp/m doesn't have folders. only support the current directory
    {
        errno = EINVAL;
        return 0;
    }

    return fdopendir( fdEnumeration );
} //opendir

struct dirent * readdir( DIR * dir )
{
    if ( 0 == dir )
        return 0;

    uint8_t * pdma = & g_base_page->cb_command_tail;
    static struct dirent de = { 0 };
    de.d_ino = 0x67; // g I miss you
    de.d_off = 0x69646c65; // mirror allergy
    de.d_reclen = sizeof( de );
    de.d_type = 8; // DT_REG regular file

    if ( !g_EnumerationActive ) // find the first file in the numeration
    {
        g_fcbEnumeration.set_filename( "????????.???" );
        int result = bdos_cpm( 17, (long) & g_fcbEnumeration ); // find first
        if ( result >= 0 && result <= 3 )
        {
            FCBCPM68K * pfcb = (FCBCPM68K *) ( pdma + result * 32 );
            pfcb->make_filename( de.d_name );
            g_EnumerationActive = true;
        }
        else
            return 0;
    }
    else // find next
    {
        int result = bdos_cpm( 18, (long) & g_fcbEnumeration ); // find next
        if ( result >= 0 && result <= 3 )
        {
            FCBCPM68K * pfcb = (FCBCPM68K *) ( pdma + result * 32 );
            pfcb->make_filename( de.d_name );
        }
        else
            return 0;
    }

    return &de;
} //readdir

int closedir( DIR * dir )
{
    if ( 0 == dir )
        return -1;

    if ( fdEnumeration != dir->dd_fd )
    {
        errno = EINVAL;
        return -1;
    }

    g_EnumerationActive = false;
    free( dir->dd_buf );
    free( dir );
    return 0;
} //closedir

extern "C" int select( int nfds, fd_set * readfds, fd_set * writefds, fd_set * exceptfds, struct timeval * timeout )
{
    // just a tiny subset of select() is implemented

    if ( 1 == nfds && 0 != readfds )
    {
        // return 1 if a keystroke is available and 0 otherwise

        return bdos_cpm( 6, 0xfe ); // direct console i/o
    }

    return 0; // lie and say no I/O is ready
} //select

extern "C" int rename( const char * oldpath, const char * newpath )
{
    if ( !ValidCPMFilename( oldpath ) || !ValidCPMFilename( newpath ) )
    {
        errno = EINVAL;
        return -1;
    }

    // two 16-byte FCB starting fields

    uint8_t buf[ 32 ];
    memset( buf, 0, sizeof( buf ) );
    FCBCPM68K * pold = (FCBCPM68K *) & buf;
    pold->set_filename( oldpath );

    FCBCPM68K * pnew = (FCBCPM68K *) & buf[ 16 ];
    pnew->set_filename( newpath );

    int result = bdos_cpm( 23, (long) & buf ); // rename file

    if ( 0 != result )
    {
        errno = EINVAL;
        return -1;
    }

    return 0;
} //rename

// stubs for calls where CP/M 68K has no equivalent.
// bdos extensions could be written for cp/m 68k emulators, but why? just use linux instead.

extern "C" int usleep( useconds_t usec ) { return 0; }
extern "C" int nanosleep( const struct timespec * duration, struct timespec * rem ) { return 0; }
extern "C" int isatty( int fd )
{
    if ( fd >= 0 && fd <= 2 ) // stdin, stdout, and stderr are the console
        return 1;
    errno = ENOTTY;
    return 0;
} //isatty
extern "C" char * getcwd( char * buf, size_t size ) { strcpy( buf, "." ); return buf; }
extern "C" int chdir( const char * path ) { return 0; }
extern "C" int mkdirat( int dirfd, const char * path, mode_t mode ) { return 0; }
int getrusage( int who, struct rusage *usage ) { return 0; }
extern "C" long syscall( long number, ... ) { return 0; } // no calling into Linux syscalls here
extern "C" int pipe2( int pipefd[2], int flags ) { return -1; }
extern "C" int wait4( pid_t pid, int * wstatus, int options, struct rusage * ru ) { return -1; }
extern "C" pid_t fork() { return -1; }
extern "C" int waitpid( int pid, int * wstatus, int options ) { return -1; }
extern "C" int execve( const char * path, char * const argv[], char * const envp[] ) { return -1; }
extern "C" clock_t times( struct tms * buf ) { memset( buf, 0, sizeof( *buf ) ); return 0; }

#pragma pack( push, 1 )
struct CPM3DateTime
{
    uint16_t day; // day 1 is 1 January 1978
    uint8_t hour; // packed bcd (nibbles for each digit)
    uint8_t minute; // packed bcd
    uint8_t second; // packed bcd. for BDOS 155, not BDOS 105
};
#pragma pack(pop)

uint8_t bcd_to_uint8_t( uint8_t bcd ) { return ( ( bcd >> 4 ) * 10 ) + ( bcd & 0xf ); };

extern "C" int gettimeofday( struct timeval *tv, void *tz )
{
    // if running on CP/M 3.0 or later variants, bdos 105 works.
    // don't check the cp/m version because some emulators claim 2.2 yet implement bdos 105.

    CPM3DateTime dt;
    dt.day = 2; // if bdos 105 isn't supported, this value won't change.
    int result = bdos_cpm( 105, (long) & dt );
    if ( 2 == dt.day ) // Is it January 2, 1978? Probably not.
    {
        memset( tv, 0, sizeof( *tv ) );
        return -1;
    }

    // CP/M day 1 is 1 January 1978, which is day 2922 since the Unix epoch (8 years, 2 of them leap years).
    const uint32_t cpm_day1_unix_days = 2922;
    tv->tv_sec = ( (uint32_t) dt.day - 1 + cpm_day1_unix_days ) * 24ul * 60ul * 60ul;
    tv->tv_sec += (uint32_t) bcd_to_uint8_t( dt.hour ) * 60ul * 60ul;
    tv->tv_sec += (uint32_t) bcd_to_uint8_t( dt.minute ) * 60ul;
    tv->tv_sec += (uint32_t) bcd_to_uint8_t( result );
    tv->tv_usec = 0; // only have second-granularity
    return 0;
} //gettimeofday

extern "C" char * realpath( const char * __restrict path, char * __restrict resolved_path )
{
    if ( 0 != resolved_path )
    {
        strcpy( resolved_path, path );
        return resolved_path;
    }

    char * result = (char *) malloc( 1 + strlen( path ) );
    strcpy( result, path );
    return result;
} //realpath

extern "C" int clock_gettime( clockid_t id, struct timespec * res )
{
    res->tv_sec = 0;
    res->tv_nsec = 0;

    return 0;
} //clock_gettime

int getentropy( void *buffer, size_t length )
{
    uint8_t * p = (uint8_t *) buffer;
    // CP/M has no entropy source. Fill every byte deterministically (this is not random).
    for ( size_t i = 0; i < length; i++ )
        p[ i ] = (uint8_t) i;
    return 0;
} //getentropy

extern "C" int ioctl( int fd, unsigned long op, ... )
{
    return -1;
} //ioctl

extern "C" int tcgetattr( int fd, struct termios * termios_p )
{
    return 0; // simply pretend it worked so apps don't fail
} //tcgetattr

extern "C" int tcsetattr( int fd, int optional_actions, struct termios * termios_p )
{
    return 0; // simply pretend it worked so apps don't fail
} //tcsetattr

/***********************************************************************************/
/* the newlib with this compiler doesn't support printing floating point numbers,  */
/* 64-bit integers, or size_t %zd.                                                 */
/* So this ancient code from Apple is used instead with minor revisions.           */
/* Newlib can be built to include floating point support, but apparently not       */
/* 64-bit integers. e and a format specifiers aren't implemented.                  */
/* There is no buffering, so performance is pretty terrible                        */

static FILE * g_fprintf_FILE = 0;
static int printf_full_len = 0;
static int fprintf_full_len = 0;
static bool lf_to_crlf = true; // CP/M expects this behavior by apps, often handled by the C runtime

static void printf_putc( char c )
{
    if ( lf_to_crlf && 10 == c ) // this is CP/M 68k, whose C runtime converts 10 to 13 + 10
    {
        printf_full_len++;
        char cr = 13;
        write( 1, &cr, 1 );
    }

    printf_full_len++;
    write( 1, &c, 1 );
} //printf_putc

static void fprintf_putc( char c )
{
    if ( lf_to_crlf && 10 == c ) // this is CP/M 68k, whose C runtime converts 10 to 13 + 10
    {
        fprintf_full_len++;
        char cr = 13;
        fwrite( &cr, 1, 1, g_fprintf_FILE );
    }

    fprintf_full_len++;
    fwrite( &c, 1, 1, g_fprintf_FILE );
} //fprintf_putc

#define isdigit(d) ( (d) >= '0' && (d) <= '9' )
#define Ctod(c) ( (c) - '0' )

#define MAXBUF ( sizeof( uint64_t ) * 8 )  // enough for binary

static void print_ui64( uint64_t u, int base, void (*putc)(char) )
{
    char buf[ MAXBUF ];
    char * p = & buf[ MAXBUF - 1 ];
    static char digs[] = "0123456789abcdef";

    do
    {
        *p-- = digs[ u % base ];
        u /= base;
    } while ( 0 != u );

    while ( ++p != & buf[ MAXBUF ] )
        (*putc)( *p );
} //print_ui64

static double set_d_sign( double d, bool sign )
{
    uint64_t val = sign ? ( ( * (uint64_t *) &d ) | 0x8000000000000000 ) : ( ( * (uint64_t *) &d ) & 0x7fffffffffffffff );
    return * (double *) &val;
} //set_d_sign

static bool get_d_sign( double d )
{
    return ( 0ull != ( ( * (uint64_t *) &d ) & 0x8000000000000000 ) );
} //get_d_sign

// Floating point formatting for %f %F %e %E %g %G %a %A. Conversions are exact: a double's
// binary value (mantissa * 2^exponent) is expanded into all of its decimal digits with a
// small bignum, then rounded at the requested precision with round-half-to-even, which is
// what glibc does in the default rounding mode. 16-bit limbs keep the multiplies within the
// 68000's native 16x16->32 MULU. Precision is limited to FMT_MAX_PREC digits.

#define FMT_MAX_PREC 600
#define FMT_BIG_LIMBS 176         // 2816 bits >= 53-bit mantissa * 5^1074 (2494 bits)
#define FMT_DIGITS ( 848 + FMT_MAX_PREC + 8 ) // exact digits (<= 848) + leading zeros for %f

static uint16_t g_fmt_big[ FMT_BIG_LIMBS ]; // little-endian limbs
static int g_fmt_big_len = 0;
static char g_fmt_digits[ FMT_DIGITS ];
static char g_fmt_body[ 320 + FMT_MAX_PREC + 16 ]; // 309 integer digits, '.', fraction, exponent

static void fmt_big_mul( uint32_t m ) // m <= 65535
{
    uint32_t carry = 0;
    for ( int i = 0; i < g_fmt_big_len; i++ )
    {
        uint32_t t = (uint32_t) g_fmt_big[ i ] * m + carry;
        g_fmt_big[ i ] = (uint16_t) t;
        carry = t >> 16;
    }

    if ( 0 != carry )
        g_fmt_big[ g_fmt_big_len++ ] = (uint16_t) carry;
} //fmt_big_mul

static int fmt_big_to_digits( char * out ) // consumes the bignum. most significant digit first
{
    static char reversed[ FMT_BIG_LIMBS * 5 + 4 ];
    int n = 0;

    while ( g_fmt_big_len > 0 )
    {
        uint32_t rem = 0;
        for ( int i = g_fmt_big_len - 1; i >= 0; i-- )
        {
            uint32_t cur = ( rem << 16 ) | g_fmt_big[ i ];
            g_fmt_big[ i ] = (uint16_t) ( cur / 10000 );
            rem = cur % 10000;
        }

        while ( g_fmt_big_len > 0 && 0 == g_fmt_big[ g_fmt_big_len - 1 ] )
            g_fmt_big_len--;

        for ( int j = 0; j < 4; j++ )
        {
            reversed[ n++ ] = (char) ( '0' + ( rem % 10 ) );
            rem /= 10;
        }
    }

    while ( n > 1 && '0' == reversed[ n - 1 ] )
        n--;

    for ( int i = 0; i < n; i++ )
        out[ i ] = reversed[ n - 1 - i ];
    return n;
} //fmt_big_to_digits

// Writes every decimal digit of finite d > 0 to out and returns the count.
// The value is 0.DIGITS * 10^(*dp).

static int fmt_exact_digits( double d, char * out, int * dp )
{
    uint64_t bits;
    memcpy( &bits, &d, sizeof( bits ) );
    int biased = (int) ( ( bits >> 52 ) & 0x7ff );
    uint64_t mantissa = bits & 0xfffffffffffffull;
    int exponent;

    if ( 0 != biased )
    {
        mantissa |= 0x10000000000000ull;
        exponent = biased - 1075;
    }
    else
        exponent = -1074; // subnormal

    while ( 0 == ( mantissa & 1 ) )
    {
        mantissa >>= 1;
        exponent++;
    }

    g_fmt_big_len = 0;
    while ( 0 != mantissa )
    {
        g_fmt_big[ g_fmt_big_len++ ] = (uint16_t) mantissa;
        mantissa >>= 16;
    }

    int fraction_digits = 0;
    if ( exponent > 0 ) // an integer: mantissa * 2^exponent
    {
        for ( ; exponent >= 15; exponent -= 15 )
            fmt_big_mul( 1u << 15 );
        if ( exponent > 0 )
            fmt_big_mul( 1u << exponent );
    }
    else if ( exponent < 0 ) // mantissa / 2^k == mantissa * 5^k / 10^k
    {
        static const uint16_t powers_of_5[] = { 1, 5, 25, 125, 625, 3125 };
        fraction_digits = -exponent;
        int k = fraction_digits;
        for ( ; k >= 6; k -= 6 )
            fmt_big_mul( 15625 );
        if ( k > 0 )
            fmt_big_mul( powers_of_5[ k ] );
    }

    int len = fmt_big_to_digits( out );
    *dp = len - fraction_digits;
    return len;
} //fmt_exact_digits

// Keeps the first n (>= 1) of len digits, rounding half to even, and pads with zeros when
// n > len. Returns the new length. A carry out of the first digit (999 -> 1000) adds a digit
// and increments *dp.

static int fmt_round( char * s, int len, int n, int * dp )
{
    if ( n >= len )
    {
        for ( int i = len; i < n; i++ )
            s[ i ] = '0';
        return n;
    }

    bool up = ( s[ n ] > '5' );
    if ( '5' == s[ n ] )
    {
        for ( int i = n + 1; !up && i < len; i++ )
            up = ( '0' != s[ i ] );
        if ( !up ) // exactly halfway
            up = ( 0 != ( ( s[ n - 1 ] - '0' ) & 1 ) );
    }

    if ( up )
    {
        int i = n - 1;
        while ( i >= 0 && '9' == s[ i ] )
            s[ i-- ] = '0';

        if ( i >= 0 )
            s[ i ]++;
        else
        {
            memmove( s + 1, s, n );
            s[ 0 ] = '1';
            n++;
            (*dp)++;
        }
    }

    return n;
} //fmt_round

static char fmt_digit( const char * s, int len, int i )
{
    return ( i >= 0 && i < len ) ? s[ i ] : '0';
} //fmt_digit

// %a and %A like glibc: 0x1.<hex>p<exponent> for normal numbers, 0x0.<hex>p-1022 for
// subnormals. Without a precision, trailing zero hex digits are removed. With one, the
// mantissa is rounded half to even, which can carry into the leading digit (0x2p+0).

static int fmt_hex_double( uint64_t bits, bool upper, int prec, bool altfmt, char * body )
{
    const char * hex = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int biased = (int) ( ( bits >> 52 ) & 0x7ff );
    uint64_t fraction = bits & 0xfffffffffffffull; // 13 hex digits
    int lead = ( 0 != biased ) ? 1 : 0;
    int exponent = ( 0 != biased ) ? biased - 1023 : ( ( 0 == fraction ) ? 0 : -1022 );
    int digits = 13;

    if ( prec < 0 )
    {
        while ( digits > 0 && 0 == ( ( fraction >> ( 4 * ( 13 - digits ) ) ) & 0xf ) )
            digits--;
    }
    else if ( prec < 13 )
    {
        int drop = 4 * ( 13 - prec );
        uint64_t kept = fraction >> drop;
        uint64_t rest = fraction & ( ( 1ull << drop ) - 1 );
        uint64_t half = 1ull << ( drop - 1 );
        uint64_t last = ( prec > 0 ) ? kept : (uint64_t) lead; // the last digit kept decides ties
        if ( rest > half || ( rest == half && ( last & 1 ) ) )
        {
            kept++;
            if ( kept >> ( 4 * prec ) ) // carry into the leading digit
            {
                kept &= ( 1ull << ( 4 * prec ) ) - 1;
                lead++;
            }
        }
        fraction = kept << drop;
        digits = prec;
    }
    else
        digits = prec;

    int b = 0;
    body[ b++ ] = '0';
    body[ b++ ] = upper ? 'X' : 'x';
    body[ b++ ] = hex[ lead ];
    if ( digits > 0 || altfmt )
        body[ b++ ] = '.';
    for ( int i = 0; i < digits; i++ )
        body[ b++ ] = ( i < 13 ) ? hex[ ( fraction >> ( 4 * ( 12 - i ) ) ) & 0xf ] : '0';
    body[ b++ ] = upper ? 'P' : 'p';
    body[ b++ ] = ( exponent < 0 ) ? '-' : '+';
    if ( exponent < 0 )
        exponent = -exponent;
    char reversed[ 6 ];
    int n = 0;
    do
    {
        reversed[ n++ ] = (char) ( '0' + exponent % 10 );
        exponent /= 10;
    } while ( 0 != exponent );
    while ( n > 0 )
        body[ b++ ] = reversed[ --n ];
    return b;
} //fmt_hex_double

static void fmt_double( double d, char conv, int prec, bool altfmt, int plus_sign, int width,
                        bool ladjust, char padc, void (*putc)(char) )
{
    char * body = g_fmt_body;
    int b = 0;
    uint64_t bits;
    memcpy( &bits, &d, sizeof( bits ) );
    bool negative = ( 0 != ( bits >> 63 ) );
    bool upper = ( 'E' == conv || 'F' == conv || 'G' == conv || 'A' == conv );
    char kind = upper ? (char) ( conv + ( 'a' - 'A' ) ) : conv;

    if ( 0x7ff == ( ( bits >> 52 ) & 0x7ff ) ) // infinity and nan
    {
        const char * text = ( 0 != ( bits & 0xfffffffffffffull ) ) ? ( upper ? "NAN" : "nan" ) : ( upper ? "INF" : "inf" );
        while ( *text )
            body[ b++ ] = *text++;
        padc = ' ';
    }
    else if ( 'a' == kind )
        b = fmt_hex_double( bits, upper, ( prec > FMT_MAX_PREC ) ? FMT_MAX_PREC : prec, altfmt, body );
    else
    {
        if ( prec < 0 )
            prec = 6;
        if ( prec > FMT_MAX_PREC )
            prec = FMT_MAX_PREC;

        char * s = g_fmt_digits;
        int dp, len;
        if ( 0 == ( bits << 1 ) ) // +0 or -0
        {
            s[ 0 ] = '0';
            len = 1;
            dp = 1;
        }
        else
            len = fmt_exact_digits( d, s, &dp );

        bool exp_style = ( 'e' == kind );
        int nfrac = prec;

        if ( 'g' == kind )
        {
            int significant = ( 0 == prec ) ? 1 : prec;
            len = fmt_round( s, len, significant, &dp );
            int x = dp - 1; // the exponent %e would use
            if ( x < -4 || x >= significant )
            {
                exp_style = true;
                nfrac = significant - 1;
                if ( !altfmt )
                    while ( nfrac > 0 && '0' == fmt_digit( s, len, nfrac ) )
                        nfrac--;
            }
            else
            {
                nfrac = significant - 1 - x;
                if ( !altfmt )
                    while ( nfrac > 0 && '0' == fmt_digit( s, len, dp + nfrac - 1 ) )
                        nfrac--;
            }
        }
        else if ( exp_style )
            len = fmt_round( s, len, prec + 1, &dp );
        else // 'f'
        {
            if ( dp < -( prec + 1 ) ) // too small to round up to the last printed digit
            {
                s[ 0 ] = '0';
                len = 1;
                dp = 1;
            }
            else if ( dp < 1 ) // add leading zeros so rounding can carry into the units digit
            {
                int zeros = 1 - dp;
                memmove( s + zeros, s, len );
                memset( s, '0', zeros );
                len += zeros;
                dp = 1;
            }

            len = fmt_round( s, len, dp + prec, &dp );
        }

        if ( exp_style )
        {
            int x = dp - 1;
            body[ b++ ] = s[ 0 ];
            if ( nfrac > 0 || altfmt )
                body[ b++ ] = '.';
            for ( int i = 1; i <= nfrac; i++ )
                body[ b++ ] = fmt_digit( s, len, i );
            body[ b++ ] = upper ? 'E' : 'e';
            body[ b++ ] = ( x < 0 ) ? '-' : '+';
            if ( x < 0 )
                x = -x;
            if ( x >= 100 )
                body[ b++ ] = (char) ( '0' + x / 100 );
            body[ b++ ] = (char) ( '0' + ( x / 10 ) % 10 );
            body[ b++ ] = (char) ( '0' + x % 10 );
        }
        else
        {
            if ( dp <= 0 )
                body[ b++ ] = '0';
            else
                for ( int i = 0; i < dp; i++ )
                    body[ b++ ] = fmt_digit( s, len, i );
            if ( nfrac > 0 || altfmt )
                body[ b++ ] = '.';
            for ( int i = 0; i < nfrac; i++ )
                body[ b++ ] = fmt_digit( s, len, dp + i );
        }
    }

    char sign = negative ? '-' : (char) plus_sign;
    int prefix = ( 'a' == kind && '0' == padc ) ? 2 : 0; // zero padding goes after 0x
    int pad = width - b - ( sign ? 1 : 0 );
    if ( ladjust )
        padc = ' ';

    if ( !ladjust && ' ' == padc )
        for ( ; pad > 0; pad-- )
            (*putc)( ' ' );
    if ( sign )
        (*putc)( sign );
    for ( int i = 0; i < prefix; i++ )
        (*putc)( body[ i ] );
    if ( !ladjust && '0' == padc )
        for ( ; pad > 0; pad-- )
            (*putc)( '0' );
    for ( int i = prefix; i < b; i++ )
        (*putc)( body[ i ] );
    if ( ladjust )
        for ( ; pad > 0; pad-- )
            (*putc)( ' ' );
} //fmt_double

static void printfloat( float f, int precision, void (*putc)(char) )
{
    fmt_double( f, 'f', precision, false, 0, 0, false, ' ', putc );
} //printfloat

const static bool _doprnt_truncates = false;

static void _doprnt(
        const char     *fmt,
        va_list        *argp,
        void           (*putc)(char),
        int            radix)          /* default radix - for '%r' */
{
        int      length;
        volatile int      prec; // work around gcc bug with O1 not updating prec when it should
        bool     ladjust;
        char     padc;
        int64_t  n;
        uint64_t u;
        volatile uint64_t tmp; // work around gcc bug with O1 not working with 64-bit return values
        int      plus_sign;
        int      sign_char;
        bool     altfmt, truncate;
        int      base;
        char     c;
        int      capitals;
        int      num_width;
        bool     long_double;
        int      short_width;

        while ((c = *fmt) != '\0') {
            if (c != '%') {
                (*putc)(c);
                fmt++;
                continue;
            }

            fmt++;

            length = 0;
            num_width = 4; // per conversion: a %lld must not make later %d read 64-bit arguments
            prec = -1;
            ladjust = false;
            padc = ' ';
            plus_sign = 0;
            sign_char = 0;
            altfmt = false;

            while (true) {
                c = *fmt;
                if (c == '#') {
                    altfmt = true;
                }
                else if (c == '-') {
                    ladjust = true;
                }
                else if (c == '+') {
                    plus_sign = '+';
                }
                else if (c == ' ') {
                    if (plus_sign == 0)
                        plus_sign = ' ';
                }
                else
                    break;
                fmt++;
            }

            if (c == '0') {
                padc = '0';
                c = *++fmt;
            }

            if (isdigit(c)) {
                while(isdigit(c)) {
                    length = 10 * length + Ctod(c);
                    c = *++fmt;
                }
            }
            else if (c == '*') {
                length = va_arg(*argp, int);
                c = *++fmt;
                if (length < 0) {
                    ladjust = !ladjust;
                    length = -length;
                }
            }

            if (c == '.') {
                c = *++fmt;
                if (isdigit(c)) {
                    prec = 0;
                    while(isdigit(c)) {
                        prec = 10 * prec + Ctod(c);
                        c = *++fmt;
                    }
                }
                else if (c == '*') {
                    prec = va_arg(*argp, int);
                    c = *++fmt;
                }
                else
                    prec = 0;
            }

            long_double = false;
            short_width = 0;
            if (c == 'L')       /* long double */
            {
                long_double = true;
                c = *++fmt;
            }
            else if (c == 'h')  /* short or char: the argument is promoted to int */
            {
                short_width = 2;
                c = *++fmt;
                if (c == 'h')
                {
                    short_width = 1;
                    c = *++fmt;
                }
            }
            else if (c == 'j')  /* intmax_t */
            {
                num_width = 8;
                c = *++fmt;
            }
            else if (c == 'l')
            {
                c = *++fmt;     /* need it if sizeof(int) < sizeof(long) */
                if ( c == 'l' )
                {
                    c = *++fmt;
                    num_width = 8;
                }
            }

            if (c == 'z')
                c = *++fmt;     /* size_t %zd type -- ignore */

            truncate = false;
            capitals=0;         /* Assume lower case printing */

            switch(c) {
                case 'b':
                case 'B':
                {
                    char *p;
                    bool     any;
                    int  i;

                    if ( 4 == num_width )
                        u = va_arg(*argp, uint32_t );
                    else
                        u = va_arg(*argp, uint64_t );
                    p = va_arg(*argp, char *);
                    base = *p++;
                    print_ui64(u, base, putc);

                    if (u == 0)
                        break;

                    any = false;
                    while ((i = *p++) != '\0') {
                        if (*fmt == 'B')
                            i = 33 - i;
                        if (*p <= 32) {
                            /*
                             * Bit field
                             */
                            int j;
                            if (any)
                                (*putc)(',');
                            else {
                                (*putc)('<');
                                any = true;
                            }
                            j = *p++;
                            if (*fmt == 'B')
                                j = 32 - j;
                            for (; (c = *p) > 32; p++)
                                (*putc)(c);
                            print_ui64((unsigned)( (u>>(j-1)) & ((2<<(i-j))-1)),
                                        base, putc);
                        }
                        else if (u & (1<<(i-1))) {
                            if (any)
                                (*putc)(',');
                            else {
                                (*putc)('<');
                                any = true;
                            }
                            for (; (c = *p) > 32; p++)
                                (*putc)(c);
                        }
                        else {
                            for (; *p > 32; p++)
                                continue;
                        }
                    }
                    if (any)
                        (*putc)('>');
                    break;
                }

                case 'c':
                    c = va_arg(*argp, int);
                    (*putc)(c);
                    break;

                case 's':
                {
                    char *p;
                    char *p2;
                    int in;

                    if (prec == -1)
                        prec = 0x7fffffff;      /* MAXINT */

                    p = va_arg(*argp, char *);

                    if (p == (char *)0)
                        p = (char *) "";

                    if (length > 0 && !ladjust) {
                        in = 0;
                        p2 = p;

                        for (; *p != '\0' && in < prec; p++)
                            in++;

                        p = p2;

                        while (in < length) {
                            (*putc)(' ');
                            in++;
                        }
                    }

                    in = 0;

                    while (*p != '\0') {
                        if (++in > prec || (length > 0 && in > length))
                            break;

                        (*putc)(*p++);
                    }

                    if (in < length && ladjust) {
                        while (in < length) {
                            (*putc)(' ');
                            in++;
                        }
                    }

                    break;
                }

                case 'o':
                    truncate = _doprnt_truncates;
                case 'O':
                    base = 8;
                    goto print_unsigned;

                case 'd':
                case 'i':
                    truncate = _doprnt_truncates;
                case 'D':
                case 'I':
                    base = 10;
                    goto print_signed;

                case 'e':
                case 'E':
                case 'f':
                case 'F':
                case 'g':
                case 'G':
                case 'a':
                case 'A':
                    goto print_float;

                case 'u':
                    truncate = _doprnt_truncates;
                case 'U':
                    base = 10;
                    goto print_unsigned;

                case 'p':
                    altfmt = true;
                case 'x':
                    truncate = _doprnt_truncates;
                    base = 16;
                    goto print_unsigned;

                case 'X':
                    base = 16;
                    capitals=16;        /* Print in upper case */
                    goto print_unsigned;

                case 'Z': // lower case z is consumed above as the size_t length modifier
                    base = 16;
                    capitals=16;        /* Print in upper case */
                    goto print_signed;

                case 'r':
                    truncate = _doprnt_truncates;
                case 'R':
                    base = radix;
                    goto print_signed;

                case 'n':
                    truncate = _doprnt_truncates;
                case 'N':
                    base = radix;
                    goto print_unsigned;

                print_signed:
                    if ( 4 == num_width )
                        n = va_arg(*argp, int32_t );
                    else
                        n = va_arg(*argp, int64_t );
                    if ( 2 == short_width )
                        n = (int16_t) n;
                    else if ( 1 == short_width )
                        n = (int8_t) n;
                    if (n >= 0) {
                        u = n;
                        sign_char = plus_sign;
                    }
                    else {
                        u = -n;
                        sign_char = '-';
                    }
                    goto print_num;

                print_unsigned:
                    if ( 4 == num_width )
                        u = va_arg(*argp, uint32_t );
                    else
                        u = va_arg(*argp, uint64_t );
                    if ( 2 == short_width )
                        u = (uint16_t) u;
                    else if ( 1 == short_width )
                        u = (uint8_t) u;
                    goto print_num;

                print_num:
                {
                    char        buf[MAXBUF];    /* build number here */
                    char *     p = &buf[MAXBUF-1];
                    static char digits[] = "0123456789abcdef0123456789ABCDEF";
                    char *prefix = 0;

                    if (truncate) u = (long)((int)(u));

                    if (u != 0 && altfmt) {
                        if (base == 8)
                            prefix = (char *) "0";
                        else if (base == 16)
                            prefix = (char *) "0x";
                    }

                    do {
                        /* Print in the correct case */
                        *p-- = digits[(u % base)+capitals];
                        tmp = u / base; // work around gcc -O1 bug with 64-bit return values being ignored
                        if ( 0 == tmp )
                            break;
                        u = tmp;
                    } while (u != 0);

                    length -= (&buf[MAXBUF-1] - p);
                    if (sign_char)
                        length--;
                    if (prefix)
                        length -= strlen((const char *) prefix);

                    if (padc == ' ' && !ladjust) {
                        /* blank padding goes before prefix */
                        while (--length >= 0)
                            (*putc)(' ');
                    }
                    if (sign_char)
                        (*putc)(sign_char);
                    if (prefix)
                        while (*prefix)
                            (*putc)(*prefix++);
                    if (padc == '0') {
                        /* zero padding goes after sign and prefix */
                        while (--length >= 0)
                            (*putc)('0');
                    }
                    while (++p != &buf[MAXBUF])
                        (*putc)(*p);

                    if (ladjust) {
                        while (--length >= 0)
                            (*putc)(' ');
                    }
                    break;
                }
                print_float:
                {
                    // varargs promotes floats to doubles. long double is formatted at double precision.
                    double d = long_double ? (double) va_arg( *argp, long double ) : va_arg( *argp, double );
                    fmt_double( d, c, prec, altfmt, plus_sign, length, ladjust, padc, putc );
                    break;
                }

                case '\0':
                    fmt--;
                    break;

                default:
                    (*putc)(c);
            }
        fmt++;
        }
} //_doprnt

// override the default implementations of printf and sprintf in newlib because those
// versions don't support 64-bit integers, %z for size_t, and floating point

extern int printf( const char *fmt, ... )
{
    va_list listp;
    va_start( listp, fmt );
    printf_full_len = 0;
    _doprnt( fmt, &listp, printf_putc, 16 );
    va_end( listp );
    return printf_full_len;
} //printf

static bool copybyte_limited = false; // false for sprintf: no size limit
static size_t copybyte_buf_len = 0;   // buffer size including the null terminator when limited
static size_t copybyte_full_len = 0;
static char *copybyte_str;

static void copybyte_start( char * buf, bool limited, size_t n )
{
    copybyte_limited = limited;
    copybyte_buf_len = n;
    copybyte_full_len = 0;
    copybyte_str = buf;

    if ( !limited || 0 != n ) // terminate even if nothing is printed. snprintf( 0, 0, ... ) writes nothing.
        *buf = 0;
} //copybyte_start

static void copybyte( char byte )
{
    copybyte_full_len++;

    if ( !copybyte_limited || copybyte_full_len < copybyte_buf_len )
    {
        *copybyte_str++ = byte;
        *copybyte_str = 0;
    }
} //copybyte

int __attribute__((weak)) sprintf( char *buf, const char *fmt, ... )
{
    va_list listp;
    va_start( listp, fmt );
    copybyte_start( buf, false, 0 );
    _doprnt( fmt, &listp, copybyte, 16 );
    va_end( listp );
    return (int) copybyte_full_len;
} //sprintf

int __attribute__((weak)) snprintf( char *buf, size_t n, const char *fmt, ... )
{
    va_list listp;
    va_start( listp, fmt );
    copybyte_start( buf, true, n );
    _doprnt( fmt, &listp, copybyte, 16 );
    va_end( listp );
    return (int) copybyte_full_len;
} //snprintf

int __attribute__((weak)) fprintf( FILE * fp, const char *fmt, ... )
{
    g_fprintf_FILE = fp;
    va_list listp;
    va_start( listp, fmt );
    fprintf_full_len = 0;
    _doprnt( fmt, &listp, fprintf_putc, 16 );
    va_end( listp );
    return fprintf_full_len;
} //fprintf

int __attribute__((weak)) fiprintf( FILE * fp, const char *fmt, ... )
{
    g_fprintf_FILE = fp;
    va_list listp;
    va_start( listp, fmt );
    fprintf_full_len = 0;
    _doprnt( fmt, &listp, fprintf_putc, 16 );
    va_end( listp );
    return fprintf_full_len;
} //fiprintf

int __attribute__((weak)) vfprintf( FILE * fp, const char * fmt, va_list args )
{
    g_fprintf_FILE = fp;
    fprintf_full_len = 0;
    _doprnt( fmt, &args, fprintf_putc, 16 );
    return fprintf_full_len;
} //vfprintf

extern char * floattoa( char * buffer, float f, int precision )
{
    copybyte_start( buffer, false, 0 );
    printfloat( f, precision, copybyte );
    return buffer;
} //floattoa

extern "C" int puts( const char * str )
{
    while ( *str )
    {
        printf_putc( *str );
        str++;
    }

    printf_putc( 10 );
    return 0;
} //puts

extern "C" int putchar( int x )
{
    printf_putc( x & 0xff );
    return 0;
} //putchar

extern "C" bool _setbinarymode( bool binmode )
{
    bool oldstate = lf_to_crlf;
    lf_to_crlf = !binmode;
    return !oldstate;
} //_setbinarymode

