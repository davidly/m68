/*
    This file provides the layer Aztec C calls to do OS-specific work.
    Version of Aztec C: C68k/ROM v5.2a, for PCDOS/MSDOS Host Systems 

    This file implements: open lseek creat rename close unlink read ioctl write isatty

    It is very much tuned to CP/M 68K running on a 32-bit 68000.
*/

#include <stdio.h>
#include <stat.h>
#include <errno.h>
#include <math.h>
#include <fcntl.h>
#include <ctype.h>
#include <assert.h>

extern long bdos_cpm();
extern char * strchr();
extern long defdma; /* the default dma address for a cp/m app, set in cpm.asm at app startup */

typedef unsigned long int uint32_t;
typedef unsigned short int uint16_t;
typedef unsigned char uint8_t;
typedef long int int32_t;
typedef short int int16_t;
typedef char int8_t;
typedef int8_t bool;

#define true 1
#define false 0

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

#define _countof( X ) ( sizeof( X ) / sizeof( X[0] ) )

#define get_min( a, b ) ( ( a < b ) ? a : b )

struct FCBCPM68K
{
    uint8_t dr; 
    char n[ 8 ];
    char t[ 3 ];
    uint8_t ex; 
    uint8_t s1;
    uint8_t s2; 
    uint8_t rc; 
    uint8_t d[ 16 ];
    uint8_t cr;   
    uint8_t r0;  /* r0 and r1 are a 16-bit count of 128 byte records in CP/M 2.2. For CP/M 68K, reverse the byte ordering and add r2 */
    uint8_t r1;   
    uint8_t r2;
};

static struct FCBCPM68K g_afcb[ 20 ];
static uint32_t g_aoffsets[ 20 ];
static bool g_aappend[ 20 ]; /* true if the file was opened with O_APPEND */

long GetRandomIOOffset( struct FCBCPM68K * pfcb )
{
    return ( (uint32_t) pfcb->r0 << 16 ) | ( (uint32_t) pfcb->r1 << 8 ) | pfcb->r2;
} /*GetRandomIOOffset*/

void SetRandomIOOffset( struct FCBCPM68K * pfcb, uint32_t o )
{
    pfcb->r2 = ( 0xff & o );
    pfcb->r1 = ( 0xff & ( o >> 8 ) );
    pfcb->r0 = ( 0xff & ( o >> 16 ) );
} /*SetRandomIOOffset*/

void set_filename( struct FCBCPM68K * pfcb, const char * p )
{
    char * dot;

    /* only touch the first 16 bytes: rename() packs two of these headers into one 32-byte block. */
    /* open/make/delete/rename require the drive (0 == default) and extent fields to be zero. */
    pfcb->dr = 0;
    pfcb->ex = 0;
    pfcb->s1 = 0;
    pfcb->s2 = 0;
    pfcb->rc = 0;
    memset( pfcb->n, ' ', 8 );
    memset( pfcb->t, ' ', 3 );
    dot = strchr( p, '.' );
    if ( dot )
    {
        memcpy( pfcb->n, p, (int) ( dot - p ) );
        memcpy( pfcb->t, dot + 1, strlen( dot + 1 ) );
    }
    else
        memcpy( pfcb->n, p, strlen( p ) );
} /*set_filename*/

void make_filename( struct FCBCPM68K * pfcb, char * p )
{
    int i;

    for ( i = 0; i < 8; i++ )
    {
        if ( ' ' == ( 0x7f & pfcb->n[ i ] ) )
            break;
        *p++ = ( 0x7f & pfcb->n[ i ] );
    }
    if ( ' ' != pfcb->t[ 0 ] )
    {
        *p++ = '.';
        for ( i = 0; i < 3; i++ )
        {
            if ( ' ' == ( 0x7f & pfcb->t[ i ] ) )
                break;
            *p++ = ( 0x7f & pfcb->t[ i ] );
        }
    }
    *p++ = 0;
} /*make_filename*/

bool valid_cpm_filename( const char * pc )
{
    int i, len, invlen;
    char * pcInvalid, * pcdot;
    pcInvalid = "<>,;:=?[]%|()/\\ \t\n\r";

    if ( 0 == pc[ 0 ] )
        return false;

    if ( !strcmp( pc, "." ) )
        return false;

    if ( !strcmp( pc, ".." ) )
        return false;

    invlen = strlen( pcInvalid );    
    for ( i = 0; i < invlen; i++ )
        if ( strchr( pc, pcInvalid[ i ] ) )
            return false;

    len = strlen( pc );

    if ( len > 12 )
        return false;

    pcdot = strchr( pc, '.' );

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
} /*valid_cpm_filename*/

int open( const char * uname, int mode, ... ) /* mode holds the O_ flags. permissions are ignored on CP/M */
{
    int fd;
    struct FCBCPM68K * pfcb;
    struct FCBCPM68K del;
    bool exists, make;

    if ( !valid_cpm_filename( uname ) )
    {
        errno = EINVAL;
        return -1;
    }

    for ( fd = 3; fd < _countof( g_afcb ); fd++ )
        if ( 0 == g_afcb[ fd ].n[ 0 ] )
            break;

    if ( fd >= _countof( g_afcb ) )
    {
        errno = EMFILE;
        return -1;
    }

    pfcb = & g_afcb[ fd ];
    memset( pfcb, 0, sizeof( struct FCBCPM68K ) );
    set_filename( pfcb, uname );

    /*
       make never checks for an existing file: on real CP/M it adds a duplicate directory entry.
       so always try to open first, and delete before making when truncating.
    */

    exists = ( 0xff != ( 0xff & bdos_cpm( (long) 15, (long) pfcb ) ) ); /* open */
    make = false;

    if ( exists )
    {
        if ( ( mode & O_CREAT ) && ( mode & O_EXCL ) )
        {
            bdos_cpm( (long) 16, (long) pfcb ); /* close */
            pfcb->n[ 0 ] = 0; /* mark this fd as free */
            errno = EEXIST;
            return -1;
        }

        if ( mode & O_TRUNC )
        {
            bdos_cpm( (long) 16, (long) pfcb ); /* close */
            memset( & del, 0, sizeof( del ) );
            set_filename( & del, uname );
            bdos_cpm( (long) 19, (long) & del ); /* delete */
            make = true;
        }
    }
    else if ( mode & O_CREAT )
        make = true;
    else
    {
        pfcb->n[ 0 ] = 0; /* mark this fd as free */
        errno = ENOENT;
        return -1;
    }

    if ( make )
    {
        memset( pfcb, 0, sizeof( struct FCBCPM68K ) );
        set_filename( pfcb, uname );
        if ( 0xff == ( 0xff & bdos_cpm( (long) 22, (long) pfcb ) ) ) /* make */
        {
            pfcb->n[ 0 ] = 0; /* mark this fd as free */
            errno = ENOSPC;
            return -1;
        }
    }

    g_aoffsets[ fd ] = 0;
    g_aappend[ fd ] = ( 0 != ( mode & O_APPEND ) );
    return fd;
} /*open*/

int _open( const char * uname, int mode, ... )
{
    return open( uname, mode );
} /*_open*/

int creat( const char * name, int mode )
{
    return open( name, O_WRONLY | O_TRUNC | O_CREAT, mode );
} /*creat*/

int close( int fd )
{
    struct FCBCPM68K * pfcb;
    int result;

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

    pfcb = & g_afcb[ fd ];
    result = bdos_cpm( (long) 16, (long) pfcb );
    if ( 255 == result )
    {
        errno = EINVAL;
        return -1;
    }

    pfcb->n[ 0 ] = 0;
    return 0;
} /*close*/

void azclose( void ) /* called by _exit() in cpm.asm. CP/M only records a file's final size in the directory when it's closed */
{
    int fd;

    for ( fd = 3; fd < _countof( g_afcb ); fd++ )
        if ( 0 != g_afcb[ fd ].n[ 0 ] )
            close( fd );
} /*azclose*/

int _close( int fd )
{
    return close( fd );
} /*_close*/

long lseek( int fd, long offset, int whence )
{
    long result;
    struct FCBCPM68K * pfcb;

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

    pfcb = & g_afcb[ fd ];

    if ( SEEK_SET == whence )
        g_aoffsets[ fd ] = offset;
    else if ( SEEK_CUR == whence )
        g_aoffsets[ fd ] += offset;
    else if ( SEEK_END == whence )
    {
        result = bdos_cpm( (long) 35, (long) pfcb ); /* compute file size */
        if ( 0 != result )
        {
            errno = EINVAL;
            return -1;
        }

        result = GetRandomIOOffset( pfcb ) * 128;
        g_aoffsets[ fd ] = result + offset;
    }
    else
    {
        errno = EINVAL;
        return -1;
    }

    return g_aoffsets[ fd ];
} /*lseek*/

long _lseek( int fd, long offset, int whence )
{
    return lseek( fd, offset, whence );
} /*_lseek*/

int unlink( const char * pathname )
{
    struct FCBCPM68K fcb;
    int result;

    if ( !valid_cpm_filename( pathname ) )
    {
        errno = EINVAL;
        return -1;
    }

    memset( & fcb, 0, sizeof( fcb ) );
    set_filename( &fcb, pathname );
    result = bdos_cpm( (long) 19, (long) & fcb ); /* delete file */
    if ( 0xff == ( result & 0xff ) )
    {
        errno = EINVAL;
        return -1;
    }

    return 0;
} /*unlink*/

int _unlink( const char * pathname )
{
    return unlink( pathname );
} /*_unlink*/

static long file_size( struct FCBCPM68K * pfcb )
{
    long pos, size, result;

    pos = GetRandomIOOffset( pfcb ); /* bdos 35 destroys the current offset, so save it */
    result = bdos_cpm( (long) 35, (long) pfcb ); /* get file size */
    if ( 0 != result )
    {
        errno = EINVAL;
        return -1;
    }

    size = GetRandomIOOffset( pfcb ) * 128; /* 128 byte granularity on file size in CP/M */
    SetRandomIOOffset( pfcb, pos ); /* restore the position */
    return size;
} /*file_size*/

static bool random_read_past_eof( long result ) /* unwritten data / unwritten extent */
{
    return ( 1 == result || 4 == result );
} /*random_read_past_eof*/

static long append_offset( struct FCBCPM68K * pfcb )
{
    /*
       CP/M only knows sizes in whole 128-byte records. By convention text ends at the first ^Z
       in the last record, and write() pads partial records with ^Z, so append from there.
    */

    long size;
    int i;
    uint8_t * pdma;

    size = file_size( pfcb );
    if ( size <= 0 )
        return size;

    SetRandomIOOffset( pfcb, (uint32_t) ( size / 128 - 1 ) );
    if ( 0 != bdos_cpm( (long) 33, (long) pfcb ) ) /* random read of the last record */
        return size;

    pdma = (uint8_t *) defdma;
    for ( i = 0; i < 128; i++ )
        if ( 0x1a == pdma[ i ] )
            return size - 128 + i;

    return size;
} /*append_offset*/

size_t write( int fd, void * buffer, size_t count )
{
    int i, result;
    struct FCBCPM68K * pfcb;
    uint8_t * pdma, * buf;
    int remaining, to_copy, remainder;
    long record;

    if ( 0 == count )
        return 0;

    if ( 1 == fd || 2 == fd ) /* stdout and stderr */
    {
        for ( i = 0; i < count; i++ )
            bdos_cpm( (long) 2, (long) (uint8_t) ( (char *) buffer )[ i ] ); /* console output */
    }
    else
    {
        if ( fd < 3 )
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

        pfcb = & ( g_afcb[ fd ] );
        pdma = (uint8_t *) defdma;
        buf = (uint8_t *) buffer;

        /*
           cp/m can only read and write a single 128-byte record-aligned record at a time.
           in some cases existing data will need to be read and merged with the write.
        */

        remaining = count;

        if ( g_aappend[ fd ] ) /* O_APPEND: every write goes to the current end of file */
        {
            long end;
            end = append_offset( pfcb );
            if ( end < 0 )
                return -1;
            g_aoffsets[ fd ] = end;
        }

        while ( 0 != remaining )
        {
            record = g_aoffsets[ fd ] / 128;
            SetRandomIOOffset( pfcb, (uint32_t) record );
            remainder = (int) ( g_aoffsets[ fd ] % 128 );

            if ( ( 0 != remainder ) || ( remaining < 128 ) ) /* read, update, then write a 128 byte record */
            {
                long rr;
                rr = bdos_cpm( (uint32_t) 33, (long) pfcb ); /* random read of record to be updated */
                if ( random_read_past_eof( rr ) )
                    memset( pdma, 0x1a, 128 ); /* new record: pad with ^Z rather than whatever was in the DMA buffer */
                else if ( 0 != rr )
                {
                    errno = EIO;
                    return -1;
                }

                to_copy = 0;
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

                result = bdos_cpm( (uint32_t) 34, (long) pfcb ); /* random write */
                if ( 0 != result )
                {
                    errno = EINVAL;
                    return -1;
                }

                g_aoffsets[ fd ] += to_copy;
            }
            else /* write a 128 byte record */
            {
                memcpy( pdma, buf, 128 );
                buf += 128;
                result = bdos_cpm( (uint32_t) 34, (long) pfcb ); /* random write */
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
} /*write*/

size_t _write( int fd, void * buffer, size_t count )
{
    return write( fd, buffer, count );
} /*_write*/

size_t read( int fd, void * buffer, size_t count )
{
    int i, result, remaining, to_copy, remainder;
    long record;
    struct FCBCPM68K * pfcb;
    uint8_t * pdma, * buf;
    long size;

    if ( 0 == count )
        return 0;

    if ( 0 == fd )
    {
        /* todo: handle read from stdin */
        errno = EINVAL;
        return -1;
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

        pfcb = & g_afcb[ fd ];
        size = file_size( pfcb );
        if ( size < 0 )
            return -1;
        pdma = (uint8_t *) defdma;
        buf = (uint8_t *) buffer;
        remaining = count;

        while ( 0 != remaining )
        {
            if ( (long) g_aoffsets[ fd ] >= size ) /* at or past the end, including after an lseek beyond it */
                break;

            record = g_aoffsets[ fd ] / 128;
            SetRandomIOOffset( pfcb, (uint32_t) record );

            remainder = g_aoffsets[ fd ] % 128;

            if ( ( 0 != remainder ) || ( remaining < 128 ) )
            {
                long rr;
                rr = bdos_cpm( (long) 33, (long) pfcb ); /* random read of record */
                if ( random_read_past_eof( rr ) )
                    break;
                if ( 0 != rr )
                {
                    errno = EIO;
                    return -1;
                }

                to_copy = 0;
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
            else /* read a 128 byte record */
            {
                long rr;
                rr = bdos_cpm( (long) 33, (long) pfcb ); /* random read */
                if ( random_read_past_eof( rr ) ) /* no data in this record; don't return the DMA buffer's contents */
                    break;
                if ( 0 != rr )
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
} /*read*/

size_t _read( int fd, void * buffer, size_t count )
{
    return read( fd, buffer, count );
} /*_read*/

int isatty( int fd )
{
    if ( fd >= 0 && fd < 3 ) /* broken when stdin/stdout/stderr are redirected */
        return 1;

    if ( ( fd < 0 ) || ( fd >= _countof( g_afcb ) ) || ( 0 == g_afcb[ fd ].n[ 0 ] ) )
    {
        errno = EBADF;
        return 0; /* isatty() is a yes/no question */
    }

    errno = 0;
    return 0;
} /*isatty*/

int rename( const char * oldpath, const char * newpath )
{
    struct FCBCPM68K * pold, * pnew;
    uint8_t buf[ 32 ]; /* two 16-byte FCB starting fields */
    int result;

    if ( !valid_cpm_filename( oldpath ) || !valid_cpm_filename( newpath ) )
    {
        errno = EINVAL;
        return -1;
    }

    memset( buf, 0, sizeof( buf ) );
    pold = (struct FCBCPM68K *) & buf;
    set_filename( pold, oldpath );

    pnew = (struct FCBCPM68K *) & buf[ 16 ];
    set_filename( pnew, newpath );

    result = bdos_cpm( (long) 23, (long) & buf ); /* rename file */

    if ( 0 != result )
    {
        errno = EINVAL;
        return -1;
    }

    return 0;
} /*rename*/

