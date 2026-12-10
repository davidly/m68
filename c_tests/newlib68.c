/*
    This file provides the BSP layer newlib calls to do OS-specific work.
    It is very much tuned to a Linux-like OS running on a 32-bit 68000.
*/
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <unistd.h>
#include <stdnoreturn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <chrono>
#include <math.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>

#include <linuxem.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

template <class T> inline T get_min( T a, T b )
{
    if ( a < b )
        return a;
    return b;
} //get_min

#define LINUX_AT_FDCWD -100

extern "C" void __libc_fini_array( void );
extern "C" void __call_exitprocs( int code, void * d ); // newlib: runs atexit() handlers in reverse order
extern "C" void __attribute__((noreturn)) exit_emulator( int status );
extern "C" long syscall( long number, ... ); // up to 6 arguments after the number

uint32_t * g_initial_sp = 0; // stack value at _start invocation. set by _start.

extern "C" uint32_t getauxval( uint32_t t )
{
    uint32_t * pstack = g_initial_sp;
    pstack += ( *pstack + 2 ); // get past argc and argv including final 0 argument
    while ( *pstack )          // get past environment variables
        pstack++;

    pstack++; // get past the environment variable list null termination
    struct AuxProcessStart32 * paux = (struct AuxProcessStart32 *) pstack;

    while ( ( 0 != paux->a_type ) && ( t != paux->a_type ) )
        paux++;

    if ( t == paux->a_type )
    {
        errno = 0;
        return paux->a_un.a_val;
    }

    errno = ENOENT;
    return 0;
} //getauxval

// The default implementation of these in newlib use time(), which has just 1-second resolution.
// By overriding these functions and using gettimeofday() instead, resolution is in microseconds.

namespace std
{
    namespace chrono
    {
        system_clock::time_point system_clock::now() noexcept
        {
            timeval tv;
            gettimeofday( &tv, 0 );
            return time_point( duration( chrono::seconds( tv.tv_sec ) + chrono::microseconds( tv.tv_usec ) ) );
        }

        steady_clock::time_point steady_clock::now() noexcept
        {
            timeval tv;
            gettimeofday( &tv, 0 );
            return time_point( duration( chrono::seconds( tv.tv_sec ) + chrono::microseconds( tv.tv_usec ) ) );
        }
    }
}

extern "C" pid_t getpid( void ) { return 0x4955; } // IU is the best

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
    exit_emulator( 128 + sig );
} //kill
extern "C" void _exit( int code ) { exit_emulator( code ); }

extern "C" int close( int fd )
{
    return (int) syscall( SYS_close, fd );
} //close

extern "C" int open( const char * pathname, int flags, ... )
{
    int mode = 0;

    if ( 0 != ( flags & O_CREAT ) )
    {
        va_list ap;
        va_start( ap, flags );
        mode = va_arg( ap, int );
        va_end( ap );
    }

    return (int) syscall( SYS_openat, LINUX_AT_FDCWD, pathname, flags, mode ); // openat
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

    return (int) syscall( SYS_openat, dirfd, pathname, flags, mode ); // openat
} //openat

extern "C" int pipe2( int pipefd[2], int flags ) { return -1; }
extern "C" int wait4( pid_t pid, int * wstatus, int options, struct rusage * ru ) { return -1; }
extern "C" pid_t fork() { return -1; }
extern "C" int waitpid( int pid, int * wstatus, int options ) { return -1; }
extern "C" int execve( const char * path, char * const argv[], char * const envp[] ) { return -1; }

extern "C" int clock_gettime( clockid_t id, struct timespec * res )
{
    timespec_syscall tsc = { 0 };
    int result = (int) syscall( SYS_clock_gettime, 0 /*realtime*/, & tsc );
    if ( 0 == result )
    {
        //printf( "from newlib68 made an m68 sys_clock_gettime, sec: %#llx\n", tsc.tv_sec );        
        res->tv_sec = tsc.tv_sec;
        res->tv_nsec = (uint32_t) tsc.tv_nsec;
    }
    return result;
} //clock_gettime

extern "C" int usleep( useconds_t usec )
{
    // usleep is obsolete but used by this old GCC compiler. Use nanosleep instead

    timespec_syscall ns = {0};
    ns.tv_sec = usec / 1000000;
    ns.tv_nsec = ( usec % 1000000 ) * 1000;
    timespec_syscall remaining = {0};
    return (int) syscall( SYS_clock_nanosleep, 0 /* no clock id */, 0 /* no flags */, & ns, & remaining );
} //usleep

extern "C" int nanosleep( const struct timespec * duration, struct timespec * rem )
{
    timespec_syscall request; // two 64 bit values for all platforms for this emulator
    request.tv_sec = duration->tv_sec;
    request.tv_nsec = duration->tv_nsec;
    timespec_syscall remaining = {0};
    // printf( "sleeping for %llu sec", request.tv_sec ); printf( "  ... and %llu nsec\n", request.tv_nsec );
    int result = (int) syscall( SYS_clock_nanosleep, 0 /* no clock id */, 0 /* no flags */, & request, & remaining );

    if ( rem )
    {
        rem->tv_sec = remaining.tv_sec;
        rem->tv_nsec = remaining.tv_nsec;
    }

    return result;
} //nanosleep

extern "C" int lstat( const char * path, struct stat * statbuf )
{
    // AT_SYMLINK_NOFOLLOW is 2 and AT_SYMLINK_FOLLOW is 4 for newlib on 68000. Use emulator flag(s) which have more standard values.
    struct statx_linux_syscall statx = {0};
    int result = (int) syscall( SYS_statx, LINUX_AT_FDCWD, path, EMULATOR_AT_SYMLINK_NOFOLLOW, STATX_BASIC_STATS, & statx );
    if ( -1 == result )
        return result;

    statbuf->st_dev = 0;
    statbuf->st_ino = statx.stx_ino;
    statbuf->st_mode = statx.stx_mode;
    statbuf->st_nlink = statx.stx_nlink;
    statbuf->st_uid = statx.stx_uid;
    statbuf->st_gid = statx.stx_gid;
    statbuf->st_rdev = 0;
    statbuf->st_size = statx.stx_size;
    statbuf->st_blksize = 512;
    statbuf->st_blocks = statx.stx_blocks;
    statbuf->st_atime = statx.stx_atime.tv_sec;
    statbuf->st_mtime = statx.stx_mtime.tv_sec;
    statbuf->st_ctime = statx.stx_ctime.tv_sec;
    return result;
} //lstat

extern "C" int fstatat( int fd, const char * path, struct stat * statbuf, int flag )
{
    struct stat_linux_syscall sls = {0};
    int result = (int) syscall( SYS_newfstatat, fd, path, &sls, flag );
    if ( -1 == result )
        return result;

    statbuf->st_dev = sls.st_dev;
    statbuf->st_ino = sls.st_ino;
    statbuf->st_mode = sls.st_mode;
    statbuf->st_nlink = sls.st_nlink;
    statbuf->st_uid = sls.st_uid;
    statbuf->st_gid = sls.st_gid;
    statbuf->st_rdev = sls.st_rdev;
    statbuf->st_size = sls.st_size;
    statbuf->st_blksize = sls.st_blksize;
    statbuf->st_blocks = sls.st_blocks;
    statbuf->st_atime = sls.st_atim.tv_sec;
    statbuf->st_mtime = sls.st_mtim.tv_sec;
    statbuf->st_ctime = sls.st_ctim.tv_sec;
    return result;
} //fstatat

static void append_path_component(char *resolved_path, const char *component)
{
    size_t len = strlen( resolved_path );
    if ( len > 0 && resolved_path[len - 1] != '/' )
        strcat( resolved_path, "/" );
    strcat( resolved_path, component );
} //append_path_component

extern "C" char * realpath( const char * __restrict path, char * __restrict resolved_path )
{
    if ( 0 == path )
    {
        errno = EINVAL;
        return NULL;
    }

    if ( 0 == path[ 0 ] )
    {
        errno = ENOENT;
        return NULL;
    }

    char *result_buf = resolved_path;
    if ( 0 == result_buf )
    {
        result_buf = (char *) malloc( PATH_MAX ); // Allocate buffer if not provided
        if ( 0 == result_buf )
        {
            errno = ENOMEM;
            return NULL;
        }
    }

    result_buf[0] = '\0'; // Initialize resolved path

    // If path is relative, get current working directory
    if (path[0] != '/')
    {
        if ( 0 == getcwd( result_buf, PATH_MAX ) )
        {
            if ( 0 == resolved_path )
                free( result_buf );
            return NULL;
        }
    }
    else
    {
        result_buf[0] = '/';
        result_buf[1] = '\0';
    }

    char temp_path[PATH_MAX];
    strncpy(temp_path, path, PATH_MAX);
    temp_path[PATH_MAX - 1] = '\0';

    char *token;
    char *saveptr;

    token = strtok_r( temp_path, "/", &saveptr );
    while ( 0 != token )
    {
        if ( strcmp(token, ".") == 0)
        {
            // Ignore '.'
        }
        else if (strcmp(token, "..") == 0)
        {
            // Go up one directory
            char *last_slash = strrchr(result_buf, '/');
            if (last_slash == result_buf) // At root
                result_buf[1] = '\0';
            else if (last_slash != NULL)
                *last_slash = '\0';
        }
        else
        {
            // Append the component
            append_path_component(result_buf, token);

            struct stat st;
            if ( -1 == lstat( result_buf, &st ) )
            {
                // Handle non-existent component or other lstat error
                if ( 0 == resolved_path )
                    free( result_buf );
                errno = ENOENT;
                return NULL;
            }
        }
        token = strtok_r( NULL, "/", &saveptr );
    }

    // Handle trailing '/' for directories. path is non-empty: an empty path was rejected above.
    if ( path[ strlen( path ) - 1 ] == '/' && strcmp( result_buf, "/" ) != 0 )
        append_path_component( result_buf, "" ); // Add trailing slash

    return result_buf;
} //realpath

extern "C" void * mmap( void * address, size_t length, int prot, int flags, int fd, off_t offset )
{
    return (void *) syscall( SYS_mmap, address, length, prot, flags, fd, offset );
} //mmap

extern "C" int munmap( void * address, size_t length )
{
    return syscall( SYS_munmap, address, length );
} //munmap

extern "C" void * mremap( void * old_address, size_t old_size, size_t new_size, int flags, ... )
{
    return (void *) syscall( SYS_mremap, old_address, old_size, new_size, flags );
} //mremap

int getrusage( int who, struct rusage *usage )
{
    return (int) syscall( SYS_getrusage, who, usage );
} //getrusage

extern "C" clock_t times( struct tms * buf )
{
    return (int) syscall( SYS_times, buf );
} //times

extern "C" int rename( const char * oldpath, const char * newpath )
{
    return (int) syscall( SYS_renameat, LINUX_AT_FDCWD, oldpath, LINUX_AT_FDCWD, newpath, 0 );
} //rename

extern "C" int chdir( const char * path )
{
    return (int) syscall( SYS_chdir, path );
} //chdir

extern "C" int mkdirat( int dirfd, const char * path, mode_t mode )
{
    return (int) syscall( SYS_mkdirat, dirfd, path, mode );
} //mkdirat

extern "C" int unlinkat( int dirfd, const char * path, int flags )
{
    return (int) syscall( SYS_unlinkat, dirfd, path, flags );
} //unlinkat

extern "C" int fdatasync( int fd )
{
    return (int) syscall( SYS_fdatasync, fd );
} //fdatasync

extern "C" char * getcwd( char * buf, size_t size )
{
    int len = (int) syscall( SYS_getcwd, buf, size );
    if ( len < 0 )
        return 0; // syscall() already set errno (e.g. ERANGE when buf is too small)
    if ( 0 == len )
    {
        errno = EINVAL;
        return 0;
    }
    return buf;
} //getcwd

extern "C" int mkdir( const char * path, mode_t mode )
{
    return (int) syscall( SYS_mkdirat, LINUX_AT_FDCWD, path, mode );
} //mkdir

extern "C" int rmdir( const char * path )
{
    return (int) syscall( SYS_unlinkat, LINUX_AT_FDCWD, path, EMULATOR_AT_REMOVEDIR );
} //mkdir

extern "C" int select( int nfds, fd_set * readfds, fd_set * writefds, fd_set * exceptfds, struct timeval * timeout )
{
    // map to pselect6 which means timespec no timeval and 0 sigset.
    // Pass the timeout through: a null timespec means block forever, which isn't what a caller polling with { 0, 0 } wants.
    timespec_syscall ts = { 0 };
    timespec_syscall * pts = 0;
    if ( timeout )
    {
        ts.tv_sec = timeout->tv_sec;
        ts.tv_nsec = (uint64_t) timeout->tv_usec * 1000;
        pts = & ts;
    }
    return (int) syscall( SYS_pselect6, nfds, readfds, writefds, exceptfds, pts, 0 );
} //select

ssize_t readlinkat( int dirfd, const char * pathname, char * buf, size_t bufsiz )
{
    return (ssize_t) syscall( SYS_readlinkat, dirfd, pathname, buf, bufsiz );
} //readlinkat

extern "C" int unlink( const char * path )
{
    return (int) syscall( SYS_unlinkat, LINUX_AT_FDCWD, path, 0 );
} //unlink

extern "C" int fstat( int fd, struct stat * statbuf )
{
    struct stat_linux_syscall sls = {0};
    int result = (int) syscall( SYS_newfstat, fd, &sls );
    if ( -1 == result )
        return result;

    statbuf->st_dev = sls.st_dev;
    statbuf->st_ino = sls.st_ino;
    statbuf->st_mode = sls.st_mode;
    statbuf->st_nlink = sls.st_nlink;
    statbuf->st_uid = sls.st_uid;
    statbuf->st_gid = sls.st_gid;
    statbuf->st_rdev = sls.st_rdev;
    statbuf->st_size = sls.st_size;
    statbuf->st_blksize = sls.st_blksize;
    statbuf->st_blocks = sls.st_blocks;
    statbuf->st_atime = sls.st_atim.tv_sec;
    statbuf->st_mtime = sls.st_mtim.tv_sec;
    statbuf->st_ctime = sls.st_ctim.tv_sec;
    return result;
} //fstat

extern "C" int gettimeofday( struct timeval *tv, void *tz )
{
    struct linux_timeval_syscall ltsc = {0};
    int result = (int) syscall( SYS_gettimeofday, &ltsc, tz );
    //printf( "gettimeofday result %d, sec %llx, usec %llx\n", result, ltsc.tv_sec, ltsc.tv_usec );
    if ( -1 != result )
    {
        tv->tv_sec = ltsc.tv_sec;
        tv->tv_usec = (uint32_t) ltsc.tv_usec;
    }
    return result;
} //gettimeofday

extern "C" int isatty( int fd )
{
    local_kernel_termios term;
    int result = (int) syscall( SYS_ioctl, fd, 0x5401 /* TCGETS */, & term );
    return ( 0 == result );
} //isatty

extern "C" _READ_WRITE_RETURN_TYPE read( int fd, void * buf, size_t count )
{
    return _READ_WRITE_RETURN_TYPE( syscall( SYS_read, fd, buf, count ) );
} //read

extern "C" _READ_WRITE_RETURN_TYPE write( int fd, const void * buf, size_t count )
{
    return (_READ_WRITE_RETURN_TYPE) syscall( SYS_write, fd, (long) buf, count );;
} //write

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
    }

    exit_emulator( status );
} //exit

extern "C" off_t lseek( int fd, off_t offset, int whence )
{
    return (off_t) syscall( SYS_lseek, fd, offset, whence );
} //lseek

extern "C" void * sbrk( intptr_t increment )
{
    char * current_brk = (char *) syscall( 214, 0 );
    long result = syscall( SYS_brk, (intptr_t) ( current_brk + increment ) );
    if ( -1 == result )
    {
        errno = ENOMEM;
        return (void *) -1;
    }

    if ( ( 0 != increment ) && ( (char *) result == current_brk ) )
    {
        errno = ENOMEM;
        return (void *) -1;
    }

    return current_brk;
} //sbrk

extern "C" long sysconf( int name )
{
    if ( _SC_CLK_TCK == name )
        return 100;

    return -1;
} //sysconf

extern "C" int fsync( int fd )
{
    return syscall( SYS_fsync, fd );
} //fsync

extern "C" int stat( const char * pathname, struct stat * statbuf )
{
    return fstatat( LINUX_AT_FDCWD, pathname, statbuf, 0 );
} //stat

DIR * fdopendir( int fd )
{
    DIR * pd = (DIR *) malloc( sizeof( DIR ) );
    pd->dd_fd = fd; // ownership transfer
    pd->dd_loc = 0;
    pd->dd_seek = 0;
    pd->dd_buf = (char *) malloc( EMULATOR_MAX_PATH );
    pd->dd_len = EMULATOR_MAX_PATH;
    pd->dd_size = 0;

    return pd;
} //fdopendir

DIR * opendir( const char * name )
{
    int fd = open( name, O_DIRECTORY );
    if ( -1 == fd )
        return 0;

    return fdopendir( fd );
} //opendir

struct dirent * readdir( DIR * dir )
{
    if ( 0 == dir )
        return 0;

    // m68 returns one file at a time as a simplification.

    static uint8_t ui8_buf[ EMULATOR_MAX_PATH + sizeof( struct linux_dirent64_syscall ) ];
    struct linux_dirent64_syscall * pdesc = (struct linux_dirent64_syscall *) & ui8_buf;

    int result = syscall( SYS_getdents64, dir->dd_fd, pdesc, sizeof( ui8_buf ) );
    if ( 0 == result || -1 == result )
        return 0;

    static struct dirent de = { 0 };
    de.d_ino = pdesc->d_ino;
    de.d_off = pdesc->d_off;
    de.d_reclen = pdesc->d_reclen;
    de.d_type = pdesc->d_type;
    strcpy( de.d_name, pdesc->d_name );

    return &de;
} //readdir

int closedir( DIR * dir )
{
    if ( 0 == dir )
        return -1;

    close( dir->dd_fd );
    free( dir->dd_buf );
    free( dir );
    return 0;
} //closedir

int getentropy( void *buffer, size_t length )
{
    // getrandom returns the byte count, but getentropy returns 0 on success and is limited to 256 bytes.
    if ( length > 256 )
    {
        errno = EIO;
        return -1;
    }

    long result = syscall( SYS_getrandom, buffer, length, 0 );
    if ( -1 == result )
        return -1;
    if ( (size_t) result != length )
    {
        errno = EIO;
        return -1;
    }
    return 0;
} //getentropy

extern "C" int ioctl( int fd, unsigned long op, ... )
{
    void * pv = 0;

    if ( TIOCGWINSZ == op )
    {
        va_list ap;
        va_start( ap, op );
        pv = va_arg( ap, void * );
        va_end( ap );
    }

    return (int) syscall( SYS_ioctl, fd, op, pv );
} //ioctl

extern "C" int tcgetattr( int fd, struct termios * termios_p )
{
    struct local_kernel_termios t;
    //printf( "sizeof local_kernel_termiosf: %d\n", (int) sizeof( t ) );
    int result = (int) syscall( SYS_ioctl, fd, 0x5401 , &t ); // TCGETS
    if ( -1 != result )
    {
        termios_p->c_iflag = t.c_iflag;
        termios_p->c_oflag = t.c_oflag;
        termios_p->c_cflag = t.c_cflag;
        termios_p->c_lflag = t.c_lflag;
        memcpy( termios_p->c_cc, t.c_cc, get_min( sizeof( t.c_cc ), sizeof( termios_p->c_cc ) ) );
    }
    return result;
} //tcgetattr

extern "C" int tcsetattr( int fd, int optional_actions, struct termios * termios_p )
{
    struct local_kernel_termios t;
    t.c_iflag = termios_p->c_iflag;
    t.c_oflag = termios_p->c_oflag;
    t.c_cflag = termios_p->c_cflag;
    t.c_lflag = termios_p->c_lflag;
    memcpy( t.c_cc, termios_p->c_cc, get_min( sizeof( t.c_cc ), sizeof( termios_p->c_cc ) ) );

    return (int) syscall( SYS_ioctl, fd, 0x5402 , &t ); // TCSETS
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
static bool lf_to_crlf = false; // We're emulating Linux here, which doesn't do this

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

static const uint64_t g_NAN = 0x7ff8000000000000;
#define MY_NAN ( * (double *) & g_NAN )
template <typename T> bool my_isnan( T x ) { return ( FP_NAN == fpclassify( x ) ); } // fpclassify instead of isnan because isnan() takes a double and we don't want type conversions here from long double
template <typename T> bool my_isinf( T x ) { return ( FP_INFINITE == fpclassify( x ) ); }
template <typename T> bool my_issubnormal( T x ) { return ( FP_SUBNORMAL == fpclassify( x ) ); }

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

