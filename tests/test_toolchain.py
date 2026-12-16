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

@unittest.skipIf(os.name == 'nt', 'Exercises the POSIX m68 toolchain selector')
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
        result=subprocess.run(['bash','-c','source "$1" && printf "%s\\n" "$gccver" "$gccpath" "${gcc_compat_source[*]}" "${gcc_compat_flags[*]}"',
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


@unittest.skipUnless(os.name == 'nt', 'Exercises the Windows m68 toolchain selector')
class WindowsToolchainTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='m68 toolchain ')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        tools = self.root / 'tools'
        tools.mkdir()
        for name in ('select-m68k-gcc.bat', 'm68-ieee-compat.bat'):
            shutil.copy2(ROOT / 'tools' / name, tools / name)
        for version in ('16.2.0', '8.2.0'):
            directory = self.root / ('gcc-' + version) / 'bin'
            directory.mkdir(parents=True)
            for tool in ('gcc', 'as'):
                (directory / ('m68k-elf-' + tool + '.exe')).touch()
        self.probe = self.root / 'probe.bat'
        self.probe.write_text(
            '@echo off\n'
            'call "%~dp0tools\\select-m68k-gcc.bat" "%~1"\n'
            'if errorlevel 1 exit /b %errorlevel%\n'
            'call "%~dp0tools\\m68-ieee-compat.bat"\n'
            'if errorlevel 1 exit /b %errorlevel%\n'
            'echo version=%M68_SELECTED_GCC_VERSION%\n'
            'echo args=%M68_IEEE_ARGS%\n')
        self.env = dict(os.environ)
        for name in ('M68_GCC_VERSION', 'M68_IEEE_COMPAT', 'M68_SELECTED_GCC_VERSION', 'M68_IEEE_ARGS'):
            self.env.pop(name, None)

    def select(self, *args, **env):
        return subprocess.run(['cmd.exe', '/d', '/c', 'call', str(self.probe), *args],
                              cwd=self.root.parent, env=dict(self.env, **env),
                              capture_output=True, text=True, timeout=30)

    def assert_selection(self, result, version, *, compatibility=True):
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        expected = r'..\c_tests\m68_ieee_compat.c @..\c_tests\m68_ieee_compat.flags' if compatibility else ''
        self.assertEqual(result.stdout.splitlines(), ['version=' + version, 'args=' + expected])

    def test_prefers_modern_and_falls_back_when_assembler_is_missing(self):
        self.assert_selection(self.select(), '16.2.0')
        (self.root / 'gcc-16.2.0/bin/m68k-elf-as.exe').unlink()
        self.assert_selection(self.select(), '8.2.0')

    def test_explicit_version_precedes_environment_and_can_disable_compatibility(self):
        self.assert_selection(self.select(M68_GCC_VERSION='8.2.0'), '8.2.0')
        self.assert_selection(self.select('16.2.0', M68_GCC_VERSION='8.2.0', M68_IEEE_COMPAT='0'),
                              '16.2.0', compatibility=False)

    def test_missing_explicit_toolchain_is_an_error(self):
        result = self.select('missing')
        self.assertEqual(result.returncode, 77, result.stdout + result.stderr)
        self.assertIn('gcc-missing', result.stderr)

if __name__ == '__main__':
    unittest.main()
