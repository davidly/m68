// Freestanding probe: only the installed libgcc supplies floating arithmetic.
#include <stdint.h>
struct Record { uint64_t actual, expected, mask; };
static_assert(sizeof(Record) == 24, "probe wire format");
extern "C" { Record results[160]; uint32_t result_bytes; }
extern "C" double fma(double,double,double);
extern "C" float fmaf(float,float,float);
static unsigned count;
// Keep the probe independent of libc even when a compiler copies constant tables.
extern "C" void * memcpy(void *to,const void *from,__SIZE_TYPE__ n) {
    volatile unsigned char *d=(volatile unsigned char *)to;
    const volatile unsigned char *s=(const volatile unsigned char *)from;
    for(__SIZE_TYPE__ i=0;i<n;++i)d[i]=s[i];
    return to;
}
volatile uint64_t doubles[] = {0,0x8000000000000000ULL,0x3ff0000000000000ULL,0xbff0000000000000ULL,0x4008000000000000ULL,0xc008000000000000ULL,0x7ff0000000000000ULL,0xfff0000000000000ULL,1,0x8000000000000001ULL,0x7ff8123456789abcULL,0xfff8123456789abcULL};
volatile uint32_t floats[] = {0,0x80000000U,0x3f800000U,0xbf800000U,0x7f800000U,0xff800000U,0x7fc12345U,0xffc12345U,1,0x80000001U,0x007fffffU,0x00800000U,0x7f7fffffU,0x7f812345U};
static double d(uint64_t u){double x;__builtin_memcpy(&x,&u,8);return x;}
static float f(uint32_t u){float x;__builtin_memcpy(&x,&u,4);return x;}
static uint64_t bits(double x){uint64_t u;__builtin_memcpy(&u,&x,8);return u;}
static void divcase(unsigned a,unsigned b,uint64_t expected,uint64_t mask=UINT64_MAX){
    results[count++]={bits(d(doubles[a])/d(doubles[b])),expected,mask};
}
static void castcase(unsigned n,uint64_t expected,uint64_t mask=UINT64_MAX){
    results[count++]={bits((double)f(floats[n])),expected,mask};
}
extern "C" void probe(){
    const uint64_t ni=0xfff0000000000000ULL,pi=0x7ff0000000000000ULL,nz=0x8000000000000000ULL;
    divcase(5,6,nz);divcase(6,5,ni);divcase(2,7,nz);divcase(7,2,ni);
    divcase(4,7,nz);divcase(7,5,pi);divcase(6,4,pi);divcase(4,6,0);
    divcase(0,3,nz);divcase(1,3,0);divcase(1,2,nz);divcase(0,2,0);
    divcase(2,1,ni);divcase(3,1,pi);divcase(3,0,ni);divcase(2,0,pi);
    divcase(0,0,0x7ff8000000000000ULL,0x7ff8000000000000ULL);
    divcase(6,6,0x7ff8000000000000ULL,0x7ff8000000000000ULL);
    divcase(10,2,0x7ff8000000000000ULL,0x7ff8000000000000ULL);
    divcase(2,11,0x7ff8000000000000ULL,0x7ff8000000000000ULL);
    divcase(8,2,1);divcase(9,2,nz|1);divcase(5,2,0xc008000000000000ULL);
    divcase(4,2,0x4008000000000000ULL);divcase(4,3,0xc008000000000000ULL);
    const uint64_t expected[]={0,nz,0x3ff0000000000000ULL,0xbff0000000000000ULL,pi,ni,
       0x7ff82468a0000000ULL,0xfff82468a0000000ULL,0x36a0000000000000ULL,0xb6a0000000000000ULL,
       0x380fffffc0000000ULL,0x3810000000000000ULL,0x47efffffe0000000ULL,0x7ff02468a0000000ULL};
    for(unsigned n=0;n<14;++n)
        // Signaling/quiet status is not a portable libgcc ABI promise; retain payload.
        castcase(n,expected[n],n==13 ? ~UINT64_C(0x0008000000000000) : UINT64_MAX);
    // Narrowing special values and single-precision division also bypass libc.
    for(unsigned n=0;n<12;++n) {
        const uint32_t narrowed[]={0,0x80000000U,0x3f800000U,0xbf800000U,0x40400000U,0xc0400000U,
            0x7f800000U,0xff800000U,0,0x80000000U,0x7fc091a3U,0xffc091a3U};
        float value=(float)d(doubles[n]);uint32_t actual;__builtin_memcpy(&actual,&value,4);
        results[count++]={actual,narrowed[n],UINT32_MAX};
    }
    const unsigned numerators[]={2,3,4,5,2,3,0,1,2,3,0,4};
    const unsigned denominators[]={5,4,3,2,1,1,3,3,2,2,0,4};
    const uint32_t quotients[]={0x80000000U,0x80000000U,0xff800000U,0xff800000U,
        0xff800000U,0x7f800000U,0x80000000U,0,0x3f800000U,0xbf800000U,0x7fc00000U,0x7fc00000U};
    for(unsigned n=0;n<12;++n) {
        float value=f(floats[numerators[n]])/f(floats[denominators[n]]);
        uint32_t actual;__builtin_memcpy(&actual,&value,4);
        results[count++]={actual,quotients[n],n>=10 ? UINT32_C(0x7fc00000) : UINT32_MAX};
    }
    const unsigned left[]={5,5,4,4,2,3,0,1};
    const unsigned right[]={2,5,3,4,5,4,1,0};
    const uint32_t sums[]={0xff800000U,0xff800000U,0x7f800000U,0x7f800000U,0xff800000U,0x7f800000U,0,0};
    const uint32_t differences[]={0xff800000U,0x7fc00000U,0x7f800000U,0x7fc00000U,0x7f800000U,0xff800000U,0,0x80000000U};
    for(unsigned n=0;n<8;++n) {
        float a=f(floats[left[n]]),b=f(floats[right[n]]);
        float sum=a+b,diff=a-b;uint32_t u,v;
        __builtin_memcpy(&u,&sum,4);__builtin_memcpy(&v,&diff,4);
        results[count++]={u,sums[n],UINT32_MAX};
        results[count++]={v,differences[n],(n==1||n==3)?UINT32_C(0x7fc00000):UINT32_MAX};
    }
    // Narrowing that overflows, rounds, or is tiny, and dividing by zero
    static const uint64_t wide[]={0xfd30000000000003ULL,0x7d1073450afed575ULL,0x47efffffefffffffULL,0x47effffff0000000ULL,
        0x3ff0000010000000ULL,0x3ff0000030000000ULL,0x3690000000000001ULL,0xb690000000000000ULL,0x380fffffffffffffULL,0x36a8000000000000ULL};
    static const uint32_t narrow[]={0xff800000U,0x7f800000U,0x7f7fffffU,0x7f800000U,0x3f800000U,0x3f800002U,1,0x80000000U,0x00800000U,2};
    for(unsigned n=0;n<10;++n) {
        doubles[0]=wide[n];
        float value=(float)d(doubles[0]);uint32_t actual;__builtin_memcpy(&actual,&value,4);
        results[count++]={actual,narrow[n],UINT32_MAX};
    }
    static const uint64_t numerator[]={0x7de11c5ce753a9e3ULL,0xfde11c5ce753a9e3ULL,0x7fefffffffffffffULL,0x0000000000000001ULL};
    for(unsigned n=0;n<4;++n) {
        doubles[0]=numerator[n];
        doubles[1]=0;
        divcase(0,1,n==1 ? ni : pi);
    }
    // Faults of GCC 8.2.0, 16.2.0, or both. See c_tests/m68_ieee_compat.c
    static const uint64_t products[][3]={{UINT64_C(0xbe6e7a506821b489),UINT64_C(0x64e8000000000000),UINT64_C(0xe366dbbc4e194767)},
        {UINT64_C(0x3d16000000000000),UINT64_C(0xfe3b50826ad95de4),UINT64_C(0xfb62c759a975708d)},
        {UINT64_C(0x8380000000000000),UINT64_C(0x00cf000000000000),UINT64_C(0x8000000000000000)},
        {UINT64_C(0x7ff0000000000000),UINT64_C(0x7ff8000000000000),UINT64_C(0x7ff8000000000000)},
        {UINT64_C(0x7fefffffffffffff),UINT64_C(0x4000000000000000),UINT64_C(0x7ff0000000000000)},
        {UINT64_C(0x0000000000000003),UINT64_C(0x3fe0000000000000),UINT64_C(0x0000000000000002)},
        {UINT64_C(0x7ff0000000000000),UINT64_C(0x0000000000000000),UINT64_C(0x7ff8000000000000)}};
    static const uint64_t ratios[][3]={{UINT64_C(0xc1f0000000000000),UINT64_C(0x3c3ffffffffffffb),UINT64_C(0xc5a0000000000003)},
        {UINT64_C(0x2e80000000000007),UINT64_C(0x3fcffffffffffff9),UINT64_C(0x2ea000000000000b)},
        {UINT64_C(0x0000000000000003),UINT64_C(0x4000000000000000),UINT64_C(0x0000000000000002)},
        {UINT64_C(0x7fe0000000000000),UINT64_C(0x3fb0000000000000),UINT64_C(0x7ff0000000000000)}};
    static const uint64_t double_sums[][3]={{UINT64_C(0x8000000000000003),UINT64_C(0x0000000000000000),UINT64_C(0x8000000000000003)},
        {UINT64_C(0x0000000000000000),UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001)},
        {UINT64_C(0x8000000000000000),UINT64_C(0x8000000000000000),UINT64_C(0x8000000000000000)},
        {UINT64_C(0x3ff0000000000000),UINT64_C(0xbff0000000000000),UINT64_C(0x0000000000000000)}};
    static const uint32_t float_products[][3]={{0xbf8de057U,0x03c00000U,0x83d4d082U},{0xb17ffffeU,0x4cc00000U,0xbebffffeU},{0x0e000000U,0x80680000U,0x80000000U},{0x7f7fffffU,0x40000000U,0x7f800000U},{0x00000003U,0x3f000000U,0x00000002U}};
    static const uint32_t float_ratios[][3]={{0x00000003U,0x40000000U,0x00000002U},{0x3f800000U,0x40400000U,0x3eaaaaabU}};
    static const uint32_t float_sums[][3]={{0xbf800005U,0x3f800005U,0x00000000U},{0xfc480000U,0xff7ffff8U,0xff800000U},{0x7f7c76afU,0x7c7ffffbU,0x7f800000U},{0x3f800000U,0xbf800000U,0x00000000U}};
    #define CHECK_DOUBLE(table,op) for(unsigned n=0;n<sizeof(table)/sizeof(table[0]);++n) { \
        doubles[0]=table[n][0];doubles[1]=table[n][1]; \
        results[count++]={bits(d(doubles[0]) op d(doubles[1])),table[n][2],table[n][2]==0x7ff8000000000000ULL ? table[n][2] : UINT64_MAX}; }
    #define CHECK_FLOAT(table,op) for(unsigned n=0;n<sizeof(table)/sizeof(table[0]);++n) { \
        floats[0]=table[n][0];floats[1]=table[n][1]; \
        float value=f(floats[0]) op f(floats[1]);uint32_t actual;__builtin_memcpy(&actual,&value,4); \
        results[count++]={actual,table[n][2],UINT32_MAX}; }
    CHECK_DOUBLE(products,*)
    CHECK_DOUBLE(ratios,/)
    CHECK_DOUBLE(double_sums,+)
    CHECK_FLOAT(float_products,*)
    CHECK_FLOAT(float_ratios,/)
    CHECK_FLOAT(float_sums,+)
    // Only != is true for a NaN. Operands are read again each time so that each comparison is made separately.
    for(unsigned n=0;n<4;++n) {
        doubles[0]=n==1 ? 0x7de0000000000000ULL : 0x7ff8000000000000ULL;
        doubles[1]=n==0 ? 0x3ff0000000000000ULL : n==3 ? 0xfff8000000000000ULL : 0x7ff8000000000000ULL;
        #define LEFT d(doubles[0])
        #define RIGHT d(doubles[1])
        uint32_t flags=(LEFT<RIGHT)|(LEFT<=RIGHT)<<1;
        flags|=(LEFT==RIGHT)<<2;
        flags|=(LEFT>RIGHT)<<3;
        flags|=(LEFT>=RIGHT)<<4;
        flags|=(LEFT!=RIGHT)<<5;
        results[count++]={flags,0x20,UINT32_MAX};
    }
    // 2^-54 remains when the product is exact, and 0 when it's rounded first. A tie plus a tiny value isn't a tie.
    doubles[0]=0x3ff0000002000000ULL;doubles[1]=0xbff0000004000000ULL;
    results[count++]={bits(fma(d(doubles[0]),d(doubles[0]),d(doubles[1]))),0x3c90000000000000ULL,UINT64_MAX};
    floats[0]=0x3f800800U;floats[1]=0x0da24260U;
    float fused=fmaf(f(floats[0]),f(floats[0]),f(floats[1]));uint32_t fused_bits;__builtin_memcpy(&fused_bits,&fused,4);
    results[count++]={fused_bits,0x3f801001U,UINT32_MAX};
    result_bytes=count*sizeof(Record);
}
