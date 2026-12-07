#pragma once

// for linux syscalls, various structures are different per platform.
//   in emulator syscall implementations when parsing input and responding, use structs based on the emulator e.g. X64OS, RVOS, etc.
//   in code that's invoking the C runtime use structs for that C runtime, not from this header file or any form of syscall structs.
//   in code that's invoking a syscall (e.g. in a C runtime implementation) use structs based on the build platform e.g. __amd64__, __riscv__, etc.

#ifdef PATH_MAX
#define EMULATOR_MAX_PATH PATH_MAX            // 4096 on modern linux
#else
#define EMULATOR_MAX_PATH 4096                // the emulator only supports paths and filenames up to this length across all platforms
#endif

#define EMULATOR_AT_SYMLINK_NOFOLLOW 0x100    // just macOS is different with 0x20
#define EMULATOR_AT_SYMLINK_FOLLOW 0x400      // just macOS is different with 0x40
#define EMULATOR_AT_REMOVEDIR 0x200           // this is 8 for newlib and 0x80 for macOS

// some of these are just handy additions for the emulator. Some are ancient linux syscalls modern systems don't implement

#define emulator_sys_rand               0x2000
#define emulator_sys_print_double       0x2001
#define emulator_sys_trace_instructions 0x2002
#define emulator_sys_exit               0x2003
#define emulator_sys_print_text         0x2004
#define emulator_sys_get_datetime       0x2005
#define emulator_sys_print_int64        0x2006
#define emulator_sys_print_char         0x2007
#define emulator_sys__llseek            0x2008
#define emulator_sys_readlink           0x2009
#define emulator_sys_getdents           0x200a
#define emulator_sys_access             0x200b
#define emulator_sys_x32_x64_arch_prctl 0x200c // only exists on x32 + x64 as syscall 384 + 158
#define emulator_sys_rename             0x200d // exists on x64 but isn't used on most others
#define emulator_sys_time               0x200e // exists on x64 but isn't used on most others
#define emulator_sys_poll               0x200f // "
#define emulator_sys_set_thread_area    0x2010 // exists for x32 and some other platforms
#define emulator_sys_get_thread_area    0x2011 // exists for x32 and some other platforms
#define emulator_sys_ugetrlimit         0x2012 // exists for x32 and some other platforms
#define emulator_sys_stat64             0x2013 // exists for x32, used by open watcom, not gnu
#define emulator_sys__newselect         0x2014 // exists on x86 as 142 and sparcv8 as 230
#define emulator_sys_pipe               0x2015 // exists for x86 and older ISAs
#define emulator_sys_fork               0x2016 // exists for x86 and older ISAs. Newer ISAs use sys_clone
#define emulator_sys_signal             0x2017 // exists for x86 and older ISAs
#define emulator_sys_mmap2              0x2018 // exists for x86. like mmap except offset is in 4k pages, not bytes and all 6 registers are used
#define emulator_sys_fstat64            0x2019 // exists for x86, used by fpc
#define emulator_sys_chmod              0x2020 // exists for x86, used by fpc after creating a .sh file
#define emulator_sys_waitpid            0x2021 // exists for x86, used by fpc after forking ld
#define emulator_sys_lstat64            0x2023 // exists for x32, used by fpc, not gnu

// Linux syscall numbers differ by ISA. InSAne. These are RISC and ARM64, which are the same!
// Note that there are differences between these two sets. which is correct?
// https://marcin.juszkiewicz.com.pl/download/tables/syscalls.html
// https://github.com/westerndigitalcorporation/RISC-V-Linux/blob/master/linux/arch/s390/kernel/syscalls/syscall.tbl
// https://blog.xhyeax.com/2022/04/28/arm64-syscall-table/
// https://syscalls.mebeim.net/?table=arm64/64/aarch64/latest
// https://gpages.juszkiewicz.com.pl/syscalls-table/syscalls.html        <<<<<<<------------ this one is best

#define SYS_getcwd 17
#define SYS_fcntl 25
#define SYS_ioctl 29
#define SYS_mkdirat 34
#define SYS_unlinkat 35
#define SYS_renameat 38
#define SYS_faccessat 48
#define SYS_chdir 49
#define SYS_openat 56
#define SYS_close 57
#define SYS_pipe2 59
#define SYS_getdents64 61
#define SYS_lseek 62
#define SYS_read 63
#define SYS_write 64
#define SYS_writev 66
#define SYS_pselect6 72   // or sigsuspend?
#define SYS_ppoll_time32 73
#define SYS_readlinkat 78
#define SYS_newfstatat 79
#define SYS_newfstat 80
#define SYS_fsync 82
#define SYS_fdatasync 83
#define SYS_rmdir 84 // for AMD64, not RISC-V64 or Arm64
#define SYS_exit 93
#define SYS_exit_group 94
#define SYS_set_tid_address 96
#define SYS_futex 98
#define SYS_set_robust_list 99
#define SYS_nanosleep 101
#define SYS_clock_gettime 113
#define SYS_clock_nanosleep 115
#define SYS_sched_setaffinity 122
#define SYS_sched_getaffinity 123
#define SYS_sched_yield 124
#define SYS_tgkill 131
#define SYS_signalstack 132
#define SYS_sigaction 134
#define SYS_rt_sigprocmask 135
#define SYS_times 153
#define SYS_uname 160
#define SYS_getrlimit 163
#define SYS_getrusage 165
#define SYS_prctl 167
#define SYS_gettimeofday 169
#define SYS_getpid 172
#define SYS_getuid 174
#define SYS_geteuid 175
#define SYS_getgid 176
#define SYS_getegid 177
#define SYS_gettid 178
#define SYS_sysinfo 179
#define SYS_execve 211
#define SYS_brk 214
#define SYS_munmap 215
#define SYS_mremap 216
#define SYS_clone 220
#define SYS_mmap 222
#define SYS_mprotect 226
#define SYS_madvise 233
#define SYS_riscv_hwprobe 258
#define SYS_riscv_flush_icache 259 // not in docs; may be riscv only
#define SYS_wait4 260
#define SYS_prlimit64 261
#define SYS_renameat2 276
#define SYS_getrandom 278
#define SYS_statx 291
#define SYS_rseq 293
#define SYS_clock_gettime64 403
#define SYS_clone3 435 // takes a struct clone_args* + size instead of clone's raw register args; same number across x64/arm64/riscv64

// open apparently undefined for riscv? the old RISC-V64 g++ compiler/runtime uses these syscalls

#define SYS_open 1024
#define SYS_link 1025
#define SYS_unlink 1026
#define SYS_mkdir 1030
#define SYS_stat 1038
#define SYS_lstat 1039
#define SYS_time 1062

// structs passed to syscalls.

extern uint64_t swap_endian64( uint64_t x );
extern uint32_t swap_endian32( uint32_t x );
extern uint16_t swap_endian16( uint16_t x );

struct linux_timeval
{
    uint64_t tv_sec;       // time_t
    uint64_t tv_usec;      // suseconds_t
};

#pragma pack( push, 1 )
struct linux_timeval32
{
    uint64_t tv_sec;       // time_t
    uint32_t tv_usec;
};
#pragma pack(pop)

struct winsize_syscall
{
    uint16_t ws_row;    /* rows, in characters */
    uint16_t ws_col;    /* columns, in characters */
    uint16_t ws_xpixel; /* horizontal size, in pixels */
    uint16_t ws_ypixel; /* vertical size, in pixels */

    void swap_endianness()
    {
        ws_row = swap_endian16( ws_row );
        ws_col = swap_endian16( ws_col );
        ws_xpixel = swap_endian16( ws_xpixel );
        ws_ypixel = swap_endian16( ws_ypixel );
    }
};

struct linux_timeval_x32
{
    uint32_t tv_sec;       // time_t
    uint32_t tv_usec;
};

struct timespec_syscall
{
    uint64_t tv_sec;
    uint64_t tv_nsec;

    void swap_endianness()
    {
        tv_sec = swap_endian64( tv_sec );
        tv_nsec = swap_endian64( tv_nsec );
    }
};

struct timespec_syscall_x32
{
    uint32_t tv_sec;
    uint32_t tv_nsec;

    void swap_endianness()
    {
        tv_sec = swap_endian32( tv_sec );
        tv_nsec = swap_endian32( tv_nsec );
    }
};

struct linux_timeval_syscall
{
    uint64_t tv_sec;       // time_t
    uint64_t tv_usec;      // suseconds_t
};

struct linux_tms_syscall
{
    uint64_t tms_utime;
    uint64_t tms_stime;
    uint64_t tms_cutime;
    uint64_t tms_cstime;
};

struct linux_tms_syscall32
{
    uint32_t tms_utime;
    uint32_t tms_stime;
    uint32_t tms_cutime;
    uint32_t tms_cstime;
};

struct stat_linux_syscall
{
    /*
      struct stat info run on a 64-bit RISC-V system
      sizeof s: 128
      offset      size field
           0         8 st_dev
           8         8 st_ino
          16         4 st_mode
          20         4 st_nlink
          24         4 st_uid
          28         4 st_gid
          32         8 st_rdev
          48         8 st_size
          56         4 st_blksize
          64         8 st_blocks
          72        16 st_atim
          88        16 st_mtim
         104        16 st_ctim
         120         8 st_mystery_spot_2
    */

    uint64_t   st_dev;      /* ID of device containing file */
    uint64_t   st_ino;      /* Inode number */
    uint32_t   st_mode;     /* File type and mode */
    uint32_t   st_nlink;    /* Number of hard links */
    uint32_t   st_uid;      /* User ID of owner */
    uint32_t   st_gid;      /* Group ID of owner */
    uint64_t   st_rdev;     /* Device ID (if special file) */
    uint64_t   st_mystery_spot;
    uint64_t   st_size;     /* Total size, in bytes */
    uint64_t   st_blksize;  /* Block size for filesystem I/O */
    uint64_t   st_blocks;   /* Number of 512 B blocks allocated */

    struct timespec_syscall st_atim;  /* Time of last access */
    struct timespec_syscall st_mtim;  /* Time of last modification */
    struct timespec_syscall st_ctim;  /* Time of last status change */

    uint64_t   st_mystery_spot_2;

    void swap_endianness()
    {
        st_dev = swap_endian64( st_dev );
        st_ino = swap_endian64( st_ino );
        st_mode = swap_endian32( st_mode );
        st_nlink = swap_endian32( st_nlink );
        st_uid = swap_endian32( st_uid );
        st_gid = swap_endian32( st_gid );
        st_rdev = swap_endian64( st_rdev );
        st_mystery_spot = swap_endian64( st_mystery_spot );
        st_size = swap_endian64( st_size );
        st_blksize = swap_endian64( st_blksize );
        st_blocks = swap_endian64( st_blocks );
        st_atim.swap_endianness();
        st_mtim.swap_endianness();
        st_ctim.swap_endianness();
    }
}; //stat_linux_sycall

struct stat_linux_syscall_x64
{
    /*
      for AMD64:
      offset      size field
           0         8 st_dev
           8         8 st_ino
          16         4 st_nlink
          24         4 st_mode
          28         4 st_uid
          32         4 st_gid
          40         8 st_rdev
          48         8 st_size
          56         4 st_blksize
          64         8 st_blocks
          72        16 st_atim
          88        16 st_mtim
         104        16 st_ctim
         120         8 st_mystery_spot_2
    */

    uint64_t   st_dev;      /* ID of device containing file */
    uint64_t   st_ino;      /* Inode number */
    uint64_t   st_nlink;    /* Number of hard links */
    uint32_t   st_mode;     /* File type and mode */
    uint32_t   st_uid;      /* User ID of owner */
    uint32_t   st_gid;      /* Group ID of owner */
    uint32_t   st_PADDING;  /* the default packing is different for gcc on Windows vs Linux, so be explicit with this padding */
    uint64_t   st_rdev;
    uint64_t   st_size;     /* Total size, in bytes */
    uint64_t   st_blksize;  /* Block size for filesystem I/O */
    uint64_t   st_blocks;   /* Number of 512 B blocks allocated */

    struct timespec_syscall st_atim;  /* Time of last access */
    struct timespec_syscall st_mtim;  /* Time of last modification */
    struct timespec_syscall st_ctim;  /* Time of last status change */

    uint64_t   st_mystery_spot_2;

    void swap_endianness()
    {
        st_dev = swap_endian64( st_dev );
        st_ino = swap_endian64( st_ino );
        st_nlink = swap_endian64( st_nlink );
        st_mode = swap_endian32( st_mode );
        st_uid = swap_endian32( st_uid );
        st_gid = swap_endian32( st_gid );
        st_rdev = swap_endian64( st_rdev );
        st_size = swap_endian64( st_size );
        st_blksize = swap_endian64( st_blksize );
        st_blocks = swap_endian64( st_blocks );
        st_atim.swap_endianness();
        st_mtim.swap_endianness();
        st_ctim.swap_endianness();
    }
}; //stat_linux_syscall_x64

struct stat_linux_syscall32
{
    /*
        struct stat info run on 32-bit systems
        sizeof statbuf: 112,
        offsetof st_dev: 0
        offsetof st_ino: 8
        offsetof st_mode: 16
        offsetof st_nlink: 20
        offsetof st_uid: 24
        offsetof st_gid: 28
        offsetof st_rdev: 32
        offsetof st_size: 44
        offsetof st_blksize: 48
        offsetof st_blocks: 52
        offsetof st_atime: 56
        offsetof st_mtime: 72
        offsetof st_ctime: 88
    */

    uint64_t   st_dev;      /* ID of device containing file */
    uint64_t   st_ino;      /* Inode number */
    uint32_t   st_mode;     /* File type and mode */
    uint32_t   st_nlink;    /* Number of hard links */
    uint32_t   st_uid;      /* User ID of owner */
    uint32_t   st_gid;      /* Group ID of owner */
    uint64_t   st_rdev;     /* Device ID (if special file) */
    uint32_t   st_mystery_spot;
    uint32_t   st_size;     /* Total size, in bytes */
    uint32_t   st_blksize;  /* Block size for filesystem I/O */
    uint32_t   st_blocks;   /* Number of 512 B blocks allocated */

    struct timespec_syscall st_atim;  /* Time of last access */
    struct timespec_syscall st_mtim;  /* Time of last modification */
    struct timespec_syscall st_ctim;  /* Time of last status change */

    uint64_t   st_mystery_spot_2;

    void swap_endianness()
    {
        st_dev = swap_endian64( st_dev );
        st_ino = swap_endian64( st_ino );
        st_mode = swap_endian32( st_mode );
        st_nlink = swap_endian32( st_nlink );
        st_uid = swap_endian32( st_uid );
        st_gid = swap_endian32( st_gid );
        st_rdev = swap_endian64( st_rdev );
        st_mystery_spot = swap_endian32( st_mystery_spot );
        st_size = swap_endian32( st_size );
        st_blksize = swap_endian32( st_blksize );
        st_blocks = swap_endian32( st_blocks );
        st_atim.swap_endianness();
        st_mtim.swap_endianness();
        st_ctim.swap_endianness();
    }
}; //stat_linux_syscall32

#ifndef STATX_TYPE
# define STATX_TYPE 0x0001U
# define STATX_MODE 0x0002U
# define STATX_NLINK 0x0004U
# define STATX_UID 0x0008U
# define STATX_GID 0x0010U
# define STATX_ATIME 0x0020U
# define STATX_MTIME 0x0040U
# define STATX_CTIME 0x0080U
# define STATX_INO 0x0100U
# define STATX_SIZE 0x0200U
# define STATX_BLOCKS 0x0400U
# define STATX_BASIC_STATS 0x07ffU
# define STATX_ALL 0x0fffU
# define STATX_BTIME 0x0800U
# define STATX_MNT_ID 0x1000U
# define STATX_DIOALIGN 0x2000U
# define STATX__RESERVED 0x80000000U
#endif

#pragma pack( push, 1 )
struct statx_timestamp_linux_syscall
{
    int64_t tv_sec;     /* Seconds since the Epoch (UNIX time) */
    uint32_t tv_nsec;   /* Nanoseconds since tv_sec */
    void swap_endianness()
    {
        tv_sec = swap_endian64( tv_sec );
        tv_nsec = swap_endian32( tv_nsec );
    }
};

struct statx_linux_syscall
{
    uint32_t stx_mask;        /* Mask of bits indicating filled fields */
    uint32_t stx_blksize;     /* Block size for filesystem I/O */
    uint64_t stx_attributes;  /* Extra file attribute indicators */
    uint32_t stx_nlink;       /* Number of hard links */
    uint32_t stx_uid;         /* User ID of owner */
    uint32_t stx_gid;         /* Group ID of owner */
    uint16_t stx_mode;        /* File type and mode */
    uint64_t stx_ino;         /* Inode number */
    uint64_t stx_size;        /* Total size in bytes */
    uint64_t stx_blocks;      /* Number of 512B blocks allocated */
    uint64_t stx_attributes_mask; /* Mask to show what's supported in stx_attributes */

    /* The following fields are file timestamps */
    struct statx_timestamp_linux_syscall stx_atime;  /* Last access */
    struct statx_timestamp_linux_syscall stx_btime;  /* Creation */
    struct statx_timestamp_linux_syscall stx_ctime;  /* Last status change */
    struct statx_timestamp_linux_syscall stx_mtime;  /* Last modification */

    /* If this file represents a device, then the next two fields contain the ID of the device */
    uint32_t stx_rdev_major;  /* Major ID */
    uint32_t stx_rdev_minor;  /* Minor ID */

    /* The next two fields contain the ID of the device containing the filesystem where the file resides */
    uint32_t stx_dev_major;   /* Major ID */
    uint32_t stx_dev_minor;   /* Minor ID */

    uint64_t stx_mnt_id;      /* Mount ID */

    /* Direct I/O alignment restrictions */
    uint32_t stx_dio_mem_align;
    uint32_t stx_dio_offset_align;

    uint64_t stx_subvol;      /* Subvolume identifier */

    /* Direct I/O atomic write limits */
    uint32_t stx_atomic_write_unit_min;
    uint32_t stx_atomic_write_unit_max;
    uint32_t stx_atomic_write_segments_max;

    /* File offset alignment for direct I/O reads */
    uint32_t stx_dio_read_offset_align;

    void swap_endianness()
    {
        stx_mask = swap_endian32( stx_mask );
        stx_blksize = swap_endian32( stx_blksize );
        stx_attributes = swap_endian64( stx_attributes );
        stx_nlink = swap_endian32( stx_nlink );
        stx_uid = swap_endian32( stx_uid );
        stx_gid = swap_endian32( stx_gid );
        stx_mode = swap_endian16( stx_mode );
        stx_ino = swap_endian64( stx_ino );
        stx_size = swap_endian64( stx_size );
        stx_blocks = swap_endian64( stx_blocks );
        stx_atime.swap_endianness();
        stx_mtime.swap_endianness();
        stx_ctime.swap_endianness();
    }
};

#pragma pack(pop)

struct statx_linux_syscall_x32 // for 32-bit intel. note the timestamps should not be packed
{
    uint32_t stx_mask;        /* Mask of bits indicating filled fields */
    uint32_t stx_blksize;     /* Block size for filesystem I/O */
    uint64_t stx_attributes;  /* Extra file attribute indicators */
    uint32_t stx_nlink;       /* Number of hard links */
    uint32_t stx_uid;         /* User ID of owner */
    uint32_t stx_gid;         /* Group ID of owner */
    uint16_t stx_mode;        /* File type and mode */
    uint16_t stx_filler_A;
    uint64_t stx_ino;         /* Inode number */
    uint64_t stx_size;        /* Total size in bytes */
    uint64_t stx_blocks;      /* Number of 512B blocks allocated */
    uint64_t stx_attributes_mask; /* Mask to show what's supported in stx_attributes */

    /* The following fields are file timestamps */
    struct statx_timestamp_linux_syscall stx_atime;  /* Last access */
    uint32_t stx_filler_B;
    struct statx_timestamp_linux_syscall stx_btime;  /* Creation */
    uint32_t stx_filler_C;
    struct statx_timestamp_linux_syscall stx_ctime;  /* Last status change */
    uint32_t stx_filler_D;
    struct statx_timestamp_linux_syscall stx_mtime;  /* Last modification */
    uint32_t stx_filler_E;

    /* If this file represents a device, then the next two fields contain the ID of the device */
    uint32_t stx_rdev_major;  /* Major ID */
    uint32_t stx_rdev_minor;  /* Minor ID */

    /* The next two fields contain the ID of the device containing the filesystem where the file resides */
    uint32_t stx_dev_major;   /* Major ID */
    uint32_t stx_dev_minor;   /* Minor ID */

    uint64_t stx_mnt_id;      /* Mount ID */

    /* Direct I/O alignment restrictions */
    uint32_t stx_dio_mem_align;
    uint32_t stx_dio_offset_align;

    uint64_t stx_subvol;      /* Subvolume identifier */

    /* Direct I/O atomic write limits */
    uint32_t stx_atomic_write_unit_min;
    uint32_t stx_atomic_write_unit_max;
    uint32_t stx_atomic_write_segments_max;

    /* File offset alignment for direct I/O reads */
    uint32_t stx_dio_read_offset_align;

    void swap_endianness()
    {
        stx_mask = swap_endian32( stx_mask );
        stx_blksize = swap_endian32( stx_blksize );
        stx_attributes = swap_endian64( stx_attributes );
        stx_nlink = swap_endian32( stx_nlink );
        stx_uid = swap_endian32( stx_uid );
        stx_gid = swap_endian32( stx_gid );
        stx_mode = swap_endian16( stx_mode );
        stx_ino = swap_endian64( stx_ino );
        stx_size = swap_endian64( stx_size );
        stx_blocks = swap_endian64( stx_blocks );
        stx_atime.swap_endianness();
        stx_mtime.swap_endianness();
        stx_ctime.swap_endianness();
    }
};

struct statx_sparc_linux_syscall32
{
    uint8_t fillerA[ 4 ];
    uint32_t stx_blksize;                    // 0x04
    uint8_t fillerA2[ 8 ];                   // 0x08
    uint32_t stx_nlink;                      // 0x10
    uint32_t stx_uid;                        // 0x14
    uint32_t stx_gid;                        // 0x18
    uint16_t stx_mode;                       // 0x1c
    uint8_t fillerB[ 2 ];                    // 0x1e
    uint64_t stx_ino;                        // 0x20
    uint8_t fillerB2[ 4 ];                   // 0x28
    uint32_t stx_size;                       // 0x2c
    uint8_t fillerC[ 4 ];                    // 0x30
    uint32_t stx_blocks;                     // 0x34
    uint8_t fillerC2[ 8 ];                   // 0x38
    struct statx_timestamp_linux_syscall stx_atime;  /* Last access */            // 0x40
    uint8_t fillerD[ 4 ];
    struct statx_timestamp_linux_syscall stx_btime;  /* Creation */               // 0x50
    uint8_t fillerE[ 4 ];
    struct statx_timestamp_linux_syscall stx_ctime;  /* Last status change */     // 0x60
    uint8_t fillerG[ 4 ];
    struct statx_timestamp_linux_syscall stx_mtime;  /* Last modification */      // 0x70

    void swap_endianness()
    {
        stx_blksize = swap_endian32( stx_blksize );
        stx_nlink = swap_endian32( stx_nlink );
        stx_uid = swap_endian32( stx_uid );
        stx_gid = swap_endian32( stx_gid );
        stx_mode = swap_endian16( stx_mode );
        stx_ino = swap_endian64( stx_ino );
        stx_size = swap_endian32( stx_size );
        stx_blocks = swap_endian32( stx_blocks );
        stx_atime.swap_endianness();
        stx_mtime.swap_endianness();
        stx_ctime.swap_endianness();
    }
};

#pragma pack( push, 4 )
struct linux_syscall_x32_stat64 {
    uint64_t          st_dev;    /* Device ID (64-bit) */
    unsigned char     __pad0[4];
    uint32_t          __st_ino;  /* 32-bit inode number */
    uint32_t          st_mode;   /* File mode */
    uint32_t          st_nlink;  /* Link count */
    uint32_t          st_uid;    /* User ID (32-bit) */
    uint32_t          st_gid;    /* Group ID (32-bit) */
    uint64_t          st_rdev;   /* Device ID (if special) */
    unsigned char     __pad3[4];
    int64_t           st_size;   /* Total size, in bytes (64-bit) */
    uint32_t          st_blksize;/* Block size for I/O */
    uint64_t          st_blocks; /* Number of 512B blocks (64-bit) */
    timespec_syscall_x32 st_atim;
    timespec_syscall_x32 st_mtim;
    timespec_syscall_x32 st_ctim;
    uint64_t             st_ino;    /* 64-bit inode number */
    void swap_endianness()
    {
        st_dev = swap_endian64( st_dev );
        __st_ino = swap_endian32( __st_ino );
        st_mode = swap_endian32( st_mode );
        st_nlink = swap_endian32( st_nlink );
        st_uid = swap_endian32( st_uid );
        st_gid = swap_endian32( st_gid );
        st_rdev = swap_endian64( st_rdev );
        st_size = swap_endian64( st_size );
        st_blksize = swap_endian32( st_blksize );
        st_blocks = swap_endian64( st_blocks );
        st_atim.swap_endianness();
        st_mtim.swap_endianness();
        st_ctim.swap_endianness();
        st_ino = swap_endian64( st_ino );
    }
};
#pragma pack(pop)

#pragma pack( push, 4 )
struct linux_syscall_x32_stat {
    uint32_t  st_dev;    /* Device ID */
    uint32_t  st_ino;    /* Inode number */
    uint16_t  st_mode;   /* File mode */
    uint16_t  st_nlink;  /* Links */
    uint16_t  st_uid;    /* Owner UID */
    uint16_t  st_gid;    /* Group GID */
    uint32_t  st_rdev;   /* Device ID (if special file) */
    uint32_t  st_size;   /* Total size in bytes */
    uint32_t  st_blksize;/* Block size for I/O */
    uint32_t  st_blocks; /* Number of blocks allocated */
    timespec_syscall_x32 st_atim;
    timespec_syscall_x32 st_mtim;
    timespec_syscall_x32 st_ctim;
    uint32_t  __unused4;
    uint32_t  __unused5;
    void swap_endianness()
    {
        st_dev = swap_endian32( st_dev );
        st_ino = swap_endian32( st_ino );
        st_mode = swap_endian16( st_mode );
        st_nlink = swap_endian16( st_nlink );
        st_uid = swap_endian16( st_uid );
        st_gid = swap_endian16( st_gid );
        st_rdev = swap_endian32( st_rdev );
        st_size = swap_endian32( st_size );
        st_blksize = swap_endian32( st_blksize );
        st_blocks = swap_endian32( st_blocks );
        st_atim.swap_endianness();
        st_mtim.swap_endianness();
        st_ctim.swap_endianness();
    }
};

#pragma pack(pop)

#pragma warning(disable: 4200) // 0-sized array
struct linux_dirent64_syscall
{
    uint64_t d_ino;     /* Inode number */
    uint64_t d_off;     /* Offset to next linux_dirent */
    uint16_t d_reclen;  /* Length of this linux_dirent */
    uint8_t  d_type;    /* DT_DIR (4) if a dir, DT_REG (8) if a regular file */
    char     d_name[];
    /* optional and not implemented. must be 0-filled
    char pad
    char d_type
    */

    void swap_endianness()
    {
        d_ino = swap_endian64( d_ino );
        d_off = swap_endian64( d_off );
        d_reclen = swap_endian16( d_reclen );
    }
};

#pragma pack( push, 1 )
struct linux_dirent_syscall
{
    uint32_t d_ino;     /* Inode number */
    uint32_t d_off;     /* Offset to next linux_dirent */
    uint16_t d_reclen;  /* Length of this linux_dirent */
    char     d_name[];
    // char d_type // offset is (d_reclen - 1)

    void settype( char t ) { ((char *) this )[ d_reclen - 1 ] = t; }
    char gettype() { return ((char *) this)[ d_reclen - 1 ]; }

    void swap_endianness()
    {
        d_ino = swap_endian32( d_ino );
        d_off = swap_endian32( d_off );
        d_reclen = swap_endian16( d_reclen );
    }
};
#pragma pack(pop)

struct linux_rusage_syscall
{
    struct linux_timeval ru_utime; /* user CPU time used */
    struct linux_timeval ru_stime; /* system CPU time used */
    long   ru_maxrss;        /* maximum resident set size */
    long   ru_ixrss;         /* integral shared memory size */
    long   ru_idrss;         /* integral unshared data size */
    long   ru_isrss;         /* integral unshared stack size */
    long   ru_minflt;        /* page reclaims (soft page faults) */
    long   ru_majflt;        /* page faults (hard page faults) */
    long   ru_nswap;         /* swaps */
    long   ru_inblock;       /* block input operations */
    long   ru_oublock;       /* block output operations */
    long   ru_msgsnd;        /* IPC messages sent */
    long   ru_msgrcv;        /* IPC messages received */
    long   ru_nsignals;      /* signals received */
    long   ru_nvcsw;         /* voluntary context switches */
    long   ru_nivcsw;        /* involuntary context switches */
};

struct linux_rusage_syscall32
{
    struct linux_timeval32 ru_utime; /* user CPU time used */
    struct linux_timeval32 ru_stime; /* system CPU time used */
    long   ru_maxrss;        /* maximum resident set size */
    long   ru_ixrss;         /* integral shared memory size */
    long   ru_idrss;         /* integral unshared data size */
    long   ru_isrss;         /* integral unshared stack size */
    long   ru_minflt;        /* page reclaims (soft page faults) */
    long   ru_majflt;        /* page faults (hard page faults) */
    long   ru_nswap;         /* swaps */
    long   ru_inblock;       /* block input operations */
    long   ru_oublock;       /* block output operations */
    long   ru_msgsnd;        /* IPC messages sent */
    long   ru_msgrcv;        /* IPC messages received */
    long   ru_nsignals;      /* signals received */
    long   ru_nvcsw;         /* voluntary context switches */
    long   ru_nivcsw;        /* involuntary context switches */
};

struct linux_rusage_syscall_x32
{
    struct linux_timeval_x32 ru_utime; /* user CPU time used */
    struct linux_timeval_x32 ru_stime; /* system CPU time used */
    long   ru_maxrss;        /* maximum resident set size */
    long   ru_ixrss;         /* integral shared memory size */
    long   ru_idrss;         /* integral unshared data size */
    long   ru_isrss;         /* integral unshared stack size */
    long   ru_minflt;        /* page reclaims (soft page faults) */
    long   ru_majflt;        /* page faults (hard page faults) */
    long   ru_nswap;         /* swaps */
    long   ru_inblock;       /* block input operations */
    long   ru_oublock;       /* block output operations */
    long   ru_msgsnd;        /* IPC messages sent */
    long   ru_msgrcv;        /* IPC messages received */
    long   ru_nsignals;      /* signals received */
    long   ru_nvcsw;         /* voluntary context switches */
    long   ru_nivcsw;        /* involuntary context switches */
};

struct pollfd_syscall
{
    int fd;
    short events;
    short revents;
};

#define SYS_NMLN 65 // appears to be true for Arm64.

struct utsname_syscall
{
    /** The information returned by uname(). */
    /** The OS name. "Linux" on Android. */
    char sysname[SYS_NMLN];

    /** The name on the network. Typically "localhost" on Android. */
    char nodename[SYS_NMLN];

    /** The OS release. Typically something like "4.4.115-g442ad7fba0d" on Android. */
    char release[SYS_NMLN];

    /** The OS version. Typically something like "#1 SMP PREEMPT" on Android. */
    char version[SYS_NMLN];

    /** The hardware architecture. Typically "aarch64" on Android. */
    char machine[SYS_NMLN];

    /** The domain name set by setdomainname(). Typically "localdomain" on Android. */
    char domainname[SYS_NMLN];
};

// i386 linux typically uses 19. other platforms use a larger size. i386 is 18 for the gcc on ubuntu tools I'm using

#define local_KERNEL_NCCS 18 // 0x16 // most linux platforms have an array >= this but don't use them

// indexes into c_cc across various platforms. linux means amd64, x86, risc-v, and arm64

#define sparc_VMIN 0x4
#define macos_VMIN 0x10

#define sparc_VTIME 0x5
#define macos_VTIME 0x11

#define sparc_VQUIT 0x1
#define macos_VQUIT 0x9

#define sparc_VERASE 0x2
#define macos_VERASE 0x3

#define sparc_VKILL 0x3
#define macos_VKILL 0x4

#define sparc_VSTART 0x8
#define macos_VSTART 0xc

#define sparc_VSTOP 0x9
#define macos_VSTOP 0xd

// c_iflag
#define linux_IGNBRK  0x0001
#define linux_BRKINT  0x0002
#define linux_IGNPAR  0x0004
#define linux_PARMRK  0x0008
#define linux_INPCK   0x0010
#define linux_ISTRIP  0x0020
#define linux_INLCR   0x0040
#define linux_IGNCR   0x0080
#define linux_ICRNL   0x0100
#define linux_IUCLC   0x0200
#define linux_IXON    0x0400
#define linux_IXANY   0x0800
#define linux_IXOFF   0x1000
#define linux_IMAXBEL 0x2000
#define linux_IUTF8   0x4000

// c_oflag
#define linux_OPOST   0x0001
#define linux_OLCUC   0x0002
#define linux_ONLCR   0x0004
#define linux_OCRNL   0x0008
#define linux_ONOCR   0x0010
#define linux_ONLRET  0x0020
#define linux_OFILL   0x0040
#define linux_OFDEL   0x0080

// c_cflag
#define linux_B38400  0x000f
#define linux_CS5     0x0000
#define linux_CS6     0x0010
#define linux_CS7     0x0020
#define linux_CS8     0x0030
#define linux_CSTOPB  0x0040
#define linux_CREAD   0x0080
#define linux_PARENB  0x0100
#define linux_PARODD  0x0200
#define linux_HUPCL   0x0400
#define linux_CLOCAL  0x0800

// c_lflag
#define linux_ISIG    0x0001
#define linux_CANON   0x0002
#define linux_XCASE   0x0004
#define linux_ECHO    0x0008
#define linux_ECHOE   0x0010
#define linux_ECHOK   0x0020
#define linux_ECHONL  0x0040
#define linux_NOFLSH  0x0080
#define linux_TOSTOP  0x0100
#define linux_ECHOCTL 0x0200
#define linux_ECHOPRT 0x0400
#define linux_ECHOKE  0x0800
#define linux_FLUSHO  0x1000
#define linux_PENDIN  0x4000
#define linux_IEXTEN  0x8000

/* Indices into the c_cc array */
#define linux_VINTR    0x00  /* 0x03 (ETX)  - ^C - Interrupt signal (SIGINT) */
#define linux_VQUIT    0x01  /* 0x1C (FS)   - ^\ - Quit signal (SIGQUIT) */
#define linux_VERASE   0x02  /* 0x7F (DEL)  - DEL- Erase previous character */
#define linux_VKILL    0x03  /* 0x15 (NAK)  - ^U - Erase entire line */
#define linux_VEOF     0x04  /* 0x04 (EOT)  - ^D - End-of-file (canonical mode) */
#define linux_VTIME    0x05  /* 0x00        - N/A- Inter-character timer (deciseconds) */
#define linux_VMIN     0x06  /* 0x01        - N/A- Minimum characters for read */
#define linux_VSWTC    0x07  /* 0x00        - N/A- Switch character (unused) */
#define linux_VSTART   0x08  /* 0x11 (DC1)  - ^Q - Restart output */
#define linux_VSTOP    0x09  /* 0x13 (DC3)  - ^S - Stop output */
#define linux_VSUSP    0x0A  /* 0x1A (SUB)  - ^Z - Suspend process (SIGTSTP) */
#define linux_VEOL     0x0B  /* 0x00        - N/A- Additional end-of-line */
#define linux_VREPRINT 0x0C  /* 0x12 (DC2)  - ^R - Retype pending input */
#define linux_VDISCARD 0x0D  /* 0x0F (SI)   - ^O - Toggle flushing of output */
#define linux_VWERASE  0x0E  /* 0x17 (ETB)  - ^W - Word erase */
#define linux_VLNEXT   0x0F  /* 0x16 (SYN)  - ^V - Literal next character */
#define linux_VEOL2    0x10  /* 0x00        - N/A- Second additional end-of-line */

#pragma pack( push, 1 ) // without packing, some compilers pad the end of this to make it 2 extra bytes, so memset() trashes memory
struct local_kernel_termios
{
    uint32_t c_iflag;     /* input mode flags */
    uint32_t c_oflag;     /* output mode flags */
    uint32_t c_cflag;     /* control mode flags */
    uint32_t c_lflag;     /* local mode flags */
#if defined( X32OS ) || defined( SPARCOS )  // older ISAs including x86 and sparc have c_line. modern ISAs don't
    uint8_t c_line;       /* line discipline */
#endif
    uint8_t c_cc[local_KERNEL_NCCS]; /* control characters */

    void swap_endianness()
    {
        c_iflag = swap_endian32( c_iflag );
        c_oflag = swap_endian32( c_oflag );
        c_cflag = swap_endian32( c_cflag );
        c_lflag = swap_endian32( c_lflag );
    }
};
#pragma pack(pop)

#define AT_EH_FRAME_BEGIN 0x69690069 // address of __EH_FRAME_BEGIN__  Not a real constant; just for emulators

struct AuxProcessStart
{
    uint64_t a_type; // AT_xxx ID from elf.h
    union
    {
        uint64_t a_val;
        void * a_ptr;
        void ( * a_fcn )();
    } a_un;

    void swap_endianness()
    {
        a_type = swap_endian64( a_type );
        a_un.a_val = swap_endian64( a_un.a_val );
    }
};

struct AuxProcessStart32
{
    uint32_t a_type; // AT_xxx ID from elf.h
    union
    {
        uint32_t a_val;

        // commented out because these need to be 32 bit quantities on all platforms
        //void * a_ptr;
        //void ( * a_fcn )();
    } a_un;

    void swap_endianness()
    {
        a_type = swap_endian32( a_type );
        a_un.a_val = swap_endian32( a_un.a_val );
    }
};

struct linux_user_desc
{
    uint32_t entry_number;
    uint32_t base_addr;
    uint32_t limit;
    uint32_t seg_32bit:1;
    uint32_t contents:2;
    uint32_t read_exec_only:1;
    uint32_t limit_in_pages:1;
    uint32_t seg_not_present:1;
    uint32_t useable:1;
    #ifdef __x86_64__
        uint32_t lm:1;
    #endif

    void swap_endianness()
    {
        entry_number = swap_endian32( entry_number );
        base_addr = swap_endian32( base_addr );
        limit = swap_endian32( limit );
    }
};

struct rlimit_syscall32
{
    uint32_t rlim_cur; // soft limit
    uint32_t rlim_max; // hard limit

    void swap_endianness()
    {
        rlim_cur = swap_endian32( rlim_cur );
        rlim_max = swap_endian32( rlim_max );
    }
};

struct rlimit_syscall64
{
    uint64_t rlim_cur; // soft limit
    uint64_t rlim_max; // hard limit

    void swap_endianness()
    {
        rlim_cur = swap_endian64( rlim_cur );
        rlim_max = swap_endian64( rlim_max );
    }
};

// sizeof void * 4, sizeof sysinfo: 64
// sizeof fields in sysinfo: uptime 4, loads 12, totalram 4, freeram 4, sharedram 4, bufferram 4, totalswap 4, freeswap 4, procs 2, totalhigh 4, freehigh 4, mem_unit 4
// offsetof fields in sysinfo: uptime 0, loads 4, totalram 16, freeram 20, sharedram 24, bufferram 28, totalswap 32, freeswap 36, procs 40, totalhigh 44, freehigh 48, mem_unit 52
// uptime: 1310662, loads: 1952 736 0, totalram: 8179741, freeram: 7809918, sharedram: 1042, bufferram: 784, totalswap: 2097152, freeswap: 2097152, procs: 551, totalhigh: 0, freehigh: 0, mem_ unit: 4096

struct sysinfo_syscall32
{
    uint32_t uptime;
    uint32_t loads[ 3 ];
    uint32_t totalram;
    uint32_t freeram;
    uint32_t bufferram;
    uint32_t totalswap;
    uint32_t freeswap;
    uint16_t procs;
    uint32_t totalhigh;
    uint32_t freehigh;
    uint32_t mem_unit;
    char _f[20-2*sizeof(long)-sizeof(int)];

    void swap_endianness()
    {
        uptime = swap_endian32( uptime );
        loads[ 0 ] = swap_endian32( loads[ 0 ] );
        loads[ 1 ] = swap_endian32( loads[ 1 ] );
        loads[ 2 ] = swap_endian32( loads[ 2 ] );
        totalram = swap_endian32( totalram );
        freeram = swap_endian32( freeram );
        bufferram = swap_endian32( bufferram );
        totalswap = swap_endian32( totalswap );
        freeswap = swap_endian32( freeswap );
        procs = swap_endian16( procs );
        totalhigh = swap_endian32( totalhigh );
        freehigh = swap_endian32( freehigh );
        mem_unit = swap_endian32( mem_unit );
    }
};

// sizeof void * 8, sizeof sysinfo: 112
// sizeof fields in sysinfo: uptime 8, loads 24, totalram 8, freeram 8, sharedram 8, bufferram 8, totalswap 8, freeswap 8, procs 2, totalhigh 8, freehigh 8, mem_unit 4
// offsetof fields in sysinfo: uptime 0, loads 8, totalram 32, freeram 40, sharedram 48, bufferram 56, totalswap 64, freeswap 72, procs 80, totalhigh 88, freehigh 96, mem_unit 104
// uptime: 1310710, loads: 704 416 0, totalram: 33504219136, freeram: 31994527744, sharedram: 4268032, bufferram: 3227648, totalswap: 8589934592, freeswap: 8589934592, procs: 551, totalhigh: 0, freehigh: 0, mem_ unit: 1

struct sysinfo_syscall64
{
    uint64_t uptime;
    uint64_t loads[ 3 ];
    uint64_t totalram;
    uint64_t freeram;
    uint64_t bufferram;
    uint64_t totalswap;
    uint64_t freeswap;
    uint16_t procs;
    uint64_t totalhigh;
    uint64_t freehigh;
    uint32_t mem_unit;
    char _f[20-2*sizeof(long)-sizeof(int)];

    void swap_endianness()
    {
        uptime = swap_endian64( uptime );
        loads[ 0 ] = swap_endian64( loads[ 0 ] );
        loads[ 1 ] = swap_endian64( loads[ 1 ] );
        loads[ 2 ] = swap_endian64( loads[ 2 ] );
        totalram = swap_endian64( totalram );
        freeram = swap_endian64( freeram );
        bufferram = swap_endian64( bufferram );
        totalswap = swap_endian64( totalswap );
        freeswap = swap_endian64( freeswap );
        procs = swap_endian16( procs );
        totalhigh = swap_endian64( totalhigh );
        freehigh = swap_endian64( freehigh );
        mem_unit = swap_endian32( mem_unit );
    }
};

struct iovec_syscall32
{
    uint32_t iov_base;
    uint32_t iov_len;

    void swap_endianness()
    {
        iov_base = swap_endian32( iov_base );
        iov_len = swap_endian32( iov_len );
    }
};

struct iovec_syscall64
{
    uint64_t iov_base;
    uint64_t iov_len;

    void swap_endianness()
    {
        iov_base = swap_endian64( iov_base );
        iov_len = swap_endian64( iov_len );
    }
};

struct mmap_args_x86 // because this takes 6 arguments and x86 linux only supports 5 register arguments, a pointer to this is passed in EBX instead
{
    uint32_t addr;
    uint32_t len;
    uint32_t prot;
    uint32_t flags;
    uint32_t fd;
    uint32_t offset;

    void swap_endianness()
    {
        addr = swap_endian32( addr );
        len = swap_endian32( len );
        prot = swap_endian32( prot );
        flags = swap_endian32( flags );
        fd = swap_endian32( fd );
        offset = swap_endian32( offset );
    }
};

struct syscall_rlimit_x86
{
    uint32_t rlim_cur;  /* 4 bytes (Soft limit) */
    uint32_t rlim_max;  /* 4 bytes (Hard limit) */
};


