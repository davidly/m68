/*
#ifdef ARMOS
    This emulates an extemely simple ARM64 Linux-like OS.
    It can load and execute ARM64 apps built with Gnu tools in .elf files targeting Linux.
    Written by David Lee in October 2024
#elif defined( RVOS )
    This emulates an extemely simple RISC-V OS.
    Per https://riscv.org/wp-content/uploads/2017/05/riscv-privileged-v1.10.pdf
    It's an AEE (Application Execution Environment) that exposes an ABI (Application Binary Inferface) for an Application.
    It runs in RISC-V M mode, similar to embedded systems.
    It can load and execute 64-bit RISC-V apps built with Gnu tools in .elf files targeting Linux.
    Written by David Lee in February 2023
    Useful: https://github.com/jart/cosmopolitan/blob/1.0/libc/sysv/consts.sh
#elif defined( M68 )
    This emulates 68000 machines running Linux, CP/M 68k, and the 68000 Visual Simulator Trap 0x15
    how to build a cross compiler for 68000 on Windows:
        http://www.aaldert.com/outrun/gcc-auto.html#:~:text=I've%20made%20the%2068000%20cross%20compiler%20build,have%20MinGW/MSYS%20installed%2C%20and%20have%20an%20internet
    It also runs some cp/m 68k v1.3 binaries. Tested with the C compiler, assembler, and linker. The apps they produce also run
#elif defined( SPARCOS )
    This emulates a SPARC V8 32-bit CPU running un usermode on Linux.
    build a cross-compiler from here: https://gitlab.com/buildroot.org/buildroot/
#elif defined( X64OS )
    This emulates an AMD64 CPU in Long Mode + 64-bit mode. No other modes are supported
#elif defined( X32OS )
    This emulates an Intel x86 CPU in 32-bit real mode.
#else
    #error one of ARMOS, RVOS, M68, SPARCOS, X64OS, or X32OS must be defined
#endif
*/

#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <ctype.h>
#include <errno.h>
#include <vector>
#include <chrono>
#include <locale.h>
#include <cstddef>

#include <djl_os.hxx>
#include <linuxem.h>

#ifdef _WIN32
    #include <io.h>

    struct tms
    {
        uint64_t tms_utime;
        uint64_t tms_stime;
        uint64_t tms_cutime;
        uint64_t tms_cstime;
    };

    #ifndef _SIZE_T_DEFINED
        typedef SSIZE_T ssize_t;
    #endif
#else
    #include <unistd.h>
    #include <sys/wait.h>

    #include <termios.h>
    #include <sys/ioctl.h>

    #ifdef __mc68000__
        #include <time.h>
    #else
        #include <sys/random.h>
        #include <sys/uio.h>
    #endif

    #include <dirent.h>
    #if defined( __sparc__ ) && !defined( __arch64__ )
        #include <asm/unistd.h>
    #endif
    #include <sys/times.h>
    #include <sys/resource.h>
    #if !defined( __APPLE__ ) && !defined( __mc68000__ )
        #include <sys/sysinfo.h>
    #endif

    #ifdef __mc68000__
        DIR * fdopendir( int fd );
        extern "C" int lstat( const char * path, struct stat * statbuf );
        extern "C" int pipe2( int pipefd[2], int flags );
        extern "C" int wait4( pid_t pid, int * wstatus, int options, struct rusage * ru );
        extern "C" int waitpid( int pid, int * wstatus, int options );
        extern "C" int execve( const char * path, char * const argv[], char * const envp[] );
        extern "C" char * realpath( const char *__restrict path, char *__restrict resolved_path );
    #endif

    struct LINUX_FIND_DATA
    {
        char cFileName[ EMULATOR_MAX_PATH ];
    };

    #ifndef PATH_MAX
        #define PATH_MAX 4096
    #endif
#endif

#include <djltrace.hxx>
#include <djl_con.hxx>
#include <djl_mmap.hxx>

using namespace std;
using namespace std::chrono;

#ifdef ARMOS

    #include "arm64.hxx"

    #define CPUClass Arm64
    #define ELF_MACHINE_ISA 0xb7
    #define APP_NAME "ARMOS"
    #define LOGFILE_NAME "armos.log"
    #define REG_FORMAT "%" PRId64
    #define REG_TYPE uint64_t
    #define SIGNED_REG_TYPE int64_t
    #define ACCESS_REG( x ) cpu.regs[ x ]
    #define CPU_IS_LITTLE_ENDIAN true
    #define AT_PLATFORM_VALUE "aarch64"

    #define REG_PROGRAM_COUNTER cpu.pc
    #define REG_SYSCALL 8
    #define REG_RESULT 0
    #define REG_ARG0 0
    #define REG_ARG1 1
    #define REG_ARG2 2
    #define REG_ARG3 3
    #define REG_ARG4 4
    #define REG_ARG5 5

#elif defined( RVOS )

    #include "riscv.hxx"

    #define CPUClass RiscV
    #define ELF_MACHINE_ISA 0xf3
    #define APP_NAME "RVOS"
    #define LOGFILE_NAME "rvos.log"
    #define REG_FORMAT "%" PRId64
    #define REG_TYPE uint64_t
    #define SIGNED_REG_TYPE int64_t
    #define ACCESS_REG( x ) cpu.regs[ x ]
    #define CPU_IS_LITTLE_ENDIAN true
    #define AT_PLATFORM_VALUE "riscv"

    #define REG_PROGRAM_COUNTER cpu.pc
    #define REG_SYSCALL RiscV::a7
    #define REG_RESULT RiscV::a0
    #define REG_ARG0 RiscV::a0
    #define REG_ARG1 RiscV::a1
    #define REG_ARG2 RiscV::a2
    #define REG_ARG3 RiscV::a3
    #define REG_ARG4 RiscV::a4
    #define REG_ARG5 RiscV::a5

#elif defined( M68 )

    #include "m68000.hxx"

    #define CPUClass m68000
    #define ELF_MACHINE_ISA 4
    #define APP_NAME "M68"
    #define LOGFILE_NAME "m68.log"
    #define REG_FORMAT "%" PRId32
    #define REG_TYPE uint32_t
    #define SIGNED_REG_TYPE int32_t
    #define ACCESS_REG( x ) cpu.dregs[ x ].l
    #define CPU_IS_LITTLE_ENDIAN false
    #define AT_PLATFORM_VALUE "m68knommu"

    #define REG_PROGRAM_COUNTER cpu.pc
    #define REG_SYSCALL 0
    #define REG_RESULT 0
    #define REG_ARG0 1
    #define REG_ARG1 2
    #define REG_ARG2 3
    #define REG_ARG3 4
    #define REG_ARG4 5
    #define REG_ARG5 6

#elif defined( SPARCOS )

    #include "sparc.hxx"

    #define CPUClass Sparc
    #define ELF_MACHINE_ISA 2
    #define APP_NAME "SPARCOS"
    #define LOGFILE_NAME "sparcos.log"
    #define REG_FORMAT "%" PRId32
    #define REG_TYPE uint32_t
    #define SIGNED_REG_TYPE int32_t
    #define ACCESS_REG( x ) cpu.Sparc_reg( x )
    #define CPU_IS_LITTLE_ENDIAN false
    #define AT_PLATFORM_VALUE "sparc"

    #define REG_PROGRAM_COUNTER cpu.pc
    #define REG_SYSCALL 1 // g1
    #define REG_RESULT 8  // o0
    #define REG_ARG0 8    // o0..o5
    #define REG_ARG1 9
    #define REG_ARG2 10
    #define REG_ARG3 11
    #define REG_ARG4 12
    #define REG_ARG5 13

#elif defined( X64OS )

    #include "x64.hxx"

    #define CPUClass x64
    #define ELF_MACHINE_ISA 0x3e
    #define APP_NAME "X64OS"
    #define LOGFILE_NAME "x64os.log"
    #define REG_FORMAT "%" PRId64
    #define REG_TYPE uint64_t
    #define SIGNED_REG_TYPE int64_t
    #define ACCESS_REG( x ) cpu.regs[ x ].q
    #define CPU_IS_LITTLE_ENDIAN true
    #define AT_PLATFORM_VALUE "x86_64"

    #define REG_PROGRAM_COUNTER cpu.rip
    #define REG_SYSCALL x64::rax
    #define REG_RESULT x64::rax
    #define REG_ARG0 x64::rdi
    #define REG_ARG1 x64::rsi
    #define REG_ARG2 x64::rdx
    #define REG_ARG3 x64::r10
    #define REG_ARG4 x64::r8
    #define REG_ARG5 x64::r9

#elif defined( X32OS )

    #include "x64.hxx"

    #define CPUClass x64
    #define ELF_MACHINE_ISA 3
    #define APP_NAME "X32OS"
    #define LOGFILE_NAME "x32os.log"
    #define REG_FORMAT "%" PRId32
    #define REG_TYPE uint32_t
    #define SIGNED_REG_TYPE int32_t
    #define ACCESS_REG( x ) cpu.regs[ x ].d
    #define CPU_IS_LITTLE_ENDIAN true
    #define AT_PLATFORM_VALUE "i686"

    #define REG_PROGRAM_COUNTER ( (uint32_t) cpu.rip )
    #define REG_SYSCALL x64::rax
    #define REG_RESULT x64::rax
    #define REG_ARG0 x64::rbx
    #define REG_ARG1 x64::rcx
    #define REG_ARG2 x64::rdx
    #define REG_ARG3 x64::rsi
    #define REG_ARG4 x64::rdi
    #define REG_ARG5 x64::rbp

#else

    #error "One of ARMOS, RVOS, M68, SPARCOS, X64OS, or X32OS must be defined for compilation"

#endif

#define CONCATENATE(e1, e2) e1 ## e2
#define PREFIX_L(s) CONCATENATE(L, s)

CDJLTrace tracer;
ConsoleConfiguration g_consoleConfig;
bool g_compressed_rvc = false;                 // is the app compressed risc-v?
const REG_TYPE g_arg_data_commit = 1024;       // storage spot for command-line arguments and environment variables
REG_TYPE g_stack_commit = 128 * 1024;          // RAM to allocate for the fixed stack. the top of this has argv data

REG_TYPE g_brk_commit = 40 * 1024 * 1024;      // RAM to reserve if the app calls brk to allocate space. 40 meg default
REG_TYPE g_mmap_commit = 40 * 1024 * 1024;     // RAM to reserve if the app calls mmap to allocate space. 40 meg default

bool g_terminate = false;                      // has the app asked to shut down?
int g_exit_code = 0;                           // exit code of the app in the vm
vector<uint8_t> memory;                        // RAM for the vm
REG_TYPE g_base_address = 0;                   // vm address of start of memory
REG_TYPE g_execution_address = 0;              // where the program counter starts
REG_TYPE g_brk_offset = 0;                     // offset of brk, initially g_end_of_data
REG_TYPE g_mmap_offset = 0;                    // offset of where mmap allocations start
REG_TYPE g_highwater_brk = 0;                  // highest brk seen during app; peak dynamically-allocated RAM
REG_TYPE g_end_of_data = 0;                    // official end of the loaded app
REG_TYPE g_bottom_of_stack = 0;                // just beyond where brk might move
REG_TYPE g_top_of_stack = 0;                   // argc, argv, penv, aux records sit above this
CMMap g_mmap;                                  // for mmap and munmap system calls
bool g_addCRBeforeLF = true;                   // on Windows, a command-line argument can make this false so the emulated app acts like Linux
bool g_addTimeZoneToEnv = true;                // on Windows, a command-line argument to control if the TZ is added to the environment
char * g_penvironment = 0;                     // 0 or initial environment variables from the command-line
char g_acLoadedApp[ EMULATOR_MAX_PATH ];       // path of the app being emulated
struct local_kernel_termios g_termios;         // current state of stdin/stdout/stderr for those not redirected

// fake descriptors.
// /etc/timezone is not implemented, so apps running in the emulator on Windows assume UTC

const uint64_t findFirstDescriptor = 3000;
const uint64_t timebaseFrequencyDescriptor = 3001;
const uint64_t osreleaseDescriptor = 3002;

#if defined( __mc68000 ) || defined( sparc )
    #define HOST_IS_LITTLE_ENDIAN false
#elif defined( __riscv ) || defined( __amd64__ ) || defined( __aarch64__ ) || defined( __i386__ ) || defined( _M_AMD64 ) || defined( _M_ARM64 ) || defined( _M_IX86 ) || defined( __ARM_32BIT_STATE )
    #define HOST_IS_LITTLE_ENDIAN true
#else
    #error "update this code to include the endianness of the ISA you are targeting"
#endif

uint64_t swap_endian64( uint64_t x )
{
    if ( CPU_IS_LITTLE_ENDIAN != HOST_IS_LITTLE_ENDIAN )
        return flip_endian64( x );
    return x;
} //swap_endian64

uint32_t swap_endian32( uint32_t x )
{
    if ( CPU_IS_LITTLE_ENDIAN != HOST_IS_LITTLE_ENDIAN )
        return flip_endian32( x );
    return x;
} //swap_endian32

uint16_t swap_endian16( uint16_t x )
{
    if ( CPU_IS_LITTLE_ENDIAN != HOST_IS_LITTLE_ENDIAN )
        return flip_endian16( x );
    return x;
} //swap_endian16

#pragma pack( push, 1 )

struct ElfHeader64
{
    uint32_t magic;
    uint8_t bit_width;
    uint8_t endianness;
    uint8_t elf_version;
    uint8_t os_abi;
    uint8_t os_avi_version;
    uint8_t padding[ 7 ];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry_point;
    uint64_t program_header_table;
    uint64_t section_header_table;
    uint32_t flags;
    uint16_t header_size;
    uint16_t program_header_table_size;
    uint16_t program_header_table_entries;
    uint16_t section_header_table_size;
    uint16_t section_header_table_entries;
    uint16_t section_with_section_names;

    void swap_endianness()
    {
        type = swap_endian16( type );
        machine = swap_endian16( machine );
        version = swap_endian32( version );
        entry_point = swap_endian64( entry_point );
        program_header_table = swap_endian64( program_header_table );
        section_header_table = swap_endian64( section_header_table );
        flags = swap_endian32( flags );
        header_size = swap_endian16( header_size );
        program_header_table_size = swap_endian16( program_header_table_size );
        program_header_table_entries = swap_endian16( program_header_table_entries );
        section_header_table_size = swap_endian16( section_header_table_size );
        section_header_table_entries = swap_endian16( section_header_table_entries );
        section_with_section_names = swap_endian16( section_with_section_names );
    }
};

struct ElfHeader32
{
    uint32_t magic;
    uint8_t bit_width;
    uint8_t endianness;
    uint8_t elf_version;
    uint8_t os_abi;
    uint8_t os_avi_version;
    uint8_t padding[ 7 ];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint32_t entry_point;
    uint32_t program_header_table;
    uint32_t section_header_table;
    uint32_t flags;
    uint16_t header_size;
    uint16_t program_header_table_size;
    uint16_t program_header_table_entries;
    uint16_t section_header_table_size;
    uint16_t section_header_table_entries;
    uint16_t section_with_section_names;

    void swap_endianness()
    {
        type = swap_endian16( type );
        machine = swap_endian16( machine );
        version = swap_endian32( version );
        entry_point = swap_endian32( entry_point );
        program_header_table = swap_endian32( program_header_table );
        section_header_table = swap_endian32( section_header_table );
        flags = swap_endian32( flags );
        header_size = swap_endian16( header_size );
        program_header_table_size = swap_endian16( program_header_table_size );
        program_header_table_entries = swap_endian16( program_header_table_entries );
        section_header_table_size = swap_endian16( section_header_table_size );
        section_header_table_entries = swap_endian16( section_header_table_entries );
        section_with_section_names = swap_endian16( section_with_section_names );
    }

    void trace()
    {
        printf( "bit width %d\n", bit_width );
        printf( "type %d\n", type );
        printf( "machine %d\n", machine );
    }
};

struct ElfSymbol64
{
    uint32_t name;          // index into the symbol string table
    uint8_t info;           // value of the symbol
    uint8_t other;
    uint16_t shndx;
    uint64_t value;         // address where the symbol resides in memory
    uint64_t size;          // length in memory of the symbol

    const char * show_info() const
    {
        if ( 0 == info )
            return "local";
        if ( 1 == info )
            return "global";
        if ( 2 == info )
            return "weak";
        if ( 3 == info )
            return "num";
        if ( 4 == info )
            return "file";
        if ( 5 == info )
            return "common";
        if ( 6 == info )
            return "tls";
        if ( 7 == info )
            return "num";
        if ( 10 == info )
            return "loos / gnu_ifunc";
        if ( 12 == info )
            return "hios";
        if ( 13 == info )
            return "loproc";
        if ( 15 == info )
            return "hiproc";
        return "unknown";
    } //show_info

    void swap_endianness()
    {
        name = swap_endian32( name );
        shndx = swap_endian16( shndx );
        value = swap_endian64( value );
        size = swap_endian64( size );
    } //swap_endianness

    const char * show_other() const
    {
        if ( 0 == other )
            return "default";
        if ( 1 == other )
            return "internal";
        if ( 2 == other )
            return "hidden";
        if ( 3 == other )
            return "protected";
        return "unknown";
    }
};

struct ElfSymbol32
{
    uint32_t name;          // index into the symbol string table
    uint32_t value;         // address where the symbol resides in memory
    uint32_t size;          // length in memory of the symbol
    uint8_t info;           // value of the symbol
    uint8_t other;
    uint16_t shndx;

    void swap_endianness()
    {
        name = swap_endian32( name );
        shndx = swap_endian16( shndx );
        value = swap_endian32( value );
        size = swap_endian32( size );
    } //swap_endianness

    const char * show_info() const
    {
        if ( 0 == info )
            return "local";
        if ( 1 == info )
            return "global";
        if ( 2 == info )
            return "weak";
        if ( 3 == info )
            return "num";
        if ( 4 == info )
            return "file";
        if ( 5 == info )
            return "common";
        if ( 6 == info )
            return "tls";
        if ( 7 == info )
            return "num";
        if ( 10 == info )
            return "loos / gnu_ifunc";
        if ( 12 == info )
            return "hios";
        if ( 13 == info )
            return "loproc";
        if ( 15 == info )
            return "hiproc";
        return "unknown";
    } //show_info

    const char * show_other() const
    {
        if ( 0 == other )
            return "default";
        if ( 1 == other )
            return "internal";
        if ( 2 == other )
            return "hidden";
        if ( 3 == other )
            return "protected";
        return "unknown";
    }
};

struct ElfProgramHeader64
{
    uint32_t type;
    uint32_t flags;
    uint64_t offset_in_image;
    uint64_t virtual_address;
    uint64_t physical_address;
    uint64_t file_size;
    uint64_t memory_size;
    uint64_t alignment;

    void swap_endianness()
    {
        type = swap_endian32( type );
        flags = swap_endian32( flags );
        offset_in_image = swap_endian64( offset_in_image );
        virtual_address = swap_endian64( virtual_address );
        physical_address = swap_endian64( physical_address );
        file_size = swap_endian64( file_size );
        memory_size = swap_endian64( memory_size );
        alignment = swap_endian64( alignment );
    } //swap_endianness

    const char * show_type() const
    {
        uint32_t basetype = ( type & 0xf );

        if ( 0 == basetype )
            return "unused";
        if ( 1 == basetype )
            return "load";
        if ( 2 == basetype )
            return "dynamic";
        if ( 3 == basetype )
            return "interp";
        if ( 4 == basetype )
            return "note";
        if ( 5 == basetype )
            return "shlib";
        if ( 6 == basetype )
            return "phdr";
        if ( 7 == basetype )
            return "tls";
        if ( 8 == basetype )
            return "num";
        return "unknown";
    }

    const char * show_flags()
    {
        if ( 7 == flags )
            return "rwe";
        if ( 6 == flags )
            return "rw";
        if ( 5 == flags )
            return "rx";
        if ( 4 == flags )
            return "r";
        if ( 3 == flags )
            return "wx";
        if ( 2 == flags )
            return "w";
        if ( 1 == flags )
            return "x";

        return "";
    }
};

struct ElfProgramHeader32
{
    uint32_t type;
    uint32_t offset_in_image;
    uint32_t virtual_address;
    uint32_t physical_address;
    uint32_t file_size;
    uint32_t memory_size;
    uint32_t flags;
    uint32_t alignment;

    void swap_endianness()
    {
        type = swap_endian32( type );
        offset_in_image = swap_endian32( offset_in_image );
        virtual_address = swap_endian32( virtual_address );
        physical_address = swap_endian32( physical_address );
        file_size = swap_endian32( file_size );
        flags = swap_endian32( flags );
        memory_size = swap_endian32( memory_size );
        alignment = swap_endian32( alignment );
    } //swap_endianness

    const char * show_type() const
    {
        uint32_t basetype = ( type & 0xf );

        if ( 0 == basetype )
            return "unused";
        if ( 1 == basetype )
            return "load";
        if ( 2 == basetype )
            return "dynamic";
        if ( 3 == basetype )
            return "interp";
        if ( 4 == basetype )
            return "note";
        if ( 5 == basetype )
            return "shlib";
        if ( 6 == basetype )
            return "phdr";
        if ( 7 == basetype )
            return "tls";
        if ( 8 == basetype )
            return "num";
        return "unknown";
    }

    const char * show_flags()
    {
        if ( 7 == flags )
            return "rwe";
        if ( 6 == flags )
            return "rw";
        if ( 5 == flags )
            return "rx";
        if ( 4 == flags )
            return "r";
        if ( 3 == flags )
            return "wx";
        if ( 2 == flags )
            return "w";
        if ( 1 == flags )
            return "x";

        return "";
    }
};

struct ElfSectionHeader64
{
    uint32_t name_offset;
    uint32_t type;
    uint64_t flags;
    uint64_t address;
    uint64_t offset;
    uint64_t size;
    uint32_t link;
    uint32_t info;
    uint64_t address_alignment;
    uint64_t entry_size;

    void swap_endianness()
    {
        name_offset = swap_endian32( name_offset );
        type = swap_endian32( type );
        flags = swap_endian64( flags );
        address = swap_endian64( address );
        offset = swap_endian64( offset );
        size = swap_endian64( size );
        link = swap_endian32( link );
        info = swap_endian32( info );
        address_alignment = swap_endian64( address_alignment );
        entry_size = swap_endian64( entry_size );
    } //swap_endianness

    const char * show_type() const
    {
        uint32_t basetype = ( type & 0xf );

        if ( 0 == basetype )
            return "unused";
        if ( 1 == basetype )
            return "program data";
        if ( 2 == basetype )
            return "symbol table";
        if ( 3 == basetype )
            return "string table";
        if ( 4 == basetype )
            return "relocation entries with addends";
        if ( 5 == basetype )
            return "symbol hash table";
        if ( 6 == basetype )
            return "dynamic";
        if ( 7 == basetype )
            return "note";
        if ( 8 == basetype )
            return "nobits";
        if ( 9 == basetype )
            return "relocation entries without addends";
        if ( 10 == basetype )
            return "shlib";
        if ( 11 == basetype )
            return "dynsym";
        if ( 12 == basetype )
            return "num";
        if ( 14 == basetype )
            return "initialization functions";
        if ( 15 == basetype )
            return "termination functions";
        return "unknown";
    }

    const char * show_flags() const
    {
        static char ac[ 80 ];
        ac[0] = 0;

        if ( flags & 0x1 )
            strcat( ac, "write, " );
        if ( flags & 0x2 )
            strcat( ac, "alloc, " );
        if ( flags & 0x4 )
            strcat( ac, "executable, " );
        if ( flags & 0x10 )
            strcat( ac, "merge, " );
        if ( flags & 0x20 )
            strcat( ac, "asciz strings, " );
        return ac;
    }
};

struct ElfSectionHeader32
{
    uint32_t name_offset;
    uint32_t type;
    uint32_t flags;
    uint32_t address;
    uint32_t offset;
    uint32_t size;
    uint32_t link;
    uint32_t info;
    uint32_t address_alignment;
    uint32_t entry_size;

    void swap_endianness()
    {
        name_offset = swap_endian32( name_offset );
        type = swap_endian32( type );
        flags = swap_endian32( flags );
        address = swap_endian32( address );
        offset = swap_endian32( offset );
        size = swap_endian32( size );
        link = swap_endian32( link );
        info = swap_endian32( info );
        address_alignment = swap_endian32( address_alignment );
        entry_size = swap_endian32( entry_size );
    } //swap_endianness

    const char * show_type() const
    {
        uint32_t basetype = ( type & 0xf );

        if ( 0 == basetype )
            return "unused";
        if ( 1 == basetype )
            return "program data";
        if ( 2 == basetype )
            return "symbol table";
        if ( 3 == basetype )
            return "string table";
        if ( 4 == basetype )
            return "relocation entries with addends";
        if ( 5 == basetype )
            return "symbol hash table";
        if ( 6 == basetype )
            return "dynamic";
        if ( 7 == basetype )
            return "note";
        if ( 8 == basetype )
            return "nobits";
        if ( 9 == basetype )
            return "relocation entries without addends";
        if ( 10 == basetype )
            return "shlib";
        if ( 11 == basetype )
            return "dynsym";
        if ( 12 == basetype )
            return "num";
        if ( 14 == basetype )
            return "initialization functions";
        if ( 15 == basetype )
            return "termination functions";
        return "unknown";
    }

    const char * show_flags() const
    {
        static char ac[ 80 ];
        ac[0] = 0;

        if ( flags & 0x1 )
            strcat( ac, "write, " );
        if ( flags & 0x2 )
            strcat( ac, "alloc, " );
        if ( flags & 0x4 )
            strcat( ac, "executable, " );
        if ( flags & 0x10 )
            strcat( ac, "merge, " );
        if ( flags & 0x20 )
            strcat( ac, "asciz strings, " );
        return ac;
    }
};

#pragma pack(pop)

static void usage( char const * perror = 0 )
{
    g_consoleConfig.RestoreConsole( false );

    if ( 0 != perror )
        printf( "error: %s\n", perror );

    printf( "usage: %s <%s arguments> <executable> <app arguments>\n", APP_NAME, APP_NAME );
    printf( "  arguments:     -e     environment. semicolon-separated list of name=value pairs\n" );
#ifdef RVOS
    printf( "                 -g     (internal) generate rcvtable.txt then exit\n" );
#endif
    printf( "                 -h:X   # of meg for the heap (brk space). 0..1024 are valid. default is 40\n" );
    printf( "                 -i     if -t is set, also enables instruction tracing with symbols\n" );
#ifdef _WIN32
    printf( "                 -l     don't let Windows translate LF (10) to CR (13) / LF (10)\n" );
#endif
    printf( "                 -m:X   # of meg for mmap space. 0..1024 are valid. default is 40.\n" );
    printf( "                 -n     just show information about the elf executable; don't actually run it\n" );
    printf( "                 -p     shows performance information at app exit\n" );
    printf( "                 -s:X   # of KB for stack space. 1..1024 are valid. default is 128.\n" );
    printf( "                 -t     enable debug tracing to %s\n", LOGFILE_NAME );
    printf( "                 -v     used with -e shows verbose information (e.g. symbols)\n" );
#ifdef _WIN32
    printf( "                 -z     on Windows, don't add time zone to environment at startup\n" );
#endif
    printf( "  %s\n", build_string() );
    exit( 1 );
} //usage

#ifdef _WIN32

int map_win32_to_errno( DWORD win_error )
{
    switch (win_error)
    {
        case ERROR_SUCCESS:                 return 0;

        // File and Path errors
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:          return ENOENT;  // No such file/dir
        case ERROR_TOO_MANY_OPEN_FILES:     return EMFILE;  // Too many open files
        case ERROR_ACCESS_DENIED:
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:          return EACCES;  // Permission denied
        case ERROR_FILE_EXISTS:
        case ERROR_ALREADY_EXISTS:          return EEXIST;  // File exists (Error 17)
        case ERROR_DIR_NOT_EMPTY:           return ENOTEMPTY;

        // Resource and Memory errors
        case ERROR_OUTOFMEMORY:
        case ERROR_NOT_ENOUGH_MEMORY:       return ENOMEM;  // Out of memory
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL:        return ENOSPC;  // No space left

        // Argument and Handle errors
        case ERROR_INVALID_HANDLE:          return EBADF;   // Bad file descriptor
        case ERROR_INVALID_PARAMETER:
        case ERROR_INVALID_NAME:            return EINVAL;  // Invalid argument

        // Process/Thread errors
        case ERROR_BROKEN_PIPE:             return EPIPE;   // Broken pipe
        case ERROR_BUSY:                    return EBUSY;   // Resource busy
        case ERROR_NOT_SUPPORTED:           return ENOSYS;  // Function not implemented

        default:                            return EINVAL;  // Generic mapping
    }
} //map_win32_to_errno

#endif

static uint64_t rand64()
{
    uint64_t r = 0;

    for ( int i = 0; i < 7; i++ )
        r = ( r << 15 ) | ( rand() & 0x7FFF );

    return r;
} //rand64

static void backslash_to_slash( char * p )
{
    while ( *p )
    {
        if ( '\\' == *p )
            *p = '/';
        p++;
    }
} //backslash_to_slash

#ifdef __mc68000__
extern "C" bool _setbinarymode( bool binmode );
#endif

class SetBinaryMode
{
    int prevmodeout, prevmodeerr;
    bool modeset;

    public:
        SetBinaryMode( bool set ) : modeset( false ), prevmodeout( 0 ), prevmodeerr( 0 )
        {
            #if defined( _WIN32 )
                if ( set && !g_addCRBeforeLF )
                {
                    fflush( stdout );
                    fflush( stderr );
                    _flushall();
                    prevmodeout = _setmode( _fileno( stdout ), _O_BINARY ); // don't convert LF (10) to CR LF (13 10)
                    prevmodeerr = _setmode( _fileno( stderr ), _O_BINARY ); // don't convert LF (10) to CR LF (13 10)
                    modeset = true;
                }
            #endif

            #ifdef __mc68000__
                if ( set && !g_addCRBeforeLF )
                {
                    prevmodeout = _setbinarymode( true );
                    modeset = true;
                }
            #endif
        }

        ~SetBinaryMode()
        {
            #if defined( _WIN32 )
                if ( modeset )
                {
                    fflush( stdout );
                    fflush( stderr );
                    _flushall();
                    _setmode( _fileno( stdout ), prevmodeout ); // likely back in text mode
                    _setmode( _fileno( stderr ), prevmodeerr ); // likely back in text mode
                }
            #endif

            #ifdef __mc68000__
                if ( modeset )
                    _setbinarymode( prevmodeout );
            #endif
        }
};

/*
  what was their childhood trauma?
            DOS & Windows   Linux RISC-V64, AMD64, X32  Linux Arm32 & Arm64  macOS       Linux sparc  newlib 68000  Watcom      Manx CP/M
            -------------   --------------------------  -------------------  -----       -----------  ------------  ------      ---------
  0x0       O_RDONLY        O_RDONLY                    O_RDONLY             O_RDONLY    O_RDONLY     O_RDONLY      O_RDONLY    O_RDONLY
  0x1       O_WRONLY        O_WRONLY                    O_WRONLY             O_WRONLY    O_WRONLY     O_WRONLY      O_WRONLY    O_WRONLY
  0x2       O_RDRW          O_RDRW                      O_RDRW               O_RDRW      O_RDRW       O_RDRW        O_RDRW      O_RDRW
  0x8       O_APPEND                                                         O_APPEND    O_APPEND     O_APPEND
  0x10      O_RANDOM                                                         O_SHLOCK                 O_SHLOCK      O_APPEND
  0x20      O_SEQUENTIAL                                                     O_EXLOCK                 O_EXLOCK      O_CREAT
  0x40      O_TEMPORARY     O_CREAT                     O_CREAT                          O_ASYNC                    O_TRUNC
  0x80      O_NOINHERIT     O_EXCL                      O_EXCL                                                      O_NOINHERIT
  0x100     O_CREAT                                                                                                 O_TEXT      O_CREAT
  0x200     O_TRUNC         O_TRUNC                     O_TRUNC              O_CREAT     O_CREAT      O_CREAT       O_BINARY
  0x400     O_EXCL          O_APPEND                    O_APPEND             O_TRUNC     O_TRUNC      O_TRUNC       O_EXCL      O_EXCL
  0x800                                                                      O_EXCL      O_EXCL       O_EXCL                    O_APPEND
  0x2000                    O_ASYNC                     O_ASYNC              O_SYNC      O_SYNC       O_SYNC
  0x4000    O_TEXT          O_DIRECT                    O_DIRECTORY          O_NONBLOCK               O_NONBLOCK
  0x8000    O_BINARY
  0x10000                   O_DIRECTORY                 O_DIRECT                         O_DIRECTORY
  0x10100                   O_SYNC                      O_SYNC
  0x80000                                                                    O_DIRECT                 O_DIRECT
  0x100000                                                                   O_DIRECTORY O_DIRECT
  0x200000                                                                                            O_DIRECTORY
  0x2010000                                                                              O_TMPFILE
*/

enum em_platform { dos_win = 0, linux_rv64_amd64_x32, linux_arm, macos, linux_sparc, newlib_68k };
enum open_flags { o_append = 0, o_creat, o_trunc, o_excl, o_direct, o_directory, o_async, o_sync };

static const int flagmap[ 6 ][ 8 ] =
{
    //0          1         2         3        4          5            6        7
    //O_APPEND   O_CREAT   O_TRUNC   O_EXCL   O_DIRECT   O_DIRECTORY  O_ASYNC  O_SYNC
    { 0x8,       0x100,    0x200,    0x400,   0,         0,           0,       0 },                  // DOS + Windows
    { 0x400,     0x40,     0x200,    0x80,    0x4000,    0x10000,     0x2000,  0x10100 },            // Linux on RISC-V64, AMD64, X32
    { 0x400,     0x40,     0x200,    0x80,    0x10000,   0x4000,      0x2000,  0x10100 },            // Linux on ARM32 and ARM64
    { 0x8,       0x200,    0x400,    0x800,   0x80000,   0x100000,    0,       0x2000 },             // macOS
    { 0x8,       0x200,    0x400,    0x800,   0x100000,  0x10000,     0x40,    0x2000 },             // Linux on Sparc
    { 0x8,       0x200,    0x400,    0x800,   0x80000,   0x200000,    0,       0x2000 }              // Newlib on 68000
};

em_platform build_target_platform()
{
    #if defined( _WIN32 )
        return dos_win;
    #elif defined( sparc )
        return linux_sparc;
    #elif defined( __APPLE__ )
        return macos;
    #elif defined( __mc68000__ )
        return newlib_68k;
    #elif defined( __riscv ) || defined( __amd64__ ) || defined( __i386__ )
        return linux_rv64_amd64_x32;
    #elif defined( __aarch64__ ) || defined ( __ARM_32BIT_STATE )
        return linux_arm;
    #else
        #error what platform is this build targeting?
    #endif
} //build_target_platform

em_platform emulated_app_platform()
{
    #if defined( RVOS ) || defined( X64OS ) || defined( X32OS )
        return linux_rv64_amd64_x32;
    #elif defined( SPARCOS )
        return linux_sparc;
    #elif defined( M68 )
        return newlib_68k;
    #elif defined( ARMOS )
        return linux_arm;
    #else
        #error what emulator are you building?
    #endif
} //emulated_app_platform

bool is_o_directory_set( int f )
{
    em_platform p = emulated_app_platform();
    int flagval = flagmap[ p ][ o_directory ];
    bool result = ( flagval && ( ( flagval & f ) == flagval ) );
    tracer.Trace( "  is_o_directory_set f %#x, platform %#x, flagval %#x, result %d\n", f, p, flagval, result );
    return result;
} //is_o_directory_set

bool is_o_creat_set( int f )
{
    em_platform p = emulated_app_platform();
    int flagval = flagmap[ p ][ o_creat ];
    bool result = ( flagval && ( ( flagval & f ) == flagval ) );
    tracer.Trace( "  is_o_creat_set f %#x, platform %#x, flagval %#x, result %d\n", f, p, flagval, result );
    return result;
} //is_o_creat_set

int translate_open_flags( int f )
{
    // ignored: O_RANDOM, O_SEQUENTIAL, O_TEMPORARY, O_NOINHERIT, O_SHLOCK, O_EXLOCK, O_NONBLOCK, O_TMPFILE, O_NOINHERIT

    int result = ( f & 3 ); // O_RDONLY, O_WRONLY, and O_RDRW are consistent across platforms!

    #if defined( _WIN32 ) // other platforms always open files in binary mode
        result |= O_BINARY;
    #endif

    em_platform pto = build_target_platform();
    em_platform pfrom = emulated_app_platform();

    for ( uint32_t i = 0; i < _countof( flagmap[ 0 ] ); i++ )
    {
        int fromflag = flagmap[ pfrom ][ i ];
        if ( fromflag && ( ( f & fromflag ) == fromflag ) )
            result |= flagmap[ pto ][ i ];
    }

    tracer.Trace( "  converted open flags from platform %u to platform %u, flags %#x to %#x\n", pfrom, pto, f, result );
    return result;
} //translate_open_flags

#ifdef _WIN32

int windows_open( const char * path, int flags, int mode )
{
    int descriptor = _open( path, flags, mode );
    if ( descriptor < 0 )
        return descriptor;

    HANDLE original = (HANDLE) _get_osfhandle( descriptor );
    if ( FILE_TYPE_DISK != GetFileType( original ) )
        return descriptor;

    DWORD access = ( flags & O_RDWR ) ? GENERIC_READ | GENERIC_WRITE :
                   ( flags & O_WRONLY ) ? GENERIC_WRITE : GENERIC_READ;
    // The CRT opens without FILE_SHARE_DELETE. Reopen the same file with
    // POSIX-compatible sharing so Fortran can unlink it before closing it.
    HANDLE shared = ReOpenFile( original, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0 );
    if ( INVALID_HANDLE_VALUE == shared )
        return descriptor;

    _close( descriptor );
    descriptor = _open_osfhandle( (intptr_t) shared, flags & ( O_APPEND | O_RDWR | O_WRONLY | O_BINARY | O_TEXT | O_NOINHERIT ) );
    if ( descriptor < 0 )
        CloseHandle( shared );
    return descriptor;
} //windows_open

char * windows_realpath( const char * src, char * dst )
{
    if ( 0 != _fullpath( dst, src, EMULATOR_MAX_PATH ) )
    {
        tracer.Trace( "    resolved path = '%s'\n", dst );
        int len = (int) strlen( dst );
        assert( ':' == dst[ 1 ] );
        len -= 2;
        memmove( dst, dst + 2, len + 1 );
        backslash_to_slash( dst );
        tracer.Trace( "    final resolved path = '%s'\n", dst );
        return dst;
    }

    return 0;
} //windows_realpath

size_t WinWrite( int descriptor, uint8_t * p, int count )
{
    // When in text mode, Windows converts 10 to 13 10 (CR + LF). In binary mode, it doesn't.
    // When in text mode, Windows handles UTF-8 characters properly. In binary mode, it doesn't.
    // We don't want it to add the CR here because well-behaved DOS and CP/M apps will already have done that and Linux and Apple I apps don't need it.
    // We can't stay in Binary mode because UTF-8 characters require Text mode to work and update the screen properly for apps like the
    // NTVDM DOS emulator.
    // So stay in Text mode for UTF-8 characters to work but flip to Binary mode just for the LF characters. I see SQLite does something similar.

    size_t written = 0;
    int start = 0;
    int towrite = 0;

    for ( int i = 0; i < count; i++ )
    {
        if ( 10 == p[ i ] )
        {
            if ( 0 != towrite )
                written += write( descriptor, & p[ start ], towrite );

            SetBinaryMode binmode( true );
            written += write( descriptor, & p[ i ], 1 );
            towrite = 0;
            start = i + 1;
        }
        else
            towrite++;
    }
    if ( 0 != towrite )
        written += write( descriptor, & p[ start ], towrite );
    return written;
} //WinWrite

static void slash_to_backslash( char * p )
{
    while ( *p )
    {
        if ( '/' == *p )
            *p = '\\';
        p++;
    }
} //slash_to_backslash

static uint32_t epoch_days( uint16_t y, uint16_t m, uint16_t d ) // taken from https://blog.reverberate.org/2020/05/12/optimizing-date-algorithms.html
{
    const uint32_t year_base = 4800;    /* Before min year, multiple of 400. */
    const uint32_t m_adj = m - 3;       /* March-based month. */
    const uint32_t carry = m_adj > m ? 1 : 0;
    const uint32_t adjust = carry ? 12 : 0;
    const uint32_t y_adj = y + year_base - carry;
    const uint32_t month_days = ((m_adj + adjust) * 62719 + 769) / 2048;
    const uint32_t leap_days = y_adj / 4 - y_adj / 100 + y_adj / 400;
    return y_adj * 365 + leap_days + month_days + (d - 1) - 2472632;
} //epoch_days

static uint64_t SystemTime_to_esecs( SYSTEMTIME & st )
{
    // takes a Windows system time and returns linux epoch seconds
    uint32_t edays = epoch_days( st. wYear, st.wMonth, st.wDay );
    uint32_t secs = ( st.wHour * 3600 ) + ( st.wMinute * 60 ) + st.wSecond;
    return ( edays * 24ull * 3600ull ) + secs;
} //SystemTime_to_esecs

static bool is_dir_symbolic_link( const char * path )
{
    WIN32_FIND_DATAA findData;
    HANDLE hFind = FindFirstFileA(path, &findData);
    if ( INVALID_HANDLE_VALUE == hFind )
        return false;

    FindClose( hFind );

    return ( IO_REPARSE_TAG_SYMLINK == findData.dwReserved0 );
} //is_dir_symbolic_link

static int fill_pstat_windows( int descriptor, struct stat_linux_syscall * pstat, const char * path )
{
    char ac[ EMULATOR_MAX_PATH ];
    if ( 0 != path )
    {
        strcpy( ac, path );
        slash_to_backslash( ac );
    }
    else
        ac[ 0 ] = 0;

    memset( pstat, 0, sizeof( struct stat_linux_syscall ) );

    // default values, most of which are lies

    pstat->st_ino = 3;
    pstat->st_nlink = 1;
    pstat->st_uid = 1000;
    pstat->st_gid = 5;
    pstat->st_rdev = 1024;
    pstat->st_size = 0;
    pstat->st_blksize = 0x400;

    if ( descriptor >= 0 && descriptor <= 2 ) // stdin / stdout / stderr
    {
        if ( isatty( descriptor ) )
        {
            pstat->st_mode = S_IFCHR;
            pstat->st_rdev = 0x8800;
        }
        else
        {
            pstat->st_mode = S_IFREG;
            pstat->st_rdev = 4096;
        }
    }
    else if ( findFirstDescriptor == descriptor )
    {
        pstat->st_mode = S_IFDIR;
        pstat->st_rdev = 4096;
    }
    else if ( timebaseFrequencyDescriptor == descriptor )
    {
        pstat->st_mode = S_IFREG;
        pstat->st_rdev = 4096;
    }
    else if ( osreleaseDescriptor == descriptor )
    {
        pstat->st_mode = S_IFREG;
        pstat->st_rdev = 4096;
    }
    else
    {
        WIN32_FILE_ATTRIBUTE_DATA data = {0};
        BOOL ok = FALSE;
        if ( ac[ 0 ] )
        {
            ok = GetFileAttributesExA( ac, GetFileExInfoStandard, & data );
            tracer.Trace( "  result of GetFileAttributesEx on '%s': %d\n", ac, ok );
        }

        if ( !ok && ( descriptor < 0 ) )
        {
            errno = 2; // not found;
            return -1;
        }

        if ( ok )
        {
            if ( data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY )
            {
                if ( ( data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ) && is_dir_symbolic_link( ac ) )
                    pstat->st_mode = 0xa000; // S_IFLNK;
                else
                    pstat->st_mode = S_IFDIR;
            }
            else
                pstat->st_mode = S_IFREG;

            // in spirit: st_mtim = data.ftLastWriteTime;

            SYSTEMTIME st = {0};
            FileTimeToSystemTime( &data.ftLastWriteTime, &st );
            pstat->st_mtim.tv_sec = SystemTime_to_esecs( st );
        }

        pstat->st_rdev = 4096;

        if ( !ok && ( descriptor > 0 ) )
        {
            struct _stat64 statbuf;
            int result = _fstat64( descriptor, &statbuf );
            if ( 0 == result )
            {
                pstat->st_mtim.tv_sec = statbuf.st_mtime;
                data.nFileSizeLow = (uint32_t) statbuf.st_size;
                data.nFileSizeHigh = (uint32_t) ( (uint64_t) statbuf.st_size >> 32 );
                pstat->st_mode = statbuf.st_mode;
            }
            else
                return -1;
        }

        pstat->st_size = ( (uint64_t) data.nFileSizeHigh << 32 ) | data.nFileSizeLow;
    }

    pstat->st_mode |= 0x1ff;
    return 0;
} //fill_pstat_windows

// taken from gnu's time.h.

#define CLOCK_REALTIME             0
#define CLOCK_MONOTONIC            1
#define CLOCK_PROCESS_CPUTIME_ID   2
#define CLOCK_THREAD_CPUTIME_ID    3
#define CLOCK_MONOTONIC_RAW        4

#ifndef CLOCK_REALTIME_COARSE // mingw64's pthread_time.h defines this as 4 because standards
    #define CLOCK_REALTIME_COARSE      5
#endif

#define CLOCK_MONOTONIC_COARSE     6

static const char * clockids[] =
{
    "realtime",
    "monotonic",
    "process_cputime_id",
    "thread_cputime_id",
    "monotonic_raw",
    "realtime_coarse",
    "monotonic_coarse",
};

typedef int clockid_t;

static const char * get_clockid( clockid_t clockid )
{
    if ( clockid >= 0 && clockid < _countof( clockids ) )
        return clockids[ clockid ];
    return "unknown";
} //get_clockid

high_resolution_clock::time_point g_tAppStart;

static int msc_clock_gettime( clockid_t clockid, struct timespec_syscall * tv )
{
    tracer.Trace( "  msc_clock_gettime, clockid %d == %s\n", clockid, get_clockid( clockid ) );
    uint64_t diff = 0;

    if ( CLOCK_REALTIME == clockid || CLOCK_REALTIME_COARSE == clockid )
    {
        system_clock::duration d = system_clock::now().time_since_epoch();
        diff = duration_cast<nanoseconds>( d ).count();
    }
    else if ( CLOCK_MONOTONIC == clockid || CLOCK_MONOTONIC_COARSE == clockid || CLOCK_MONOTONIC_RAW == clockid ||
              CLOCK_PROCESS_CPUTIME_ID == clockid || CLOCK_THREAD_CPUTIME_ID == clockid )
    {
        high_resolution_clock::time_point tNow = high_resolution_clock::now();
        diff = duration_cast<std::chrono::nanoseconds>( tNow - g_tAppStart ).count();
    }

    else
    {
        errno = EINVAL;
        return -1;
    }

    tv->tv_sec = diff / 1000000000ULL;
    tv->tv_nsec = diff % 1000000000ULL;

    return 0;
} //msc_clock_gettime

#endif

#ifdef __mc68000__
extern "C" long syscall( long number, ... );
#endif

static int read_guest_clock( int id, timespec_syscall & value )
{
#ifdef _WIN32
    return msc_clock_gettime( id, &value );
#elif defined( __mc68000__ )
    // The Newlib clock_gettime shim always asks for realtime. Preserve the
    // requested clock ID and both 64-bit fields when running nested instead.
    return (int) syscall( SYS_clock_gettime, id, &value );
#else
#ifdef __APPLE__
    // Guest IDs are Linux values, independent of the host clock constants.
    clockid_t host_id;
    switch ( id )
    {
        case 0: case 5: host_id = CLOCK_REALTIME; break;
        case 1: case 6: host_id = CLOCK_UPTIME_RAW; break;
        case 2: host_id = CLOCK_PROCESS_CPUTIME_ID; break;
        case 3: host_id = CLOCK_THREAD_CPUTIME_ID; break;
        case 4: host_id = CLOCK_UPTIME_RAW; break;
        case 7: host_id = CLOCK_MONOTONIC; break; // Linux CLOCK_BOOTTIME includes suspend.
        default: errno = EINVAL; return -1;
    }
#else
    clockid_t host_id = id;
#endif
    struct timespec ts;
    if ( clock_gettime( host_id, &ts ) != 0 )
        return -1;
    value.tv_sec = ts.tv_sec;
    value.tv_nsec = ts.tv_nsec;
    return 0;
#endif
} //read_guest_clock

/*
    lflag        linux   macos
    -----        -----   -----
        icanon   0x2     0x100
        echonl   0x40    0x10
        echok    0x20    0x4
        echoke   0x800   0x1
        echoe    0x10    0x2
        echo     0x8     0x8
        extproc  0x10000 0x800
        echoprt  0x400   0x20
        econl    0x40    0x10
        isig     0x1     0x800
        iexten   0x8000  0x400
        echoctl  0x200   0x40
        tostop   0x100   0x400000

    oflag        linux   macos
    -----        -----   -----
        opost    0x1     0x1
        onlcr    0x4     0x2
        onrnl    0x8     0x10
        onocr    0x10    0x20
        onlret   0x20    0x40

    cflag        linux       macos
    -----        -----       -----
        cs5      0           0
        cs6      0x10        0x100
        cs7      0x20        0x200
        csize    0x30        0x300
        cstopb   0x40        0x400
        cread    0x80        0x800
        parenb   0x100       0x1000
        cs8      0x30        0x300
        hupcl    0x400       0x4000
        clocal   0x800       0x8000
        parodd   0x200       0x2000
        cmspar   0x40000000  n/a
        crtscts  0x80000000  0x30000

    c_cc            sparc   linux   macos
    ----            -----   -----   -----
        vmin        0x4     0x6     0x10
        vtime       0x5     0x5     0x11
        vintr       0       0       0x8
        vquit       0x1     0x1     0x9
        verase      0x2     0x2     0x3
        vkill       0x3     0x3     0x5
        veof        0x4     0x4     0x0
        vswtc       0x7     0x7     n/a
        vstart      0x8     0x8     0xc
        vstop       0x9     0x9     0xd
        vsusp       0xa     0xa     0xa
        veol        0x5     0xb     0x1
        veol2       0x6     0x10    0x2
        vreprint    0xc     0xc     0x6
        vwerase     0xe     0xe     0x4
        vlnext      0xf     0xf     0xe
        vdiscard    0xd     0xd     0xf
        vstatus     n/a     n/a     0x12

    AT_                      linux       macos
    ---                      -----       -----
        AT_REMOVEDIR         0x200       0x80
        AT_SYMLINK_NOFOLLOW  0x100       0x20
        AT_SYMLINK_FOLLOW    0x400       0x40
        AT_FDCWD             0xffffff9c  0xfffffffe
*/

#ifdef SPARCOS

void map_c_cc_sparc_to_linux( uint8_t * pcc )
{
    uint8_t from[ local_KERNEL_NCCS ];
    memcpy( &from, pcc, sizeof( from ) );

    // on sparc vmin and veof are both 4. vtime and veol are both 5. I don't know why.
    pcc[ 0 ] = from[ 0 ];
    pcc[ 1 ] = from[ 1 ];
    pcc[ 2 ] = from[ 2 ];
    pcc[ 3 ] = from[ 3 ];
    pcc[ 4 ] = from[ 4 ]; // veof
    pcc[ 5 ] = from[ 5 ]; // vtime
    pcc[ 6 ] = from[ 4 ]; // vmin
    pcc[ 7 ] = from[ 7 ];
    pcc[ 8 ] = from[ 8 ];
    pcc[ 9 ] = from[ 9 ];
    pcc[ 0xa ] = from[ 0xa ];
    pcc[ 0xb ] = from[ 5 ]; // veol
    pcc[ 0xc ] = from[ 0xc ];
    pcc[ 0xd ] = from[ 0xd ];
    pcc[ 0xe ] = from[ 0xe ];
    pcc[ 0xf ] = from[ 0xf ];
    pcc[ 0x10 ] = from[ 6 ]; // veol2
} //map_c_cc_sparc_to_linux

void map_c_cc_linux_to_sparc( uint8_t * pcc )
{
    uint8_t from[ local_KERNEL_NCCS ];
    memcpy( &from, pcc, sizeof( from ) );

    pcc[ 0 ] = from[ 0 ];
    pcc[ 1 ] = from[ 1 ];
    pcc[ 2 ] = from[ 2 ];
    pcc[ 3 ] = from[ 3 ];
    pcc[ 4 ] = from[ 6 ]; // vmin
    pcc[ 5 ] = from[ 5 ]; // vtime
    pcc[ 7 ] = from[ 7 ];
    pcc[ 8 ] = from[ 8 ];
    pcc[ 9 ] = from[ 9 ];
    pcc[ 0xa ] = from[ 0xa ];
    pcc[ 0xc ] = from[ 0xc ];
    pcc[ 0xd ] = from[ 0xd ];
    pcc[ 0xe ] = from[ 0xe ];
    pcc[ 0xf ] = from[ 0xf ];
    pcc[ 6 ] = from[ 0x10 ]; // veol2
} //map_c_cc_linux_to_sparc

#endif // SPARCOS

#ifdef __APPLE__

void map_c_cc_linux_to_macos( uint8_t * pcc )
{
    uint8_t from[ local_KERNEL_NCCS ];
    memcpy( &from, pcc, sizeof( from ) );

    pcc[ 0 ] = from[ 4 ]; // veof
    pcc[ 1 ] = from[ 0xb ]; // veol
    pcc[ 2 ] = from[ 0x10 ]; // veol2
    pcc[ 3 ] = from[ 2 ]; // verase
    pcc[ 4 ] = from[ 0xe ]; // vwerase
    pcc[ 5 ] = from[ 3 ]; // vkill
    pcc[ 6 ] = from[ 0xc ]; // vreprint
    pcc[ 7 ] = 0; // undefined on macOS?
    pcc[ 8 ] = from[ 0 ]; // vintr
    pcc[ 9 ] = from[ 1 ]; // vquit
    pcc[ 0xa ] = from[ 0xa ]; // vsusp
    pcc[ 0xb ] = 0; // undefined on macOS?
    pcc[ 0xc ] = from[ 8 ]; // vstart
    pcc[ 0xd ] = from[ 9 ]; // vstop
    pcc[ 0xe ] = from[ 0xf ]; // vlnext
    pcc[ 0xf ] = from[ 0xd ]; // vdiscard
    pcc[ 0x10 ] = from[ 6 ]; // veol2
    pcc[ 0x11 ] = from[ 5 ]; // vtime
    pcc[ 0x12 ] = 0; // vstatus undefined on linux?
} //map_c_cc_linux_to_macos

void map_c_cc_macos_to_linux( uint8_t * pcc )
{
    uint8_t from[ local_KERNEL_NCCS ];
    memcpy( &from, pcc, sizeof( from ) );

    pcc[ 4 ] = from[ 0 ]; // veof
    pcc[ 0xb ] = from[ 1 ]; // veol
    pcc[ 0x10 ] = from[ 2 ]; // veol2
    pcc[ 2 ] = from[ 3 ]; // verase
    pcc[ 0xe ] = from[ 4 ]; // vwerase
    pcc[ 3 ] = from[ 5 ]; // vkill
    pcc[ 0xc ] = from[ 6 ]; // vreprint
    pcc[ 0 ] = from[ 8 ]; // vintr
    pcc[ 1 ] = from[ 9 ]; // vquit
    pcc[ 0xa ] = from[ 0xa ]; // vsusp
    pcc[ 8 ] = from[ 0xc ]; // vstart
    pcc[ 8 ] = from[ 0xd ]; // vstop
    pcc[ 0xf ] = from[ 0xe ]; // vlnext
    pcc[ 0xd ] = from[ 0xf ]; // vdiscard
    pcc[ 6 ] = from[ 0x10 ]; // veol2
    pcc[ 5 ] = from[ 0x11 ]; // vtime
} //map_c_cc_macos_to_linux

// For each of these flag fields o/i/l/c this code translates the subset of the values actually used in the apps
// I validated. There are certainly other cases that are still broken (though many aren't implemented in MacOS,
// so translating them wouldn't have any impact). If anyone understands the historical reasons for the differences
// in these flags I'd love to hear about it. Why did coders knowngly pick different constant values?

static tcflag_t map_termios_oflag_linux_to_macos( tcflag_t f )
{
    tcflag_t r = 0;
    if ( f & 1 ) // OPOST is the same bit
        r |= 1;
    if ( f & 4 ) // ONLCR
        r |= 2;
    if ( f & 8 ) // OCRNL
        r |= 0x10;
    if ( f & 0x10 ) // ONOCR
        r |= 0x20;
    if ( f & 0x20 ) // ONLRET
        r |= 0x40;

    return r;
} //map_termios_oflag_linux_to_macos

static tcflag_t map_termios_oflag_macos_to_linux( tcflag_t f )
{
    tcflag_t r = 0;
    if ( f & 1 ) // OPOST is the same bit for both
        r |= 1;
    if ( f & 2 ) // ONLCR
        r |= 4;
    if ( f & 0x10 ) // OCRNL
        r |= 8;
    if ( f & 0x20 ) // ONOCR
        r |= 0x10;
    if ( f & 0x40 ) // ONLRET
        r |= 0x20;

    return r;
} //map_termios_oflag_linux_to_macos

static tcflag_t map_termios_iflag_linux_to_macos( tcflag_t f )
{
    tcflag_t r = f;

    if ( f & 0x400 ) // IXON
    {
        r &= ~ 0x400;
        r |= 0x200;
    }
    else if ( f & 0x1000 ) // IXOFF
    {
        r &= ~ 0x1000;
        r |= 0x400;
    }

    return r;
} //map_termios_oflag_linux_to_macos

static tcflag_t map_termios_iflag_macos_to_linux( tcflag_t f )
{
    tcflag_t r = f;

    if ( f & 0x200 ) // IXON
    {
        r &= ~ 0x200;
        r |= 0x400;
    }
    else if ( f & 0x400 ) // IXOFF
    {
        r &= ~ 0x400;
        r |= 0x1000;
    }

    return r;
} //map_termios_oflag_linux_to_macos

static tcflag_t map_termios_lflag_linux_to_macos( tcflag_t f )
{
    tcflag_t r = 0;
    if ( f & 2 ) // ICANON
        r |= 0x100;
    if ( f & 0x40 ) // ECHONL
        r |= 0x10;
    if ( f & 0x20 ) // ECHOK
        r |= 4;
    if ( f & 0x800 ) // ECHOKE
        r |= 1;
    if ( f & 0x10 ) // ECHOE
        r |= 2;
    if ( f & 8 ) // ECHO
        r |= 8;
    if ( f & 0x10000 ) // EXTPROC
        r |= 0x800;
    if ( f & 0x400 ) // ECHOPRT
        r |= 0x20;
    if ( f & 0x40 ) // ECONL
        r |= 0x10;
    if ( f & 1 ) // ISIG
        r |= 0x800;
    if ( f & 0x8000 ) // IEXTEN
        r |= 0x400;
    if ( f & 0x200 ) // ECHOCTL
        r |= 0x40;
    if ( f & 0x100 ) // TOSTOP
        r |= 0x400000;

    return r;
} //map_termios_lflag_linux_to_macos

static tcflag_t map_termios_lflag_macos_to_linux( tcflag_t f )
{
    tcflag_t r = 0;
    if ( f & 0x100 ) // ICANON
        r |= 2;
    if ( f & 0x10 ) // ECHONL
        r |= 0x40;
    if ( f & 4 ) // ECHOK
        r |= 0x20;
    if ( f & 1 ) // ECHOKE
        r |= 0x800;
    if ( f & 2 ) // ECHOE
        r |= 0x10;
    if ( f & 8 ) // ECHO
        r |= 8;
    if ( f & 0x800 ) // EXTPROC
        r |= 0x10000;
    if ( f & 0x20 ) // ECHOPRT
        r |= 0x400;
    if ( f & 0x10 ) // ECONL
        r |= 0x40;
    if ( f & 0x800 ) // ISIG
        r |= 1;
    if ( f & 0x400 ) // IEXTEN
        r |= 0x8000;
    if ( f & 0x40 ) // ECHOCTL
        r |= 0x200;
    if ( f & 0x400000 ) // TOSTOP
        r |= 0x100;

    return r;
} //map_termios_lflag_linux_to_macos

static tcflag_t map_termios_cflag_linux_to_macos( tcflag_t f )
{
    tcflag_t r = 0; // CS5 is 0
    if ( f & 0x10 ) // CS6
        r |= 0x100;
    if ( f & 0x20 ) // CS7
        r |= 0x200;
    if ( f & 0x30 ) // CSIZE and CS8
        r |= 0x300;
    if ( f & 0x40 ) // CSTOPB
        r |= 0x400;
    if ( f & 0x80 ) // CREAD
        r |= 0x800;
    if ( f & 0x100 ) // PARENB
        r |= 0x1000;
    if ( f & 0x400 ) // HUPCL
        r |= 0x4000;
    if ( f & 0x800 ) // CLOCAL
        r |= 0x8000;
    if ( f & 0x200 ) // PARODD
        r |= 0x2000;
    if ( f & 0x80000000 ) // CRTSCTS
        r |= 0x30000;

    // CMSPAR not on macOS

    return r;
} //map_termios_cflag_linux_to_macos

static tcflag_t map_termios_cflag_macos_to_linux( tcflag_t f )
{
    tcflag_t r = 0;
    if ( f & 0x100 ) // CS6
        r |= 0x10;
    if ( f & 0x200 ) // CS7
        r |= 0x20;
    if ( f & 0x300 ) // CSIZE and CS8
        r |= 0x30;
    if ( f & 0x400 ) // CSTOPB
        r |= 0x40;
    if ( f & 0x800 ) // CREAD
        r |= 0x80;
    if ( f & 0x1000 ) // PARENB
        r |= 0x100;
    if ( f & 0x4000 ) // HUPCL
        r |= 0x400;
    if ( f & 0x8000 ) // CLOCAL
        r |= 0x800;
    if ( f & 0x2000 ) // PARODD
        r |= 0x200;
    if ( f & 0x30000 ) // CRTSCTS
        r |= 0x80000000;

    // CMSPAR not on macOS

    return r;
} //map_termios_cflag_linux_to_macos

#endif //__APPLE__

int initialize_local_kernel_termios( struct local_kernel_termios * pt, int fd )
{
    if ( !isatty( fd ) )
        return -1;

    #ifdef _WIN32
            memset( pt, 0, sizeof( *pt ) );
            pt->c_iflag = linux_ICRNL | linux_IXON;
            pt->c_oflag = linux_OPOST | linux_ONLCR;
            pt->c_cflag = linux_B38400 | linux_CS8 | linux_CREAD;
            pt->c_lflag = linux_ISIG | linux_CANON | linux_ECHO | linux_ECHOE | linux_ECHOK | linux_ECHOCTL | linux_ECHOKE;

            #if defined( X32OS ) || defined( SPARCOS )  // older ISAs including x86 and sparc have c_line. modern ISAs don't
                pt->c_line = 0;
            #endif

            pt->c_cc[linux_VINTR]    = 0x03; // ^C
            pt->c_cc[linux_VQUIT]    = 0x1c; //
            pt->c_cc[linux_VERASE]   = 0x7f; // DEL
            pt->c_cc[linux_VKILL]    = 0x15; // ^U
            pt->c_cc[linux_VEOF]     = 0x04; // ^D
            pt->c_cc[linux_VTIME]    = 0;    // No inter-character timer
            pt->c_cc[linux_VMIN]     = 1;    // Minimum characters for non-canonical read
            pt->c_cc[linux_VSWTC]    = 0;
            pt->c_cc[linux_VSTART]   = 0x11; // ^Q
            pt->c_cc[linux_VSTOP]    = 0x13; // ^S
            pt->c_cc[linux_VSUSP]    = 0x1a; // ^Z
            pt->c_cc[linux_VEOL]     = 0;
            pt->c_cc[linux_VREPRINT] = 0x12; // ^R
            pt->c_cc[linux_VDISCARD] = 0x0f; // ^O
            pt->c_cc[linux_VWERASE]  = 0x17; // ^W
            pt->c_cc[linux_VLNEXT]   = 0x16; // ^V
            pt->c_cc[linux_VEOL2]    = 0;
    #else
        struct termios val;
        int result = tcgetattr( fd, &val );
        if ( -1 == result )
            return result;

        tracer.Trace( "  initialize_local_kernel_termios iflag %#x, oflag %#x, cflag %#x, lflag %#x\n", val.c_iflag, val.c_oflag, val.c_cflag, val.c_lflag );
        memcpy( & pt->c_cc, & val.c_cc, get_min( sizeof( pt->c_cc ), sizeof( val.c_cc ) ) );

        pt->c_iflag = val.c_iflag;
        pt->c_oflag = val.c_oflag;
        pt->c_cflag = val.c_cflag;
        pt->c_lflag = val.c_lflag;

        #ifdef __APPLE__
            pt->c_iflag = map_termios_iflag_macos_to_linux( pt->c_iflag );
            pt->c_oflag = map_termios_oflag_macos_to_linux( pt->c_oflag );
            pt->c_cflag = map_termios_cflag_macos_to_linux( pt->c_cflag );
            pt->c_lflag = map_termios_lflag_macos_to_linux( pt->c_lflag );
            tracer.Trace( "  mac translated iflag %#x, oflag %#x, cflag %#x, lflag %#x\n", pt->c_iflag, pt->c_oflag, pt->c_cflag, pt->c_lflag );
            map_c_cc_macos_to_linux( pt->c_cc );
        #endif //__APPLE__

        #if ( ( defined( X32OS ) || defined( SPARCOS ) ) && ( defined( __i386__ ) || defined( sparc ) ) )  // older ISAs including x86 and sparc have c_line. modern ISAs don't
            pt->c_line = val.c_line;
        #endif
    #endif

    return 0;
} //initialize_local_kernel_termios

struct SysCall
{
    const char * name;
    uint32_t id;
};

static const SysCall syscalls[] =
{
    { "SYS_getcwd", SYS_getcwd },
    { "SYS_fcntl", SYS_fcntl },
    { "SYS_ioctl", SYS_ioctl },
    { "SYS_mkdirat", SYS_mkdirat },
    { "SYS_unlinkat", SYS_unlinkat },
    { "SYS_renameat", SYS_renameat },
    { "SYS_faccessat", SYS_faccessat },
    { "SYS_chdir", SYS_chdir },
    { "SYS_openat", SYS_openat },
    { "SYS_close", SYS_close },
    { "SYS_pipe2", SYS_pipe2 },
    { "SYS_getdents64", SYS_getdents64 },
    { "SYS_lseek", SYS_lseek },
    { "SYS_read", SYS_read },
    { "SYS_write", SYS_write },
    { "SYS_writev", SYS_writev },
    { "SYS_pselect6", SYS_pselect6 },
    { "SYS_ppoll_time32", SYS_ppoll_time32 },
    { "SYS_readlinkat", SYS_readlinkat },
    { "SYS_newfstatat", SYS_newfstatat },
    { "SYS_newfstat", SYS_newfstat },
    { "SYS_fsync", SYS_fsync },
    { "SYS_fdatasync", SYS_fdatasync },
    { "SYS_rmdir", SYS_rmdir },
    { "SYS_exit", SYS_exit },
    { "SYS_exit_group", SYS_exit_group },
    { "SYS_set_tid_address", SYS_set_tid_address },
    { "SYS_futex", SYS_futex },
    { "SYS_set_robust_list", SYS_set_robust_list },
    { "SYS_nanosleep", SYS_nanosleep },
    { "SYS_clock_gettime", SYS_clock_gettime },
    { "SYS_clock_nanosleep", SYS_clock_nanosleep },
    { "SYS_sched_setaffinity", SYS_sched_setaffinity },
    { "SYS_sched_getaffinity", SYS_sched_getaffinity },
    { "SYS_sched_yield", SYS_sched_yield },
    { "SYS_tgkill", SYS_tgkill },
    { "SYS_signalstack", SYS_signalstack },
    { "SYS_sigaction", SYS_sigaction },
    { "SYS_rt_sigprocmask", SYS_rt_sigprocmask },
    { "SYS_times", SYS_times },
    { "SYS_uname", SYS_uname },
    { "SYS_getrlimit", SYS_getrlimit },
    { "SYS_getrusage", SYS_getrusage },
    { "SYS_prctl", SYS_prctl },
    { "SYS_gettimeofday", SYS_gettimeofday },
    { "SYS_getpid", SYS_getpid },
    { "SYS_getuid", SYS_getuid },
    { "SYS_geteuid", SYS_geteuid },
    { "SYS_getgid", SYS_getgid },
    { "SYS_getegid", SYS_getegid },
    { "SYS_gettid", SYS_gettid },
    { "SYS_sysinfo", SYS_sysinfo },
    { "SYS_execve", SYS_execve },
    { "SYS_brk", SYS_brk },
    { "SYS_munmap", SYS_munmap },
    { "SYS_mremap", SYS_mremap },
    { "SYS_clone", SYS_clone },
    { "SYS_mmap", SYS_mmap },
    { "SYS_mprotect", SYS_mprotect },
    { "SYS_madvise", SYS_madvise },
    { "SYS_riscv_hwprobe", SYS_riscv_hwprobe },
    { "SYS_riscv_flush_icache", SYS_riscv_flush_icache },
    { "SYS_wait4", SYS_wait4 },
    { "SYS_prlimit64", SYS_prlimit64 },
    { "SYS_renameat2", SYS_renameat2 },
    { "SYS_getrandom", SYS_getrandom },
    { "SYS_statx", SYS_statx },
    { "SYS_rseq", SYS_rseq },
    { "SYS_clock_gettime64", SYS_clock_gettime64 },
    { "SYS_clock_nanosleep_time64", SYS_clock_nanosleep_time64 },
    { "SYS_clone3", SYS_clone3 },
    { "SYS_open", SYS_open }, // only called for older systems
    { "SYS_unlink", SYS_unlink }, // only called for older systems
    { "SYS_mkdir", SYS_mkdir }, // only called for older systems
    { "SYS_stat", SYS_stat }, // only called for older systems
    { "SYS_lstat", SYS_lstat }, // only called for older systems
    { "SYS_time", SYS_time }, // only called for older systems
    { "emulator_sys_rand", emulator_sys_rand },
    { "emulator_sys_print_double", emulator_sys_print_double },
    { "emulator_sys_trace_instructions", emulator_sys_trace_instructions },
    { "emulator_sys_exit", emulator_sys_exit },
    { "emulator_sys_print_text", emulator_sys_print_text },
    { "emulator_sys_get_datetime", emulator_sys_get_datetime },
    { "emulator_sys_print_int64", emulator_sys_print_int64 },
    { "emulator_sys_print_char", emulator_sys_print_char },
    { "emulator_sys__llseek", emulator_sys__llseek }, // very old syscall not in modern Linux but it does exist as 236 for sparc
    { "emulator_sys_readlink", emulator_sys_readlink }, // very old syscall not in modern Linux but it does exist as 58 for sparc
    { "emulator_sys_getdents", emulator_sys_getdents }, // very old syscall not in modern Linux but it does exist as 174 for sparc
    { "emulator_sys_access", emulator_sys_access }, // very old syscall not in modern Linux but it does exist as 33 for sparc/68k and 21 for x86/x64
    { "emulator_sys_x32_x64_arch_prctl", emulator_sys_x32_x64_arch_prctl }, // only exists on x32 + x64 as syscalls 384 + 158
    { "emulator_sys_rename", emulator_sys_rename }, // exists on x64 but not most other platforms
    { "emulator_sys_time", emulator_sys_time }, // exists on x64 but not most other platforms
    { "emulator_sys_poll", emulator_sys_poll }, // "
    { "emulator_sys_set_thread_area", emulator_sys_set_thread_area }, // exists on x32 and some other platforms
    { "emulator_sys_get_thread_area", emulator_sys_get_thread_area },
    { "emulator_sys_ugetrlimit", emulator_sys_ugetrlimit },
    { "emulator_sys_stat64", emulator_sys_stat64 },
    { "emulator_sys__newselect", emulator_sys__newselect }, // exists on x86 as 142 and sparcv8 as 230
    { "emulator_sys_pipe", emulator_sys_pipe }, // exists for x86 and older ISAs as 42
    { "emulator_sys_fork", emulator_sys_fork }, // exists for x86 and older ISAs as 2
    { "emulator_sys_signal", emulator_sys_signal }, // exists for x86 and older ISAs as 48
    { "emulator_sys_mmap2", emulator_sys_mmap2 }, // exists for x86 so arguments are passed in registers and offset is in 4k pages not bytes
    { "emulator_sys_fstat64", emulator_sys_fstat64 }, // exists for x86 and used by the Free Pascal Compiler
    { "emulator_sys_chmod", emulator_sys_chmod }, // exists for x86 and used by the Free Pascal Compiler
    { "emulator_sys_waitpid", emulator_sys_waitpid }, // exists for x86 and used by the Free Pascal Compiler
    { "emulator_sys_lstat64", emulator_sys_lstat64 }, // exists for x86 and used by the Free Pascal Compiler
};

// Use custom versions of bsearch and qsort to get consistent behavior across platforms.
// That consistency enables identical instruction trace log files across platforms for debugging.
// Various C runtimes behave differently on tie values.

const void * my_bsearch( const void * key, const void * vbase, size_t num, unsigned width, int (*compare)( const void * a, const void * b ) )
{
    const char * base = (const char *) vbase;
    int lo = 0;
    int hi = (int) num - 1;
    do
    {
        int k = ( lo + hi ) / 2;
        const char * here = base + width * k;
        int cmp = ( *compare )( key, here );
        if ( 0 == cmp )
        {
            while ( ( here > base ) && ( ( *compare )( key, here - width ) == 0 ) )
                here -= width;
            return here;
        }

        if ( cmp < 0 )
            hi = k - 1;
        else
            lo = k + 1;
   } while ( hi >= lo );

   return 0;
} //my_bsearch

void memswap( char * a, char * b, unsigned len )
{
    char t;
    for ( unsigned x = 0; x < len; x++ )
    {
        t = *a;
        *a = *b;
        *b = t;
        a++;
        b++;
    }
} //memswap

// adapted from powerc
void my_qsort( void * vbase, size_t num, unsigned width, int (*compare)( const void * a, const void * b ) )
{
    if ( 0 == num )
        return;

    char * base = (char *) vbase;
    char * max;
    char * last = max = base + ( num - 1 ) * width;
    char * first = base;
    char * key = base + width * ( num >> 1 );
    do
    {
        while ( ( *compare )( first, key ) < 0 )
            first += width;
        while ( ( *compare )( key, last ) < 0 )
            last -= width;

        if ( first <= last )
        {
            if ( first != last )
            {
                memswap( first, last, width );
                if ( first == key )
                    key = last;
                else if ( last == key )
                    key = first;
             }
             first += width;
             last -= width;
        }
    } while ( first <= last );

    if ( base < last )
        my_qsort( base, ( last - base ) / width + 1, width, compare );
    if ( first < max)
        my_qsort( first, ( max - first ) / width + 1, width, compare );
} //my_qsort

static int syscall_find_compare( const void * a, const void * b )
{
    SysCall & sa = * (SysCall *) a;
    SysCall & sb = * (SysCall *) b;

    if ( sa.id > sb.id )
        return 1;

    if ( sa.id < sb.id )
        return -1;

    return 0;
} //syscall_find_compare

static const char * lookup_syscall( uint32_t x )
{
#ifndef NDEBUG
    // ensure they're sorted
    for ( size_t i = 0; i < _countof( syscalls ) - 1; i++ )
        assert( syscalls[ i ].id < syscalls[ i + 1 ].id );
#endif

    SysCall key = { 0, x };
    SysCall * presult = (SysCall *) my_bsearch( &key, syscalls, _countof( syscalls ), sizeof( key ), syscall_find_compare );

    if ( 0 != presult )
        return presult->name;

    return "unknown";
} //lookup_syscall

#if defined( X64OS ) || defined( SPARCOS ) || defined( X32OS )

struct SyscalltoRV { uint16_t s; uint16_t r; };

static int syscall_compare( const void * a, const void * b )
{
    SyscalltoRV & sa = * (SyscalltoRV *) a;
    SyscalltoRV & sb = * (SyscalltoRV *) b;

    if ( sa.s > sb.s )
        return 1;

    if ( sa.s < sb.s )
        return -1;

    return 0;
} //syscall_compare

#endif

#ifdef X64OS

static const SyscalltoRV X64ToRiscV[] = // per https://gpages.juszkiewicz.com.pl/syscalls-table/syscalls.html
{
    { 0, SYS_read },
    { 1, SYS_write },
    { 2, SYS_open },
    { 3, SYS_close },
    { 4, SYS_stat },
    { 5, SYS_newfstat },
    { 6, SYS_lstat },
    { 7, emulator_sys_poll },
    { 8, SYS_lseek },
    { 9, SYS_mmap },
    { 10, SYS_mprotect },
    { 11, SYS_munmap },
    { 12, SYS_brk },
    { 13, SYS_sigaction },
    { 14, SYS_rt_sigprocmask },
    { 16, SYS_ioctl },
    { 20, SYS_writev },
    { 21, emulator_sys_access },
    { 22, emulator_sys_pipe },
    { 25, SYS_mremap },
    { 35, SYS_nanosleep },
    { 39, SYS_getpid },
    { 56, SYS_clone },
    { 57, emulator_sys_fork },
    { 59, SYS_execve },
    { 60, SYS_exit },
    { 61, SYS_wait4 },
    { 63, SYS_uname },
    { 72, SYS_fcntl },
    { 74, SYS_fsync },
    { 75, SYS_fdatasync },
    { 79, SYS_getcwd },
    { 80, SYS_chdir },
    { 82, emulator_sys_rename },
    { 83, SYS_mkdir },
    { 84, SYS_rmdir },
    { 87, SYS_unlink },
    { 89, emulator_sys_readlink },
    { 96, SYS_gettimeofday },
    { 97, SYS_getrlimit },
    { 98, SYS_getrusage },
    { 99, SYS_sysinfo },
    { 100, SYS_times },
    { 102, SYS_getuid },
    { 104, SYS_getgid },
    { 107, SYS_geteuid },
    { 108, SYS_getegid },
    { 131, SYS_signalstack },
    { 158, emulator_sys_x32_x64_arch_prctl },
    { 186, SYS_gettid },
    { 201, emulator_sys_time },
    { 202, SYS_futex },
    { 204, SYS_sched_getaffinity },
    { 217, SYS_getdents64 },
    { 218, SYS_set_tid_address },
    { 228, SYS_clock_gettime },
    { 230, SYS_clock_nanosleep }, // really, SYS_clock_nanosleep_time64, but here that's redundant
    { 231, SYS_exit_group },
    { 234, SYS_tgkill },
    { 257, SYS_openat },
    { 258, SYS_mkdirat },
    { 262, SYS_newfstatat },
    { 263, SYS_unlinkat },
    { 264, SYS_renameat },
    { 267, SYS_readlinkat },
    { 270, SYS_pselect6 },
    { 273, SYS_set_robust_list },
    { 292, SYS_pipe2 },
    { 302, SYS_prlimit64 },
    { 318, SYS_getrandom },
    { 332, SYS_statx },
    { 334, SYS_rseq },
    { 435, SYS_clone3 },
    { 0x2002, emulator_sys_trace_instructions }, // same value
};

uint16_t MapX64ToRiscV( REG_TYPE c )
{
    SyscalltoRV key = { (uint16_t) c, 0 };
    SyscalltoRV * presult = (SyscalltoRV *) my_bsearch( &key, X64ToRiscV, _countof( X64ToRiscV ), sizeof( key ), syscall_compare );
    if ( 0 != presult )
        return presult->r;
    return 0;
} //MapX64ToRiscv

#endif //X64OS

#ifdef X32OS

static const SyscalltoRV X32ToRiscV[] = // per https://gpages.juszkiewicz.com.pl/syscalls-table/syscalls.html
{
    { 1, SYS_exit },
    { 2, emulator_sys_fork },
    { 3, SYS_read },
    { 4, SYS_write },
    { 5, SYS_open },
    { 6, SYS_close },
    { 7, emulator_sys_waitpid },
    { 10, SYS_unlink },
    { 11, SYS_execve },
    { 12, SYS_chdir },
    { 13, emulator_sys_time },
    { 15, emulator_sys_chmod },
    { 19, SYS_lseek },
    { 20, SYS_getpid },
    { 33, emulator_sys_access },
    { 38, emulator_sys_rename },
    { 39, SYS_mkdir },
    { 40, SYS_rmdir },
    { 42, emulator_sys_pipe },
    { 43, SYS_times },
    { 45, SYS_brk },
    { 48, emulator_sys_signal },
    { 54, SYS_ioctl },
    { 55, SYS_fcntl },
    { 76, SYS_getrlimit },
    { 77, SYS_getrusage },
    { 78, SYS_gettimeofday },
    { 85, emulator_sys_readlink },
    { 90, SYS_mmap },
    { 91, SYS_munmap },
    { 106, SYS_stat },
    { 107, SYS_lstat },
    { 108, SYS_newfstat }, // on x86, it's just SYS_fstat
    { 114, SYS_wait4 },
    { 116, SYS_sysinfo },
    { 118, SYS_fsync },
    { 120, SYS_clone },
    { 122, SYS_uname },
    { 125, SYS_mprotect },
    { 140, emulator_sys__llseek },
    { 141, emulator_sys_getdents },
    { 142, emulator_sys__newselect },
    { 146, SYS_writev },
    { 148, SYS_fdatasync },
    { 162, SYS_nanosleep },
    { 163, SYS_mremap },
    { 168, emulator_sys_poll },
    { 174, SYS_sigaction },
    { 175, SYS_rt_sigprocmask },
    { 183, SYS_getcwd },
    { 186, SYS_signalstack },
    { 191, emulator_sys_ugetrlimit },
    { 192, emulator_sys_mmap2 },
    { 195, emulator_sys_stat64 },
    { 196, emulator_sys_lstat64 },
    { 197, emulator_sys_fstat64 },
    { 199, SYS_getuid }, // actually getuid32
    { 200, SYS_getgid }, // actually getgid32
    { 201, SYS_geteuid }, // actually geteuid32
    { 202, SYS_getegid }, // actually getegid32
    { 220, SYS_getdents64 },
    { 221, SYS_fcntl }, // actually fcntl64
    { 224, SYS_gettid },
    { 240, SYS_futex },
    { 243, emulator_sys_set_thread_area },
    { 244, emulator_sys_set_thread_area },
    { 252, SYS_exit_group },
    { 258, SYS_set_tid_address },
    { 265, SYS_clock_gettime },
    { 267, SYS_clock_nanosleep },
    { 270, SYS_tgkill },
    { 295, SYS_openat },
    { 296, SYS_mkdirat },
    { 301, SYS_unlinkat },
    { 302, SYS_renameat },
    { 305, SYS_readlinkat },
    { 308, SYS_pselect6 },
    { 311, SYS_set_robust_list },
    { 331, SYS_pipe2 },
    { 340, SYS_prlimit64 },
    { 355, SYS_getrandom },
    { 383, SYS_statx },
    { 384, emulator_sys_x32_x64_arch_prctl },
    { 386, SYS_rseq },
    { 403, SYS_clock_gettime64 },
    { 407, SYS_clock_nanosleep_time64 },
    { 435, SYS_clone3 },
    { 0x2002, emulator_sys_trace_instructions }, // same value
};

uint16_t MapX32ToRiscV( REG_TYPE c )
{
    SyscalltoRV key = { (uint16_t) c, 0 };
    SyscalltoRV * presult = (SyscalltoRV *) my_bsearch( &key, X32ToRiscV, _countof( X32ToRiscV ), sizeof( key ), syscall_compare );
    if ( 0 != presult )
        return presult->r;
    return 0;
} //MapX32ToRiscv

#endif //X32OS

#ifdef SPARCOS

struct StoRV { uint16_t s; uint16_t r; };
static const StoRV SparcToRiscV[] = // per https://gpages.juszkiewicz.com.pl/syscalls-table/syscalls.html
{
    { 1, SYS_exit },
    { 3, SYS_read },
    { 4, SYS_write },
    { 5, SYS_open },
    { 6, SYS_close },
    { 10, SYS_unlink },
    { 12, SYS_chdir },
    { 17, SYS_brk },
    { 19, SYS_lseek },
    { 20, SYS_getpid },
    { 33, emulator_sys_access },
    { 42, emulator_sys_pipe },
    { 43, SYS_times },
    { 54, SYS_ioctl },
    { 58, emulator_sys_readlink },
    { 71, SYS_mmap },
    { 73, SYS_munmap },
    { 74, SYS_mprotect },
    { 92, SYS_fcntl },
    { 95, SYS_fsync },
    { 102, SYS_sigaction },
    { 103, SYS_rt_sigprocmask },
    { 116, SYS_gettimeofday },
    { 117, SYS_getrusage },
    { 119, SYS_getcwd },
    { 121, SYS_writev },
    { 136, SYS_mkdir },
    { 137, SYS_rmdir },
    { 143, SYS_gettid },
    { 144, SYS_getrlimit },
    { 166, SYS_set_tid_address },
    { 174, emulator_sys_getdents },
    { 188, SYS_exit_group },
    { 189, SYS_uname },
    { 211, SYS_tgkill },
    { 214, SYS_sysinfo },
    { 217, SYS_clone },
    { 230, emulator_sys__newselect },
    { 236, emulator_sys__llseek },
    { 249, SYS_nanosleep },
    { 250, SYS_mremap },
    { 253, SYS_fdatasync },
    { 257, SYS_clock_gettime },
    { 259, SYS_clock_nanosleep },
    { 284, SYS_openat },
    { 285, SYS_mkdirat },
    { 290, SYS_unlinkat },
    { 291, SYS_renameat },
    { 294, SYS_readlinkat },
    { 300, SYS_set_robust_list },
    { 321, SYS_pipe2 },
    { 331, SYS_prlimit64 },
    { 345, SYS_renameat2 },
    { 347, SYS_getrandom },
    { 360, SYS_statx },
    { 403, SYS_clock_gettime64 },
    { 407, SYS_clock_nanosleep_time64 },
    { 413, SYS_pselect6 }, // SYS_pselect6_time64, which is the same here
    { 422, SYS_futex }, // really SYS_futex_time64, but here that's redundant
    { 0x2002, emulator_sys_trace_instructions }, // same value
};

uint16_t MapSparcToRiscV( REG_TYPE c )
{
    SyscalltoRV key = { (uint16_t) c, 0 };
    SyscalltoRV * presult = (SyscalltoRV *) my_bsearch( &key, SparcToRiscV, _countof( SparcToRiscV ), sizeof( key ), syscall_compare );
    if ( 0 != presult )
        return presult->r;
    return 0;
} //MapSparcToRiscv

#endif //SPARCOS

static void update_result_errno( CPUClass & cpu, SIGNED_REG_TYPE result )
{
    if ( result >= 0 || result <= -4096 ) // syscalls like write() return positive values to indicate success.
    {
        tracer.Trace( "  syscall success, returning %lld = %#llx\n", (uint64_t) result, (uint64_t) result );
        ACCESS_REG( REG_RESULT ) = (REG_TYPE) result;
    }
    else
    {
#ifdef SPARCOS
        cpu.setflag_c( 1 );
        tracer.Trace( "  syscall failure, returning positive errno: %d\n", (int) errno );
        ACCESS_REG( REG_RESULT ) = (REG_TYPE) errno; // it looks like sparc with embedded clib wants a *positive* error number
#else
        tracer.Trace( "  syscall failure, returning negative errno: %d\n", (int) -errno );
        ACCESS_REG( REG_RESULT ) = (REG_TYPE) -errno; // it looks like the g++ runtime copies the - of this value to errno
#endif
    }
} //update_result_errno

// Validate the entire guest range before forming a host pointer. A guest may
// have wider addresses or weaker alignment requirements than the host.
static bool guest_range( REG_TYPE address, uint64_t length )
{
    if ( !length )
        return true;
    uint64_t offset = address - g_base_address;
    if ( address && address >= g_base_address && offset < memory.size() && length <= memory.size() - offset )
        return true;
    errno = EFAULT;
    return false;
}

template <typename T> static int store_guest( CPUClass & cpu, REG_TYPE address, const T & value )
{
    if ( !guest_range( address, sizeof( value ) ) )
        return -1;
    memcpy( cpu.getmem( address ), &value, sizeof( value ) );
    return 0;
}

template <typename T> static int load_guest( CPUClass & cpu, REG_TYPE address, T & value )
{
    if ( !guest_range( address, sizeof( value ) ) )
        return -1;
    memcpy( &value, cpu.getmem( address ), sizeof( value ) );
    return 0;
}

// Guest limits are process-local. Never change the host process's limits.
// The stack is fixed at startup. Updating its reported limit does not resize it.
static const unsigned guest_rlimit_stack = 3;
static const unsigned guest_rlimit_count = 16;
static rlimit_syscall64 guest_limits[ guest_rlimit_count ];

static void init_guest_limits()
{
    for ( auto & limit : guest_limits )
        limit = { UINT64_MAX, UINT64_MAX };
    guest_limits[ guest_rlimit_stack ] = { g_stack_commit, g_stack_commit };
} //init_guest_limits

static int guest_prlimit64( CPUClass & cpu, uint32_t pid, uint32_t resource, REG_TYPE new_addr, REG_TYPE old_addr )
{
    rlimit_syscall64 requested;
    if ( new_addr )
    {
        if ( load_guest( cpu, new_addr, requested ) < 0 )
            return -1;
        requested.swap_endianness();
    }

    if ( pid && pid != (uint32_t) getpid() )
    {
        errno = ESRCH;
        return -1;
    }
    if ( resource >= guest_rlimit_count )
    {
        errno = EINVAL;
        return -1;
    }

    rlimit_syscall64 previous = guest_limits[ resource ];
    if ( new_addr )
    {
        if ( requested.rlim_cur > requested.rlim_max )
        {
            errno = EINVAL;
            return -1;
        }
        if ( requested.rlim_max > previous.rlim_max )
        {
            errno = EPERM;
            return -1;
        }
        guest_limits[ resource ] = requested;
    }
    // Linux copies out the old limit after applying the change. The buffers may alias.
    if ( !old_addr )
        return 0;
    previous.swap_endianness();
    return store_guest( cpu, old_addr, previous );
} //guest_prlimit64

static int guest_getrlimit( CPUClass & cpu, uint32_t resource, REG_TYPE address )
{
    if ( resource >= guest_rlimit_count )
    {
        errno = EINVAL;
        return -1;
    }
    rlimit_syscall64 limit = guest_limits[ resource ];
#if defined( X32OS ) || defined( SPARCOS ) || defined( M68 )
    rlimit_syscall32 narrow;
    narrow.rlim_cur = limit.rlim_cur > UINT32_MAX ? UINT32_MAX : (uint32_t) limit.rlim_cur;
    narrow.rlim_max = limit.rlim_max > UINT32_MAX ? UINT32_MAX : (uint32_t) limit.rlim_max;
    narrow.swap_endianness();
    return store_guest( cpu, address, narrow );
#else
    limit.swap_endianness();
    return store_guest( cpu, address, limit );
#endif
} //guest_getrlimit

static inline uint32_t swap_endian_reg( uint32_t x ) { return swap_endian32( x ); }
static inline uint64_t swap_endian_reg( uint64_t x ) { return swap_endian64( x ); }

#ifndef _WIN32
// Reads a null-terminated array of guest string pointers. Linux treats a null array as an empty one.
static int load_guest_strings( CPUClass & cpu, REG_TYPE address, vector<char *> & strings )
{
    strings.clear();
    for ( REG_TYPE entry = 1; address && entry; address += sizeof( entry ) )
    {
        if ( load_guest( cpu, address, entry ) < 0 )
            return -1;
        entry = swap_endian_reg( entry );
        if ( !entry )
            break;
        if ( !guest_range( entry, 1 ) )
            return -1;
        strings.push_back( (char *) cpu.getmem( entry ) );
        tracer.Trace( "    string %d = '%s'\n", (int) strings.size() - 1, strings.back() );
    }
    strings.push_back( 0 );
    return 0;
}
#endif

static int64_t guest_seek( int fd, int64_t offset, int origin )
{
    if ( fd < 0 ) { errno = EBADF; return -1; }
#ifdef __APPLE__
    // Darwin assigns the sparse-file seek modes in the opposite order.
    if ( origin == 3 ) origin = SEEK_DATA;
    else if ( origin == 4 ) origin = SEEK_HOLE;
#endif
#ifdef _WIN32
    // The CRT invokes its invalid-parameter handler for unsupported modes.
    if ( origin < 0 || origin > 2 ) { errno = EINVAL; return -1; }
    return _lseeki64( fd, offset, origin );
#elif defined( __mc68000__ )
    // The outer emulator implements _llseek even though Newlib off_t is narrow.
    int64_t position;
    if ( syscall( emulator_sys__llseek, fd, (uint32_t) ( (uint64_t) offset >> 32 ), (uint32_t) offset, &position, origin ) < 0 )
        return -1;
    return position;
#elif defined( __linux__ ) && defined( __USE_LARGEFILE64 )
    return lseek64( fd, offset, origin );
#else
    if ( (off_t) offset != offset ) { errno = EOVERFLOW; return -1; }
    return lseek( fd, (off_t) offset, origin );
#endif
}

static SIGNED_REG_TYPE guest_writev( CPUClass & cpu, int fd, REG_TYPE address, int count )
{
#if defined( M68 ) || defined( X32OS ) || defined( SPARCOS )
    using GuestVec = iovec_syscall32;
#else
    using GuestVec = iovec_syscall64;
#endif
    if ( fd < 0 ) { errno = EBADF; return -1; }
    if ( count < 0 || count > 1024 ) { errno = EINVAL; return -1; }
    if ( !count ) return 0;
    if ( !guest_range( address, count * sizeof( GuestVec ) ) ) return -1;

#if defined( _WIN32 ) || defined( __mc68000__ )
    struct HostVec { uint8_t * iov_base; size_t iov_len; };
#else
    using HostVec = struct iovec;
#endif
    vector<HostVec> vectors( count );
    for ( int i = 0; i < count; ++i )
    {
        GuestVec v;
        memcpy( &v, cpu.getmem( address ) + i * sizeof( v ), sizeof( v ) );
        v.swap_endianness();
        if ( (SIGNED_REG_TYPE) v.iov_len < 0 ) { errno = EINVAL; return -1; }
        if ( !guest_range( v.iov_base, v.iov_len ) ) return -1;
        vectors[i].iov_base = v.iov_len ? cpu.getmem( v.iov_base ) : nullptr;
        vectors[i].iov_len = (size_t) v.iov_len;
    }
#if defined( _WIN32 ) || defined( __mc68000__ )
    // No native writev. Preserve progress across short writes and later errors.
    SIGNED_REG_TYPE total = 0;
    for ( const auto & v : vectors )
    {
        if ( !v.iov_len ) continue;
        size_t len = min( v.iov_len, (size_t) ( 0x7ffff000 - total ) );
        if ( !len ) break;
#ifdef _WIN32
        int n = fd <= 2 ? (int) WinWrite( fd, v.iov_base, (int) len ) : write( fd, v.iov_base, (unsigned) len );
#else
        int n = write( fd, v.iov_base, len );
#endif
        if ( n < 0 ) return total ? total : -1;
        total += n;
        if ( (size_t) n < len ) break;
    }
    return total;
#else
    return (SIGNED_REG_TYPE) writev( fd, vectors.data(), count );
#endif
}

#if defined( M68 )
using guest_rusage_syscall = m68_rusage;
#elif defined( X32OS ) || defined( SPARCOS )
using guest_rusage_syscall = linux_rusage32;
#else
using guest_rusage_syscall = linux_rusage64;
#endif

static void set_rusage_times( guest_rusage_syscall & usage, uint64_t user_us, uint64_t system_us )
{
    auto set_time = []( decltype( usage.ru_utime ) & tv, uint64_t us ) {
#if defined( X32OS ) || defined( SPARCOS )
        tv.tv_sec = swap_endian32( (uint32_t) ( us / 1000000 ) );
#else
        tv.tv_sec = swap_endian64( us / 1000000 );
#endif
#if defined( X32OS ) || defined( SPARCOS ) || defined( M68 )
        tv.tv_usec = swap_endian32( (uint32_t) ( us % 1000000 ) );
#else
        tv.tv_usec = swap_endian64( us % 1000000 );
#endif
    };
    set_time( usage.ru_utime, user_us );
    set_time( usage.ru_stime, system_us );
}

#ifndef _WIN32
#if defined( __sparc__ ) && !defined( __arch64__ )
// uClibc time64 passes the buffer straight through to the time32 kernel ABI.
using host_rusage = linux_rusage32;
#else
using host_rusage = struct rusage;
#endif

static int store_guest_rusage( CPUClass & cpu, REG_TYPE address, const host_rusage & host )
{
    guest_rusage_syscall usage = {};
#if !defined( __mc68000__ ) && !defined( M68 )
    auto word = []( uint64_t value ) -> REG_TYPE {
        return sizeof( REG_TYPE ) == 4 ? swap_endian32( (uint32_t) value ) : (REG_TYPE) swap_endian64( value );
    };
#ifdef __APPLE__
    usage.ru_maxrss = word( host.ru_maxrss / 1024 ); // Darwin reports bytes, Linux reports KiB.
#else
    usage.ru_maxrss = word( host.ru_maxrss );
#endif
    usage.ru_ixrss = word( host.ru_ixrss );
    usage.ru_idrss = word( host.ru_idrss );
    usage.ru_isrss = word( host.ru_isrss );
    usage.ru_minflt = word( host.ru_minflt );
    usage.ru_majflt = word( host.ru_majflt );
    usage.ru_nswap = word( host.ru_nswap );
    usage.ru_inblock = word( host.ru_inblock );
    usage.ru_oublock = word( host.ru_oublock );
    usage.ru_msgsnd = word( host.ru_msgsnd );
    usage.ru_msgrcv = word( host.ru_msgrcv );
    usage.ru_nsignals = word( host.ru_nsignals );
    usage.ru_nvcsw = word( host.ru_nvcsw );
    usage.ru_nivcsw = word( host.ru_nivcsw );
#endif
    set_rusage_times( usage, (uint64_t) host.ru_utime.tv_sec * 1000000 + host.ru_utime.tv_usec,
                      (uint64_t) host.ru_stime.tv_sec * 1000000 + host.ru_stime.tv_usec );
    return store_guest( cpu, address, usage );
}
#endif

static int guest_getrusage( CPUClass & cpu, int who, REG_TYPE address )
{
    if ( who != 0 && who != -1 && who != 1 ) { errno = EINVAL; return -1; }
#ifdef _WIN32
    guest_rusage_syscall usage = {};
    uint64_t user_us = 0, system_us = 0;
    // There are no terminated child process counters in the Windows emulation.
    if ( who != -1 )
    {
        FILETIME created, exited, kernel, user;
        BOOL ok = who == 1 ? GetThreadTimes( GetCurrentThread(), &created, &exited, &kernel, &user )
                           : GetProcessTimes( GetCurrentProcess(), &created, &exited, &kernel, &user );
        if ( !ok ) { errno = EIO; return -1; }
        user_us = ( ( (uint64_t) user.dwHighDateTime << 32 ) | user.dwLowDateTime ) / 10;
        system_us = ( ( (uint64_t) kernel.dwHighDateTime << 32 ) | kernel.dwLowDateTime ) / 10;
    }
    set_rusage_times( usage, user_us, system_us );
    return store_guest( cpu, address, usage );
#else
    host_rusage host = {};
#if defined( __sparc__ ) && !defined( __arch64__ )
    if ( syscall( __NR_getrusage, who, &host ) != 0 ) return -1;
#else
    if ( getrusage( who, &host ) != 0 ) return -1;
#endif
    return store_guest_rusage( cpu, address, host );
#endif
}

// The status and rusage addresses are optional.
static int guest_wait4( CPUClass & cpu, int pid, REG_TYPE status_address, int options, REG_TYPE rusage_address )
{
    uint32_t status = 0;
#ifdef _WIN32
    int result = 0; // lie
#else
    host_rusage usage = {};
#if defined( __sparc__ ) && !defined( __arch64__ )
    int result = syscall( __NR_wait4, pid, &status, options, &usage );
#else
    int result = wait4( pid, (int *) &status, options, &usage );
#endif
    if ( result <= 0 ) // nothing was reaped, so there is nothing to store
        return result;
    if ( rusage_address && store_guest_rusage( cpu, rusage_address, usage ) < 0 )
        return -1;
#endif
    status = swap_endian32( status );
    if ( status_address && store_guest( cpu, status_address, status ) < 0 )
        return -1;
    return result;
}

void send_character( uint8_t c )
{
    SetBinaryMode bm( 10 == c );
    printf( "%c", c );
} //send_character

static struct linux_user_desc g_user_desc;


#ifdef __APPLE__
int macos_pipe2( int pipefd[2] )
{
    if (pipe(pipefd) == -1)
        return -1;

    if (fcntl(pipefd[0], F_SETFD, FD_CLOEXEC) == -1)
        return -1;

    if (fcntl(pipefd[1], F_SETFD, FD_CLOEXEC) == -1)
        return -1;

    return 0;
} //macos_pipe2
#endif // __APPLE__

#ifdef _WIN32
bool Win32RenameFile( const char * oldname, const char * newname )
{
    bool ok = MoveFileExA( oldname, newname, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH ); // rename() on windows doesn't clobber existing files with newname
    if ( ok )
        return true;

    // if it fails due to access denied, it's possible OneDrive or CI or something else has a temporary lock. It's crazy that a Windows component does this. Retry.

    DWORD err = GetLastError();
    if ( ERROR_ACCESS_DENIED == err )
    {
        for ( int r = 0; r < 5; r++ )
        {
            tracer.Trace( "    sleeping then retrying movefileex\n" );
            Sleep( 20 );
            ok = MoveFileExA( oldname, newname, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH );
            if ( ok )
                return ok;
        }
    }

    return false;
} //Win32RenameFile
#endif

// this is called when the arm64 app has an svc #0 instruction or a RISC-V 64 app has an ecall instruction
// https://thevivekpandey.github.io/posts/2017-09-25-linux-system-calls.html

#pragma warning(disable: 4189) // unreferenced local variable

void emulator_invoke_svc( CPUClass & cpu )
{
#ifdef _WIN32
    static HANDLE g_hFindFirst = INVALID_HANDLE_VALUE; // for enumerating directories. Only one can be active at once.
    static char g_acFindFirstPattern[ EMULATOR_MAX_PATH ];
    char acPath[ EMULATOR_MAX_PATH ];
#else
    static DIR * g_FindFirst = 0;
    static REG_TYPE g_FindFirstDescriptor = -1;
#endif

    REG_TYPE syscall_id = ACCESS_REG( REG_SYSCALL );

#ifdef SPARCOS
    cpu.setflag_c( 0 ); // Linux on Sparc uses the carry flag in addition to the result register to indicate success/failure
    syscall_id = MapSparcToRiscV( syscall_id );
    tracer.Trace( "mapped sparc syscall %u to %u\n", ACCESS_REG( REG_SYSCALL ), syscall_id );
    if ( 0 == syscall_id )
    {
        printf( "unable to find a Sparc mapping for syscall %u\n", ACCESS_REG( REG_SYSCALL ) );
        tracer.Trace( "unable to find a Sparc mapping for syscall %u\n", ACCESS_REG( REG_SYSCALL ) );
    }
#elif defined( X64OS )
    syscall_id = MapX64ToRiscV( syscall_id );
    tracer.Trace( "mapped x64 syscall %" PRIu64 " to %" PRIu64 "\n", ACCESS_REG( REG_SYSCALL ), syscall_id );
    if ( 0 == syscall_id )
    {
        printf( "unable to find an X64 mapping for syscall %" PRIu64 "\n", ACCESS_REG( REG_SYSCALL ) );
        tracer.Trace( "unable to find an X64 mapping for syscall %" PRIu64 "\n", ACCESS_REG( REG_SYSCALL ) );
    }
#elif defined( X32OS )
    syscall_id = MapX32ToRiscV( syscall_id );
    tracer.Trace( "mapped x32 syscall %u to %u\n", ACCESS_REG( REG_SYSCALL ), syscall_id );
    if ( 0 == syscall_id )
    {
        printf( "unable to find an X32 mapping for syscall %u\n", ACCESS_REG( REG_SYSCALL ) );
        tracer.Trace( "unable to find an X32 mapping for syscall %u\n", ACCESS_REG( REG_SYSCALL ) );
    }
#endif

    // Linux syscalls support up to 6 arguments

    if ( tracer.IsEnabled() )
#if defined( M68 ) || defined( SPARCOS ) || defined( X32OS )
        tracer.Trace( "syscall %s %#x = %d, arg0 %x, arg1 %x, arg2 %x, arg3 %x, arg4 %x, arg5 %x\n",
                      lookup_syscall( syscall_id ), syscall_id, syscall_id,
                      ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ), ACCESS_REG( REG_ARG2 ), ACCESS_REG( REG_ARG3 ),
                      ACCESS_REG( REG_ARG4 ), ACCESS_REG( REG_ARG5 ) );
#else
        tracer.Trace( "syscall %s %#llx = %lld, arg0 %llx, arg1 %llx, arg2 %llx, arg3 %llx, arg4 %llx, arg5 %llx\n",
                      lookup_syscall( (uint32_t) syscall_id ), syscall_id, syscall_id,
                      ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ), ACCESS_REG( REG_ARG2 ), ACCESS_REG( REG_ARG3 ),
                      ACCESS_REG( REG_ARG4 ), ACCESS_REG( REG_ARG5 ) );
#endif

    switch ( syscall_id )
    {
        case emulator_sys_exit: // exit
        case SYS_exit:
        case SYS_exit_group:
        case SYS_tgkill:
        {
            g_terminate = true;
            cpu.end_emulation();
            g_exit_code = (int) ACCESS_REG( REG_ARG0 );
            tracer.Trace( "  emulated app exit code %d\n", g_exit_code );
            update_result_errno( cpu, 0 );
            break;
        }
#if defined( X32OS )
        case emulator_sys_set_thread_area:
        {
            struct linux_user_desc desc;
            if ( load_guest( cpu, ACCESS_REG( REG_ARG0 ), desc ) < 0 ) { update_result_errno( cpu, -1 ); break; }
            desc.swap_endianness();
            tracer.Trace( "  entry number: %d\n", desc.entry_number );
            tracer.Trace( "  sizeof the struct: %u\n", sizeof( struct linux_user_desc ) );
            tracer.Trace( "  base_addr: %#x\n", desc.base_addr );
            tracer.Trace( "  limit: %#x\n", desc.limit );
            if ( -1 == desc.entry_number )
            {
                desc.entry_number = 1;
                cpu.reg_gs() = desc.base_addr;
            }
            desc.swap_endianness();
            g_user_desc = desc;

            update_result_errno( cpu, store_guest( cpu, ACCESS_REG( REG_ARG0 ), desc ) );
            break;
        }
#endif //X32OS
        case emulator_sys_get_thread_area:
        {
            update_result_errno( cpu, store_guest( cpu, ACCESS_REG( REG_ARG0 ), g_user_desc ) );
            break;
        }
#if defined( X64OS ) || defined( X32OS )
        case emulator_sys_x32_x64_arch_prctl:
        {
            REG_TYPE arch = ACCESS_REG( REG_ARG0 );
            REG_TYPE pbase = ACCESS_REG( REG_ARG1 );
            SIGNED_REG_TYPE result = 0;

            if ( 0x1001 == arch ) // ARCH_SET_GS
                cpu.reg_gs() = pbase;
            else if ( 0x1002 == arch ) // ARCH_SET_FS
                cpu.reg_fs() = pbase;
            else if ( 0x1003 == arch ) // ARCH_GET_FS
                result = store_guest( cpu, pbase, swap_endian_reg( (REG_TYPE) cpu.reg_fs() ) );
            else if ( 0x1004 == arch ) // ARCH_GET_GS
                result = store_guest( cpu, pbase, swap_endian_reg( (REG_TYPE) cpu.reg_gs() ) );
            else  // this cpu doesn't support shadow stacks or CET generally
            {
                errno = EINVAL;
                result = -1;
            }
            update_result_errno( cpu, result );
            break;
        }
#endif // X64OS || X32OS
        case SYS_signalstack:
        {
            update_result_errno( cpu, 0 );
            break;
        }
        case emulator_sys_print_int64:
        {
            printf( REG_FORMAT, (SIGNED_REG_TYPE) ACCESS_REG( REG_ARG0 ) );
            fflush( stdout );
            update_result_errno( cpu, 0 );
            break;
        }
        case emulator_sys_print_char:
        {
            if ( 12 != ACCESS_REG( REG_ARG0 ) )
            {
                send_character( (uint8_t) ACCESS_REG( REG_ARG0 ) );
                fflush( stdout );
            }
            update_result_errno( cpu, 0 );
            break;
        }
        case emulator_sys_print_text: // print asciiz in a0
        {
            tracer.Trace( "  syscall command print string '%s'\n", (char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) ) );
            printf( "%s", (char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) ) );
            fflush( stdout );
            update_result_errno( cpu, 0 );
            break;
        }
        case emulator_sys_get_datetime: // writes local date/time into string pointed to by a0
        {
            char * pdatetime = (char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            system_clock::time_point now = system_clock::now();
            uint64_t ms = duration_cast<milliseconds>( now.time_since_epoch() ).count() % 1000;
            time_t time_now = system_clock::to_time_t( now );
            struct tm * plocal = localtime( & time_now );
            snprintf( pdatetime, 80, "%02u:%02u:%02u.%03u", (uint32_t) plocal->tm_hour, (uint32_t) plocal->tm_min, (uint32_t) plocal->tm_sec, (uint32_t) ms );
            tracer.Trace( "  got datetime: '%s'\n", pdatetime );
            update_result_errno( cpu, 0 );
            break;
        }
        case emulator_sys__llseek: // old syscall ( unsigned int fd, unsigned long high, unsigned long low, int64_t * result, unsigned int whence )
        {
            int descriptor = (int) ACCESS_REG( REG_ARG0 );
            uint32_t offset_hi = (uint32_t) ACCESS_REG( REG_ARG1 );
            uint32_t offset_lo = (uint32_t) ACCESS_REG( REG_ARG2 );
            int64_t offset = (int64_t) ( ( (uint64_t) offset_hi << 32 ) | offset_lo );
            int64_t result = guest_seek( descriptor, offset, (int) ACCESS_REG( REG_ARG4 ) );
            // _llseek returns status in the register and the position through arg3.
            if ( result < 0 )
                update_result_errno( cpu, -1 );
            else
                update_result_errno( cpu, store_guest( cpu, ACCESS_REG( REG_ARG3 ), swap_endian64( result ) ) );
            break;
        }
        case emulator_sys_poll:
        {
            update_result_errno( cpu, 0 );
            break;
        }
        case emulator_sys_access: // old syscall int access(const char *path, int mode);
        {
            char * path = (char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            REG_TYPE mode = ACCESS_REG( REG_ARG1 );
            tracer.Trace( "  emulator_sys_access path '%s', mode %#x\n", path, mode );
#if defined( _WIN32 ) || defined( __mc68000__ )
            if ( file_exists( path ) )
                update_result_errno( cpu, 0 );
            else
            {
                errno = EACCES;
                update_result_errno( cpu, -1 );
            }
#else
            // at least try to do this on Linux

            int result = access( path, mode );
            update_result_errno( cpu, result );
#endif
            break;
        }
        case SYS_getcwd:
        {
            // the syscall version of getcwd never uses malloc to allocate a return value. Just C runtimes do that for POSIX compliance.
            // also, the syscall version takes a buffer and size as arguments instead of just a size argument and returning a malloc'd pointer. So this is pretty different from the getcwd wrapper in libc.

            char * pin = (char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            tracer.Trace( "  address in vm space: %llx == %llu\n", pin, pin );
            size_t size = (size_t) ACCESS_REG( REG_ARG1 );
            SIGNED_REG_TYPE result = -1;
#ifdef _WIN32
            char * poutwin32 = _getcwd( acPath, sizeof( acPath ) );
            if ( poutwin32 )
            {
                tracer.Trace( "  acPath: '%s', poutwin32: '%s'\n", acPath, poutwin32 );
                backslash_to_slash( poutwin32 );
                strcpy( pin, poutwin32 + 2 ); // get past C:
                result = (SIGNED_REG_TYPE) ( 1 + strlen( pin ) );
            }
            else
                tracer.Trace( "  _getcwd failed on win32, errno %d\n", (int) errno );
#else
            char * presult = getcwd( pin, size );
            if ( 0 != presult )
                result = 1 + strlen( pin );
#endif
            if ( result > 0 )
                tracer.Trace( "  cwd: '%s'\n", pin );
            update_result_errno( cpu, result );
            break;
        }
        case SYS_fcntl:
        {
            int fd = (int) ACCESS_REG( REG_ARG0 );
            int op = (int) ACCESS_REG( REG_ARG1 );
            int result = -1;

            if ( 1 == op ) // F_GETFD
                result = 1; // FD_CLOEXEC
            else if ( 2 == op ) // F_SETFD
            {
#ifdef _WIN32
                int flags = (int) ACCESS_REG( REG_ARG2 );
                result = 0; // lie for now
#else
                int flags = (int) ACCESS_REG( REG_ARG2 );
                result = 0; // lie for now
#endif
            }
            else if ( 3 == op )
                result = 2; // O_RDWR
            else
                tracer.Trace( "unhandled SYS_fcntl operation %d\n", op );

            update_result_errno( cpu, result );
            break;
        }
        case SYS_nanosleep:
        case SYS_clock_nanosleep:
        case SYS_clock_nanosleep_time64:
        {
            bool plain = syscall_id == SYS_nanosleep;
            int id = plain ? 0 : (int) ACCESS_REG( REG_ARG0 );
            int flags = plain ? 0 : (int) ACCESS_REG( REG_ARG1 );
            REG_TYPE address = plain ? ACCESS_REG( REG_ARG0 ) : ACCESS_REG( REG_ARG2 );
            timespec_syscall request;
#if defined( X32OS ) || defined( SPARCOS )
            if ( syscall_id != SYS_clock_nanosleep_time64 )
            {
                timespec_syscall_x32 legacy;
                if ( !guest_range( address, sizeof( legacy ) ) ) { update_result_errno( cpu, -1 ); break; }
                memcpy( &legacy, cpu.getmem( address ), sizeof( legacy ) );
                legacy.swap_endianness();
                request.tv_sec = (int32_t) legacy.tv_sec;
                request.tv_nsec = legacy.tv_nsec;
            }
            else
#endif
            {
                if ( !guest_range( address, sizeof( request ) ) ) { update_result_errno( cpu, -1 ); break; }
                memcpy( &request, cpu.getmem( address ), sizeof( request ) );
                request.swap_endianness();
            }
            if ( request.tv_sec > INT64_MAX || request.tv_nsec >= 1000000000 || ( id != 0 && id != 1 && id != 7 ) )
            {
                errno = EINVAL;
                update_result_errno( cpu, -1 );
                break;
            }
            if ( flags & 1 ) // TIMER_ABSTIME
            {
                timespec_syscall now;
                if ( read_guest_clock( id, now ) < 0 ) { update_result_errno( cpu, -1 ); break; }
                if ( request.tv_sec < now.tv_sec || ( request.tv_sec == now.tv_sec && request.tv_nsec <= now.tv_nsec ) )
                {
                    update_result_errno( cpu, 0 );
                    break;
                }
                request.tv_sec -= now.tv_sec;
                if ( request.tv_nsec < now.tv_nsec ) { --request.tv_sec; request.tv_nsec += 1000000000; }
                request.tv_nsec -= now.tv_nsec;
            }
            // Round up to the host helper's resolution and keep each delay in range.
            while ( request.tv_sec >= 86400 )
            {
                sleep_ms( 86400000 );
                request.tv_sec -= 86400;
            }
            sleep_ms( request.tv_sec * 1000 + ( request.tv_nsec + 999999 ) / 1000000 );
            update_result_errno( cpu, 0 );
            break;
        }
        case SYS_sched_setaffinity:
        {
            tracer.Trace( "  setaffinity, EPERM %d\n", EPERM );
            update_result_errno( cpu, EPERM );
            break;
        }
        case SYS_sched_getaffinity:
        {
            tracer.Trace( "  getaffinity, EPERM %d\n", EPERM );
            update_result_errno( cpu, EPERM );
            break;
        }
        case SYS_sched_yield:
        {
            // always succeeds on Linux, even though nothing happens here.
            update_result_errno( cpu, 0 );
            break;
        }
        case SYS_newfstat:
        {
            // two arguments: descriptor and pointer to the stat buf
            tracer.Trace( "  syscall command SYS_newfstat\n" );
            int descriptor = (int) ACCESS_REG( REG_ARG0 );
            int result = 0;

#ifdef _WIN32
            struct stat_linux_syscall local_stat = {0};
            result = fill_pstat_windows( descriptor, & local_stat, 0 );
            if ( 0 == result )
            {
                #ifdef X64OS
                    struct stat_linux_syscall_x64 * pout = (struct stat_linux_syscall_x64 *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
                    pout->st_dev = local_stat.st_dev;
                    pout->st_ino = local_stat.st_ino;
                    pout->st_mode = local_stat.st_mode;
                    pout->st_nlink = local_stat.st_nlink;
                    pout->st_uid = local_stat.st_uid;
                    pout->st_gid = local_stat.st_gid;
                    pout->st_rdev = local_stat.st_rdev;
                    pout->st_size = local_stat.st_size;
                    pout->st_blksize = local_stat.st_blksize;
                    pout->st_blocks = local_stat.st_blocks;
                    pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                    pout->st_atim.tv_nsec = local_stat.st_atim.tv_nsec;
                    pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                    pout->st_mtim.tv_nsec = local_stat.st_mtim.tv_nsec;
                    pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                    pout->st_ctim.tv_nsec = local_stat.st_ctim.tv_nsec;
                    tracer.Trace( "  file size in bytes: %d, offsetof st_size: %d\n", (int) pout->st_size, (int) offsetof( struct stat_linux_syscall_x64, st_size ) );
                    pout->swap_endianness();
                    tracer.Trace( "post-swap mode: %#x\n", pout->st_mode );
                #elif defined( X32OS )
                    struct linux_syscall_x32_stat * pout = (struct linux_syscall_x32_stat *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
                    pout->st_dev = local_stat.st_dev;
                    pout->st_ino = local_stat.st_ino;
                    pout->st_mode = local_stat.st_mode;
                    pout->st_nlink = local_stat.st_nlink;
                    pout->st_uid = local_stat.st_uid;
                    pout->st_gid = local_stat.st_gid;
                    pout->st_rdev = local_stat.st_rdev;
                    pout->st_size = local_stat.st_size;
                    pout->st_blksize = local_stat.st_blksize;
                    pout->st_blocks = local_stat.st_blocks;
                    pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                    pout->st_atim.tv_nsec = local_stat.st_atim.tv_nsec;
                    pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                    pout->st_mtim.tv_nsec = local_stat.st_mtim.tv_nsec;
                    pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                    pout->st_ctim.tv_nsec = local_stat.st_ctim.tv_nsec;
                    tracer.Trace( "  file size in bytes: %d, offsetof st_size: %d\n", (int) pout->st_size, (int) offsetof( struct stat_linux_syscall_x64, st_size ) );
                    pout->swap_endianness();
                    tracer.Trace( "post-swap mode: %#x\n", pout->st_mode );
                #else // X64OS
                    size_t cbStat = sizeof( struct stat_linux_syscall );
                    assert( 128 == cbStat );  // 128 is the size of the stat struct this syscall on RISC-V Linux
                    local_stat.swap_endianness();
                    memcpy( cpu.getmem( ACCESS_REG( REG_ARG1 ) ), & local_stat, cbStat );
                    tracer.Trace( "  file size in bytes: %d, offsetof st_size: %d\n", (int) local_stat.st_size, (int) offsetof( struct stat_linux_syscall, st_size ) );
                #endif // X64OS
            }
            else
            {
                errno = 2;
                tracer.Trace( "  fill_pstat_windows failed\n" );
            }
#else // _WIN32
            tracer.Trace( "  sizeof struct stat: %d\n", (int) sizeof( struct stat ) );
            struct stat local_stat = {0};
            result = fstat( descriptor, & local_stat );
            if ( 0 == result )
            {
                // the syscall version of stat has similar fields but a different layout, so copy fields one by one

                #ifdef X64OS
                    struct stat_linux_syscall_x64 guest_stat = {};
                #elif defined( X32OS )
                    struct linux_syscall_x32_stat guest_stat = {};
                #else
                    struct stat_linux_syscall guest_stat = {};
                #endif
                auto * pout = &guest_stat;

                pout->st_dev = local_stat.st_dev;
                pout->st_ino = local_stat.st_ino;
                pout->st_mode = local_stat.st_mode;
                pout->st_nlink = local_stat.st_nlink;
                pout->st_uid = local_stat.st_uid;
                pout->st_gid = local_stat.st_gid;
                pout->st_rdev = local_stat.st_rdev;
                pout->st_size = local_stat.st_size;
                pout->st_blksize = local_stat.st_blksize;
                pout->st_blocks = local_stat.st_blocks;

                #ifdef __APPLE__
                    pout->st_atim.tv_sec = local_stat.st_atimespec.tv_sec;
                    pout->st_atim.tv_nsec = local_stat.st_atimespec.tv_nsec;
                    pout->st_mtim.tv_sec = local_stat.st_mtimespec.tv_sec;
                    pout->st_mtim.tv_nsec = local_stat.st_mtimespec.tv_nsec;
                    pout->st_ctim.tv_sec = local_stat.st_ctimespec.tv_sec;
                    pout->st_ctim.tv_nsec = local_stat.st_ctimespec.tv_nsec;
                #elif defined( __mc68000__ )
                    pout->st_atim.tv_sec = local_stat.st_atime;
                    pout->st_mtim.tv_sec = local_stat.st_mtime;
                    pout->st_ctim.tv_sec = local_stat.st_ctime;
                #else
                    pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                    pout->st_atim.tv_nsec = local_stat.st_atim.tv_nsec;
                    pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                    pout->st_mtim.tv_nsec = local_stat.st_mtim.tv_nsec;
                    pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                    pout->st_ctim.tv_nsec = local_stat.st_ctim.tv_nsec;
                #endif // !__APPLE__

                tracer.Trace( "  file size %d, mode %#x, isdir %s\n", (int) local_stat.st_size, local_stat.st_mode, S_ISDIR( local_stat.st_mode ) ? "yes" : "no" );
                pout->swap_endianness();
                memcpy( cpu.getmem( ACCESS_REG( REG_ARG1 ) ), &guest_stat, sizeof( guest_stat ) );
            }
            else
                tracer.Trace( "  fstat failed, error %d\n", errno );
#endif // !_WIN32

            update_result_errno( cpu, result );
            break;
        }
#ifdef X32OS
        case emulator_sys_ugetrlimit:
#endif
        case SYS_getrlimit:
            update_result_errno( cpu, guest_getrlimit( cpu, (uint32_t) ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ) ) );
            break;
        case SYS_gettimeofday:
        {
            REG_TYPE address = ACCESS_REG( REG_ARG0 );
            REG_TYPE timezone_address = ACCESS_REG( REG_ARG1 );
            int result = 0;
            if ( address )
            {
                timespec_syscall now;
                result = read_guest_clock( 0, now );
                if ( !result )
                {
#if defined( X32OS ) || defined( SPARCOS )
                    linux_timeval_x32 tv = { swap_endian32( (uint32_t) now.tv_sec ), swap_endian32( (uint32_t) ( now.tv_nsec / 1000 ) ) };
#else
                    linux_timeval tv = { swap_endian64( now.tv_sec ), swap_endian64( now.tv_nsec / 1000 ) };
#endif
                    result = store_guest( cpu, address, tv );
                }
            }
            if ( !result && timezone_address ) // Linux struct timezone: two 32-bit integers, UTC
                result = store_guest( cpu, timezone_address, uint64_t( 0 ) );
            update_result_errno( cpu, result );
            break;
        }
        case emulator_sys_signal:
        {
            // do nothing assuming happy path
            update_result_errno( cpu, 0 );
            break;
        }
        case SYS_wait4:
        {
            int result = guest_wait4( cpu, (int) ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ), (int) ACCESS_REG( REG_ARG2 ), ACCESS_REG( REG_ARG3 ) );
            update_result_errno( cpu, result );
            break;
        }
        case SYS_execve:
        {
            char * path = (char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            tracer.Trace( "    path: '%s'\n", path );
#ifdef _WIN32
            assert( false ); // determine if the target binary is 32 or 64 bit and invoke x32os or x64os to run it (if it's a static binary)
            int result = -1;
#else
            tracer.Trace( "    calling execve\n" );
            vector<char *> argv, envp;
            if ( load_guest_strings( cpu, ACCESS_REG( REG_ARG1 ), argv ) < 0 || load_guest_strings( cpu, ACCESS_REG( REG_ARG2 ), envp ) < 0 )
            {
                update_result_errno( cpu, -1 );
                break;
            }
            int result = execve( path, argv.data(), envp.data() ); // may be a 64-bit or a 32-bit process so the emulator can't for sure run it.
            assert( 0 != result ); // execve doesn't return on success
            tracer.Trace( "    result of execve: %d\n", result );
#endif
            update_result_errno( cpu, result );
            break;
        }
        case emulator_sys_fork:
        {
#ifdef _WIN32
            assert( false );
            // to do: write all of RAM and register values for the emulated app to disk and create new flag for the emulator to load and run one of those dumps.
            int result = -1;
#else
            int result = fork();
            tracer.Trace( "  result of fork: %#x\n", result );
#endif
            update_result_errno( cpu, result );
            break;
        }
        case SYS_clone3:
        {
#ifdef X32OS
            // Let glibc fall back to clone(), which reports unsupported threads.
            ACCESS_REG( REG_RESULT ) = (REG_TYPE) -38; // Linux ENOSYS
            break;
#else
            // glibc's posix_spawn()/system() use clone3 for a fast fork-then-exec
            // spawn. True CLONE_VM/CLONE_THREAD semantics (memory shared with the
            // parent until exec/exit, real thread creation) aren't implemented -
            // this behaves exactly like plain fork(): a real, independent
            // (copy-on-write) host child process. That's indistinguishable from
            // clone3's usual semantics for the spawn+exec pattern glibc actually
            // uses it for, since the child only runs a little setup code before
            // calling execve() or _exit(). Guest code that relies on genuine
            // shared memory across clone3 (e.g. real thread creation) isn't
            // supported - such a child never runs under the emulator at all.
            uint64_t flags; // struct clone_args starts with __u64 flags
            if ( load_guest( cpu, ACCESS_REG( REG_ARG0 ), flags ) < 0 ) { update_result_errno( cpu, -1 ); break; }
            flags = swap_endian64( flags );
            tracer.Trace( "  syscall command SYS_clone3, flags %#llx\n", flags );

#if !defined( _WIN32 ) && !defined( __mc68000__ )
            // CLONE_THREAD requires shared memory and cannot be approximated by fork.
            // Preserve the fork-then-exec path for process-spawning callers.
            if ( 0 == ( flags & 0x10000 ) ) // Linux CLONE_THREAD
            {
                int result = fork();
                tracer.Trace( "  result of clone3-as-fork: %#x\n", result );
                update_result_errno( cpu, result );
                break;
            }
#endif
            // Let libc fall back to clone(), or report unsupported threads.
            // Windows and the m68k newlib host cannot fork at all.
#ifdef SPARCOS
            errno = 90; // guest ENOSYS
#else
            errno = 38; // guest ENOSYS (different from macOS/Windows errno)
#endif
            update_result_errno( cpu, -1 );
            break;
#endif // X32OS
        }
        case emulator_sys_pipe:
        case SYS_pipe2:
        {
            int pipefd[ 2 ] = { -1, -1 };
#ifdef _WIN32
            assert( false );
            int result = -1;
#elif defined( __APPLE__ ) // no pipe2 on macOS
            int result = macos_pipe2( pipefd );
#else
            int flags = ( SYS_pipe2 == syscall_id ) ? (int) ACCESS_REG( REG_ARG1 ) : 0;
            int result = pipe2( pipefd, flags );
#endif //_WIN32
            if ( -1 != result )
            {
                uint32_t guest_fds[ 2 ] = { swap_endian32( (uint32_t) pipefd[ 0 ] ), swap_endian32( (uint32_t) pipefd[ 1 ] ) };
                result = store_guest( cpu, ACCESS_REG( REG_ARG0 ), guest_fds );
            }
            update_result_errno( cpu, result );
            break;
        }
        case SYS_lseek:
        {
            tracer.Trace( "  syscall command SYS_lseek\n" );
            int descriptor = (int) ACCESS_REG( REG_ARG0 );
            int64_t offset = (SIGNED_REG_TYPE) ACCESS_REG( REG_ARG1 );
            int64_t result = guest_seek( descriptor, offset, (int) ACCESS_REG( REG_ARG2 ) );
            if ( sizeof( REG_TYPE ) == 4 && result > INT32_MAX )
            {
                errno = EOVERFLOW;
                result = -1;
            }
            update_result_errno( cpu, (SIGNED_REG_TYPE) result );
            break;
        }
        case SYS_read:
        {
            int descriptor = (int) ACCESS_REG( REG_ARG0 );
            void * buffer = cpu.getmem( ACCESS_REG( REG_ARG1 ) );
            uint32_t buffer_size = (uint32_t) ACCESS_REG( REG_ARG2 );
            tracer.Trace( "  syscall command SYS_read. descriptor %d, buffer_size %u, buffer %llx\n", descriptor, buffer_size, ACCESS_REG( REG_ARG1 ) );

            if ( 0 == descriptor ) //&& 1 == buffer_size )
            {
#ifdef _WIN32
                int r = g_consoleConfig.linux_getch();
#else
                int r = g_consoleConfig.portable_getch();
#endif
                if ( EOF == r )
                {
                    ACCESS_REG( REG_RESULT ) = 0;
                    tracer.Trace( "  getch reached the end of file on stdin\n" );
                }
                else
                {
                    if ( ( 0 != ( g_termios.c_iflag & linux_ICRNL ) ) && ( 13 == r ) )
                    {
                        tracer.Trace( "  translating 13 CR to 10 LF\n" );
                        r = 10;
                    }

                    if ( isatty( 0 ) && ( 0 != ( g_termios.c_lflag & linux_ECHO ) ) )
                    {
                        int written = write( 1, &r, 1 );
                        tracer.Trace( "    echo written bytes: %u\n", written );
                    }

                    * (char *) buffer = (char) r;
                    ACCESS_REG( REG_RESULT ) = 1;
                    tracer.Trace( "  getch read character %u == '%c'\n", (uint8_t) r, printable( (uint8_t) r ) );
                }
                break;
            }
            else if ( timebaseFrequencyDescriptor == descriptor && buffer_size >= 8 )
            {
                uint64_t freq = 1000000000000; // nanoseconds, but the LPi4a is off by 3 orders of magnitude, so I replicate that bug here
                freq = swap_endian64( freq );
                memcpy( buffer, &freq, 8 );
                update_result_errno( cpu, 8 );
                break;
            }
            else if ( osreleaseDescriptor == descriptor && buffer_size >= 8 )
            {
                memcpy( buffer, "9.69", 5 );
                update_result_errno( cpu, 5 );
                break;
            }

            int result = read( descriptor, buffer, buffer_size );
            if ( result > 0 )
                tracer.TraceBinaryData( (uint8_t *) buffer, (int) get_min( (int) 0x100, result ), 4 );
            update_result_errno( cpu, result );
            break;
        }
        case SYS_write:
        {
            tracer.Trace( "  syscall command SYS_write. fd %lld, buf %llx, count %lld\n", (uint64_t) ACCESS_REG( REG_ARG0 ), (uint64_t) ACCESS_REG( REG_ARG1 ), (uint64_t) ACCESS_REG( REG_ARG2 ) );
            int descriptor = (int) ACCESS_REG( REG_ARG0 );
            uint8_t * p = (uint8_t *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
            REG_TYPE count = ACCESS_REG( REG_ARG2 );
            tracer.Trace( "    descriptor %d, pdata %p, count %u\n", descriptor, p, count );

            if ( 0 == descriptor ) // stdin
            {
                errno = EACCES;
                update_result_errno( cpu, -1 );
            }
            else
            {
                if ( 1 == descriptor || 2 == descriptor ) // stdout / stderr
                    tracer.Trace( "  writing '%.*s'\n", (int) count, p );

                tracer.TraceBinaryData( p, (uint32_t) count, 4 );
                size_t written;
#ifdef _WIN32
                if ( 1 == descriptor || 2 == descriptor ) // stdout / stderr
                    written = WinWrite( descriptor, p, (int) count );
                else
#endif
                written = write( descriptor, p, (int) count );
                update_result_errno( cpu, (REG_TYPE) written );
            }
            break;
        }
        case SYS_open:
        {
            tracer.Trace( "  syscall command SYS_open\n" );

            // a0: asciiz string of file to open. a1: flags. a2: mode

            const char * pname = (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            int flags = (int) ACCESS_REG( REG_ARG1 );
            int mode = (int) ACCESS_REG( REG_ARG2 );

            int original_flags = flags;
            tracer.Trace( "  open flags %x, mode %x, file %s\n", flags, mode, pname );
            flags = translate_open_flags( flags );

#ifdef _WIN32
            // bugbug: directory ignored and assumed to be local (-100)

            strcpy( acPath, pname );
            slash_to_backslash( acPath );

            bool opendir = is_o_directory_set( original_flags );
            int descriptor;
            tracer.Trace( "  opendir: %u\n", opendir );
            DWORD attr = GetFileAttributesA( acPath );
            if ( ( INVALID_FILE_ATTRIBUTES != attr ) && ( attr & FILE_ATTRIBUTE_DIRECTORY ) )
            {
                if ( INVALID_HANDLE_VALUE != g_hFindFirst )
                {
                    FindClose( g_hFindFirst );
                    g_hFindFirst = INVALID_HANDLE_VALUE;
                }
                strcpy( g_acFindFirstPattern, acPath );
                size_t len = strlen( g_acFindFirstPattern );
                if ( '\\' != g_acFindFirstPattern[ len - 1 ] )
                    strcat( g_acFindFirstPattern, "\\" );
                strcat( g_acFindFirstPattern, "*.*" );
                descriptor = findFirstDescriptor;
            }
            else
            {
#ifdef M68
                if ( is_o_creat_set( original_flags ) )
                    mode = _S_IREAD | _S_IWRITE; // __mc68000__ passes user-related flags that conflict with these flags
#endif //M68
                descriptor = windows_open( pname, flags, mode );
            }
#else // !_WIN32

            const char * pfilename = pname;

            if ( ! is_o_creat_set( original_flags ) )
                mode = 0; // mode is only defined if O_CREAT or O_TMPFILE are specified, and O_TMPFILE isn't defined for most platforms

            int descriptor = open( pfilename, flags, mode );
#endif //_WIN32

            tracer.Trace( "  result of open: descriptor: %d, mode %#x\n", descriptor, mode );
            update_result_errno( cpu, descriptor );
            break;
        }
        case SYS_close:
        {
            int descriptor = (int) ACCESS_REG( REG_ARG0 );
            tracer.Trace( "  syscall command SYS_close %d\n", descriptor );

            if ( descriptor >= 0 && descriptor <= 2 )
            {
                // built-in handle stdin, stdout, stderr -- ignore
                ACCESS_REG( REG_RESULT ) = 0;
            }
            else
            {
                int result = 0;
#ifdef _WIN32
                if ( findFirstDescriptor == descriptor )
                {
                    if ( INVALID_HANDLE_VALUE != g_hFindFirst )
                    {
                        FindClose( g_hFindFirst );
                        g_hFindFirst = INVALID_HANDLE_VALUE;
                        g_acFindFirstPattern[ 0 ] = 0;
                    }
                    update_result_errno( cpu, 0 );
                    break;
                }
                else if ( timebaseFrequencyDescriptor == descriptor || osreleaseDescriptor == descriptor )
                {
                    update_result_errno( cpu, 0 );
                    break;
                }
                else
#else
                if ( g_FindFirstDescriptor == descriptor )
                {
                    if ( 0 != g_FindFirst )
                    {
                        closedir( g_FindFirst );
                        g_FindFirst = 0;
                    }
                    g_FindFirstDescriptor = -1;
                    update_result_errno( cpu, 0 );
                    break;
                }
#endif
                result = close( descriptor );
                update_result_errno( cpu, result );
            }
            break;
        }
        case emulator_sys_getdents:
        {
            int result = 0;
            REG_TYPE descriptor = ACCESS_REG( REG_ARG0 );
            uint8_t * pentries = (uint8_t *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
            REG_TYPE count = ACCESS_REG( REG_ARG2 );
            tracer.Trace( "  pentries: %p, count %u\n", pentries, (uint32_t) count );
            struct linux_dirent_syscall * pcur = (struct linux_dirent_syscall *) pentries;
            memset( pentries, 0, count );

#ifdef _WIN32
            if ( ( findFirstDescriptor != descriptor ) || ( 0 == g_acFindFirstPattern[ 0 ] ) )
            {
                tracer.Trace( "  getdents on unexpected descriptor or FindFirst (%p) not open\n", g_hFindFirst );
                errno = EBADF;
                update_result_errno( cpu, -1 );
                break;
            }

            WIN32_FIND_DATAA fd = {0};

            if ( INVALID_HANDLE_VALUE == g_hFindFirst )
            {
                tracer.Trace( "findfirstfilea call, pattern '%s'\n", g_acFindFirstPattern );
                g_hFindFirst = FindFirstFileA( g_acFindFirstPattern, &fd );
                if ( INVALID_HANDLE_VALUE != g_hFindFirst )
                {
                    tracer.Trace( "  successfully opened FindFirst for pattern '%s'\n", g_acFindFirstPattern );

                    size_t len = strlen( fd.cFileName );
                    if ( ( count < sizeof( struct linux_dirent_syscall ) ) || ( len > ( count - sizeof( struct linux_dirent_syscall ) ) ) )
                    {
                        errno = EINVAL;
                        result = -1;
                    }
                    else
                    {
                        pcur->d_ino = 100; // fake
                        tracer.Trace( "  len: %zd, sizeof struct %zd\n", len, sizeof( struct linux_dirent_syscall ) );
                        size_t dname_off = offsetof( struct linux_dirent_syscall, d_name );
                        pcur->d_reclen = (uint16_t) ( dname_off + len + 1 + 1 ); // null termination on the string + file type
                        pcur->d_off = pcur->d_reclen;
                        strcpy( pcur->d_name, fd.cFileName );

                        if ( ( FILE_ATTRIBUTE_DIRECTORY & fd.dwFileAttributes ) && ( FILE_ATTRIBUTE_REPARSE_POINT & fd.dwFileAttributes ) && is_dir_symbolic_link( fd.cFileName ) )
                            pcur->settype( 10 ); // DT_LNK
                        else if ( FILE_ATTRIBUTE_DIRECTORY & fd.dwFileAttributes )
                            pcur->settype( 4 ); // DT_DIR
                        else
                            pcur->settype( 8 ); // DT_REG

                        tracer.Trace( "  wrote '%s' into the entry. d_reclen %d, d_off %d, d_type %d\n", pcur->d_name, pcur->d_reclen, pcur->d_off, pcur->gettype() );
                        result = pcur->d_reclen;
                        pcur->swap_endianness();
                    }
                }
                else
                {
                    tracer.Trace( "find first failed error %d\n", GetLastError() );
                    errno = EINVAL;
                    result = -1;
                }
            }
            else
            {
                // find next here

                BOOL found = FindNextFileA( g_hFindFirst, &fd );
                if ( found )
                {
                    size_t len = strlen( fd.cFileName );
                    if ( ( count < sizeof( struct linux_dirent_syscall ) ) || ( len > ( count - sizeof( struct linux_dirent_syscall ) ) ) )
                    {
                        errno = ENOENT;
                        result = -1;
                    }
                    else
                    {
                        pcur->d_ino = 100; // fake
                        tracer.Trace( "  len: %zd, sizeof struct %zd\n", len, sizeof( struct linux_dirent_syscall ) );
                        size_t dname_off = offsetof( struct linux_dirent_syscall, d_name );
                        pcur->d_reclen = (uint16_t) ( dname_off + len + 1 + 1 );
                        pcur->d_off = pcur->d_reclen;
                        strcpy( pcur->d_name, fd.cFileName );

                        if ( ( FILE_ATTRIBUTE_DIRECTORY & fd.dwFileAttributes ) && ( FILE_ATTRIBUTE_REPARSE_POINT & fd.dwFileAttributes ) && is_dir_symbolic_link( fd.cFileName ) )
                            pcur->settype( 10 ); // DT_LNK
                        else if ( FILE_ATTRIBUTE_DIRECTORY & fd.dwFileAttributes )
                            pcur->settype( 4 ); // DT_DIR
                        else
                            pcur->settype( 8 ); // DT_REG

                        tracer.Trace( "  wrote '%s' into the entry. d_reclen %d, d_off %d, d_type %d\n", pcur->d_name, pcur->d_reclen, pcur->d_off, pcur->gettype() );
                        tracer.TraceBinaryData( (uint8_t *) pcur, pcur->d_reclen, 4 );
                        result = pcur->d_reclen;
                        pcur->swap_endianness();
                    }
                }
                else
                {
                    tracer.Trace( "  out of next files\n" );
                    FindClose( g_hFindFirst );
                    g_hFindFirst = INVALID_HANDLE_VALUE;
                    g_acFindFirstPattern[ 0 ] = 0;
                    result = 0; // nothing left
                }
            }
#else
            tracer.Trace( "  g_FindFirstDescriptor: %d, g_FindFirst: %p\n", g_FindFirstDescriptor, g_FindFirst );

            if ( g_FindFirstDescriptor != descriptor )
            {
                if ( 0 != g_FindFirst )
                {
                    closedir( g_FindFirst );
                    g_FindFirst = 0;
                }
                g_FindFirstDescriptor = descriptor;
                g_FindFirst = fdopendir( descriptor );
            }

            if ( 0 == g_FindFirst )
            {
                errno = EBADF;
                g_FindFirstDescriptor = -1;
                update_result_errno( cpu, -1 );
                break;
            }

            struct dirent * pent = readdir( g_FindFirst );
            if ( 0 != pent )
            {
                tracer.Trace( "  readdir returned '%s'\n", pent->d_name );
                size_t len = strlen( pent->d_name );
                if ( ( count < sizeof( struct linux_dirent_syscall ) ) || ( len > ( count - sizeof( struct linux_dirent_syscall ) ) ) )
                {
                    errno = EINVAL;
                    result = -1;
                }
                else
                {
                    pcur->d_ino = 100; // fake
                    tracer.Trace( "  len: %d, sizeof struct %d\n", (int) len, (int) sizeof( struct linux_dirent_syscall ) );
                    size_t dname_off = offsetof( struct linux_dirent_syscall, d_name );
                    tracer.Trace( "  d_name offset in the struct: %d\n", (int) dname_off );
                    pcur->d_reclen = dname_off + len + 1 + 1;
                    tracer.Trace( "  reclen in the struct: %d\n", (int) pcur->d_reclen );
                    pcur->d_off = pcur->d_reclen;
                    strcpy( pcur->d_name, pent->d_name );
                    pcur->settype( pent->d_type );

                    tracer.Trace( "  wrote '%s' into the entry. d_reclen %d, d_off %d, d_type %#x\n", pcur->d_name, (int) pcur->d_reclen, (int) pcur->d_off, pcur->gettype() );
                    tracer.TraceBinaryData( (uint8_t *) pcur, pcur->d_reclen, 4 );
                    result = pcur->d_reclen;
                    pcur->swap_endianness();
                }
            }
            else
            {
                tracer.Trace( "  readdir returned 0, so there are no more files in the enumeration\n" );
                result = 0;
            }
#endif
            update_result_errno( cpu, result );
            break;
        }
        case SYS_getdents64:
        {
            int result = 0;
            REG_TYPE descriptor = ACCESS_REG( REG_ARG0 );
            uint8_t * pentries = (uint8_t *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
            REG_TYPE count = ACCESS_REG( REG_ARG2 );
            tracer.Trace( "  pentries: %p, count %u, descriptor %p\n", pentries, (uint32_t) count, descriptor );
            struct linux_dirent64_syscall * pcur = (struct linux_dirent64_syscall *) pentries;
            memset( pentries, 0, count );

            if ( 0 == count ) // glibc does this on amd64. it's a success case
            {
                update_result_errno( cpu, 0 );
                break;
            }

#ifdef _WIN32
            if ( ( findFirstDescriptor != descriptor ) || ( 0 == g_acFindFirstPattern[ 0 ] ) )
            {
                tracer.Trace( "  getdents on unexpected descriptor or FindFirst (%p) not open\n", g_hFindFirst );
                errno = EBADF;
                update_result_errno( cpu, -1 );
                break;
            }

            WIN32_FIND_DATAA fd = {0};

            if ( INVALID_HANDLE_VALUE == g_hFindFirst )
            {
                tracer.Trace( "findfirstfilea call, pattern '%s'\n", g_acFindFirstPattern );
                g_hFindFirst = FindFirstFileA( g_acFindFirstPattern, &fd );
                if ( INVALID_HANDLE_VALUE != g_hFindFirst )
                {
                    tracer.Trace( "  successfully opened FindFirst for pattern '%s'\n", g_acFindFirstPattern );

                    size_t len = strlen( fd.cFileName );
                    if ( ( count < sizeof( struct linux_dirent64_syscall ) ) || ( len > ( count - sizeof( struct linux_dirent64_syscall ) ) ) )
                    {
                        errno = EINVAL;
                        result = -1;
                    }
                    else
                    {
                        pcur->d_ino = 100; // fake
                        tracer.Trace( "  len: %zd, sizeof struct %zd\n", len, sizeof( struct linux_dirent64_syscall ) );
                        size_t dname_off = offsetof( struct linux_dirent64_syscall, d_name );
                        pcur->d_reclen = (uint16_t) ( dname_off + len + 1 );
                        pcur->d_off = pcur->d_reclen;
                        strcpy( pcur->d_name, fd.cFileName );

                        if ( ( FILE_ATTRIBUTE_DIRECTORY & fd.dwFileAttributes ) && ( FILE_ATTRIBUTE_REPARSE_POINT & fd.dwFileAttributes ) && is_dir_symbolic_link( fd.cFileName ) )
                            pcur->d_type = 10; // DT_LNK
                        else if ( FILE_ATTRIBUTE_DIRECTORY & fd.dwFileAttributes )
                            pcur->d_type = 4; // DT_DIR
                        else
                            pcur->d_type = 8; // DT_REG

                        tracer.Trace( "  wrote '%s' into the entry. d_reclen %d, d_off %d, d_type %d\n", pcur->d_name, pcur->d_reclen, pcur->d_off, pcur->d_type );
                        result = pcur->d_reclen;
                        pcur->swap_endianness();
                    }
                }
                else
                {
                    tracer.Trace( "find first failed error %d\n", GetLastError() );
                    errno = EINVAL;
                    result = -1;
                }
            }
            else
            {
                // find next here

                BOOL found = FindNextFileA( g_hFindFirst, &fd );
                if ( found )
                {
                    size_t len = strlen( fd.cFileName );
                    if ( ( count < sizeof( struct linux_dirent64_syscall ) ) || ( len > ( count - sizeof( struct linux_dirent64_syscall ) ) ) )
                    {
                        errno = ENOENT;
                        result = -1;
                    }
                    else
                    {
                        pcur->d_ino = 100; // fake
                        tracer.Trace( "  len: %zd, sizeof struct %zd\n", len, sizeof( struct linux_dirent64_syscall ) );
                        size_t dname_off = offsetof( struct linux_dirent64_syscall, d_name );
                        pcur->d_reclen = (uint16_t) ( dname_off + len + 1 );
                        pcur->d_off = pcur->d_reclen;
                        strcpy( pcur->d_name, fd.cFileName );

                        if ( ( FILE_ATTRIBUTE_DIRECTORY & fd.dwFileAttributes ) && ( FILE_ATTRIBUTE_REPARSE_POINT & fd.dwFileAttributes ) && is_dir_symbolic_link( fd.cFileName ) )
                            pcur->d_type = 10; // DT_LNK
                        else if ( FILE_ATTRIBUTE_DIRECTORY & fd.dwFileAttributes )
                            pcur->d_type = 4; // DT_DIR
                        else
                            pcur->d_type = 8; // DT_REG

                        tracer.Trace( "  wrote '%s' into the entry. d_reclen %d, d_off %d, d_type %d\n", pcur->d_name, pcur->d_reclen, pcur->d_off, pcur->d_type );
                        result = pcur->d_reclen;
                    }
                }
                else
                {
                    tracer.Trace( "  out of next files\n" );
                    FindClose( g_hFindFirst );
                    g_hFindFirst = INVALID_HANDLE_VALUE;
                    g_acFindFirstPattern[ 0 ] = 0;
                    result = 0; // nothing left
                }
            }
#else
            tracer.Trace( "  g_FindFirstDescriptor: %d, g_FindFirst: %p, descriptor: %p\n", g_FindFirstDescriptor, g_FindFirst, descriptor );

            if ( g_FindFirstDescriptor != descriptor )
            {
                if ( 0 != g_FindFirst )
                {
                    closedir( g_FindFirst );
                    g_FindFirst = 0;
                }
                g_FindFirstDescriptor = descriptor;
                g_FindFirst = fdopendir( descriptor );
            }

            if ( 0 == g_FindFirst )
            {
                tracer.Trace( "  no g_FindFirst\n" );
                errno = EBADF;
                g_FindFirstDescriptor = -1;
                update_result_errno( cpu, -1 );
                break;
            }

            struct dirent * pent = readdir( g_FindFirst );
            if ( 0 != pent )
            {
                tracer.Trace( "  readdir returned '%s'\n", pent->d_name );
                size_t len = strlen( pent->d_name );
                if ( ( count < sizeof( struct linux_dirent64_syscall ) ) || ( len > ( count - sizeof( struct linux_dirent64_syscall ) ) ) )
                {
                    errno = EINVAL;
                    result = -1;
                }
                else
                {
                    pcur->d_ino = 100; // fake
                    tracer.Trace( "  len: %d, sizeof struct %d\n", (int) len, (int) sizeof( struct linux_dirent64_syscall ) );
                    size_t dname_off = offsetof( struct linux_dirent64_syscall, d_name );
                    tracer.Trace( "  d_name offset in the struct: %d\n", (int) dname_off );
                    pcur->d_reclen = dname_off + len + 1;
                    tracer.Trace( "  reclen in the struct: %d\n", (int) pcur->d_reclen );
                    pcur->d_off = pcur->d_reclen;
                    strcpy( pcur->d_name, pent->d_name );
                    pcur->d_type = pent->d_type;

                    tracer.Trace( "  wrote '%s' into the entry. d_reclen %d, d_off %d, d_type %#x\n", pcur->d_name, (int) pcur->d_reclen, (int) pcur->d_off, pcur->d_type );
                    result = pcur->d_reclen;
                    pcur->swap_endianness();
                }
            }
            else
            {
                tracer.Trace( "  readdir returned 0, so there are no more files in the enumeration\n" );
                result = 0;
            }
#endif
            update_result_errno( cpu, result );
            break;
        }
        case SYS_brk:
        {
            REG_TYPE original = g_brk_offset;
            REG_TYPE ask = ACCESS_REG( REG_ARG0 );
            if ( 0 == ask )
                ACCESS_REG( REG_RESULT ) = cpu.get_vm_address( g_brk_offset );
            else
            {
                REG_TYPE ask_offset = ask - g_base_address;
                tracer.Trace( "  ask_offset %llx, g_end_of_data %llx, bottom_of_stack %llx\n", (uint64_t) ask_offset, (uint64_t) g_end_of_data, (uint64_t) g_bottom_of_stack );

                if ( ask_offset >= g_end_of_data && ask_offset < g_bottom_of_stack )
                {
                    g_brk_offset = cpu.getoffset( ask );
                    if ( g_brk_offset > g_highwater_brk )
                        g_highwater_brk = g_brk_offset;
#if defined( X64OS ) || defined( X32OS ) // as far as I can tell x32 and x64 are the only platforms that requires the ask to be in the result on return
                    ACCESS_REG( REG_RESULT ) = ask;
#endif
                }
                else
                {
                    tracer.Trace( "  allocation request was too large, failing it by returning current brk\n" );
                    ACCESS_REG( REG_RESULT ) = cpu.get_vm_address( g_brk_offset );
                }
            }

            tracer.Trace( "  SYS_brk. ask %llx, current brk %llx, new brk %llx, result in return register %llx\n",
                          (uint64_t) ask, (uint64_t) original, (uint64_t) g_brk_offset, (uint64_t) ACCESS_REG( REG_RESULT ) );
            break;
        }
        case SYS_munmap:
        {
            REG_TYPE address = ACCESS_REG( REG_ARG0 );
            REG_TYPE length = ACCESS_REG( REG_ARG1 );
            length = round_up( length, (REG_TYPE) 4096 );

            bool ok = g_mmap.free( address, length );
            if ( ok )
                update_result_errno( cpu, 0 );
            else
            {
                errno = EINVAL;
                update_result_errno( cpu, -1 );
            }

            break;
        }
        case SYS_mremap:
        {
            REG_TYPE address = ACCESS_REG( REG_ARG0 );
            REG_TYPE old_length = ACCESS_REG( REG_ARG1 );
            REG_TYPE new_length = ACCESS_REG( REG_ARG2 );
            int flags = (int) ACCESS_REG( REG_ARG3 );

            if ( 0 != ( new_length & 0xfff ) )
            {
                tracer.Trace( "  warning: mremap allocation new length isn't 4k-page aligned\n" );
                new_length = round_up( new_length, (REG_TYPE) 4096 );
            }

            old_length = round_up( old_length, (REG_TYPE) 4096 );

            // flags: MREMAP_MAYMOVE = 1, MREMAP_FIXED = 2, MREMAP_DONTUNMAP = 3. Ignore them all

            SIGNED_REG_TYPE result = (SIGNED_REG_TYPE) g_mmap.resize( address, old_length, new_length, ( 1 == flags ) );
            if ( 0 != result )
                update_result_errno( cpu, result );
            else
            {
                errno = ENOMEM;
                update_result_errno( cpu, -1 );
            }

            break;
        }
        case SYS_clone:
        {
            // can't create a new process or thread with this emulator

            errno = EACCES;
            update_result_errno( cpu, -1 );
            break;
        }
        case emulator_sys_rand: // rand64. returns an unsigned random number in a0
        {
            tracer.Trace( "  syscall command generate random number\n" );
            ACCESS_REG( REG_RESULT ) = (REG_TYPE) rand64();
            break;
        }
        case emulator_sys_print_double: // print_double in a0
        {
            tracer.Trace( "  syscall command print double in a0\n" );
            double d;
            memcpy( &d, &ACCESS_REG( REG_ARG0 ), sizeof d );
            printf( "%lf", d );
            fflush( stdout );
            update_result_errno( cpu, 0 );
            break;
        }
        case emulator_sys_trace_instructions:
        {
            tracer.Trace( "  syscall command trace_instructions %d\n", ACCESS_REG( REG_ARG0 ) );
#if !defined( _WIN32 ) && !defined( __APPLE__ ) // only on Linux can there be a parent emulator
            uint64_t v = ACCESS_REG( REG_ARG0 );
            syscall( 0x2002, 0 != v );
#endif
            ACCESS_REG( REG_RESULT ) = cpu.trace_instructions( 0 != ACCESS_REG( REG_ARG0 ) );
            break;
        }
        case SYS_mmap:
        case emulator_sys_mmap2:
        {
            // The gnu c runtime is ok with this failing -- it just allocates memory instead probably assuming it's an embedded system.
            // Same for the gnu runtime with Rust.
            // The Go runtime maps a large range then uses mmap with MAP_FIXED to re-allocate portions, along with hole-punching munmap
            REG_TYPE addr_hint;
            size_t length, offset;
            int prot, flags, fd;

#ifdef X32OS
            if ( SYS_mmap == syscall_id )
            {
                struct mmap_args_x86 args;
                if ( load_guest( cpu, ACCESS_REG( REG_ARG0 ), args ) < 0 ) { update_result_errno( cpu, -1 ); break; }
                args.swap_endianness();
                addr_hint = args.addr;
                length = args.len;
                prot = (int) args.prot;
                flags = (int) args.flags;
                fd = (int) args.fd;
                offset = (size_t) args.offset;
            }
            else
#endif //X32OS
            {
                addr_hint = ACCESS_REG( REG_ARG0 );
                length = ACCESS_REG( REG_ARG1 );
                prot = (int) ACCESS_REG( REG_ARG2 );
                flags = (int) ACCESS_REG( REG_ARG3 );
                fd = (int) ACCESS_REG( REG_ARG4 );
                offset = (size_t) ACCESS_REG( REG_ARG5 );
#ifdef X32OS
                offset *= 4096;
#endif
            }

            tracer.Trace( "  SYS_mmap. addr_hint %llx, length %zd, protection %#x, flags %#x, fd %d, offset %zd\n", (uint64_t) addr_hint, length, prot, flags, fd, offset );

            if ( 0 != ( length & 0xfff ) )
            {
                // golang does this. golang runtime is kinda funny.
                tracer.Trace( "  warning: mmap allocation length isn't 4k-page aligned\n" );
                length = round_up( length, (size_t) 4096 );
            }

            // addr_hint is ignored. If MAP_FIXED is specified, it'll fail below.

            if ( 0 == ( length & 0xfff ) )
            {
                // 2 == MAP_PRIVATE, 0x20 == MAP_ANONYMOUS, 0x10 = MAP_FIXED
                bool fixed = ( 0 != ( 0x10 & flags ) );

                if ( 0x22 == ( 0x22 & flags ) )
                {
                    SIGNED_REG_TYPE result = (SIGNED_REG_TYPE) g_mmap.allocate( addr_hint, length, fixed );
                    if ( 0 != result )
                    {
                        update_result_errno( cpu, result );
                        break;
                    }
                }
                else
                    tracer.Trace( "  error: mmap flags %#x aren't supported\n", flags );
            }
            else
                tracer.Trace( "  error mmap length isn't 4k-page-aligned\n" );

            tracer.Trace( "  mmap failed\n" );
            errno = ENOMEM;
            update_result_errno( cpu, -1 );
            break;
        }
        case SYS_openat:
        {
            tracer.Trace( "  syscall command SYS_openat\n" );

            // a0: directory. a1: asciiz string of file to open. a2: flags. a3: mode
            int directory = (int) ACCESS_REG( REG_ARG0 );

#ifdef __APPLE__
            if ( -100 == directory )
                directory = -2; // Linux vs. MacOS
#endif //__APPLE__
            const char * pname = (const char *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
            int flags = (int) ACCESS_REG( REG_ARG2 );
            int mode = (int) ACCESS_REG( REG_ARG3 );
            int64_t descriptor = 0;
            tracer.Trace( "  open dir %d, flags %x, mode %x, file '%s'\n", directory, flags, mode, pname );
            int original_flags = flags;
            flags = translate_open_flags( flags );

            if ( !strcmp( pname, "/proc/device-tree/cpus/timebase-frequency" ) )
            {
                descriptor = timebaseFrequencyDescriptor;
                update_result_errno( cpu, (int) descriptor );
                break;
            }

            if ( !strcmp( pname, "/proc/sys/kernel/osrelease" ) )
            {
                descriptor = osreleaseDescriptor;
                update_result_errno( cpu, (int) descriptor );
                break;
            }

#ifdef _WIN32
            bool opendir = is_o_directory_set( original_flags );
            tracer.Trace( "  opendir: %u\n", opendir );

            // bugbug: directory ignored and assumed to be local (-100)

            strcpy( acPath, pname );
            slash_to_backslash( acPath );

            DWORD attr = GetFileAttributesA( acPath );
            if ( ( INVALID_FILE_ATTRIBUTES != attr ) && ( attr & FILE_ATTRIBUTE_DIRECTORY ) )
            {
                if ( INVALID_HANDLE_VALUE != g_hFindFirst )
                {
                    FindClose( g_hFindFirst );
                    g_hFindFirst = INVALID_HANDLE_VALUE;
                }
                strcpy( g_acFindFirstPattern, acPath );
                size_t len = strlen( g_acFindFirstPattern );
                if ( '\\' != g_acFindFirstPattern[ len - 1 ] )
                    strcat( g_acFindFirstPattern, "\\" );
                strcat( g_acFindFirstPattern, "*.*" );
                descriptor = findFirstDescriptor;
            }
            else
            {
#ifdef M68
                if ( is_o_creat_set( original_flags ) )
                    mode = _S_IREAD | _S_IWRITE; // __mc68000__ passes user-related flags that conflict with these flags
#endif //M68
                tracer.Trace( "  final name %s, flags %#x, mode %#x\n", pname, flags, mode );
                descriptor = windows_open( pname, flags, mode );
            }
#else // _WIN32

            tracer.Trace( "  final directory %d, flags %#x, mode %#x passed to openat\n", directory, flags, mode );
            descriptor = openat( directory, pname, flags, mode );
#endif // _WIN32
            update_result_errno( cpu, (int) descriptor );
            break;
        }
        case SYS_sysinfo:
        {
#if defined( SPARCOS ) || defined( M68 ) || defined( X32OS )
            sysinfo_syscall32 info = {};
#else
            sysinfo_syscall64 info = {};
#endif
#if defined( _WIN32 ) || defined( __APPLE__ ) || defined( __mc68000__ )
            info.uptime = 666;
            info.totalram = info.freeram = 1024 * 1024;
            info.procs = 69;
            info.mem_unit = 1;
#else
            struct sysinfo si;
            if ( sysinfo( &si ) < 0 )
            {
                update_result_errno( cpu, -1 );
                break;
            }
            info.uptime = (REG_TYPE) si.uptime;
            for ( int i = 0; i < 3; ++i ) info.loads[i] = (REG_TYPE) si.loads[i];
            // Scale memory counts together, so a 32-bit guest sees the same
            // capacity even when the host reports more than 4 GiB in bytes.
            unsigned shift = 0;
            info.mem_unit = si.mem_unit;
            uint64_t largest = max( (uint64_t) si.totalram, (uint64_t) si.totalswap );
            while ( sizeof( REG_TYPE ) == 4 && ( largest >> shift ) > UINT32_MAX )
            {
                ++shift;
                info.mem_unit *= 2;
            }
            info.totalram = (REG_TYPE) ( si.totalram >> shift );
            info.freeram = (REG_TYPE) ( si.freeram >> shift );
            info.sharedram = (REG_TYPE) ( si.sharedram >> shift );
            info.bufferram = (REG_TYPE) ( si.bufferram >> shift );
            info.totalswap = (REG_TYPE) ( si.totalswap >> shift );
            info.freeswap = (REG_TYPE) ( si.freeswap >> shift );
            info.totalhigh = (REG_TYPE) ( si.totalhigh >> shift );
            info.freehigh = (REG_TYPE) ( si.freehigh >> shift );
            info.procs = si.procs;
#endif
            info.swap_endianness();
            int result = store_guest( cpu, ACCESS_REG( REG_ARG0 ), info );
            update_result_errno( cpu, result );
            break;
        }
        case SYS_newfstatat:
        {
#if 0
            tracer.Trace( "  offsetof st_dev: %d\n", (int) offsetof( struct stat_linux_syscall, st_dev ) );
            tracer.Trace( "  offsetof st_ino: %d\n", (int) offsetof( struct stat_linux_syscall, st_ino ) );
            tracer.Trace( "  offsetof st_nlink: %d\n", (int) offsetof( struct stat_linux_syscall, st_nlink ) );
            tracer.Trace( "  offsetof st_mode: %d\n", (int) offsetof( struct stat_linux_syscall, st_mode ) );
            tracer.Trace( "  offsetof st_uid: %d\n", (int) offsetof( struct stat_linux_syscall, st_uid ) );
            tracer.Trace( "  offsetof st_gid: %d\n", (int) offsetof( struct stat_linux_syscall, st_gid ) );
            tracer.Trace( "  offsetof st_rdev: %d\n", (int) offsetof( struct stat_linux_syscall, st_rdev ) );
            tracer.Trace( "  offsetof st_size: %d\n", (int) offsetof( struct stat_linux_syscall, st_size ) );
#endif

            const char * path = (char *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
            tracer.Trace( "  syscall command SYS_newfstatat, id %lld, path '%s', flags %llx\n", (uint64_t) ACCESS_REG( REG_ARG0 ), path, (uint64_t) ACCESS_REG( REG_ARG3 ) );
            int descriptor = (int) ACCESS_REG( REG_ARG0 );
            int result = 0;

#ifdef _WIN32
            // ignore the folder argument on Windows
            struct stat_linux_syscall local_stat = {0};
            result = fill_pstat_windows( descriptor, & local_stat, path );
            if ( 0 == result )
            {
                #ifdef X64OS
                    struct stat_linux_syscall_x64 * pout = (struct stat_linux_syscall_x64 *) cpu.getmem( ACCESS_REG( REG_ARG2 ) );
                    pout->st_dev = local_stat.st_dev;
                    pout->st_ino = local_stat.st_ino;
                    pout->st_mode = local_stat.st_mode;
                    pout->st_nlink = local_stat.st_nlink;
                    pout->st_uid = local_stat.st_uid;
                    pout->st_gid = local_stat.st_gid;
                    pout->st_rdev = local_stat.st_rdev;
                    pout->st_size = local_stat.st_size;
                    pout->st_blksize = local_stat.st_blksize;
                    pout->st_blocks = local_stat.st_blocks;
                    pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                    pout->st_atim.tv_nsec = local_stat.st_atim.tv_nsec;
                    pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                    pout->st_mtim.tv_nsec = local_stat.st_mtim.tv_nsec;
                    pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                    pout->st_ctim.tv_nsec = local_stat.st_ctim.tv_nsec;
                    tracer.Trace( "  file size in bytes: %d, offsetof st_size: %d\n", (int) pout->st_size, (int) offsetof( struct stat_linux_syscall_x64, st_size ) );
                    pout->swap_endianness();
                    tracer.Trace( "post-swap mode: %#x\n", pout->st_mode );
                #else // X64OS
                    size_t cbStat = sizeof( struct stat_linux_syscall );
                    tracer.Trace( "  file size in bytes: %d, offsetof st_size: %d\n", (int) local_stat.st_size, (int) offsetof( struct stat_linux_syscall, st_size ) );
                    tracer.Trace( "  offsetof st_mode: %d\n", (int) offsetof( struct stat_linux_syscall, st_mode ) );
                    tracer.Trace( "  offsetof st_blksize: %d\n", (int) offsetof( struct stat_linux_syscall, st_blksize ) );
                    tracer.Trace( "  st_dev: %#lx\n", local_stat.st_dev );
                    tracer.Trace( "  st_ino: %#lx\n", local_stat.st_ino );
                    tracer.Trace( "  st_mode: %#x\n", local_stat.st_mode );
                    tracer.Trace( "  st_nlink: %#x\n", local_stat.st_nlink );
                    tracer.Trace( "  st_uid: %#x\n", local_stat.st_uid );
                    tracer.Trace( "  st_gid: %#x\n", local_stat.st_gid );
                    tracer.Trace( "  st_rdev: %#lx\n", local_stat.st_rdev );
                    tracer.Trace( "  st_size: %#lx\n", local_stat.st_size );
                    tracer.Trace( "  st_blksize: %#llx\n", local_stat.st_blksize );

                    local_stat.swap_endianness();
                    memcpy( cpu.getmem( ACCESS_REG( REG_ARG2 ) ), & local_stat, cbStat );
                #endif // X64OS
            }
            else
                tracer.Trace( "  fill_pstat_windows failed\n" );
#else //_WIN32
            tracer.Trace( "  sizeof struct stat: %zd\n", sizeof( struct stat ) );
            struct stat local_stat = {0};
            int flags = (int) ACCESS_REG( REG_ARG3 );
            #ifdef __APPLE__
                if ( -100 == descriptor ) // current directory
                    descriptor = -2;
                if ( EMULATOR_AT_SYMLINK_NOFOLLOW & flags )
                    flags = AT_SYMLINK_NOFOLLOW; // 0x20 instead of 0x100 on macOS
                else if ( EMULATOR_AT_SYMLINK_FOLLOW & flags )
                    flags = AT_SYMLINK_FOLLOW; // 0x40 instead of 0x400 on macOS
                else
                    flags = 0; // no other flags are supported on macOS
                tracer.Trace( "  translated flags for MacOS: %x\n", flags );
                if ( 0 == path[ 0 ] )
                    result = fstat( descriptor, & local_stat );
                else
                    result = fstatat( descriptor, path, & local_stat, flags );
            #else //__APPLE__
                result = fstatat( descriptor, path, & local_stat, flags );
            #endif //__APPLE__

            if ( 0 == result )
            {
                // the syscall version of stat has similar fields but a different layout, so copy fields one by one

                tracer.Trace( "  file size in bytes: %d, offsetof st_size: %d\n", (int) local_stat.st_size, (int) offsetof( struct stat_linux_syscall, st_size ) );
                tracer.Trace( "  local mode: %#x\n", local_stat.st_mode );

                #ifdef X64OS
                    struct stat_linux_syscall_x64 guest_stat = {};
                    tracer.Trace( "  using struct stat_linux_syscall_x64\n" );
                #else
                    struct stat_linux_syscall guest_stat = {};
                    tracer.Trace( "  using struct stat_linux_syscall\n" );
                #endif
                auto * pout = &guest_stat;

                pout->st_dev = local_stat.st_dev;
                pout->st_ino = local_stat.st_ino;
                pout->st_mode = local_stat.st_mode;
                pout->st_nlink = local_stat.st_nlink;
                pout->st_uid = local_stat.st_uid;
                pout->st_gid = local_stat.st_gid;

                #ifndef X64OS
                    if ( 2 == sizeof( local_stat.st_rdev ) )
                        pout->st_rdev = (uint16_t) local_stat.st_rdev; // on 68000 rdev is an int16_t. avoid sign extension
                    else if ( 4 == sizeof( local_stat.st_rdev ) )
                        pout->st_rdev = (uint32_t) local_stat.st_rdev;
                    else
                        pout->st_rdev = local_stat.st_rdev;
                #endif

                pout->st_size = local_stat.st_size;
                pout->st_blksize = local_stat.st_blksize;
                pout->st_blocks = local_stat.st_blocks;

                #if defined( __APPLE__ )
                    pout->st_atim.tv_sec = local_stat.st_atimespec.tv_sec;
                    pout->st_atim.tv_nsec = local_stat.st_atimespec.tv_nsec;
                    pout->st_mtim.tv_sec = local_stat.st_mtimespec.tv_sec;
                    pout->st_mtim.tv_nsec = local_stat.st_mtimespec.tv_nsec;
                    pout->st_ctim.tv_sec = local_stat.st_ctimespec.tv_sec;
                    pout->st_ctim.tv_nsec = local_stat.st_ctimespec.tv_nsec;
                #elif defined( __mc68000__ )
                    pout->st_atim.tv_sec = local_stat.st_atime;
                    pout->st_mtim.tv_sec = local_stat.st_mtime;
                    pout->st_ctim.tv_sec = local_stat.st_ctime;
                #else
                    pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                    pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                    pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;

                    pout->st_atim.tv_nsec = local_stat.st_atim.tv_nsec;
                    pout->st_mtim.tv_nsec = local_stat.st_mtim.tv_nsec;
                    pout->st_ctim.tv_nsec = local_stat.st_ctim.tv_nsec;
                #endif // __APPLE__ || __mc68000__

                tracer.Trace( "  sizeof output structure: %u\n", (int) sizeof( *pout ) );
                tracer.Trace( "  file size %zd, isdir %s\n", local_stat.st_size, S_ISDIR( local_stat.st_mode ) ? "yes" : "no" );
                tracer.Trace( "  pre-swap file size %d, mode %#x, isdir %s\n", (int) local_stat.st_size, local_stat.st_mode, S_ISDIR( local_stat.st_mode ) ? "yes" : "no" );
                pout->swap_endianness();
                memcpy( cpu.getmem( ACCESS_REG( REG_ARG2 ) ), &guest_stat, sizeof( guest_stat ) );
                tracer.Trace( "  post-swap file size %d, mode %#x\n", (int) pout->st_size, pout->st_mode );
            }
#endif //_WIN32
            update_result_errno( cpu, result );
            break;
        }
        case SYS_chdir:
        {
            const char * path = (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            tracer.Trace( "  syscall command SYS_chdir path %s\n", path );
#ifdef _WIN32
            int result = _chdir( path );
#else
            int result = chdir( path );
#endif
            update_result_errno( cpu, result );
            break;
        }
        case SYS_mkdir:
        {
            int directory = -100;
            const char * path = (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
#ifdef _WIN32 // on windows ignore the directory and mode arguments
            tracer.Trace( "  syscall command SYS_mkdir path %s\n", path );
            int result = _mkdir( path );
#else
#ifdef __APPLE__
            if ( -100 == directory )
                directory = -2;
#endif
            mode_t mode = (mode_t) ACCESS_REG( REG_ARG1 );
            tracer.Trace( "  syscall command SYS_mkdir dir %d, path %s, mode %x\n", directory, path, mode );
            int result = mkdirat( directory, path, mode );
#endif
            update_result_errno( cpu, result );
            break;
        }
        case SYS_mkdirat:
        {
            int directory = (int) ACCESS_REG( REG_ARG0 );
            const char * path = (const char *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
#ifdef _WIN32 // on windows ignore the directory and mode arguments
            tracer.Trace( "  syscall command SYS_mkdirat path %s\n", path );
            int result = _mkdir( path );
#else
#ifdef __APPLE__
            if ( -100 == directory )
                directory = -2;
#endif
            mode_t mode = (mode_t) ACCESS_REG( REG_ARG2 );
            tracer.Trace( "  syscall command SYS_mkdirat dir %d, path %s, mode %x\n", directory, path, mode );
            int result = mkdirat( directory, path, mode );
#endif
            update_result_errno( cpu, result );
            break;
        }
        case SYS_rmdir:
        {
            const char * path = (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            tracer.Trace( "  syscall command SYS_rmdir path %s\n", path );

#ifdef _WIN32 // on windows ignore the directory and flags arguments
            int result = _rmdir( path ); // unlink will fail with error 13 "permission denied", so use rmdir instead
#else
            int directory = -100;
            int flags = EMULATOR_AT_REMOVEDIR;
#ifdef __APPLE__
            if ( -100 == directory )
                directory = -2;
            if ( EMULATOR_AT_REMOVEDIR == flags )
                flags = AT_REMOVEDIR; // 0x80 on macOS and 0x200 elsewhere
#endif
            int result = unlinkat( directory, path, flags );
#endif // _WIN32

#ifdef SPARCOS // the rmdir syscall on Sparc deletes files with the name if it's not a directory.
            if ( 0 != result )
            {
                #ifdef _WIN32
                    result = remove( path );
                #else
                    result = unlink( path );
                #endif
            }
#endif // SPARCOS

            update_result_errno( cpu, result );
            break;
        }
        case SYS_unlinkat:
        {
            int directory = (int) ACCESS_REG( REG_ARG0 );
            const char * path = (const char *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
            int flags = (int) ACCESS_REG( REG_ARG2 );
            tracer.Trace( "  syscall command SYS_unlinkat dir %d, path %s, flags %x\n", directory, path, flags );
#ifdef _WIN32 // on windows ignore the directory and flags arguments
            DWORD attr = GetFileAttributesA( path );
            int result = 0;
            if ( INVALID_FILE_ATTRIBUTES != result )
            {
                if ( attr & FILE_ATTRIBUTE_DIRECTORY )
                    result = _rmdir( path ); // unlink will fail with error 13 "permission denied", so use rmdir instead
                else
                    result = remove( path );
            }
#else
#ifdef __APPLE__
            if ( -100 == directory )
                directory = -2;
            if ( EMULATOR_AT_REMOVEDIR == flags )
                flags = AT_REMOVEDIR; // 0x80 on macOS and 0x200 elsewhere
#endif // __APPLE__
            int result = unlinkat( directory, path, flags );
#endif //_WIN32
            update_result_errno( cpu, result );
            break;
        }
        case SYS_unlink:
        {
            const char * path = (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            tracer.Trace( "  syscall command SYS_unlink path %#llx '%s'\n", (uint64_t) path, path );
#ifdef _WIN32
            DWORD attr = GetFileAttributesA( path );
            int result = 0;
            if ( INVALID_FILE_ATTRIBUTES != result )
            {
                if ( attr & FILE_ATTRIBUTE_DIRECTORY )
                    result = _rmdir( path ); // unlink will fail with error 13 "permission denied", so use rmdir instead
                else
                    result = remove( path );
            }
#else
            int result = unlink( path );
#endif
            update_result_errno( cpu, result );
            break;
        }
        case SYS_uname:
        {
            struct utsname_syscall * pname = (struct utsname_syscall *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            strcpy( pname->sysname, "syscall" );
            strcpy( pname->nodename, "localhost" );
            strcpy( pname->release, "19.69.420" );
            strcpy( pname->version, "#1" );
            strcpy( pname->machine, "aarch64" );
            strcpy( pname->domainname, "localdomain" );
            update_result_errno( cpu, 0 );
            break;
        }
        case SYS_getrusage:
        {
            int result = guest_getrusage( cpu, (int) ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ) );
            update_result_errno( cpu, result );
            break;
        }
        case SYS_futex:
        {
            if ( !cpu.is_address_valid( ACCESS_REG( REG_ARG0 ) ) ) // sometimes it's malformed on arm64. not sure why yet.
            {
                tracer.Trace( "futex pointer in reg 0 is malformed\n" );
                ACCESS_REG( REG_RESULT ) = 0;
                break;
            }

            uint32_t current = 0;
            if ( load_guest( cpu, ACCESS_REG( REG_ARG0 ), current ) < 0 ) { update_result_errno( cpu, -1 ); break; }
            current = swap_endian32( current );
            int futex_op = (int) ACCESS_REG( REG_ARG1 ) & (~128); // strip "private" flags
            uint32_t value = (uint32_t) ACCESS_REG( REG_ARG2 );

            tracer.Trace( "  futex address %llx (%d), futex_op %d, val %d\n", (uint64_t) ACCESS_REG( REG_ARG0 ), current, futex_op, value );

            if ( 0 == futex_op ) // FUTEX_WAIT
            {
                if ( current != value )
                    ACCESS_REG( REG_RESULT ) = 11; // EAGAIN
                else
                    ACCESS_REG( REG_RESULT ) = 0;
            }
            else if ( 1 == futex_op ) // FUTEX_WAKE
                ACCESS_REG( REG_RESULT ) = 0;
            else
                ACCESS_REG( REG_RESULT ) = (REG_TYPE) -1; // fail this until/unless there is a real-world use
            break;
        }
        case SYS_writev:
        {
            SIGNED_REG_TYPE result = guest_writev( cpu, (int) ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ), (int) ACCESS_REG( REG_ARG2 ) );
            update_result_errno( cpu, result );
            break;
        }
        case SYS_clock_gettime:
        case SYS_clock_gettime64:
        {
            timespec_syscall ts;
            int result = read_guest_clock( (int) ACCESS_REG( REG_ARG0 ), ts );
            if ( !result )
            {
                REG_TYPE address = ACCESS_REG( REG_ARG1 );
#if defined( X32OS ) || defined( SPARCOS )
                if ( SYS_clock_gettime == syscall_id )
                {
                    timespec_syscall_x32 legacy = { (uint32_t) ts.tv_sec, (uint32_t) ts.tv_nsec };
                    legacy.swap_endianness();
                    result = store_guest( cpu, address, legacy );
                }
                else
#endif
                {
                    ts.swap_endianness();
                    result = store_guest( cpu, address, ts );
                }
            }
            update_result_errno( cpu, result );
            break;
        }
        case SYS_fsync:
        {
            int descriptor = (int) ACCESS_REG( REG_ARG0 );

#ifdef _WIN32
            int result = _commit( descriptor );
#else
            int result = fsync( descriptor );
#endif
            update_result_errno( cpu, result );
            break;
        }
        case SYS_fdatasync:
        {
            int descriptor = (int) ACCESS_REG( REG_ARG0 );

#ifdef _WIN32
            int result = _commit( descriptor );
#elif defined( __APPLE__ )
            int result = fsync( descriptor ); // fdatasync isn't available on MacOS
#else
            int result = fdatasync( descriptor );
#endif
            update_result_errno( cpu, result );
            break;
        }
        case SYS_sigaction:
        {
            //errno = EACCES;
            //update_result_errno( cpu, -1 );
            update_result_errno( cpu, 0 );
            break;
        }
        case emulator_sys_time: // returns the time as number of seconds since the epoch 1970-01-01 0 UTC. time_t time(time_t *_Nullable tloc);
        {
            time_t t = time( 0 );
            if ( 0 != ACCESS_REG( REG_ARG0 ) )
            {
#ifdef X32OS
                uint32_t guest_time = swap_endian32( (uint32_t) t ); // time_t is 32 bits for this i386 syscall
#else
                uint64_t guest_time = swap_endian64( t );
#endif
                if ( store_guest( cpu, ACCESS_REG( REG_ARG0 ), guest_time ) < 0 ) { update_result_errno( cpu, -1 ); break; }
            }
            update_result_errno( cpu, (REG_TYPE) t );
            break;
        }
        case SYS_times:
        {
            // this function is long obsolete, but older apps call it and it's still supported on recent Linux builds

#if defined( M68 ) || defined( SPARCOS ) || defined( X32OS )
            struct linux_tms_syscall32 guest_tms = {};
#else
            struct linux_tms_syscall guest_tms = {};
#endif //M68 or SPARCOS

            if ( 0 != ACCESS_REG( REG_ARG0 ) ) // 0 is legal if callers just want the return value
            {
#ifdef _WIN32
                FILETIME ftCreation, ftExit, ftKernel, ftUser;
                if ( GetProcessTimes( GetCurrentProcess(), &ftCreation, &ftExit, &ftKernel, &ftUser ) )
                {
                    guest_tms.tms_utime = ( ( (uint64_t) ftUser.dwHighDateTime << 32) + ftUser.dwLowDateTime ) / 100000; // 100ns to hundredths of a second
                    guest_tms.tms_stime = ( ( (uint64_t) ftKernel.dwHighDateTime << 32 ) + ftKernel.dwLowDateTime ) / 100000;
#if defined( M68 ) || defined( SPARCOS ) || defined( X32OS )
                    guest_tms.tms_utime = swap_endian32( guest_tms.tms_utime );
                    guest_tms.tms_stime = swap_endian32( guest_tms.tms_stime );
#else
                    guest_tms.tms_utime = swap_endian64( guest_tms.tms_utime );
                    guest_tms.tms_stime = swap_endian64( guest_tms.tms_stime );
#endif //M68 or SPARCOS
                }
                else
                    tracer.Trace( "  unable to GetProcessTimes, error %d\n", GetLastError() );
#else //_WIN32
                struct tms local_tms; // on 32-bit systems the members are 32 bit.
                times( &local_tms );
                guest_tms.tms_utime = local_tms.tms_utime;
                guest_tms.tms_stime = local_tms.tms_stime;
                guest_tms.tms_cutime = local_tms.tms_cutime;
                guest_tms.tms_cstime = local_tms.tms_cstime;
#if defined( M68 ) || defined( SPARCOS ) || defined( X32OS )
                guest_tms.tms_utime = swap_endian32( guest_tms.tms_utime );
                guest_tms.tms_stime = swap_endian32( guest_tms.tms_stime );
                guest_tms.tms_cutime = swap_endian32( guest_tms.tms_cutime );
                guest_tms.tms_cstime = swap_endian32( guest_tms.tms_cstime );
#else
                guest_tms.tms_utime = swap_endian64( guest_tms.tms_utime );
                guest_tms.tms_stime = swap_endian64( guest_tms.tms_stime );
                guest_tms.tms_cutime = swap_endian64( guest_tms.tms_cutime );
                guest_tms.tms_cstime = swap_endian64( guest_tms.tms_cstime );
#endif //M68 or SPARCOS
#endif //_WIN32
                if ( store_guest( cpu, ACCESS_REG( REG_ARG0 ), guest_tms ) < 0 ) { update_result_errno( cpu, -1 ); break; }
            }

            // ticks is generally in hundredths of a second per sysconf( _SC_CLK_TCK )
            REG_TYPE sc_clk_tck = (REG_TYPE) 100;
#if defined( _WIN32 )
            REG_TYPE ticks = (REG_TYPE) GetTickCount64();
            ticks /= 10; // milliseconds to hundredths of a second
#else
            sc_clk_tck = sysconf( _SC_CLK_TCK );
            struct tms unused;
            REG_TYPE ticks = times( &unused );
#endif
            update_result_errno( cpu, ticks );
            break;
        }
        case SYS_rt_sigprocmask:
        {
            errno = 0;
            update_result_errno( cpu, 0 );
            break;
        }
        case SYS_prctl:
        {
            update_result_errno( cpu, 0 );
            break;
        }
        case SYS_getpid:
        {
            ACCESS_REG( REG_RESULT ) = getpid();
            break;
        }
        case SYS_gettid:
        {
            ACCESS_REG( REG_RESULT ) = 1;
            break;
        }
        case emulator_sys_rename:
        {
            const char * oldname = (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            const char * newname = (const char *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );

#if defined( _WIN32 )
            bool ok = Win32RenameFile( oldname, newname );
            int result = 0;
            if ( !ok )
            {
                DWORD err = GetLastError();
                tracer.Trace( "rename failed, error %d\n", err );
                errno = map_win32_to_errno( err );
                result = -1;
            }
#else
            int result = rename( (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) ), (const char *) cpu.getmem( ACCESS_REG( REG_ARG1 ) ) );
#endif
            update_result_errno( cpu, result );
            break;
        }
        case SYS_renameat:
        case SYS_renameat2:
        {
            int olddirfd = (int) ACCESS_REG( REG_ARG0 );
            const char * oldpath = (const char *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
            int newdirfd = (int) ACCESS_REG( REG_ARG2 );
            const char * newpath = (const char *) cpu.getmem( ACCESS_REG( REG_ARG3 ) );
            unsigned int flags = ( SYS_renameat2 == syscall_id ) ? (unsigned int) ACCESS_REG( REG_ARG4 ) : 0;
            tracer.Trace( "  renaming '%s' to '%s'\n", oldpath, newpath );

#if defined( _WIN32 )
            bool ok = Win32RenameFile( oldpath, newpath );
            int result = 0;
            if ( !ok )
            {
                DWORD err = GetLastError();
                tracer.Trace( "rename failed, error %d\n", err );
                errno = map_win32_to_errno( err );
                result = -1;
            }
#elif defined( __mc68000__ )
            int result = rename( oldpath, newpath );
#elif defined( __APPLE__ )
            if ( -100 == olddirfd )
                olddirfd = -2;
            if ( -100 == newdirfd )
                newdirfd = -2;
            int result = renameat( olddirfd, oldpath, newdirfd, newpath ); // macos has no renameat2
#elif defined( sparc )
            int result = renameat( olddirfd, oldpath, newdirfd, newpath ); // sparc has no renameat2
#else
            int result = renameat2( olddirfd, oldpath, newdirfd, newpath, flags );
#endif
            update_result_errno( cpu, result );
            break;
        }
        case SYS_getrandom:
        {
            void * buf = cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            REG_TYPE buflen = ACCESS_REG( REG_ARG1 );
            unsigned int flags = (unsigned int) ACCESS_REG( REG_ARG2 );
            SIGNED_REG_TYPE result = 0;

#if defined(_WIN32) || defined(__APPLE__) || defined( __mc68000__ )
            for ( size_t i = 0; i < buflen; i += sizeof( uint64_t ) )
            {
                uint64_t r = rand64();
                memcpy( (uint8_t *) buf + i, &r, get_min( sizeof( r ), (size_t) buflen - i ) );
            }
            result = buflen;
#else
            result = getrandom( buf, buflen, flags );
#endif
            update_result_errno( cpu, result );
            break;
        }
#ifdef X64OS
        case SYS_lstat: // only called by amd64 apps built by Free Pascal
        case SYS_stat: // only called by amd64 apps built by Free Pascal on Windows and by Free Pascal itself on Linux.
        {
            const char * pathname = (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            tracer.Trace( "    stat on path '%s'\n", pathname );
            int result = 0;
#ifdef _WIN32
            struct stat_linux_syscall local_stat = {0};
            result = fill_pstat_windows( -1, & local_stat, pathname );
            if ( 0 == result )
            {
                #ifdef X64OS
                    struct stat_linux_syscall_x64 * pout = (struct stat_linux_syscall_x64 *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
                    pout->st_dev = local_stat.st_dev;
                    pout->st_ino = local_stat.st_ino;
                    pout->st_mode = local_stat.st_mode;
                    pout->st_nlink = local_stat.st_nlink;
                    pout->st_uid = local_stat.st_uid;
                    pout->st_gid = local_stat.st_gid;
                    pout->st_rdev = local_stat.st_rdev;
                    pout->st_size = local_stat.st_size;
                    pout->st_blksize = local_stat.st_blksize;
                    pout->st_blocks = local_stat.st_blocks;
                    pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                    pout->st_atim.tv_nsec = local_stat.st_atim.tv_nsec;
                    pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                    pout->st_mtim.tv_nsec = local_stat.st_mtim.tv_nsec;
                    pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                    pout->st_ctim.tv_nsec = local_stat.st_ctim.tv_nsec;
                    tracer.Trace( "  file size in bytes: %d, offsetof st_size: %d\n", (int) pout->st_size, (int) offsetof( struct stat_linux_syscall_x64, st_size ) );
                    pout->swap_endianness();
                    tracer.Trace( "post-swap mode: %#x\n", pout->st_mode );
                #elif defined( X32OS )
                    struct linux_syscall_x32_stat * pout = (struct linux_syscall_x32_stat *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
                    pout->st_dev = local_stat.st_dev;
                    pout->st_ino = local_stat.st_ino;
                    pout->st_mode = local_stat.st_mode;
                    pout->st_nlink = local_stat.st_nlink;
                    pout->st_uid = local_stat.st_uid;
                    pout->st_gid = local_stat.st_gid;
                    pout->st_rdev = local_stat.st_rdev;
                    pout->st_size = local_stat.st_size;
                    pout->st_blksize = local_stat.st_blksize;
                    pout->st_blocks = local_stat.st_blocks;
                    pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                    pout->st_atim.tv_nsec = local_stat.st_atim.tv_nsec;
                    pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                    pout->st_mtim.tv_nsec = local_stat.st_mtim.tv_nsec;
                    pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                    pout->st_ctim.tv_nsec = local_stat.st_ctim.tv_nsec;
                    tracer.Trace( "  file size in bytes: %d, offsetof st_size: %d\n", (int) pout->st_size, (int) offsetof( struct stat_linux_syscall_x64, st_size ) );
                    pout->swap_endianness();
                    tracer.Trace( "post-swap mode: %#x\n", pout->st_mode );
                #else // X64OS
                    size_t cbStat = sizeof( struct stat_linux_syscall );
                    assert( 128 == cbStat );  // 128 is the size of the stat struct this syscall on RISC-V Linux
                    local_stat.swap_endianness();
                    memcpy( cpu.getmem( ACCESS_REG( REG_ARG1 ) ), & local_stat, cbStat );
                    tracer.Trace( "  file size in bytes: %d, offsetof st_size: %d\n", (int) local_stat.st_size, (int) offsetof( struct stat_linux_syscall, st_size ) );
                #endif // X64OS
            }
            else
            {
                errno = 2;
                tracer.Trace( "  fill_pstat_windows failed\n" );
            }
#else // _WIN32
            tracer.Trace( "  sizeof struct stat: %d\n", (int) sizeof( struct stat ) );
            struct stat local_stat = {0};
            if ( SYS_lstat == syscall_id )
                result = lstat( pathname, & local_stat );
            else
                result = stat( pathname, & local_stat );
            if ( 0 == result )
            {
                // the syscall version of stat has similar fields but a different layout, so copy fields one by one

                #ifdef X64OS
                    struct stat_linux_syscall_x64 guest_stat = {};
                #elif defined( X32OS )
                    struct linux_syscall_x32_stat guest_stat = {};
                #else
                    struct stat_linux_syscall guest_stat = {};
                #endif
                auto * pout = &guest_stat;

                pout->st_dev = local_stat.st_dev;
                pout->st_ino = local_stat.st_ino;
                pout->st_mode = local_stat.st_mode;
                pout->st_nlink = local_stat.st_nlink;
                pout->st_uid = local_stat.st_uid;
                pout->st_gid = local_stat.st_gid;
                pout->st_rdev = local_stat.st_rdev;
                pout->st_size = local_stat.st_size;
                pout->st_blksize = local_stat.st_blksize;
                pout->st_blocks = local_stat.st_blocks;

                #ifdef __APPLE__
                    pout->st_atim.tv_sec = local_stat.st_atimespec.tv_sec;
                    pout->st_atim.tv_nsec = local_stat.st_atimespec.tv_nsec;
                    pout->st_mtim.tv_sec = local_stat.st_mtimespec.tv_sec;
                    pout->st_mtim.tv_nsec = local_stat.st_mtimespec.tv_nsec;
                    pout->st_ctim.tv_sec = local_stat.st_ctimespec.tv_sec;
                    pout->st_ctim.tv_nsec = local_stat.st_ctimespec.tv_nsec;
                #elif defined( __mc68000__ )
                    pout->st_atim.tv_sec = local_stat.st_atime;
                    pout->st_mtim.tv_sec = local_stat.st_mtime;
                    pout->st_ctim.tv_sec = local_stat.st_ctime;
                #else
                    pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                    pout->st_atim.tv_nsec = local_stat.st_atim.tv_nsec;
                    pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                    pout->st_mtim.tv_nsec = local_stat.st_mtim.tv_nsec;
                    pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                    pout->st_ctim.tv_nsec = local_stat.st_ctim.tv_nsec;
                #endif // !__APPLE__

                tracer.Trace( "  file size %d, mode %#x, isdir %s\n", (int) local_stat.st_size, local_stat.st_mode, S_ISDIR( local_stat.st_mode ) ? "yes" : "no" );
                pout->swap_endianness();
                memcpy( cpu.getmem( ACCESS_REG( REG_ARG1 ) ), &guest_stat, sizeof( guest_stat ) );
            }
            else
                tracer.Trace( "  fstat failed, error %d\n", errno );
#endif // !_WIN32

            update_result_errno( cpu, result );
            break;
        }
#endif // X64OS

#ifdef X32OS
        case SYS_lstat: // only called by x86 32-bit linux apps. used by Open Watcom2.0 C runtime on lstat calls
        case SYS_stat: // only called by x86 32-bit linux apps. only used by Open Watcom 2.0 C runtime on Linux when built on Linux
        {
            const char * pathname = (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            tracer.Trace( "    stat on path '%s'\n", pathname );
            tracer.Trace( "    sizeof linux_syscall_x32_stat: %u\n", (int) sizeof( struct linux_syscall_x32_stat ) );
            struct linux_syscall_x32_stat guest_stat = {};
            auto * pout = &guest_stat;
            int result = 0;

#ifdef _WIN32
            struct stat_linux_syscall local_stat = {0};
            char ac[ EMULATOR_MAX_PATH ];
            strcpy( ac, pathname );
            slash_to_backslash( ac );
            result = fill_pstat_windows( -1, & local_stat, ac );
            if ( 0 == result )
            {
                pout->st_blksize = (uint32_t) local_stat.st_blksize;
                pout->st_ino = local_stat.st_ino;
                pout->st_nlink = (uint32_t) local_stat.st_nlink;
                pout->st_uid = local_stat.st_uid;
                pout->st_gid = local_stat.st_gid;
                pout->st_mode = (uint16_t) local_stat.st_mode;
                pout->st_size = local_stat.st_size;
                pout->st_blocks = local_stat.st_blocks;
                pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                pout->st_atim.tv_nsec = (uint32_t) local_stat.st_atim.tv_nsec;
                pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                pout->st_mtim.tv_nsec = (uint32_t) local_stat.st_mtim.tv_nsec;
                pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                pout->st_ctim.tv_nsec = (uint32_t) local_stat.st_ctim.tv_nsec;
                tracer.Trace( "    pre-swap st_mode: %#x\n", pout->st_mode );
                pout->swap_endianness();
                tracer.Trace( "    post-swap st_mode: %#x\n", pout->st_mode );
            }
            else
            {
                errno = 2;
                tracer.Trace( "  fill_pstat_windows failed\n" );
            }
#else //_WIN32
            struct stat local_stat = {0};
            if ( SYS_lstat == syscall_id )
                result = lstat( pathname, &local_stat );
            else
                result = stat( pathname, &local_stat );
            if ( 0 == result )
            {
                pout->st_blksize = (uint32_t) local_stat.st_blksize;
                pout->st_ino = local_stat.st_ino;
                pout->st_nlink = (uint32_t) local_stat.st_nlink;
                pout->st_uid = local_stat.st_uid;
                pout->st_gid = local_stat.st_gid;
                pout->st_mode = (uint16_t) local_stat.st_mode;
                pout->st_size = local_stat.st_size;
                pout->st_blocks = local_stat.st_blocks;

#if defined( __APPLE__ )
                pout->st_atim.tv_sec = local_stat.st_atimespec.tv_sec;
                pout->st_atim.tv_nsec = (uint32_t) local_stat.st_atimespec.tv_nsec;
                pout->st_mtim.tv_sec = local_stat.st_mtimespec.tv_sec;
                pout->st_mtim.tv_nsec = (uint32_t) local_stat.st_mtimespec.tv_nsec;
                pout->st_ctim.tv_sec = local_stat.st_ctimespec.tv_sec;
                pout->st_ctim.tv_nsec = (uint32_t) local_stat.st_ctimespec.tv_nsec;
#elif defined( __mc68000__ )
                pout->st_atim.tv_sec = local_stat.st_atime;
                pout->st_atim.tv_nsec = 0;
                pout->st_mtim.tv_sec = local_stat.st_mtime;
                pout->st_mtim.tv_nsec = 0;
                pout->st_ctim.tv_sec = local_stat.st_ctime;
                pout->st_ctim.tv_nsec = 0;
#else
                pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                pout->st_atim.tv_nsec = (uint32_t) local_stat.st_atim.tv_nsec;
                pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                pout->st_mtim.tv_nsec = (uint32_t) local_stat.st_mtim.tv_nsec;
                pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                pout->st_ctim.tv_nsec = (uint32_t) local_stat.st_ctim.tv_nsec;
#endif

                tracer.Trace( "    pre-swap st_mode: %#x\n", pout->st_mode );
                pout->swap_endianness();
                tracer.Trace( "    post-swap st_mode: %#x\n", pout->st_mode );
            }
#endif //_WIN32

            if ( 0 == result )
                result = store_guest( cpu, ACCESS_REG( REG_ARG1 ), guest_stat );
            update_result_errno( cpu, result );
            break;
        }
        case emulator_sys_lstat64: // only called by x86 32-bit linux apps. only used by fpc
        case emulator_sys_stat64: // only called by x86 32-bit linux apps. only used by the Open Watcom 2.0 C runtime for Linux when built on Windows
        {
            const char * pathname = (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            tracer.Trace( "    stat64 on path '%s'\n", pathname );
            tracer.Trace( "    sizeof linux_syscall_x32_stat64: %u\n", (int) sizeof( struct linux_syscall_x32_stat64 ) );
            struct linux_syscall_x32_stat64 guest_stat = {};
            auto * pout = &guest_stat;
            int result = 0;

#ifdef _WIN32
            struct stat_linux_syscall local_stat = {0};
            char ac[ EMULATOR_MAX_PATH ];
            strcpy( ac, pathname );
            slash_to_backslash( ac );
            result = fill_pstat_windows( -1, & local_stat, ac );
            if ( 0 == result )
            {
                pout->st_blksize = (uint32_t) local_stat.st_blksize;
                pout->__st_ino = local_stat.st_ino;
                pout->st_nlink = (uint32_t) local_stat.st_nlink;
                pout->st_uid = local_stat.st_uid;
                pout->st_gid = local_stat.st_gid;
                pout->st_mode = (uint32_t) local_stat.st_mode;
                pout->st_size = local_stat.st_size;
                pout->st_blocks = local_stat.st_blocks;
                pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                pout->st_atim.tv_nsec = (uint32_t) local_stat.st_atim.tv_nsec;
                pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                pout->st_mtim.tv_nsec = (uint32_t) local_stat.st_mtim.tv_nsec;
                pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                pout->st_ctim.tv_nsec = (uint32_t) local_stat.st_ctim.tv_nsec;
                pout->swap_endianness();
            }
            else
            {
                errno = 2;
                tracer.Trace( "  fill_pstat_windows failed\n" );
            }
#else //_WIN32
            struct stat local_stat = {0};
            if ( emulator_sys_lstat64 == syscall_id )
                result = lstat( pathname, &local_stat );
            else
                result = stat( pathname, &local_stat );
            if ( 0 == result )
            {
                pout->st_blksize = (uint32_t) local_stat.st_blksize;
                pout->__st_ino = local_stat.st_ino;
                pout->st_nlink = (uint32_t) local_stat.st_nlink;
                pout->st_uid = local_stat.st_uid;
                pout->st_gid = local_stat.st_gid;
                pout->st_mode = (uint32_t) local_stat.st_mode;
                pout->st_size = local_stat.st_size;
                pout->st_blocks = local_stat.st_blocks;

#if defined( __APPLE__ )
                pout->st_atim.tv_sec = local_stat.st_atimespec.tv_sec;
                pout->st_atim.tv_nsec = (uint32_t) local_stat.st_atimespec.tv_nsec;
                pout->st_mtim.tv_sec = local_stat.st_mtimespec.tv_sec;
                pout->st_mtim.tv_nsec = (uint32_t) local_stat.st_mtimespec.tv_nsec;
                pout->st_ctim.tv_sec = local_stat.st_ctimespec.tv_sec;
                pout->st_ctim.tv_nsec = (uint32_t) local_stat.st_ctimespec.tv_nsec;
#elif defined( __mc68000__ )
                pout->st_atim.tv_sec = local_stat.st_atime;
                pout->st_atim.tv_nsec = 0;
                pout->st_mtim.tv_sec = local_stat.st_mtime;
                pout->st_mtim.tv_nsec = 0;
                pout->st_ctim.tv_sec = local_stat.st_ctime;
                pout->st_ctim.tv_nsec = 0;
#else
                pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                pout->st_atim.tv_nsec = (uint32_t) local_stat.st_atim.tv_nsec;
                pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                pout->st_mtim.tv_nsec = (uint32_t) local_stat.st_mtim.tv_nsec;
                pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                pout->st_ctim.tv_nsec = (uint32_t) local_stat.st_ctim.tv_nsec;
#endif

                pout->swap_endianness();
            }
#endif //_WIN32

            if ( 0 == result )
                result = store_guest( cpu, ACCESS_REG( REG_ARG1 ), guest_stat );
            update_result_errno( cpu, result );
            break;
        }
#ifdef X32OS
        case emulator_sys_waitpid: // only called by x86 32-bit linux apps. only used by the Free Pascal Compiler
        {
            int result = guest_wait4( cpu, (int) ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ), (int) ACCESS_REG( REG_ARG2 ), 0 );
#ifdef _WIN32
            if ( 0 == result )
                result = (int) ACCESS_REG( REG_ARG0 ); // lie and say the process exited cleanly
#endif
            tracer.Trace( "    waitpid result %#x\n", result );
            update_result_errno( cpu, result );
            break;
        }
        case emulator_sys_chmod: // only called by x86 32-bit linux apps. only used by the Free Pascal Compiler
        {
            const char * path = (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            uint32_t mode = (uint32_t) ACCESS_REG( REG_ARG1 );
            update_result_errno( cpu, 0 ); // for now just pretend it worked
            break;
        }
#endif
        case emulator_sys_fstat64: // only called by x86 32-bit linux apps. only used by the Free Pascal Compiler
        {
            int fd = (int) ACCESS_REG( REG_ARG0 );
            tracer.Trace( "    fstat64 on fd %d\n", fd );
            tracer.Trace( "    sizeof linux_syscall_x32_stat64: %u\n", (int) sizeof( struct linux_syscall_x32_stat64 ) );
            struct linux_syscall_x32_stat64 guest_stat = {};
            auto * pout = &guest_stat;
            int result = 0;

#ifdef _WIN32
            struct stat_linux_syscall local_stat = {0};
            result = fill_pstat_windows( fd, & local_stat, 0 );
            if ( 0 == result )
            {
                pout->st_blksize = (uint32_t) local_stat.st_blksize;
                pout->__st_ino = local_stat.st_ino;
                pout->st_nlink = (uint32_t) local_stat.st_nlink;
                pout->st_uid = local_stat.st_uid;
                pout->st_gid = local_stat.st_gid;
                pout->st_mode = (uint32_t) local_stat.st_mode;
                pout->st_size = local_stat.st_size;
                pout->st_blocks = local_stat.st_blocks;
                pout->st_atim.tv_sec = local_stat.st_atim.tv_sec;
                pout->st_atim.tv_nsec = (uint32_t) local_stat.st_atim.tv_nsec;
                pout->st_mtim.tv_sec = local_stat.st_mtim.tv_sec;
                pout->st_mtim.tv_nsec = (uint32_t) local_stat.st_mtim.tv_nsec;
                pout->st_ctim.tv_sec = local_stat.st_ctim.tv_sec;
                pout->st_ctim.tv_nsec = (uint32_t) local_stat.st_ctim.tv_nsec;
                pout->swap_endianness();
            }
            else
            {
                errno = 2;
                tracer.Trace( "  fill_pstat_windows failed\n" );
            }
#else //_WIN32
            struct stat local_stat = {};
            result = fstat(fd, &local_stat);
            if (0 == result)
            {
                pout->st_dev    = (uint64_t) local_stat.st_dev;
                pout->__st_ino  = (uint32_t) local_stat.st_ino;
                pout->st_ino    = (uint64_t) local_stat.st_ino;
                pout->st_mode   = (uint32_t) local_stat.st_mode;
                pout->st_nlink  = (uint32_t) local_stat.st_nlink;
                pout->st_uid    = (uint32_t) local_stat.st_uid;
                pout->st_gid    = (uint32_t) local_stat.st_gid;
                pout->st_rdev   = (uint64_t) local_stat.st_rdev;
                pout->st_size   = (int64_t) local_stat.st_size;
                pout->st_blksize= (uint32_t) local_stat.st_blksize;
                pout->st_blocks = (uint64_t) local_stat.st_blocks;

        #if defined(__APPLE__)
                pout->st_atim.tv_sec  = (uint32_t) local_stat.st_atimespec.tv_sec;
                pout->st_atim.tv_nsec = (uint32_t) local_stat.st_atimespec.tv_nsec;
                pout->st_mtim.tv_sec  = (uint32_t) local_stat.st_mtimespec.tv_sec;
                pout->st_mtim.tv_nsec = (uint32_t) local_stat.st_mtimespec.tv_nsec;
                pout->st_ctim.tv_sec  = (uint32_t) local_stat.st_ctimespec.tv_sec;
                pout->st_ctim.tv_nsec = (uint32_t) local_stat.st_ctimespec.tv_nsec;
        #elif defined(__mc68000__)
                pout->st_atim.tv_sec  = (uint32_t) local_stat.st_atime;
                pout->st_atim.tv_nsec = 0;
                pout->st_mtim.tv_sec  = (uint32_t) local_stat.st_mtime;
                pout->st_mtim.tv_nsec = 0;
                pout->st_ctim.tv_sec  = (uint32_t) local_stat.st_ctime;
                pout->st_ctim.tv_nsec = 0;
        #else
                pout->st_atim.tv_sec  = (uint32_t) local_stat.st_atim.tv_sec;
                pout->st_atim.tv_nsec = (uint32_t) local_stat.st_atim.tv_nsec;
                pout->st_mtim.tv_sec  = (uint32_t) local_stat.st_mtim.tv_sec;
                pout->st_mtim.tv_nsec = (uint32_t) local_stat.st_mtim.tv_nsec;
                pout->st_ctim.tv_sec  = (uint32_t) local_stat.st_ctim.tv_sec;
                pout->st_ctim.tv_nsec = (uint32_t) local_stat.st_ctim.tv_nsec;
        #endif
                pout->swap_endianness();
            }
#endif //_WIN32

            if ( 0 == result )
                result = store_guest( cpu, ACCESS_REG( REG_ARG1 ), guest_stat );
            update_result_errno( cpu, result );
            break;
        }
#endif //X32OS
        case SYS_statx:
        {
            int dirfd = (int) ACCESS_REG( REG_ARG0 );
            REG_TYPE path_address = ACCESS_REG( REG_ARG1 );
            int flags = (int) ACCESS_REG( REG_ARG2 );
            uint32_t mask = (uint32_t) ACCESS_REG( REG_ARG3 );
            REG_TYPE output = ACCESS_REG( REG_ARG4 );
            const int empty_path = 0x1000; // Linux AT_EMPTY_PATH
            const int sync_type = 0x6000;  // Linux AT_STATX_SYNC_TYPE
            if ( ( mask & 0x80000000U ) || ( flags & sync_type ) == sync_type ||
                 ( flags & ~( EMULATOR_AT_SYMLINK_NOFOLLOW | 0x800 /* AT_NO_AUTOMOUNT */ | empty_path | sync_type ) ) )
            {
                errno = EINVAL;
                update_result_errno( cpu, -1 );
                break;
            }
            const char * path = "";
            if ( path_address || !( flags & empty_path ) )
            {
                if ( !guest_range( path_address, 1 ) ) { update_result_errno( cpu, -1 ); break; }
                path = (const char *) cpu.getmem( path_address );
                size_t available = memory.size() - (size_t) ( path_address - g_base_address );
                if ( !memchr( path, 0, min( available, (size_t) EMULATOR_MAX_PATH ) ) )
                {
                    errno = available < EMULATOR_MAX_PATH ? EFAULT : ENAMETOOLONG;
                    update_result_errno( cpu, -1 );
                    break;
                }
            }
            if ( !*path && !( flags & empty_path ) )
            {
                errno = ENOENT;
                update_result_errno( cpu, -1 );
                break;
            }
            tracer.Trace( "  statx dirfd %d path '%s' flags %#x mask %#x\n", dirfd, path, flags, mask );
#ifdef _WIN32
            struct stat_linux_syscall st = {};
            int result = fill_pstat_windows( *path ? -1 : dirfd, &st, path );
#else
            struct stat st = {};
#ifdef __APPLE__
            if ( dirfd == -100 ) dirfd = AT_FDCWD;
            int at_flags = ( flags & EMULATOR_AT_SYMLINK_NOFOLLOW ) ? AT_SYMLINK_NOFOLLOW : 0;
#else
            // The 68000 Newlib fstatat shim also forwards Linux flags verbatim.
            int at_flags = flags & EMULATOR_AT_SYMLINK_NOFOLLOW;
#endif
            int result = *path ? fstatat( dirfd, path, &st, at_flags ) : fstat( dirfd, &st );
#endif
            if ( result != 0 )
            {
                update_result_errno( cpu, -1 );
                break;
            }
#ifdef M68
            // Existing Newlib binaries pass their own smaller packed buffer.
            statx_linux_syscall out = {};
#else
            linux_statx out = {};
#endif
            // Return the fields we can supply, even for a subset request.
            out.stx_mask = STATX_BASIC_STATS;
            out.stx_blksize = (uint32_t) st.st_blksize;
            out.stx_nlink = (uint32_t) st.st_nlink;
            out.stx_uid = st.st_uid;
            out.stx_gid = st.st_gid;
            out.stx_mode = (uint16_t) st.st_mode;
            out.stx_ino = st.st_ino;
            out.stx_size = st.st_size;
            out.stx_blocks = st.st_blocks;
#if defined( __APPLE__ )
            out.stx_atime.tv_sec = st.st_atimespec.tv_sec;
            out.stx_atime.tv_nsec = (uint32_t) st.st_atimespec.tv_nsec;
            out.stx_mtime.tv_sec = st.st_mtimespec.tv_sec;
            out.stx_mtime.tv_nsec = (uint32_t) st.st_mtimespec.tv_nsec;
            out.stx_ctime.tv_sec = st.st_ctimespec.tv_sec;
            out.stx_ctime.tv_nsec = (uint32_t) st.st_ctimespec.tv_nsec;
#elif defined( __mc68000__ )
            out.stx_atime.tv_sec = st.st_atime;
            out.stx_mtime.tv_sec = st.st_mtime;
            out.stx_ctime.tv_sec = st.st_ctime;
#else
            out.stx_atime.tv_sec = st.st_atim.tv_sec;
            out.stx_atime.tv_nsec = (uint32_t) st.st_atim.tv_nsec;
            out.stx_mtime.tv_sec = st.st_mtim.tv_sec;
            out.stx_mtime.tv_nsec = (uint32_t) st.st_mtim.tv_nsec;
            out.stx_ctime.tv_sec = st.st_ctim.tv_sec;
            out.stx_ctime.tv_nsec = (uint32_t) st.st_ctim.tv_nsec;
#endif
            out.swap_endianness();
            update_result_errno( cpu, store_guest( cpu, output, out ) );
            break;
        }
        case SYS_rseq :
        {
            errno = EPERM;
            update_result_errno( cpu, -1 );
            break;
        }
        case SYS_riscv_hwprobe :
        {
            // Newer glibc probes optional RISC-V extensions during startup.
            // Report the syscall as unavailable so it uses its baseline fallback.
            // Return Linux ENOSYS directly; macOS uses a different errno value.
            ACCESS_REG( REG_RESULT ) = (REG_TYPE) -38;
            break;
        }
        case SYS_riscv_flush_icache :
        {
            assert( false ); // no arm64 equivalent
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case emulator_sys__newselect:
        case SYS_pselect6:
        {
            int nfds = (int) ACCESS_REG( REG_ARG0 );
            uint64_t readfds = ACCESS_REG( REG_ARG1 );

            if ( 1 == nfds && 0 != readfds )
            {
                // check to see if stdin has a keystroke available

                ACCESS_REG( REG_RESULT ) = g_consoleConfig.portable_kbhit();
                tracer.Trace( "  pselect6 keystroke available on stdin: %llx\n", ACCESS_REG( REG_RESULT ) );
            }
            else
            {
                // lie and say no I/O is ready

                ACCESS_REG( REG_RESULT ) = 0;
            }

            break;
        }
        case SYS_ppoll_time32:
        {
            int nfds = (int) ACCESS_REG( REG_ARG1 );
            tracer.Trace( "  count of file descriptors: %d\n", nfds );
            for ( int i = 0; i < nfds; i++ )
            {
                struct pollfd_syscall pfd;
                if ( load_guest( cpu, (REG_TYPE) ( ACCESS_REG( REG_ARG0 ) + i * sizeof( pfd ) ), pfd ) < 0 )
                    break;
                tracer.Trace( "    fd %d: %d\n", i, swap_endian32( pfd.fd ) );
            }

            // lie and say no I/O is ready
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case emulator_sys_readlink:
        case SYS_readlinkat:
        {
            int dirfd;
            const char * pathname;
            char * buf;
            size_t bufsiz;
            if ( SYS_readlinkat == syscall_id )
            {
                dirfd = (int) ACCESS_REG( REG_ARG0 );
                pathname = (const char *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
                buf = (char *) cpu.getmem( ACCESS_REG( REG_ARG2 ) );
                bufsiz = (size_t) ACCESS_REG( REG_ARG3 );
            }
            else
            {
                assert( emulator_sys_readlink == syscall_id );
                dirfd = -100;
                pathname = (const char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
                buf = (char *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
                bufsiz = (size_t) ACCESS_REG( REG_ARG2 );
            }
            tracer.Trace( "  readlinkat pathname %p == '%s', buf %p, bufsiz %zd, dirfd %d\n", pathname, pathname, buf, bufsiz, dirfd );
            int result = -1;

            if ( !strcmp( pathname, "/proc/self/exe" ) )
            {
                char acResolved[ EMULATOR_MAX_PATH ];
#if defined( _WIN32 )
                if ( 0 != windows_realpath( g_acLoadedApp, acResolved ) )
#else
                if ( 0 != realpath( g_acLoadedApp, acResolved ) )
#endif
                {
                    int len = (int) strlen( acResolved );
                    tracer.Trace( "    resolved path = '%s'\n", acResolved );
                    if ( bufsiz >= ( 1 + len ) )
                    {
                        memcpy( buf, acResolved, len ); // do not copy the null termination
                        result = len;
                    }
                }

                update_result_errno( cpu, result );
                break;
            }

#if defined( _WIN32 )
            errno = EINVAL; // no symbolic links on Windows as far as this emulator is concerned
            result = -1;
#else
    #if defined( __APPLE__ )
            if ( -100 == dirfd )
                dirfd = -2;
    #endif //__APPLE__
            result = readlinkat( dirfd, pathname, buf, bufsiz );
            tracer.Trace( "  result of readlinkat(): %d, %s\n", result, buf );
#endif // _WIN32 || __mc68000__

            update_result_errno( cpu, result );
            break;
        }
        case SYS_ioctl:
        {
            int fd = (int) ACCESS_REG( REG_ARG0 );
            unsigned long request = (uint32_t) ACCESS_REG( REG_ARG1 );
            tracer.Trace( "  ioctl fd %d, request %lx\n", fd, request );

#if ( defined( ARMOS ) || defined( RVOS ) || defined( X64OS ) || defined( X32OS ) ) && \
    ( defined( _WIN32 ) || ( defined( __linux__ ) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ && \
    ( defined( __aarch64__ ) || defined( __x86_64__ ) || defined( __i386__ ) || defined( __riscv ) ) ) )
            // Linux hosts share the guest termios2 ABI. On Windows the console
            // state supplies the flags and control characters used by guest I/O.
            const unsigned long guest_tcgets2 = 0x802c542a;
            if ( fd >= 0 && fd <= 2 &&
                 ( request == guest_tcgets2 || ( request >= 0x402c542b && request <= 0x402c542d ) ) )
            {
                struct
                {
                    uint32_t iflag, oflag, cflag, lflag;
                    uint8_t line, cc[ 19 ];
                    uint32_t ispeed, ospeed;
                } terminal = {};
                static_assert( sizeof( terminal ) == 44, "Linux termios2 layout" );
                uint8_t * guest = cpu.getmem( ACCESS_REG( REG_ARG2 ) );
                if ( request != guest_tcgets2 )
                    memcpy( &terminal, guest, sizeof( terminal ) );

#if defined( _WIN32 )
                if ( !isatty( fd ) )
                {
                    errno = ENOTTY;
                    update_result_errno( cpu, -1 );
                    break;
                }

                static uint32_t input_speed = 38400;
                static uint32_t output_speed = 38400;
                static uint8_t line_discipline = 0;
                static uint8_t last_control_char = 0;
                if ( request == guest_tcgets2 )
                {
                    terminal.iflag = g_termios.c_iflag;
                    terminal.oflag = g_termios.c_oflag;
                    terminal.cflag = g_termios.c_cflag;
                    terminal.lflag = g_termios.c_lflag;
                    terminal.line = line_discipline;
                    memcpy( terminal.cc, g_termios.c_cc, sizeof( g_termios.c_cc ) );
                    terminal.cc[ 18 ] = last_control_char;
                    terminal.ispeed = input_speed;
                    terminal.ospeed = output_speed;
                }
                else
                {
                    input_speed = terminal.ispeed;
                    output_speed = terminal.ospeed;
                    line_discipline = terminal.line;
                    last_control_char = terminal.cc[ 18 ];
                }
                int result = 0;
#else
                int result = ioctl( fd, request, &terminal );
#endif
                if ( result == 0 )
                {
                    if ( request == guest_tcgets2 )
                        memcpy( guest, &terminal, sizeof( terminal ) );
                    g_termios.c_iflag = terminal.iflag;
                    g_termios.c_oflag = terminal.oflag;
                    g_termios.c_cflag = terminal.cflag;
                    g_termios.c_lflag = terminal.lflag;
                    memcpy( g_termios.c_cc, terminal.cc, sizeof( g_termios.c_cc ) );
                }
                update_result_errno( cpu, result );
                break;
            }
#endif
            request &= 0xffff;
            struct local_kernel_termios guest_termios = {};
            struct local_kernel_termios * pt = &guest_termios;
            errno = ENOTTY;
            int result = -1;

            if ( 0 == fd || 1 == fd || 2 == fd ) // stdin, stdout, stderr
            {
                tracer.Trace( "  checking if fd %u is a tty\n", fd );
                if ( isatty( fd ) )
                {
                    tracer.Trace( "    it's a tty\n" );
                    #if defined( _WIN32 )
                        // See the matching comment in the non-Windows branch below: SPARC Linux's TCGETS/TCSETS/
                        // TCSETSW/TCSETSF ioctl codes have different low 16 bits (0x5408/0x5409/0x540a/0x540b)
                        // than the x86/ARM flat values (0x5401/0x5402/.../0x5404) this branch originally only
                        // checked. Without recognizing the sparc TCSETS codes here too, a sparc guest's attempt
                        // to disable ICRNL (raw mode) on Windows silently failed, leaving CR permanently mapped
                        // to LF on every keystroke read (see the ICRNL translation in the SYS_read handler).
                        if ( 0x5401 == request || 0x5408 == request ) // TCGETS. 5401 is newer, 5408 is older like Linux on sparc
                        {
                            tracer.Trace( "    responding to 5401 with iflag %#x, oflag %#x, cflag %#x, lflag %#x\n",
                                          g_termios.c_iflag, g_termios.c_oflag, g_termios.c_cflag, g_termios.c_lflag );
                            tracer.Trace( "    sizeof local_kernel_termios: %u\n", (int) sizeof( *pt ) );
                            *pt = g_termios;
                            pt->swap_endianness();
                            update_result_errno( cpu, store_guest( cpu, ACCESS_REG( REG_ARG2 ), guest_termios ) );
                            break;
                        }
                        else if ( 0x5402 == request || 0x5404 == request || // TCSETS or TCSETSF (x86/ARM)
                                  0x5409 == request || 0x540a == request || 0x540b == request ) // TCSETS/TCSETSW/TCSETSF (sparc)
                        {
                            if ( load_guest( cpu, ACCESS_REG( REG_ARG2 ), guest_termios ) < 0 ) { update_result_errno( cpu, -1 ); break; }
                            pt->swap_endianness();
                            if ( isatty( fd ) )
                            {
                                g_termios = *pt;
                                tracer.Trace( "  updated local termios via 5402 with iflag %#x, oflag %#x, cflag %#x, lflag %#x\n",
                                              g_termios.c_iflag, g_termios.c_oflag, g_termios.c_cflag, g_termios.c_lflag );
                            }
                            update_result_errno( cpu, 0 );
                            break;
                        }
                    #else //defined( _WIN32 ) // likely a TCGETS or TCSETS on stdin to check or enable non-blocking reads for a keystroke
                        // SPARC Linux encodes tty ioctls via the generic _IOC() macro, unlike the flat 0x54xx
                        // values x86/ARM use, so TCGETS/TCSETS/TCSETSW/TCSETSF have different low 16 bits there:
                        // TCGETS=0x40245408, TCSETS=0x80245409, TCSETSW=0x8024540a, TCSETSF=0x8024540b (masked
                        // to 0x5408/0x5409/0x540a/0x540b above). TCGETS already matched by coincidence via 0x5408,
                        // but TCSETS/TCSETSW/TCSETSF didn't, so raw/non-canonical mode was never actually applied
                        // to the host tty on sparcos -- e.g. Turbo Pascal needed an extra Enter after each keystroke.
                        if ( 0x5401 == request || 0x5408 == request ) // TCGETS
                        {
                            result = initialize_local_kernel_termios( pt, fd );
                            if ( -1 == result )
                            {
                                tracer.Trace( "  initialize_local_kernel_termios on fd %d failed, errno %d\n", fd, errno );
                                update_result_errno( cpu, -1 );
                                break;
                            }
                            tracer.Trace( "  result %d, iflag %#x, oflag %#x, cflag %#x, lflag %#x\n", result, pt->c_iflag, pt->c_oflag, pt->c_cflag, pt->c_lflag );

                            g_termios = *pt;
                            tracer.Trace( "  updated local termios via 5401 with iflag %#x, oflag %#x, cflag %#x, lflag %#x\n",
                                          g_termios.c_iflag, g_termios.c_oflag, g_termios.c_cflag, g_termios.c_lflag );

                            #ifdef SPARCOS
                                map_c_cc_linux_to_sparc( pt->c_cc );
                            #endif //SPARCOS
                            tracer.Trace( "  ioctl queried termios on fd %u, sizeof local_kernel_termios %zd, sizeof termios %zd\n",
                                          fd, sizeof( struct local_kernel_termios ), sizeof( struct termios ) );
                            pt->swap_endianness();
                            result = store_guest( cpu, ACCESS_REG( REG_ARG2 ), guest_termios );
                        }
                        else if ( 0x5402 == request || 0x5404 == request || // TCSETS or TCSETSF (x86/ARM)
                                  0x5409 == request || 0x540a == request || 0x540b == request ) // TCSETS/TCSETSW/TCSETSF (sparc)
                        {
                            struct termios val;
                            memset( &val, 0, sizeof val );
                            if ( load_guest( cpu, ACCESS_REG( REG_ARG2 ), guest_termios ) < 0 ) { update_result_errno( cpu, -1 ); break; }
                            tracer.TraceBinaryData( (uint8_t *) pt, sizeof( struct local_kernel_termios ), 4 );
                            pt->swap_endianness();

                            g_termios = *pt;
                            tracer.Trace( "  set termios via 5402 to iflag %#x, oflag %#x, cflag %#x, lflag %#x\n",
                                          g_termios.c_iflag, g_termios.c_oflag, g_termios.c_cflag, g_termios.c_lflag );

                            memcpy( & val.c_cc, & pt->c_cc, get_min( sizeof( pt->c_cc ), sizeof( val.c_cc ) ) );

                            val.c_iflag = pt->c_iflag;
                            val.c_oflag = pt->c_oflag;
                            val.c_cflag = pt->c_cflag;
                            val.c_lflag = pt->c_lflag;
                            tracer.Trace( "  iflag %#x, oflag %#x, cflag %#x, lflag %#x\n", val.c_iflag, val.c_oflag, val.c_cflag, val.c_lflag );

                            #ifdef __APPLE__
                                val.c_iflag = map_termios_iflag_linux_to_macos( val.c_iflag );
                                val.c_oflag = map_termios_oflag_linux_to_macos( val.c_oflag );
                                val.c_cflag = map_termios_cflag_linux_to_macos( val.c_cflag );
                                val.c_lflag = map_termios_lflag_linux_to_macos( val.c_lflag );
                                tracer.Trace( "  translated iflag %#x, oflag %#x, cflag %#x, lflag %#x\n", val.c_iflag, val.c_oflag, val.c_cflag, val.c_lflag );
                            #endif //__APPLE__

                            #if ( ( defined( X32OS ) || defined( SPARCOS ) ) && ( defined( __i386__ ) || defined( sparc ) ) )  // older ISAs including x86 and sparc have c_line. modern ISAs don't
                                val.c_line = pt->c_line;
                            #endif

                            #ifdef SPARCOS
                                map_c_cc_sparc_to_linux( val.c_cc );
                            #endif // SPARCOS

                            tracer.TraceBinaryData( (uint8_t *) &val, sizeof( struct termios ), 4 );

                            #ifdef __APPLE__
                                map_c_cc_linux_to_macos( val.c_cc );
                            #endif

                            result = tcsetattr( fd, TCSANOW, &val );
                        }
                    #endif //defined( _WIN32 )

                    else if ( 0x540b == request || 0x5409 == request ) // TCFLSH or TCSBRK
                    {
                        update_result_errno( cpu, 0 );
                        break;
                    }

                    #if defined( SPARCOS )
                        else if ( 1 == fd && 0x7468 == request ) // TIOCGWINSZ
                    #else
                        else if ( 1 == fd && 0x5413 == request ) // TIOCGWINSZ
                    #endif

                        {
                            tracer.Trace( "  tiocg winsize on stdout\n" );
                            struct winsize_syscall guest_winsize = {};
                            struct winsize_syscall * pws = &guest_winsize;

                            #ifdef _WIN32
                                CONSOLE_SCREEN_BUFFER_INFO csbi;
                                if ( GetConsoleScreenBufferInfo( GetStdHandle( STD_OUTPUT_HANDLE ), &csbi ) ) // if stdout is redirected this will fail
                                {
                                    pws->ws_col = (uint16_t) ( csbi.srWindow.Right - csbi.srWindow.Left + 1 );
                                    pws->ws_row = (uint16_t) ( csbi.srWindow.Bottom - csbi.srWindow.Top + 1 );
                                }
                                result = 0;
                            #else // _WIN32
                                #if defined( __APPLE__ ) || defined( sparc )
                                    request = 0x40087468; // TIOCGWINSZ on apple and sparc
                                #else
                                    request = 0x5413; // map to the standard TIOCGWINSZ constant on other platforms
                                #endif // __APPLE__ || sparc

                                result = ioctl( fd, request, pws );
                            #endif // _WIN32

                            pws->swap_endianness();
                            if ( 0 == result )
                                result = store_guest( cpu, ACCESS_REG( REG_ARG2 ), guest_winsize );
                        } // tiocgwinsz
                } // isatty
            } // fd is <= 2

            tracer.Trace( "    falling out out SYS_ioctl, result %d\n", result );
            update_result_errno( cpu, result );
            break;
        }
        case SYS_set_tid_address:
        {
            update_result_errno( cpu, 1 );
            break;
        }
        case SYS_madvise:
        {
            update_result_errno( cpu, 0 ); // report success
            break;
        }
        case SYS_mprotect:
        {
            // Guest page protections are a no-op. Return success for libc callers.
            update_result_errno( cpu, 0 );
            break;
        }
        case SYS_set_robust_list:
        case SYS_prlimit64:
            update_result_errno( cpu, guest_prlimit64( cpu, (uint32_t) ACCESS_REG( REG_ARG0 ), (uint32_t) ACCESS_REG( REG_ARG1 ),
                                                       ACCESS_REG( REG_ARG2 ), ACCESS_REG( REG_ARG3 ) ) );
            break;
        case SYS_faccessat:
        {
            const char * pathname = (const char *) cpu.getmem( ACCESS_REG( REG_ARG1 ) );
            tracer.Trace( "  faccessat failing for path %s\n", pathname );

            errno = 2; // not found
            update_result_errno( cpu, -1 );
            break;
        }
        case SYS_getuid:
        case SYS_geteuid:
        case SYS_getgid:
        case SYS_getegid:
        {
            update_result_errno( cpu, 0x5549 ); // IU. Love wins all.
            break;
        }
        default:
        {
#if defined( M68 ) || defined( SPARCOS ) || defined( X32OS )
            printf( "error; ecall invoked with unknown command %u = %#x, a0 %#x, a1 %#x, a2 %#x\n",
                    syscall_id, syscall_id, ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ), ACCESS_REG( REG_ARG2 ) );
            tracer.Trace( "error; ecall invoked with unknown command %u = %#x, a0 %#x, a1 %#x, a2 %#x\n",
                          syscall_id, syscall_id, ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ), ACCESS_REG( REG_ARG2 ) );
#else
            printf( "error; ecall invoked with unknown command %" PRIu64 " = %" PRIx64 ", a0 %#" PRIx64 ", a1 %#" PRIx64 ", a2 %#" PRIx64 "\n",
                    syscall_id, syscall_id, ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ), ACCESS_REG( REG_ARG2 ) );
            tracer.Trace( "error; ecall invoked with unknown command %" PRIu64 " = %" PRIx64 ", a0 %#" PRIx64 ", a1 %#" PRIx64 ", a2 %#" PRIx64 "\n",
                          syscall_id, syscall_id, ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ), ACCESS_REG( REG_ARG2 ) );
#endif
            fflush( stdout );
            //ACCESS_REG( REG_RESULT ] = -1;
        }
    }
} //emulator_invoke_svc

#ifdef SPARCOS

#pragma warning(disable: 4127) // conditional expression is constant

void emulator_invoke_sparc_trap5( Sparc & cpu ) // called for trap #5 overflow of register window from save instrution
{
    // copy the register window that's marked as invalid / in-use to the memory location pointed to by the stack pointer o6 / 14 in the target register window

    cpu.set_cwp( cpu.next_save_cwp( cpu.get_cwp() ) ); // once because we're handling a trap
    cpu.set_cwp( cpu.next_save_cwp( cpu.get_cwp() ) ); // again for the nested save

    if ( 0 == cpu.Sparc_reg( 14 ) )
        emulator_hard_termination( cpu, "sp is 0 in overflow trap from a save instruction", cpu.pc );

    cpu.spill_window();

    #ifndef NDEBUG
    memset( & cpu.Sparc_reg( 16 ), 0, 64 ); // the register window can be trashed at this point. validate this is true in debug builds.
    #endif

    //tracer.Trace( "  sp being spilled to: %#x from register address %p, cwp:%u\n", cpu.Sparc_reg( 14 ), & cpu.Sparc_reg( 16 ), cpu.get_cwp() );
    //tracer.TraceBinaryData( cpu.getmem( cpu.Sparc_reg( 14 ) ), 64, 4 );

    cpu.set_cwp( cpu.next_restore_cwp( cpu.get_cwp() ) );

    // update the wim for the current register window to be valid so when save is retried it doesn't trap and
    // the window following cwp_new to in-use, so subsequent SAVE instructions will spill it

    cpu.wim = ( cpu.wim << ( cpu.NWINDOWS - 1 ) ) | ( cpu.wim >> 1 );
    if ( 32 != cpu.NWINDOWS )
        cpu.wim &= ( ( 1 << cpu.NWINDOWS ) - 1 ); // mask off unused high bits

    cpu.set_cwp( cpu.next_restore_cwp( cpu.get_cwp() ) ); // the equivalent of a RETT instruction
} //emulator_invoke_sparc_trap5

void emulator_invoke_sparc_trap6( Sparc & cpu ) // called for trap #6 underflow of register window from restore instruction
{
    // copy the register window that's marked as invalid / in-use from the current memory location pointed to by the stack pointer o6 / 14 in the target register window
    // note: offsetting next_save and next_restore calls are #ifdef'ed out for performance

#if CWP_REALITY // this isn't defined but could be to match what would happen in an actual handler
    cpu.set_cwp( cpu.next_save_cwp( cpu.get_cwp() ) ); // because we're handling a trap
    cpu.set_cwp( cpu.next_restore_cwp( cpu.get_cwp() ) ); // restore twice to point at the frame to restore
#endif
    cpu.set_cwp( cpu.next_restore_cwp( cpu.get_cwp() ) );

    if ( 0 == cpu.Sparc_reg( 14 ) )
        emulator_hard_termination( cpu, "sp is 0 in underflow trap from a restore instruction", cpu.get_cwp() );

    cpu.fill_window();

    //tracer.Trace( "  sp being unspilled from: %#x to register address %p, cwp:%u\n", cpu.Sparc_reg( 14 ), & cpu.Sparc_reg( 16 ), cpu.get_cwp() );
    //tracer.TraceBinaryData( cpu.getmem( cpu.Sparc_reg( 14 ) ), 64, 4 );

    cpu.set_cwp( cpu.next_save_cwp( cpu.get_cwp() ) ); // restore the original cwp
#if CWP_REALITY
    cpu.set_cwp( cpu.next_save_cwp( cpu.get_cwp() ) );
#endif

    cpu.wim = ( cpu.wim >> ( cpu.NWINDOWS - 1 ) ) | ( cpu.wim << 1 );
    if ( 32 != cpu.NWINDOWS )
        cpu.wim &= ( ( 1 << cpu.NWINDOWS ) - 1 ); // mask off unused high bits

#if CWP_REALITY
    cpu.set_cwp( cpu.next_restore_cwp( cpu.get_cwp() ) ); // the equivalent of a RETT instruction
#endif
} //emulator_invoke_sparc_trap6

#endif //SPARCOS

#ifdef M68

// called when trap #15 is invoked for an IDE68K emulator system call
// hard-code register values because they differ from linux syscall calling convention

void emulator_invoke_68k_trap15( m68000 & cpu )
{
    uint16_t svc = cpu.getui16( cpu.pc + 2 ); // two bytes that are two bytes past the trap instruction
    tracer.Trace( "68k trap 15: svc %u, reg0 %x\n", svc, ACCESS_REG( 0 ) );

    switch( svc )
    {
        case 0: // exit
        {
            g_terminate = true;
            cpu.end_emulation();
            g_exit_code = (int) ACCESS_REG( 0 );
            tracer.Trace( "  emulated app exit code %d\n", g_exit_code );
            break;
        }
        case 1: // putch
        {
            uint8_t val = (uint8_t) ACCESS_REG( 0 );
            SetBinaryMode bm( 10 == val );
            size_t written = write( 1, &val, 1 );
            update_result_errno( cpu, (REG_TYPE) written );
            break;
        }
        default:
        {
            tracer.Trace( "unimplemented 68k trap #15 service %u\n", svc );
            break;
        }
    }
} //emulator_invoke_68k_trap15

#pragma pack( push, 1 )

struct IOParam
{
    uint32_t qLink; // pointer
    int16_t qType;
    int16_t ioTrap;
    uint32_t ioCmdAddr; // pointer
    uint32_t ioCompletion; // pointer
    int16_t ioResult;
    uint32_t ioNamePtr; // pointer
    int16_t ioVRefNum;
    int16_t ioRefNum;
    char ioVersNum;
    char ioPermssn;
    uint32_t ioMisc; // pointer
    uint32_t ioBuffer; // pointer
    int32_t ioReqCount;
    int32_t ioActCount;
    int16_t ioPosMode;
    int32_t ioPosOffset;

    void swap_endianness()
    {
        qLink = swap_endian32( qLink );
        qType = swap_endian16( qType );
        ioTrap = swap_endian16( ioTrap );
        ioCmdAddr = swap_endian32( ioCmdAddr );
        ioCompletion = swap_endian32( ioCompletion );
        ioResult = swap_endian16( ioResult );
        ioNamePtr = swap_endian32( ioNamePtr );
        ioVRefNum = swap_endian16( ioVRefNum );
        ioRefNum = swap_endian16( ioRefNum );
        ioMisc = swap_endian32( ioMisc );
        ioBuffer = swap_endian32( ioBuffer );
        ioReqCount = swap_endian32( ioReqCount );
        ioActCount = swap_endian32( ioActCount );
        ioPosMode = swap_endian16( ioPosMode );
        ioPosOffset = swap_endian32( ioPosOffset );
    }

    void trace()
    {
        tracer.Trace( "  IOParam:\n" );
        tracer.Trace( "    qLink %#x\n", qLink );
        tracer.Trace( "    qType %#x\n", qType );
        tracer.Trace( "    ipTrap %#x\n", ioTrap );
        tracer.Trace( "    ioCmdAdddr %#x\n", ioCmdAddr );
        tracer.Trace( "    ioCompletion %#x\n", ioCompletion );
        tracer.Trace( "    ioResult %#x\n", ioResult );
        tracer.Trace( "    ioNamePtr %#x\n", ioNamePtr  );
        tracer.Trace( "    ioVRefNum %#x\n", ioVRefNum );
        tracer.Trace( "    ioRefNum %#x\n", ioRefNum );
        tracer.Trace( "    ioVersNum %#x\n", ioVersNum );
        tracer.Trace( "    ioPermssn %#x\n", ioPermssn );
        tracer.Trace( "    ioMisc %#x\n", ioMisc );
        tracer.Trace( "    ioBuffer %#x\n", ioBuffer );
        tracer.Trace( "    ioReqCount %#x\n", ioReqCount  );
        tracer.Trace( "    ioActCount %#x\n", ioActCount );
        tracer.Trace( "    ioPosMode %#x\n", ioPosMode );
        tracer.Trace( "    ioPosOffset %#x\n", ioPosOffset );
    }
};

#pragma pack(pop)

#define macos_trapa_async 0x0400

#define macos_trapa_open 0
#define macos_trapa_close 1
#define macos_trapa_read 2
#define macos_trapa_write 3
#define macos_trapa_exittoshell 0x9f4

#define macos_trapa_control 4

void emulator_invoke_68k_trap10( m68000 & cpu, uint16_t op )
{
    tracer.Trace( "68k a-line trap: op: %x\n", op );

    if ( macos_trapa_async & op )
    {
        tracer.Trace( "asynchronous calls aren't supported\n" );
        ACCESS_REG( 0 ) = EINVAL;
    }

    switch( op & 0xbff )
    {
        case macos_trapa_write:
        {
            IOParam * p = (IOParam *) cpu.getmem( cpu.aregs[ 0 ] );
            IOParam local = *p;
            local.swap_endianness();
            //local.trace();
            tracer.Trace( "  ioRefNum: %x, ioReqCount %x, ioBuffer %x, ioPosMode %x\n", local.ioRefNum, local.ioReqCount, local.ioBuffer, local.ioPosMode );
            if ( 1 == local.ioRefNum || 2 == local.ioRefNum ) // stdout / stderr
                tracer.Trace( "  writing '%.*s'\n", (int) local.ioReqCount, cpu.getmem( local.ioBuffer ) );
            tracer.TraceBinaryData( cpu.getmem( local.ioBuffer ), (uint32_t) local.ioReqCount, 4 );

            int32_t written;

#ifdef _WIN32
            written = (int32_t) WinWrite( local.ioRefNum, cpu.getmem( local.ioBuffer ), (int) local.ioReqCount );
#else
            written = (int32_t) write( local.ioRefNum, cpu.getmem( local.ioBuffer ), (int) local.ioReqCount );
#endif

            p->ioActCount = swap_endian32( written );
            ACCESS_REG( 0 ) = 0;
            break;
        }
        case macos_trapa_exittoshell:
        {
            g_terminate = true;
            cpu.end_emulation();
            g_exit_code = (int) ACCESS_REG( REG_ARG0 );
            tracer.Trace( "  emulated app exit code %d\n", g_exit_code );
            break;
        }
        default:
        {
            tracer.Trace( "unimplemented 68k trap #10 op %x\n", op );
            ACCESS_REG( 0 ) = EINVAL;
            break;
        }
    }
} //emulator_invoke_68k_trap10

#endif

#ifdef RVOS
static const char * riscv_register_names[ 32 ] =
{
    "zero", "ra", "sp",  "gp",  "tp", "t0", "t1", "t2",
    "s0",   "s1", "a0",  "a1",  "a2", "a3", "a4", "a5",
    "a6",   "a7", "s2",  "s3",  "s4", "s5", "s6", "s7",
    "s8",   "s9", "s10", "s11", "t3", "t4", "t5", "t6",
};
#endif

#ifdef X64OS
static const char * x64_register_names[16] = { "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15" };
#endif

#ifdef X32OS
static const char * x32_register_names[16] = { "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi" };
#endif

#ifdef SPARCOS
static const char * sparc_register_names[ 32 ] =
{
    "g0", "g1", "g2", "g3", "g4", "g5", "g6", "g7",
    "o0", "o1", "o2", "o3", "o4", "o5", "sp", "o7",
    "l0", "l1", "l2", "l3", "l4", "l5", "l6", "l7",
    "i0", "i1", "i2", "i3", "i4", "i5", "fp", "i7",
};
#endif

void emulator_hard_termination( CPUClass & cpu, const char *pcerr, uint64_t error_value )
{
    g_consoleConfig.RestoreConsole( false );

    printf( "hard termination!!!\n" );

    tracer.Trace( "%s (%s) fatal error: %s %0" PRIx64 "\n", APP_NAME, target_platform(), pcerr, error_value );
    printf( "%s (%s) fatal error: %s %0" PRIx64 "\n", APP_NAME, target_platform(), pcerr, error_value );

    uint64_t offset = 0;
#if defined( M68 ) || defined( SPARCOS ) || defined( X32OS )
    uint32_t offset32 = 0;
    const char * psymbol = emulator_symbol_lookup( REG_PROGRAM_COUNTER, offset32 );
    offset = offset32;
#else
    const char * psymbol = emulator_symbol_lookup( REG_PROGRAM_COUNTER, offset );
#endif

    if ( psymbol[ 0 ] )
    {
        tracer.Trace( "pc: %" PRIx64 " %s + %" PRIx64 "\n", (uint64_t) REG_PROGRAM_COUNTER, psymbol, offset );
        printf( "pc: %" PRIx64 " %s + %" PRIx64 "\n", (uint64_t) REG_PROGRAM_COUNTER, psymbol, offset );
    }
    else
    {
        tracer.Trace( "pc: %" PRIx64 "\n", (uint64_t) REG_PROGRAM_COUNTER );
        printf( "pc: %" PRIx64 "\n", (uint64_t) REG_PROGRAM_COUNTER );
    }

    tracer.Trace( "address space %" PRIx64 " to %" PRIx64 "\n", (uint64_t) g_base_address, (uint64_t) g_base_address + memory.size() );
    printf( "address space %" PRIx64 " to %" PRIx64 "\n", (uint64_t) g_base_address, (uint64_t) g_base_address + memory.size() );

    tracer.Trace( "  " );
    printf( "  " );

#ifdef M68

    for ( size_t i = 0; i < 8; i++ )
    {
        tracer.Trace( "d%zu: %8x, ", i, cpu.dregs[ i ].l );
        printf( "d%zu: %8x, ", i, cpu.dregs[ i ].l );

        if ( 3 == ( i & 3 ) )
        {
            tracer.Trace( "\n" );
            printf( "\n" );
            if ( 7 != i )
            {
                tracer.Trace( "  " );
                printf( "  " );
            }
        }
    }

    tracer.Trace( "  " );
    printf( "  " );

    for ( size_t i = 0; i < 8; i++ )
    {
        tracer.Trace( "a%zu: %8x, ", i, cpu.aregs[ i ] );
        printf( "a%zu: %8x, ", i, cpu.aregs[ i ] );

        if ( 3 == ( i & 3 ) )
        {
            tracer.Trace( "\n" );
            printf( "\n" );
            if ( 7 != i )
            {
                tracer.Trace( "  " );
                printf( "  " );
            }
        }
    }

#elif defined( X64OS )

    for ( size_t i = 0; i < 16; i++ )
    {
        tracer.Trace( "%4s: %16" PRIx64 ", ", x64_register_names[ i ], ACCESS_REG( i ) );
        printf( "%4s: %16" PRIx64 ", ", x64_register_names[ i ], ACCESS_REG( i ) );

        if ( 3 == ( i & 3 ) )
        {
            tracer.Trace( "\n" );
            printf( "\n" );
            if ( 31 != i )
            {
                tracer.Trace( "  " );
                printf( "  " );
            }
        }
    }

#elif defined( X32OS )

    for ( size_t i = 0; i < 8; i++ )
    {
        tracer.Trace( "%4s: %8x, ", x32_register_names[ i ], ACCESS_REG( i ) );
        printf( "%4s: %8x, ", x32_register_names[ i ], ACCESS_REG( i ) );

        if ( 3 == ( i & 3 ) )
        {
            tracer.Trace( "\n" );
            printf( "\n" );
            if ( 15 != i )
            {
                tracer.Trace( "  " );
                printf( "  " );
            }
        }
    }

    cpu.TraceDecoding();

#else

    for ( size_t i = 0; i < 32; i++ )
    {
#ifdef ARMOS
        tracer.Trace( "%02zu: %16" PRIx64 ", ", i, ACCESS_REG( i ) );
        printf( "%02zu: %16" PRIx64 ", ", i, ACCESS_REG( i ) );
#elif defined( SPARCOS )
        tracer.Trace( "%4s: %8x, ", sparc_register_names[ i ], ACCESS_REG( (uint32_t) i ) );
        printf( "%4s: %8x, ", sparc_register_names[ i ], ACCESS_REG( (uint32_t) i ) );
#elif defined( RVOS )
        tracer.Trace( "%4s: %16" PRIx64 ", ", riscv_register_names[ i ], ACCESS_REG( i ) );
        printf( "%4s: %16" PRIx64 ", ", riscv_register_names[ i ], ACCESS_REG( i ) );
#endif

        if ( 3 == ( i & 3 ) )
        {
            tracer.Trace( "\n" );
            printf( "\n" );
            if ( 31 != i )
            {
                tracer.Trace( "  " );
                printf( "  " );
            }
        }
    }

    cpu.trace_instructions( true );
#ifdef ARMOS
    cpu.trace_vregs();
#elif defined( SPARCOS )
    cpu.trace_fregs();
#endif

#endif // M68

    tracer.Trace( "%s\n", build_string() );
    printf( "%s\n", build_string() );

    tracer.Flush();
    fflush( stdout );
    exit( 1 );
} //emulator_hard_termination

#if defined( M68 )

const char * bdos_functions[] =
{
    "system reset",                        // 0
    "console input",
    "console output",
    "auxiliary input",
    "auxiliary output",
    "list output",
    "direct console i/o",
    "get i/o byte",
    "set i/o byte",
    "print string",
    "read console buffer",                 // 10
    "get console status",
    "return version number",
    "reset disk system",
    "select disk",
    "open file",
    "close file",
    "search for first",
    "search for next",
    "delete file",
    "read sequential",                     // 20
    "write sequential",
    "make file",
    "rename file",
    "return login vector",
    "return current disk",
    "set dma address",
    "27 is unused",
    "write protect disk",
    "get read-only vector",
    "set file attributes",                 // 30
    "get disk parmameters",
    "get/set user code",
    "read random",
    "write random",
    "compute file size",
    "set random record",
    "reset drive",
    "38 is unused",
    "39 is unused",
    "write random with zero fill",         // 40
    "41 is unused",
    "42 is unused",
    "43 is unused",
    "44 is unused",
    "45 is unused",
    "get disk free space",
    "chain to program",
    "flush buffers",
    "49 is unused",
    "direct BIOS call",                    // 50
    "51 is unused",
    "52 is unused",
    "53 is unused",
    "54 is unused",
    "55 is unused",
    "56 is unused",
    "57 is unused",
    "58 is unused",
    "program load",
    "60 is unused",                        // 60
    "set exception vector",
    "set supervisor state",
    "get/set tpa limits"
};

const char * bdos_function( uint32_t id )
{
    if ( id < _countof( bdos_functions ) )
        return bdos_functions[ id ];

    if ( 45 == id )
        return "non - cp/m 2.2: set action on hardware error";
    if ( 48 == id )
        return "non - cp/m 2.2: empty disk buffers";
    if ( 105 == id )
        return "non - cp/m 2.2: get date and time";
    if ( 108 == id )
        return "cp/m v3 get/put exit code";
    if ( 155 == id )
        return "non - cp/m 2.2: get date and time with seconds";

    return "unknown";
} //bdos_function

const char * bios_functions[] =
{
    "initialization",                      // 0
    "warm boot",
    "console status",
    "read console character in",
    "write console character out",
    "list",
    "auxiliary output",
    "auxiliary input",
    "home",
    "selet disk drive",
    "set track number",                    // 10
    "set sector number",
    "set dma address",
    "read selected sector",
    "write selected sector",
    "return list status",
    "sector translate",
    "17 is unused",
    "get memory region table address",
    "get i/o mapping byte",
    "set i/o mapping byte",                // 20
    "flush buffers",
    "set exception handler address"
};

const char * bios_function( uint32_t id )
{
    if ( id < _countof( bios_functions ) )
        return bios_functions[ id ];

    return "unknown";
} //bios_function

void append_string( char * pc, const char * a )
{
    size_t len = strlen( pc );
    if ( 0 != len )
    {
        pc[ len++ ] = ',';
        pc[ len++ ] = ' ';
    }

    strcpy( pc + len, a );
} //append_string

#pragma pack( push, 1 )
// In the file, each symbol is 14 bytes: an 8-byte name padded with nulls (but not terminated if
// it is 8 characters long), a 16-bit type, and a 32-bit value. In memory the name has room for a null.

const size_t cbSymbolEntryCPMFile = 14;

struct SymbolEntryCPM
{
    char name[ 9 ];
    uint16_t type;
    uint32_t value;

    void swap_endianness()
    {
        type = swap_endian16( type );
        value = swap_endian32( value );
    }

    const char * get_type()
    {
        static char ac[ 80 ];
        ac[ 0 ] = 0;

        if ( 0x8000 & type )
            append_string( ac, "defined" );
        if ( 0x4000 & type )
            append_string( ac, "equated" );
        if ( 0x2000 & type )
            append_string( ac, "global" );
        if ( 0x1000 & type )
            append_string( ac, "equated-register" );
        if ( 0x800 & type )
            append_string( ac, "external reference" );
        if ( 0x400 & type )
            append_string( ac, "data-based-relocatable" );
        if ( 0x200 & type )
            append_string( ac, "text-based-relocatable" );
        if ( 0x100 & type )
            append_string( ac, "bss-based-relocatable" );

        return ac;
    }

    void trace()
    {
        tracer.Trace( "  %#16x", value );
        tracer.Trace( "  %10s", name );
        tracer.Trace( "  %s\n", get_type() );
    }
};
#pragma pack(pop)

static vector<SymbolEntryCPM> g_cpmSymbols;

static int symbol_find_compare_cpm( const void * a, const void * b )
{
    SymbolEntryCPM & sa = * (SymbolEntryCPM *) a;
    SymbolEntryCPM & sb = * (SymbolEntryCPM *) b;

    if ( 0 == sa.name[0] ) // a is the key
    {
        SymbolEntryCPM * pnext = ( ( & sb ) + 1 );
        if ( ( sa.value == sb.value ) || ( sa.value > sb.value && sa.value < pnext->value ) )
            return 0;
    }
    else // b is the key
    {
        SymbolEntryCPM * pnext = ( ( & sa ) + 1 );
        if ( ( sb.value == sa.value ) || ( sb.value > sa.value && sb.value < pnext->value ) )
            return 0;
    }

    if ( sa.value > sb.value )
        return 1;
    return -1;
} //symbol_find_compare_cpm

#endif //M68

#if defined( M68 ) || defined( SPARCOS ) || defined( X32OS )

static int symbol_find_compare32( const void * a, const void * b )
{
    ElfSymbol32 & sa = * (ElfSymbol32 *) a;
    ElfSymbol32 & sb = * (ElfSymbol32 *) b;

    if ( 0 == sa.size ) // a is the key
    {
        if ( ( sa.value == sb.value ) || ( sa.value > sb.value && sa.value < ( sb.value + sb.size ) ) )
            return 0;
    }
    else // b is the key
    {
        if ( ( sb.value == sa.value ) || ( sb.value > sa.value && sb.value < ( sa.value + sa.size ) ) )
            return 0;
    }

    if ( sa.value > sb.value )
        return 1;
    return -1;
} //symbol_find_compare32

#else // M68 || SPARCOS || X32OS

static int symbol_find_compare( const void * a, const void * b )
{
    ElfSymbol64 & sa = * (ElfSymbol64 *) a;
    ElfSymbol64 & sb = * (ElfSymbol64 *) b;

    if ( 0 == sa.size ) // a is the key
    {
        if ( sa.value >= sb.value && sa.value < ( sb.value + sb.size ) )
            return 0;
    }
    else // b is the key
    {
        if ( sb.value >= sa.value && sb.value < ( sa.value + sa.size ) )
            return 0;
    }

    if ( sa.value > sb.value )
        return 1;
    return -1;
} //symbol_find_compare

#endif // M68 || SPARCOS || X32OS

vector<char> g_string_table;      // strings in the elf image
vector<ElfSymbol64> g_symbols;    // symbols in the elf image
vector<ElfSymbol32> g_symbols32;  // symbols in the elf image

// Returns an empty string for offsets outside of the table: stripped images may not have one
static const char * elf_string( const vector<char> & table, size_t offset )
{
    return ( offset < table.size() ) ? table.data() + offset : "";
} //elf_string

// returns the best guess for a symbol name for the address

#if defined( M68 ) || defined( SPARCOS ) || defined( X32OS )

#ifdef X32OS
const char * emulator_symbol_lookup( uint64_t address, uint64_t & offset )
{
    uint32_t offset32;
    const char * result = emulator_symbol_lookup( (uint32_t) address, offset32 );
    offset = offset32;
    return result;
} //emulator_symbol_lookup
#endif

const char * emulator_symbol_lookup( uint32_t address, uint32_t & offset )
{
    if ( address < g_base_address || address > ( g_base_address + memory.size() ) )
        return "";

    // if no elf symbols, try CP/M symbols

    if ( 0 == g_symbols32.size() )
    {
#ifdef M68
        if ( 0 != g_cpmSymbols.size() )
        {
            SymbolEntryCPM key = {0};
            key.value = address;
            SymbolEntryCPM * psym = (SymbolEntryCPM *) my_bsearch( &key, g_cpmSymbols.data(), g_cpmSymbols.size(), sizeof( key ), symbol_find_compare_cpm );
            if ( 0 != psym )
            {
                offset = address - psym->value;
                return psym->name;
            }
        }
#endif //M68

        return "";
    }

    if ( 0 == g_symbols32.size() )
        return "";

    ElfSymbol32 key = {0};
    key.value = address;

    ElfSymbol32 * psym = (ElfSymbol32 *) my_bsearch( &key, g_symbols32.data(), g_symbols32.size(), sizeof( key ), symbol_find_compare32 );

    if ( 0 != psym )
    {
        offset = address - psym->value;
        return elf_string( g_string_table, psym->name );
    }

    offset = 0;
    return "";
} //emulator_symbol_lookup

static int symbol_compare32( const void * a, const void * b )
{
    ElfSymbol32 * pa = (ElfSymbol32 *) a;
    ElfSymbol32 * pb = (ElfSymbol32 *) b;

    if ( pa->value > pb->value )
        return 1;
    if ( pa->value == pb->value )
        return 0;
    return -1;
} //symbol_compare32

#else // M68 || SPARCOS || X32OS

const char * emulator_symbol_lookup( uint64_t address, uint64_t & offset )
{
    if ( address < g_base_address || address > ( g_base_address + memory.size() ) || ( 0 == g_symbols.size() ) )
        return "";

    ElfSymbol64 key = {0};
    key.value = address;

    ElfSymbol64 * psym = (ElfSymbol64 *) my_bsearch( &key, g_symbols.data(), g_symbols.size(), sizeof( key ), symbol_find_compare );

    if ( 0 != psym )
    {
        offset = address - psym->value;
        return elf_string( g_string_table, psym->name );
    }

    offset = 0;
    return "";
} //emulator_symbol_lookup

static int symbol_compare( const void * a, const void * b )
{
    ElfSymbol64 * pa = (ElfSymbol64 *) a;
    ElfSymbol64 * pb = (ElfSymbol64 *) b;

    if ( pa->value > pb->value )
        return 1;
    if ( pa->value == pb->value )
        return 0;
    return -1;
} //symbol_compare

#endif //M68

static void remove_spaces( char * p )
{
    char * o;
    for ( o = p; *p; p++ )
    {
        if ( ' ' != *p )
            *o++ = *p;
    }
    *o = 0;
} //remove_spaces

static const char * image_type( uint16_t e_type )
{
    if ( 0 == e_type )
        return "et none";
    if ( 1 == e_type )
        return "et relocatable file";
    if ( 2 == e_type )
        return "et executable";
    if ( 3 == e_type )
        return "et dynamic linked shared object";
    if ( 4 == e_type )
        return "et core file";
    return "et unknown";
} //image_type

static int ends_with( const char * str, const char * end )
{
    size_t len = strlen( str );
    size_t lenend = strlen( end );

    if ( len < lenend )
        return false;

    return ( 0 == _stricmp( str + len - lenend, end ) );
} //ends_with

#ifdef M68

#define CPM_FILENAME_LEN ( 8 + 3 + 1 + 1 ) // name + type + dot + null

// this struct is used to cache FILE * objects to avoid open/close for each file access

struct FileEntry
{
    char acName[ CPM_FILENAME_LEN ];
    FILE * fp;
};

#pragma pack( push, 1 )
struct CPM3DateTime
{
    uint16_t day; // day 1 is 1 January 1978
    uint8_t hour; // packed bcd (nibbles for each digit)
    uint8_t minute; // packed bcd
    uint8_t second; // packed bcd. for BDOS 155, not BDOS 105

    void swap_endian()
    {
        day = swap_endian16( day );
    }
};
#pragma pack(pop)

uint8_t packBCD( uint8_t x )
{
    return (uint8_t) ( ( ( x / 10 ) << 4 ) | ( x % 10 ) );
} //packBCD

static bool g_forceLowercase = false;
static uint8_t * g_DMA = 0;
static vector<FileEntry> g_fileEntries;

FILE * RemoveFileEntry( char * name )
{
    for ( size_t i = 0; i < g_fileEntries.size(); i++ )
    {
        if ( !strcmp( name, g_fileEntries[ i ].acName ) )
        {
            FILE * fp = g_fileEntries[ i ].fp;
            tracer.Trace( "  removing file entry '%s'\n", name );
            g_fileEntries.erase( g_fileEntries.begin() + i );
            return fp;
        }
    }

    tracer.Trace( "ERROR: could not remove file entry for '%s'\n", name );
    return 0;
} //RemoveFileEntry

FILE * FindFileEntry( char * name )
{
    for ( size_t i = 0; i < g_fileEntries.size(); i++ )
    {
        if ( !strcmp( name, g_fileEntries[ i ].acName ) )
        {
            tracer.Trace( "  found file entry '%s'\n", name );
            return g_fileEntries[ i ].fp;
        }
    }

    tracer.Trace( "  could not find an open file entry for '%s'; that might be OK\n", name );
    return 0;
} //FindFileEntry

#pragma pack( push, 1 )

struct ExceptionParameterBlockCPM
{
    uint16_t vector;
    uint32_t newValue;
    uint32_t oldValue;

    void swap_endianness()
    {
        vector = swap_endian16( vector );
        newValue = swap_endian32( newValue );
        oldValue = swap_endian32( oldValue );
    }

    void trace()
    {
        tracer.Trace( "  ExceptionParameterBlockCPM:\n" );
        tracer.Trace( "    vector %#x\n", vector );
        tracer.Trace( "    newValue %#x\n", newValue );
        tracer.Trace( "    oldValue %#x\n", oldValue );
    }
};

struct LoadParameterBlockCPM
{
    uint32_t fcbOfChildApp;      // the calling app must have opened the file that's here
    uint32_t lowestAddress;      // the calling app specifies this
    uint32_t highestAddress;     // the calling app specifies this
    uint32_t childBasePage;      // returned by bdos
    uint32_t childStackPointer;  // returned by bdos
    uint16_t loaderControlFlags; // 0 == load in lowest possible address. 1 == load in highest possible address

    void swap_endianness()
    {
         fcbOfChildApp = swap_endian32( fcbOfChildApp );
         lowestAddress = swap_endian32( lowestAddress );
         highestAddress = swap_endian32( highestAddress );
         childBasePage = swap_endian32( childBasePage );
         childStackPointer = swap_endian32( childStackPointer );
         loaderControlFlags= swap_endian16( loaderControlFlags );
    }

    void trace()
    {
        tracer.Trace( "  load parameter block:\n" );
        tracer.Trace( "    fcb of child app:               %lx\n", fcbOfChildApp );
        tracer.Trace( "    lowest address of child app:    %lx\n", lowestAddress );
        tracer.Trace( "    highest address of child app:   %lx\n", highestAddress );
        tracer.Trace( "    child base page from bdos:      %lx\n", childBasePage );
        tracer.Trace( "    child stack pointer from bdos:  %lx\n", childStackPointer );
        tracer.Trace( "    loader control flags:           %x\n", loaderControlFlags );
    }
};

struct HeaderCPM68K    // .68k executable files for cp/m 68k v1.3
{
    uint16_t signature;
    uint32_t cb_text;
    uint32_t cb_data;
    uint32_t cb_bss;
    uint32_t cb_symbols;
    uint32_t reserved;
    uint32_t text_start;
    uint16_t relocation_flag; // two bytes, but only the low byte has the flag

    void swap_endianness()
    {
        signature = swap_endian16( signature );
        cb_text = swap_endian32( cb_text );
        cb_data = swap_endian32( cb_data );
        cb_bss = swap_endian32( cb_bss );
        cb_symbols = swap_endian32( cb_symbols );
        reserved = swap_endian32( reserved );
        text_start = swap_endian32( text_start );
        relocation_flag = swap_endian16( relocation_flag );
    }

    void trace()
    {
        tracer.Trace( "cpm68k executable header:\n" );
        tracer.Trace( "  signature: %#x\n", signature );
        tracer.Trace( "  cb_text: %#x\n", cb_text );
        tracer.Trace( "  cb_data: %#x\n", cb_data );
        tracer.Trace( "  cb_bss: %#x\n", cb_bss );
        tracer.Trace( "  cb_symbols: %#x\n", cb_symbols );
        tracer.Trace( "  reserved: %#x\n", reserved );
        tracer.Trace( "  text_start: %#x\n", text_start );
        tracer.Trace( "  relocation_flag: %#x\n", relocation_flag );
    }
};

const uint32_t CPM68K_MAX_RECORD = 0x3ffff; // largest random record number: 32 megabytes per file

FILE * fopen_cpm( const char * name )
{
    // open for update, or for reading if the host file is read-only. CP/M can open a read-only file; writes to it fail.

    FILE * fp = fopen( name, "r+b" );
    if ( !fp && ( EACCES == errno || EPERM == errno || EROFS == errno ) )
    {
        fp = fopen( name, "rb" );
        tracer.Trace( "  '%s' is read-only; opened for reading: %p\n", name, fp );
    }
    return fp;
} //fopen_cpm

// The one drive, A, is described as a 32 megabyte hard disk: 4K blocks (BSH 5, BLM 31, EXM 1 since DSM > 255),
// 8192 blocks (DSM is the highest block number), 2048 directory entries, no checksum vector, no reserved tracks.

const uint16_t CPM68K_DPB_SPT = 128;
const uint8_t CPM68K_DPB_BSH = 5;
const uint8_t CPM68K_DPB_BLM = 31;
const uint8_t CPM68K_DPB_EXM = 1;
const uint16_t CPM68K_DPB_DSM = 8191;
const uint16_t CPM68K_DPB_DRM = 2047;
const uint32_t CPM68K_DISK_SECTORS = ( (uint32_t) CPM68K_DPB_DSM + 1 ) * ( CPM68K_DPB_BLM + 1 );

void write_cpm68k_dpb( uint8_t * p )
{
    // Figure 4-2 of the Programmer's Guide: SPT, BSH, BLM, EXM, reserved, DSM, DRM, reserved, CKS, OFF; big-endian
    auto put16 = [ & ]( size_t o, uint16_t v ) { p[ o ] = (uint8_t) ( v >> 8 ); p[ o + 1 ] = (uint8_t) v; };
    memset( p, 0, 16 );
    put16( 0, CPM68K_DPB_SPT );
    p[ 2 ] = CPM68K_DPB_BSH;
    p[ 3 ] = CPM68K_DPB_BLM;
    p[ 4 ] = CPM68K_DPB_EXM;
    put16( 6, CPM68K_DPB_DSM );
    put16( 8, CPM68K_DPB_DRM );
} //write_cpm68k_dpb

uint32_t cpm68k_free_sectors()
{
    // The disk is fictional and files live on the host, so report the whole disk as free (in 128-byte
    // sectors). Asking the host isn't portable: nested emulators don't implement the statfs system call.

    return CPM68K_DISK_SECTORS;
} //cpm68k_free_sectors

struct FCBCPM68K // file control block for cp/m
{
    uint8_t dr;         // drive
    char f[ 8 ];        // filename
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

    void make_filename( char * p )
    {
        for ( int i = 0; i < 8; i++ )
        {
            if ( ' ' == ( 0x7f & f[ i ] ) )
                break;
            *p++ = ( 0x7f & f[ i ] );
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
    } //make_filename

    // r0 and r1 are a 16-bit count of 128 byte records in CP/M 2.2. For CP/M 68K, reverse the byte ordering and add r2

    uint32_t GetRandomIOOffset() { return ( (uint32_t) this->r0 << 16 ) | ( (uint32_t) this->r1 << 8 ) | this->r2; }

    void SetRandomIOOffset( uint32_t o )
    {
        this->r2 = ( 0xff & o );
        this->r1 = ( 0xff & ( o >> 8 ) );
        this->r0 = ( 0xff & ( o >> 16 ) );
    } //SetRandomIOOffset

    void SetRecordCount( FILE * fp )
    {
        // set rc to file size in 128 byte records if < 16k, else 128
        uint32_t file_size = portable_filelen( fp );
        if ( file_size >= ( 16 * 1024 ) ) // CP/M 2.2 does this and Whitesmith C's A80.COM and LNK.COM depend on it
            this->rc = 128;
        else
        {
            uint32_t tail_size = ( file_size % ( 16 * 1024 ) ); // won't matter because of 16k check above
            this->rc = (uint8_t) ( tail_size / 128 );
            if ( 0 != ( tail_size % 128 ) )
                this->rc++;
        }
    } //SetRecordCount

    void UpdateSequentialOffset( uint32_t offset )
    {
        cr = (uint8_t) ( ( offset % ( (uint32_t) 16 * 1024 ) ) / (uint32_t) 128 );
        ex = (uint8_t) ( ( offset % ( (uint32_t) 512 * 1024 ) ) / ( (uint32_t) 16 * 1024 ) );
        s2 = (uint8_t) ( offset / ( (uint32_t) 512 * 1024 ) );
        #ifdef WATCOMDOS
        tracer.Trace( "  new offset: %u, s2 %u, ex %u, cr %u\n", (uint16_t) offset, (uint16_t) s2, (uint16_t) ex, (uint16_t) cr );
        #else
        tracer.Trace( "  new offset: %u, s2 %u, ex %u, cr %u\n", offset, s2, ex, cr );
        #endif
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
        tracer.Trace( "  FCB at address %04x:\n", (uint32_t) ( (uint8_t * ) this - memory.data() ) );
        tracer.Trace( "    drive:    %#x == %c\n", dr, ( 0 == dr ) ? 'A' : 'A' + dr - 1 );
        tracer.Trace( "    filename: '%c%c%c%c%c%c%c%c'\n", 0x7f & f[0], 0x7f & f[1], 0x7f & f[2], 0x7f & f[3],
                                                            0x7f & f[4], 0x7f & f[5], 0x7f & f[6], 0x7f & f[7] );
        tracer.Trace( "    filetype: '%c%c%c'\n", 0x7f & t[0], 0x7f & t[1], 0x7f & t[2] );
        tracer.Trace( "    R S A:    %d %d %d\n", 0 != ( 0x80 & t[0] ), 0 != ( 0x80 & t[1] ), 0 != ( 0x80 & t[2] ) );
        tracer.Trace( "    ex:       %d\n", ex );
        tracer.Trace( "    s1:       %u\n", s1 );
        tracer.Trace( "    s2:       %u\n", s2 );
        tracer.Trace( "    rc:       %u\n", rc );
        if ( !justArg )
        {
            tracer.Trace( "    cr:       %u\n", cr );
            tracer.Trace( "    r0:       %u\n", r0 );
            tracer.Trace( "    r1:       %u\n", r1 );
            tracer.Trace( "    r2:       %u\n", r2 );
        }
    } //Trace
};

struct BasePageCPM // base page for cp/m -- the first 256 bytes in memory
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
        tracer.Trace( "base page:\n" );
        tracer.Trace( "  lowest tpa:       %lx\n", swap_endian32( lowest_tpa ) );
        tracer.Trace( "  highest tpa:      %lx\n", swap_endian32( highest_tpa ) );
        tracer.Trace( "  start_text:       %lx\n", swap_endian32( start_text ) );
        tracer.Trace( "  cb_text:          %lx\n", swap_endian32( cb_text ) );
        tracer.Trace( "  start_data:       %lx\n", swap_endian32( start_data ) );
        tracer.Trace( "  cb_data:          %lx\n", swap_endian32( cb_data ) );
        tracer.Trace( "  start_bss:        %lx\n", swap_endian32( start_bss ) );
        tracer.Trace( "  cb_bss:           %lx\n", swap_endian32( cb_bss ) );
        tracer.Trace( "  cb_after_bss:     %lx\n", swap_endian32( cb_after_bss ) );
        tracer.Trace( "  cb_command_tail:  %x\n",  cb_command_tail );
        tracer.TraceBinaryData( command_tail, 127, 4 );
    }
};

#pragma pack(pop)

static int symbol_compare_cpm( const void * a, const void * b )
{
    SymbolEntryCPM * pa = (SymbolEntryCPM *) a;
    SymbolEntryCPM * pb = (SymbolEntryCPM *) b;

    if ( pa->value > pb->value )
        return 1;
    if ( pa->value == pb->value )
        return 0;
    return -1;
} //symbol_compare_cpm

static bool is_ccp_delimiter( char c )
{
    // the CP/M-68K CCP's delimiters for filenames in fill_fcb()
    return ( (uint8_t) c <= ' ' ) || ( 0 != strchr( "><.,=[];|&/()+-\\", c ) );
} //is_ccp_delimiter

void write_fcb_arg( FCBCPM68K * arg, const char * pc )
{
    // Fill a base page FCB from one command line argument the way the CP/M-68K CCP's fill_fcb() does:
    // the drive is the one named or else the current disk (A, so 1); * fills the rest of the name or type
    // with ?; a name stops at the first delimiter and is truncated to 8.3; and a missing argument leaves
    // a blank name. The CCP uppercases the whole command line; here only the FCBs are uppercased.

    memset( arg, 0, sizeof( FCBCPM68K ) );
    memset( arg->f, ' ', sizeof( arg->f ) );
    memset( arg->t, ' ', sizeof( arg->t ) );
    arg->dr = 1;

    if ( !pc || !*pc )
        return;

    if ( ':' == pc[ 1 ] )
    {
        arg->dr = (uint8_t) ( toupper( pc[ 0 ] ) - 'A' + 1 );
        pc += 2;
    }

    auto fill = [ & ]( char * field, size_t len )
    {
        for ( size_t i = 0; i < len; i++ )
        {
            if ( '*' == *pc )
                field[ i ] = '?'; // doesn't advance, so the rest of the field is ? too
            else if ( !is_ccp_delimiter( *pc ) )
                field[ i ] = (char) toupper( *pc++ );
            else
                field[ i ] = ' ';
        }
        while ( !is_ccp_delimiter( *pc ) ) // skip the rest of a long name, including a *
            pc++;
    };

    fill( arg->f, sizeof( arg->f ) );
    if ( '.' == *pc )
    {
        pc++;
        fill( arg->t, sizeof( arg->t ) );
    }
} //write_fcb_arg

static bool g_redirectedInputExhausted = false; // a read found the end of redirected input
static bool g_redirectedInputConsumed = false;  // the app has read at least one redirected character

char get_next_kbd_char()
{
    if ( g_redirectedInputExhausted )
        return 13;

    int ch = ConsoleConfiguration::portable_getch();

    if ( EOF == ch && !isatty( fileno( stdin ) ) )
    {
        // Redirected input is exhausted and the app is waiting for a keystroke that can never come.
        // Returning EOF would hand it 0xff forever (an app asking Y/N loops on it), so return a CR to
        // finish any line being read, and end_app_if_input_exhausted() ends the app as if it exited.

        tracer.Trace( "  redirected input is exhausted; ending the app\n" );
        g_redirectedInputExhausted = true;
        return 13;
    }

    if ( !isatty( fileno( stdin ) ) )
        g_redirectedInputConsumed = true;

    return (char) ch;
} //get_next_kbd_char

void end_app_if_input_exhausted( m68000 & cpu )
{
    if ( g_redirectedInputExhausted && !g_terminate )
    {
        g_terminate = true;
        cpu.end_emulation();
    }
} //end_app_if_input_exhausted

bool is_kbd_char_available()
{
    if ( g_consoleConfig.portable_kbhit() )
        return true;

    // For redirected input, portable_kbhit() is false only at the end of the input. If the app has read
    // some of it, it's using the input, and polling now means it's waiting for more that can't come.
    // Say a character is ready so its next read ends it (see get_next_kbd_char). An app that never
    // read input (e.g. checking for an abort key with stdin from /dev/null) keeps running.

    return g_redirectedInputExhausted || ( g_redirectedInputConsumed && !isatty( fileno( stdin ) ) );
} //is_kbd_char_available

bool cpm_read_console( char * buf, size_t bufsize, uint8_t & out_len )
{
    char ch = 0;
    out_len = 0;
    while ( out_len < (uint8_t) bufsize )
    {
        ch = (char) get_next_kbd_char();
        tracer.Trace( "  get_next_kbd_char read character %02x -- '%c'\n", ch, printable( ch ) );

        // CP/M read console buffer treats these control characters as special: c, e, h, j, m, r, u, x
        // per http://www.gaby.de/cpm/manuals/archive/cpm22htm/ch5.htm
        // Only c, h, j, and m are currently handled correctly.
        // ^c means exit the currently running app in CP/M if it's the first character in the buffer

        if ( ( 3 == ch ) && ( 0 == out_len ) )
            return true;

        if ( '\n' == ch || '\r' == ch )
            break;

        if ( 0x7f == ch || 8 == ch ) // backspace (it's not 8 for some reason)
        {
            if ( out_len > 0 )
            {
                printf( "\x8 \x8" );
                fflush( stdout );
                out_len--;
            }
        }
        else if ( 0x10 == ch ) // ^p. start echoing to the printer. ignore
            continue;
        else if ( 0x12 == ch ) // ^r. emits a '#' then retypes the current line after a new line
        {
            printf( "#\n" );
            for ( char i = 0; i < out_len; i++ )
                send_character( buf[ i ] );
            fflush( stdout );
        }
        else if ( 0x15 == ch ) // ^u. write '#', discard current line, and move to next line for input
        {
            printf( "#\n" );
            out_len = 0;
            fflush( stdout );
        }
        else if ( 0x18 == ch ) // ^x. removes all characters typed so far and starts again
        {
            for ( char i = 0; i < out_len; i++ )
                printf( "\x8 \x8" );
            out_len = 0;
            fflush( stdout );
        }
        else
        {
            send_character( ch );
            fflush( stdout );
            buf[ out_len++ ] = ch;
        }
    }

    return false;
} //cpm_read_console

bool read_symbols_cpm( FILE * fp, HeaderCPM68K & head, uint32_t text_base, uint32_t data_base, uint32_t bss_base )
{
    if ( 0 != head.cb_symbols ) // if they exist, load symbols so disassembly and hard termination can show them
    {
        uint32_t symbol_count = (uint32_t) ( head.cb_symbols / cbSymbolEntryCPMFile );
        vector<uint8_t> file_symbols( head.cb_symbols );
        fseek( fp, (long) sizeof( head ) + head.cb_text + head.cb_data, SEEK_SET );
        size_t read = fread( file_symbols.data(), head.cb_symbols, 1, fp );
        if ( 1 != read )
        {
            printf( "can't read symbol data of cp/m 68k image file\n" );
            return false;
        }

        g_cpmSymbols.resize( symbol_count );
        for ( uint32_t i = 0; i < symbol_count; i++ )
        {
            SymbolEntryCPM & sym = g_cpmSymbols[ i ];
            const uint8_t * pentry = file_symbols.data() + i * cbSymbolEntryCPMFile;
            memcpy( sym.name, pentry, 8 );
            sym.name[ 8 ] = 0; // names of 8 characters aren't null-terminated in the file
            memcpy( & sym.type, pentry + 8, sizeof( sym.type ) );
            memcpy( & sym.value, pentry + 10, sizeof( sym.value ) );
            sym.swap_endianness();
            if ( sym.type & 0x400 )
                sym.value += data_base;
            else if ( sym.type & 0x200 )
                sym.value += text_base;
            else if ( sym.type & 0x100 )
                sym.value += bss_base;
        }

        // add a final entry with a very large value so the lookup doesn't have to worry about that edge case

        SymbolEntryCPM last;
        strcpy( last.name, "!last" );
        last.type = 0;
        last.value = 0xffffffff;
        g_cpmSymbols.push_back( last );

        my_qsort( g_cpmSymbols.data(), g_cpmSymbols.size(), sizeof( SymbolEntryCPM ), symbol_compare_cpm );

        tracer.Trace( "symbols:\n" );
        for ( uint32_t i = 0; i < symbol_count; i++ )
            g_cpmSymbols[ i ].trace();
    }

    return true;
} //read_symbols_cpm

bool handle_relocations_cpm( FILE * fp, HeaderCPM68K & head, uint32_t text_base, uint32_t data_base, uint32_t bss_base )
{
    if ( 0 == head.relocation_flag ) // 0 means they exist
    {
        uint16_t * pimage = (uint16_t *) ( memory.data() + text_base );
        uint32_t relocation_words = ( head.cb_text + head.cb_data ) / 2;
        vector<uint16_t> relocations;
        relocations.resize( relocation_words );
        fseek( fp, (long) sizeof( head ) + head.cb_text + head.cb_data + head.cb_symbols, SEEK_SET );
        size_t read = fread( relocations.data(), relocation_words * 2, 1, fp );
        if ( 1 != read )
        {
            printf( "can't read relocations data of cp/m 68k image file\n" );
            return false;
        }

        bool longword_mode = false;

        for ( uint32_t i = 0; i < relocation_words; i++ )
        {
            uint16_t r = 7 & swap_endian16( relocations[ i ] );

            if ( r >= 1 && r <= 3 )
            {
                uint32_t base = ( 1 == r ) ? data_base : ( 2 == r ) ? text_base : bss_base;
                if ( longword_mode )
                {
                    // CP/M longwords may start at an odd word offset.
                    uint32_t value;
                    memcpy( &value, pimage + i - 1, sizeof( value ) );
                    value = swap_endian32( base + swap_endian32( value ) );
                    memcpy( pimage + i - 1, &value, sizeof( value ) );
                    longword_mode = false;
                }
                else
                    pimage[ i ] = swap_endian16( (uint16_t) base + swap_endian16( pimage[ i ] ) );
            }
            else if ( 5 == r )
                longword_mode = true;
            else
                longword_mode = false;
        }
    }

    return true;
} //handle_relocations_cpm

// bdos 59 is invoked by apps including DDT

bool load59_cpm68k( FILE *fp, uint32_t lowestAddress, uint32_t highestAddress, uint16_t loaderControlFlags, uint32_t & basePage, uint32_t & stackPointer )
{
    if ( 0 != loaderControlFlags )
    {
        tracer.Trace( "ERROR: only loading to lowest address is implemented\n" );
        printf( "ERROR: only loading to lowest address is implemented\n" );
        return false;
    }

    g_cpmSymbols.resize( 0 ); // throw away parent symbols
    uint32_t child_memory_size = highestAddress + 1 - lowestAddress;

    fseek( fp, (long) 0, SEEK_SET );
    HeaderCPM68K head;
    size_t read = fread( &head, sizeof( head ), 1, fp );
    if ( 1 != read )
    {
        printf( "can't read header of cp/m 68k image file\n" );
        return false;
    }

    head.swap_endianness();
    head.trace();

    if ( 0x601a != head.signature )
    {
        printf( "header of cp/m 68k image file isn't standard 0x601a:\n" );
        return false;
    }

    if ( 0 == lowestAddress )    // ddt loads debugged apps at 0. Don't overwrite trap vectors; use a standard address
        lowestAddress = 0x7a00;

    uint32_t text_base;
    if ( 0 != head.relocation_flag ) // 0 means they exist, != 0 means they don't exist
        text_base = head.text_start;
    else
        text_base = lowestAddress + 0x100; // leave room for the base page

    uint32_t image_size = head.cb_text + head.cb_data + head.cb_bss;
    basePage = lowestAddress;
    stackPointer = highestAddress & 0xfffffffe; // make sure it's 2-byte aligned
    BasePageCPM * pbasepage = (BasePageCPM *) ( memory.data() + basePage );

    fseek( fp, (long) sizeof( head ), SEEK_SET );
    read = fread( memory.data() + text_base, head.cb_text + head.cb_data, 1, fp );
    if ( 1 != read )
    {
        printf( "can't read text and data segments of cp/m 68k image file\n" );
        return false;
    }

    tracer.Trace( "  read %x bytes of text and data at offset %x\n", head.cb_text + head.cb_data, text_base );

    // malloc / brk in the C runtime for DR C use some of these values

    pbasepage->lowest_tpa = swap_endian32( lowestAddress );
    pbasepage->highest_tpa = swap_endian32( highestAddress );
    pbasepage->start_text = swap_endian32( text_base );
    pbasepage->cb_text = swap_endian32( head.cb_text );
    pbasepage->start_data = swap_endian32( text_base + head.cb_text );
    pbasepage->cb_data = swap_endian32( head.cb_data );
    pbasepage->start_bss = swap_endian32( text_base + head.cb_text + head.cb_data );
    pbasepage->cb_bss = swap_endian32( head.cb_bss );
    pbasepage->cb_after_bss = swap_endian32( highestAddress + 1 - lowestAddress + 0x100 + head.cb_text + head.cb_data + head.cb_bss );

    uint32_t data_base = text_base; // + head.cb_text; with 0x601a all bases belong to text_base
    uint32_t bss_base = text_base; // data_base + head.cb_data;

    if ( !handle_relocations_cpm( fp, head, text_base, data_base, bss_base ) )
        return false;

    if ( !read_symbols_cpm( fp, head, text_base, data_base, bss_base ) )
        return false;

    pbasepage->Trace();

    tracer.Trace( "memory map from highest to lowest addresses:\n" );
    tracer.Trace( "  actual top of stack:                                %x\n", stackPointer );
    tracer.Trace( "  <stack>\n" );
    tracer.Trace( "  <unallocated space between brk and the stack>\n" );
    tracer.Trace( "  end_of_bss / current brk:                           %x\n", text_base + head.cb_text + head.cb_data  + head.cb_bss );
    tracer.Trace( "  <uninitialized bss data>\n" );
    tracer.Trace( "  start of bss segment:                               %x\n", text_base + head.cb_text + head.cb_data );
    tracer.Trace( "  <initialized data from the .68k file>\n" );
    tracer.Trace( "  start of data segment:                              %x\n", text_base + head.cb_text );
    tracer.Trace( "  <code from the .68k file>\n" );
    tracer.Trace( "  initial pc execution_addess + start of code         %x\n", text_base );
    tracer.Trace( "  start of base page:                                 %x\n", basePage );
    tracer.Trace( "  start of the address space:                         %x\n", g_base_address );

    tracer.Trace( "first 512 bytes starting at base page:\n" );
    tracer.TraceBinaryData( memory.data() + basePage, 512, 8 );

    return true;
} //load59_cpm68k

bool load_cpm68k( const char * acApp, const char * acAppArgs )
{
    assert( 256 == sizeof( BasePageCPM ) ); // make sure the structure was defined correctly

    // CP/M apps including Forth83 expect LF characters in files redirected to stdin are converted to CR
    ConsoleConfiguration::ConvertRedirectedLFToCR( true );

    // if this is being called from the bdos chain call, reset global data structures.
    memory.resize( 0 );
    g_cpmSymbols.resize( 0 );

    FILE * fp = fopen( acApp, "rb" );
    if ( !fp )
    {
        printf( "can't open cp/m 68k image file: %s\n", acApp );
        return false;
    }

    CFile file( fp );
    HeaderCPM68K head;
    size_t read = fread( &head, sizeof( head ), 1, fp );
    if ( 1 != read )
    {
        printf( "can't read header of cp/m 68k image file: %s\n", acApp );
        return false;
    }

    head.swap_endianness();
    head.trace();

    if ( 0x601a != head.signature )
    {
        printf( "header of cp/m 68k image file isn't standard no-relocation 0x601a: %s\n", acApp );
        return false;
    }

    uint32_t text_base;
    if ( 0 != head.relocation_flag ) // 0 means they exist, != 0 means they don't exist
        text_base = head.text_start;
    else
        text_base = 0x7b00; // arbitrary, but this is what an actual cp/m 68k machine uses

    uint32_t image_size = head.cb_text + head.cb_data + head.cb_bss;
    uint32_t memory_size = 0x100 + text_base + image_size; // base page + offset from 0 to start of code + total size of image loaded from the executable

    // make it 4-byte aligned

    if ( memory_size & 3 )
    {
        memory_size += 4;
        memory_size &= ~3;
    }

    g_end_of_data = memory_size - 0x100;
    g_brk_offset = g_end_of_data;
    g_highwater_brk = g_end_of_data;
    memory_size += g_brk_commit;

    g_bottom_of_stack = memory_size;
    memory_size += g_stack_commit;

    memory.resize( memory_size );
    memset( memory.data(), 0, memory.size() );

    // put the supervisor stack pointer in the first 4 bytes of RAM.
    * (uint32_t *) memory.data() = swap_endian32( 1024 ); // arbitrary, but above the vector table and below the typical cp/m 68k base page (where f83 loads)

    g_base_address = 0;
    uint32_t base_page = text_base - 0x100; // where the base page (256 bytes) resides
    BasePageCPM * pbasepage = (BasePageCPM *) ( memory.data() + base_page );
    g_execution_address = text_base;
    g_top_of_stack = (REG_TYPE) g_bottom_of_stack + g_stack_commit;
    // Returning from a CP/M program is equivalent to BDOS System Reset.
    // D0/D1 do not carry a return code; BDOS 108 can set one explicitly.
    pbasepage->reserved[ 1 ] = 0x42; // clr.w d0, at offset 0x26 in the base page
    pbasepage->reserved[ 2 ] = 0x40;
    pbasepage->reserved[ 3 ] = 0x4e; // trap #2: BDOS function 0
    pbasepage->reserved[ 4 ] = 0x42;

    // per the cp/m 68k spec there must be two 32-bit values at the top of the stack for base address and return location at app completion
    g_top_of_stack -= 8;
    uint32_t * preturn_address = (uint32_t *) & memory[ g_top_of_stack ];
    uint32_t * pbase_page_address = (uint32_t *) & memory[ g_top_of_stack + 4 ];
    *preturn_address = swap_endian32( base_page + 0x26 );
    *pbase_page_address = swap_endian32( base_page );
    tracer.Trace( "memory at top of stack address %#x:\n", g_top_of_stack );
    tracer.TraceBinaryData( & memory[ g_top_of_stack ], 8, 4 );

    fseek( fp, (long) sizeof( head ), SEEK_SET );
    read = fread( memory.data() + text_base, head.cb_text + head.cb_data, 1, fp );
    if ( 1 != read )
    {
        printf( "can't read text and data segments of cp/m 68k image file: %s\n", acApp );
        return false;
    }
    tracer.Trace( "  read %x bytes of text and data from file offset %x to memory offset %x\n", head.cb_text + head.cb_data, (int) sizeof( head ), text_base );

    while ( ' ' == *acAppArgs )
        acAppArgs++;

    uint8_t arg_len = (uint8_t) strlen( acAppArgs );
    if ( arg_len > 126 )
    {
        printf( "app arguments for cp/m can't be > 126 characters long\n" );
        return false;
    }

    pbasepage->cb_command_tail = arg_len;
    strcpy( (char *) ( pbasepage->command_tail ), acAppArgs );
    tracer.Trace( "arg_len %u, command tail %s\n", arg_len, acAppArgs );

    // Like the CCP, put the first two arguments in the base page FCBs. Arguments are separated by
    // blanks, tabs, or exclamation points; ones that aren't filenames go in as the CCP would put them.

    char acArgs[ 2 ][ 128 ] = { { 0 }, { 0 } };
    const char * pa = acAppArgs;
    for ( int a = 0; a < 2 && *pa && '!' != *pa; a++ )
    {
        size_t len = 0;
        while ( *pa && '!' != *pa && ' ' != *pa && '\t' != *pa )
            acArgs[ a ][ len++ ] = *pa++;
        acArgs[ a ][ len ] = 0;
        while ( ' ' == *pa || '\t' == *pa )
            pa++;
    }

    tracer.Trace( "    arg1: '%s', arg2: '%s'\n", acArgs[ 0 ], acArgs[ 1 ] );
    write_fcb_arg( & ( pbasepage->firstFCB ), acArgs[ 0 ] );
    write_fcb_arg( & ( pbasepage->secondFCB ), acArgs[ 1 ] );

    // malloc / brk in the C runtime for DR C use some of these values

    pbasepage->lowest_tpa = 0;
    pbasepage->highest_tpa = swap_endian32( g_base_address + memory_size - 1 );
    pbasepage->start_text = swap_endian32( text_base );
    pbasepage->cb_text = swap_endian32( head.cb_text );
    pbasepage->start_data = swap_endian32( text_base + head.cb_text );
    pbasepage->cb_data = swap_endian32( head.cb_data );
    pbasepage->start_bss = swap_endian32( text_base + head.cb_text + head.cb_data );
    pbasepage->cb_bss = swap_endian32( head.cb_bss );
    pbasepage->cb_after_bss = swap_endian32( g_brk_commit );

    g_DMA = memory.data() + text_base - 0x80; // midway through the base page
    uint32_t data_base = text_base; // + head.cb_text; with 0x601a all bases belong to text_base
    uint32_t bss_base = text_base; // data_base + head.cb_data;

    if ( !handle_relocations_cpm( fp, head, text_base, data_base, bss_base ) )
        return false;

    if ( !read_symbols_cpm( fp, head, text_base, data_base, bss_base ) )
        return false;

    pbasepage->Trace();

    tracer.Trace( "memory map from highest to lowest addresses:\n" );
    tracer.Trace( "  first byte beyond allocated memory:                 %x\n", g_base_address + memory_size );
    tracer.Trace( "  actual top of stack:                                %x\n", g_top_of_stack + 8 );
    tracer.Trace( "  initial stack pointer g_top_of_stack:               %x\n", g_top_of_stack );
    REG_TYPE stack_bytes = g_stack_commit;
    tracer.Trace( "  <stack>                                             (%d == %x bytes)\n", stack_bytes, stack_bytes );
    tracer.Trace( "  last byte stack can use (g_bottom_of_stack):        %x\n", g_base_address + g_bottom_of_stack );
    tracer.Trace( "  <unallocated space between brk and the stack>       (%d == %llx bytes)\n", g_brk_commit, g_brk_commit );
    tracer.Trace( "  end_of_bss / current brk:                           %x\n", g_base_address + g_end_of_data );
    tracer.Trace( "  <uninitialized bss data>\n" );
    tracer.Trace( "  start of bss segment:                               %x\n", g_execution_address + head.cb_text + head.cb_data );
    tracer.Trace( "  <initialized data from the .68k file>\n" );
    tracer.Trace( "  start of data segment:                              %x\n", g_execution_address + head.cb_text );
    tracer.Trace( "  <code from the .68k file>\n" );
    tracer.Trace( "  initial pc execution_addess + start of code         %x\n", g_execution_address );
    tracer.Trace( "  default DMA address:                                %x\n", (uint32_t) ( g_DMA - memory.data() ) );
    tracer.Trace( "  start of base page:                                 %x\n", base_page );
    tracer.Trace( "  start of the address space:                         %x\n", g_base_address );

    tracer.Trace( "vm memory first byte beyond:     %p\n", memory.data() + memory_size );
    tracer.Trace( "vm memory start:                 %p\n", memory.data() );
    tracer.Trace( "memory_size:                     %#x == %d\n", memory_size, memory_size );

    tracer.Trace( "first 512 bytes starting at base page:\n" );
    tracer.TraceBinaryData( memory.data() + base_page, 512, 8 );

    return true;
} //load_cpm68k

bool IsAFolder( const char * pc )
{
    struct stat file_stat;
    int result = stat( pc, &file_stat );
    return ( ( 0 == result ) && ( 0 != ( S_IFDIR & file_stat.st_mode ) ) );
} //IsAFolder

bool ValidCPMFilename( char * pc )
{
    if ( !strcmp( pc, "." ) )
        return false;

    if ( !strcmp( pc, ".." ) )
        return false;

    const char * pcinvalid = "<>,;:=?[]%|()/\\ \t\n\r"; // control characters are valid with exceptions
    for ( size_t i = 0; i < strlen( pcinvalid ); i++ )
        if ( strchr( pc, pcinvalid[i] ) )
            return false;

    size_t len = strlen( pc );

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

#ifdef _WIN32
    static HANDLE g_hFindFirst = INVALID_HANDLE_VALUE;

    void CloseFindFirst()
    {
        if ( INVALID_HANDLE_VALUE != g_hFindFirst )
        {
            FindClose( g_hFindFirst );
            g_hFindFirst = INVALID_HANDLE_VALUE;
        }
    } //CloseFindFirst
#else //_WIN2
    #include <dirent.h>
    static DIR * g_FindFirst = 0;
    static char g_acFindFirstFcbPattern[ CPM_FILENAME_LEN ]; // bdos 17 saves it; bdos 18 has no FCB argument

    void CloseFindFirst()
    {
        if ( 0 != g_FindFirst )
        {
            closedir( g_FindFirst );
            g_FindFirst = 0;
        }
    } //CloseFindFirst

    void ExtractFilename( const char * filename, char * name, char * ext )
    {
        bool pastdot = false;
        const char * p = filename;
        int extlen = 0;
        int namelen = 0;
        while ( *p )
        {
            if ( '.' == *p )
                pastdot = true;
            else
            {
                if ( pastdot )
                    ext[ extlen++ ] = *p;
                else
                    name[ namelen++ ] = *p;
            }

            p++;
        }

        assert( namelen <= 8 );
        assert( extlen <= 3 );
        name[ namelen ] = 0;
        ext[ extlen ] = 0;
    } //ExtractFilename

    bool IsCPMPatternMatch( const char * pattern, const char * name )
    {
        bool match = true;
        int o_pattern = 0, o_name = 0;
        while ( pattern[ o_pattern ] || name[ o_name ] )
        {
            char cp = pattern[ o_pattern ];
            char cn = name[ o_name ];

            if ( ( '?' != cp ) && ( cp != cn ) )
            {
                tracer.Trace( "  not a pattern match at offsets %d / %d\n", o_pattern, o_name );
                match = false;
                break;
            }

            if ( cp )
                o_pattern++;
            if ( cn )
                o_name++;
        }

        return match;
    } //IsCPMPatternMatch

    bool FindNextFileLinux( const char * pattern, DIR * pdir, LINUX_FIND_DATA & fd )
    {
        do
        {
            struct dirent * pent = readdir( pdir );
            if ( 0 == pent )
                return false;

            // ignore files CP/M just wouldn't understand

            if ( !ValidCPMFilename( pent->d_name ) || IsAFolder( pent->d_name ) )
                continue;

            tracer.Trace( "  FindNextFileLinux is matching '%s' with '%s'\n", pattern, pent->d_name );

            bool match = true;
            if ( strcmp( pattern, "????????.???" ) )
            {
                // cp/m patterns contain '?' (match anything including nothing), ' ' (match nothing), or literal characters

                char acName[ 9 ], acExt[ 4 ];
                char acPatternName[ 9 ], acPatternExt[ 4 ];
                ExtractFilename( pattern, acPatternName, acPatternExt );
                ExtractFilename( pent->d_name, acName, acExt );

                tracer.Trace( "  extracted pattern name '%s' ext '%s', file name '%s', ext '%s'\n", acPatternName, acPatternExt, acName, acExt );

                match = IsCPMPatternMatch( acPatternName, acName );
                if ( match )
                    match = IsCPMPatternMatch( acPatternExt, acExt );
            }

            if ( !match )
                continue;

            strcpy( fd.cFileName, pent->d_name );
            return true;
        } while ( true );

        return false;
    } //FindNextFileLinux

    DIR * FindFirstFileLinux( const char * pattern, LINUX_FIND_DATA & fd )
    {
        DIR * pdir = opendir( "." );
        tracer.Trace( "  opendir returned %p, errno %d = %s\n", pdir, errno, strerror( errno ) );

        if ( 0 == pdir )
            return 0;

        bool found = FindNextFileLinux( pattern, pdir, fd );

        if ( !found )
        {
            closedir( pdir );
            return 0;
        }

        return pdir;
    } //FindFirstFileLinux

#endif //_WIN32

void ParseFoundFile( char * pfile )
{
    tracer.Trace( "  ParseFoundFile '%s'\n", pfile );
    memset( g_DMA, 0, 128 );
    memset( g_DMA + 1, ' ', 11 );

    size_t len = strlen( pfile );
    assert( len <= 12 ); // 8.3 only
    _strupr( pfile );

    for ( size_t i = 0; i < len; i++ )
    {
        if ( '.' == pfile[ i ] )
        {
            for ( size_t e = 0; e < 3; e++ )
            {
                if ( 0 == pfile[ i + 1 + e ] )
                    break;

                g_DMA[ 8 + e + 1 ] = pfile[ i + 1 + e ];
            }

            break;
        }

        g_DMA[ i + 1 ] = pfile[ i ];
    }

    tracer.Trace( "  search for first/next found '%c%c%c%c%c%c%c%c%c%c%c'\n",
                    g_DMA[1], g_DMA[2], g_DMA[3], g_DMA[4], g_DMA[5], g_DMA[6], g_DMA[7], g_DMA[8],
                    g_DMA[9], g_DMA[10],  g_DMA[11] );
} //ParseFoundFile

bool parse_FCB_Filename( FCBCPM68K * pfcb, char * pcFilename )
{
    char * orig = pcFilename;

    // note: the high bits are used for file attributes. Mask them away

    for ( int i = 0; i < 8; i++ )
    {
        char c = ( 0x7f & pfcb->f[ i ] );
        if ( ' ' == c )
            break;
        if ( '/' == c ) // slash is legal in CP/M and MT Pascal v3.0b uses it for P2/FLT.OVL. hack it to use #
            c = '#';
        *pcFilename++ = c;
    }

    if ( ' ' != pfcb->t[0] )
    {
        *pcFilename++ = '.';

        for ( int i = 0; i < 3; i++ )
        {
            char c = ( 0x7f & pfcb->t[ i ] );
            if ( ' ' == c )
                break;
            *pcFilename++ = c;
        }
    }

    *pcFilename = 0;

    // CP/M assumes all filenames are uppercase. Linux users generally use all lowercase filenames

    if ( g_forceLowercase )
        _strlwr( orig );

    return ( pcFilename != orig );
} //parse_FCB_Filename

void WriteRandom( m68000 & cpu )
{
    FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
    pfcb->Trace();
    ACCESS_REG( REG_RESULT ) = 6; // random record number out of range
    if ( pfcb->GetRandomIOOffset() > CPM68K_MAX_RECORD )
    {
        tracer.Trace( "  write random record %#x is beyond the CP/M-68K limit\n", pfcb->GetRandomIOOffset() );
        return;
    }

    char acFilename[ CPM_FILENAME_LEN ];
    bool ok = parse_FCB_Filename( pfcb, acFilename );
    if ( ok )
    {
        FILE * fp = FindFileEntry( acFilename );
        if ( fp )
        {
            uint32_t record = pfcb->GetRandomIOOffset();
            uint32_t file_offset = record * (uint32_t) 128;

            fseek( fp, 0, SEEK_END );
            uint32_t file_size = ftell( fp );
            tracer.Trace( "  write random file %p, record %#x, file_offset %d, file_size %d\n", fp, record, file_offset, file_size );

            if ( file_offset > file_size )
            {
                ok = !fseek( fp, file_offset, SEEK_SET );
                if ( ok )
                    file_size = ftell( fp );
                else
                    tracer.Trace( "  can't seek to extend file with zeros, error %d = %s\n", errno, strerror( errno ) );
            }

            if ( file_size >= file_offset )
            {
                ok = !fseek( fp, file_offset, SEEK_SET );
                if ( ok )
                {
                    tracer.Trace( "  writing random at offset %#x\n", file_offset );
                    tracer.TraceBinaryData( g_DMA, 128, 2 );
                    size_t numwritten = fwrite( g_DMA, 128, 1, fp );
                    if ( numwritten )
                    {
                        ACCESS_REG( REG_RESULT ) = 0;

                        // The CP/M spec says random write should set the file offset such
                        // that the following sequential I/O will be from the SAME location
                        // as this random write -- not 128 bytes beyond.

                        fseek( fp, file_offset, SEEK_SET );
                        pfcb->UpdateSequentialOffset( file_offset );
                    }
                    else
                        tracer.Trace( "ERROR: can't write in write random, error %d = %s\n", errno, strerror( errno ) );
                }
                else
                    tracer.Trace( "ERROR: can't seek in write random, offset %#x, size %#x\n", file_offset, file_size );
            }
            else
                tracer.Trace( "ERROR: write random at offset %d beyond end of file size %d\n", file_offset, file_size );
        }
        else
            tracer.Trace( "ERROR: write random on unopened file\n" );
    }
    else
        tracer.Trace( "ERROR: write random can't parse filename\n" );
} //WriteRandom

uint8_t map_input( uint8_t input )
{
    uint8_t output = input;

#if defined(_MSC_VER) || defined(WATCOMDOS)
    // On Windows, input is  0xe0 for standard arrow keys and 0 for keypad equivalents
    // On DOS/WATCOM, input is 0 for both cases

    if ( 0 == input || 0xe0 == input )
    {
        uint8_t next = (uint8_t) ConsoleConfiguration::portable_getch();

        // map various keys to ^ XSEDCRG used in many apps.

        if ( 'K' == next )                   // left arrow
            output = 1 + 'S' - 'A';
        else if ( 'P' == next )              // down arrow
            output = 1 + 'X' - 'A';
        else if ( 'M' == next )              // right arrow
            output = 1 + 'D' - 'A';
        else if ( 'H' == next )              // up arrow
            output = 1 + 'E' - 'A';
        else if ( 'Q' == next )              // page down
            output = 1 + 'C' - 'A';
        else if ( 'I' == next )              // page up
            output = 1 + 'R' - 'A';
        else if ( 'S' == next )              // del
            output = 1 + 'G' - 'A';
        else
            tracer.Trace( "  no map_input mapping for %02x, second character %02x\n", input, next );

        tracer.Trace( "    next character after %02x: %02x == '%c' mapped to %02x\n", input, printable( next ), output );
    }
#else // Linux / MacOS
    if ( 0x1b == input )
    {
        if ( g_consoleConfig.portable_kbhit() )
        {
            tracer.Trace( "read an escape on linux... getting next char\n" );
            uint8_t nexta = ConsoleConfiguration::portable_getch();
            tracer.Trace( "read an escape on linux... getting next char again\n" );
            uint8_t nextb = ConsoleConfiguration::portable_getch();
            tracer.Trace( "  nexta: %02x. nextb: %02x\n", nexta, nextb );

            if ( '[' == nexta )
            {
                if ( 'A' == nextb )              // up arrow
                    output = 1 + 'E' - 'A';
                else if ( 'B' == nextb )         // down arrow
                    output = 1 + 'X' - 'A';
                else if ( 'C' == nextb )         // right arrow
                    output = 1 + 'D' - 'A';
                else if ( 'D' == nextb )         // left arrow
                    output = 1 + 'S' - 'A';
                else if ( '5' == nextb )         // page up
                {
                    uint8_t nextc = g_consoleConfig.portable_getch();
                    tracer.Trace( "  5 nextc: %02x\n", nextc );
                    if ( '~' == nextc )
                        output = 1 + 'R' - 'A';
                }
                else if ( '6' == nextb )         // page down
                {
                    uint8_t nextc = g_consoleConfig.portable_getch();
                    tracer.Trace( "  6 nextc: %02x\n", nextc );
                    if ( '~' == nextc )
                        output = 1 + 'C' - 'A';
                }
                else if ( '3' == nextb )         // DEL on linux
                {
                    uint8_t nextc = g_consoleConfig.portable_getch();
                    tracer.Trace( "  3 nextc: %02x\n", nextc );
                    if ( '~' == nextc )
                        output = 0x7f;
                }
                else
                    tracer.Trace( "unhandled nextb %u == %02x\n", nextb, nextb ); // lots of other keys not on a cp/m machine here
            }
            else
                tracer.Trace( "unhandled linux keyboard escape sequence\n" );
        }
    }
#endif

    return output;
} //map_input

void emulator_invoke_68k_trap3( m68000 & cpu ) // bios
{
    uint16_t function = ( 0xffff & ACCESS_REG( REG_SYSCALL ) );
    tracer.Trace( "trap 3 cp/m 68k bios call %u arguments %#x, %#x -- %s\n", function, ACCESS_REG( REG_ARG0 ), ACCESS_REG( REG_ARG1 ), bios_function( function ) );

    switch( function )
    {
        case 0: // cold boot
        case 1: // warm boot
        {
            g_terminate = true;
            cpu.end_emulation();
            // CP/M reset/boot has no exit-code argument. Preserve an explicit
            // BDOS 108 return code (or the initial zero), not stale D1 contents.
            tracer.Trace( "  emulated app exit code %d\n", g_exit_code );
            break;
        }
        case 2: // console status (check for console character ready)
        {
            if ( is_kbd_char_available() )
                ACCESS_REG( REG_RESULT ) = 0xff;
            else
                ACCESS_REG( REG_RESULT ) = 0;
            tracer.Trace( "  status is returing %x\n", (uint8_t) ACCESS_REG( REG_RESULT ) );
            break;
        }
        case 3: // read console character in
        {
            uint8_t input = (uint8_t) get_next_kbd_char();
            tracer.Trace( "  read character %u == %02x == '%c'\n", input, input, printable( input ) );
            ACCESS_REG( REG_RESULT ) = map_input( input );
            break;
        }
        case 4: // write console character
        {
            uint8_t ch = ( 0xff & ACCESS_REG( REG_ARG0 ) );
            if ( 0 != ch )  // cp/m 68k assembler as.68k v1 outputs a null character; ignore it.
            {
                tracer.Trace( "  bios write console: %02x == '%c'\n", ch, printable( ch ) );
                send_character( ch );
                fflush( stdout );
            }
            break;
        }
        case 5: // list. Write character in c to the printer. If the printer isn't ready, wait until it is.
        case 6: // punch / auxout. Write the character in c to the paper tape punch.
            break;
        case 7: // reader. read a character from the paper tape or other auxilliary device. Return in a.
        {
            // Wait until a chracter is ready. Return ^z if not implemented.
            ACCESS_REG( REG_RESULT ) = map_input( 26 );
            break;
        }
        case 22: // set exception handler address
        {
            uint32_t vector_number = 0xffff & ACCESS_REG( REG_ARG0 );
            uint32_t vector_address = ACCESS_REG( REG_ARG1 );
            ACCESS_REG( REG_RESULT ) = cpu.getui32( vector_number * 4 );
            cpu.setui32( vector_number * 4, vector_address );
            break;
        }
        default:
        {
            printf( "  unhandled cp/m bios call %u\n", function );
            tracer.Trace( "  unhandled cp/m bios call %u\n", function );
            ACCESS_REG( REG_RESULT ) = 0xff;
            break;
        }
    }

    end_app_if_input_exhausted( cpu );
} //emulator_invoke_68k_trap3

uint16_t days_since_jan1_1978()
{
    time_t current_time;
    struct tm *time_info;

    current_time = time( 0 );
    time_info = localtime( & current_time );

    struct tm target_date = {0};
    target_date.tm_year = 1978 - 1900; // Years since 1900
    target_date.tm_mon = 0;            // January (0-indexed)
    target_date.tm_mday = 1;
    target_date.tm_hour = 0;
    target_date.tm_min = 0;
    target_date.tm_sec = 0;

    time_t target_time = mktime(&target_date);
    time_t difference_seconds = current_time - target_time;
    uint16_t days_since_1978 = (uint16_t) ( difference_seconds / ( 24 * 60 * 60 ) );
    return days_since_1978;
} //days_since_jan1_1978

void emulator_invoke_68k_trap2( m68000 & cpu ) // bdos
{
    char acFilename[ CPM_FILENAME_LEN ];
    uint16_t function = ( 0xffff & ACCESS_REG( REG_SYSCALL ) );
    tracer.Trace( "trap 2 cp/m 68k bdos call %u, argument %#x -- %s\n", function, ACCESS_REG( REG_ARG0 ), bdos_function( function ) );

    // note: only the subset invoked by cp/m 68k versions of the C, BASIC, and Pascal compilers, assembler, and linker are implemented.

    switch ( function )
    {
        case 0: // system reset; exit the app
        {
            g_terminate = true;
            cpu.end_emulation();
            // CP/M reset/boot has no exit-code argument. Preserve an explicit
            // BDOS 108 return code (or the initial zero), not stale D1 contents.
            tracer.Trace( "  emulated app exit code %d\n", g_exit_code );
            break;
        }
        case 1: // console input. echo input to console
        {
            uint8_t ch = (uint8_t) get_next_kbd_char();
            ACCESS_REG( REG_RESULT ) = map_input( ch );
            tracer.Trace( "  bdos console in: %02x == '%c'\n", ch, printable( ch ) );
            send_character( ch );
            fflush( stdout );
            break;
        }
        case 2: // console output. d1.w ascii chracter
        {
            // console output
            // CP/M 2.2 checks for ^s and ^q to pause and resume output. If output is paused due to ^s,
            // a subsequent ^c terminates the application. ^q resumes output then ^c has no effect.

            uint8_t ch = ( 0xff & ACCESS_REG( REG_ARG0 ) );
            if ( 0 != ch )  // cp/m 68k assembler as.68k v1 outputs a null character; ignore it.
            {
                tracer.Trace( "  bdos console out: %02x == '%c'\n", ch, printable( ch ) );
                send_character( ch );
                fflush( stdout );
            }

            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 6: // direct console i/o. Note slightly different behavior than cp/m 80 v2.2 with the 0xff and 0xfe distinction
        {
            uint16_t cmd = (uint16_t) ( 0xffff & ACCESS_REG( REG_ARG0 ) );
            if ( 0xff == cmd ) // input. block until a character is ready
            {
                uint8_t input = (uint8_t) get_next_kbd_char();
                tracer.Trace( "  read character %u == %02x == '%c'\n", input, input, printable( input ) );
                ACCESS_REG( REG_RESULT ) = map_input( input );
            }
            else if ( 0xfe == cmd ) // status. return non-zero if available and 0 if unavailable
            {
                if ( is_kbd_char_available() )
                    ACCESS_REG( REG_RESULT ) = 1;
                else
                    ACCESS_REG( REG_RESULT ) = 0;
            }
            else // output
            {
                uint8_t ch = ( 0xff & ACCESS_REG( REG_ARG0 ) );
                tracer.Trace( "  bdos console i/o output: %02x == '%c'\n", ch, printable( ch ) );
                send_character( ch );
                fflush( stdout );
            }
            break;
        }
        case 9: // print string. send $-terminated string to stdout
        {
            char * str = (char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            char * pdollar = strchr( str, '$' );
            if ( pdollar )
            {
                tracer.Trace( "   string: %.*s\n", pdollar - str, str );
                tracer.TraceBinaryData( (uint8_t *) str, (uint32_t) ( pdollar - str ), 4 );
            }
            uint32_t count = 0;
            while ( '$' != *str )
            {
                if ( count++ > 2000 ) // arbitrary limit, but probably a bug if this long
                {
                    tracer.Trace( "  ERROR: String to print is too long!\n", stderr );
                    break;
                }

                uint8_t ch = *str++;
                send_character( ch );
            }
            fflush( stdout );
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 10: // read console buffer. aka buffered console input. DE: buffer address. buffer:
        {
            //   0      1         2       3
            //   in_len out_len   char1   char2 ...

            char * pbuf = (char *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            ACCESS_REG( REG_RESULT ) = 0;
            pbuf[ 1 ] = 0;
            uint16_t in_len = *pbuf;

            if ( in_len > 0 )
            {
                pbuf[ 2 ] = 0;
                uint8_t out_len;
                bool reboot = cpm_read_console( pbuf + 2, in_len, out_len );
                if ( reboot )
                {
                    tracer.Trace( "  bdos read console buffer read a ^c at the first position, so it's terminating the app\n" );
                    cpu.end_emulation();
                    g_terminate = true;
                    g_exit_code = 1;
                    break;
                }

                pbuf[ 1 ] = out_len;
                tracer.Trace( "  read console len %u, string '%.*s'\n", out_len, (size_t) out_len, pbuf + 2 );
            }
            else
                tracer.Trace( "WARNING: read console buffer asked for input but provided a 0-length buffer\n" );
            break;
        }
        case 11: // get console status
        {
            // for now lie and say no characters are available

            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 12: // return version number
        {
            ACCESS_REG( REG_RESULT ) = 0x2022; // cp/m-68k v1.1
            break;
        }
        case 13: // reset disks.
        {
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 14: // select disk. Return 0 in result if OK, or 0xff otherwise.
        {
            uint8_t disk = (uint8_t) ACCESS_REG( REG_ARG0 );
            tracer.Trace( "  selected disk %d == %c\n", disk, ( disk < 16 ) ? disk + 'A' : '?' );

            if ( 0 == disk )
                ACCESS_REG( REG_RESULT ) = 0;
            else
                ACCESS_REG( REG_RESULT ) = 255;
            break;
        }
        case 15: // open file. success 0-3, error 0xff
        {
            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            tracer.TraceBinaryData( (uint8_t *) pfcb, sizeof( FCBCPM68K ), 4 );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 255;
            bool ok = parse_FCB_Filename( pfcb, acFilename );
            if ( ok )
            {
                tracer.Trace( "  opening file '%s' for pfcb %p\n", acFilename, pfcb );
                FILE * fp = FindFileEntry( acFilename );
                if ( fp )
                {
                    // sometimes apps like the CP/M assembler ASM open files that are already open.
                    // rewind it to position 0.

                    fseek( fp, 0, SEEK_SET );
                    ACCESS_REG( REG_RESULT ) = 0;
                    pfcb->cr = 0;
                    pfcb->SetRecordCount( fp ); // Whitesmith C 2.1 requires this to be set
                    // don't reset extent on a re-open or LK80.COM will fail. pfcb->ex = 0;
                    pfcb->s2 = 0;
                    tracer.Trace( "  open used existing file and rewound to offset 0\n" );
                }
                else
                {
                    // the cp/m 2.2 spec says that filenames may contain question marks. I haven't found an app that uses that.

                    fp = fopen_cpm( acFilename );
                    if ( fp )
                    {
                        FileEntry fe;
                        strcpy( fe.acName, acFilename );
                        fe.fp = fp;
                        g_fileEntries.push_back( fe );
                        ACCESS_REG( REG_RESULT ) = 0;

                        // Digital Research's lk80.com linker has many undocumented expectations no other apps I've tested have.
                        // including rc > 0 after an open. Whitesmith C requires the record count set correctly.

                        pfcb->SetRecordCount( fp );

                        // cr and ex can't be zeroed or whitesmith pascal's lnk produces corrupt .com files
                        // pfcb->cr = 0;
                        // pfcb->ex = 0;
                        pfcb->s2 = 0;
                        tracer.Trace( "  file opened successfully, record count: %u\n", pfcb->rc );
                    }
                    else
                        tracer.Trace( "ERROR: can't open file '%s' error %d = %s\n", acFilename, errno, strerror( errno ) );
                }
            }
            else
                tracer.Trace( "ERROR: can't parse filename in FCB\n" );
            break;
        }
        case 16: // close file. return 255 on error and 0..3 directory code otherwise
        {
            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 255;
            bool ok = parse_FCB_Filename( pfcb, acFilename );
            if ( ok )
            {
                FILE * fp = RemoveFileEntry( acFilename );
                if ( fp )
                {
                    int ret = fclose( fp );

                    if ( 0 == ret )
                        ACCESS_REG( REG_RESULT ) = 0;
                    else
                        tracer.Trace( "ERROR: file close failed, error %d = %s\n", errno, strerror( errno ) );
                }
                else
                {
                    // return error 255 if the file doesn't exist.
                    // Pro Pascal Compiler v2.1 requires a 0 return code for a file that's not open but exists.

                    if ( file_exists( acFilename ) )
                    {
                        tracer.Trace( "    WARNING: file close on file that's not open but exists\n" );
                        ACCESS_REG( REG_RESULT ) = 0;
                    }
                    else
                        tracer.Trace( "ERROR: file close on file that's not open and doesn't exist\n" );
                }
            }
            else
                tracer.Trace( "ERROR: can't parse filename in close call\n" );
            break;
        }
        case 17: // search for first.
        {
            // Use the FCB and write directory entries to the DMA address, then point to
            // which of those entries is the actual one (0-3) or 0xff for not found in result.
            // Find First on CP/M has a side-effect of flushing data to disk.

            fflush( 0 );
            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 255;
            bool ok = parse_FCB_Filename( pfcb, acFilename );
            if ( ok )
            {
                tracer.Trace( "  search for first match of '%s'\n", acFilename );
                CloseFindFirst();

#ifdef _WIN32
                BOOL found = FALSE;
                WIN32_FIND_DATAA fd = {0};
                g_hFindFirst = FindFirstFileA( acFilename, &fd );
                if ( INVALID_HANDLE_VALUE != g_hFindFirst )
                {
                    do
                    {
                        if ( ValidCPMFilename( fd.cFileName ) && ! IsAFolder( fd.cFileName ) )
                        {
                            ParseFoundFile( fd.cFileName );
                            ACCESS_REG( REG_RESULT ) = 0;
                            found = TRUE;
                            break;
                        }
                        else
                        {
                            found = FindNextFileA( g_hFindFirst, &fd );
                            if ( !found )
                                break;
                        }
                    } while ( true );
                }
                else
                    tracer.Trace( "WARNING: find first file failed, error %d\n", GetLastError() );

                if ( !found )
                {
                    CloseFindFirst();
                    tracer.Trace( "WARNING: find first file couldn't find a single match\n" );
                }
#else //_WIN32
                LINUX_FIND_DATA fd = {0};
                strcpy( g_acFindFirstFcbPattern, acFilename );
                g_FindFirst = FindFirstFileLinux( acFilename, fd );
                if ( 0 != g_FindFirst )
                {
                    ParseFoundFile( fd.cFileName );
                    ACCESS_REG( REG_RESULT ) = 0;
                }
                else
                    tracer.Trace( "WARNING: find first file failed, error %d = %s\n", errno, strerror( errno ) );
#endif //_WIN32
            }
            else
                tracer.Trace( "ERROR: can't parse filename for search for first\n" );
            break;
        }
        case 18: // search for next.
        {
            // Write the next directory entry matching the pattern from search for first (17) to the
            // DMA address, then return which of those entries is the actual one (0-3) or 0xff for not found.
            // Per the CP/M-68K Programmer's Guide this function takes no FCB; D1 is ignored.

            ACCESS_REG( REG_RESULT ) = 255;
            {
#ifdef _WIN32
                if ( INVALID_HANDLE_VALUE != g_hFindFirst )
                {
                    BOOL found = FALSE;

                    do
                    {
                        WIN32_FIND_DATAA fd = {0};
                        found = FindNextFileA( g_hFindFirst, &fd );
                        if ( found )
                        {
                            if ( ValidCPMFilename( fd.cFileName ) && !IsAFolder( fd.cFileName ) )
                            {
                                ParseFoundFile( fd.cFileName );
                                ACCESS_REG( REG_RESULT ) = 0;
                                break;
                            }
                            else
                                found = FALSE;
                        }
                        else
                            break;
                    } while ( true );

                    if ( !found )
                    {
                        tracer.Trace( "WARNING: find next file found no more, error %d\n", GetLastError() );
                        CloseFindFirst();
                    }
                }
                else
                    tracer.Trace( "ERROR: search for next without a prior successful search for first\n" );
#else //_WIN32
                if ( 0 != g_FindFirst )
                {
                    LINUX_FIND_DATA fd = {0};
                    tracer.Trace( "  searching for next match of '%s'\n", g_acFindFirstFcbPattern );
                    bool found = FindNextFileLinux( g_acFindFirstFcbPattern, g_FindFirst, fd );
                    if ( found )
                    {
                        ParseFoundFile( fd.cFileName );
                        ACCESS_REG( REG_RESULT ) = 0;
                    }
                    else
                    {
                        tracer.Trace( "WARNING: find next file found no more, error %d = %s\n", errno, strerror( errno ) );
                        CloseFindFirst();
                    }
                }
                else
                    tracer.Trace( "ERROR: search for next without a prior successful search for first\n" );
#endif //_WIN32
            }
            break;
        }
        case 19: // delete file. return 255 if file not found and 0..3 directory code otherwise
        {
            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 255;
            bool ok = parse_FCB_Filename( pfcb, acFilename );
            if ( ok )
            {
                // if deleting an open file, close it first. CalcStar does this on file save.

                if ( FindFileEntry( acFilename ) )
                {
                    FILE * fp = RemoveFileEntry( acFilename );
                    if ( fp )
                        fclose( fp );
                }

                int removeok = ( 0 == unlink( acFilename ) );
                tracer.Trace( "  attempt to remove file '%s' result ok: %d\n", acFilename, removeok );
                if ( removeok )
                    ACCESS_REG( REG_RESULT ) = 0;
                else
                    tracer.Trace( "  error %d = %s\n", errno, strerror( errno ) );
            }
            else
                tracer.Trace( "ERROR: can't parse filename for delete file\n" );
            break;
        }
        case 20: // read sequential. return 0 on success or non-0 on failure:
        {
            // reads 128 bytes from cr of the extent and increments cr.
            // if cr overflows, the extent is incremented and cr is set to 0 for the next read

            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 255;
            bool ok = parse_FCB_Filename( pfcb, acFilename );
            if ( ok )
            {
                FILE * fp = FindFileEntry( acFilename );
                if ( fp )
                {
                    // apps like Digital Research's linker LK80 update pcb->cr and pfcb->ex between
                    // calls to sequential read and effectively does random reads using sequential I/O.
                    // This is illegal (the doc says apps can't touch this data, but that ship has sailed and sunk).

                    uint32_t file_size = portable_filelen( fp );
                    uint32_t curr = pfcb->GetSequentialOffset();
                    uint16_t dmaOffset = (uint16_t) ( g_DMA - memory.data() );
                    tracer.Trace( "  file size: %#x = %u, current %#x = %u, dma %#x = %u\n",
                                  file_size, file_size, curr, curr, dmaOffset, dmaOffset );

                    if ( curr < file_size )
                    {
                        fseek( fp, curr, SEEK_SET );

                        uint32_t to_read = get_min( file_size - curr, (uint32_t) 128 );
                        memset( g_DMA, 0x1a, 128 ); // fill with ^z, the EOF marker in CP/M

                        size_t numread = fread( g_DMA, 1, to_read, fp );
                        if ( numread > 0 )
                        {
                            tracer.TraceBinaryData( g_DMA, 128, 2 );
                            ACCESS_REG( REG_RESULT ) = 0;
                            pfcb->UpdateSequentialOffset( curr + 128 );
                        }
                        else
                        {
                            ACCESS_REG( REG_RESULT ) = 1;
                            tracer.Trace( "  read error %d = %s, so returning a = 1\n", errno, strerror( errno ) );
                        }
                    }
                    else
                    {
                        ACCESS_REG( REG_RESULT ) = 1;
                        tracer.Trace( "  at the end of file, so returning a = 1\n" );
                    }
                }
                else
                    tracer.Trace( "ERROR: can't read from a file that's not open\n" );
            }
            else
                tracer.Trace( "ERROR: can't parse filename in read sequential file\n" );
            break;
        }
        case 21: // write sequential. return 0 on success or non-0 on failure (out of disk space)
        {
            // reads 128 bytes from cr of the extent and increments cr.
            // if cr overflows, the extent is incremented and cr is set to 0 for the next read

            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 255;
            bool ok = parse_FCB_Filename( pfcb, acFilename );
            if ( ok )
            {
                FILE * fp = FindFileEntry( acFilename );
                if ( fp )
                {
                    uint32_t file_size = portable_filelen( fp );
                    uint32_t curr = pfcb->GetSequentialOffset();
                    uint16_t dmaOffset = (uint16_t) ( g_DMA - memory.data() );
                    tracer.Trace( "  writing at offset %#x = %u, file size is %#x = %u, dma %#x = %u\n",
                                  curr, curr, file_size, file_size, dmaOffset, dmaOffset );

                    // errors are 1 (no directory space) or 2 (no data block). The host has no directory
                    // limit, so both a failed write and a record past the 32 MB maximum are reported as 2.

                    ACCESS_REG( REG_RESULT ) = 2;
                    if ( ( curr / 128 ) > CPM68K_MAX_RECORD )
                        tracer.Trace( "ERROR: sequential write past the maximum file size\n" );
                    else
                    {
                        fseek( fp, curr, SEEK_SET );
                        tracer.TraceBinaryData( g_DMA, 128, 2 );
                        size_t numwritten = fwrite( g_DMA, 128, 1, fp );
                        if ( numwritten > 0 )
                        {
                            ACCESS_REG( REG_RESULT ) = 0;
                            pfcb->UpdateSequentialOffset( curr + 128 );
                            pfcb->SetRecordCount( fp ); // Whitesmith C v2.1's A80.COM assembler requires this
                        }
                        else
                            tracer.Trace( "ERROR: fwrite returned %zd, errno %d = %s\n", numwritten, errno, strerror( errno ) );
                    }
                }
                else
                    tracer.Trace( "ERROR: can't write to a file that's not open\n" );
            }
            else
                tracer.Trace( "ERROR: can't parse filename in write sequential file\n" );
            break;
        }
        case 22: // make file. return 255 if out of space or the file exists. 0..3 directory code otherwise.
        {
            // "the Make function has the side effect of activating the FCB and thus a subsequent open is not necessary."

            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 255;
            bool ok = parse_FCB_Filename( pfcb, acFilename );
            if ( ok )
            {
                tracer.Trace( "  making file '%s'\n", acFilename );
                FILE * fp = fopen( acFilename, "w+b" );
                if ( fp )
                {
                    FileEntry fe;
                    strcpy( fe.acName, acFilename );
                    fe.fp = fp;
                    g_fileEntries.push_back( fe );

                    pfcb->cr = 0;
                    pfcb->rc = 0;
                    pfcb->ex = 0;
                    pfcb->s2 = 0;

                    tracer.Trace( "  successfully created fp %p for write\n", fp );
                    ACCESS_REG( REG_RESULT ) = 0;
                }
                else
                    tracer.Trace( "ERROR: unable to make file\n" );
            }
            else
                tracer.Trace( "ERROR: can't parse filename in make file\n" );
            break;
        }
        case 23: // rename file. 0 for success, non-zero otherwise.
        {
            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 255;
            char acOldName[ CPM_FILENAME_LEN ];
            if ( parse_FCB_Filename( pfcb, acOldName ) )
            {
                 // if the file is open, close it or the rename will fail.

                 if ( FindFileEntry( acOldName ) )
                     fclose( RemoveFileEntry( acOldName ) );

                char acNewName[ CPM_FILENAME_LEN ];
                if ( parse_FCB_Filename( (FCBCPM68K *) ( ( (uint8_t *) pfcb ) + 16 ), acNewName ) )
                {
                    tracer.Trace( "  rename from '%s' to '%s'\n", acOldName, acNewName );

                    if ( !rename( acOldName, acNewName ) )
                        ACCESS_REG( REG_RESULT ) = 0;
                    else
                        tracer.Trace( "ERROR: can't rename file, errno %d = %s\n", errno, strerror( errno ) );
                }
                else
                    tracer.Trace( "ERROR: can't parse new filename in rename\n" );
            }
            else
                tracer.Trace( "ERROR: can't parse old filename in rename\n" );
            break;
        }
        case 24: // return login vector: bit 0 is drive A, the only drive
        {
            ACCESS_REG( REG_RESULT ) = 1;
            break;
        }
        case 25: // return current disk
        {
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 26: // set the dma address (128 byte buffer for doing I/O)
        {
            uint32_t dma = ACCESS_REG( REG_ARG0 );
            tracer.Trace( "  updating DMA address; D %u = %#x\n", dma, dma );

            // later reads and writes use all 128 bytes, so the whole buffer must be in guest memory.
            // The BDOS has no error code for this, and continuing would corrupt host memory.

            if ( (uint64_t) dma + 128 > memory.size() )
                emulator_hard_termination( cpu, "set dma address: buffer is outside of memory:", dma );

            g_DMA = memory.data() + dma;
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 29: // get read-only vector: return bitmap of read-only drives
        {
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 30: // set file attributes. 0 if the file exists, 0xff otherwise. Host files have no CP/M attributes.
        {
            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 0xff;
            if ( parse_FCB_Filename( pfcb, acFilename ) ) // masks away the attribute bits
            {
                struct stat st;
                if ( 0 == stat( acFilename, &st ) )
                    ACCESS_REG( REG_RESULT ) = 0;
                else
                    tracer.Trace( "  set file attributes: '%s' not found\n", acFilename );
            }
            break;
        }
        case 31: // get disk parameters: copy the 16-byte DPB for the current disk to the address in D1
        {
            write_cpm68k_dpb( cpu.getmem( ACCESS_REG( REG_ARG0 ) ) );
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 32: // get/set current user
        {
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 33: // read random
        {
            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 6; // random record number out of range
            if ( pfcb->GetRandomIOOffset() > CPM68K_MAX_RECORD )
            {
                tracer.Trace( "  read random record %#x is beyond the CP/M-68K limit\n", pfcb->GetRandomIOOffset() );
                break;
            }
            bool ok = parse_FCB_Filename( pfcb, acFilename );
            if ( ok )
            {
                FILE * fp = FindFileEntry( acFilename );
                if ( !fp )
                {
                    // dxforth 4.56 relies on this cp/m 2.2 behavior: open / close / read should work.
                    tracer.Trace( "  in random read but the file isn't opened. trying to open it now\n" );
                    fp = fopen_cpm( acFilename );
                    if ( fp )
                    {
                        FileEntry fe;
                        strcpy( fe.acName, acFilename );
                        fe.fp = fp;
                        g_fileEntries.push_back( fe );
                        tracer.Trace( "  file opened successfully for random read\n" );
                    }
                    else
                        tracer.Trace( "  file open failed for random read\n" );
                }
                if ( fp )
                {
                    uint32_t record = pfcb->GetRandomIOOffset();
                    tracer.Trace( "  read random record %u == %#x\n", record, record );
                    uint32_t file_offset = (uint32_t) record * (uint32_t) 128;
                    memset( g_DMA, 0x1a, 128 ); // fill with ^z, the EOF marker in CP/M

                    uint32_t file_size = portable_filelen( fp );

                    // OS workaround for app bug: Turbo Pascal expects a read just past the end of file to succeed.

                    if ( file_size == file_offset )
                    {
                        tracer.Trace( "  random read at eof, offset %u\n", file_size );
                        ACCESS_REG( REG_RESULT ) = 1;
                        break;
                    }

                    if ( file_size > file_offset )
                    {
                        uint32_t to_read = get_min( file_size - file_offset, (uint32_t) 128 );
                        ok = !fseek( fp, file_offset, SEEK_SET );
                        if ( ok )
                        {
                            tracer.Trace( "  reading random at offset %u == %#x. file size %u, to read %u\n", file_offset, file_offset, file_size, to_read );
                            size_t numread = fread( g_DMA, 1, to_read, fp );
                            if ( numread )
                            {
                                tracer.TraceBinaryData( g_DMA, to_read, 2 );
                                ACCESS_REG( REG_RESULT ) = 0;

                                // The CP/M spec says random read should set the file offset such
                                // that the following sequential I/O will be from the SAME location
                                // as this random read -- not 128 bytes beyond.

                                pfcb->UpdateSequentialOffset( file_offset );
                            }
                            else
                                tracer.Trace( "ERROR: can't read in read random\n" );
                        }
                        else
                            tracer.Trace( "ERROR: can't seek in read random\n" );
                    }
                    else
                    {
                        ACCESS_REG( REG_RESULT ) = 1;
                        tracer.Trace( "ERROR: read random read at %u beyond end of file size %u\n", file_offset, file_size );
                    }
                }
                else
                    tracer.Trace( "ERROR: read random on unopened file\n" );
            }
            else
                tracer.Trace( "ERROR: read random can't parse filename\n" );
            break;
        }
        case 34: // write random
        {
            WriteRandom( cpu );
            break;
        }
        case 35: // Compute file size. A = 0 if ok, 0xff on failure. Sets r0/r1/2 to the number of 128 byte records
        {
            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 255;
            bool ok = parse_FCB_Filename( pfcb, acFilename );
            if ( ok )
            {
                FILE * fp = FindFileEntry( acFilename );
                bool found = false;
                if ( fp )
                    found = true;
                else
                    fp = fopen_cpm( acFilename );

                if ( fp )
                {
                    uint32_t file_size = portable_filelen( fp );
                    file_size = round_up( file_size, (uint32_t) 128 ); // cp/m files round up in 128 byte records
                    pfcb->SetRandomIOOffset( file_size / 128 );
                    ACCESS_REG( REG_RESULT ) = 0;
                    tracer.Trace( "  file size is %u == %u records; r2 %#x r1 %#x r0 %#x\n", file_size, file_size / 128, pfcb->r2, pfcb->r1, pfcb->r0 );

                    if ( !found )
                        fclose( fp );
                }
                else
                    tracer.Trace( "ERROR: compute file size can't find file '%s'\n", acFilename );
            }
            else
                tracer.Trace( "ERROR: compute file size can't parse filename\n" );
            break;
        }
        case 36: // set random record: the record number of the current sequential position
        {
            FCBCPM68K * pfcb = (FCBCPM68K *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            pfcb->SetRandomIOOffset( pfcb->GetSequentialOffset() / 128 );
            pfcb->Trace();
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 40:
        {
            // write random with zero fill.
            // Just like 34 / write random except also fills any file-extending blocks with 0.
            // The 34 implementation of WriteRandom already fills with zeros, so just use that.
            // I haven't found any apps that call this, so I can't say it's really tested.

            WriteRandom( cpu );
            break;
        }
        case 45: // called by BASIC/Z
        {
            // non - CP/M 2.2: set action on hardware error
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 46: // get disk free space: free 128-byte sectors on drive D1.W in the first 4 bytes of the DMA buffer
        {
            uint32_t sectors = cpm68k_free_sectors();
            tracer.Trace( "  free sectors on drive %u: %u\n", (uint16_t) ACCESS_REG( REG_ARG0 ), sectors );
            uint32_t be = swap_endian32( sectors );
            memcpy( g_DMA, &be, sizeof( be ) );
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 47: // chain to program
        {
            // the DMA buffer holds a count byte N (at most 126), N command characters, and a null.
            // Copy at most N characters (stopping early at a null) so a bad count can't overflow.
            // Older callers that leave N as 0 and rely on the null alone still work.

            char acCmd[ 128 ];
            size_t cmdlen = ( 0 == g_DMA[ 0 ] ) ? 126 : get_min( (size_t) g_DMA[ 0 ], (size_t) 126 );
            size_t i;
            for ( i = 0; i < cmdlen && 0 != g_DMA[ 1 + i ]; i++ )
                acCmd[ i ] = (char) g_DMA[ 1 + i ];
            acCmd[ i ] = 0;
            tracer.Trace( "chain to len %u command '%s'\n", g_DMA[ 0 ], acCmd );

            char * ptail = strchr( acCmd, ' ' );
            if ( ptail )
            {
                *ptail = 0;
                ptail++;
            }
            else
                ptail = acCmd + strlen( acCmd );

            char acApp[ CPM_FILENAME_LEN ];
            char acAppArgs[ 128 ];
            if ( strlen( acCmd ) >= sizeof( acApp ) )
            {
                ACCESS_REG( REG_RESULT ) = 0xff;
                tracer.Trace( "ERROR: chained app name '%s' is too long\n", acCmd );
                break;
            }
            strcpy( acApp, acCmd );
            strcpy( acAppArgs, ptail ); // ptail is within acCmd, which is no longer than acAppArgs

            if ( load_cpm68k( acApp, acAppArgs ) )
            {
                tracer.Trace( "loaded chained app successfully\n" );
                cpu.reset( memory, g_base_address, g_execution_address, g_stack_commit, g_top_of_stack );
            }
            else
            {
                ACCESS_REG( REG_RESULT ) = 0xff;
                tracer.Trace( "unable to load chained app\n" );
            }
            break;
        }
        case 48: // flush buffers
        {
            fflush( 0 );
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 50: // direct bios call. D1 points to a BIOS parameter block: word function, long P1, long P2
        {
            uint32_t bpb = ACCESS_REG( REG_ARG0 );
            uint16_t biosfn = cpu.getui16( bpb );
            uint32_t p1 = cpu.getui32( bpb + 2 );
            uint32_t p2 = cpu.getui32( bpb + 6 );
            tracer.Trace( "  direct bios call function %u, p1 %#x, p2 %#x\n", biosfn, p1, p2 );

            // invoke the BIOS as trap 3 would see it: function in D0, parameters in D1 and D2.
            // The BIOS return value stays in D0.L; D1 and D2 are restored for the caller.

            REG_TYPE save_arg0 = ACCESS_REG( REG_ARG0 );
            REG_TYPE save_arg1 = ACCESS_REG( REG_ARG1 );
            ACCESS_REG( REG_SYSCALL ) = biosfn;
            ACCESS_REG( REG_ARG0 ) = p1;
            ACCESS_REG( REG_ARG1 ) = p2;
            emulator_invoke_68k_trap3( cpu );
            ACCESS_REG( REG_ARG0 ) = save_arg0;
            ACCESS_REG( REG_ARG1 ) = save_arg1;
            break;
        }
        case 59: // program load (used by ddt). returns 0 = success, 1 = insufficient RAM, 2 = read error, 3 = bad relocation bits
        {
            LoadParameterBlockCPM * plpb = (LoadParameterBlockCPM *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            plpb->swap_endianness();
            plpb->trace();
            ACCESS_REG( REG_RESULT ) = 1;

            bool ok = parse_FCB_Filename( (FCBCPM68K *) cpu.getmem( plpb->fcbOfChildApp ), acFilename );
            if ( ok )
            {
                tracer.Trace( "  program to load: '%s'\n", acFilename );
                FILE * fp = FindFileEntry( acFilename );
                if ( fp )
                {
                    uint32_t basePage = 0;
                    uint32_t stackPointer = 0;
                    if ( load59_cpm68k( fp, plpb->lowestAddress, plpb->highestAddress, plpb->loaderControlFlags, basePage, stackPointer ) )
                    {
                        plpb->childBasePage = basePage;
                        plpb->childStackPointer = stackPointer;
                        plpb->trace();
                        plpb->swap_endianness();
                        cpu.relax_pc_sp_constraints();
                        ACCESS_REG( REG_RESULT ) = 0;
                    }
                    else
                        tracer.Trace( "ERROR: program load failed to actually load the app\n" );
                }
                else
                    tracer.Trace( "ERROR: program load can't find file in list of open files\n" );
            }
            else
                tracer.Trace( "ERROR: program load can't parse filename\n" );

            if ( 0 != ACCESS_REG( REG_RESULT ) )
                plpb->swap_endianness(); // restore the caller's block to big-endian; success already did this
            break;
        }
        case 61: // set exception vector. returns 0 on success, 0xff on failure
        {
            ExceptionParameterBlockCPM * pepb = (ExceptionParameterBlockCPM *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            tracer.TraceBinaryData( (uint8_t *) pepb, 10, 8 );
            pepb->swap_endianness();
            pepb->trace();

            // valid vectors per Table 4-21 of the CP/M-68K Programmer's Guide: 2-11 (bus error through
            // line 1111), 32-33 (traps 0-1, for RSXs) and 36-39 (traps 4-7). Traps 2 and 3 are the BDOS and BIOS.

            uint16_t v = pepb->vector;
            bool valid = ( v >= 2 && v <= 11 ) || ( 32 == v ) || ( 33 == v ) || ( v >= 36 && v <= 39 );
            if ( !valid )
            {
                tracer.Trace( "ERROR: invalid vector number %u\n", pepb->vector );
                pepb->swap_endianness(); // restore the caller's block to big-endian
                ACCESS_REG( REG_RESULT ) = 0xff;
                break;
            }

            pepb->oldValue = cpu.getui32( pepb->vector * 4 );
            cpu.setui32( pepb->vector * 4, pepb->newValue );
            pepb->trace();
            pepb->swap_endianness();
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 62: // set supervisor state.
        {
            cpu.set_supervisor_state();
            ACCESS_REG( REG_RESULT ) = 0;
            break;
        }
        case 102:
        {
            // Get file date and time (not in cp/m 2.2)
            break;
        }
        case 105: // get date time. cp/m 3.0 and later. Returns seconds in A as packed bcd
        case 155: // Get date and time. MP/M, Concurrent CP/M. called by rmcobol v1.5
        {
            uint16_t days_since = 1 + days_since_jan1_1978(); // on cp/m 3.0, jan 1 1978 is day 1.
            CPM3DateTime * ptime = (CPM3DateTime *) cpu.getmem( ACCESS_REG( REG_ARG0 ) );
            system_clock::time_point now = system_clock::now();
            time_t time_now = system_clock::to_time_t( now );
            struct tm * plocal = localtime( & time_now );

            ptime->day = days_since;
            ptime->hour = packBCD( (uint8_t) plocal->tm_hour );
            ptime->minute = packBCD( (uint8_t) plocal->tm_min );
            ACCESS_REG( REG_RESULT ) = packBCD( (uint8_t) plocal->tm_sec );

            if ( 155 == function )
                ptime->second = (uint8_t) ACCESS_REG( REG_RESULT );

            ptime->swap_endian();
            break;
        }
        case 108: // bdos get put program return code
        {
            // This is not a CP/M v2.2 function. It is in CP/M v3 and it's so handy that it's here too. called by DR PLI v1.4.
            // if DE = 0xffff then return current code in HL (mapped to 68k registers)
            // otherwise, set the current code to the value in DE (mapped to 68k registers)

            if ( 0xffff == ACCESS_REG( REG_ARG0 ) )
                ACCESS_REG( REG_RESULT ) = g_exit_code;
            else
            {
                g_exit_code = ACCESS_REG( REG_ARG0 ) >> 16;
                tracer.Trace( "  app exit code set to %u\n", g_exit_code );
            }
            break;
        }
        default:
        {
            printf( "  unhandled cp/m bdos call %u\n", function );
            tracer.Trace( "  unhandled cp/m bdos call %u\n", function );
            break;
        }
    }

    end_app_if_input_exhausted( cpu );
} //emulator_invoke_68k_trap2

#endif // M68

char * resolve_execfn_path( const char * pimage )
{
    static char resolved[ EMULATOR_MAX_PATH + 1 ] = {0};

    #ifdef _WIN32
        if ( !windows_realpath( pimage, resolved ) )
            strcpy( resolved, pimage );
    #else
        if ( !realpath( pimage, resolved ) )
            strcpy( resolved, pimage );
    #endif

    return resolved;
} //resolve_execfn_path

#if defined( M68 ) || defined( SPARCOS ) || defined( X32OS )

static bool load_image32( FILE * fp, const char * pimage, char * const * in_argv, int in_argc )
{
    ElfHeader32 ehead = {0};
    fseek( fp, (long) 0, SEEK_SET );
    size_t read = fread( &ehead, 1, sizeof ehead, fp );

    if ( 0x464c457f != ehead.magic && 0x7f454c46 != ehead.magic )
        usage( "elf image file's magic header is invalid" );

    bool big_endian = ( 2 == ehead.endianness );
    tracer.Trace( "image is %s endian\n", big_endian ? "big" : "little" );
    if ( big_endian == CPU_IS_LITTLE_ENDIAN )
        usage( "elf image endianness isn't consistent with emulator expectations" );

    ehead.swap_endianness();

    if ( 2 != ehead.type )
    {
        printf( "e_type is %d == %s\n", ehead.type, image_type( ehead.type ) );
        usage( "elf image isn't a statically-linked executable file (e_type 2 expected)" );
    }

    if ( ELF_MACHINE_ISA != ehead.machine )
    {
        printf( "machine found: %#x\n", ehead.machine );
        usage( "elf image machine ISA doesn't match this emulator" );
    }

    if ( 0 == ehead.entry_point )
        usage( "elf entry point is 0, which is invalid" );

    tracer.Trace( "header fields:\n" );
    tracer.Trace( "  entry address: %x\n", ehead.entry_point );
    tracer.Trace( "  program entries: %u\n", ehead.program_header_table_entries );
    tracer.Trace( "  program header entry size: %u\n", ehead.program_header_table_size );
    tracer.Trace( "  program offset: %u == %x\n", ehead.program_header_table, ehead.program_header_table );
    tracer.Trace( "  section entries: %u\n", ehead.section_header_table_entries );
    tracer.Trace( "  section header entry size: %u\n", ehead.section_header_table_size );
    tracer.Trace( "  section offset: %u == %x\n", ehead.section_header_table, ehead.section_header_table );
    tracer.Trace( "  section with section names: %u == %x\n", ehead.section_with_section_names, ehead.section_with_section_names );
    tracer.Trace( "  flags: %x\n", ehead.flags );
    g_execution_address = ehead.entry_point;

    // determine how much RAM to allocate

    REG_TYPE memory_size = 0;

    for ( uint16_t ph = 0; ph < ehead.program_header_table_entries; ph++ )
    {
        size_t o = ehead.program_header_table + ( ph * ehead.program_header_table_size );
        tracer.Trace( "program header %u at offset %u\n", ph, (unsigned int) o );

        ElfProgramHeader32 head = {0};
        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, get_min( sizeof( head ), (size_t) ehead.program_header_table_size ), 1, fp );
        if ( 1 != read )
            usage( "can't read program header" );

        head.swap_endianness();

        tracer.Trace( "  type: %x / %s\n", head.type, head.show_type() );
        tracer.Trace( "  offset in image: %x\n", head.offset_in_image );
        tracer.Trace( "  virtual address: %x\n", head.virtual_address );
        tracer.Trace( "  physical address: %x\n", head.physical_address );
        tracer.Trace( "  file size: %x\n", head.file_size );
        tracer.Trace( "  memory size: %x\n", head.memory_size );
        tracer.Trace( "  alignment: %x\n", head.alignment );

        if ( 2 == head.type )
        {
            printf( "dynamic linking is not supported by this emulator. link your app with -static\n" );
            exit( 1 );
        }

        if ( 0 != head.virtual_address && 0 == head.physical_address ) // Watcom produces ELF files where the physical address is 0
            head.physical_address = head.virtual_address;

        REG_TYPE just_past = head.physical_address + head.memory_size;
        if ( just_past > memory_size )
            memory_size = just_past;

        if ( ( 0 != head.physical_address ) && ( ( 0 == g_base_address ) || g_base_address > head.physical_address ) )
            g_base_address = head.physical_address;
    }

    // if it won't waste much RAM, start the address space at 0 so low addresses can be used for things like trap vectors

    REG_TYPE elf_base_address = g_base_address;

    if ( g_base_address < 0x20000 ) // sparc v8 binaries load by default at 0x10000 using stock tools
        g_base_address = 0;

    memory_size -= g_base_address;
    tracer.Trace( "memory_size of content to load from elf file: %x\n", memory_size );

    // first load the string table(s)
    vector<char> section_names_string_table;

    for ( uint16_t sh = 0; sh < ehead.section_header_table_entries; sh++ )
    {
        size_t o = ehead.section_header_table + ( sh * ehead.section_header_table_size );
        ElfSectionHeader32 head = {0};

        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.section_header_table_size ), fp );
        if ( 0 == read )
            usage( "can't read section header" );

        head.swap_endianness();
        if ( 3 == head.type )
        {
            if ( sh == ehead.section_with_section_names )
            {
                section_names_string_table.resize( head.size );
                fseek( fp, (long) head.offset, SEEK_SET );
                read = fread( section_names_string_table.data(), head.size, 1, fp );
                if ( 1 != read )
                    usage( "can't read string table\n" );
                section_names_string_table.push_back( 0 );

                tracer.Trace( "section names string table:\n" );
                tracer.TraceBinaryData( (uint8_t *) section_names_string_table.data(), (uint32_t) head.size, 4 );
            }
            else
            {
                g_string_table.resize( head.size );
                fseek( fp, (long) head.offset, SEEK_SET );
                read = fread( g_string_table.data(), head.size, 1, fp );
                if ( 1 != read )
                    usage( "can't read string table\n" );
                g_string_table.push_back( 0 );

                tracer.Trace( "main string table:\n" );
                tracer.TraceBinaryData( (uint8_t *) g_string_table.data(), (uint32_t) head.size, 4 );
            }
        }
    }

    uint32_t the_EH_FRAME_BEGIN = 0; // for C++ programs, the pointer to the argument for __register_frame() at app startup

    // load the symbol data into RAM and look for .eh_frame

    for ( uint16_t sh = 0; sh < ehead.section_header_table_entries; sh++ )
    {
        size_t o = ehead.section_header_table + ( sh * ehead.section_header_table_size );
        tracer.Trace( "section header %u at offset %u == %x\n", sh, o, o );

        ElfSectionHeader32 head = {0};

        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.section_header_table_size ), fp );
        if ( 0 == read )
            usage( "can't read section header" );

        head.swap_endianness();

        tracer.Trace( "  type: %x / %s\n", head.type, head.show_type() );
        tracer.Trace( "  name %s, offset: %x\n", elf_string( section_names_string_table, head.name_offset ), head.name_offset );
        tracer.Trace( "  flags: %x / %s\n", head.flags, head.show_flags() );
        tracer.Trace( "  address: %x\n", head.address );
        tracer.Trace( "  offset: %x\n", head.offset );
        tracer.Trace( "  size: %x\n", head.size );
        tracer.Trace( "  link: %x\n", head.link );
        tracer.Trace( "  info: %x\n", head.info );
        tracer.Trace( "  address_alignment: %x\n", head.address_alignment );
        tracer.Trace( "  entry_size: %x\n", head.entry_size );

        if ( !strcmp( ".tbss", elf_string( section_names_string_table, head.name_offset ) ) )
            tracer.Trace( "tbss: %#x, size %#x\n", head.address, head.size );

        if ( !strcmp( ".eh_frame", elf_string( section_names_string_table, head.name_offset ) ) )
            the_EH_FRAME_BEGIN = head.address;

        if ( 2 == head.type )
        {
            g_symbols32.resize( head.size / sizeof( ElfSymbol32 ) );
            fseek( fp, (long) head.offset, SEEK_SET );
            read = fread( g_symbols32.data(), 1, head.size, fp );
            if ( 0 == read )
                usage( "can't read symbol table" );
        }
    }

    // void out the entries that don't have symbol names or have mangled names that start with $

    for ( size_t se = 0; se < g_symbols32.size(); se++ )
    {
        g_symbols32[se].swap_endianness();

        if ( ( 0 == g_symbols32[se].name ) || ( '$' == *elf_string( g_string_table, g_symbols32[se].name ) ) )
            g_symbols32[se].value = 0;
    }

    // use known my_qsort so traces are consistent across platforms because qsort implementations for duplicate values differ

    tracer.Trace( "sorting symbol entries. size %zu\n", g_symbols32.size() );
    my_qsort( g_symbols32.data(), g_symbols32.size(), sizeof( ElfSymbol32 ), symbol_compare32 );

    // remove symbols that don't look like they have a valid addresses (rust binaries have tens of thousands of these)

    size_t to_erase = 0;
    for ( size_t se = 0; se < g_symbols32.size(); se++ )
    {
        if ( g_symbols32[ se ].value < elf_base_address )
            to_erase++;
        else
            break;
    }

    if ( to_erase > 0 )
        g_symbols32.erase( g_symbols32.begin(), g_symbols32.begin() + to_erase );

    // set the size of each symbol if it's not already set

    for ( size_t se = 0; se < g_symbols32.size(); se++ )
    {
        if ( 0 == g_symbols32[se].size )
        {
            if ( se < ( g_symbols32.size() - 1 ) )
            {
                // Free Pascal writes all symbols in lower and uppercase with the same value/address
                size_t next = se + 1;
                while ( ( next < ( g_symbols32.size() - 1 ) ) && ( g_symbols32[ next ].value == g_symbols32[ se ].value ) )
                    next++;
                g_symbols32[se].size = g_symbols32[ next ].value - g_symbols32[ se ].value;
            }
            else
                g_symbols32[se].size = g_base_address + memory_size - g_symbols32[ se ].value;
        }
    }

    tracer.Trace( "elf image has %u usable symbols:\n", (unsigned) g_symbols32.size() );
    tracer.Trace( "     address      size  name\n" );

    for ( size_t se = 0; se < g_symbols32.size(); se++ )
        tracer.Trace( "    %8x  %8x  %s\n", g_symbols32[ se ].value, g_symbols32[ se ].size, elf_string( g_string_table, g_symbols32[ se ].name ) );

    // memory map from high to low addresses:
    //     <end of allocated memory>
    //     (memory for mmap fulfillment)
    //     g_mmap_offset
    //     (wasted space so g_mmap_offset is 4k-aligned)
    //     arg_data_offset -- actual arg and env, etc. values pointed to by Linux start data
    //     Linux start data on the stack (see details below)
    //     g_top_of_stack
    //     g_bottom_of_stack
    //     (unallocated space between brk and the bottom of the stack)
    //     g_brk_offset with uninitialized RAM (just after arg_data_offset initially)
    //     g_end_of_data
    //     uninitalized data bss (size read from the .elf file)
    //     initialized data (size & data read from the .elf file)
    //     code (read from the .elf file)
    //     g_base_address (offset read from the .elf file).

    if ( memory_size & 0xf )
    {
        memory_size += 16;
        memory_size &= ~0xf;
    }

    g_end_of_data = memory_size;
    g_brk_offset = memory_size;
    g_highwater_brk = memory_size;
    memory_size += g_brk_commit;

    g_bottom_of_stack = memory_size;
    memory_size += g_stack_commit;
    REG_TYPE top_of_aux = memory_size;

    REG_TYPE arg_data_offset = memory_size;
    memory_size += g_arg_data_commit;

    memory_size = round_up( memory_size, (REG_TYPE) 4096 ); // mmap should hand out 4k-aligned pages
    g_mmap_offset = memory_size;
    memory_size += g_mmap_commit;

    memory.resize( memory_size );
    memset( memory.data(), 0, memory_size );

    g_mmap.initialize( g_base_address + g_mmap_offset, g_mmap_commit, memory.data() - g_base_address );

    // load the program into RAM

    REG_TYPE first_uninitialized_data = 0;

    for ( uint16_t ph = 0; ph < ehead.program_header_table_entries; ph++ )
    {
        size_t o = ehead.program_header_table + ( ph * ehead.program_header_table_size );
        ElfProgramHeader32 head = {0};
        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.program_header_table_size ), fp );
        head.swap_endianness();

        // head.type 1 == load. Other entries will overlap and even have physical addresses, but they are redundant

        if ( 0 != head.file_size && 1 == head.type )
        {
            if ( 0 != head.virtual_address && 0 == head.physical_address ) // Watcom produces ELF files where the physical address is 0
                head.physical_address = head.virtual_address;

            fseek( fp, (long) head.offset_in_image, SEEK_SET );
            read = fread( memory.data() + head.physical_address - g_base_address, 1, head.file_size, fp );
            if ( 0 == read )
                usage( "can't read image" );

            first_uninitialized_data = get_max( head.physical_address + head.file_size, first_uninitialized_data );

            tracer.Trace( "  read type %s: %x bytes into physical address %x - %x then uninitialized to %x \n", head.show_type(), head.file_size,
                          head.physical_address, head.physical_address + head.file_size - 1, head.physical_address + head.memory_size - 1 );
            tracer.TraceBinaryData( memory.data() + head.physical_address - g_base_address, get_min( (uint32_t) head.file_size, (uint32_t) 128 ), 4 );
        }
    }

    // if the base address is 0 we need a supervisor stack configured at address 0.

    if ( 0 == g_base_address )
        * (uint32_t *) memory.data() = swap_endian32( elf_base_address ); // arbitrary, but probably safe here between the vector table and app

    // write the command-line arguments into the vm memory in a place where _start can find them.
    // there's an array of pointers to the args followed by the arg strings at offset arg_data_offset.

    // Each argument is copied into buffer_args as its own NUL-terminated string, back to back, so an
    // argument that itself contains embedded spaces (e.g. a quoted "-e:FOO=bar -baz" value) can't be
    // mistaken for multiple arguments the way a space-joined-then-resplit string would.

    const uint32_t max_args = 40;
    REG_TYPE aargs[ max_args ]; // vm pointers to each argument
    char * buffer_args = (char *) ( memory.data() + arg_data_offset );
    char * pargs = buffer_args;
    REG_TYPE app_argc = 0;

    strcpy( pargs, pimage );
    backslash_to_slash( pargs );
    {
        REG_TYPE offset = (REG_TYPE) ( pargs - buffer_args );
        tracer.Trace( "offset %x\n", offset );
        aargs[ app_argc ] = swap_endian32( offset + g_base_address + arg_data_offset );
        tracer.Trace( "  argument %d is '%s', at vm address %llx\n", app_argc, pargs, (uint64_t) offset + g_base_address + arg_data_offset );
        app_argc++;
        pargs += strlen( pargs ) + 1;
    }

    for ( int i = 0; i < in_argc && app_argc < max_args; i++ )
    {
        strcpy( pargs, in_argv[ i ] );

        REG_TYPE offset = (REG_TYPE) ( pargs - buffer_args );
        tracer.Trace( "offset %x\n", offset );
        aargs[ app_argc ] = swap_endian32( offset + g_base_address + arg_data_offset );
        tracer.Trace( "  argument %d is '%s', at vm address %llx\n", app_argc, pargs, (uint64_t) offset + g_base_address + arg_data_offset );

        app_argc++;
        pargs += strlen( pargs ) + 1;
    }

    REG_TYPE args_len = (REG_TYPE) ( pargs - buffer_args );

    REG_TYPE aenv[ max_args ]; // vm pointers to each environment variable
    REG_TYPE env_offset = args_len + 1;
    tracer.Trace( "env_offset: %x\n", env_offset );
    char * penv_data = (char *) ( buffer_args + env_offset );
    strcpy( penv_data, "OS=" );
    strcat( penv_data, APP_NAME );
    char * penv_cur = penv_data + 1 + strlen( penv_data );
    REG_TYPE app_env_count = 0;
    aenv[ app_env_count++ ] = (REG_TYPE) ( penv_data - (char *) memory.data() ) + g_base_address;
    tracer.Trace( "env_os_address %x\n", aenv[ 0 ] );

    if ( g_penvironment ) // semicolon-separated list of name=value pairs. names like PATH can have colon-separated values
    {
        tracer.Trace( "environment variable argument: '%s'\n", g_penvironment );
        char * pfrom = g_penvironment;
        while ( *pfrom )
        {
            tracer.Trace( "remaining env: %s\n", pfrom );
            char *psc = strchr( pfrom, ';' );
            if ( psc )
                *psc = 0;
            if ( !strchr( pfrom, '=' ) )
                usage( "environment variable is malformed; no equal sign" );
            strcpy( penv_cur, pfrom );
            size_t len = strlen( penv_cur );
            aenv[ app_env_count++ ] =  (REG_TYPE) ( penv_cur - (char *) memory.data() ) + g_base_address;
            penv_cur += len + 1;
            pfrom += len + ( psc ? 1 : 0 );
        }
    }

    // The local time zone is found by libc on Linux/MacOS, but not on Windows.
    // Workaround: set the TZ environment variable.

#ifdef _WIN32
    if ( g_addTimeZoneToEnv )
    {
        DYNAMIC_TIME_ZONE_INFORMATION tzi = {0};
        DWORD dw = GetDynamicTimeZoneInformation( &tzi );
        if ( TIME_ZONE_ID_INVALID != dw )
        {
            char acName[ 32 ] = {0};
            if ( TIME_ZONE_ID_STANDARD == dw )
                wcstombs( acName, tzi.StandardName, sizeof( acName ) );
            else if ( TIME_ZONE_ID_DAYLIGHT == dw )
                wcstombs( acName, tzi.DaylightName, sizeof( acName ) );
            else if ( TIME_ZONE_ID_UNKNOWN == dw )
                strcpy( acName, "local" );

            if ( 0 != acName[ 0 ] )
            {
                char * ptz_data = penv_cur;
                aenv[ app_env_count++ ] = (REG_TYPE) ( ptz_data - (char *) memory.data() ) + g_base_address;
                tracer.Trace( "env_tz_address %x\n", aenv[ app_env_count - 1 ] );
                strcpy( ptz_data, "TZ=" );

                // libc doesn't like spaces in spite of the doc saying it's OK:
                // https://ftp.gnu.org/old-gnu/Manuals/glibc-2.2.3/html_node/libc_431.html

                remove_spaces( acName );
                strcat( (char *) ptz_data, acName );

                if ( tzi.Bias >= 0 )
                    strcat( (char *) ptz_data, "+" );
                itoa( tzi.Bias / 60, (char *) ( ptz_data + strlen( ptz_data ) ), 10 );
                int minutes = abs( tzi.Bias % 60 );
                if ( 0 != minutes )
                {
                    strcat( ptz_data, ":" );
                    itoa( minutes, (char *) ( ptz_data + strlen( ptz_data ) ), 10 );
                }
                tracer.Trace( "ptz_data: '%s'\n", ptz_data );
                penv_cur += 1 + strlen( ptz_data );
            }
        }
    }
#endif //_WIN32

    char * execfn_string = resolve_execfn_path( pimage );
    backslash_to_slash( execfn_string );
    char * pexecfn_data = penv_cur;
    strcpy( pexecfn_data, execfn_string );
    REG_TYPE aexecfn = (REG_TYPE) ( pexecfn_data - (char *) memory.data() ) + g_base_address;
    penv_cur += strlen( pexecfn_data ) + 1;
    tracer.Trace( "execfn_string '%s', vm address %x\n", pexecfn_data, aexecfn );

    char * p_at_platform_data = penv_cur;
    strcpy( p_at_platform_data, AT_PLATFORM_VALUE );
    REG_TYPE p_at_platform = (REG_TYPE) ( p_at_platform_data - (char *) memory.data() ) + g_base_address;
    penv_cur += strlen( p_at_platform_data ) + 1;
    tracer.Trace( "at_platform '%s', vm address %x\n", p_at_platform_data, p_at_platform );

    tracer.Trace( "args_len %d, penv_data %p\n", args_len, penv_data );
    tracer.TraceBinaryData( (uint8_t *) ( memory.data() + arg_data_offset ), g_arg_data_commit + 0x20, 4 ); // +20 to inspect for bugs

    // put the Linux startup info at the top of the stack. this consists of (from high to low):
    //   two 8-byte random numbers used for stack and pointer guards
    //   optional filler to make sure alignment of all startup info is 16 bytes
    //   AT_NULL aux record
    //   AT_RANDOM aux record -- point to the 2 random 8-byte numbers above
    //   AT_PAGESZ aux record -- golang runtime fails if it can't find the page size here
    //   0 environment termination
    //   0..n environment string pointers
    //   0 argv termination
    //   1..n argv string pointers
    //   argc  <<<==== sp should point here when the entrypoint (likely _start) is invoked

    tracer.Trace( "top of aux: %x\n", top_of_aux );
    REG_TYPE * pstack = (REG_TYPE *) ( memory.data() + top_of_aux );

    // Byte data must not depend on the host's integer byte order.
    static const uint8_t random_data[16] = { 8, 7, 6, 5, 4, 3, 2, 1, 8, 7, 6, 5, 4, 3, 2, 1 };
    pstack -= sizeof( random_data ) / sizeof( *pstack );
    memcpy( pstack, random_data, sizeof( random_data ) );
    tracer.Trace( "random data for AT_RANDOM: " );
    tracer.TraceBinaryData( (uint8_t *) pstack, 16, 4 );
    REG_TYPE prandom = g_base_address + top_of_aux - 16; // point to the 16 bytes we just put on the stack for AT_RANDOM for 32 and 64 bit machines.

    // ensure that after all of this the stack is 16-byte aligned

    if ( 0 == ( 1 & ( app_argc + app_env_count ) ) )
        pstack--;

    pstack -= ( 11 * sizeof( AuxProcessStart32 ) ); // for 10 aux records
    REG_TYPE aux_data_offset = (REG_TYPE) ( (uint8_t *) pstack - memory.data() );
    AuxProcessStart32 * paux = (AuxProcessStart32 *) pstack;
    size_t irec = 0;
    paux[irec].a_type = 25; // AT_RANDOM
    paux[irec].a_un.a_val = prandom;
    paux[irec++].swap_endianness();
    paux[irec].a_type = 6; // AT_PAGESZ
    paux[irec].a_un.a_val = 4096;
    paux[irec++].swap_endianness();
    paux[irec].a_type = 16; // AT_HWCAP
    paux[irec].a_un.a_val = 0xa01; // ARM64 bits for fp(0), atomics(8), cpuid(11)
    paux[irec++].swap_endianness();
    paux[irec].a_type = 26; // AT_HWCAP2
    paux[irec].a_un.a_val = 0;
    paux[irec++].swap_endianness();
    paux[irec].a_type = 11; // AT_UID
    paux[irec].a_un.a_val = 0x2061696C; // Lia
    paux[irec++].swap_endianness();
    paux[irec].a_type = 12; // AT_EUID;
    paux[irec].a_un.a_val = 0x696A6559; // Yeji
    paux[irec++].swap_endianness();
    paux[irec].a_type = 13; // AT_GID
    paux[irec].a_un.a_val = 0x65616863; // Chae
    paux[irec++].swap_endianness();
    paux[irec].a_type = 14; // AT_EGID
    paux[irec].a_un.a_val = 0x6E696873; // Shin (Ryujin and Yuna)
    paux[irec++].swap_endianness();
    paux[irec].a_type = 31; // AT_EXECFN
    paux[irec].a_un.a_val = aexecfn;
    paux[irec++].swap_endianness();

#ifdef M68 // only needed for M68 because it uses newlib. In fact, on Sparc the C runtime infinte loops when it sees a value as large as AT_EH_FRAME_BEGIN
    paux[irec].a_type = AT_EH_FRAME_BEGIN;
    paux[irec].a_un.a_val = the_EH_FRAME_BEGIN;
    paux[irec++].swap_endianness();
#endif

    paux[irec].a_type = 15; // AT_PLATFORM
    paux[irec].a_un.a_val = p_at_platform;
    paux[irec++].swap_endianness();

    paux[irec].a_type = 0;  // 0 to signify the end of the list of AT aux records
    paux[irec].a_un.a_val = 0;

    pstack--; // end of environment data is 0

    for ( int ienv = (int) app_env_count - 1; ienv >= 0; ienv-- )
    {
        pstack--;
        *pstack = swap_endian32( aenv[ ienv ] );
        tracer.Trace( "environment[ %d ] = %#x\n", ienv, aenv[ ienv ] );
    }

    pstack--; // the last argv is 0 to indicate the end

    for ( int iarg = (int) app_argc - 1; iarg >= 0; iarg-- )
    {
        pstack--;
        *pstack = aargs[ iarg ];
    }

    REG_TYPE first_argv_at = (REG_TYPE) ( ( (uint8_t *) pstack - memory.data() ) + g_base_address );
    tracer.Trace( "first argv value (app name) is at %lx\n", first_argv_at );
    pstack--;
    *pstack = swap_endian32( app_argc );

    g_top_of_stack = (REG_TYPE) ( ( (uint8_t *) pstack - memory.data() ) + g_base_address );
#ifdef SPARCOS
    // linux on sparc v8 reserves one register frame of space between argc and the actual top of the stack for the trap handler
    g_top_of_stack -= 64;
#endif

    REG_TYPE aux_data_size = top_of_aux - (REG_TYPE) ( (uint8_t *) pstack - memory.data() );
    tracer.Trace( "stack at start (beginning with argc) -- %u bytes at address %p:\n", aux_data_size, pstack );
    tracer.TraceBinaryData( (uint8_t *) pstack, (uint32_t) aux_data_size, 2 );

    tracer.Trace( "memory map from highest to lowest addresses:\n" );
    tracer.Trace( "  first byte beyond allocated memory:                 %lx\n", g_base_address + memory_size );
    tracer.Trace( "  <mmap arena>                                        (%ld = %lx bytes)\n", g_mmap_commit, g_mmap_commit );
    tracer.Trace( "  mmap start adddress:                                %lx\n", g_base_address + g_mmap_offset );
    tracer.Trace( "  <filler to align to 4k-page for mmap allocations>\n" );

    tracer.Trace( "  <argv data, pointed to by argv array below>         (%ld == %lx bytes)\n", g_arg_data_commit, g_arg_data_commit );
    tracer.Trace( "  start of argv data:                                 %lx\n", g_base_address + arg_data_offset );

    tracer.Trace( "  start of aux data:                                  %lx\n", g_base_address + aux_data_offset );
    tracer.Trace( "  <random, alignment, aux recs, env, argv>            (%ld == %lx bytes)\n", aux_data_size, aux_data_size );
    tracer.Trace( "  initial stack pointer g_top_of_stack:               %lx\n", g_top_of_stack );
    REG_TYPE stack_bytes = g_stack_commit - aux_data_size;
    tracer.Trace( "  <stack>                                             (%ld == %lx bytes)\n", stack_bytes, stack_bytes );
    tracer.Trace( "  last byte stack can use (g_bottom_of_stack):        %lx\n", g_base_address + g_bottom_of_stack );
    tracer.Trace( "  <unallocated space between brk and the stack>       (%ld == %lx bytes)\n", g_brk_commit, g_brk_commit );
    tracer.Trace( "  end_of_data / current brk:                          %lx\n", g_base_address + g_end_of_data );
    REG_TYPE uninitialized_bytes = g_end_of_data - first_uninitialized_data;
    tracer.Trace( "  <uninitialized data per the .elf file>              (%ld == %lx bytes)\n", uninitialized_bytes, uninitialized_bytes );
    tracer.Trace( "  first byte of uninitialized data:                   %lx\n", first_uninitialized_data );
    tracer.Trace( "  <initialized data from the .elf file>\n" );
    tracer.Trace( "  <code from the .elf file>\n" );
    tracer.Trace( "  initial pc execution_addess:                        %lx\n", g_execution_address );
    tracer.Trace( "  <code per the .elf file>\n" );
    tracer.Trace( "  start of the address space per the .elf file:       %lx\n", elf_base_address );
    tracer.Trace( "  start of the address space actual:                  %lx\n", g_base_address );

    tracer.Trace( "vm memory first byte beyond:     %p\n", memory.data() + memory_size );
    tracer.Trace( "vm memory start:                 %p\n", memory.data() );
    tracer.Trace( "memory_size:                     %lx == %ld\n", memory_size, memory_size );

    return true;
} //load_image32

#ifdef M68

static bool load_68000_hex( const char * pimage )
{
    assert ( 4 == ELF_MACHINE_ISA );
    FILE * fp = fopen( pimage, "rb" );
    if ( !fp )
    {
        printf( "can't open 68000 hex image file: %s\n", pimage );
        usage();
    }

    CFile file( fp );
    char acLine[ 200 ];
    char ac[ 5 ];

    do
    {
        char * buf = fgets( acLine, _countof( acLine ), fp );

        if ( buf && strlen( buf ) >= 8 )
        {
            if ( 'S' != buf[ 0 ] )
                usage( "motorola hex file lines must start with S" );

            if ( '0' == acLine[1] )
            {
                // ignore
            }
            else if ( '1' == acLine[1] )
            {
                ac[ 0 ] = acLine[ 2 ];
                ac[ 1 ] = acLine[ 3 ];
                ac[ 2 ] = 0;
                uint32_t length = strtoul( ac, 0, 16 );
                length -= 3; // 2-byte address at start and 1-byte checksum at end
                ac[ 0 ] = acLine[ 4 ];
                ac[ 1 ] = acLine[ 5 ];
                ac[ 2 ] = acLine[ 6 ];
                ac[ 3 ] = acLine[ 7 ];
                ac[ 4 ] = 0;
                uint32_t address = strtoul( ac, 0, 16 );
                memory.resize( address + length );
                for ( uint32_t i = 0; i < length; i++ )
                {
                    ac[ 0 ] = acLine[ 8 + i * 2 ];
                    ac[ 1 ] = acLine[ 8 + i * 2 + 1 ];
                    ac[ 2 ] = 0;
                    uint8_t v = (uint8_t) strtoul( ac, 0, 16 );
                    memory[ address + i ] = v;
                }
            }
            else if ( '9' == acLine[1] )
            {
                ac[ 0 ] = acLine[ 4 ];
                ac[ 1 ] = acLine[ 5 ];
                ac[ 2 ] = acLine[ 6 ];
                ac[ 3 ] = acLine[ 7 ];
                ac[ 4 ] = 0;
                g_execution_address = strtoul( ac, 0, 16 );
            }
            else
                usage( "motorola hex input file format variation not supported" );
        }
    } while ( !feof( fp ) );

    REG_TYPE memory_size = (REG_TYPE) memory.size();

    if ( memory_size & 0xf )
    {
        memory_size += 16;
        memory_size &= ~0xf;
    }

    g_end_of_data = memory_size;
    g_brk_offset = memory_size;
    g_highwater_brk = memory_size;
    memory_size += g_brk_commit;

    g_bottom_of_stack = memory_size;
    memory_size += g_stack_commit;

    memory_size = round_up( memory_size, (REG_TYPE) 4096 ); // mmap should hand out 4k-aligned pages
    g_mmap_offset = memory_size;
    memory_size += g_mmap_commit;

    memory.resize( memory_size );
    memset( memory.data() + g_brk_offset, 0, memory_size - g_brk_offset );

    g_base_address = 0;
    g_mmap.initialize( g_base_address + g_mmap_offset, g_mmap_commit, memory.data() - g_base_address );

    g_top_of_stack = (REG_TYPE) memory.size();

    tracer.Trace( "memory map from highest to lowest addresses:\n" );
    tracer.Trace( "  first byte beyond allocated memory:                 %x\n", g_base_address + memory_size );
    tracer.Trace( "  <mmap arena>                                        (%d = %x bytes)\n", g_mmap_commit, g_mmap_commit );
    tracer.Trace( "  mmap start adddress:                                %x\n", g_base_address + g_mmap_offset );
    tracer.Trace( "  <align to 4k-page for mmap allocations>\n" );
    tracer.Trace( "  initial stack pointer g_top_of_stack:               %x\n", g_top_of_stack );
    REG_TYPE stack_bytes = g_stack_commit;
    tracer.Trace( "  <stack>                                             (%d == %x bytes)\n", stack_bytes, stack_bytes );
    tracer.Trace( "  last byte stack can use (g_bottom_of_stack):        %x\n", g_base_address + g_bottom_of_stack );
    tracer.Trace( "  <unallocated space between brk and the stack>       (%d == %llx bytes)\n", g_brk_commit, g_brk_commit );
    tracer.Trace( "  end_of_data / current brk:                          %x\n", g_base_address + g_end_of_data );
    tracer.Trace( "  <code + data from the .hex file>\n" );
    tracer.Trace( "  initial pc execution_addess:                        %x\n", g_execution_address );
    tracer.Trace( "  <code per the .hex file>\n" );
    tracer.Trace( "  start of the address space:                         %x\n", g_base_address );

    tracer.Trace( "vm memory first byte beyond:     %p\n", memory.data() + memory_size );
    tracer.Trace( "vm memory start:                 %p\n", memory.data() );
    tracer.Trace( "memory_size:                     %#x == %d\n", memory_size, memory_size );

    return true;
} //load_68000_hex

#endif //M68

#endif // defined( M68 ) || defined( SPARCOS ) || defined( X32OS )

static bool load_image( const char * pimage, char * const * app_argv, int app_argc )
{
    tracer.Trace( "loading image %s\n", pimage );

    strcpy( g_acLoadedApp, pimage );

    // A legacy flat, space-joined app_args string is still needed by callees that expect a single
    // command-line string (CP/M's command tail, and the 64-bit ELF path below). Individual arguments
    // that themselves contain spaces can't survive that join, so the ELF (argv-array) path further
    // below uses app_argv/app_argc directly instead, preserving each argument's exact boundaries.

    static char acAppArgs[ 1024 ] = {0};
    acAppArgs[ 0 ] = 0;
    for ( int i = 0; i < app_argc; i++ )
    {
        if ( strlen( acAppArgs ) + 3 + strlen( app_argv[ i ] ) >= _countof( acAppArgs ) )
            break;

        if ( 0 != acAppArgs[0] )
            strcat( acAppArgs, " " );

        strcat( acAppArgs, app_argv[ i ] );
    }

#ifdef M68
    if ( ends_with( pimage, ".hex" ) ) // Motorola 68000 hex file special-case
        return load_68000_hex( pimage ); // app args are lost with hex files

    if ( ends_with( pimage, ".68k" ) || ends_with( pimage, ".rel" ) ) // Digital Research CP/M 68K executable file
        return load_cpm68k( pimage, acAppArgs );
#endif

    FILE * fp = fopen( pimage, "rb" );
    if ( !fp )
    {
        printf( "can't open elf image file: %s\n", pimage );
        usage();
    }

    CFile file( fp );

    ElfHeader64 ehead = {0};
    size_t read = fread( &ehead, sizeof ehead, 1, fp );
    if ( 1 != read )
        usage( "elf image file is invalid" );

    if ( 0x464c457f != ehead.magic && 0x7f454c46 != ehead.magic )
        usage( "elf image file's magic header is invalid" );

#if defined( M68 ) || defined( SPARCOS ) || defined( X32OS )
    if ( 1 == ehead.bit_width )
        return load_image32( fp, pimage, app_argv, app_argc );
    else
        usage( "elf image isn't 32-bit" );
#endif

#if defined( RVOS ) || defined( ARMOS ) || defined( X64OS )
    bool big_endian = ( 2 == ehead.endianness );
    tracer.Trace( "image is %s endian\n", big_endian ? "big" : "little" );

    ehead.swap_endianness();

    if ( 2 != ehead.type )
    {
        printf( "e_type is %d == %s\n", ehead.type, image_type( ehead.type ) );
        usage( "elf image isn't a statically-linked executable file (e_type 2 expected)" );
    }

    if ( ELF_MACHINE_ISA != ehead.machine )
    {
        printf( "machine found: %#x\n", ehead.machine );
        usage( "elf image machine ISA doesn't match this emulator" );
    }

    if ( 0 == ehead.entry_point )
        usage( "elf entry point is 0, which is invalid" );

    tracer.Trace( "header fields:\n" );
    tracer.Trace( "  entry address: %llx\n", ehead.entry_point );
    tracer.Trace( "  program entries: %u\n", ehead.program_header_table_entries );
    tracer.Trace( "  program header entry size: %u\n", ehead.program_header_table_size );
    tracer.Trace( "  program offset: %llu == %llx\n", ehead.program_header_table, ehead.program_header_table );
    tracer.Trace( "  section entries: %u\n", ehead.section_header_table_entries );
    tracer.Trace( "  section header entry size: %u\n", ehead.section_header_table_size );
    tracer.Trace( "  section offset: %llu == %llx\n", ehead.section_header_table, ehead.section_header_table );
    tracer.Trace( "  section with section names: %u == %x\n", ehead.section_with_section_names, ehead.section_with_section_names );
    tracer.Trace( "  flags: %x\n", ehead.flags );
    g_execution_address = (REG_TYPE) ehead.entry_point;
    g_compressed_rvc = 0 != ( ehead.flags & 1 ); // 2-byte compressed RVC instructions, not 4-byte default risc-v instructions

    // determine how much RAM to allocate

    REG_TYPE memory_size = 0;

    for ( uint16_t ph = 0; ph < ehead.program_header_table_entries; ph++ )
    {
        size_t o = ehead.program_header_table + ( ph * ehead.program_header_table_size );
        tracer.Trace( "program header %u at offset %u\n", ph, (unsigned) o );

        ElfProgramHeader64 head = {0};
        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, get_min( sizeof( head ), (size_t) ehead.program_header_table_size ), 1, fp );
        if ( 1 != read )
            usage( "can't read program header" );

        head.swap_endianness();

        tracer.Trace( "  type: %x / %s\n", head.type, head.show_type() );
        tracer.Trace( "  offset in image: %llx\n", head.offset_in_image );
        tracer.Trace( "  virtual address: %llx\n", head.virtual_address );
        tracer.Trace( "  physical address: %llx\n", head.physical_address );
        tracer.Trace( "  file size: %llx\n", head.file_size );
        tracer.Trace( "  memory size: %llx\n", head.memory_size );
        tracer.Trace( "  alignment: %llx\n", head.alignment );

        if ( 2 == head.type )
        {
            printf( "dynamic linking is not supported by this emulator. link your app with -static\n" );
            exit( 1 );
        }

        uint64_t just_past = head.physical_address + head.memory_size;
        if ( just_past > memory_size )
            memory_size = just_past;

        if ( ( 0 != head.physical_address ) && ( ( 0 == g_base_address ) || g_base_address > head.physical_address ) )
            g_base_address = (REG_TYPE) head.physical_address;
    }

    if ( 0 == g_base_address )
        usage( "base address of elf image is invalid; physical address required" );

    memory_size -= g_base_address;
    tracer.Trace( "memory_size of content to load from elf file: %llx\n", memory_size );

    // first load the string table
    vector<char> section_names_string_table;

    for ( uint16_t sh = 0; sh < ehead.section_header_table_entries; sh++ )
    {
        size_t o = ehead.section_header_table + ( sh * ehead.section_header_table_size );
        ElfSectionHeader64 head = {0};

        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.section_header_table_size ), fp );
        if ( 0 == read )
            usage( "can't read section header" );

        head.swap_endianness();
        if ( 3 == head.type )
        {
            if ( sh == ehead.section_with_section_names )
            {
                section_names_string_table.resize( head.size );
                fseek( fp, (long) head.offset, SEEK_SET );
                read = fread( section_names_string_table.data(), head.size, 1, fp );
                if ( 1 != read )
                    usage( "can't read string table\n" );
                section_names_string_table.push_back( 0 );

                tracer.Trace( "section names string table:\n" );
                tracer.TraceBinaryData( (uint8_t *) section_names_string_table.data(), (uint32_t) head.size, 4 );
            }
            else
            {
                g_string_table.resize( head.size );
                fseek( fp, (long) head.offset, SEEK_SET );
                read = fread( g_string_table.data(), head.size, 1, fp );
                if ( 1 != read )
                    usage( "can't read string table\n" );
                g_string_table.push_back( 0 );

                tracer.Trace( "main string table:\n" );
                tracer.TraceBinaryData( (uint8_t *) g_string_table.data(), (uint32_t) head.size, 4 );
            }
        }
    }

    // load the symbol data into RAM

    for ( uint16_t sh = 0; sh < ehead.section_header_table_entries; sh++ )
    {
        size_t o = ehead.section_header_table + ( sh * ehead.section_header_table_size );
        tracer.Trace( "section header %zu at offset %zu == %zx\n", sh, o, o );

        ElfSectionHeader64 head = {0};

        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.section_header_table_size ), fp );
        if ( 0 == read )
            usage( "can't read section header" );

        head.swap_endianness();
        tracer.Trace( "  type: %x / %s\n", head.type, head.show_type() );
        tracer.Trace( "  name %s, offset: %x\n", elf_string( section_names_string_table, head.name_offset ), head.name_offset );
        tracer.Trace( "  flags: %llx / %s\n", head.flags, head.show_flags() );
        tracer.Trace( "  address: %llx\n", head.address );
        tracer.Trace( "  offset: %llx\n", head.offset );
        tracer.Trace( "  size: %llx\n", head.size );
        tracer.Trace( "  link: %x\n", head.link );
        tracer.Trace( "  info: %x\n", head.info );
        tracer.Trace( "  address_alignment: %llx\n", head.address_alignment );
        tracer.Trace( "  entry_size: %llx\n", head.entry_size );

        if ( !strcmp( ".tbss", elf_string( section_names_string_table, head.name_offset ) ) )
            tracer.Trace( "tbss: %#llx, size %#llx\n", head.address, head.size );

        if ( 2 == head.type )
        {
            g_symbols.resize( head.size / sizeof( ElfSymbol64 ) );
            fseek( fp, (long) head.offset, SEEK_SET );
            read = fread( g_symbols.data(), 1, head.size, fp );
            if ( 0 == read )
                usage( "can't read symbol table" );
        }
    }

    // void out the entries that don't have symbol names or have mangled names that start with $

    for ( size_t se = 0; se < g_symbols.size(); se++ )
    {
        g_symbols[se].swap_endianness();

        if ( ( 0 == g_symbols[se].name ) || ( '$' == *elf_string( g_string_table, g_symbols[se].name ) ) )
            g_symbols[se].value = 0;
    }

    // use known qsort so traces are consistent across platforms because qsort implementations for ties differ

    my_qsort( g_symbols.data(), g_symbols.size(), sizeof( ElfSymbol64 ), symbol_compare );

    // remove symbols that don't look like they have a valid addresses (rust binaries have tens of thousands of these)

    size_t to_erase = 0;
    for ( size_t se = 0; se < g_symbols.size(); se++ )
    {
        if ( g_symbols[ se ].value < g_base_address )
            to_erase++;
        else
            break;
    }

    if ( to_erase > 0 )
        g_symbols.erase( g_symbols.begin(), g_symbols.begin() + to_erase );

    // set the size of each symbol if it's not already set

    for ( size_t se = 0; se < g_symbols.size(); se++ )
    {
        if ( 0 == g_symbols[se].size )
        {
            if ( se < ( g_symbols.size() - 1 ) )
            {
                // Free Pascal writes all symbols in lower and uppercase with the same value/address
                size_t next = se + 1;
                while ( ( next < ( g_symbols.size() - 1 ) ) && ( g_symbols[ next ].value == g_symbols[ se ].value ) )
                    next++;
                g_symbols[se].size = g_symbols[ next ].value - g_symbols[ se ].value;
            }
            else
                g_symbols[se].size = g_base_address + memory_size - g_symbols[ se ].value;
        }
    }

    tracer.Trace( "elf image has %u usable symbols:\n", (unsigned) g_symbols.size() );
    tracer.Trace( "             address              size  name\n" );

    for ( size_t se = 0; se < g_symbols.size(); se++ )
        tracer.Trace( "    %16llx  %16llx  %s\n", g_symbols[ se ].value, g_symbols[ se ].size, elf_string( g_string_table, g_symbols[ se ].name ) );

    // memory map from high to low addresses:
    //     <end of allocated memory>
    //     (memory for mmap fulfillment)
    //     g_mmap_offset
    //     (wasted space so g_mmap_offset is 4k-aligned)
    //     Linux start data on the stack (see details below)
    //     g_top_of_stack
    //     g_bottom_of_stack
    //     (unallocated space between brk and the bottom of the stack)
    //     g_brk_offset with uninitialized RAM (just after arg_data_offset initially)
    //     g_end_of_data
    //     arg_data_offset
    //     uninitalized data bss (size read from the .elf file)
    //     initialized data (size & data read from the .elf file)
    //     code (read from the .elf file)
    //     g_base_address (offset read from the .elf file).

    // stacks by convention on arm64 and risc-v are 16-byte aligned. make sure to start aligned

    if ( memory_size & 0xf )
    {
        memory_size += 16;
        memory_size &= ~0xf;
    }

    uint64_t arg_data_offset = memory_size;
    memory_size += g_arg_data_commit;
    g_end_of_data = memory_size;
    g_brk_offset = memory_size;
    g_highwater_brk = memory_size;
    memory_size += g_brk_commit;

    g_bottom_of_stack = memory_size;
    memory_size += g_stack_commit;

    uint64_t top_of_aux = memory_size;
    memory_size = round_up( memory_size, (REG_TYPE) 4096 ); // mmap should hand out 4k-aligned pages
    g_mmap_offset = memory_size;
    memory_size += g_mmap_commit;

    memory.resize( memory_size );
    memset( memory.data(), 0, memory_size );

    g_mmap.initialize( g_base_address + g_mmap_offset, g_mmap_commit, memory.data() - g_base_address );

    // load the program into RAM

    uint64_t first_uninitialized_data = 0;

    for ( uint16_t ph = 0; ph < ehead.program_header_table_entries; ph++ )
    {
        size_t o = ehead.program_header_table + ( ph * ehead.program_header_table_size );
        ElfProgramHeader64 head = {0};
        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.program_header_table_size ), fp );
        head.swap_endianness();

        // head.type 1 == load. Other entries will overlap and even have physical addresses, but they are redundant

        if ( 0 != head.file_size && 0 != head.physical_address && 1 == head.type )
        {
            fseek( fp, (long) head.offset_in_image, SEEK_SET );
            read = fread( memory.data() + head.physical_address - g_base_address, 1, head.file_size, fp );
            if ( 0 == read )
                usage( "can't read image" );

            first_uninitialized_data = get_max( head.physical_address + head.file_size, first_uninitialized_data );

            tracer.Trace( "  read type %s: %llx bytes into physical address %llx - %llx then uninitialized to %llx \n", head.show_type(), head.file_size,
                          head.physical_address, head.physical_address + head.file_size - 1, head.physical_address + head.memory_size - 1 );
            tracer.TraceBinaryData( memory.data() + head.physical_address - g_base_address, get_min( (uint32_t) head.file_size, (uint32_t) 128 ), 4 );
        }
    }

    // write the command-line arguments into the vm memory in a place where _start can find them.
    // there's an array of pointers to the args followed by the arg strings at offset arg_data_offset.
    // Each argument is copied into buffer_args as its own NUL-terminated string, back to back, so an
    // argument that itself contains embedded spaces (e.g. a quoted "-e:FOO=bar -baz" value) can't be
    // mistaken for multiple arguments the way a space-joined-then-resplit string would.

    const uint32_t max_args = 40;
    REG_TYPE aargs[ max_args ]; // vm pointers to each arguments
    char * buffer_args = (char *) ( memory.data() + arg_data_offset );
    char * pargs = buffer_args;
    uint64_t written_argc = 0;

    strcpy( pargs, pimage );
    backslash_to_slash( pargs );
    {
        uint64_t offset = pargs - buffer_args;
        aargs[ written_argc ] = offset + g_base_address + arg_data_offset;
        tracer.Trace( "  argument %llu is '%s', at vm address %llx\n", written_argc, pargs, (uint64_t) offset + g_base_address + arg_data_offset );
        written_argc++;
        pargs += strlen( pargs ) + 1;
    }

    for ( int i = 0; i < app_argc && written_argc < max_args; i++ )
    {
        strcpy( pargs, app_argv[ i ] );

        uint64_t offset = pargs - buffer_args;
        aargs[ written_argc ] = offset + g_base_address + arg_data_offset;
        tracer.Trace( "  argument %llu is '%s', at vm address %llx\n", written_argc, pargs, (uint64_t) offset + g_base_address + arg_data_offset );

        written_argc++;
        pargs += strlen( pargs ) + 1;
    }

    size_t args_len = (size_t) ( pargs - buffer_args );

    REG_TYPE aenv[ max_args ]; // vm pointers to each environment variable
    REG_TYPE env_offset = args_len + 1;
    tracer.Trace( "env_offset: %x\n", env_offset );
    char * penv_data = (char *) ( buffer_args + env_offset );
    strcpy( penv_data, "OS=" );
    strcat( penv_data, APP_NAME );
    char * penv_cur = penv_data + 1 + strlen( penv_data );
    REG_TYPE app_env_count = 0;
    aenv[ app_env_count++ ] = (REG_TYPE) ( penv_data - (char *) memory.data() ) + g_base_address;
    tracer.Trace( "env_os_address %x\n", aenv[ 0 ] );

    if ( g_penvironment ) // semicolon-separated list of name=value pairs. names like PATH can have colon-separated values
    {
        tracer.Trace( "environment variable argument: '%s'\n", g_penvironment );
        char * pfrom = g_penvironment;
        while ( *pfrom )
        {
            tracer.Trace( "remaining env: %s\n", pfrom );
            char *psc = strchr( pfrom, ';' );
            if ( psc )
                *psc = 0;
            if ( !strchr( pfrom, '=' ) )
                usage( "environment variable is malformed; no equal sign" );
            strcpy( penv_cur, pfrom );
            size_t len = strlen( penv_cur );
            aenv[ app_env_count++ ] =  (REG_TYPE) ( penv_cur - (char *) memory.data() ) + g_base_address;
            penv_cur += len + 1;
            pfrom += len + ( psc ? 1 : 0 );
        }
    }

    // The local time zone is found by libc on Linux/MacOS, but not on Windows.
    // Workaround: set the TZ environment variable.

#ifdef _WIN32
    if ( g_addTimeZoneToEnv )
    {
        DYNAMIC_TIME_ZONE_INFORMATION tzi = {0};
        DWORD dw = GetDynamicTimeZoneInformation( &tzi );
        if ( TIME_ZONE_ID_INVALID != dw )
        {
            char acName[ 32 ] = {0};
            if ( TIME_ZONE_ID_STANDARD == dw )
                wcstombs( acName, tzi.StandardName, sizeof( acName ) );
            else if ( TIME_ZONE_ID_DAYLIGHT == dw )
                wcstombs( acName, tzi.DaylightName, sizeof( acName ) );
            else if ( TIME_ZONE_ID_UNKNOWN == dw )
                strcpy( acName, "local" );

            if ( 0 != acName[ 0 ] )
            {
                char * ptz_data = penv_cur;
                aenv[ app_env_count++ ] = (REG_TYPE) ( ptz_data - (char *) memory.data() ) + g_base_address;
                tracer.Trace( "env_tz_address %x\n", aenv[ app_env_count - 1 ] );
                strcpy( ptz_data, "TZ=" );

                // libc doesn't like spaces in spite of the doc saying it's OK:
                // https://ftp.gnu.org/old-gnu/Manuals/glibc-2.2.3/html_node/libc_431.html

                remove_spaces( acName );
                strcat( (char *) ptz_data, acName );

                if ( tzi.Bias >= 0 )
                    strcat( (char *) ptz_data, "+" );
                itoa( tzi.Bias / 60, (char *) ( ptz_data + strlen( ptz_data ) ), 10 );
                int minutes = abs( tzi.Bias % 60 );
                if ( 0 != minutes )
                {
                    strcat( ptz_data, ":" );
                    itoa( minutes, (char *) ( ptz_data + strlen( ptz_data ) ), 10 );
                }
                tracer.Trace( "ptz_data: '%s'\n", ptz_data );
                penv_cur += 1 + strlen( ptz_data );
            }
        }
    }
#endif //_WIN32

    char * execfn_string = resolve_execfn_path( pimage );
    backslash_to_slash( execfn_string );
    char * pexecfn_data = penv_cur;
    strcpy( pexecfn_data, execfn_string );
    REG_TYPE aexecfn = (REG_TYPE) ( pexecfn_data - (char *) memory.data() ) + g_base_address;
    penv_cur += strlen( pexecfn_data ) + 1;
    tracer.Trace( "execfn_string '%s', vm address %x\n", pexecfn_data, aexecfn );

    char * p_at_platform_data = penv_cur;
    strcpy( p_at_platform_data, AT_PLATFORM_VALUE );
    REG_TYPE p_at_platform = (REG_TYPE) ( p_at_platform_data - (char *) memory.data() ) + g_base_address;
    penv_cur += strlen( p_at_platform_data ) + 1;
    tracer.Trace( "at_platform '%s', vm address %x\n", p_at_platform_data, p_at_platform );

    tracer.Trace( "args_len %d, penv_data %p\n", args_len, penv_data );
    tracer.TraceBinaryData( (uint8_t *) ( memory.data() + arg_data_offset ), g_arg_data_commit + 0x20, 4 ); // +20 to inspect for bugs

    // put the Linux startup info at the top of the stack. this consists of (from high to low):
    //   two 8-byte random numbers used for stack and pointer guards
    //   optional filler to make sure alignment of all startup info is 16 bytes
    //   AT_NULL aux record
    //   AT_RANDOM aux record -- point to the 2 random 8-byte numbers above
    //   AT_PAGESZ aux record -- golang runtime fails if it can't find the page size here
    //   0 environment termination
    //   0..n environment string pointers
    //   0 argv termination
    //   1..n argv string pointers
    //   argc  <<<==== sp should point here when the entrypoint (likely _start) is invoked

    uint64_t * pstack = (uint64_t *) ( memory.data() + top_of_aux );

    // Byte data must not depend on the host's integer byte order.
    static const uint8_t random_data[16] = { 8, 7, 6, 5, 4, 3, 2, 1, 8, 7, 6, 5, 4, 3, 2, 1 };
    pstack -= sizeof( random_data ) / sizeof( *pstack );
    memcpy( pstack, random_data, sizeof( random_data ) );
    uint64_t prandom = g_base_address + top_of_aux - 16;

    // ensure that after all of this the stack is 16-byte aligned

    if ( 0 == ( 1 & ( written_argc + app_env_count ) ) )
        pstack--;

    pstack -= 2; // the AT_NULL record will be here since memory is initialized to 0

    pstack -= 20; // for 10 aux records
    AuxProcessStart * paux = (AuxProcessStart *) pstack;
    size_t irec = 0;
    paux[irec].a_type = 25; // AT_RANDOM
    paux[irec].a_un.a_val = prandom;
    paux[irec++].swap_endianness();
    paux[irec].a_type = 6; // AT_PAGESZ
    paux[irec].a_un.a_val = 4096;
    paux[irec++].swap_endianness();
    paux[irec].a_type = 16; // AT_HWCAP
    paux[irec].a_un.a_val = 0xa01; // ARM64 bits for fp(0), atomics(8), cpuid(11)
    paux[irec++].swap_endianness();
    paux[irec].a_type = 26; // AT_HWCAP2
    paux[irec].a_un.a_val = 0;
    paux[irec++].swap_endianness();
    paux[irec].a_type = 11; // AT_UID
    paux[irec].a_un.a_val = 0x2061696C; // Lia
    paux[irec++].swap_endianness();
    paux[irec].a_type = 12; // AT_EUID;
    paux[irec].a_un.a_val = 0x696A6559; // Yeji
    paux[irec++].swap_endianness();
    paux[irec].a_type = 13; // AT_GID
    paux[irec].a_un.a_val = 0x65616863; // Chae
    paux[irec++].swap_endianness();
    paux[irec].a_type = 14; // AT_EGID
    paux[irec].a_un.a_val = 0x6E696873; // Shin (Ryujin and Yuna)
    paux[irec++].swap_endianness();
    paux[irec].a_type = 31; // AT_EXECFN
    paux[irec].a_un.a_val = aexecfn;
    paux[irec++].swap_endianness();
    paux[irec].a_type = 15; // AT_PLATFORM
    paux[irec].a_un.a_val = p_at_platform;
    paux[irec++].swap_endianness();

    pstack--; // end of environment data is 0

    for ( int ienv = (int) app_env_count - 1; ienv >= 0; ienv-- )
    {
        pstack--;
        *pstack = swap_endian64( aenv[ ienv ] );
        tracer.Trace( "environment[ %d ] = %#llx\n", ienv, aenv[ ienv ] );
    }

    pstack--; // the last argv is 0 to indicate the end

    for ( int iarg = (int) written_argc - 1; iarg >= 0; iarg-- )
    {
        pstack--;
        *pstack = swap_endian64( aargs[ iarg ] );
    }

    pstack--;
    *pstack = swap_endian64( written_argc );

    g_top_of_stack = (uint64_t) ( ( (uint8_t *) pstack - memory.data() ) + g_base_address );
    uint64_t aux_data_size = top_of_aux - (uint64_t) ( (uint8_t *) pstack - memory.data() );
    tracer.Trace( "stack at start (beginning with argc) -- %llu bytes at address %p:\n", aux_data_size, pstack );
    tracer.TraceBinaryData( (uint8_t *) pstack, (uint32_t) aux_data_size, 2 );

    tracer.Trace( "memory map from highest to lowest addresses:\n" );
    tracer.Trace( "  first byte beyond allocated memory:                 %llx\n", g_base_address + memory_size );
    tracer.Trace( "  <mmap arena>                                        (%lld = %llx bytes)\n", g_mmap_commit, g_mmap_commit );
    tracer.Trace( "  mmap start adddress:                                %llx\n", g_base_address + g_mmap_offset );
    tracer.Trace( "  <align to 4k-page for mmap allocations>\n" );
    tracer.Trace( "  start of aux data:                                  %llx\n", g_top_of_stack + aux_data_size );
    tracer.Trace( "  <random, alignment, aux recs, env, argv>            (%lld == %llx bytes)\n", aux_data_size, aux_data_size );
    tracer.Trace( "  initial stack pointer g_top_of_stack:               %llx\n", g_top_of_stack );
    uint64_t stack_bytes = g_stack_commit - aux_data_size;
    tracer.Trace( "  <stack>                                             (%lld == %llx bytes)\n", stack_bytes, stack_bytes );
    tracer.Trace( "  last byte stack can use (g_bottom_of_stack):        %llx\n", g_base_address + g_bottom_of_stack );
    tracer.Trace( "  <unallocated space between brk and the stack>       (%lld == %llx bytes)\n", g_brk_commit, g_brk_commit );
    tracer.Trace( "  end_of_data / current brk:                          %llx\n", g_base_address + g_end_of_data );
    uint64_t argv_bytes = g_end_of_data - arg_data_offset;
    tracer.Trace( "  <argv data, pointed to by argv array above>         (%lld == %llx bytes)\n", argv_bytes, argv_bytes );
    tracer.Trace( "  start of argv data:                                 %llx\n", g_base_address + arg_data_offset );
    uint64_t uninitialized_bytes = g_base_address + arg_data_offset - first_uninitialized_data;
    tracer.Trace( "  <uninitialized data per the .elf file>              (%lld == %llx bytes)\n", uninitialized_bytes, uninitialized_bytes );
    tracer.Trace( "  first byte of uninitialized data:                   %llx\n", first_uninitialized_data );
    tracer.Trace( "  <initialized data from the .elf file>\n" );
    tracer.Trace( "  <code from the .elf file>\n" );
    tracer.Trace( "  initial pc execution_addess:                        %llx\n", g_execution_address );
    tracer.Trace( "  <code per the .elf file>\n" );
    tracer.Trace( "  start of the address space per the .elf file:       %llx\n", g_base_address );

    tracer.Trace( "vm memory first byte beyond:     %p\n", memory.data() + memory_size );
    tracer.Trace( "vm memory start:                 %p\n", memory.data() );
    tracer.Trace( "memory_size:                     %#llx == %lld\n", memory_size, memory_size );
    tracer.Trace( "risc-v compressed instructions:  %s\n", g_compressed_rvc ? "yes" : "no" );

#endif //M68

    return true;
} //load_image

static void elf_info32( FILE * fp, bool verbose )
{
    ElfHeader32 ehead = {0};
    fseek( fp, (long) 0, SEEK_SET );
    size_t read = fread( &ehead, 1, sizeof ehead, fp );

    if ( 0x464c457f != ehead.magic && 0x7f454c46 != ehead.magic )
    {
        printf( "image file's magic header is invalid: %x\n", ehead.magic );
        return;
    }

    bool big_endian = ( 2 == ehead.endianness );
    printf( "image is %s endian\n", big_endian ? "big" : "little" );

    ehead.swap_endianness();
    if ( ELF_MACHINE_ISA != ehead.machine )
        printf( "image machine ISA isn't a match for %s; continuing anyway. machine type is %x\n", APP_NAME, ehead.machine );

    printf( "header fields:\n" );
    printf( "  bit_width: %u\n", ehead.bit_width );
    printf( "  type: %u\n", ehead.type );
    printf( "  entry address: %#x\n", ehead.entry_point );
    printf( "  program entries: %u\n", ehead.program_header_table_entries );
    printf( "  program header entry size: %u\n", ehead.program_header_table_size );
    printf( "  program offset: %u == %x\n", ehead.program_header_table, ehead.program_header_table );
    printf( "  section entries: %u\n", ehead.section_header_table_entries );
    printf( "  section header entry size: %u\n", ehead.section_header_table_size );
    printf( "  section offset: %u == %#x\n", ehead.section_header_table, ehead.section_header_table );
    printf( "  flags: %#x\n", ehead.flags );

    g_execution_address = ehead.entry_point;
    REG_TYPE memory_size = 0;

    printf( "program headers:\n" );
    printf( "   # Type       Offset   VirtAddr PhysAddr FileSize MemSize  Alignment Flags\n" );

    for ( uint16_t ph = 0; ph < ehead.program_header_table_entries; ph++ )
    {
        size_t o = ehead.program_header_table + ( ph * ehead.program_header_table_size );
        ElfProgramHeader32 head = {0};

        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.program_header_table_size ), fp );
        if ( 0 == read )
            usage( "can't read program header" );

        head.swap_endianness();

        printf( "  %2u", ph );
        printf( " %-10s", head.show_type() );
        printf( " %08x", head.offset_in_image );
        printf( " %08x", head.virtual_address );
        printf( " %08x", head.physical_address );
        printf( " %08x", head.file_size );
        printf( " %08x", head.memory_size );
        printf( " %08x", head.alignment );
        printf( "  %s\n", head.show_flags() );

        REG_TYPE just_past = head.physical_address + head.memory_size;
        if ( just_past > memory_size )
            memory_size = just_past;

        if ( 0 != head.physical_address )
        {
            if ( ( 0 == g_base_address ) || ( g_base_address > head.physical_address ) )
                g_base_address = head.physical_address;
        }
    }

    memory_size -= g_base_address;

    // first load the string tables

    vector<char> string_table;
    vector<char> shstr_table;

    for ( uint16_t sh = 0; sh < ehead.section_header_table_entries; sh++ )
    {
        size_t o = ehead.section_header_table + ( sh * ehead.section_header_table_size );
        ElfSectionHeader32 head = {0};

        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.section_header_table_size ), fp );
        if ( 0 == read )
            usage( "can't read section header" );

        head.swap_endianness();

        if ( 3 == head.type )
        {
            if ( sh != ehead.section_with_section_names )
            {
                string_table.resize( head.size );
                fseek( fp, (long) head.offset, SEEK_SET );
                read = fread( string_table.data(), 1, head.size, fp );
                if ( 0 == read )
                    usage( "can't read string table\n" );
                string_table.push_back( 0 );
            }
            else
            {
                shstr_table.resize( head.size );
                fseek( fp, (long) head.offset, SEEK_SET );
                read = fread( shstr_table.data(), 1, head.size, fp );
                if ( 0 == read )
                    usage( "can't read shstr table\n" );
                shstr_table.push_back( 0 );
            }
        }
    }

    printf( "section headers:\n" );
    printf( "   # Name                 Type                             Address  Offset   Size     Flags\n" );

    for ( uint16_t sh = 0; sh < ehead.section_header_table_entries; sh++ )
    {
        size_t o = ehead.section_header_table + ( sh * ehead.section_header_table_size );
        //printf( "section header %u at offset %u == %x\n", sh, (unsigned) o, (unsigned) o );

        ElfSectionHeader32 head = {0};

        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.section_header_table_size ), fp );
        if ( 0 == read )
            usage( "can't read section header" );

        head.swap_endianness();

        printf( "  %2u", sh );
        printf( " %-20s", elf_string( shstr_table, head.name_offset ) );
        printf( " %-32s", head.show_type() );
        printf( " %08x", head.address );
        printf( " %08x", head.offset );
        printf( " %08x", head.size );
        printf( " %#x / %s\n", head.flags, head.show_flags() );

        if ( 2 == head.type ) // symbol table
        {
            vector<ElfSymbol32> symbols;
            symbols.resize( head.size / sizeof( ElfSymbol32 ) );
            fseek( fp, (long) head.offset, SEEK_SET );
            read = fread( symbols.data(), 1, head.size, fp );
            if ( 0 == read )
                usage( "can't read symbol table" );

            if ( verbose )
            {
                size_t count = head.size / sizeof( ElfSymbol32 );
                printf( "  symbols:\n" );
                for ( size_t sym = 0; sym < symbols.size(); sym++ )
                {
                    printf( "    symbol # %zd\n", sym );
                    ElfSymbol32 & sym_entry = symbols[ sym ];
                    sym_entry.swap_endianness();

                    printf( "     name:  %x == %s\n",   sym_entry.name, ( 0 == sym_entry.name ) ? "" : elf_string( string_table, sym_entry.name ) );
                    printf( "     info:  %x == %s\n",   sym_entry.info, sym_entry.show_info() );
                    printf( "     other: %x == %s\n",   sym_entry.other, sym_entry.show_other() );
                    printf( "     shndx: %x\n",   sym_entry.shndx );
                    printf( "     value: %x\n", sym_entry.value );
                    printf( "     size:  %u\n", sym_entry.size );
                }
            }
        }
        else if ( 7 == head.type && 0 != head.size && verbose ) // notes
        {
            vector<uint8_t> notes( head.size );
            fseek( fp, (long) head.offset, SEEK_SET );
            read = fread( notes.data(), 1, head.size, fp );
            if ( 0 == read )
                usage( "can't read notes\n" );
            tracer.PrintBinaryData( notes.data(), (uint32_t) head.size, 4 );
        }
    }

    printf( "global info\n" );
    printf( "  flags: %#08x\n", ehead.flags );

    printf( "  vm g_base_address %" PRIx64 "\n", (uint64_t) g_base_address );
    printf( "  memory_size: %" PRIx64 "\n", (uint64_t) memory_size );
    printf( "  g_stack_commit: %" PRIx64 "\n", (uint64_t) g_stack_commit );
    printf( "  g_execution_address %" PRIx64 "\n", (uint64_t) g_execution_address );
} //elf_info32

static void elf_info( const char * pimage, bool verbose )
{
    ElfHeader64 ehead = {0};

    FILE * fp = fopen( pimage, "rb" );
    if ( !fp )
        usage( "can't open image file" );

    CFile file( fp );
    size_t read = fread( &ehead, 1, sizeof ehead, fp );
    if ( 0 == read )
    {
        printf( "image file is invalid; can't read data\n" );
        return;
    }

    if ( 1 == ehead.bit_width )
    {
        elf_info32( fp, verbose );
        return;
    }

#ifndef M68

    if ( 0x464c457f != ehead.magic && 0x7f454c46 != ehead.magic )
    {
        printf( "image file's magic header is invalid: %x\n", ehead.magic );
        return;
    }

    if ( 1 != ehead.endianness )
    {
        printf( "expected a little-endian image\n" );
        return;
    }

    ehead.swap_endianness();

    printf( "machine isa: %#x\n", ehead.machine );

    if ( ELF_MACHINE_ISA != ehead.machine )
        printf( "image machine ISA isn't a match for %s; continuing anyway. machine type is %x\n", APP_NAME, ehead.machine );

    printf( "header fields:\n" );
    printf( "  bit_width: %u\n", ehead.bit_width );
    printf( "  type: %u\n", ehead.type );
    printf( "  entry address: %" PRIx64 "\n", ehead.entry_point );
    printf( "  program entries: %u\n", ehead.program_header_table_entries );
    printf( "  program header entry size: %u\n", ehead.program_header_table_size );
    printf( "  program offset: %" PRIu64 " == %" PRIx64 "\n", ehead.program_header_table, ehead.program_header_table );
    printf( "  section entries: %u\n", ehead.section_header_table_entries );
    printf( "  section header entry size: %u\n", ehead.section_header_table_size );
    printf( "  section offset: %" PRIu64 " == %" PRIx64 "\n", ehead.section_header_table, ehead.section_header_table );
    printf( "  flags: %x\n", ehead.flags );

    g_execution_address = (REG_TYPE) ehead.entry_point;
    g_compressed_rvc = 0 != ( ehead.flags & 1 ); // 2-byte compressed RVC instructions, not 4-byte default risc-v instructions
    REG_TYPE memory_size = 0;

    printf( "program headers:\n" );
    printf( "   # Type       Offset   VirtAddr PhysAddr FileSize MemSize  Alignment Flags\n" );

    for ( uint16_t ph = 0; ph < ehead.program_header_table_entries; ph++ )
    {
        size_t o = ehead.program_header_table + ( ph * ehead.program_header_table_size );
        ElfProgramHeader64 head = {0};

        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.program_header_table_size ), fp );
        if ( 0 == read )
            usage( "can't read program header" );

        head.swap_endianness();

        printf( "  %2u", ph );
        printf( " %-10s", head.show_type() );
        printf( " %08" PRIx64, head.offset_in_image );
        printf( " %08" PRIx64, head.virtual_address );
        printf( " %08" PRIx64, head.physical_address );
        printf( " %08" PRIx64, head.file_size );
        printf( " %08" PRIx64, head.memory_size );
        printf( " %08" PRIx64, head.alignment );
        printf( "  %s\n", head.show_flags() );

        uint64_t just_past = head.physical_address + head.memory_size;
        if ( just_past > memory_size )
            memory_size = (REG_TYPE) just_past;

        if ( 0 != head.physical_address )
        {
            if ( ( 0 == g_base_address ) || ( g_base_address > head.physical_address ) )
                g_base_address = (REG_TYPE) head.physical_address;
        }
    }

    memory_size -= g_base_address;

    // first load the string tables

    vector<char> string_table;
    vector<char> shstr_table;

    for ( uint16_t sh = 0; sh < ehead.section_header_table_entries; sh++ )
    {
        size_t o = ehead.section_header_table + ( sh * ehead.section_header_table_size );
        ElfSectionHeader64 head = {0};

        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.section_header_table_size ), fp );
        if ( 0 == read )
            usage( "can't read section header" );

        head.swap_endianness();
        if ( 3 == head.type )
        {
            if ( sh != ehead.section_with_section_names )
            {
                string_table.resize( head.size );
                fseek( fp, (long) head.offset, SEEK_SET );
                read = fread( string_table.data(), 1, head.size, fp );
                if ( 0 == read )
                    usage( "can't read string table\n" );
                string_table.push_back( 0 );
            }
            else
            {
                shstr_table.resize( head.size );
                fseek( fp, (long) head.offset, SEEK_SET );
                read = fread( shstr_table.data(), 1, head.size, fp );
                if ( 0 == read )
                    usage( "can't read shstr table\n" );
                shstr_table.push_back( 0 );
            }
        }
    }

    printf( "section headers:\n" );
    printf( "   # Name                 Type                             Address  Offset   Size     Flags\n" );

    for ( uint16_t sh = 0; sh < ehead.section_header_table_entries; sh++ )
    {
        size_t o = ehead.section_header_table + ( sh * ehead.section_header_table_size );
        //printf( "section header %u at offset %zu == %zx\n", sh, o, o );

        ElfSectionHeader64 head = {0};

        fseek( fp, (long) o, SEEK_SET );
        read = fread( &head, 1, get_min( sizeof( head ), (size_t) ehead.section_header_table_size ), fp );
        if ( 0 == read )
            usage( "can't read section header" );

        head.swap_endianness();
        printf( "  %2u", sh );
        printf( " %-20s", elf_string( shstr_table, head.name_offset ) );
        printf( " %-32s", head.show_type() );
        printf( " %08" PRIx64, head.address );
        printf( " %08" PRIx64, head.offset );
        printf( " %08" PRIx64, head.size );
        printf( " %#" PRIx64 " / %s\n", head.flags, head.show_flags() );

        if ( 2 == head.type ) // symbol table
        {
            vector<ElfSymbol64> symbols;
            symbols.resize( head.size / sizeof( ElfSymbol64 ) );
            fseek( fp, (long) head.offset, SEEK_SET );
            read = fread( symbols.data(), 1, head.size, fp );
            if ( 0 == read )
                usage( "can't read symbol table" );

            if ( verbose )
            {
                size_t count = head.size / sizeof( ElfSymbol64 );
                printf( "  symbols:\n" );
                for ( size_t sym = 0; sym < symbols.size(); sym++ )
                {
                    printf( "    symbol # %zd\n", sym );
                    ElfSymbol64 & sym_entry = symbols[ sym ];

                    printf( "     name:  %x == %s\n",   sym_entry.name, ( 0 == sym_entry.name ) ? "" : elf_string( string_table, sym_entry.name ) );
                    printf( "     info:  %x == %s\n",   sym_entry.info, sym_entry.show_info() );
                    printf( "     other: %x == %s\n",   sym_entry.other, sym_entry.show_other() );
                    printf( "     shndx: %x\n",   sym_entry.shndx );
                    printf( "     value: %" PRIx64 "\n", sym_entry.value );
                    printf( "     size:  %" PRIu64 "\n", sym_entry.size );
                }
            }
        }
        else if ( 7 == head.type && 0 != head.size && verbose ) // notes
        {
            vector<uint8_t> notes( head.size );
            fseek( fp, (long) head.offset, SEEK_SET );
            read = fread( notes.data(), 1, head.size, fp );
            if ( 0 == read )
                usage( "can't read notes\n" );
            tracer.PrintBinaryData( notes.data(), (uint32_t) head.size, 4 );
        }
    }

    if ( 0 == g_base_address )
        printf( "base address of elf image is zero; physical address required for the emulator\n" );

    printf( "global info\n" );
    printf( "  flags: %#08x\n", ehead.flags );
    printf( "    contains 2-byte compressed RVC instructions: %s\n", g_compressed_rvc ? "yes" : "no" );
    printf( "    contains 4-byte float instructions: %s\n", ( ehead.flags & 2 ) ? "yes" : "no" );
    printf( "    contains 8-byte double instructions: %s\n", ( ehead.flags & 4 ) ? "yes" : "no" );
    printf( "    RV TSO memory consistency: %s\n", ( ehead.flags & 0x10 ) ? "yes" : "no" );
    printf( "    contains non-standard extensions: %s\n", ( ehead.flags & 0xff000000 ) ? "yes" : "no" );

    printf( "  vm g_base_address %" PRIx64 "\n", (uint64_t) g_base_address );
    printf( "  memory_size: %" PRIx64 "\n", (uint64_t) memory_size );
    printf( "  g_stack_commit: %" PRIx64 "\n", (uint64_t) g_stack_commit );
    printf( "  g_execution_address %" PRIx64 "\n", (uint64_t) g_execution_address );
#endif
} //elf_info

int main( int argc, char * argv[] )
{
    try
    {
        bool trace = false;
        char * pcApp = 0;
        bool showPerformance = false;
        bool traceInstructions = false;
        bool elfInfo = false;
        bool verboseElfInfo = false;
        bool generateRVCTable = false;
        static char * appArgv[ 40 ]; // pointers to the original argv strings, boundaries preserved (an arg may itself contain spaces)
        int appArgc = 0;
        static char acApp[1024] = {0};

        setlocale( LC_CTYPE, "en_US.UTF-8" );            // these are needed for printf of utf-8 to work
        setlocale( LC_COLLATE, "en_US.UTF-8" );

        for ( int i = 1; i < argc; i++ )
        {
            char *parg = argv[i];
            char c = *parg;

            if ( ( 0 == pcApp ) && ( '-' == c
#if defined( WATCOMDOS ) || defined( _WIN32 )
                || '/' == c
#endif
               ) )
            {
                char ca = (char) tolower( parg[1] );

                if ( 'e' == ca )
                {
                    if ( ':' != parg[2] || 0 == parg[3] )
                        usage( "the -e argument requires a value" );
                    g_penvironment = parg + 3;
                }
                else if ( 't' == ca )
                    trace = true;
                else if ( 'i' == ca )
                    traceInstructions = true;
#ifdef RVOS
                else if ( 'g' == ca )
                    generateRVCTable = true;
#endif
                else if ( 'h' == ca )
                {
                    if ( ':' != parg[2] )
                        usage( "the -h argument requires a value" );

                    REG_TYPE heap = (REG_TYPE) strtoull( parg + 3 , 0, 10 );
                    if ( heap > 1024 ) // limit to a gig
                        usage( "invalid heap size specified" );

                    g_brk_commit = heap * 1024 * 1024;
                }
#ifdef _WIN32
                else if ( 'l' == ca )
                    g_addCRBeforeLF = false;
#endif
                else if ( 'm' == ca )
                {
                    if ( ':' != parg[2] )
                        usage( "the -m argument requires a value" );

                    REG_TYPE mmap_space = (REG_TYPE) strtoull( parg + 3 , 0, 10 );
                    if ( mmap_space > 1024 ) // limit to a gig
                        usage( "invalid mmap size specified" );

                    g_mmap_commit = mmap_space * 1024 * 1024;
                }
                else if ( 'n' == ca )
                    elfInfo = true;
                else if ( 'p' == ca )
                    showPerformance = true;
                else if ( 's' == ca )
                {
                    if ( ':' != parg[2] )
                        usage( "the -m argument requires a value" );

                    REG_TYPE stack_space = (REG_TYPE) strtoull( parg + 3 , 0, 10 );
                    if ( stack_space > 1024 ) // limit to a meg
                        usage( "invalid stack size specified" );

                    g_stack_commit = stack_space * 1024;
                }
                else if ( 'v' == ca )
                    verboseElfInfo = true;
                else if ( 'z' == ca )
                    g_addTimeZoneToEnv = false;
                else
                    usage( "invalid argument specified" );
            }
            else
            {
                if ( 0 == pcApp )
                    pcApp = parg;
                else if ( appArgc < _countof( appArgv ) )
                    appArgv[ appArgc++ ] = parg;
            }
        }

        tracer.Enable( trace, PREFIX_L( LOGFILE_NAME ), true );
        tracer.SetQuiet( true );
        tracer.Trace( "host is little endian: %d, emulated cpu is little endian: %d\n", HOST_IS_LITTLE_ENDIAN, CPU_IS_LITTLE_ENDIAN );

        initialize_local_kernel_termios( & g_termios, isatty( 0 ) ? 0 : ( isatty( 1 ) ? 1 : 2 ) );
        g_consoleConfig.EstablishConsoleOutput( 0, 0, true );

#ifdef RVOS
        if ( generateRVCTable )
        {
            bool ok = RiscV::generate_rvc_table( "rvctable.txt" );
            if ( ok )
                printf( "rvctable.txt successfully created\n" );
            else
                printf( "unable to create rvctable.txt\n" );

            g_consoleConfig.RestoreConsole( false );
            return 0;
        }
#endif

        if ( 0 == pcApp )
        {
            usage( "no executable specified\n" );
            assume_false;
        }

        init_guest_limits();
        strcpy( acApp, pcApp );
        bool appExists = file_exists( acApp );
        if ( !appExists )
        {
            if ( !ends_with( acApp, ".elf" ) )
            {
                strcat( acApp, ".elf" );
                appExists = file_exists( acApp );
            }
        }

#ifdef M68
        if ( !appExists )
        {
            strcpy( acApp, pcApp );
            if ( !ends_with( acApp, ".elf" ) && !ends_with( acApp, ".68K" ) )
            {
                strcat( acApp, ".68K" );
                appExists = file_exists( acApp );
            }
        }

        if ( !appExists )
        {
            strcpy( acApp, pcApp );
            if ( !ends_with( acApp, ".elf" ) && !ends_with( acApp, ".REL" ) )
            {
                strcat( acApp, ".REL" );
                appExists = file_exists( acApp );
            }
        }
#endif //M68

        if ( !appExists )
            usage( "input executable file not found" );

        if ( elfInfo )
        {
            elf_info( acApp, verboseElfInfo );
            g_consoleConfig.RestoreConsole( false );
            return 0;
        }

        bool ok = load_image( acApp, appArgv, appArgc );
        if ( ok )
        {
            unique_ptr<CPUClass> cpu( new CPUClass( memory, g_base_address, g_execution_address, g_stack_commit, g_top_of_stack ) );

#if defined( SPARCOS )
            cpu->Sparc_wim() = 2; // wim bit 1 is turned on. The OS owns management of WIM. By default on reset it's set to 0xffffffff
#elif defined( X32OS )
            cpu->Mode32( true ); // flip the cpu into 32-bit mode from 64-bit mode
#endif

            cpu->trace_instructions( traceInstructions );
            high_resolution_clock::time_point tStart = high_resolution_clock::now();

            #ifdef _WIN32
                g_tAppStart = tStart;
            #endif

            uint64_t instructions = cpu->run();

            char ac[ 100 ];
            if ( showPerformance )
            {
                high_resolution_clock::time_point tDone = high_resolution_clock::now();
                int64_t totalTime = duration_cast<std::chrono::milliseconds>( tDone - tStart ).count();

                printf( "elapsed milliseconds:  %15s\n", CDJLTrace::RenderNumberWithCommas( totalTime, ac ) );
                printf( "instructions:          %15s\n", CDJLTrace::RenderNumberWithCommas( instructions, ac ) );
                if ( 0 != totalTime )
                    printf( "effective clock rate:  %15s\n", CDJLTrace::RenderNumberWithCommas( instructions / totalTime, ac ) );
                printf( "app exit code:         %15d\n", g_exit_code );
            }

            tracer.Trace( "highwater brk heap:  %15s\n", CDJLTrace::RenderNumberWithCommas( g_highwater_brk - g_end_of_data, ac ) );
            g_mmap.trace_allocations();
            tracer.Trace( "highwater mmap heap: %15s\n", CDJLTrace::RenderNumberWithCommas( g_mmap.peak_usage(), ac ) );
            tracer.Trace( "app exit code: %d\n", g_exit_code );
        }
    }
    catch ( bad_alloc & e )
    {
        printf( "caught exception bad_alloc -- out of RAM. If in RVOS/ARMOS/M68/SPARCOS/X64OS/X32OS use -h or -m to add RAM. %s\n", e.what() );
    }
    catch ( exception & e )
    {
        printf( "caught a standard execption: %s\n", e.what() );
    }
    catch( ... )
    {
        printf( "caught a generic exception\n" );
    }

    g_consoleConfig.RestoreConsole( false );
    tracer.Shutdown();
    return g_exit_code;
} //main
