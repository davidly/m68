"""Exercise guest prlimit64 with a non-default stack size and real guest syscalls."""
import os
from pathlib import Path
import runpy
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
EXE = '.exe' if os.name == 'nt' else ''

SOURCE = r"""
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include "linuxem.h"
extern "C" long syscall(long, ...);


#define CHECK(x) do { if (!(x)) { printf("line %d: %s (errno %d)\n", __LINE__, #x, errno); return 1; } } while (0)
#define LIMIT(pid, resource, in, out) syscall(SYS_prlimit64, pid, resource, in, out)

int main(void) {
    const uint64_t stack = 173 * 1024;
    struct pair64 { uint64_t soft, hard; } old = {0, 0}, next = {stack / 2, stack};
    unsigned long legacy[2] = {0, 0};
    long self = syscall(SYS_getpid);
    CHECK(LIMIT(0, 3, 0, &old) == 0);
    CHECK(old.soft == stack && old.hard == stack);
    CHECK(LIMIT(self, 3, &next, &next) == 0);
    CHECK(next.soft == stack && next.hard == stack);
    CHECK(syscall(SYS_getrlimit, 3, legacy) == 0);
    CHECK(legacy[0] == stack / 2 && legacy[1] == stack);
    CHECK(LIMIT(0, 3, 0, 0) == 0);
    CHECK(LIMIT(0, 16, 0, &old) == -1 && errno == EINVAL);
    CHECK(LIMIT(-1, 3, 0, &old) == -1 && errno == ESRCH);
    CHECK(LIMIT(0, 3, (void *)-1, 0) == -1 && errno == EFAULT);
    CHECK(LIMIT(0, 3, 0, (void *)-1) == -1 && errno == EFAULT);
    next.soft = stack + 1;
    CHECK(LIMIT(0, 3, &next, 0) == -1 && errno == EINVAL);
    next.hard = stack + 1;
    CHECK(LIMIT(0, 3, &next, 0) == -1 && errno == EPERM);
    CHECK(LIMIT(0, 3, 0, &old) == 0);
    CHECK(old.soft == stack / 2 && old.hard == stack);

    // Both fields are 64 bits even for 32-bit guests.
    next.soft = UINT64_C(0x123456789);
    next.hard = UINT64_C(0xabcdef012);
    CHECK(LIMIT(0, 1, &next, 0) == 0);
    CHECK(LIMIT(0, 1, 0, &old) == 0);
    CHECK(old.soft == next.soft && old.hard == next.hard);
    puts("prlimit64 passed");
    return 0;
}
"""


class PrlimitTests(unittest.TestCase):
    def test_m68(self):
        tools = runpy.run_path(str(ROOT / 'c_tests/build-tests.py'))
        try:
            tc = tools['load_toolchain_selector']()()
        except FileNotFoundError as e:
            self.skipTest(str(e))
        self.check_guest('m68', tc, tools['Builder'])

    def check_guest(self, name, compiler, builder_class):
        emulator = ROOT / (name + EXE)
        if not emulator.is_file():
            self.skipTest('Build ' + name + ' and install its guest toolchain')
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            source, binary = work / 'probe.c', work / 'probe.elf'
            source.write_text(SOURCE)
            builder = builder_class(compiler, '2', '2', work)
            flags = builder.app_flags()
            lib = builder.newlib(flags, 'newlib')
            builder.run([[compiler['assembler'], '-mcpu=68000', 'm68start.s', '-o', builder.startup],
                         builder.link(flags, [str(source)], [str(lib), builder.startup], str(binary))], 'prlimit64')
            result = subprocess.run([emulator, '-s:173', binary], cwd=work, capture_output=True,
                                    text=True, timeout=60)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('prlimit64 passed', result.stdout)


if __name__ == '__main__':
    unittest.main()
