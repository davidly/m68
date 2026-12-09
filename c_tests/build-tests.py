"""Build the c_tests guest programs and the 68000-hosted m68 concurrently.

mall.sh and mall.bat call this; it runs the same compiler commands as m.sh/m.bat,
ma.sh/ma.bat and mm68.sh/mm68.bat, but assembles m68start.o and compiles
newlib68.c once per flag set instead of once per test.
"""
import argparse
import concurrent.futures
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent

C_APPS = '''hidave tprintf tm tmuldiv ttt sieve e tstr targs tbits t tao
            tcmp ttypes tarray trw trw2 an terrno mm_old ttime fileops tpi
            t_setjmp ba td tf tap tphi mm ts glob nantst pis tfo sleeptm ff
            nqueens nq1d tdir fopentst lenum tgets tex trename tmmap tenv
            na termiosf wumpus taux'''.split()

ASM_APPS = 'tbcd tshift taddsubm tea ttt68 ttt68u tchk tsh ttas tdivl'.split()


def load_toolchain_selector():
    # Share elfto68k's toolchain search so both builders pick the same compiler.
    spec = importlib.util.spec_from_file_location('elfto68k_build_tests', ROOT.parent / 'elfto68k' / 'build-tests.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.select_toolchain


class Builder:
    def __init__(self, toolchain, opt, m68_opt, work):
        self.tc = toolchain
        self.opt = opt
        self.m68_opt = m68_opt
        self.work = work
        self.windows = toolchain['host'] == 'windows'
        version = toolchain['version']
        self.includes = ['-I.', '-I./bits', '-I' + toolchain['include'],
                         '-I' + str(toolchain['prefix'] / 'm68k-elf/include'), '-I..', '-I../../djl']
        if self.windows:
            self.includes.append('-I' + str(toolchain['prefix'] / 'm68k-elf/include/c++' / version / 'bits'))
        # m.bat defines NDEBUG for older compilers; the Bash scripts never have.
        self.app_defines = ['-DNDEBUG'] if self.windows and version != '16.2.0' else []
        self.compat_source, self.compat_flags = [], []
        # The .bat scripts have never linked the IEEE compatibility shims.
        if not self.windows and int(version.split('.')[0]) < 14 and os.environ.get('M68_IEEE_COMPAT', '1') != '0':
            self.compat_source = [str(ROOT / 'm68_ieee_compat.c')]
            self.compat_flags = ['-Wl,--wrap=__divdf3,--wrap=__extendsfdf2,--wrap=__divsf3,'
                                 '--wrap=__truncdfsf2,--wrap=__addsf3,--wrap=__subsf3']
        self.ldflags = ['-Wl,--section-start=.init=0x4000', '-Wl,--gc-sections']

    def app_flags(self):
        return [*self.app_defines, *self.includes, '-mcpu=68000', '-x', 'c++', '-fexceptions',
                '-fno-use-cxa-atexit', '-O' + self.opt, '-ffunction-sections', '-fdata-sections']

    def m68_flags(self):
        return ['-DTARGET_BIG_ENDIAN', '-DM68', '-DNDEBUG', *self.includes, '-mcpu=68000', '-x', 'c++',
                '-fno-use-cxa-atexit', '-O' + self.m68_opt, '-ffunction-sections', '-fdata-sections']

    def run(self, commands, label):
        log = []
        for command in commands:
            result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            log.append(result.stdout.decode('utf-8', errors='replace'))
            if result.returncode:
                raise RuntimeError('%s build failed (%d): %s\n%s' %
                                   (label, result.returncode, ' '.join(command), ''.join(log)))
        return ''.join(log)

    def newlib(self, flags, name):
        obj = self.work / (name + '.o')
        self.run([[str(self.tc['gcc']), *flags, '-c', 'newlib68.c', '-o', str(obj)]], 'newlib68 ' + name)
        return obj

    def link(self, flags, sources, objects, output, options=()):
        # Inputs keep the scripts' order. -x none ends flags' -x c++ for the
        # objects; the compat source is compiled as C++, as the scripts did.
        compat = ['-x', 'c++', *self.compat_source] if self.compat_source else []
        return [str(self.tc['gcc']), *flags, *sources, '-x', 'none', *objects, *options, '-L./',
                '-l:libm.a', '-l:libstdc++.a', '-static', '-o', output,
                *self.ldflags, *compat, *self.compat_flags]

    def build_c(self, app, newlib):
        self.run([self.link(self.app_flags(), [app + '.c'], [str(newlib), 'm68start.o'], app + '.elf')], app)

    def build_asm(self, app, newlib):
        obj = str(self.work / (app + '.o'))
        self.run([[str(self.tc['assembler']), '-mcpu=68000', app + '.s', '-o', obj],
                  self.link(self.app_flags(), [], [str(newlib), 'm68start.o', obj], app + '.elf',
                            ['-static-libgcc'])], app)

    def build_m68(self, newlib):
        options = [] if self.windows else ['-static-libgcc']
        self.run([self.link(self.m68_flags(), ['../m68.cxx', '../m68000.cxx'],
                            [str(newlib), 'm68start.o'], 'm68', options)], 'm68')
        (ROOT.parent / 'bin').mkdir(exist_ok=True)
        shutil.copy2(ROOT / 'm68', ROOT.parent / 'bin' / 'm68')

    def m68_listing(self, source, output):
        # Assembly listings of the nested emulator, kept for debugging.
        self.run([[str(self.tc['gcc']), *self.m68_flags(), source, '-S', '-fverbose-asm', '-o', output]], output)


def build(apps, asm_apps, with_m68, builder, jobs):
    tc = builder.tc
    builder.run([[str(tc['assembler']), '-mcpu=68000', 'm68start.s', '-o', 'm68start.o']], 'm68start')

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        app_newlib = pool.submit(builder.newlib, builder.app_flags(), 'newlib68_app') if apps or asm_apps else None
        m68_newlib = pool.submit(builder.newlib, builder.m68_flags(), 'newlib68_m68') if with_m68 else None
        tasks = {}
        if with_m68:
            # The nested emulator is the slowest job, so it starts first.
            tasks[pool.submit(lambda: builder.build_m68(m68_newlib.result()))] = 'm68'
            for source, output in (('../m68.cxx', 'm68.s'), ('../m68000.cxx', 'm68000.s'), ('newlib68.c', 'newlib68.s')):
                tasks[pool.submit(builder.m68_listing, source, output)] = output
        for app in apps:
            tasks[pool.submit(lambda app=app: builder.build_c(app, app_newlib.result()))] = app
        for app in asm_apps:
            tasks[pool.submit(lambda app=app: builder.build_asm(app, app_newlib.result()))] = app
        failures = []
        for future in concurrent.futures.as_completed(tasks):
            try:
                future.result()
                print('built ' + tasks[future], flush=True)
            except Exception as error:
                failures.append(str(error))
        for failure in failures:
            print(failure, file=sys.stderr)
        if failures:
            return 1

    if builder.windows:
        # runems.bat runs these from bin2 inside nested emulators.
        (ROOT / 'bin2').mkdir(exist_ok=True)
        for elf in ROOT.glob('*.elf'):
            shutil.copy2(elf, ROOT / 'bin2' / elf.name)
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('opt', nargs='?', default='2', choices=['0', '1', '2', '3', 'fast'])
    parser.add_argument('gccver', nargs='?', default='')
    parser.add_argument('--m68-opt', help='optimization level for the nested m68 (default: opt, 3 on Windows)')
    parser.add_argument('--only', nargs='+', metavar='APP',
                        help='build just these tests (m68 for the nested emulator)')
    parser.add_argument('-j', '--jobs', type=int, default=int(os.environ.get('BUILD_JOBS', os.cpu_count() or 1)))
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('jobs must be positive')

    apps, asm_apps, with_m68 = C_APPS, ASM_APPS, True
    if args.only:
        unknown = [app for app in args.only if app not in C_APPS + ASM_APPS + ['m68']]
        if unknown:
            parser.error('unknown test: ' + ' '.join(unknown))
        apps = [app for app in C_APPS if app in args.only]
        asm_apps = [app for app in ASM_APPS if app in args.only]
        with_m68 = 'm68' in args.only

    try:
        toolchain = load_toolchain_selector()(args.gccver or None)
    except FileNotFoundError as error:
        print(str(error), file=sys.stderr)
        return 77
    m68_opt = args.m68_opt or ('3' if toolchain['host'] == 'windows' else args.opt)
    print('Building %d tests with GCC %s -O%s using %d jobs' %
          (len(apps) + len(asm_apps) + with_m68, toolchain['version'], args.opt, args.jobs), flush=True)
    with tempfile.TemporaryDirectory(prefix='m68-mall-') as work:
        try:
            return build(apps, asm_apps, with_m68, Builder(toolchain, args.opt, m68_opt, Path(work)), args.jobs)
        except (OSError, RuntimeError, subprocess.SubprocessError) as error:
            print(str(error), file=sys.stderr)
            return 1


if __name__ == '__main__':
    sys.exit(main())
