#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include <chrono>
#include <cerrno>
#include <sys/times.h>
#include <sys/resource.h>

#if !defined( WATCOM ) && ( defined( __x86_64__ ) || defined( __i386__ ) )
#define SLEEPTM_RDTSC
#include <x86intrin.h>
#endif

#ifdef __mc68000__ // nanosleep and clock_gettime aren't declared by this old compiler and runtime
extern "C" int nanosleep( const struct timespec * duration, struct timespec * rem );
extern "C" int clock_gettime( clockid_t id, struct timespec * res );
#endif

using namespace std::chrono;

// These are short so the test is fast, but many times longer than a 10ms clock tick and the tolerances below

const uint32_t sleep_ms = 200;
const uint32_t busy_ms = 100;
const uint32_t total_ms = sleep_ms + busy_ms;

// A late wakeup adds to the total. Allow up to five extra 10 ms ticks
// per phase, but only six overall. Keep the early sleep limit at two
// ticks. Check the busy interval too, so delays cannot mask a short loop.
constexpr bool timing_ok( int64_t slept, int64_t elapsed )
{
    return slept >= sleep_ms - 20 && slept <= sleep_ms + 50 &&
           elapsed >= total_ms - 30 && elapsed <= total_ms + 60 &&
           elapsed - slept >= busy_ms - 25 && elapsed - slept <= busy_ms + 50;
}

static_assert( timing_ok( 244, 357 ) && timing_ok( 200, 279 ), "allow scheduling and tick jitter" );
static_assert( !timing_ok( 0, 300 ) && !timing_ok( 250, 300 ) && !timing_ok( 200, 400 ), "reject broken phases" );

uint64_t ns_to_ms( uint64_t ns )
{
    const uint64_t ms_per_ns = 1000000;
    return ( ns + ( ms_per_ns / 2 ) ) / ms_per_ns;
} //ns_to_ms

int main( int argc, char * argv[] )
{
#ifdef SLEEPTM_RDTSC
    unsigned long long start_cycles = __rdtsc();
#endif
    long ticks = sysconf( _SC_CLK_TCK );
    if ( ticks <= 0 )
    {
        printf( "invalid clock tick rate: %ld\n", ticks );
        return 1;
    }
    uint64_t clk_tck = ticks;
    printf( "clk_tck / number of linux ticks per second: %ld\n", ticks );

    high_resolution_clock::time_point tStart = high_resolution_clock::now();

    struct timespec sts_start;
    int result = clock_gettime( CLOCK_REALTIME, &sts_start );
    if ( -1 == result )
    {
        printf( "clock_gettime failed with error %d\n", errno );
        exit( 1 );
    }

    struct tms tstart;
    clock_t cstart = times( &tstart );
    struct timespec request = { sleep_ms / 1000, ( sleep_ms % 1000 ) * 1000000 };
    result = nanosleep( &request, 0 );
    if ( -1 == result )
    {
        printf( "nanosleep failed with error %d\n", errno );
        exit( 1 );
    }

    high_resolution_clock::time_point tAfterSleep = high_resolution_clock::now();

    struct tms tend_sleep;
    clock_t cend_sleep = times( &tend_sleep );
    clock_t cduration = cend_sleep - cstart;
    //printf( "sleep duration %#llx = end %#llx - start %#llx\n", cduration, cend_sleep, cstart );
    //printf( "sleep duration %#llx\n", cduration );
    //printf( "  sleep duration in milliseconds: %llu\n", ( cduration * 1000 ) / clk_tck );
    //printf( "  user time: %llu, kernel time: %llu\n", tend_sleep.tms_utime, tend_sleep.tms_stime );

    struct timespec sts_sleep_end;
    result = clock_gettime( CLOCK_REALTIME, &sts_sleep_end );
    if ( -1 == result )
    {
        printf( "clock_gettime failed with error %d\n", errno );
        exit( 1 );
    }

    unsigned iterations = 0;
    uint64_t busy_work = 0;
    do
    {
        clock_t cbusy_loop = times( 0 );
        clock_t busy_time = ( ( cbusy_loop - cend_sleep ) * 1000 ) / clk_tck;
        if ( busy_time >= busy_ms )
            break;
        // Check occasionally so a stalled times() cannot hang the suite.
        if ( 0 == ( ++iterations % 1024 ) && high_resolution_clock::now() - tAfterSleep > seconds( 1 ) )
        {
            printf( "times() did not advance by %u ms within one second\n", busy_ms );
            return 1;
        }
        busy_work *= busy_time;
        busy_work -= 33;
        busy_work *= 14;
    } while( true );

    high_resolution_clock::time_point tEnd = high_resolution_clock::now();
    int64_t sleepMS = duration_cast<std::chrono::milliseconds>( tAfterSleep - tStart ).count();
    int64_t totalMS = duration_cast<std::chrono::milliseconds>( tEnd - tStart ).count();

    struct timespec sts_end;
    result = clock_gettime( CLOCK_REALTIME, &sts_end );
    if ( -1 == result )
    {
        printf( "clock_gettime failed with error %d\n", errno );
        exit( 1 );
    }

    struct tms tend;
    clock_t cend = times( &tend );
    cduration = cend - cend_sleep;
    //printf( "busy_work value (this will be somewhat random): %#llx\n", busy_work );
    //printf( "  busy duration %#llx = end %#llx - start %#llx\n", cduration, cend, cend_sleep );
    //printf( "  busy duration %#llx\n", cduration );
    //printf( "  busy duration in milliseconds: %llu\n", ( cduration * 1000 ) / clk_tck );
    uint64_t user_ms = ( tend.tms_utime * 1000 ) / clk_tck;
    uint64_t system_ms = ( tend.tms_stime * 1000 ) / clk_tck;
    //printf( "  user time in ms: %llu, kernel time: %llu\n", user_ms, system_ms );

    struct rusage usage;
    result = getrusage( RUSAGE_SELF, &usage );
    if ( -1 == result )
    {
        printf( "getrusage failed with error %d\n", errno );
        exit( 1 );
    }

    user_ms = ( usage.ru_utime.tv_sec * 1000 ) + ( usage.ru_utime.tv_usec / 1000 );
    system_ms = ( usage.ru_stime.tv_sec * 1000 ) + ( usage.ru_stime.tv_usec / 1000 );

    // surely some time was consumed by the busy loop
    bool failed = ( 0 == user_ms && 0 == system_ms );
    if ( failed )
        printf( "getrusage user time in ms: %llu, system time %llu\n", (unsigned long long) user_ms, (unsigned long long) system_ms );

    if ( !timing_ok( sleepMS, totalMS ) )
    {
        printf( "chrono: sleep %lld ms, total %lld ms (expected %u + %u ms)\n",
                (long long) sleepMS, (long long) totalMS, sleep_ms, busy_ms );
        failed = true;
    }

    uint64_t cgt_start = ( ( (uint64_t) sts_start.tv_sec * 1000 ) + ns_to_ms( sts_start.tv_nsec ) );
    uint64_t cgt_sleep_end = ( ( (uint64_t) sts_sleep_end.tv_sec * 1000 ) + ns_to_ms( sts_sleep_end.tv_nsec ) );
    uint64_t cgt_end = ( ( (uint64_t) sts_end.tv_sec * 1000 ) + ns_to_ms( sts_end.tv_nsec ) );

    int64_t cgt_sleep_duration = (int64_t) cgt_sleep_end - (int64_t) cgt_start;
    int64_t cgt_duration = (int64_t) cgt_end - (int64_t) cgt_start;
    if ( !timing_ok( cgt_sleep_duration, cgt_duration ) )
    {
        printf( "clock_gettime: sleep %lld ms, total %lld ms (expected %u + %u ms)\n",
                (long long) cgt_sleep_duration, (long long) cgt_duration, sleep_ms, busy_ms );
        failed = true;
    }

#ifdef SLEEPTM_RDTSC
    unsigned long long end_cycles = __rdtsc();
    if ( end_cycles <= start_cycles )
    {
        failed = true;
        printf( "rdtsc end cycles %#llx not greater than start cycles %#llx\n", end_cycles, start_cycles );
    }
#endif

    if ( failed )
        return 1;

    printf( "sleepy time ended with great success\n" );
    return 0;
} //main
