"""Execute real m68 libgcc code; QEMU cross-checks the emulator when available."""
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class IEEERuntimeTests(unittest.TestCase):
    def prefix(self, version, env):
        candidates = [Path(os.environ[env])] if env in os.environ else []
        candidates += [ROOT / ('gcc-' + version + '-linux'), ROOT / ('gcc-' + version + '-macos'),
                       Path.home() / 'outrun' / version]
        for p in candidates:
            if (p / 'bin/m68k-elf-g++').is_file():
                return p
        self.skipTest('Install m68 GCC ' + version + ' or set ' + env)

    def probe(self, prefix, wrapped):
        if not (ROOT / 'm68').is_file():
            self.skipTest('Build the native m68 emulator first')
        with tempfile.TemporaryDirectory(prefix='m68-ieee-') as temp:
            work = Path(temp)
            tool = prefix / 'bin/m68k-elf-'
            def run(command):
                p = subprocess.run(list(map(str, command)), capture_output=True, timeout=120)
                self.assertEqual(p.returncode, 0, p.stderr.decode(errors='replace'))
                return p.stdout
            run([str(tool)+'g++', '-O2', '-mcpu=68000', '-ffreestanding', '-fno-exceptions', '-fno-rtti',
                 '-c', ROOT/'tests/ieee_probe.cxx', '-o', work/'probe.o'])
            run([str(tool)+'as', '-mcpu=68000', ROOT/'tests/ieee_probe_start.s', '-o', work/'start.o'])
            flags=[];objects=[work/'start.o', work/'probe.o']
            if wrapped:
                run([str(tool)+'g++', '-O2', '-mcpu=68000', '-ffreestanding', '-fno-exceptions', '-fno-rtti',
                     '-x', 'c++', '-c', ROOT/'c_tests/m68_ieee_compat.c', '-o', work/'compat.o'])
                objects += [work/'compat.o']
                flags += ['-Wl,--wrap=__divdf3,--wrap=__extendsfdf2,--wrap=__divsf3,--wrap=__truncdfsf2,--wrap=__addsf3,--wrap=__subsf3']
            run([str(tool)+'g++', '-mcpu=68000', '-nostdlib', '-Wl,-e,_start,-Ttext=0x10000',
                 *flags, *objects, '-lgcc', '-o', work/'probe.elf'])
            actual=run([ROOT/'m68', work/'probe.elf', 'emulator'])
            self.assertEqual(len(actual)%24, 0)
            self.assertGreaterEqual(len(actual)//24, 79)
            for n in range(0,len(actual),24):
                value,expected,mask=struct.unpack('>QQQ',actual[n:n+24])
                self.assertEqual(value&mask,expected&mask,
                    'record %d: got %016x expected %016x mask %016x' % (n//24,value,expected,mask))
            if shutil.which('qemu-m68k'):
                reference=run(['qemu-m68k',work/'probe.elf'])
                self.assertEqual(actual,reference,'m68 and QEMU executed the same arithmetic differently')

    def test_modern_runtime_needs_no_wrapper(self):
        self.probe(self.prefix('16.2.0','M68_MODERN_GCC'), False)

    def test_legacy_wrapper(self):
        self.probe(self.prefix('8.2.0','M68_LEGACY_GCC'), True)

    def test_wrapper_also_preserves_modern_runtime(self):
        self.probe(self.prefix('16.2.0','M68_MODERN_GCC'), True)


if __name__ == '__main__':
    unittest.main()
