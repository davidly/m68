"""Exercise parallel build isolation, concurrency limits, and failures."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]


class Elfto68kBuildTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='elfto68k parallel ')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.folder = self.root / 'elfto68k'
        self.folder.mkdir()
        (self.root / 'c_tests').mkdir()
        shutil.copy2(ROOT / 'elfto68k/build-tests.py', self.folder)
        for name in ('nlcpm.c', 'startcpm.s', 'dirent.h'):
            (self.folder / name).write_text(name)
        for name in ('sys', 'bits'):
            (self.folder / name).mkdir()
            (self.folder / name / 'header.h').write_text(name)
        for app in ('ba', 'ttypes', 'ff'):
            (self.root / 'c_tests' / (app + '.c')).write_text(app)
        (self.root / 'c_tests/fnmatch.c').write_text('fnmatch')
        self.prefix = self.root / 'toolchain with spaces'
        (self.prefix / 'bin').mkdir(parents=True)
        for suffix in ('', '.exe'):
            for name in ('m68k-elf-gcc', 'm68k-elf-as'):
                (self.prefix / 'bin' / (name + suffix)).write_text('tool placeholder')
            (self.folder / ('elfto68k' + suffix)).write_text('converter placeholder')
        self.event_lock = threading.Lock()
        self.commands = []
        self.env = dict(os.environ, GCCPATH=str(self.prefix), FAKE_VERSION='16.2.0',
                        BUILD_EVENTS=str(self.root / 'events'), BUILD_JOBS='2')
        spec = importlib.util.spec_from_file_location('test_builder', self.folder / 'build-tests.py')
        self.builder = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.builder)
        self.output = self.root / 'output'

    def query(self, command, **kwargs):
        if '-dumpfullversion' in command:
            return os.environ.get('FAKE_VERSION', '16.2.0') + '\n'
        return '/fake/include\n'

    def tool(self, command, cwd, stdout, **kwargs):
        self.commands.append(command)
        work = Path(cwd)
        app = work.name
        if Path(command[0]).name.startswith('m68k-elf-as'):
            (work / 'startcpm.o').write_text(app)
        elif Path(command[0]).name.startswith('m68k-elf-gcc'):
            if '-c' in command:
                if os.environ.get('FAIL_RUNTIME'):
                    stdout.write('fake runtime compiler error\n')
                    return subprocess.CompletedProcess(command, 17)
                (work / command[command.index('-o') + 1]).write_text('runtime object')
                return subprocess.CompletedProcess(command, 0)
            opt = next(item[2:] for item in command if item.startswith('-O'))
            events = self.root / 'events'

            def event(state):
                with self.event_lock, events.open('a') as output:
                    output.write(json.dumps([app, state, opt, os.environ['FAKE_VERSION']]) + '\n')

            event('start')
            if os.environ.get('BUILD_BARRIER'):
                deadline = time.monotonic() + 5
                while len(events.read_text().splitlines()) < 2:
                    if time.monotonic() > deadline:
                        return subprocess.CompletedProcess(command, 19)
                    time.sleep(.01)
            if app == os.environ.get('FAIL_APP'):
                stdout.write('fake compiler error\n')
                return subprocess.CompletedProcess(command, 17)
            (work / (app + '.elf')).write_text(app)
            event('end')
        else:
            if app != os.environ.get('MISSING_APP'):
                (work / (app.upper() + '.68K')).write_text(app)
            stdout.write('built ' + app + '\n')
        return subprocess.CompletedProcess(command, 0)

    def run_build(self, apps, version='16.2.0', **env):
        args = ['build-tests.py', '--output-dir', str(self.output), '--gcc-version', version, *apps]
        output, errors = io.StringIO(), io.StringIO()
        with mock.patch.dict(os.environ, dict(self.env, **env)), \
                mock.patch.object(sys, 'argv', args), \
                mock.patch.object(subprocess, 'check_output', side_effect=self.query), \
                mock.patch.object(subprocess, 'run', side_effect=self.tool), \
                contextlib.redirect_stdout(output), contextlib.redirect_stderr(errors):
            try:
                code = self.builder.main()
            except SystemExit as error:
                code = error.code
        return subprocess.CompletedProcess(args, code, output.getvalue(), errors.getvalue())

    def test_jobs_overlap_and_keep_objects_sources_and_logs_private(self):
        result = self.run_build(['m68', 'ba', 'ff'], BUILD_BARRIER='1')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        events = [json.loads(line) for line in (self.root / 'events').read_text().splitlines()]
        self.assertEqual([row[1] for row in events[:2]], ['start', 'start'])
        active = peak = 0
        for row in events:
            active += 1 if row[1] == 'start' else -1
            peak = max(peak, active)
        self.assertEqual(peak, 2)
        for app in ('m68', 'ba', 'ff'):
            self.assertFalse((self.output / app / 'startcpm.o').exists())
            self.assertEqual((self.output / app / 'build.log').read_text(), 'built ' + app + '\n')
            self.assertFalse((self.folder / (app.upper() + '.68K')).exists())
        self.assertEqual((self.output / 'ff/fnmatch.c').read_text(), 'fnmatch')
        self.assertFalse((self.folder / 'startcpm.o').exists())
        self.assertEqual(sum(Path(c[0]).name.startswith('m68k-elf-as') for c in self.commands), 1)

    def test_build_failure_is_not_hidden(self):
        result = self.run_build(['ba'], FAIL_APP='ba')
        self.assertEqual(result.returncode, 1)
        self.assertIn('ba build failed (17)', result.stderr)

    def test_runtime_is_shared_only_between_matching_compile_flags(self):
        result = self.run_build(['m68', 'ba', 'ff', 'ttypes'], version='8.2.0', FAKE_VERSION='8.2.0')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        runtime = [c for c in self.commands if '-c' in c and 'nlcpm.c' in c]
        compat = [c for c in self.commands if '-c' in c and any('m68_ieee_compat.c' in s for s in c)]
        self.assertEqual(len(runtime), 3)  # m68, ordinary -O1, and ttypes
        self.assertEqual(len(compat), 3)
        self.assertEqual(sum('-ftree-vrp' in c for c in runtime), 1)
        self.assertEqual(sum('-DM68' in c for c in runtime), 1)
        links = {c[c.index('-o') + 1]: c for c in self.commands if '-static' in c}
        def bsp(command):
            return next(s for s in command if s.endswith('nlcpm.o'))
        self.assertEqual(bsp(links['ba.elf']), bsp(links['ff.elf']))
        self.assertNotEqual(bsp(links['ba.elf']), bsp(links['m68.elf']))
        self.assertNotEqual(bsp(links['ba.elf']), bsp(links['ttypes.elf']))
        for command in links.values():
            first_object = command.index(bsp(command))
            self.assertEqual(command[first_object-2:first_object], ['-x', 'none'])

    def test_runtime_compile_failure_prevents_app_builds(self):
        result = self.run_build(['ba'], FAIL_RUNTIME='1')
        self.assertEqual(result.returncode, 1)
        self.assertIn('shared runtime build failed (17)', result.stderr)
        self.assertFalse(any('-static' in c for c in self.commands))

    def test_success_without_an_executable_is_an_error(self):
        result = self.run_build(['ba'], MISSING_APP='ba')
        self.assertEqual(result.returncode, 1)
        self.assertIn('did not produce', result.stderr)

    def test_gcc8_ttypes_keeps_its_optimization_workaround(self):
        result = self.run_build(['ttypes'], version='8.2.0', FAKE_VERSION='8.2.0')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        first = json.loads((self.root / 'events').read_text().splitlines()[0])
        self.assertEqual(first, ['ttypes', 'start', '1', '8.2.0'])
        link = next(c for c in self.commands if 'ttypes.elf' in c and '-static' in c)
        self.assertIn('-finline-small-functions', link)
        self.assertIn('-ftree-vrp', link)
        self.assertIn('-fno-tree-fre', link)

    def test_ttypes_compiles_faster_only_at_the_default_level(self):
        tc = {'version': '16.2.0', 'include': 'i', 'prefix': self.prefix, 'host': 'linux'}
        self.assertIn('-O0', self.builder.compile_flags('ttypes', '1', tc))
        self.assertIn('-O3', self.builder.compile_flags('ttypes', '3', tc))
        self.assertIn('-O1', self.builder.compile_flags('tm', '1', tc))

    def test_ready_is_called_as_each_app_is_built(self):
        ready = []
        def note(app):
            self.assertTrue((self.output / app / (app.upper() + '.68K')).is_file())
            ready.append(app)
        with mock.patch.dict(os.environ, self.env), \
                mock.patch.object(subprocess, 'check_output', side_effect=self.query), \
                mock.patch.object(subprocess, 'run', side_effect=self.tool), \
                contextlib.redirect_stdout(io.StringIO()):
            self.builder.build_guests(['ba', 'ff'], self.output, '1', self.builder.select_toolchain(), 1, note)
        self.assertEqual(ready, ['ba', 'ff'])

    def test_invalid_worker_count_is_rejected(self):
        result = self.run_build(['ba'], BUILD_JOBS='0')
        self.assertEqual(result.returncode, 2)
        self.assertIn('jobs must be positive', result.stderr)

    def test_windows_builds_invoke_native_tools_without_bash(self):
        with mock.patch.dict(os.environ, self.env), \
                mock.patch.object(subprocess, 'check_output', side_effect=self.query), \
                mock.patch.object(subprocess, 'run', side_effect=self.tool):
            tc = self.builder.select_toolchain(host='windows')
            self.assertTrue(str(tc['gcc']).endswith('m68k-elf-gcc.exe'))
            self.builder.build_guests(['ba'], self.output, '1', tc, 2)
        self.assertEqual((self.output / 'ba/BA.68K').read_text(), 'ba')
        self.assertFalse((self.output / 'ba/ba.elf').exists())

    def test_legacy_windows_flags_and_compatibility_wrappers(self):
        with mock.patch.dict(os.environ, dict(self.env, FAKE_VERSION='13.2.0')), \
                mock.patch.object(subprocess, 'check_output', side_effect=self.query):
            tc = self.builder.select_toolchain(host='windows')
            command = self.builder.compile_command('ttypes', '1', tc)
        self.assertIn('-DWIN_GCC_HANG', command)
        self.assertIn('-fexceptions', command)
        self.assertTrue(any(item.replace(os.sep, '/').endswith('c_tests/m68_ieee_compat.flags') for item in command))
        m68 = self.builder.compile_command('m68', '1', tc)
        self.assertIn('-DNDEBUG', m68)
        self.assertNotIn('-fexceptions', m68)
        self.assertIn('-Wl,--section-start=.init=0x4000', m68)


if __name__ == '__main__':
    unittest.main()
