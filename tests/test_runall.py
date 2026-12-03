"""Behavioral tests for the portable scheduler (Python standard library only)."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import types
import unittest

RUNNER = Path(__file__).resolve().parent / 'runall.py'
if not RUNNER.is_file(): RUNNER = RUNNER.parent.parent / 'runall.py'
spec = importlib.util.spec_from_file_location('emulator_test_runner', RUNNER)
m = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = m
spec.loader.exec_module(m)

class RunnerTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='emulator runner ')
        self.root = Path(self.temp.name)
        self.addCleanup(self.temp.cleanup)
        self.args = types.SimpleNamespace(timeout=5, skip_missing=False)
        self.runner = m.Runner(self.root, [sys.executable], self.args)

    def script(self, name, code):
        p = self.root / name
        p.write_text(code)
        return name

    def case(self, name, script, args=(), **kwargs):
        return m.Case(name, 'c', steps=[m.Step(script, list(args), label=name)], **kwargs)

    def test_assembly_and_c_exit_policies_are_distinct(self):
        self.assertEqual(m.expected_exit('m68', 'tshift', 'assembly'), 0)
        self.assertEqual(m.expected_exit('m68', 'tshift', 'c'), 0)
        self.assertEqual(m.expected_exit('sparcos', 'glob', 'c'), 37)
        self.assertEqual(m.expected_exit('sparcos', 'tf128', 'assembly'), 0)
        self.assertIn('mysort', m.SERIAL_APPS)

    def test_child_script_transcript_and_stale_output(self):
        config = {'name': 'm68', 'outputs': [{'suites': ['compiler']}], 'suites': [
            {'id': 'compiler', 'cwd': '.', 'segments': [
                {'kind': 'script', 'script': 'build-tests', 'transcript': 'child.txt'}]}]}
        cases = m.make_cases(config, self.root)
        self.assertEqual(len(cases), 1)
        self.assertTrue(cases[0].serial)
        if os.name == 'nt':
            path = self.root / 'build-tests.bat'
            path.write_text('@echo off\nif not "%EMULATOR_RUNALL_CHILD%"=="1" exit /b 9\n'
                            'echo Mon Dec 1 10:00:00 UTC 2026>child.txt\n'
                            'echo answer 42>>child.txt\n'
                            'echo Tue Dec 2 10:00:00 UTC 2026>>child.txt\n'
                            'echo build progress\nexit /b 0\n')
        else:
            path = self.root / 'build-tests.sh'
            path.write_text('test "$EMULATOR_RUNALL_CHILD" = 1 || exit 9\n'
                            "printf 'Mon Dec 1 10:00:00 UTC 2026\\nanswer 42\\nTue Dec 2 10:00:00 UTC 2026\\n' > child.txt\n"
                            'echo build progress\n')
        original_script = path.read_text()
        result = self.runner.run(cases[0])
        self.assertEqual(result['status'], 'passed', result)
        self.assertEqual(result['stdout'], 'answer 42\n')
        self.assertIn('build progress', result['stderr'])
        # No new artifact must fail, even if the previous run left one behind.
        path.write_text('@exit /b 0\n' if os.name == 'nt' else 'exit 0\n')
        result = self.runner.run(cases[0])
        self.assertEqual(result['status'], 'failed', result)
        self.assertFalse((self.root / 'child.txt').exists())
        path.write_text('@echo Install ntvdm 1>&2\n@exit /b 127\n' if os.name == 'nt'
                        else 'echo Install ntvdm >&2\nexit 127\n')
        result = self.runner.run(cases[0])
        self.assertEqual(result['status'], 'failed')
        self.assertEqual(result['reason'], 'Install ntvdm')
        self.assertEqual(result['steps'][0]['exit'], 127)
        path.write_text(original_script)
        config['outputs'] = [{'suites': ['compiler'], 'path': 'collected.txt', 'baseline': 'baseline.txt'}]
        (self.root / 'test_suites.json').write_text(json.dumps({'default': 'm68', 'profiles': {'m68': config}}))
        (self.root / 'baseline.txt').write_text('answer 42\n')
        args = ['--emulator', sys.executable, '--output-dir', str(self.root / 'reports')]
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(m.main(args, root=self.root), 0)
            (self.root / 'baseline.txt').write_text('answer 43\n')
            self.assertEqual(m.main(args, root=self.root), 1)
            self.assertEqual(m.main(args + ['--no-compare'], root=self.root), 0)

    def test_suite_specific_ignored_lines_do_not_hide_program_results(self):
        ignore = [r'elfto68k\.cxx\s*', r'[0-9,]+ ms for [0-9]+ iterations\s*']
        self.assertEqual(m.normalize('elfto68k.cxx\n123 ms for 2 iterations\nanswer 42\n', 'all', ignore), ['answer42'])
        self.assertNotEqual(m.normalize('answer 42', 'all', ignore), m.normalize('answer 43', 'all', ignore))

    def test_runtime_fields_preserve_results(self):
        transcript = ('east coast time: set tz \'TZ=EST+5\' tz: \'EST+5\', year: 2026, month 5, day 8, hour 10, min 41, sec 43\n'
                      '126 ms for 3 iterations\n'
                      '15 AT_PLATFORM string address 0x1020 "sparc"\n'
                      'answer 42\n')
        actual = transcript.replace('126 ms', '500 ms').replace('hour 10', 'hour 11').replace('0x1020', '0x2040')
        expected = m.normalize(transcript, runtime_fields=True)
        self.assertEqual(expected, m.normalize(actual, runtime_fields=True))
        for before, after in [('3 iterations', '4 iterations'), ('EST+5', 'EST+6'), ('sparc', 'arm'), ('answer 42', 'answer 43')]:
            self.assertNotEqual(expected, m.normalize(actual.replace(before, after), runtime_fields=True))

    def test_progress_uses_overall_total_across_output_groups(self):
        runner = types.SimpleNamespace(run=lambda case: {'name': case.name, 'status': 'passed'})
        cases = [m.Case(str(i), 'c') for i in range(93)]
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            m.execute(cases[:90], runner, 2, progress_offset=0, progress_total=93)
            for offset in range(90, 93):
                m.execute(cases[offset:offset+1], runner, 2, progress_offset=offset, progress_total=93)
        self.assertEqual(output.getvalue().splitlines(), [
            '25/93 finished', '50/93 finished', '75/93 finished',
            '90/93 finished', '91/93 finished', '92/93 finished', '93/93 finished'])

    def test_parallel_workers_ordered_output_and_exclusive_barrier(self):
        first = self.script('first.py', '''from pathlib import Path
import time
Path('first.started').touch()
end=time.monotonic()+3
while not Path('second.started').exists():
    assert time.monotonic()<end, 'second worker never ran'
    time.sleep(.01)
Path('first.done').touch()
print('first')
''')
        second = self.script('second.py', "from pathlib import Path\nPath('second.started').touch()\nPath('second.done').touch()\nprint('second')\n")
        barrier = self.script('barrier.py', "from pathlib import Path\nassert Path('first.done').exists() and Path('second.done').exists()\nassert not Path('last.started').exists()\nPath('barrier.done').touch()\nprint('barrier')\n")
        last = self.script('last.py', "from pathlib import Path\nassert Path('barrier.done').exists()\nPath('last.started').touch()\nprint('last')\n")
        cases = [self.case('first', first), self.case('second', second), self.case('barrier', barrier, serial=True), self.case('last', last)]
        results = m.execute(cases, self.runner, 2)
        self.assertEqual([r['name'] for r in results], ['first','second','barrier','last'])
        self.assertTrue(all(r['status']=='passed' for r in results), results)
        self.assertEqual(''.join(r['stdout'] for r in results), 'first\nfirst\nsecond\nsecond\nbarrier\nbarrier\nlast\nlast\n')

    def test_serial_and_parallel_transcripts_identical(self):
        code = self.script('echo.py', "import sys,time\ntime.sleep(float(sys.argv[1]))\nprint(sys.argv[2])\n")
        cases = [self.case('slow', code, ['.1','alpha']), self.case('fast', code, ['0','beta'])]
        serial = m.execute(cases, self.runner, 1)
        parallel = m.execute(cases, self.runner, 2)
        self.assertEqual([r['stdout'] for r in serial], [r['stdout'] for r in parallel])

    def test_stdin_spaces_and_literal_arguments(self):
        code = self.script('echo spaced.py', 'import sys\nprint(repr(sys.argv[1:]))\nprint(sys.stdin.read())\n')
        (self.root/'input spaced.txt').write_text('fixture input')
        case = self.case('fixture', code, ['an argument','; not a shell'])
        case.steps[0].stdin = 'input spaced.txt'
        result = self.runner.run(case)
        self.assertEqual(result['status'], 'passed', result)
        self.assertIn("['an argument', '; not a shell']", result['stdout'])
        self.assertIn('fixture input', result['stdout'])

    def test_intentional_nonzero_exit_and_unexpected_exit(self):
        code = self.script('exit.py', 'import sys\nsys.exit(642)\n')
        case = self.case('nonzero', code)
        case.steps[0].expected = 642
        self.assertEqual(self.runner.run(case)['status'], 'passed')
        case.steps[0].expected = 0
        self.assertEqual(self.runner.run(case)['status'], 'failed')

    def test_missing_binary_is_failure_unless_explicitly_skipped(self):
        case = self.case('missing', 'absent.py')
        self.assertEqual(self.runner.run(case)['status'], 'failed')
        self.args.skip_missing = True
        self.assertEqual(self.runner.run(case)['status'], 'skipped')
        present = self.script('exists.py', 'print("ok")')
        case = self.case('fixture missing', present)
        case.steps[0].stdin = 'absent.txt'
        self.assertEqual(self.runner.run(case)['status'], 'failed')

    def test_timeout_preserves_output_and_stops_child(self):
        child = "import time;from pathlib import Path;time.sleep(.7);Path('orphan.txt').touch()"
        code = self.script('hang.py', 'import subprocess,sys,time\nsubprocess.Popen([sys.executable,"-c",'+repr(child)+'])\nprint("before timeout",flush=True)\ntime.sleep(60)\n')
        self.args.timeout = .2
        result = self.runner.run(self.case('timeout', code))
        self.assertEqual(result['status'], 'failed', result)
        self.assertIn('Timed out', result['reason'])
        self.assertIn('before timeout', result['stdout'])
        time.sleep(.8)
        self.assertFalse((self.root/'orphan.txt').exists())

    def test_stop_prevents_new_processes(self):
        self.runner.stop()
        self.assertEqual(self.runner.run(self.case('never', 'absent.py'))['status'], 'cancelled')

    def test_checkout_lock_exclusion_and_cleanup(self):
        with m.checkout_lock(self.root):
            with self.assertRaises(RuntimeError):
                with m.checkout_lock(self.root): pass
        with m.checkout_lock(self.root): pass

    def test_guest_binary_suffix_fallback_and_case_sensitive_siblings(self):
        (self.root/'sample.elf').touch()
        self.assertEqual(m.guest_file(self.root, 'sample'), 'sample.elf')
        (self.root/'bare').touch()
        self.assertEqual(m.guest_file(self.root, 'bare.elf'), 'bare')
        (self.root/'ArmOS').mkdir()
        (self.root/'other').mkdir()
        self.assertTrue(os.path.samefile(m.sibling(self.root/'other', 'armos'), self.root/'ArmOS'))

    def test_all_outer_inner_pairs_use_canonical_target_binary(self):
        base = self.root / 'workspace'
        for name in m.HOST_FOLDERS:
            folder = base / m.HOST_FOLDERS[name]
            folder.mkdir(parents=True, exist_ok=True)
            (folder / name).touch()
            guest_folder = folder / ('x32bin' if name == 'x32os' else 'bin')
            guest_folder.mkdir(exist_ok=True)
            for inner in m.HOST_FOLDERS: (guest_folder / inner).touch()
        for inner in m.HOST_FOLDERS:
            root = base / m.HOST_FOLDERS[inner]
            profile = {'name': inner, 'heap': 240, 'nested': 'old/' + inner}
            for outer in m.HOST_FOLDERS:
                with self.subTest(inner=inner, outer=outer):
                    cmd = m.runner_command(root, profile, outer)
                    outer_root = base / m.HOST_FOLDERS[outer]
                    self.assertEqual(Path(cmd[0]), (outer_root / outer).resolve())
                    folder = 'x32bin' if outer == 'x32os' else 'bin'
                    self.assertEqual(Path(cmd[2]), (outer_root / folder / inner).resolve())
                    self.assertEqual(cmd[1], '-h:240')
            self.assertEqual(m.runner_command(root, profile, 'nested'), m.runner_command(root, profile, inner))
            self.assertEqual(m.runner_command(root, profile, 'default'), [str((root / inner).resolve())])
            self.assertEqual(m.runner_command(root, profile, 'native'), [])
        profile = {'name': 'rvos'}
        root = base / 'rvos'
        override = self.root / 'custom outer'
        cmd = m.runner_command(root, profile, 'armos', str(override), ['-p'])
        self.assertEqual(cmd[0], str(override.resolve()))
        self.assertEqual(Path(cmd[2]), (base / 'armos/bin/rvos').resolve())
        self.assertEqual(cmd[-1], '-p')
        # Canonical SPARC binary takes precedence over an old suffixed build.
        (base / 'sparcos/bin/rvos-sparc.elf').touch()
        self.assertEqual(Path(m.runner_command(root, profile, 'sparcos')[2]), (base / 'sparcos/bin/rvos').resolve())

    def test_timestamps_line_endings_and_significant_data(self):
        a = 'Fri 05/08/2026 08:00\r\nvalue -0.0\r\nFri 05/08/2026 08:01\r\n'
        b = '2026-12-01T08:00:00-08:00\nvalue -0.0\n2026-12-01T08:01:00-08:00\n'
        self.assertEqual(m.normalize(a), m.normalize(b))
        self.assertNotEqual(m.normalize(a), m.normalize(b.replace('-0.0','0.0')))
        self.assertEqual(m.normalize('a  b\n','all'), ['ab'])

    def config(self):
        return {'default':'demo','profiles':{'demo':{'name':'demo','nested':'bin/demo',
          'suites':[{'id':'c','segments':[{'kind':'matrix','apps':'echo','compilers':[''],'opts':[''],'binary':'echo.py','label':'test echo'}]}],
          'outputs':[{'path':'result.txt','baseline':'baseline.txt','suites':['c']} ]}}}

    def invoke(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            result = m.main(['--emulator',sys.executable,'--output-dir',str(self.root/'output'),*args], root=self.root)
        return result, out.getvalue()

    def test_cli_baseline_comparison_and_runtime_failures(self):
        (self.root/'test_suites.json').write_text(json.dumps(self.config()))
        self.script('echo.py', 'print("hello")\n')
        (self.root/'baseline.txt').write_text('Mon old date\ntest echo\nhello\nTue old date\n')
        code, output = self.invoke('-j','2')
        self.assertEqual(code,0,output)
        self.script('echo.py', 'print("different")\n')
        code, output = self.invoke('-j','2')
        self.assertEqual(code,1,output)
        self.assertTrue((self.root/'output/result.txt.diff').exists())
        code, output = self.invoke('--no-compare')
        self.assertEqual(code,0,output)
        self.script('echo.py', 'import sys\nprint("hello")\nsys.exit(1)\n')
        code, output = self.invoke()
        self.assertEqual(code,1,output)
        report=json.loads((self.root/'output/runall_results.json').read_text())
        self.assertEqual(report['counts']['failed'],1)

    def test_profile_matrix_order_and_basic_codegen_ownership(self):
        cfg=self.config()['profiles']['demo']
        cfg['suites'][0]['segments']=[{'kind':'matrix','apps':'an ba','compilers':['bin','clangbin'],'opts':['2'],'binary':'c_tests/{compiler}{opt}/{app}','label':'{binary}','special':True}]
        cases=m.make_cases(cfg,self.root)
        self.assertEqual([c.app for c in cases],['an','an','ba'])
        self.assertEqual(len(cases[-1].steps),24)
        self.assertTrue(cases[-1].serial)
        self.assertEqual(cases[-1].steps[2].args,['-a:6','-x','c_tests/tp.bas'])
        self.assertEqual(cases[-1].steps[3].binary,'c_tests/clangbin2/ba')

if __name__=='__main__': unittest.main()
