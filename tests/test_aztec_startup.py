"""Run both Aztec startups with dirty BSS, argument boundaries, and exit cleanup."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = r'''
#include <stdio.h>
#ifndef AZTEC36
#include <stdlib.h>
#include <string.h>
#else
extern FILE *fopen();
#endif
#include <fcntl.h>
extern unsigned char big_bss[];
extern long defdma;
#ifndef AZTEC36
static void first(void) { puts("atexit first"); }
static void second(void) { puts("atexit second"); }
#endif
int main(argc, argv, envp) int argc; char **argv; char **envp;
{
    long i;
    FILE *fp;
    int fd;
    if (envp != 0 || argv[argc] != 0 || strcmp(argv[0], "cpmapp") != 0) {
        puts("bad main arguments"); return 1;
    }
    for (i = 0; i < 16384L; ++i)
        if (big_bss[i] != 0) { puts("BSS not cleared"); return 2; }
    /* BDOS and file I/O reuse the original command-tail DMA area. */
    memset((char *)defdma, '?', 128);
    printf("argc %d\n", argc);
    for (i = 0; i < argc; ++i) printf("arg %ld %s\n", i, argv[i]);
#ifndef AZTEC36
    if (atexit(first) != 0 || atexit(second) != 0) {
        puts("atexit failed"); return 3;
    }
#endif
    fp = fopen("STDIO.DAT", "w");
    if (fp == 0 || fwrite("buffered", 1, 8, fp) != 8) {
        puts("stdio failed"); return 4;
    }
    fd = open("RAW.DAT", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0 || write(fd, "raw", 3) != 3) {
        puts("raw I/O failed"); return 5;
    }
    /* Returning must run atexit, flush stdio, and close the raw descriptor. */
    return 37;
}
'''


class _AztecStartupChecks:
    @classmethod
    def setUpClass(cls):
        cls.dos = shutil.which('ntvdm')
        cls.emulator = ROOT / ('m68.exe' if os.name == 'nt' else 'm68')
        if not cls.dos or not cls.emulator.is_file():
            raise unittest.SkipTest('Build ntvdm and m68 first')
        cls.aztec = ROOT / ('aztec68k' if cls.legacy else 'aztec68k_5.2a')
        cls.temp = tempfile.TemporaryDirectory(prefix='aztec-startup-')
        cls.addClassCleanup(cls.temp.cleanup)
        cls.work = Path(cls.temp.name)
        # Build our runtime objects with the normal script, not canned binaries. mlib.sh passes -u, which only
        # ntvdm builds for case-sensitive file systems accept, so Windows uses mlib.bat.
        if os.name == 'nt':
            script = [os.environ.get('COMSPEC', 'cmd.exe'), '/d', '/c', 'call', str(cls.aztec / 'tests/mlib.bat')]
        else:
            script = ['bash', './mlib.sh']
        cls.run_command(script, cls.aztec / 'tests')
        objects = ['C68K.LIB'] if cls.legacy else ['AZCPM.R', 'AZMALLOC.R', 'C68K.LIB']
        for name in objects:
            shutil.copy2(cls.aztec / 'tests' / name, cls.work / name)
        for name in ('AS68.EXE', 'C68.EXE', 'LN68.EXE'):
            shutil.copy2(cls.aztec / 'BIN' / name, cls.work / name)
        startup = (cls.aztec / 'tests/CPM.ASM').read_text()
        # Poison BSS before entering the real startup: the loader's zero-filled
        # memory would otherwise hide a missing or truncated clearing loop.
        poison = '''.begin:
                move.l #__H2_org,a0
                move.l #__H2_end,d0
                sub.l #__H2_org,d0
.poison_bss:
                move.b #$a5,(a0)+
                subq.l #1,d0
                bne .poison_bss
'''
        assert startup.count('.begin:\n') == 1
        (cls.work / 'CPM.ASM').write_text(startup.replace('.begin:\n', poison, 1))
        (cls.work / 'PROBE.C').write_text(('#define AZTEC36\n' if cls.legacy else '') + SOURCE)
        # Add a sizeable BSS block while staying within the small data model.
        (cls.work / 'GUARD.ASM').write_text(' public _big_bss\n bss _big_bss,16384\n end\n')
        cls.run_dos('AS68.EXE', 'CPM.ASM', '-o', 'CPM.R')
        cls.run_dos('AS68.EXE', 'GUARD.ASM', '-o', 'GUARD.R')
        cls.run_dos('C68.EXE', '-IC:\\INCLUDE', '-o', 'PROBE.R', 'PROBE.C')
        objects = [] if cls.legacy else ['AZCPM.R', 'AZMALLOC.R']
        libraries = ['-lC68K'] if cls.legacy else ['-lm', '-lC68K']
        cls.run_dos('LN68.EXE', '+C', '8100', '-t', 'CPM.R', *objects,
                    'PROBE.R', *libraries, 'GUARD.R', '-T', '-O', 'PROBE.68K')

    @classmethod
    def run_command(cls, command, cwd):
        result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=120)
        if result.returncode:
            raise AssertionError(' '.join(map(str, command)) + '\n' + result.stdout + result.stderr)
        return result

    @classmethod
    def run_dos(cls, tool, *arguments):
        lib = 'C:\\LIB' if cls.legacy else 'C:\\LIB\\LIBS'
        upper = [] if os.name == 'nt' else ['-u'] # Windows paths aren't case-sensitive; its ntvdm has no -u
        return cls.run_command([cls.dos, *upper, '-r:' + str(cls.aztec),
                                '-e:CLIB68=' + lib + ';PATH=C:\\BIN\\',
                                tool, *arguments], cls.work)

    def check_arguments(self, tail, expected):
        result = self.run_command([str(self.emulator), str(self.work / 'PROBE.68K'), *tail], self.work)
        args = ['cpmapp'] + expected
        output = ['argc %d' % len(args)] + ['arg %d %s' % (i, a) for i, a in enumerate(args)]
        if not self.legacy:
            output += ['atexit second', 'atexit first']
        self.assertEqual(result.stdout.splitlines(), output)
        self.assertEqual(result.stderr, '')
        self.assertTrue((self.work / 'STDIO.DAT').read_bytes().startswith(b'buffered'))
        self.assertTrue((self.work / 'RAW.DAT').read_bytes().startswith(b'raw'))

    def test_empty_tail(self):
        self.check_arguments([], [])

    def test_repeated_and_trailing_spaces(self):
        self.check_arguments(['alpha   beta  '], ['alpha', 'beta'])

    def test_maximum_loader_tail(self):
        self.check_arguments(['x' * 126], ['x' * 126])

    def test_many_arguments(self):
        self.check_arguments([' '.join(['x'] * 63)], ['x'] * 63)


class AztecStartupTests(_AztecStartupChecks, unittest.TestCase):
    legacy = False


class Aztec36StartupTests(_AztecStartupChecks, unittest.TestCase):
    legacy = True


if __name__ == '__main__':
    unittest.main()
