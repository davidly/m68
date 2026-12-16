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
import threading
import time
import types
import unittest
from unittest import mock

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
import threading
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

    def test_resource_blocked_writer_does_not_occupy_worker(self):
        first_started = threading.Event()
        cpu_done = threading.Event()
        first_done = threading.Event()
        def run(case):
            if case.name == 'first':
                first_started.set()
                self.assertTrue(cpu_done.wait(3), 'Independent CPU job was blocked by a queued writer')
                first_done.set()
            elif case.name == 'second':
                self.assertTrue(first_done.is_set(), 'Conflicting writers overlapped')
            else:
                self.assertTrue(first_started.wait(3))
                self.assertFalse(first_done.is_set())
                cpu_done.set()
            return {'name': case.name, 'status': 'passed', 'stdout': case.name + '\n'}
        cases = [m.Case('first', 'c', writes=('fs',)),
                 m.Case('second', 'c', writes=('fs',)), m.Case('cpu', 'c')]
        results = m.execute(cases, types.SimpleNamespace(run=run, stop=lambda: None), 2)
        self.assertEqual([r['name'] for r in results], ['first', 'second', 'cpu'])

    def test_resource_readers_overlap_without_overtaking_writer(self):
        started = {name: threading.Event() for name in ['read1', 'read2']}
        done = {name: threading.Event() for name in ['read1', 'read2', 'writer']}
        def run(case):
            name = case.name
            if name in started:
                started[name].set()
                other = 'read2' if name == 'read1' else 'read1'
                self.assertTrue(started[other].wait(3), 'Readers did not overlap')
                done[name].set()
            elif name == 'writer':
                self.assertTrue(done['read1'].is_set() and done['read2'].is_set())
                done['writer'].set()
            else:
                self.assertTrue(done['writer'].is_set(), 'Reader overtook the waiting writer')
            return {'name': name, 'status': 'passed'}
        cases = [m.Case('read1', 'c', reads=('fs',)), m.Case('read2', 'c', reads=('fs',)),
                 m.Case('writer', 'c', writes=('fs',)), m.Case('read3', 'c', reads=('fs',))]
        results = m.execute(cases, types.SimpleNamespace(run=run, stop=lambda: None), 3)
        self.assertEqual([r['name'] for r in results], [c.name for c in cases])

    def test_resource_policy_is_opt_in_and_timing_stays_exclusive(self):
        config = {'name': 'x64os', 'outputs': [{'suites': ['c']}], 'suites': [
            {'id': 'c', 'segments': [{'kind': 'matrix', 'apps': 'glob trw ff sleeptm',
                                    'binary': '{app}', 'label': '{app}'}]}]}
        original = m.make_cases(config, self.root)
        self.assertTrue(all(c.serial for c in original))
        config['scheduling'] = {'parallel_apps': ['glob'], 'filesystem_writers': ['trw'],
                                'filesystem_readers': ['ff'], 'timing_apps': ['sleeptm']}
        glob, writer, reader, timer = m.make_cases(config, self.root)
        self.assertFalse(glob.serial)
        self.assertEqual(writer.writes, ('filesystem',))
        self.assertEqual(reader.reads, ('filesystem',))
        self.assertFalse(writer.serial or reader.serial)
        self.assertTrue(timer.serial and timer.timing)
        config['suites'][0]['segments'][0]['serial'] = True
        forced = m.make_cases(config, self.root)
        self.assertTrue(all(c.serial and not c.reads and not c.writes for c in forced))

    def test_script_resources_require_explicit_opt_in(self):
        config = {'name': 'm68', 'outputs': [{'suites': ['legacy']}], 'suites': [
            {'id': 'legacy', 'segments': [{'kind': 'legacy', 'folders': 'cpm cb68'}]}],
            'scheduling': {'filesystem_writers': {'cpm': ['cpm', 'basic-codegen'],
                                                'cb68': ['cb68']}}}
        self.assertTrue(all(case.serial for case in m.make_cases(config, self.root)))
        segment = config['suites'][0]['segments'][0]
        segment['serial'] = False
        cpm, cb68 = m.make_cases(config, self.root)
        self.assertFalse(cpm.serial or cb68.serial)
        self.assertFalse(m.resource_conflict(cpm, cb68))
        basic = m.Case('ba', 'c', writes=('basic-codegen',))
        nested = m.Case('nested-cpm', 'recursive', writes=('cpm',))
        self.assertTrue(m.resource_conflict(cpm, basic))
        self.assertTrue(m.resource_conflict(cpm, nested))
        self.assertEqual([step.script for step in cpm.steps], ['mall', 'runall'])
        segment['serial'] = True
        self.assertTrue(all(case.serial for case in m.make_cases(config, self.root)))

    def test_priority_starts_independent_long_job_first(self):
        order = []
        def run(case):
            order.append(case.name)
            return {'name': case.name, 'status': 'passed'}
        cases = [m.Case('short', 'c'), m.Case('long', 'build', priority=100)]
        results = m.execute(cases, types.SimpleNamespace(run=run, stop=lambda: None), 1)
        self.assertEqual(order, ['long', 'short'])
        self.assertEqual([r['name'] for r in results], ['short', 'long'])

    def test_priority_preserves_conflicts_and_explicit_barriers(self):
        order = []
        def run(case):
            order.append(case.name)
            return {'name': case.name, 'status': 'passed'}
        cases = [m.Case('writer', 'c', writes=('fs',)),
                 m.Case('reader', 'c', reads=('fs',), priority=100),
                 m.Case('barrier', 'c', serial=True),
                 m.Case('later', 'c', priority=200)]
        m.execute(cases, types.SimpleNamespace(run=run, stop=lambda: None), 1)
        self.assertEqual(order, ['writer', 'reader', 'barrier', 'later'])

    def test_combined_outputs_overlap_and_keep_separate_transcripts(self):
        config = self.config()
        profile = config['profiles']['demo']
        profile['scheduling'] = {'combine_outputs': True, 'start_first_suites': ['build']}
        profile['suites'] = [
            {'id': 'c', 'segments': [{'kind': 'once', 'name': 'short',
             'binary': 'short.py', 'serial': False}]},
            {'id': 'build', 'segments': [{'kind': 'once', 'name': 'long',
             'binary': 'long.py', 'serial': False, 'priority': 100}]}]
        profile['outputs'] = [
            {'path': 'short.txt', 'baseline': 'unused', 'suites': ['c']},
            {'path': 'long.txt', 'baseline': 'unused', 'suites': ['build']}]
        (self.root/'test_suites.json').write_text(json.dumps(config))
        self.script('short.py', "from pathlib import Path\nimport time\np=Path('long.started')\nend=time.monotonic()+2\nwhile not p.exists() and time.monotonic()<end: time.sleep(.01)\nassert p.exists()\nPath('short.done').touch()\nprint('short result')\n")
        self.script('long.py', "from pathlib import Path\nimport time\nPath('long.started').touch()\np=Path('short.done')\nend=time.monotonic()+2\nwhile not p.exists() and time.monotonic()<end: time.sleep(.01)\nassert p.exists()\nprint('long result')\n")
        code, output = self.invoke('-j', '2', '--no-compare')
        self.assertEqual(code, 0, output)
        short = (self.root/'output/short.txt').read_text()
        long = (self.root/'output/long.txt').read_text()
        self.assertIn('short result', short)
        self.assertNotIn('long result', short)
        self.assertIn('long result', long)
        self.assertNotIn('short result', long)
        report = json.loads((self.root/'output/runall_results.json').read_text())
        self.assertEqual([r['name'] for r in report['results']], ['short', 'long'])

    def test_early_suite_finishes_before_later_directory_reader(self):
        config = self.config()
        profile = config['profiles']['demo']
        profile['scheduling'] = {'combine_outputs': True, 'start_first_suites': ['build'],
                                 'filesystem_readers': ['scan'],
                                 'filesystem_writers': {'build': ['build-folder']}}
        profile['suites'] = [
            {'id': 'c', 'segments': [{'kind': 'once', 'name': 'scan', 'binary': 'scan.py'}]},
            {'id': 'build', 'segments': [{'kind': 'once', 'name': 'build', 'binary': 'build.py'}]}]
        profile['outputs'] = [
            {'path': 'scan.txt', 'baseline': 'unused', 'suites': ['c']},
            {'path': 'build.txt', 'baseline': 'unused', 'suites': ['build']}]
        (self.root/'test_suites.json').write_text(json.dumps(config))
        self.script('build.py', "from pathlib import Path\nPath('built').touch()\nprint('built')\n")
        self.script('scan.py', "from pathlib import Path\nassert Path('built').exists()\nprint('scanned')\n")
        code, output = self.invoke('-j', '2', '--no-compare')
        self.assertEqual(code, 0, output)
        report = json.loads((self.root/'output/runall_results.json').read_text())
        self.assertEqual([r['name'] for r in report['results']], ['scan', 'build'])

    def test_sleep_tests_have_no_scheduling_barrier(self):
        config = json.loads((Path(m.__file__).parent / 'test_suites.json').read_text())
        for profile in config['profiles'].values():
            cases = [case for case in m.make_cases(profile, self.root) if case.app == 'sleeptm']
            self.assertTrue(cases)
            self.assertTrue(all(not (case.serial or case.timing or case.reads or case.writes)
                                for case in cases))

    def test_timing_jobs_run_alone_after_parallel_work(self):
        finished = set()
        active = set()
        lock = threading.Lock()
        def run(case):
            with lock:
                if case.timing:
                    self.assertFalse(active, 'Timing test overlapped other work')
                    self.assertIn('late', finished)
                active.add(case.name)
            with lock:
                active.remove(case.name)
                finished.add(case.name)
            return {'name': case.name, 'status': 'passed'}
        cases = [m.Case('early', 'c'), m.Case('timer', 'c', serial=True, timing=True),
                 m.Case('late', 'c')]
        results = m.execute(cases, types.SimpleNamespace(run=run, stop=lambda: None), 2)
        self.assertEqual([r['name'] for r in results], ['early', 'timer', 'late'])

    def test_timing_jobs_do_not_cross_explicit_barriers(self):
        finished = set()
        def run(case):
            if case.name == 'barrier':
                self.assertEqual(finished, {'timer'})
            if case.name == 'late':
                self.assertIn('barrier', finished)
            finished.add(case.name)
            return {'name': case.name, 'status': 'passed'}
        cases = [m.Case('timer', 'c', serial=True, timing=True),
                 m.Case('barrier', 'c', serial=True), m.Case('late', 'c')]
        m.execute(cases, types.SimpleNamespace(run=run, stop=lambda: None), 2)

    def test_skipped_terminal_case_does_not_drain_pool(self):
        cpu_done = threading.Event()
        first_started = threading.Event()
        def run(case):
            if case.terminal:
                return {'name': case.name, 'status': 'skipped', 'reason': 'Requires an interactive terminal'}
            if case.name == 'early':
                first_started.set()
                self.assertTrue(cpu_done.wait(3), 'Skipped terminal case drained the pool')
            else:
                self.assertTrue(first_started.wait(3))
                cpu_done.set()
            return {'name': case.name, 'status': 'passed'}
        cases = [m.Case('early', 'c'), m.Case('terminal', 'c', terminal=True, serial=True),
                 m.Case('late', 'c')]
        with mock.patch.object(sys.stdin, 'isatty', return_value=False):
            results = m.execute(cases, types.SimpleNamespace(run=run, stop=lambda: None), 2)
        self.assertEqual([r['name'] for r in results], ['early', 'terminal', 'late'])

    def test_terminal_check_runs_last_alone_without_reordering_results(self):
        early_started = threading.Event()
        late_finished = threading.Event()
        finished = set()
        active = set()
        lock = threading.Lock()
        def run(case):
            with lock:
                if case.terminal:
                    self.assertFalse(active)
                    self.assertEqual(finished, {'early', 'late'})
                active.add(case.name)
            if case.name == 'early':
                early_started.set()
                self.assertTrue(late_finished.wait(3), 'Terminal barrier blocked later work')
            elif case.name == 'late':
                self.assertTrue(early_started.wait(3))
                late_finished.set()
            with lock:
                active.remove(case.name)
                finished.add(case.name)
            return {'name': case.name, 'status': 'passed'}
        cases = [m.Case('early', 'c'), m.Case('terminal', 'c', terminal=True), m.Case('late', 'c')]
        with mock.patch.object(sys.stdin, 'isatty', return_value=True), \
                mock.patch.object(m, 'preserve_terminal', side_effect=contextlib.nullcontext):
            results = m.execute(cases, types.SimpleNamespace(run=run, stop=lambda: None), 2)
        self.assertEqual([r['name'] for r in results], ['early', 'terminal', 'late'])

    def test_m68_terminal_check_is_not_an_explicit_ordering_barrier(self):
        root = RUNNER.parent
        profile = json.loads((root / 'test_suites.json').read_text())['profiles']['m68']
        terminal = next(case for case in m.make_cases(profile, root) if case.name == 'c/bin2/termiosf')
        self.assertTrue(terminal.terminal)
        self.assertFalse(terminal.serial or terminal.reads or terminal.writes)

    def test_terminal_with_explicit_barrier_keeps_its_position(self):
        order = []
        def run(case):
            order.append(case.name)
            return {'name': case.name, 'status': 'passed'}
        cases = [m.Case('early', 'c'), m.Case('terminal', 'c', terminal=True, serial=True),
                 m.Case('late', 'c')]
        with mock.patch.object(sys.stdin, 'isatty', return_value=True), \
                mock.patch.object(m, 'preserve_terminal', side_effect=contextlib.nullcontext):
            m.execute(cases, types.SimpleNamespace(run=run, stop=lambda: None), 2)
        self.assertEqual(order, ['early', 'terminal', 'late'])

    def test_independent_fixture_writers_overlap(self):
        started = {name: threading.Event() for name in ['trw', 'trw2']}
        def run(case):
            started[case.name].set()
            other = 'trw2' if case.name == 'trw' else 'trw'
            self.assertTrue(started[other].wait(3), 'Independent fixtures were serialized')
            return {'name': case.name, 'status': 'passed'}
        cases = [m.Case('trw', 'c', writes=('trw.dat',)),
                 m.Case('trw2', 'c', writes=('trw2.dat',))]
        m.execute(cases, types.SimpleNamespace(run=run, stop=lambda: None), 2)
        config = {'name': 'x64os', 'outputs': [{'suites': ['c']}], 'suites': [
            {'id': 'c', 'segments': [{'kind': 'matrix', 'apps': 'trw trw2 ff',
                                    'binary': '{app}', 'label': '{app}'}]}],
            'scheduling': {'filesystem_writers': {'trw': ['trw.dat'], 'trw2': ['trw2.dat']},
                           'filesystem_readers': ['ff']}}
        first, second, scanner = m.make_cases(config, self.root)
        self.assertFalse(m.resource_conflict(first, second))
        self.assertTrue(m.resource_conflict(first, scanner))
        self.assertTrue(m.resource_conflict(second, scanner))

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
        child = "import time;from pathlib import Path;time.sleep(5);Path('orphan.txt').touch()"
        code = self.script('hang.py', 'import subprocess,sys,time\nsubprocess.Popen([sys.executable,"-c",'+repr(child)+'])\nprint("before timeout",flush=True)\ntime.sleep(60)\n')
        # Allow Python startup and time for Windows taskkill to terminate the tree.
        self.args.timeout = 2
        result = self.runner.run(self.case('timeout', code))
        self.assertEqual(result['status'], 'failed', result)
        self.assertIn('Timed out', result['reason'])
        self.assertIn('before timeout', result['stdout'])
        time.sleep(5.1)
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

    def test_shared_scheduler_keeps_fixtures_apart_and_limits_workers(self):
        lock = threading.Lock()
        active = []
        overlapped = threading.Event()
        errors = []
        def run(case):
            with lock:
                if any(m.resource_conflict(case, other) for other in active):
                    errors.append(case.name + ' overlapped a conflicting case')
                active.append(case)
                if len(active) > 3: errors.append('more than 3 workers')
                if len({c.suite for c in active}) > 1: overlapped.set()
            time.sleep(.05)
            with lock: active.remove(case)
            return {'name': case.name, 'status': 'passed'}
        runner = types.SimpleNamespace(run=run, stop=lambda: None)
        scheduler = m.Scheduler(3)
        def cases(suite):
            return [m.Case(suite + str(i), suite, writes=('trw.dat',) if i % 3 == 0 else ()) for i in range(12)]
        results = {}
        def work(suite):
            results[suite] = m.execute(cases(suite), runner, 3, scheduler=scheduler)
        with contextlib.redirect_stdout(io.StringIO()):
            threads = [threading.Thread(target=work, args=(suite,)) for suite in ('one', 'two')]
            for thread in threads: thread.start()
            for thread in threads: thread.join(10)
        self.assertEqual(errors, [])
        self.assertTrue(overlapped.is_set(), 'Lists did not run at the same time')
        for suite in ('one', 'two'):
            self.assertEqual([r['name'] for r in results[suite]], [suite + str(i) for i in range(12)])

    def test_shared_scheduler_runs_barriers_alone(self):
        lock = threading.Lock()
        active = set()
        started = threading.Event()
        errors = []
        def run(case):
            with lock:
                if (case.serial or 'barrier' in active) and active:
                    errors.append('%s overlapped %s' % (case.name, sorted(active)))
                active.add(case.name)
            if case.name == 'other0': started.set()
            time.sleep(.05)
            with lock: active.remove(case.name)
            return {'name': case.name, 'status': 'passed'}
        runner = types.SimpleNamespace(run=run, stop=lambda: None)
        scheduler = m.Scheduler(4)
        lists = {'barrier': [m.Case('barrier', 'c', serial=True), m.Case('barrier-after', 'c')],
                 'other': [m.Case('other%d' % i, 'c') for i in range(8)]}
        def work(name):
            if name == 'barrier': started.wait(3)
            m.execute(lists[name], runner, 4, scheduler=scheduler)
        with contextlib.redirect_stdout(io.StringIO()):
            threads = [threading.Thread(target=work, args=(name,)) for name in lists]
            for thread in threads: thread.start()
            for thread in threads: thread.join(10)
        self.assertFalse(any(thread.is_alive() for thread in threads))
        self.assertEqual(errors, [])

    def two_profile_config(self):
        def profile(name, report):
            return {'name': name, 'scheduling': {'filesystem_writers': {'shared': ['shared.dat']}},
                    'suites': [{'id': 'c', 'segments': [
                        {'kind': 'once', 'name': 'meet', 'binary': name + '_meet.py', 'serial': False},
                        {'kind': 'once', 'name': 'shared', 'binary': 'shared.py', 'serial': False}]}],
                    'outputs': [{'path': name + '.txt', 'baseline': name + '_baseline.txt', 'suites': ['c']}],
                    'report': report}
        return {'default': 'one', 'profiles': {'one': profile('one', 'one.json'),
                                               'two': profile('two', 'two.json')}}

    def test_cli_variant_all_runs_profiles_together_with_separate_reports(self):
        (self.root/'test_suites.json').write_text(json.dumps(self.two_profile_config()))
        for name, other in (('one', 'two'), ('two', 'one')):
            # Each profile's first test waits until the other profile has started.
            self.script(name + '_meet.py', "from pathlib import Path\nimport time\nPath('%s.started').touch()\n"
                        "end=time.monotonic()+3\nwhile not Path('%s.started').exists():\n"
                        "    assert time.monotonic()<end, 'profiles ran one at a time'\n    time.sleep(.01)\n"
                        "print('met')\n" % (name, other))
            (self.root/(name + '_baseline.txt')).write_text('Mon old date\nmet\nshared\nTue old date\n')
        self.script('shared.py', "import os,time\nfd=os.open('shared.dat', os.O_CREAT|os.O_EXCL|os.O_WRONLY)\n"
                    "time.sleep(.2)\nos.close(fd)\nos.unlink('shared.dat')\nprint('shared')\n")
        code, output = self.invoke('--variant', 'all', '-j', '4')
        self.assertEqual(code, 0, output)
        for name in ('one', 'two'):
            report = json.loads((self.root/'output'/(name + '.json')).read_text())
            self.assertEqual(report['profile'], name)
            self.assertEqual(report['counts']['passed'], 2, output)
            self.assertIn('met\nshared', (self.root/'output'/(name + '.txt')).read_text())
        (self.root/'two_baseline.txt').write_text('Mon old date\nchanged\nshared\nTue old date\n')
        for name in ('one', 'two'): (self.root/(name + '.started')).unlink()
        code, output = self.invoke('--variant', 'all', '-j', '4')
        self.assertEqual(code, 1, output)
        code, output = self.invoke('--variant', 'all', '--list')
        self.assertEqual(code, 0, output)
        self.assertIn('== one\n', output)
        self.assertIn('== two\n', output)

    def test_cli_variant_all_refuses_profiles_sharing_an_output(self):
        config = self.two_profile_config()
        config['profiles']['two']['report'] = 'one.json'
        (self.root/'test_suites.json').write_text(json.dumps(config))
        with self.assertRaises(SystemExit):
            self.invoke('--variant', 'all')
        # A single profile is unaffected.
        (self.root/'one_meet.py').write_text('print("met")\n')
        self.script('shared.py', 'print("shared")\n')
        code, output = self.invoke('--variant', 'one', '--no-compare')
        self.assertEqual(code, 0, output)

    def test_cli_opt_in_unit_tests_run_only_when_enabled(self):
        (self.root/'tests').mkdir()
        for name in ('test_fast', 'test_slow'):
            (self.root/'tests'/(name + '.py')).write_text('import unittest\n')
        config = {'default': 'demo', 'profiles': {'demo': {'name': 'demo', 'suites': [{'id': 'unit', 'segments': [
            {'kind': 'unittest', 'parallel': True, 'opt_in_modules': ['test_slow']}]}],
            'outputs': [{'path': 'unit.txt', 'suites': ['unit']}]}}}
        (self.root/'test_suites.json').write_text(json.dumps(config))
        code, output = self.invoke('--list')
        self.assertEqual(code, 0, output)
        self.assertIn('unit/test_fast [', output)
        self.assertIn('unit/test_slow [opt-in: --enable-unit-test test_slow]', output)
        code, output = self.invoke('--list', '--enable-unit-test', 'test_slow')
        self.assertEqual(code, 0, output)
        self.assertNotIn('opt-in', output)
        self.assertIn('unit/test_slow [', output)
        with self.assertRaises(SystemExit):
            self.invoke('--list', '--enable-unit-test', 'test_fast')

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

    def test_baseline_uses_selected_levels_and_checks_other_exit_statuses(self):
        config = self.config()
        profile = config['profiles']['demo']
        profile['suites'][0].update(opts=['0', '2'], segments=[
            {'kind': 'once', 'name': 'echo', 'binary': 'echo{opt}.py', 'label': 'test echo'},
        ])
        profile['outputs'][0]['baseline_opts'] = ['2']
        (self.root / 'test_suites.json').write_text(json.dumps(config))
        (self.root / 'baseline.txt').write_text('test echo\nhello\n')
        self.script('echo0.py', 'print("extra")\n')
        self.script('echo2.py', 'print("hello")\n')
        code, output = self.invoke()
        self.assertEqual(code, 0, output)
        transcript = (self.root / 'output/result.txt').read_text()
        self.assertIn('=== c/bin0/echo ===\ntest echo\nextra', transcript)
        self.assertIn('test echo\nhello', transcript)
        self.script('echo0.py', 'raise SystemExit(1)\n')
        code, output = self.invoke()
        self.assertEqual(code, 1, output)

    def test_checkout_metadata_is_portable_but_filenames_and_sizes_are_checked(self):
        old = ('rw-r--r-- 123 2026-01-02 03:04:05 /Users/david/OneDrive/sparcos/c_tests/ff.c\n'
               '31 AT_EXECFN string address 0x1234 "/Users/david/OneDrive/sparcos/c_tests/bin2/taux.elf"\n')
        new = old.replace('/Users/david/OneDrive/', '/Users/davidlee/github/').replace('rw-r--r--', 'rwxrwxrwx').replace('2026-01-02', '2026-11-12').replace('0x1234', '0x5678')
        norm = lambda s: m.normalize(s, runtime_fields=True)
        self.assertEqual(norm(old), norm(new))
        for before, after in [('123 ', '124 '), ('ff.c', 'wrong.c'), ('taux.elf', 'wrong.elf')]:
            self.assertNotEqual(norm(old), norm(new.replace(before, after)))

    def test_inherited_timezone_is_optional_but_explicit_timezone_remains_checked(self):
        a = ("environment variable 1: TZ=PacificDaylightTime+8\n"
             "penv[ 3 ]: 'TZ=PacificDaylightTime+8'\n"
             "before TZ is set: tz: 'PacificDaylightTime+8', year: 2026, month 1, day 2, hour 3, min 4, sec 5\n"
             "east coast time: set tz 'TZ=EST+5' tz: 'EST+5', year: 2026, month 1, day 2, hour 3, min 4, sec 5\n")
        b = '\n'.join(a.splitlines()[2:]).replace("tz: 'PacificDaylightTime+8'", "tz: '(null)'")
        norm = lambda s: m.normalize(s, runtime_fields=True)
        self.assertEqual(norm(a), norm(b))
        self.assertNotEqual(norm(a), norm(b.replace('EST+5', 'EST+6')))
        self.assertNotEqual(norm("penv[ 0 ]: 'solo=iu'"), norm("penv[ 0 ]: 'solo=wrong'"))

    def test_custom_m68_exception_pointer_is_an_address_not_an_ignored_aux_entry(self):
        norm = lambda s: m.normalize(s, runtime_fields=True)
        line = '1768489065 UNKNOWN unknown 0xbe58'
        self.assertEqual(norm(line), norm(line.replace('0xbe58', '0xc790')))
        self.assertNotEqual(norm(line), norm(line.replace('1768489065', '1768489066')))
        self.assertNotEqual(norm('42 UNKNOWN unknown 0x123'), norm('42 UNKNOWN unknown 0x456'))

    def test_optional_header_constants_accept_only_known_values(self):
        norm = lambda s: m.normalize(s, runtime_fields=True)
        self.assertEqual(norm('echoke 0x800\niutf8 0x4000\nc_cc elements: 0x13'), norm('c_cc elements: 0x20'))
        self.assertNotEqual(norm('echoke 0x801\nc_cc elements: 0x13'), norm('c_cc elements: 0x20'))
        self.assertNotEqual(norm('c_cc elements: 0x14'), norm('c_cc elements: 0x20'))
        self.assertNotEqual(norm('TIOCGWINSZ 0x5413'), norm('TIOCGWINSZ 0x5414'))

    def test_compiler_tolerance_is_limited_to_affected_ttypes_fields(self):
        a = 'cast: types int32 + int16, size 3, sumA 749275686, sumB -14620, sumC -1079898496'
        b = a.replace('sumB -14620', 'sumB 32766')
        self.assertTrue(m.equivalent_numeric_line(a, b))
        for before, after in [('sumA 749275686', 'sumA 749275687'), ('sumC -1079898496', 'sumC -1079898495'), ('size 3', 'size 4'), ('int16', 'int8'), ('sumB 32766', 'sumB nan')]:
            self.assertFalse(m.equivalent_numeric_line(a, b.replace(before, after)))
        a = 'cast: types float + uint64, size 5, sumA 1.2933e+12, sumB 2.84525340262e+12, sumC 5.69051e+12'
        self.assertTrue(m.equivalent_numeric_line(a, a.replace('2.84525340262e+12', '2.84525346816e+12')))
        self.assertFalse(m.equivalent_numeric_line(a, a.replace('2.84525340262e+12', '2.8454e+12')))
        self.assertFalse(m.equivalent_numeric_line(a, a.replace('uint64', 'int64')))

    def test_numeric_tolerance_preserves_ieee_edges_and_matrix_results(self):
        for a, b in [('-0.0','0.0'), ('0.0','1e-20'), ('nan','1'), ('inf','1e30'), ('-1','1')]:
            self.assertFalse(m.close_printed_float(a, b))
        self.assertTrue(m.equivalent_numeric_line('r32 acos: 1.24685', 'r32 acos: 1.2468499'))
        self.assertFalse(m.equivalent_numeric_line('r32 acos: 1.24685', 'r32 acos: 1.2469'))
        self.assertFalse(m.equivalent_numeric_line('answer 1.24685', 'answer 1.2468499'))
        a = 'float dim 7: sum 6440.0, dotsum 815.0, sqrtsum 538.1'
        b = a.replace('815.0','1079.0').replace('538.1','818.7')
        self.assertFalse(m.equivalent_numeric_line(a, b))
        self.assertEqual(m.comparison_actual([a],[b]), ([b],0))
        self.assertNotEqual(m.normalize('tf128 failure', runtime_fields=True), m.normalize('tf128 completed with great success', runtime_fields=True))

    def test_missing_rows_and_blank_line_policy_remain_explicit(self):
        a = 'r32 acos: 1.24685'
        b = 'r32 acos: 1.2468499'
        self.assertEqual(m.comparison_actual([a], [b]), ([a],1))
        self.assertEqual(m.comparison_actual([a,'required result'], [b]), ([b],0))
        self.assertNotEqual(m.normalize('a\n\nb'), m.normalize('a\nb'))
        self.assertEqual(m.normalize('a\n\nb', ignore_blank_lines=True), m.normalize('a\nb', ignore_blank_lines=True))

    def test_cli_reports_accepted_numeric_variants_and_rejects_real_changes(self):
        (self.root/'test_suites.json').write_text(json.dumps(self.config()))
        expected = 'cast: types int32 + int16, size 3, sumA 749275686, sumB -14620, sumC -1079898496'
        observed = expected.replace('sumB -14620', 'sumB 32766')
        (self.root/'baseline.txt').write_text('test echo\n' + expected + '\nanswer 42\n')
        self.script('echo.py', 'print(' + repr(observed) + ')\nprint("answer 42")\n')
        code, output = self.invoke()
        self.assertEqual(code, 0, output)
        report = json.loads((self.root/'output/runall_results.json').read_text())
        self.assertEqual(report['comparisons'][0]['tolerated_numeric_lines'], 1)
        self.assertIn(observed, (self.root/'output/result.txt').read_text())
        self.script('echo.py', 'print(' + repr(observed) + ')\nprint("answer 43")\n')
        code, output = self.invoke()
        self.assertEqual(code, 1, output)
        self.assertIn('answer 43', (self.root/'output/result.txt.diff').read_text())

    def test_rust_duration_units_are_metadata_but_counts_remain_significant(self):
        norm = lambda s: m.normalize(s, runtime_fields=True)
        expected = norm('serial runtime: 1.250ms\nmoves: 6493\niterations: 1')
        for duration in ['918µs','918μs','918us','950ns','1.2s','4ms']:
            actual = 'serial runtime: '+duration+'\nmoves: 6493\niterations: 1'
            self.assertEqual(expected,norm(actual))
            self.assertNotEqual(expected,norm(actual.replace('moves: 6493','moves: 6494')))
            self.assertNotEqual(expected,norm(actual.replace('iterations: 1','iterations: 2')))
        self.assertNotEqual(norm('serial runtime: invalid'),norm('serial runtime: 1ms'))


class RustNormalizedComparisonTests(unittest.TestCase):
    def test_f32_acos_tolerance_survives_whitespace_normalization(self):
        for whitespace in ('exact', 'all', 'collapse'):
            expected=m.normalize('r32 acos: 1.2468499',whitespace)
            actual=m.normalize('r32 acos: 1.24685',whitespace)
            self.assertEqual(m.comparison_actual(expected,actual),(expected,1))
            for value in ('1.2469','0','-0','nan','inf'):
                changed=m.normalize('r32 acos: '+value,whitespace)
                self.assertEqual(m.comparison_actual(expected,changed),(changed,0))
            for label in ('r64 acos','r32 sin','answer'):
                a=m.normalize(label+': 1.2468499',whitespace)
                b=m.normalize(label+': 1.24685',whitespace)
                self.assertEqual(m.comparison_actual(a,b),(b,0))
        expected=m.normalize('r32 acos: 1.2468499\nrequired row','all')
        actual=m.normalize('r32 acos: 1.24685','all')
        self.assertEqual(m.comparison_actual(expected,actual),(actual,0))

if __name__=='__main__': unittest.main()
