#include <string.h>
#include <djl_os.hxx>

struct m68000;

// callbacks when instructions are executed

extern void emulator_invoke_svc( m68000 & cpu );                                                // called when the linux-style syscall instruction is executed
extern void emulator_invoke_68k_trap15( m68000 & cpu );                                         // called when trap #15 is invoked for an IDE68K emulator system call
extern void emulator_invoke_68k_trap2( m68000 & cpu );                                          // called for trap #2 for digital research cp/m 68k bdos calls
extern void emulator_invoke_68k_trap3( m68000 & cpu );                                          // called for trap #3 for digital research cp/m 68k bios calls
extern void emulator_invoke_68k_trap10( m68000 & cpu, uint16_t op );                            // called for a-line trap #10 in original MacOS apps
extern const char * emulator_symbol_lookup( uint32_t address, uint32_t & offset );              // returns the best guess for a symbol name and offset for the address
extern void emulator_hard_termination( m68000 & cpu, const char *pcerr, uint64_t error_value ); // show an error and exit

typedef struct datareg_t
{
    union
    {
        uint32_t l;
        #ifdef TARGET_BIG_ENDIAN
            struct { uint16_t filler_w; uint16_t w; };
            struct { uint8_t filler_b1; uint8_t filler_b2; uint8_t filler_b3; uint8_t b; };
        #else
            uint16_t w;
            uint8_t b;
        #endif
    };
} datareg_t;

struct m68000
{
    bool trace_instructions( bool trace );         // enable/disable tracing each instruction
    void end_emulation( void );                    // make the emulator return at the start of the next instruction
    uint64_t run( void );                          // execute the instruction stream

    m68000( vector<uint8_t> & memory, uint32_t base_address, uint32_t start, uint32_t stack_commit, uint32_t top_of_stack )
    {
        reset( memory, base_address, start, stack_commit, top_of_stack );
    } //m68000

    void reset( vector<uint8_t> & memory, uint32_t base_address, uint32_t start, uint32_t stack_commit, uint32_t top_of_stack )
    {
        memset( this, 0, sizeof( *this ) );
        stack_size = stack_commit;                 // remember how much of the top of RAM is allocated to the stack
        stack_top = top_of_stack;                  // where the stack started
        base = base_address;                       // lowest valid address in the app's address space, maps to offset 0 in mem. If not 0, can't update trap vectors.
        mem = memory.data();                       // save the pointer, but don't take ownership
        mem_size = (uint32_t) memory.size();       // how much RAM is allocated for the 68000
        beyond_mem = mem + memory.size();          // addresses beyond and later are illegal
        membase = mem - base;                      // real pointer to the start of the app's memory (prior to offset)
        sr = 0x2300;                               // set supervisor mode and irq level of 3. all other flags are off
        enforce_pc_sp_constraints = true;          // debug only asserts on values of pc and sp. meaningless after bdos 57

        if ( 0 == base )                           // if not 0, there's no way to address the vector table
        {
            #ifdef TARGET_BIG_ENDIAN
                isp = * (uint32_t *) mem;          // the first 4 bytes of RAM hold the supervisor stack pointer
                pc = * (uint32_t *) ( mem + 4 );   // the next 4 bytes have the boot address
            #else
                isp = flip_endian32( * (uint32_t *) mem );        // the first 4 bytes of RAM hold the supervisor stack pointer
                pc = flip_endian32( * (uint32_t *) ( mem + 4 ) ); // the next 4 bytes have the boot address
            #endif

            aregs[ 7 ] = isp;                      // start out with the supervisor stack
        }

        // after this point, if start is specified it's not a standard 68000 boot sequence. flip into user mode for the app to run.
        // for a standard 68000 boot sequence, pass 0 for start and let the function at vector[1] initialize things.

        if ( 0 != start )
        {
            usp = top_of_stack;                        // points at either the linux startup data or the cp/m 64k return address and base page
            pc = start;                                // app start address
            setflag_s( false );                        // the 68000 boots in supervisor mode, but we're just running an app here not booting an OS
            perhaps_restore_usermode_state();
        }

        tracer.Trace( "pc %x, sr %x, usp %x, isp %x, stack_size %x, base %x, mem_size %x\n", pc, sr, usp, isp, stack_size, base, mem_size );
    } //m68000

    void relax_pc_sp_constraints() { enforce_pc_sp_constraints = false; }

    // addresses to getX/setX should all be word (2-byte) aligned, but the m68k compiler assumes 1-byte alignment works

    inline uint32_t getui32( uint32_t o )
    {
        uint32_t val;
        memcpy( &val, getmem( o ), sizeof( val ) );
        #ifndef TARGET_BIG_ENDIAN
            val = flip_endian32( val );
        #endif
        return val;
    } //getui32

    inline uint16_t getui16( uint32_t o )
    {
        uint16_t val;
        memcpy( &val, getmem( o ), sizeof( val ) );
        #ifndef TARGET_BIG_ENDIAN
            val = flip_endian16( val );
        #endif
        return val;
    } //getui16

    inline uint8_t getui8( uint32_t o ) { return * (uint8_t *) getmem( o ); }

    inline void setui32( uint32_t o, uint32_t val )
    {
        #ifndef TARGET_BIG_ENDIAN
            val = flip_endian32( val );
        #endif
        memcpy( getmem( o ), &val, sizeof( val ) );
    } //setui32

    inline void setui16( uint32_t o, uint16_t val )
    {
        #ifndef TARGET_BIG_ENDIAN
            val = flip_endian16( val );
        #endif
        memcpy( getmem( o ), &val, sizeof( val ) );
    } //setui16

    inline void setui8( uint32_t o, uint8_t val ) { * (uint8_t *) getmem( o ) = val; }

    inline uint32_t get_vm_address( uint32_t offset )
    {
        return base + offset;
    } //get_vm_address

    inline uint8_t * getmem( uint32_t offset )
    {
        #ifdef NDEBUG
            return membase + offset;
        #else
            uint8_t * r = membase + offset;

            if ( r >= beyond_mem )
                emulator_hard_termination( *this, "memory reference beyond address space:", offset );

            if ( r < mem )
                emulator_hard_termination( *this, "memory reference prior to address space:", offset );

            return r;
        #endif
    } //getmem

    bool is_address_valid( uint32_t offset )
    {
        uint8_t * r = membase + offset;
        return ( ( r < beyond_mem ) && ( r >= mem ) );
    } //is_address_valid

    inline uint32_t getoffset( uint32_t address )
    {
        return address - base;
    } //getoffset

    inline void set_supervisor_state()
    {
        if ( !flag_s() ) // if already in supervisor mode then ignore
        {
            usp = aregs[ 7 ];
            aregs[ 7 ] = isp;
            tracer.Trace( "now in supervisor mode, isp %#x, usp %#x\n", isp, usp );
            setflag_s( true );
        }
    } //set_supervisor_state

    datareg_t dregs[ 8 ];
    uint32_t aregs[ 8 ];
    uint32_t pc;

private:
    struct fast_flags;
    template <unsigned H> bool fast_group( uint16_t raw, fast_flags & f );
    uint16_t run_fast( uint64_t & instructions );
    void fast_note_op( uint16_t raw, uint16_t mode, uint16_t reg, fast_flags & f );
    bool fast_control( uint16_t raw, fast_flags & f );
    template <unsigned H, typename T> bool fast_sized( uint16_t raw, fast_flags & f );
    template <unsigned H> bool fast_sized( uint16_t size, uint16_t raw, fast_flags & f );
    bool fast_address_source( uint16_t raw, uint32_t & value, fast_flags & f );
    template <typename T> T fast_read( uint16_t mode, uint16_t reg );
    template <typename T> T fast_load( uint32_t address );
    template <typename T> void fast_store( uint32_t address, T value );
    template <typename T> T fast_dreg( uint16_t reg );
    template <typename T> void fast_set_dreg( uint16_t reg, T value );

    uint16_t sr;                                   // lower 8 bits is ccr (user accessible). upper 8 bits is supervisor only
    uint32_t isp;                                  // interrupt/supervisor stack pointer (ssp == isp on 68000) when executing handlers
    uint32_t usp;                                  // usermode stack pointer

    uint16_t op;                                   // the currently executing opcode found at pc

    uint8_t * mem;                                 // RAM for the 68000 is here
    uint8_t * beyond_mem;                          // first byte beyond the RAM
    uint32_t base;                                 // base address of the process per the elf file
    uint8_t * membase;                             // host pointer to base of vm's memory (mem - base) to make getmem() faster
    uint32_t stack_size;
    uint32_t stack_top;
    uint32_t mem_size;
    bool enforce_pc_sp_constraints;                // after bdos 57 all bets are off for what's legal for pc and sp

    inline void perhaps_restore_usermode_state()
    {
        if ( !flag_s() ) // only call this function when SR may have changed out of supervisor mode
        {
            isp = aregs[ 7 ];
            aregs[ 7 ] = usp;
            tracer.Trace( "now in user mode, isp %#x, usp %#x\n", isp, usp );
        }
    } //perhaps_restore_usermode_state

    inline uint16_t opbits( uint32_t lowbit, uint32_t len ) const
    {
        uint32_t val = ( op >> lowbit );
        assert( 16 != len ); // the next line of code wouldn't work but there are no callers that do this
        return ( val & ( ( 1 << len ) - 1 ) );
    } //opbits

    inline uint16_t opbit( uint32_t bit ) const { return ( 1 & ( op >> bit ) ); }

    // it's counterintuitive (to me) that the 3rd method generates the fastest code on x64 and 68000. msft and gnu++

#if 0 // slowest

    inline void setflag_c( bool f ) { if ( f ) sr |=      1; else sr &= 0xfffe; }
    inline void setflag_v( bool f ) { if ( f ) sr |=      2; else sr &= 0xfffd; }
    inline void setflag_z( bool f ) { if ( f ) sr |=      4; else sr &= 0xfffb; }
    inline void setflag_n( bool f ) { if ( f ) sr |=      8; else sr &= 0xfff7; }
    inline void setflag_x( bool f ) { if ( f ) sr |=   0x10; else sr &= 0xffef; }
    inline void setflag_s( bool f ) { if ( f ) sr |= 0x2000; else sr &= 0xdfff; }
    inline void setflag_t( bool f ) { if ( f ) sr |= 0x8000; else sr &= 0x7fff; }

#endif

#if 0 // slower

    inline void setflag_c( bool f ) { sr &= 0xfffe; if ( f ) sr |=      1; }
    inline void setflag_v( bool f ) { sr &= 0xfffd; if ( f ) sr |=      2; }
    inline void setflag_z( bool f ) { sr &= 0xfffb; if ( f ) sr |=      4; }
    inline void setflag_n( bool f ) { sr &= 0xfff7; if ( f ) sr |=      8; }
    inline void setflag_x( bool f ) { sr &= 0xffef; if ( f ) sr |=   0x10; }
    inline void setflag_s( bool f ) { sr &= 0xdfff; if ( f ) sr |= 0x2000; }
    inline void setflag_t( bool f ) { sr &= 0x7fff; if ( f ) sr |= 0x8000; }

#endif

#if 1 // fastest

    inline void setflag_c( bool f ) { sr &= 0xfffe; sr |= ( 0 != f ); }
    inline void setflag_v( bool f ) { sr &= 0xfffd; sr |= ( ( 0 != f ) << 1 ); }
    inline void setflag_z( bool f ) { sr &= 0xfffb; sr |= ( ( 0 != f ) << 2 ); }
    inline void setflag_n( bool f ) { sr &= 0xfff7; sr |= ( ( 0 != f ) << 3 ); }
    inline void setflag_x( bool f ) { sr &= 0xffef; sr |= ( ( 0 != f ) << 4 ); }
    inline void setflag_s( bool f ) { sr &= 0xdfff; sr |= ( ( 0 != f ) << 13 ); }
    inline void setflag_t( bool f ) { sr &= 0x7fff; sr |= ( ( 0 != f ) << 15 ); }

#endif

    inline void setflags_cx( bool f ) { if ( f ) sr |= 0x11; else sr &= 0xffee; }
    inline void clearflags_cv() { sr &= 0xfffc; }

    inline bool flag_c() { return ( 0 != ( sr &      1 ) ); }
    inline bool flag_v() { return ( 0 != ( sr &      2 ) ); }
    inline bool flag_z() { return ( 0 != ( sr &      4 ) ); }
    inline bool flag_n() { return ( 0 != ( sr &      8 ) ); }
    inline bool flag_x() { return ( 0 != ( sr &   0x10 ) ); }
    inline bool flag_s() { return ( 0 != ( sr & 0x2000 ) ); }
    inline bool flag_t() { return ( 0 != ( sr & 0x8000 ) ); } // t1. t0 is always 0 on a 68000

    // Trace using the current instruction's local decode fields.
    void trace_state( uint16_t hi4, uint16_t op_reg, uint16_t op_mode, uint16_t op_size, uint16_t ea_mode, uint16_t ea_reg );
    void unhandled( void );
    const char * render_flags( void );
    uint8_t effective_value8( uint16_t ea_mode, uint16_t ea_reg, uint32_t x );
    uint16_t effective_value16( uint16_t ea_mode, uint16_t ea_reg, uint32_t x );
    uint32_t effective_value32( uint16_t ea_mode, uint16_t ea_reg, uint32_t x );
    uint32_t effective_address( uint16_t ea_mode, uint16_t ea_reg, uint16_t op_size );
    const char * effective_string( uint16_t ea_mode, uint16_t ea_reg, uint16_t op_size );
    template <bool format>
    uint32_t indexed_address( uint32_t base_value, const char * base_name = nullptr, char * text = nullptr, size_t capacity = 0 );
    void bit_field();
    void compare_and_swap();
    void module_control();
    template <typename T> T do_add( T a, T b, bool setx, bool addx );
    template <typename T> T do_sub( T a, T b, bool setx, bool subx );
    bool check_condition( uint16_t c );
    template < typename T, typename W > void set_flags( T a, T b, T result, W result_wide, bool setx, bool xbehavior, bool addition );
    uint8_t bcd_add( uint8_t a, uint8_t b );
    uint8_t bcd_sub( uint8_t a, uint8_t b );
    void save_rotate( uint16_t ea_reg, uint16_t op_size, uint32_t result );
    bool handle_trap( uint16_t vector, uint32_t pc_return );

    static inline char get_size( uint16_t op_size ) { return ( 0 == op_size ) ? 'b' : ( 1 == op_size ) ? 'w' : ( 2 == op_size ) ? 'l' : '?'; }

    inline void push( uint32_t x )
    {
        aregs[ 7 ] -= 4;
        setui32( aregs[ 7 ], x );
    } //push

    inline uint32_t pop()
    {
        uint32_t result = getui32( aregs[ 7 ] );
        aregs[ 7 ] += 4;
        return result;
    } //pop

    inline void push16( uint16_t x )
    {
        aregs[ 7 ] -= 2;
        setui16( aregs[ 7 ], x );
    } //push16

    inline uint16_t pop16()
    {
        uint16_t result = getui16( aregs[ 7 ] );
        aregs[ 7 ] += 2;
        return result;
    } //pop16

    inline void set_nz8( uint8_t val )
    {
        setflag_n( 0 != ( 0x80 & val ) );
        setflag_z( 0 == val );
    } //set_nz8

    inline void set_nz16( uint16_t val )
    {
        setflag_n( 0 != ( 0x8000 & val ) );
        setflag_z( 0 == val );
    } //set_nz16

    inline void set_nz32( uint32_t val )
    {
        setflag_n( 0 != ( 0x80000000 & val ) );
        setflag_z( 0 == val );
    } //set_nz32

    inline void set_nzcv8( uint8_t val )
    {
        set_nz8( val );
        clearflags_cv();
    } //set_nzcv8

    inline void set_nzcv16( uint16_t val )
    {
        set_nz16( val );
        clearflags_cv();
    } //set_nzcv16

    inline void set_nzcv32( uint32_t val )
    {
        set_nz32( val );
        clearflags_cv();
    } //set_nzcv32
};

