"""Check selection and compatibility linking without building a compiler."""
import os
import platform
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
HOST_SUFFIX = 'macos' if platform.system() == 'Darwin' else 'linux'

class ToolchainTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        (self.root/'elfto68k').mkdir()
        shutil.copy2(ROOT/'elfto68k/toolchain.sh', self.root/'elfto68k/toolchain.sh')
        for version in ('16.2.0', '8.2.0'):
            prefix=self.root/('gcc-'+version+'-'+HOST_SUFFIX)
            (prefix/'bin').mkdir(parents=True)
            for name in ('gcc','as'):
                p=prefix/('bin/m68k-elf-'+name)
                p.write_text('#!/bin/sh\ncase "$1" in -print-file-name=include) echo /fake/include;; *) echo '+version+';; esac\n')
                p.chmod(0o755)

    def select(self, **overrides):
        env=dict(os.environ)
        for key in ('GCCPATH','M68_GCC_VERSION','M68_IEEE_COMPAT','gccver'):
            env.pop(key,None)
        env.update(overrides)
        result=subprocess.run(['bash','-c','source "$1"; printf "%s\\n" "$gccver" "$gccpath" "${gcc_compat_source[*]}" "${gcc_compat_flags[*]}"',
                               'test',str(self.root/'elfto68k/toolchain.sh')],env=env,capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        return result.stdout.splitlines()

    def test_prefers_modern(self):
        result=self.select()
        self.assertEqual(result[0],'16.2.0')
        self.assertTrue(result[2].endswith('c_tests/m68_ieee_compat.c'))
        self.assertTrue(result[3].endswith('c_tests/m68_ieee_compat.flags'))

    def test_legacy_fallback_wraps(self):
        shutil.rmtree(self.root/('gcc-16.2.0-'+HOST_SUFFIX))
        result=self.select()
        self.assertEqual(result[0],'8.2.0')
        self.assertTrue(result[2].endswith('c_tests/m68_ieee_compat.c'))
        self.assertTrue(result[3].endswith('c_tests/m68_ieee_compat.flags'))

    def test_explicit_legacy_and_optout(self):
        result=self.select(M68_GCC_VERSION='8.2.0',M68_IEEE_COMPAT='0')
        self.assertEqual(result[0],'8.2.0')
        self.assertEqual(result[2:4],['',''])

    def test_explicit_prefix_wins(self):
        result=self.select(GCCPATH=str(self.root/('gcc-8.2.0-'+HOST_SUFFIX)))
        self.assertEqual(result[0],'8.2.0')
        self.assertTrue(result[3].endswith('c_tests/m68_ieee_compat.flags'))

if __name__ == '__main__':
    unittest.main()
