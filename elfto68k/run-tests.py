"""Portable elfto68k suite: parallel native compiles, ordered guest execution."""
import argparse
import datetime
import importlib.util
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
APPS = '''hidave tprintf tm tmuldiv ttt sieve e tstr targs tbits t tao
tcmp ttypes tarray trw trw2 terrno mm_old fileops tpi t_setjmp td tf tap tphi
mm ts glob nantst pis tfo nqueens nq1d fopentst lenum tex trename termiosf'''.split()


def load_builder():
    spec = importlib.util.spec_from_file_location('elfto68k_builder', ROOT / 'build-tests.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def emulator_command(mode):
    windows = os.name == 'nt'
    suffix = '.exe' if windows else ''
    native = str(ROOT.parent / ('m68' + suffix))
    if mode != 'normal':
        if mode == 'nested':
            return [native, '-h:180', str(ROOT.parent / 'c_tests/m68.elf')]
        if mode == 'nested68k':
            return [native, '-h:180', 'M68.68K']
        folder = ROOT.parent.parent / mode
        binary = folder / 'bin/m68'
        if not binary.is_file():
            binary = folder / 'bin/m68.elf'
        return [str(folder / (mode + suffix)), '-h:180', str(binary)]
    inherited = os.environ.get('_m68runcmd') or os.environ.get('_M68runcmd')
    if inherited:
        # On Windows Popen accepts the already quoted CreateProcess command
        # line from the parent runner. No shell or hand-written quote parser.
        return inherited if windows else shlex.split(inherited)
    return [native]


def guest_command(command, arguments):
    return command + ' ' + subprocess.list2cmdline(arguments) if isinstance(command, str) else command + arguments


def build_converter(log):
    if os.name == 'nt':
        command = [os.environ.get('COMSPEC', 'cmd.exe'), '/d', '/c', 'call', str(ROOT / 'm.bat')]
    else:
        command = ['sh', str(ROOT / 'm.sh')]
    subprocess.run(command, cwd=ROOT, stdout=log, check=True)


def run_suite(mode, opt, toolchain, jobs, builder):
    transcript = ROOT / 'test_elfto68k.txt'
    command = emulator_command(mode)
    with transcript.open('w', encoding='utf-8') as log:
        log.write(datetime.datetime.now().astimezone().isoformat() + '\n')

        def record(text):
            print(text, flush=True)
            log.write(text + '\n')
            log.flush()

        def run_guest(arguments):
            log.flush()
            result = subprocess.run(guest_command(command, arguments), cwd=ROOT, stdout=log)
            # Some guests deliberately return nonzero (hidave returns 37).
            # Launch errors still fail the suite; output is checked afterward.
            if result.returncode in (126, 127) or result.returncode < 0:
                raise RuntimeError('Guest launch failed: ' + str(arguments))

        (ROOT / 'sys').mkdir(exist_ok=True)
        for source in (ROOT.parent / 'c_tests/sys').iterdir():
            if source.is_file():
                shutil.copy2(source, ROOT / 'sys' / source.name)
        record('building elfto68k')
        build_converter(log)
        record('building m68')
        with tempfile.TemporaryDirectory(prefix='elfto68k-build-') as temporary:
            work = Path(temporary)
            builder.build_guests(['m68'] + APPS + ['na', 'ba', 'an', 'ff'], work,
                                 opt, toolchain, jobs)

            def install(app):
                log.write((work / app / 'build.log').read_text(errors='replace'))
                log.flush()
                destination = ROOT / (app.upper() + '.68K')
                shutil.copy2(work / app / destination.name, destination)

            install('m68')
            for app in APPS:
                record('building ' + app)
                install(app)
                record('running ' + app)
                image = app.upper() + '.68K'
                run_guest([image])
                if app == 'trw':
                    record('running trw in m68.68k')
                    run_guest(['-h:120', 'M68.68K', '-h:4', 'TRW.68K'])
                (ROOT / image).unlink()
            record('building na')
            install('na')  # Compile-only; retain NA.68K as before.
            for app, arguments in [('ba', ['TP.BAS']), ('an', ['david', 'lee']), ('ff', ['-i', 'M*.68K'])]:
                record('building ' + app)
                install(app)
                record('running ' + app)
                image = app.upper() + '.68K'
                run_guest([image] + arguments)
                (ROOT / image).unlink()
        log.write(datetime.datetime.now().astimezone().isoformat() + '\n')
    if os.environ.get('EMULATOR_RUNALL_CHILD') != '1':
        return subprocess.call([sys.executable, str(ROOT / 'compare-baseline.py'),
                                toolchain['version'], str(transcript)], cwd=ROOT)
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', nargs='?', default='normal',
                        choices=['normal', 'nested', 'nested68k', 'armos', 'rvos', 'sparcos'])
    parser.add_argument('opt', nargs='?', default='1', choices=['0', '1', '2', '3', 'fast'])
    parser.add_argument('gcc_version', nargs='?')
    parser.add_argument('-j', '--jobs', type=int,
                        default=os.environ.get('BUILD_JOBS', min(4, os.cpu_count() or 1)))
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('jobs must be positive')
    builder = load_builder()
    try:
        toolchain = builder.select_toolchain(args.gcc_version)
    except (OSError, subprocess.SubprocessError) as error:
        print(str(error), file=sys.stderr)
        return 77
    try:
        return run_suite(args.mode, args.opt, toolchain, args.jobs, builder)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        print(str(error), file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
