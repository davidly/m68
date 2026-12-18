#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>

#if !defined( WATCOM ) && ( defined( __x86_64__ ) || defined( __i386__ ) )
#define SLEEPTM_RDTSC
#include <x86intrin.h>
#endif

#ifdef __mc68000__
#include <linuxem.h>
extern "C" int nanosleep( const struct timespec * duration, struct timespec * remaining );
extern "C" int clock_gettime( clockid_t id, struct timespec * result );
extern "C" long syscall( long number, ... );
#endif

#if defined( __linux__ ) && !defined( WATCOM )
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#endif

#if ( defined( __linux__ ) || defined( __mc68000__ ) ) && !defined( WATCOM )
static bool check_kernel_layouts()
{
    // Exercise the actual traps, bypassing vDSO and libc time64 conversions.
#ifdef __mc68000__
    struct kernel_time { int64_t sec, fraction; };
#else
    struct kernel_time { long sec, fraction; };
    struct { struct sysinfo info; uint32_t guard; } sys = {};
    sys.guard = 12345;
    if ( syscall( SYS_sysinfo, &sys.info ) || sys.guard != 12345 || !sys.info.mem_unit ||
         !sys.info.totalram || sys.info.freeram > sys.info.totalram || sys.info.freeswap > sys.info.totalswap )
    {
        puts( "invalid sysinfo memory fields or size" );
        return false;
    }
#endif
    struct { kernel_time value; uint32_t guard; } clock = { { 123, 456 }, 789 };
    if ( syscall( SYS_clock_gettime, 999, &clock.value ) != -1 || errno != EINVAL ||
         clock.value.sec != 123 || clock.value.fraction != 456 || clock.guard != 789 )
    {
        puts( "invalid clock ID changed the result or returned the wrong error" );
        return false;
    }
    if ( syscall( SYS_clock_gettime, 0, &clock.value ) || clock.value.sec <= 0 ||
         (uint64_t) clock.value.fraction >= 1000000000 || clock.guard != 789 )
    {
        puts( "invalid clock_gettime result or size" );
        return false;
    }
    if ( syscall( SYS_gettimeofday, &clock.value, 0 ) || clock.value.sec <= 0 ||
         (uint64_t) clock.value.fraction >= 1000000 || clock.guard != 789 )
    {
        puts( "invalid gettimeofday result or size" );
        return false;
    }
    const kernel_time invalid = { 0, 1000000000 };
    if ( syscall( SYS_nanosleep, &invalid, 0 ) != -1 || errno != EINVAL )
    {
        puts( "nanosleep accepted invalid nanoseconds" );
        return false;
    }
    const kernel_time past = { 1, 0 };
    if ( syscall( SYS_clock_nanosleep, 0, 1, &past, 0 ) != 0 )
    {
        puts( "clock_nanosleep rejected an expired absolute deadline" );
        return false;
    }
#ifdef SYS_clock_nanosleep_time64
    const int64_t invalid64[] = { 0, 1000000000 };
    if ( syscall( SYS_clock_nanosleep_time64, 0, 0, invalid64, 0 ) != -1 || errno != EINVAL )
    {
        puts( "clock_nanosleep_time64 accepted invalid nanoseconds" );
        return false;
    }
#endif
    return true;
}
#endif

static const int64_t sleep_us = 200000;
static const int64_t busy_us = 100000;
static const int64_t watchdog_us = 1000000;

struct sample
{
    int64_t earliest_us, monotonic_us;
    clock_t ticks;
    struct tms cpu_ticks;
    struct rusage usage;
};

enum class clock_kind { realtime, monotonic };

static bool read_clock( clock_kind kind, int64_t & microseconds )
{
    const bool monotonic = kind == clock_kind::monotonic;
    const char * name = monotonic ? "CLOCK_MONOTONIC" : "CLOCK_REALTIME";
    int64_t seconds, nanoseconds;
    int result;
#ifdef __mc68000__
    // The 68000 Newlib shim always requests realtime. Use the guest ABI for monotonic.
    if ( monotonic )
    {
        struct timespec_syscall value = {};
        value.tv_sec = value.tv_nsec = -1;
        result = (int) syscall( SYS_clock_gettime, 1 /* Linux CLOCK_MONOTONIC */, &value );
        seconds = value.tv_sec;
        nanoseconds = value.tv_nsec;
    }
    else
#endif
    {
        struct timespec value = { -1, -1 };
#ifdef __mc68000__
        result = clock_gettime( CLOCK_REALTIME, &value );
#else
        result = clock_gettime( monotonic ? CLOCK_MONOTONIC : CLOCK_REALTIME, &value );
#endif
        seconds = value.tv_sec;
        nanoseconds = value.tv_nsec;
    }
    if ( result != 0 )
    {
        printf( "clock_gettime(%s) failed: result %d, errno %d\n", name, result, errno );
        return false;
    }
    if ( seconds < 0 || seconds >= INT64_MAX / 1000000 || nanoseconds < 0 || nanoseconds >= 1000000000 )
    {
        printf( "clock_gettime(%s) returned an invalid timespec\n", name );
        return false;
    }
    microseconds = seconds * 1000000 + nanoseconds / 1000;
    return true;
}

static bool valid_cpu_time( const struct timeval & value )
{
    return value.tv_sec >= 0 && value.tv_sec < INT64_MAX / 1000000 &&
           value.tv_usec >= 0 && value.tv_usec < 1000000;
}

static bool take_sample( sample & value )
{
    value.cpu_ticks.tms_utime = value.cpu_ticks.tms_stime = -1;
    value.cpu_ticks.tms_cutime = value.cpu_ticks.tms_cstime = -1;
    // Bracket the counter reads so a preemption between syscalls is measurable.
    if ( !read_clock( clock_kind::monotonic, value.earliest_us ) ) return false;
    value.ticks = times( &value.cpu_ticks );
    if ( value.ticks == (clock_t) -1 || value.cpu_ticks.tms_utime < 0 ||
         value.cpu_ticks.tms_stime < 0 || value.cpu_ticks.tms_cutime < 0 ||
         value.cpu_ticks.tms_cstime < 0 )
    {
        puts( "times() failed or returned invalid CPU counters" );
        return false;
    }
    value.usage.ru_utime.tv_usec = value.usage.ru_stime.tv_usec = -1;
#if defined( __linux__ ) && !defined( WATCOM )
    // Linux returns 18 kernel longs, even on SPARC where the uClibc timeval
    // has been widened but its getrusage wrapper still uses the old trap.
    struct { long words[18]; long guard; } raw = {};
    raw.words[17] = -1;
    raw.guard = 12345;
    if ( syscall( SYS_getrusage, RUSAGE_SELF, raw.words ) || raw.words[17] < 0 || raw.guard != 12345 )
    {
        puts( "wrong getrusage size or missing counters" );
        return false;
    }
    value.usage.ru_utime.tv_sec = raw.words[0];
    value.usage.ru_utime.tv_usec = raw.words[1];
    value.usage.ru_stime.tv_sec = raw.words[2];
    value.usage.ru_stime.tv_usec = raw.words[3];
#else
    if ( getrusage( RUSAGE_SELF, &value.usage ) != 0 ) return false;
#endif
    if ( !valid_cpu_time( value.usage.ru_utime ) || !valid_cpu_time( value.usage.ru_stime ) )
    {
        puts( "getrusage(RUSAGE_SELF) failed or returned invalid CPU counters" );
        return false;
    }
    if ( !read_clock( clock_kind::monotonic, value.monotonic_us ) ) return false;
    if ( value.monotonic_us < value.earliest_us )
    {
        puts( "monotonic clock went backwards during sampling" );
        return false;
    }
    return true;
}

static int64_t cpu_delta_us( const struct timeval & start, const struct timeval & end )
{
    return ( (int64_t) end.tv_sec - start.tv_sec ) * 1000000 + end.tv_usec - start.tv_usec;
}

enum class phase_result { passed, failed, retry };

static phase_result check_phase( const char * name, const sample & start, const sample & end,
                                 long ticks_per_second, int64_t minimum_us, int64_t maximum_us,
                                 bool expect_cpu_work, bool can_retry )
{
    const int64_t elapsed = end.monotonic_us - start.monotonic_us;
    const int64_t elapsed_ticks = (int64_t) end.ticks - start.ticks;
    const int64_t elapsed_from_ticks = elapsed_ticks * 1000000 / ticks_per_second;
    // Allow two ticks for quantization and extra time between sampling the APIs.
    const int64_t tick_tolerance = 2 * 1000000 / ticks_per_second + 15000;
    if ( end.earliest_us < start.monotonic_us || elapsed < minimum_us || elapsed > watchdog_us || elapsed_ticks <= 0 ||
         elapsed_from_ticks < end.earliest_us - start.monotonic_us - tick_tolerance ||
         elapsed_from_ticks > end.monotonic_us - start.earliest_us + tick_tolerance )
    {
        printf( "%s: monotonic %" PRId64 " us, times() %" PRId64 " us\n",
                name, elapsed, elapsed_from_ticks );
        return phase_result::failed;
    }

    const int64_t user_ticks = (int64_t) end.cpu_ticks.tms_utime - start.cpu_ticks.tms_utime;
    const int64_t system_ticks = (int64_t) end.cpu_ticks.tms_stime - start.cpu_ticks.tms_stime;
    const int64_t user_us = cpu_delta_us( start.usage.ru_utime, end.usage.ru_utime );
    const int64_t system_us = cpu_delta_us( start.usage.ru_stime, end.usage.ru_stime );
    const bool no_cpu = expect_cpu_work && ( user_ticks + system_ticks == 0 || user_us + system_us == 0 );
    const bool backwards = user_ticks < 0 || system_ticks < 0 || user_us < 0 || system_us < 0;
    // A descheduled guest can miss its deadline or receive less than one CPU tick.
    // Require one complete, on-time sample. Never retry a short sleep or broken clock.
    if ( !backwards && can_retry && ( elapsed > maximum_us || no_cpu ) ) return phase_result::retry;
    if ( backwards || no_cpu )
    {
        printf( "%s: times() CPU deltas %" PRId64 "/%" PRId64 " ticks, getrusage() %" PRId64 "/%" PRId64 " us\n",
                name, user_ticks, system_ticks, user_us, system_us );
        return phase_result::failed;
    }
    if ( elapsed > maximum_us )
    {
        printf( "%s: repeatedly late, last duration %" PRId64 " us\n", name, elapsed );
        return phase_result::failed;
    }
    return phase_result::passed;
}

static bool busy_phase( long ticks_per_second, int64_t start_us )
{
    // Use times(NULL) to drive the loop and CLOCK_MONOTONIC to catch stalled ticks.
    const clock_t work_start = times( 0 );
    if ( work_start == (clock_t) -1 )
    {
        puts( "times(NULL) failed at start of busy phase" );
        return false;
    }
    volatile uint32_t work = 1;
    for ( unsigned iterations = 0; ; ++iterations )
    {
        for ( unsigned i = 0; i < 256; ++i )
            work = work * 1664525u + 1013904223u;
        const clock_t now = times( 0 );
        if ( now == (clock_t) -1 || now < work_start )
        {
            puts( "times(NULL) failed or went backwards during busy phase" );
            return false;
        }
        // Coarse ticks can reach the target early. Require both clocks to reach it.
        const int64_t tick_us = ( (int64_t) now - work_start ) * 1000000 / ticks_per_second;
        if ( tick_us >= busy_us || iterations % 16 == 0 )
        {
            int64_t monotonic;
            if ( !read_clock( clock_kind::monotonic, monotonic ) )
                return false;
            if ( tick_us > watchdog_us || monotonic < start_us || monotonic - start_us > watchdog_us )
            {
                puts( "busy phase: clock went backwards or stalled" );
                return false;
            }
            if ( tick_us >= busy_us && monotonic - start_us >= busy_us ) break;
        }
    }
    return true;
}

static bool run_phase( long ticks_per_second, bool busy )
{
    for ( unsigned attempt = 1; ; ++attempt )
    {
        sample start = {}, end = {};
        if ( !take_sample( start ) ) return false;
#ifdef SLEEPTM_RDTSC
        const unsigned long long cycles = __rdtsc();
#endif
        if ( busy )
        {
            if ( !busy_phase( ticks_per_second, start.monotonic_us ) ) return false;
        }
        else
        {
            const struct timespec request = { 0, sleep_us * 1000 };
            if ( nanosleep( &request, 0 ) != 0 )
            {
                printf( "nanosleep failed: errno %d\n", errno );
                return false;
            }
        }
#ifdef SLEEPTM_RDTSC
        if ( __rdtsc() <= cycles )
        {
            puts( "rdtsc did not advance" );
            return false;
        }
#endif
        if ( !take_sample( end ) ) return false;
        const phase_result result = check_phase( busy ? "busy" : "sleep", start, end, ticks_per_second,
                                                 busy ? busy_us : sleep_us - 20000,
                                                 ( busy ? busy_us : sleep_us ) + 100000, busy, attempt < 3 );
        if ( result != phase_result::retry ) return result == phase_result::passed;
    }
}

int main()
{
#if ( defined( __linux__ ) || defined( __mc68000__ ) ) && !defined( WATCOM )
    if ( !check_kernel_layouts() ) return 1;
#endif
    const long ticks_per_second = sysconf( _SC_CLK_TCK );
    if ( ticks_per_second <= 0 )
    {
        printf( "invalid clock tick rate: %ld\n", ticks_per_second );
        return 1;
    }
    printf( "clk_tck / number of linux ticks per second: %ld\n", ticks_per_second );

    // Realtime may step while running. Check its result without using it as a stopwatch.
    int64_t realtime;
    if ( !read_clock( clock_kind::realtime, realtime ) )
        return 1;

    if ( !run_phase( ticks_per_second, false ) || !run_phase( ticks_per_second, true ) )
        return 1;
    puts( "sleepy time ended with great success" );
    return 0;
}
