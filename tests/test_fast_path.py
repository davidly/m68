"""Common-instruction shortcuts must match the original 68000 decoder."""
import os
from pathlib import Path
import random
import shlex
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
COUNT = int(os.environ.get('M68_FAST_PROGRAMS', '10000'))
SEED = int(os.environ.get('M68_FAST_SEED', '1'))
EDGES = [0, 1, 2, 7, 8, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff,
         0x7fffffff, 0x80000000, 0xffffffff, 0xffffff00, 0xffff0000]


def write_programs(path, count, seed):
    rng = random.Random(seed)
    with path.open('wb') as f:
        f.write(struct.pack('<I', count))
        for n in range(count):
            d = [rng.choice(EDGES) if rng.randrange(2) else rng.getrandbits(32) for _ in range(8)]
            a = [0x3000 + i * 0x200 for i in range(7)] + [0xf000]
            code = bytearray()

            def word(value):
                code.extend(struct.pack('>H', value & 0xffff))

            def long(value):
                code.extend(struct.pack('>I', value & 0xffffffff))

            status = 0x2000 | rng.randrange(32)
            word(0x44fc)  # Load CCR; this is legal in user and supervisor modes.
            word(status)
            for _ in range(64):
                src, dst, kind = rng.randrange(8), rng.randrange(8), rng.randrange(23)
                if kind == 0:
                    word(0x7000 | dst << 9 | rng.randrange(256))  # moveq
                elif kind == 1:
                    word(rng.choice([0x1000, 0x2000, 0x3000]) | dst << 9 | src)
                elif kind in (2, 3):
                    # Keep address registers pointing into the data area.
                    ar = rng.randrange(7)
                    word(0x207c | ar << 9)
                    long(0x3000 + rng.randrange(0, 0x800, 2))
                    if kind == 2:
                        mode = rng.choice([2, 3, 4, 5])
                        word(0x2000 | dst << 9 | mode << 3 | ar)
                    else:
                        mode = rng.choice([2, 3, 4, 5])
                        word(0x2000 | ar << 9 | mode << 6 | src)
                    if mode == 5:
                        word(rng.choice([-128, -2, 0, 2, 126]))
                elif kind == 4:
                    word(0x2000 | dst << 9 | 0x3c)
                    long(rng.choice(EDGES))
                elif kind == 5:
                    word(0x4840 | src)  # swap
                elif kind == 6:
                    word(0x4200 | rng.randrange(3) << 6 | src)  # clr
                elif kind == 7:
                    word(0x4a80 | src)  # tst.l
                elif kind == 8:
                    word(0x5000 | dst << 9 | rng.randrange(2) << 8 | 0x80 | src)
                elif kind == 9:
                    word(0x5000 | dst << 9 | rng.randrange(2) << 8 | 0x88 | rng.randrange(7))
                elif kind in (10, 11, 12, 13, 14):
                    word([0xd080, 0x9080, 0xb080, 0xc080, 0x8080][kind - 10] | dst << 9 | src)
                elif kind == 15:
                    word(0x0280 | src)
                    long(rng.choice(EDGES))
                elif kind == 16:
                    word(0xe080 | dst << 9 | rng.randrange(2) << 8 | rng.randrange(2) << 3 | src)
                elif kind == 17:
                    condition = rng.choice([0, *range(2, 16)])
                    if rng.randrange(2):
                        word(0x6002 | condition << 8)
                    else:
                        word(0x6000 | condition << 8)
                        word(4)
                    word(0x4e71)  # branch skips this nop
                elif kind == 18:
                    word(0x7003 | src << 9)
                    word(0x4e71)
                    word(0x51c8 | src)
                    word(-4)  # dbra to nop; a finite loop
                elif kind == 19:
                    # Jump forward and restore the address register before reuse.
                    ar = rng.randrange(7)
                    target = 0x1000 + len(code) + 10
                    word(0x207c | ar << 9)
                    long(target)
                    word(0x4ed0 | ar)
                    word(0x4e71)
                    word(0x207c | ar << 9)
                    long(a[ar])
                elif kind == 20:
                    target = 0x1000 + len(code) + 10
                    word(0x2f3c)  # move.l #return,-(sp)
                    long(target)
                    word(0x4e75)
                    word(0x4e71)
                elif kind == 21:
                    word(0x6102)  # bsr.s to rts; bra.s skips the subroutine
                    word(0x6002)
                    word(0x4e75)
                else:
                    ar = rng.randrange(7)
                    target = 0x1000 + len(code) + 12
                    word(0x207c | ar << 9)
                    long(target)
                    word(0x20bc | ar << 9)  # Replace the following two instructions.
                    long((0x7000 | dst << 9 | rng.randrange(256)) << 16 | 0x4e71)
                    word(0x4e71)
                    word(0x4e71)
                    word(0x207c | ar << 9)
                    long(a[ar])
            word(0x40f9)  # Save SR without changing condition codes.
            long(0x2800)
            word(0x4e40)  # trap #0 ends the program
            word(0x4e71)  # next fetch is valid when the stop flag is checked
            f.write(struct.pack('<19I', *d, *a, status, int(n % 97 == 0), len(code)))
            f.write(code)


class FastPathTests(unittest.TestCase):
    def test_saved_random_programs(self):
        compiler = shlex.split(os.environ.get('CXX', '')) or [shutil.which('g++') or shutil.which('clang++') or '']
        if not compiler[0]:
            self.skipTest('A native GNU-compatible C++ compiler is required')
        with tempfile.TemporaryDirectory(prefix='m68-fast-path-') as folder:
            folder = Path(folder)
            programs = folder / 'programs.bin'
            write_programs(programs, COUNT, SEED)
            results = {}
            for name, flags in [('fast', []), ('original', ['-DM68_NO_FAST_PATH'])]:
                command = compiler + ['-std=c++17', '-O2', '-DNDEBUG', '-DM68', '-fsigned-char', '-I' + str(ROOT),
                                      *flags, str(ROOT / 'tests/fast_path_fuzz.cxx'), '-o', str(folder / name)]
                built = subprocess.run(command, capture_output=True, text=True, timeout=1800)
                self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
                result = subprocess.run([str(folder / name), str(programs)], capture_output=True, text=True, timeout=1800)
                self.assertEqual(result.returncode, 0, name + ': ' + result.stdout[-1000:] + result.stderr[-1000:])
                results[name] = result.stdout.splitlines()
                self.assertEqual(len(results[name]), COUNT)
            differences = [i for i in range(COUNT) if results['fast'][i] != results['original'][i]]
            self.assertFalse(differences, 'seed %d; first differing programs: %s' % (SEED, differences[:10]))


if __name__ == '__main__':
    unittest.main()
