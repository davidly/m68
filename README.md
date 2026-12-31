# m68
m68 runs 68000 Linux elf, Motorola hex, and CP/M 68K binaries on Windows, macOS, and Linux.

m68 loads binaries into memory then emulates the Motorola 68000 and required system calls to execute them. 

The application emulator also accepts selected later instructions, including
EXTB.L, LINK.L, RTD, PACK, UNPK, CMP2, CHK2, MOVE from CCR, TRAPcc and all
eight 68020 bit-field operations. MULS.L and MULU.L support 32-bit and
64-bit products. CAS supports byte, word and longword operands. CAS2
supports word and longword pairs. Each compare-and-swap runs in one
guest instruction on the single emulated CPU.

CALLM and RTM support type-zero modules with stack or indirect arguments.
Descriptors requiring external access-level hardware raise a format error
when a guest vector is available. Indexed operands support scale factors
1, 2, 4 and 8, full extension words, and preindexed and postindexed
memory indirection.
BRA, BSR and conditional branches use the 68020 convention where an
encoded displacement byte of `$ff` selects a 32-bit displacement.
Exception frames still follow the 68000 layout. Run
`python3 tests/test_fast_path.py` to check both CPU decoders.

C and C++ programs in the c_tests folder can be built with a 68000 cross compiler on most platforms. On Linux, use `./buildgcc-linux.sh` for the tested GCC 16.2.0 toolchain (details below). I've run buildgcc-8.2.0.sh on Windows 11 running on AMD64 and Ubuntu running 
on both Arm64 and AMD64 to build the GNU gcc 8.2.0 cross compiler. See [Building GCC for 68000](http://www.aaldert.com/outrun/gcc-auto.html#:~:text=I've%20made%20the%2068000%20cross%20compiler%20build,have%20MinGW/MSYS%20installed%2C%20and%20have%20an%20internet) for details. 

On Apple Silicon macOS, `buildgcc-macos.sh` builds a native 68000 cross-compiler; see the setup instructions below. On Raspberry Pi 5, the Linux Arm64 cross-compiler can be used.

I also tested with gcc 13.2.0 built from [https://github.com/haarer/toolchain68k](https://github.com/haarer/toolchain68k) on Windows for AMD64 and Ubuntu for AMD64 and Arm64. It almost certainly works on other platforms as well. The Ubuntu Arm64 cross compiler works on the Raspberr PI 5 as well.
One thing that doesn't work with 13.2.0 is the test application ttypes.c, which causes gcc to go into an infinite loop. I've used an ifdef to remove the offending lines. Lots of other compilers have no problem with ttypes.c.

The build scripts m.bat and m.sh in the c_tests folder can be used to build samples on Windows, macOS, and Linux.
mm68.bat and mm68.sh build the m68 emulator targeting the 68000 so the emulator can run itself recursively.
mall.bat and mall.sh build all of the test apps.

The test apps in the c_tests folder build with newlib and have the required BSP stubs for newlib to call into
Linux-like system calls emulated by m68. m68start.s has the assembly code that initializes newlib
then calls main(). newlib68.c has the small wrappers that are called by newlib then make Linux-style
system calls into the m68 emulator via the Trap insruction. It's required to link these two object
files with your C apps for them to link and run.

m68 can also load and run CP/M 68K .68k binary files. The cpm folder has the Digital Research C compiler, assembler, and linker along with some test .c and .s apps that can be built and run.
Those tools all run in m68 along with the binaries they produce. Same for the Pascal and BASIC compilers in the mtpascal and CB68 folders. The DDT debugger works in the emulator including
instruction tracing and breakpoints.

CP/M apps can take their console input from a file or pipe. When that input runs out, an app
waiting for a key ends as if it had exited, rather than waiting forever. That includes an app that
has read some of the input and then polls for more. An app that polls for a key without ever
reading one (to check for an abort key, say) keeps running when stdin is empty.

`python3 cpm/test_ddt.py` runs an automated session with the shipped `DDT.68K`:
it loads a generated program, hits two breakpoints, checks instruction restoration,
single-steps and traces a subroutine, edits a register and memory, and checks the
illegal-instruction diagnostic. It verifies register/stack restoration and actual
illegal-instruction and trace exceptions in m68's log. The CP/M `runall.sh` and
`runall.bat` include this check. Use `--output-dir ddt-session` to retain the input,
transcript, generated program, and trace; no historical compiler is required.

Trap 0 is used for linux-style syscalls, trap 2 and trap 3 are used for CP/M 68K, and Trap 15 is used to mimic the Peter J. Fondse 68k emulator

I've built and tested m68 on Amd64 on Windows and Ubuntu as well as Arm64 on Raspberry PI OS, Ubuntu, and macOS. Tested on a Arm32 Raspberry PI 4. It also builds with GCC targeting 68000 (mm68.bat/mm68.sh in c_tests) and that runs in any other build of m68 recursively. I've also tested on RISC-V 64 using hardware running Debian and in the RVOS emulator.

M68 can run the NTVAO 6502 + Apple 1 emulator built for 68000 targeting Linux. Same for NTVCM (Z80 + CP/M 2.2), NTVDM (8086 + DOS 3.3), ARMOS (Arm64 + Linux), x64os/x32os (AMD64/x86 + Linux), SPARCOS (Sparc v8 + Linux), and RVOS (RISC-V + Linux). All of these can be found in sister repos.

All test cases can run with plain m68, m68 nested in itself, or m68 running in ARMOS or RVOS for versions built for Arm64 or RISC-V 64.

usage: M68 <M68 arguments> <executable> <app arguments>
   
       arguments:    -e     just show information about the elf executable; don't actually run it
                     -h:X   # of meg for the heap (brk space). 0..1024 are valid. default is 40
                     -i     if -t is set, also enables instruction tracing with symbols.
                     -l     when a LF (10) is output, allow Windows to add a CR (13) beforehand
                     -m:X   # of meg for mmap space. 0..1024 are valid. default is 40. 0 for CP/M.
                     -p     shows performance information at app exit
                     -t     enable debug tracing to m68.log
                     -v     used with -e shows verbose information (e.g. symbols)

files:

   * m68.cxx:      Loads programs and OS services (Linux-style syscall() or CP/M 68K BDOS) from apps
   * linuxem.h:    Defines syscall IDs. Same values as for RISC-V 64 and Arm64.
   * m68000.cxx:   Emulates a 68000
   * m68000.hxx:   Header for the 68000
   * djl_con.hxx:  Console / terminal related functionality
   * djl_mmap.hxx: Support for mmap syscalls.
   * djl_os.hxx:   Abstracts various OS, CPU, and compiler-specific concepts
   * djltrace.hxx: Used for tracing status and instructions
   * m.bat/m.sh: Builds debug versions of m68 on Windows or Linux/macOS
   * mr.bat/mr.sh: Builds release versions of m68 on Windows or Linux/macOS
   * runall.bat/runall.sh: Runs test apps in c_tests to validate m68. Use argument "nested" to run the 68000 c_tests\m68.elf in the native m68.
   * baseline_test_m68.txt: Expected results of runall.bat/runall.sh test scripts
   * mgr.bat/mclr.bat: Builds m68 on Windows using gcc and clang. clang and gcc versions of m68 are about 14% faster than msft C++.
   * words.txt:    Dictionary file for the AN test app

Test files in the hexapps folder are Motorolla hex files generated by Peter J. Fondse's 68000 IDE + emulator. More information is here: [m68k](https://grvc.us.es/FC_grado/docs/practicas/P5/IntroSimulador.pdf)

c_tests folder (test apps + newlib stubs with Linux syscall support)

   * m68start.s:  _start and syscall() for C/C++ apps built with newlib
   * newlib68.c:  stubs called by newlib() for primitives including exit, open, close, etc. Also, printf/sprintf/fprintf overrides of newlib that support floating point (%f, %lf), 8-byte integers (%lld), and size_t integers (%zd).
   * m.bat/m.sh:  builds C++ apps on Windows and Linux
   * mm68.bat/mm68.sh: builds the m68 emulator for the 68000 to run nested as another test case.
   * mall.bat/mall.sh: builds all test apps on Windows/Linux
   * ma.bat/ma.sh: builds .s 68000 assembly file apps
   * *.c:         various test apps in C and C++. All are built as C++.
   * tbcd.s:      validates the 3 68000 BCD instructions
   * tshift.s, taddsubm.s, tea.s, tt68.s, ttt68u.s, tchk.s: other test cases written in assembly, generally for when C can't validate instrutcions.

cpm folder:

   * standard distribution of the Digital Research C compiler, assembler, and linker with support files
   * e.c, sieve.c, tm.c, ttt.c: apps that can be built with the C compiler running in m68
   * ttt68u.s: a 68000 assembly version of ttt with loops unrolled for performance.
   * e68.s and sieve68.s: 68000 assembly versions of these benchmarks
   * tchk.s: validates the chk instruction since I can't get the compilers to generate code using it
   * dump.c, find.c, reloc.c (with cout.h and machine.h): Digital Research utilities from the CP/M-68K v1.2 sources, built and run by the regression tests
   * test.c, test2.c, prtftest.c, stjptst.c, streamio.c (with test.h and bugdefs.h): Digital Research's compiler and C runtime tests, also run by the regression tests. test.c reports "error 208" because this folder's v1.3 CLIB gives the ldiv remainder the dividend's sign; the v1.2 CLIB doesn't, and test.c passes cleanly in the cpmcv12 folder.
   * pip.sa, pipsub.sa, stat.sa, statsub.sa, eds.sa, edl.sa, ut68k.sa and the *build.doc files: PL/M sources for PIP, STAT, and ED, for reference only since there is no PL/M compiler here. copy.c (a disk copier) is also source only.
   * m.bat/m.sh: builds C apps
   * ma.bat/ma.sh: builds .s assembly apps that link with the C runtime
   * maa.bat/maa.sh: builds .s assembly apps that don't require the C runtime
   * mf.bat/mf.sh: builds C apps that use floating point
   * mall.bat/mall.sh and runall.bat/runall.sh: builds and runs all test cases

cpmcv11 and cpmcv12 folders:

   * older versions of the C compiler. v11 can't build and/or run some of the tests. The C runtime has a stack corruption when using printf.
   * these compilers generate slower code than the one in the cpm folder. None of the compilers work with floating point.
   * cpmcv12 also builds and runs test.c, Digital Research's compiler test from the v1.2 sources, which passes with the v1.2 CLIB.

mtpascal folder:

   * standard distribution of the Digital Research MT Pascal compiler
   * e.pas, sieve.pas, ttt.pas: apps that can be built with the Pascal compiler running in m68
   * m.bat/m.sh: builds Pascal apps
   * mall.bat/mall.sh and runall.bat/runall.sh: builds and runs all test cases

cb68 folder:

   * standard distribution of the Digital Research BASIC compiler
   * DDT.68K and DDT68000.68K: debugger
   * e.bas, sieve.bas, ttt.bas: apps that can be built with the BASIC compiler running in m68
   * m.bat/m.sh: builds BASIC apps
   * mall.bat/mall.sh and runall.bat/runall.sh: builds and runs all test cases

com folder: (More information about COM can be found here: [https://github.com/johnsonjh/com-cpm/tree/master/COM](https://github.com/johnsonjh/com-cpm/tree/master/COM))

   * COM.68K: CP/M v2.2 + 8080 emulator for CP/M 68K. I've tested it running in m68 using a variety of CP/M v2.2 tools in my cpm_compilers repo.
   * MBASIC.COM: Microsoft BASIC interpreter
   * TTT.BAS/E.BAS/ASCIIART.BAS/SIEVE.BAS/HELLO.BAS: various test programs for mbasic.
   * TTTCPM.COM: cp/m 2.2 app to prove you can't win at tic-tac-toe  
   * COM.68K running in m68 was tested with Wordstar as well.
   * COM.68K doesn't compute the Parity Even flag for the 8080 correctly with the ADI instruction. Sources for the newer version rewritten in C appear to fix this bug.
   * The Parity Even bug means that apps generated by the Manx C Vers. 1.06D 8080 compiler (and other versions) fail to run correctly.
 
ntvcm folder:

   * mntvcm.bat: Windows build script for my ntvcm repo. ntvcm gives full Z80 + CP/M 2.2 emulation running inside of m68.
   * tested with a Z80 validation app and a variety of cp/m 2.2 apps including Wordstar. Plus 77 CP/M compilers and interpreters.

ntvao folder:

   * mntvao.bat: Windows build script for my ntvao repo. ntvao is an Apple 1 emulator with WozMon and WozBasic
   * validated with assembly, C, and BASIC apps along with a 6502 instruction validation app.

rvos folder:

   * mrvos.bat: Windows build script for my rvos repo. rvos is a RISC-V 64 + Linux emulator.
   * validated running the rvos test suite in that repo with rvos running in m68.

svsfor and svspas folders:

   * Silicon Valley Software FORTRAN and Pascal compilers
   * *.sh and *.bat: scripts to build and run test apps
   * e.pas, ttt.pas, sieve.pas, mm.pas, e.for, ttt.for, sieve.for, mm.for: test apps

forth83 folder:

   * 68000 Forth 83 version 2.1.0
   * m.bat/m.sh: invokes the interpreter for a Forth file
   * e.f, sieve.f, ttt.f: sample Forth apps
   * runall.bat/runall.sh: runs all of the sample Forth apps
   * this does not run on physical CP/M 68K machines that don't make address 0x500 available. F83.68K is non-relocatable and must load there.
   
   [relocatable f86](https://www.forth.org/fd/FD-V09N6.pdf) describes how to hack f83.68k to run on such hardware, but this impacts performance of the interpreter.
    
elfto68k folder:

   * converts Linux-style 68000 ELF executables to CP/M 68K .68K executables
   * tested most of the .c apps in c_tests except those that require more RAM than my hardware has, directories, or a real-time clock.
   * elfto68k.cxx: converts .elf files built for 68000 with a newlib BSP targeting CP/M 68K and linked statically.
   * m.bat/m.sh: builds elftl68k
   * nlcpm.c implements a newlib BSP targeting CP/M 68K
   * startcpm.s: implements assembly portions of the newlib BSP targeting CP/M 68K
   * mt.bat/mt.sh: builds a single test app
   * runall.bat/runall.sh: builds and runs the test apps in m68
   * words.txt: support file for the an.c test app

aztec68k folder: (requires a DOS emulator to run, such as [https://github.com/davidly/ntvdm](https://github.com/davidly/ntvdm))

   * Aztec C68K 3.6b Rom 6-6-88  Copyright 1982-88 Manx Software Systems, Inc.
   * Stock distribution that can be found in many places on the internet.
   * I added the tests folder that contains CP/M 68K C runtime support: .begin startup, console, and file I/O.
   * The tests folder also includes C test cases for the compiler and C runtime.
   * This compiler is old and requires use of the K&R syntax, but floating point works, making it better than the other C compilers.
   * It also generally generates faster and smaller binaries than the C compiler that's part of CP/M 68K. See the table below.
   * This is a cross-compiler that runs on MS-DOS. Build scripts assume that ntvdm is in the path.

aztec68k_5.2a folder: same as aztec68k but for a later version of the compiler.

notes/bugs:

    * Unlike the 68000, addresses aren't limited to 24 bits. Data in the high bits will be used as part of the address.

compiler and assembler benchmark performance:

   * source code, tools, and build scripts for all benchmarks are in this repo
   * DR = Digital Research
   * SVS = Silicon Valley Software
   * g++ = GNU C++ cross compiler m68k-elf-gcc (GCC) 8.2.0. Optimization level -O2 (-O3 generates faster code but it's often much larger)
   * ms = milliseconds
   * DR C v1.3 has text in cp68.68k that indicates v1.2, but it ships with CP/M 68K v1.3
   * Dr C v1.1 initializes all free RAM to 0 on app startup; other compilers don't generate such code. m68 has a minimum of 1MB of heap space it initializes.
   * times on the 68008 are with CP/M 68K and include significant (often relocatable) binary load times. These load times dominate overall runtimes.
   * much of the g++ e benchmark instruction count is consumed by division calculations on full 32-bit integers. Other implementations use the 68000 div instruction for 32 over 16 bit quantities.
   * Forth is interpreted, not compiled
   * f83.68k won't load on my CP/M 68K device. The start address is 0x500, which is reserved on that machine. There is a documented hack available, but it changes performance.
   * the BA compiler only supports 4-byte integers, which dramatically slows 68008 performance.
   * assembly code always wins, though on hardware it's especially true due to smaller binary sizes.

<img width="2297" height="724" alt="table" src="https://github.com/user-attachments/assets/75bb3119-eebf-4a52-90ba-77c30a857d19" />


   

## macOS Apple Silicon cross-compiler

The checked-in builder produces native macOS GCC 8.2.0 and binutils 2.32 tools targeting `m68k-elf`, with newlib 3.1.0 and the C++ runtime. It verifies downloaded archive checksums and applies the Darwin host/page-alignment fixes needed on Apple Silicon. The C test scripts link the project's startup and syscall adapters for m68; this is a newlib toolchain rather than Linux/glibc.

Install Xcode Command Line Tools and the Homebrew prerequisites, then build from the checkout:

```sh
xcode-select --install # If developer tools are not already installed.
brew install gcc@14 make gmp mpfr libmpc
cd ~/github/m68
JOBS=4 bash buildgcc-macos.sh
./mr.sh
bash c_tests/m.sh e 2 8.2.0
./m68 c_tests/e.elf
```

The default installation is `$HOME/outrun/8.2.0`. The Bash test scripts discover it automatically on macOS, so a PATH change is unnecessary. `BUILD_DIR` changes the build/download directory (default `gcc-temp-macos`); `PREFIX` changes the installation prefix. When using a custom prefix, set `GCCPATH` to that same prefix when building tests. `CC`/`CXX` can override the native Homebrew GCC 14 used to build the cross-compiler. Keep the build directory to resume completed stages; build logs are in its `logs` folder.

Build the C/C++ tests at all five optimization levels with:

```sh
M68_GCC_VERSION=8.2.0 bash c_tests/mall.sh
```

Use `bash c_tests/mall.sh 2 8.2.0` to build a single level. `elfto68k` builds and tests CP/M guests separately. Its `runall.sh` accepts `normal` or `nested`, followed by the optimization level and GCC version. The converted suite defaults to `-O1` (also in `runall.bat`) to reduce build time. With GCC 8.2.0, `ttypes` adds `-finline-small-functions -ftree-vrp` because the compiler's `xfgnulib` mishandles conversion of `LDBL_MIN` to `double` in out-of-line long-double comparisons at plain `-O1`. Inlining avoids that path. It also turns off or limits several slow optimization passes that don't change the results, so it compiles faster. With GCC 16.2.0, `ttypes` uses `-O0`. An explicit optimization argument still selects the suite level, subject to these `-O1` exceptions.


## Parallel regression tests

Python 3.7 or newer runs the regression tests on macOS, Linux, and Windows.
Build the emulator and guest test binaries first using the instructions above.
From the repository root:

```sh
python3 runall.py -j 4
python3 runall.py --only nantst --opt fast -j 4
python3 runall.py --suite c --no-compare -j 4
python3 runall.py --list
```

On Windows use `py -3 runall.py` (or `python runall.py`). Existing `runall.sh`
and `runall.bat` commands are thin launchers and forward their arguments.
Python owns the test lists, scheduling, output collection, and baseline comparison;
there is no separate shell/batch test list. `test_suites.json` defines this
repository's suites. The identical `runall.py` engine is vendored in each emulator
repository so normal testing needs no sibling checkout or Python packages.

The default worker count is the smaller of eight and the CPU count. Output is
collected in the original test order, regardless of completion order. The
`scheduling` policies in `test_suites.json` identify filesystem readers, writers,
and tests that can run freely. Writers that share a fixture group retain their
original order. Different fixture groups (for example `trw.dat`, `trw2.dat`, and
`sorted.txt`) can overlap, as can unrelated CPU tests. Directory scanners read
all fixture groups and exclude writers, while other readers can overlap them.
Waiting for a resource does not occupy a worker, so the scheduler can run
independent tests further down the queue.

`sleeptm` runs in parallel: its busy loop stops after elapsed wall time, so it
does not require a dedicated core. Explicit barriers still drain the pool.
Interactive terminal checks with no fixture dependencies run alone at the end,
so they do not delay independent compiler suites; their transcript entries stay
in the original order. Terminal cases with explicit barriers or fixture
dependencies keep those ordering constraints. Scripts retain a global barrier unless their segment
explicitly sets `serial: false` and has an audited scheduling policy.
Noninteractive terminal tests are skipped without draining it. A checkout lock
prevents two runners from modifying the same fixtures simultaneously. `--list` shows resource constraints and global barriers.
Profiles without an audited scheduling policy retain the conservative legacy behavior.

The original transcript filenames and baselines are retained. Each transcript
also has a `.stderr` companion, and mismatches produce a `.diff`. A JSON results
report records test status, commands, exit codes, and duration. Comparison
normalizes checkout prefixes, inherited host timezone observations, address fields,
and file-search metadata; filenames and source sizes remain checked. Optional
termios header features accept only their known constant values. m68's compiler
transcript also ignores blank lines in legacy compiler banners.

The deliberately overflow-heavy `ttypes` test documents compiler-dependent
results. Comparison permits bounded float rounding (relative tolerance `2e-6`)
and `sumB` variations for its affected `int32/int16`, `uint32/int32`, and
`uint64/float` pairs, while preserving the operation, types, dimensions, other
integer totals, and row count. Rust's `r32 acos` display permits `1e-6` relative
rounding. These are specific field rules, not a general numeric tolerance;
NaN/infinity, signed zero, missing rows, matrix results, and other output remain
strict. The JSON report records accepted numeric-line counts, and raw transcripts
retain the original values.

`--output-dir PATH` places reports outside the checkout. A nonzero runner exit
status indicates execution failures or remaining baseline differences.

`--only` accepts an application name or test-name glob (quote globs in the shell).
`--opt` selects optimization levels; both options disable full-suite baseline
comparison because they produce partial transcripts. Repeat `--suite` to select
multiple suites; use `--list` to inspect their tests. `--no-compare` checks execution
without comparing historical output. Missing binaries fail by default;
`--skip-missing` explicitly reports them as skipped. `--timeout SECONDS` limits
each process and kills its process tree on expiry; the default is unlimited.

The default run also discovers every `tests/test_*.py` module in the `unit`
suite. Failures fail the overall command; optional dependencies and platform
checks retain their prerequisite skips. `--suite unit` runs only Python tests;
`--skip-unit-tests` runs only guest regressions. Both options also work with
`runall.bat`. Modules in a unittest segment's `opt_in_modules` run only when
named with `--enable-unit-test MODULE` (repeatable); `--list` shows them.
`test_matrix_sqrt` is opt-in because it compiles `c_tests/mm.c` natively with
a sanitizer, which can take minutes on small hosts under a parallel run.
Unit diagnostics and status appear under `tests/unit_tests.txt`,
`tests/unit_tests.txt.stderr`, and `runall_results.json` (or `--output-dir`).
Unit diagnostics have no
historical baseline; guest transcripts and baseline checks are retained.

Audited modules that use isolated fixtures start alongside guest work in the
same worker pool. New modules stay behind guest execution until audited in
`guest_safe_modules`. Modules that modify shared artifacts remain isolated;
m68's Aztec startup tests stay exclusive. Its matrix methods stay together
because their compiler script writes a shared startup object.
Selected modules with independent methods are split into separate Python
processes (`split_modules`); discovery still finds every method automatically,
and unittest initializes its fixtures in each process. Other modules keep their
class fixtures together. Reports retain their original order.

`-j` defaults to all CPUs available to the process, respecting CPU affinity
where supported; `-j N` sets an explicit worker count. Long random-program
checks compile their fast and reference harnesses concurrently when more than
one worker is available. Coverage and corpus sizes remain unchanged.

The positional emulator selection is retained, for example `python3 runall.py nested`
or `python3 runall.py rvos` where supported by the built guest emulators. `native`
executes test binaries directly on a compatible host. `--emulator PATH` overrides
the executable, and repeatable `--emulator-arg=-h:200` supplies arguments.

Runner scheduling, ordering, fixtures, failure handling, and timeout behavior can
be checked without building guest programs:

```sh
python3 -m unittest discover -s tests -p test_runall.py
```

The legacy compiler suites (such as CP/M and Pascal) run as jobs that
invoke their existing platform-specific build/run scripts. Each folder's build/run
sequence stays together, while different folders can run in parallel. CP/M also
locks the shared BASIC code-generation output and its nested test binary. Those subordinate
scripts retain their existing compiler and utility dependencies; the Python
runner consolidates the emulator-level orchestration, not those build systems.


### CP/M process completion

CP/M BDOS System Reset, BIOS cold/warm boot, and return through the loader's
initial return address complete successfully without interpreting scratch D0/D1
registers as exit codes. They preserve a return code explicitly set through the
existing BDOS 108 extension. Linux-style exit syscalls still use their explicit
exit argument. After building m68, run the shutdown regression tests with
`python3 -m unittest discover -s tests -p test_cpm_exit.py`.


### Converted ELF and historical Aztec regression suites

The overall Python runner includes `elfto68k/runall.sh`,
`aztec68k/tests/runall.sh`, and `aztec68k_5.2a/tests/runall.sh` (their `.bat`
counterparts on Windows). Each build/run sequence locks its own directory and
can overlap the other suites. All output groups share one worker queue;
The audited `start_first_suites` policy moves these build suites ahead of the
main tests, with `elfto68k` first. This also lets directory scans see their
completed filesystem state. `elfto68k` has the highest scheduling priority.
`legacy/cpm` is next because it's slow and the BASIC code generation tests wait for it.
Priorities apply only to independent jobs: shared-file ordering and explicit
barriers remain enforced. Transcript and report ordering stay unchanged.
`--list` displays priorities. `elfto68k` runs each test as soon as it's compiled,
while others are still compiling. `ttypes` takes the longest to compile, so it runs
last; the transcript keeps the original order. To run just these additions:

```sh
python3 runall.py --suite elfto68k --suite aztec --suite aztec52
```

They use their original working directories, build tools, input fixtures, and
baseline transcripts. elfto68k needs the m68k-elf cross-compiler; the Aztec tests
need `ntvdm` on `PATH` for the DOS compiler tools and a host C++ compiler for
`symto68k`. The selected emulator command is passed through to the child scripts.
They may take longer than the prebuilt C tests because they rebuild their guest
programs and support libraries. `--timeout` applies to each complete child suite.

Python owns their baseline comparisons when called through the overall runner,
so `--no-compare` applies to these suites too. Reports retain the original paths:
`elfto68k/test_elfto68k.txt`, `aztec68k/tests/test_aztec.txt`, and
`aztec68k_5.2a/tests/test_aztec.txt`. `--output-dir` puts collected reports elsewhere;
the child build scripts still create their normal artifacts in their directories.
Running a child script directly retains its standalone comparison behavior.


The two Aztec baselines contain historical `Date:` / `Time:` output and an MSVC
`symto68k.cxx` build banner; those differences remain visible during comparison. Use `--no-compare` to validate execution separately, as with the
original suites' variable timing and date output.


### Cross-built nested emulators

With all sibling emulator checkouts and their cross-compilers installed, build
all six emulators for all six ISAs from the rvos checkout. The same command also
builds the ntvdm (8086 + DOS), ntvcm (Z80 + CP/M) and ntvao (6502 + Apple 1)
emulators from their sibling checkouts for each ISA:

```sh
python3 tools/build-nested-emulators.py -j 4
```

The builder writes `<target-repository>/bin/<inner-emulator>`; 32-bit x86 uses
`x64os/x32bin/<inner-emulator>` alongside the x64 `bin` directory. m68's startup
and newlib BSP objects are built privately, without replacing test objects.
`--target m68` or `--inner rvos` restricts the matrix (both are repeatable);
`--inner` also accepts ntvdm, ntvcm and ntvao.
`--build-dir PATH` retains objects and logs at a chosen location; the default is
a fresh temporary directory. `NESTED_<TARGET>_CXX` overrides a target compiler,
for example `NESTED_RVOS_CXX=/usr/bin/riscv64-linux-gnu-g++`.

In the repository whose test suite you want to run, choose the outer emulator:

```sh
python3 runall.py --outer rvos -j 4
python3 runall.py rvos --only tcmp --opt 2 --no-compare
python3 runall.py nested --only tcmp --opt 2 --no-compare
```

`--outer rvos` and positional `rvos` select the sibling RISC-V host executable
and its `bin/<this-emulator>` binary, even when this emulator is rvos itself.
`nested` selects this emulator as the outer host. Omitting an outer/mode retains
normal execution through the host executable. `--emulator PATH` overrides the
outer executable while retaining automatic inner-binary selection. Legacy
suffixed binary locations are fallback options; canonical `bin` builds win.
For x32 tests use `--variant x32os`; as an outer host, `--outer x32os` selects
`x64os/x32bin/<inner-emulator>`.

After building the native and nested emulators in all sibling checkouts, run
`python3 -m unittest discover -s tests -p test_nested_clone.py -v` for the clone
syscall regression. It checks direct `clone` rejection and successful
`mprotect` calls on every outer ISA, `clone3` thread rejection and pthread
fallback (including 68000-hosted emulators), byte order in traced flags, and
native process spawning. The Linux guest cross-compilers are required; custom
toolchains can be selected with the builder's `NESTED_<ISA>_CXX` overrides.

## Local m68000 cross-compilers on WSL and Windows

The test build launchers prefer GCC 16.2.0 on WSL, Linux, macOS, and Windows,
with GCC 8.2.0 as a fallback. The local Windows prefixes are `gcc-16.2.0`
and `gcc-8.2.0`. Both target `m68k-elf` with `-mcpu=68000`, matching the
custom startup code and `newlib68.c` syscall layer in `c_tests`.

Run `./mall.sh` or `mall.bat` from `c_tests` to build the test cases and
nested emulator. Both share one pool of build jobs across all selected
optimization levels. Set `BUILD_JOBS` to limit total concurrency.
With no arguments, C/C++ tests build at `-O0`, `-O1`, `-O2`, `-O3`, and
`-Ofast` into `c_tests/bin0`, `bin1`, `bin2`, `bin3`, and `binfast`,
respectively. Assembly guests and the nested emulator build once. The default
build also provides the traditional `c_tests/<name>.elf` files at `-O2`.
The optional first argument selects one level and copies it to the traditional
paths. The optional second argument selects the GCC version.
For example, `mall.bat 2 8.2.0` explicitly selects the older compiler.
`M68_GCC_VERSION` sets the version when no argument is supplied. Set
`GCCPATH` to override the installation prefix.
The root `runall.sh` and `runall.bat` run all five C/C++ variants. Use
`--suite c` for the ELF tests or `--opt fast` to select only the fast
variant. The runner checks every selected variant's exit status and records
its output. The full run compares the `-O2` cases against the historical
baseline alongside the assembly, legacy, and recursive suites.

## Host builds on Linux and macOS

```sh
./m.sh     # Debug: -O0 -g3, DEBUG defined, assertions enabled
./mr.sh    # Release: -O3, NDEBUG defined
./ms.sh    # Sanitized debug build with ASan and UBSan at -O1
```

Run `./runall.sh` after `./ms.sh` to test with sanitizers.
The sanitized emulator keeps assertions enabled and stops on the first sanitizer error.
Use a compiler with the AddressSanitizer and UndefinedBehaviorSanitizer runtimes.

All three launchers work from any current directory and write the named emulator in
the checkout. Linux sanitizer builds use dynamic linking. Debug and release builds
on Linux link statically by default. Set `STATIC=0` for dynamic linking. macOS uses the selected SDK and normal system linking. The shared
`tools/build-host.py` contains the platform and compiler selection. The shell and batch launchers require Python 3.

On macOS and Linux, native builds and C++ unit-test harnesses prefer `clang++`
when available, falling back to `g++`. An explicit `CXX` takes precedence.

Set `CXX` to a compiler executable (for example `CXX=clang++ ./mr.sh`).
`CPPFLAGS`, `CXXFLAGS`, `LDFLAGS`, and `LDLIBS` accept whitespace-separated
flags; additional quoted compiler arguments may be passed to any launcher.
Use `OUTPUT=/path/to/emulator` to choose another output, or
`CXXFLAGS=-flto ./mr.sh` to enable link-time optimization. `--help` lists the
interface. Old platform/compiler-specific host launchers have been removed;
Windows batch files and guest cross-compilation scripts retain their own roles.

Release builds run common instructions in a separate loop (`run_fast`) that
continues until an instruction needs the general decoder, then hands that
instruction over. It covers moves of every size and addressing mode,
lea/pea/jmp/jsr, add/sub/cmp/and/or and their address-register and extended
forms, immediate comparisons to data registers, and most single-operand
instructions. With GCC and Clang, each group of opcodes ends in its own
dispatch. Inside that loop the condition codes live in
locals rather than the status register: N and Z stay in the values they come
from, branches test those lazy flags directly, and sr is updated only when
the loop returns to the general decoder.
Traced instructions and debug builds use the original decoder. Define
`M68_NO_FAST_PATH` (for example, `./mr.sh -DM68_NO_FAST_PATH`) to disable the
shortcuts. `python3 -m unittest discover -s tests -p test_fast_path.py` compares
saved randomized programs with and without them, including condition flags,
memory, branches, tracing, and self-modifying code. It runs both uninterrupted
sequences and matching sequences that record intermediate flags and branch
outcomes, plus focused cases for every branch condition and CCR combination
and immediate comparisons of each size at operand boundaries.

On Linux, `./buildgcc-linux.sh` builds GCC 16.2.0, binutils 2.47 and newlib
4.6.0.20260123 for the original 68000. Install `build-essential curl xz-utils
bison flex libgmp-dev libmpfr-dev libmpc-dev zlib1g-dev` first. The builder verifies
pinned source checksums, installs in `gcc-16.2.0-linux`, and supports `JOBS`,
`PREFIX`, and `BUILD_DIR`. Remove the printed build directory after validation;
the installed compiler and its source checksum manifest are retained.

Bash build scripts prefer installed GCC 16.2.0, with GCC 8.2.0 as a fallback.
An explicit version argument, `M68_GCC_VERSION`, or `GCCPATH` selects another
installation. The existing Linux and CP/M CRTs work with GCC 16.2.0 unchanged.
The libgcc and newlib in both GCC 8.2.0 and 16.2.0 have floating-point faults: some
products and quotients are rounded the wrong way, some comparisons with NaNs are
true, `fma()` isn't fused, and some infinities, NaNs, and signs of zeroes are wrong.
The Windows and Unix guest builds link `c_tests/m68_ieee_compat.c`, which corrects them and describes which
versions have each fault, using the GNU ld options in `c_tests/m68_ieee_compat.flags`.
Set `M68_IEEE_COMPAT=0` before building to disable the wrappers.
Run `python3 -m unittest discover -s tests` for the
runtime regressions; install `qemu-user` for an independent execution cross-check.
`M68_MODERN_GCC` and `M68_LEGACY_GCC` can select test compiler prefixes.

The native and CP/M regression references were refreshed together after fixing
`mm.c` to widen signed values before taking their square-root magnitudes. The
plain references were validated with macOS GCC 8.2.0 plus the IEEE compatibility
wrappers; the compressed Linux references use GCC 16.2.0/newlib 4.6.0.20260123.
The runner selects the GCC 16.2 references for both suites on Linux and
when Windows uses the toolchain in `gcc-16.2.0`. Raw NaN bits,
infinity signs, and signed zeros still compare exactly. Compiler-dependent
`ttypes` results have separate references; a different compiler/optimization
configuration can legitimately differ. `tests/test_matrix_sqrt.py` checks signed
minima and all 20 signed-byte matrix sums against an independent integer oracle,
including a native floating-point cast sanitizer run.
