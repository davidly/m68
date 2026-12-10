// Run at every optimization level: shallow/deep windows, cleanup, and rethrow.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdexcept>

static void check( bool ok, const char * label )
{
    if ( !ok ) { fprintf( stderr, "tunwind failed: %s\n", label ); exit( 1 ); }
}

struct State
{
    int destroyed = 0, caught = 0;
    int seen[ 41 ] = {};
    const void * exception = 0;
};

struct Failure : std::runtime_error
{
    uint32_t tag;
    Failure() : std::runtime_error( "window unwind" ), tag( 0x89abcdefu ) {}
};

struct Guard
{
    State & state;
    int level;
    uint32_t canary;
    Guard( State & s, int n ) : state( s ), level( n ), canary( 0x12345678u ^ n ) {}
    ~Guard()
    {
        check( canary == ( 0x12345678u ^ level ), "cleanup local value" );
        check( state.destroyed == level, "reverse destructor order" );
        check( 0 == state.seen[ level ]++, "destructor exactly once" );
        ++state.destroyed;
    }
};

__attribute__((noinline)) static void unwind( int depth, State & state )
{
    Guard guard( state, depth );
    uint32_t value = 0x10203040u ^ ( depth * 97u );
    // Keep an actual computed value live across the throwing call.
    __asm__ volatile( "" : "+r"( value ) );
    try
    {
        if ( depth ) unwind( depth - 1, state );
        else throw Failure();
        check( false, "throw must leave the call" );
    }
    catch ( const Failure & error )
    {
        check( value == ( 0x10203040u ^ ( depth * 97u ) ), "local survives unwind" );
        check( error.tag == 0x89abcdefu && !strcmp( error.what(), "window unwind" ), "exception payload" );
        if ( !state.exception ) state.exception = &error;
        check( state.exception == &error, "rethrow preserves identity" );
        ++state.caught;
        throw;
    }
}

int main()
{
    const int depths[] = { 0, 3, 12, 40 };
    for ( int round = 0; round < 3; ++round )
        for ( int depth : depths )
        {
            State state;
            bool caught = false;
            try { unwind( depth, state ); }
            catch ( const Failure & error )
            {
                caught = true;
                check( state.exception == &error && error.tag == 0x89abcdefu, "outer catch" );
            }
            check( caught, "catch reached" );
            check( state.caught == depth + 1 && state.destroyed == depth + 1, "all frames unwound" );
            for ( int n = 0; n <= depth; ++n ) check( state.seen[ n ] == 1, "all guards destroyed" );
        }
    puts( "tunwind completed with great success" );
}
