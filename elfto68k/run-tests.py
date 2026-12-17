"""Portable elfto68k suite: parallel native compiles, ordered guest execution.

Guests run one at a time, each as soon as it's built, while others are still compiling."""
import argparse
import concurrent.futures
import datetime
import importlib.util
import os
from pathlib import Path
import queue
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
APPS = '''hidave tprintf tm tmuldiv ttt sieve e tstr targs tbits t tao
tcmp ttypes tarray trw trw2 terrno mm_old fileops tpi t_setjmp td tf tap tphi
mm ts glob nantst pis tfo nqueens nq1d fopentst lenum tex trename termiosf tcpmfile tbdos'''.split()

# These take the longest to compile, so run them last. The transcript has them in the order above.
RUN_LAST = ['ttypes']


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


def find_vcvarsall():
    """Returns the newest Visual Studio's vcvarsall.bat with the C++ tools, or None."""
    installer = Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')) / 'Microsoft Visual Studio/Installer'
    vswhere = installer / 'vswhere.exe'
    if not vswhere.is_file():
        return None
    result = subprocess.run([str(vswhere), '-latest', '-products', '*', '-requires',
                             'Microsoft.VisualStudio.Component.VC.Tools.*', '-property', 'installationPath'],
                            capture_output=True, text=True)
    lines = result.stdout.strip().splitlines()
    if result.returncode or not lines:
        return None
    vcvarsall = Path(lines[0]) / 'VC/Auxiliary/Build/vcvarsall.bat'
    return vcvarsall if vcvarsall.is_file() else None


def build_converter(log):
    if os.name != 'nt':
        subprocess.run(['sh', str(ROOT / 'm.sh')], cwd=ROOT, stdout=log, check=True)
        return

    comspec = os.environ.get('COMSPEC', 'cmd.exe')
    vcvarsall = None if shutil.which('cl') else find_vcvarsall()
    if vcvarsall is None:
        subprocess.run([comspec, '/d', '/c', 'call', str(ROOT / 'm.bat')], cwd=ROOT, stdout=log, check=True)
        return

    # cl isn't on PATH: set up the Visual Studio environment for this machine's architecture first. A process that
    # runs as x64 under emulation on Arm, or was started by one, sees PROCESSOR_ARCHITECTURE=AMD64, but
    # PROCESSOR_IDENTIFIER names the real CPU.
    machine = os.environ.get('PROCESSOR_ARCHITEW6432') or os.environ.get('PROCESSOR_ARCHITECTURE', 'AMD64')
    if os.environ.get('PROCESSOR_IDENTIFIER', '').upper().startswith('ARM'):
        machine = 'ARM64'
    arch = {'ARM64': 'arm64', 'X86': 'x86'}.get(machine.upper(), 'x64')
    command = '"%s" /d /s /c ""%s" %s >nul && call "%s""' % (comspec, vcvarsall, arch, ROOT / 'm.bat')
    subprocess.run(command, cwd=ROOT, stdout=log, check=True)


class Builds:
    """Guests that are being compiled on another thread."""
    def __init__(self, pool, builder, apps, work, opt, toolchain, jobs):
        self.events = queue.Queue()  # names of apps that are built, then None
        self.built = set()
        self.future = pool.submit(builder.build_guests, apps, work, opt, toolchain, jobs,
                                  ready=self.events.put)
        self.future.add_done_callback(lambda _: self.events.put(None))

    def wait(self, app):
        while app not in self.built:
            name = self.events.get()
            if name is None:
                self.future.result()  # raises if a build failed
                raise RuntimeError('No build of ' + app)
            self.built.add(name)


def run_suite(mode, opt, toolchain, jobs, builder):
    transcript = ROOT / 'test_elfto68k.txt'
    command = emulator_command(mode)
    with transcript.open('w', encoding='utf-8') as log:
        log.write(datetime.datetime.now().astimezone().isoformat() + '\n')

        def record(text, output=log):
            print(text, flush=True)
            output.write(text + '\n')
            output.flush()

        (ROOT / 'sys').mkdir(exist_ok=True)
        for source in (ROOT.parent / 'c_tests/sys').iterdir():
            if source.is_file():
                shutil.copy2(source, ROOT / 'sys' / source.name)
        record('building elfto68k')
        build_converter(log)
        record('building m68')
        # The pool is inside the directory's scope so that compiles finish before it's removed.
        with tempfile.TemporaryDirectory(prefix='elfto68k-build-') as temporary, \
                concurrent.futures.ThreadPoolExecutor(max_workers=1) as pool:
            work = Path(temporary)
            extra = [('ba', ['TP.BAS']), ('an', ['david', 'lee']), ('ff', ['-i', 'M*.68K'])]
            builds = Builds(pool, builder, ['m68'] + APPS + ['na'] + [app for app, _ in extra],
                            work, opt, toolchain, jobs)

            def install(app, output):
                builds.wait(app)
                output.write((work / app / 'build.log').read_text(errors='replace'))
                output.flush()
                destination = ROOT / (app.upper() + '.68K')
                shutil.copy2(work / app / destination.name, destination)

            def run_guest(arguments, output):
                output.flush()
                result = subprocess.run(guest_command(command, arguments), cwd=ROOT, stdout=output)
                # Some guests deliberately return nonzero (hidave returns 37).
                # Launch errors still fail the suite; output is checked afterward.
                if result.returncode in (126, 127) or result.returncode < 0:
                    raise RuntimeError('Guest launch failed: ' + str(arguments))

            def test(app, arguments, output):
                record('building ' + app, output)
                install(app, output)
                record('running ' + app, output)
                image = app.upper() + '.68K'
                run_guest([image] + arguments, output)
                if app == 'trw':
                    record('running trw in m68.68k', output)
                    run_guest(['-h:120', 'M68.68K', '-h:4', 'TRW.68K'], output)
                (ROOT / image).unlink()

            # Each test writes to its own file. Join them in order, even if one fails.
            tests = [(app, []) for app in APPS] + [('na', None)] + extra
            sections = {app: work / (app + '.txt') for app, _ in tests}
            try:
                install('m68', log)
                for app, arguments in sorted(tests, key=lambda item: item[0] in RUN_LAST):
                    with sections[app].open('w', encoding='utf-8') as output:
                        if arguments is None:
                            record('building ' + app, output)
                            install(app, output)  # Compile-only; retain NA.68K as before.
                        else:
                            test(app, arguments, output)
            finally:
                log.flush()
                for path in sections.values():
                    if path.is_file():
                        log.buffer.write(path.read_bytes())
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
