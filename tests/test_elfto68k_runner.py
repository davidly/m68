"""Portable runner ordering, private build publication, and Windows forwarding."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

SOURCE = Path(__file__).resolve().parents[1] / 'elfto68k/run-tests.py'


class Elfto68kRunnerTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='elfto68k runner ')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.folder = self.root / 'elfto68k'
        self.folder.mkdir()
        (self.root / 'c_tests/sys').mkdir(parents=True)
        spec = importlib.util.spec_from_file_location('elfto_runner', SOURCE)
        self.runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.runner)
        self.runner.ROOT = self.folder
        self.events = self.root / 'events'
        guest = self.root / 'guest.py'
        guest.write_text('''import json,pathlib,sys
args=sys.argv[1:];cwd=pathlib.Path.cwd()
image=next(x for x in args if x.endswith('.68K'))
allowed={'M68.68K',image}
if image=='M68.68K':allowed.add('TRW.68K')
if image in ('BA.68K','AN.68K','FF.68K'):allowed.add('NA.68K')
if {x.name for x in cwd.glob('*.68K')}-allowed:sys.exit(127)
with (cwd.parent/'events').open('a') as f:f.write(json.dumps(args)+'\\n')
print('ran '+image)
sys.exit(37 if image=='HIDAVE.68K' else 0)
''')
        self.command = [sys.executable, str(guest)]
        self.build_directory = None

    def build(self, apps, output, opt, toolchain, jobs):
        self.build_directory = output
        for app in apps:
            (output / app).mkdir()
            (output / app / 'build.log').write_text('converted ' + app + '\n')
            (output / app / (app.upper() + '.68K')).write_text(app)

    def test_ordered_execution_does_not_expose_future_builds(self):
        builder = mock.Mock()
        builder.build_guests.side_effect = self.build
        with mock.patch.object(self.runner, 'APPS', ['hidave', 'trw', 'lenum']), \
                mock.patch.object(self.runner, 'emulator_command', return_value=self.command), \
                mock.patch.object(self.runner, 'build_converter'), \
                mock.patch.dict(os.environ, EMULATOR_RUNALL_CHILD='1'):
            result = self.runner.run_suite('normal', '1', {'version': '16.2.0'}, 2, builder)
        self.assertEqual(result, 0)
        events = [json.loads(line) for line in self.events.read_text().splitlines()]
        self.assertEqual(events, [['HIDAVE.68K'], ['TRW.68K'],
                                 ['-h:120', 'M68.68K', '-h:4', 'TRW.68K'],
                                 ['LENUM.68K'], ['BA.68K', 'TP.BAS'],
                                 ['AN.68K', 'david', 'lee'], ['FF.68K', '-i', 'M*.68K']])
        self.assertFalse(self.build_directory.exists())
        self.assertEqual({p.name for p in self.folder.glob('*.68K')}, {'M68.68K', 'NA.68K'})
        transcript = (self.folder / 'test_elfto68k.txt').read_text()
        self.assertLess(transcript.index('converted hidave'), transcript.index('running hidave'))
        self.assertLess(transcript.index('ran HIDAVE.68K'), transcript.index('building trw'))

    def test_windows_inherited_command_preserves_quoting_and_wildcards(self):
        inherited = r'"C:\Program Files\m68.exe" -h:180 "D:\nested emulators\bin\m68"'
        with mock.patch.object(os, 'name', 'nt'), \
                mock.patch.dict(os.environ, _m68runcmd=inherited):
            command = self.runner.emulator_command('normal')
        args = ['FF.68K', '-i', 'M*.68K']
        self.assertEqual(command, inherited)
        self.assertEqual(self.runner.guest_command(command, args),
                         inherited + ' ' + subprocess.list2cmdline(args))

    def test_windows_converter_uses_batch_call_with_separate_path_argument(self):
        with mock.patch.object(os, 'name', 'nt'), mock.patch.object(subprocess, 'run') as run:
            self.runner.build_converter(mock.sentinel.log)
        command = run.call_args[0][0]
        self.assertEqual(command[-4:], ['/d', '/c', 'call', str(self.folder / 'm.bat')])
        self.assertIs(run.call_args[1]['stdout'], mock.sentinel.log)
        self.assertTrue(run.call_args[1]['check'])


if __name__ == '__main__':
    unittest.main()
