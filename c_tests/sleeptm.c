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
    high_resolution_clock::time_point tStart = high_resolution_clock::now();

    struct timespec sts_start;
    int result = clock_gettime( CLOCK_REALTIME, &sts_start );
    if ( -1 == result )
    {
        printf( "clock_gettime failed with error %d\n", errno );
        exit( 1 );
    }

    //printf( "this test should take about %u milliseconds to complete\n", total_ms );
    uint64_t clk_tck = sysconf( _SC_CLK_TCK );
    printf( "clk_tck / number of linux ticks per second: %llu\n", clk_tck );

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

    uint64_t busy_work = 0;
    do
    {
        clock_t cbusy_loop = times( 0 );
        clock_t busy_time = ( ( cbusy_loop - cend_sleep ) * 1000 ) / clk_tck;
        if ( busy_time >= busy_ms )
            break;
        busy_work *= busy_time;
        busy_work -= 33;
        busy_work *= 14;
    } while( true );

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
    if ( 0 == user_ms && 0 == system_ms )
        printf( "getrusage user time in ms: %llu, system time %llu\n", user_ms, system_ms );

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

    // cut precision some slack

    if ( sleepMS < sleep_ms - 20 || sleepMS > sleep_ms + 20 || totalMS < total_ms - 20 || totalMS > total_ms + 20 )
        printf( "milliseconds sleeping using chrono (should be ~%u) %llu, milliseconds total (should be ~%u): %llu\n", sleep_ms, sleepMS, total_ms, totalMS );

    uint64_t cgt_start = ( ( (uint64_t) sts_start.tv_sec * 1000 ) + ns_to_ms( sts_start.tv_nsec ) );
    uint64_t cgt_sleep_end = ( ( (uint64_t) sts_sleep_end.tv_sec * 1000 ) + ns_to_ms( sts_sleep_end.tv_nsec ) );
    uint64_t cgt_end = ( ( (uint64_t) sts_end.tv_sec * 1000 ) + ns_to_ms( sts_end.tv_nsec ) );

    uint32_t cgt_sleep_duration = (uint32_t) ( cgt_sleep_end - cgt_start );
    uint32_t cgt_duration = (uint32_t) ( cgt_end - cgt_start );

    if ( cgt_sleep_duration < sleep_ms - 20 || cgt_sleep_duration > sleep_ms + 30 || cgt_duration < total_ms - 20 || cgt_duration > total_ms + 40 )
    {
        printf( "millisecond sleep duration using clock_gettime (should be about %u ms): %lu\n", sleep_ms, cgt_sleep_duration );
        printf( "millisecond duration using clock_gettime (should be about %u ms): %lu\n", total_ms, cgt_duration );
    }

#ifdef SLEEPTM_RDTSC
    unsigned long long end_cycles = __rdtsc();
    if ( end_cycles <= start_cycles )
        printf( "rdtsc end cycles %#llx not greater than start cycles %#llx\n", end_cycles, start_cycles );
#endif

    printf( "sleepy time ended with great success\n" );
    return 0;
} //main
