"""Run the real debugger and ensure incomplete/broken sessions are rejected."""
import importlib.util
import os
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('ddt_session', ROOT / 'cpm/test_ddt.py')
ddt = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ddt)


class DdtSessionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (ROOT / ('m68.exe' if os.name == 'nt' else 'm68')).is_file():
            raise unittest.SkipTest('Build m68 first')
        with tempfile.TemporaryDirectory(prefix='m68-ddt-test-') as directory:
            cls.stdout, cls.trace, cls.status = ddt.run_session(ddt.emulator_command(), directory)

    def test_real_debugging_session(self):
        ddt.validate_session(self.stdout, self.trace, self.status)

    def test_breakpoint_must_restore_the_original_instruction(self):
        self.assertIn('23C0 0000 8040', self.stdout)
        broken = self.stdout.replace('23C0 0000 8040', '4AFC 0000 8040', 1)
        with self.assertRaisesRegex(AssertionError, 'breakpoint instruction was not restored'):
            ddt.validate_session(broken, self.trace, self.status)

    def test_single_step_must_produce_the_expected_registers(self):
        self.assertIn('0000000B 00000002', self.stdout)
        broken = self.stdout.replace('0000000B 00000002', '0000000C 00000002', 1)
        with self.assertRaisesRegex(AssertionError, 'Incorrect data registers'):
            ddt.validate_session(broken, self.trace, self.status)

    def test_memory_patch_must_be_visible_in_the_dump(self):
        broken = self.stdout.replace('00000003 12345678', '00000003 DEADBEEF', 1)
        with self.assertRaisesRegex(AssertionError, 'Memory display/store/patch'):
            ddt.validate_session(broken, self.trace, self.status)

    def test_trace_exception_must_actually_execute(self):
        broken = self.trace.replace('invoked trap 9 == trace', 'trace exception missing')
        with self.assertRaisesRegex(AssertionError, 'Single stepping did not use the trace exception'):
            ddt.validate_session(self.stdout, broken, self.status)

    def test_exception_return_must_preserve_nonzero_condition_flags(self):
        self.assertIn('ST=001F', self.stdout)
        broken = self.stdout.replace('ST=001F', 'ST=0000', 1)
        with self.assertRaisesRegex(AssertionError, 'Exception return did not restore stacks/status'):
            ddt.validate_session(broken, self.trace, self.status)


if __name__ == '__main__':
    unittest.main()
