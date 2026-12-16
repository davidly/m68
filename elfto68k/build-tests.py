"""Build elfto68k guests concurrently, keeping every job's files private."""
import argparse
import concurrent.futures
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parent


def host_name():
    return 'windows' if os.name == 'nt' else ('macos' if sys.platform == 'darwin' else 'linux')


def select_toolchain(version=None, host=None):
    host = host or host_name()
    suffix = '.exe' if host == 'windows' else ''
    explicit = version or os.environ.get('M68_GCC_VERSION')
    override = os.environ.get('GCCPATH')
    candidates = []
    if override:
        prefix = Path(override).expanduser()
        candidates.append(prefix if prefix.is_absolute() else ROOT / prefix)
    else:
        for selected in ([explicit] if explicit else ['16.2.0', '8.2.0']):
            folders = ['gcc-' + selected] if host == 'windows' else [
                'gcc-' + selected + '-' + host,
                'gcc-' + selected + '-' + ('mac' if host == 'macos' else host)]
            candidates += [ROOT.parent / folder for folder in folders]
            if host != 'windows':
                candidates += [Path.home() / 'outrun' / selected,
                               Path.home() / 'outrun' / ('gcc-' + selected)]
        found = shutil.which('m68k-elf-gcc' + suffix)
        if found:
            prefix = Path(found).resolve().parent.parent
            actual = subprocess.check_output([str(prefix / 'bin' / ('m68k-elf-gcc' + suffix)),
                                              '-dumpfullversion', '-dumpversion'], text=True).strip()
            if not explicit or actual == explicit:
                candidates.append(prefix)
    for prefix in candidates:
        gcc = prefix / 'bin' / ('m68k-elf-gcc' + suffix)
        assembler = prefix / 'bin' / ('m68k-elf-as' + suffix)
        if gcc.is_file() and assembler.is_file():
            gcc, assembler = gcc.resolve(), assembler.resolve()
            actual = subprocess.check_output([str(gcc), '-dumpfullversion', '-dumpversion'], text=True).strip()
            include = subprocess.check_output([str(gcc), '-print-file-name=include'], text=True).strip()
            return dict(gcc=gcc, assembler=assembler, version=actual, include=include,
                        prefix=gcc.parent.parent, host=host)
    raise FileNotFoundError('No m68k-elf GCC and assembler found; install GCC 16.2.0 or 8.2.0, or set GCCPATH')


def compile_flags(app, opt, toolchain):
    version = toolchain['version']
    optimize = ['-O' + opt]
    if app == 'ttypes' and opt == '1':
        # By far the slowest test to compile. These print the same results as the slower options.
        if version == '8.2.0':
            # GCC 8.2 xfgnulib's out-of-line LDBL_MIN conversion is broken. Like -O2, but in less
            # time, these two do that conversion and signed overflow at compile time.
            optimize += ['-finline-small-functions', '-ftree-vrp']
            # These skip or limit slow passes that don't affect the results. They cut the compile by
            # about a third. No one pass dominates; each flag saves a little.
            optimize += ['-fno-tree-fre', '-fno-tree-pre', '-fno-tree-dominator-opts',
                         '-fno-tree-loop-optimize', '-fno-tree-dse', '-fno-tree-ter', '-fno-tree-sra',
                         '-fno-tree-pta', '-fno-dse', '-fno-forward-propagate', '-fno-if-conversion',
                         '-fno-split-wide-types', '-fno-move-loop-invariants',
                         '-fira-algorithm=priority', '-fira-region=one']
        elif version == '16.2.0':
            optimize = ['-O0']
    flags = ['-mcpu=68000', '-x', 'c++', '-fno-use-cxa-atexit', *optimize,
             '-ffunction-sections', '-fdata-sections']
    if app == 'm68':
        flags += ['-DTARGET_BIG_ENDIAN', '-DM68', '-DNDEBUG']
    else:
        flags += ['-DCPM68K', '-fexceptions']
        if toolchain['host'] == 'windows' and version == '13.2.0':
            flags += ['-DWIN_GCC_HANG']
    includes = ['-I.', '-I./bits', '-I' + toolchain['include'],
                '-I' + str(toolchain['prefix'] / 'm68k-elf/include'), '-I' + str(ROOT.parent)]
    return flags + includes


def uses_compat(toolchain):
    return os.environ.get('M68_IEEE_COMPAT', '1') != '0'


def compile_command(app, opt, toolchain, runtime=None):
    flags = compile_flags(app, opt, toolchain)
    sources = ([str(ROOT.parent / 'm68.cxx'), str(ROOT.parent / 'm68000.cxx')]
               if app == 'm68' else [app + '.c'])
    runtime = runtime or dict(bsp='nlcpm.o', startup='startcpm.o', compat='m68_ieee_compat.o')
    # -x c++ must stop before the precompiled objects, including on Windows.
    command = [str(toolchain['gcc']), *flags, *sources, '-x', 'none',
               str(runtime['bsp']), str(runtime['startup']),
               '-static-libgcc', '-l:libm.a', '-l:libstdc++.a', '-static', '-o', app + '.elf',
               '-Wl,--section-start=.init=' + ('0x4000' if app == 'm68' else '0xa000'),
               '-Wl,--gc-sections']
    if uses_compat(toolchain):
        command += [str(runtime['compat']),
                    '@' + str(ROOT.parent / 'c_tests/m68_ieee_compat.flags')]
    return command


def build_guests(apps, output, opt, toolchain, jobs, ready=None):
    """Build apps. ready is called in this thread with the name of each app when it's built."""
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=True)

    def prepare(work):
        work.mkdir()
        shutil.copy2(ROOT / 'dirent.h', work / 'dirent.h')
        for name in ('sys', 'bits'):
            shutil.copytree(ROOT / name, work / name)

    def commands_run(commands, work, label):
        env = dict(os.environ, PATH=str(toolchain['gcc'].parent) + os.pathsep + os.environ.get('PATH', ''))
        with (work / 'build.log').open('w') as log:
            for command in commands:
                result = subprocess.run(command, cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT)
                if result.returncode:
                    raise RuntimeError('%s build failed (%d):\n%s' %
                                       (label, result.returncode, flush_log(log, work)))

    # This cache lasts only for this run. Header/source changes always rebuild
    # it; the complete flags distinguish optimization, ABI, defines, and exceptions.
    shared = output / '_runtime'
    shared.mkdir()
    shutil.copy2(ROOT / 'startcpm.s', shared / 'startcpm.s')
    commands_run([[str(toolchain['assembler']), '-mcpu=68000', 'startcpm.s', '-o', 'startcpm.o']],
                 shared, 'startup runtime')
    keys = {}
    for app in apps:
        key = tuple(compile_flags(app, opt, toolchain))
        if key not in keys:
            keys[key] = len(keys)

    def build_runtime(key):
        work = shared / str(keys[key])
        prepare(work)
        shutil.copy2(ROOT / 'nlcpm.c', work / 'nlcpm.c')
        commands = [[str(toolchain['gcc']), *key, '-c', 'nlcpm.c', '-o', 'nlcpm.o']]
        if uses_compat(toolchain):
            commands.append([str(toolchain['gcc']), *key, '-c',
                             str(ROOT.parent / 'c_tests/m68_ieee_compat.c'),
                             '-o', 'm68_ieee_compat.o'])
        commands_run(commands, work, 'shared runtime')
        return key, dict(bsp=work / 'nlcpm.o', startup=shared / 'startcpm.o',
                         compat=work / 'm68_ieee_compat.o')

    runtimes = {}

    def build(app):
        work = output / app
        prepare(work)
        if app != 'm68':
            shutil.copy2(ROOT.parent / 'c_tests' / (app + '.c'), work / (app + '.c'))
        if app == 'ff':
            shutil.copy2(ROOT.parent / 'c_tests/fnmatch.c', work / 'fnmatch.c')
        converter = ROOT / ('elfto68k.exe' if toolchain['host'] == 'windows' else 'elfto68k')
        runtime = runtimes[tuple(compile_flags(app, opt, toolchain))]
        commands_run([compile_command(app, opt, toolchain, runtime), [str(converter), app + '.elf']], work, app)
        if not (work / (app.upper() + '.68K')).is_file():
            raise RuntimeError('%s build did not produce its .68K executable' % app)
        (work / (app + '.elf')).unlink()
        return app

    # Start the slowest first. Otherwise, keep the caller's order, which is the order they'll run.
    priority = {'ttypes': 0, 'm68': 1, 'mm': 2, 'mm_old': 3}
    apps = sorted(apps, key=lambda app: priority.get(app, 4))
    print('Building %d elfto68k guests with %d workers' % (len(apps), jobs), flush=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        runtimes.update(pool.map(build_runtime, keys))
        futures = [pool.submit(build, app) for app in apps]
        try:
            for future in concurrent.futures.as_completed(futures):
                app = future.result()
                print('Built ' + app, flush=True)
                if ready:
                    ready(app)
        except Exception as error:
            for future in futures:
                future.cancel()
            raise RuntimeError(str(error)) from error


def flush_log(log, work):
    log.flush()
    return (work / 'build.log').read_text(errors='replace')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output-dir', type=Path, required=True)
    parser.add_argument('--opt', default='1', choices=['0', '1', '2', '3', 'fast'])
    parser.add_argument('--gcc-version')
    parser.add_argument('-j', '--jobs', type=int,
                        default=os.environ.get('BUILD_JOBS', min(4, os.cpu_count() or 1)))
    parser.add_argument('apps', nargs='+')
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('jobs must be positive')
    if len(set(args.apps)) != len(args.apps):
        parser.error('apps must be unique')
    if any(Path(app).name != app or app in ('.', '..') for app in args.apps):
        parser.error('apps must be source basenames')
    try:
        toolchain = select_toolchain(args.gcc_version)
        build_guests(args.apps, args.output_dir, args.opt, toolchain, args.jobs)
    except FileNotFoundError as error:
        print(str(error), file=sys.stderr)
        return 77
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        print(str(error), file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
