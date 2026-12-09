"""Standalone comparisons must select the guest compiler's reference."""
import gzip
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class Elfto68kBaselineTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='elfto68k baseline ')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.folder = self.root / 'elfto68k'
        self.folder.mkdir()
        shutil.copy2(ROOT / 'runall.py', self.root / 'runall.py')
        shutil.copy2(ROOT / 'elfto68k/compare-baseline.py', self.folder)
        (self.folder / 'baseline_test_elfto68k.txt').write_text(
            'Fri 05/08/2026 9:14:19.29\nelfto68k.cxx\nanswer 8\n123 ms for 1 iterations\n')
        with gzip.open(self.folder / 'baseline_test_elfto68k_linux.txt.gz', 'wt') as output:
            output.write('2026-12-06T11:14:56-08:00\nanswer 16\n')

    def compare(self, version, output):
        transcript = self.folder / 'actual.txt'
        transcript.write_text(output)
        return subprocess.run([sys.executable, str(self.folder / 'compare-baseline.py'),
                               version, str(transcript)], capture_output=True, text=True)

    def test_gcc16_selects_compressed_reference(self):
        result = self.compare('16.2.0', 'Tue Dec 8 12:00:00 PST 2026\nanswer 16\n')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('baseline_test_elfto68k_linux.txt.gz', result.stdout)

    def test_gcc8_selects_legacy_reference_and_ignores_build_metadata(self):
        result = self.compare('8.2.0', 'answer  8\n456 ms for 1 iterations\n')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('baseline_test_elfto68k.txt (GCC 8.2.0)', result.stdout)

    def test_real_output_difference_fails(self):
        result = self.compare('16.2.0', 'answer 8\n')
        self.assertEqual(result.returncode, 1)
        self.assertIn('-answer16', result.stdout)
        self.assertIn('+answer8', result.stdout)

    def test_unknown_compiler_does_not_use_an_unrelated_reference(self):
        result = self.compare('17.1.0', 'answer 16\n')
        self.assertEqual(result.returncode, 2)
        self.assertIn('No elfto68k baseline for GCC 17.1.0', result.stderr)

    def test_missing_reference_is_an_error(self):
        (self.folder / 'baseline_test_elfto68k_linux.txt.gz').unlink()
        result = self.compare('16.2.0', 'answer 16\n')
        self.assertEqual(result.returncode, 2)


if __name__ == '__main__':
    unittest.main()
