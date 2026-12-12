// Freestanding probe: only the installed libgcc supplies floating arithmetic.
#include <stdint.h>
struct Record { uint64_t actual, expected, mask; };
static_assert(sizeof(Record) == 24, "probe wire format");
extern "C" { Record results[96]; uint32_t result_bytes; }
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
    result_bytes=count*sizeof(Record);
}
