"""Common-instruction shortcuts must match the original 68000 decoder."""
import concurrent.futures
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


CODE = 0x1000  # programs load here
DATA = 0x3000  # memory operands stay in 0x3000-0x3fff, away from the code


def emit_word(code, value):
    code.extend(struct.pack('>H', value & 0xffff))


def emit_long(code, value):
    code.extend(struct.pack('>I', value & 0xffffffff))


def operand(rng, code, size, kind, target=None):
    """Emit setup for a random addressing mode, then return (mode, reg, extension bytes).

    kind is 'read' (any source), 'write' (Dn or alterable memory), 'memory' (alterable memory)
    or 'control' (lea/pea/jmp/jsr). Control operands resolve to target when it is given.
    Extension words that depend on their own address are completed by place().
    """
    if kind == 'read':
        modes = ['d', 'a', '(a)', '(a)+', '-(a)', 'd16a', 'd8ax', 'absw', 'absl', 'd16pc', 'd8pcx', 'imm']
        if size == 0:
            modes.remove('a')  # byte An sources aren't 68000 instructions
    elif kind == 'write':
        modes = ['d', '(a)', '(a)+', '-(a)', 'd16a', 'd8ax', 'absw', 'absl']
    elif kind == 'memory':
        modes = ['(a)', '(a)+', '-(a)', 'd16a', 'd8ax', 'absw', 'absl']
    else:
        modes = ['(a)', 'd16a', 'd8ax', 'absw', 'absl', 'd16pc', 'd8pcx']
    m = rng.choice(modes)
    address = target if target is not None else DATA + rng.randrange(0x100, 0xe00, 2)
    ext = bytearray()
    if m == 'd':
        return 0, rng.randrange(8), ext
    if m == 'a':
        return 1, rng.randrange(8), ext
    if m in ('(a)', '(a)+', '-(a)', 'd16a') and target is None and rng.randrange(8) == 0:
        # The stack pointer keeps byte accesses word-aligned; never reload it.
        return {'(a)': 2, '(a)+': 3, '-(a)': 4, 'd16a': 5}[m], 7, ext + (struct.pack('>h', rng.choice([0, 2, 4])) if m == 'd16a' else b'')
    if m in ('d8ax', 'd8pcx'):
        index = rng.randrange(8)
        k = rng.choice([-6, -2, 0, 2, 4, 8])
        emit_word(code, 0x7000 | index << 9 | (k & 0xff))  # moveq #k,Dindex
        disp = rng.choice([-8, -2, 0, 4, 10])
        word_index = rng.randrange(2) == 0
        if m == 'd8ax':
            ar = rng.randrange(7)
            emit_word(code, 0x207c | ar << 9)
            emit_long(code, address - disp - k)
            ext += struct.pack('>H', index << 12 | (0 if word_index else 0x800) | (disp & 0xff))
            return 6, ar, ext
        # (d8,pc,Xn): place() sets a jump target's displacement once its extension word is placed
        ext += struct.pack('>H', index << 12 | (0 if word_index else 0x800) | (disp & 0xff))
        return 7, 3, (ext, 'pcx', target, k)
    if m in ('(a)', '(a)+', '-(a)', 'd16a'):
        ar = rng.randrange(7)
        disp = rng.choice([-128, -2, 0, 2, 126]) if m == 'd16a' else 0
        emit_word(code, 0x207c | ar << 9)
        emit_long(code, address - disp)
        if m == 'd16a':
            ext += struct.pack('>h', disp)
        return {'(a)': 2, '(a)+': 3, '-(a)': 4, 'd16a': 5}[m], ar, ext
    if m == 'absw':
        return 7, 0, ext + struct.pack('>H', address)
    if m == 'absl':
        return 7, 1, ext + struct.pack('>I', address)
    if m == 'd16pc':  # reads stay near the code
        return 7, 2, (ext + struct.pack('>h', rng.choice([-64, -2, 0, 2, 64])), 'pc', target, 0)
    value = rng.choice(EDGES) if rng.randrange(2) else rng.getrandbits(32)
    if size == 2:
        return 7, 4, ext + struct.pack('>I', value)
    return 7, 4, ext + struct.pack('>H', value & (0xff if size == 0 else 0xffff))


def place(code, ext):
    """Append extension bytes, resolving pc-relative displacements against their own address."""
    if isinstance(ext, tuple):
        data, how, address, k = ext
        here = CODE + len(code)
        data = bytearray(data)
        if address is None:  # a data read near the code keeps its random displacement
            code.extend(data)
            return
        if how == 'pc':
            data[0:2] = struct.pack('>h', address - here)
        else:
            disp = address - here - k
            assert -128 <= disp <= 127
            data[1] = disp & 0xff
        ext = data
    code.extend(ext)


def wide_instruction(rng, code):
    """One of the forms the fast path handles beyond the original register-only set."""
    kind = rng.randrange(16)
    size = rng.randrange(3)
    d, an = rng.randrange(8), rng.randrange(7)  # never retarget a7
    if kind == 0:  # move.b/.w/.l
        hi = [1, 3, 2][size]
        sm, sr, sx = operand(rng, code, size, 'read')
        dm, dr, dx = operand(rng, code, size, 'write')
        emit_word(code, hi << 12 | dr << 9 | dm << 6 | sm << 3 | sr)
        place(code, sx)
        place(code, dx)
    elif kind == 1:  # movea.w/.l
        size = rng.choice([1, 2])
        sm, sr, sx = operand(rng, code, size, 'read')
        emit_word(code, (3 if size == 1 else 2) << 12 | an << 9 | 1 << 6 | sm << 3 | sr)
        place(code, sx)
    elif kind == 2:  # lea
        sm, sr, sx = operand(rng, code, 2, 'control')
        emit_word(code, 0x41c0 | an << 9 | sm << 3 | sr)
        place(code, sx)
    elif kind == 3:  # pea, then pop it
        sm, sr, sx = operand(rng, code, 2, 'control')
        emit_word(code, 0x4840 | sm << 3 | sr)
        place(code, sx)
        emit_word(code, 0x588f)  # addq.l #4,a7
    elif kind in (4, 5):  # jsr to an rts, or jmp over a nop
        # The target follows the instruction, so replay the same choices into a scratch copy to size it.
        scratch = bytearray(code)
        state = rng.getstate()
        sm, sr, sx = operand(rng, scratch, 2, 'control', target=0)
        ext_length = len(sx[0]) if isinstance(sx, tuple) else len(sx)
        tail = 2 if kind == 4 else 0  # bra.s over the rts
        target = CODE + len(scratch) + 2 + ext_length + tail + (0 if kind == 4 else 2)
        rng.setstate(state)
        sm, sr, sx = operand(rng, code, 2, 'control', target=target)
        emit_word(code, (0x4e80 if kind == 4 else 0x4ec0) | sm << 3 | sr)
        place(code, sx)
        if kind == 4:
            emit_word(code, 0x6002)  # bra.s past the subroutine
            assert CODE + len(code) == target
            emit_word(code, 0x4e75)
        else:
            emit_word(code, 0x4e71)  # skipped
            assert CODE + len(code) == target
    elif kind == 6:  # tst
        sm, sr, sx = operand(rng, code, size, 'read')
        emit_word(code, 0x4a00 | size << 6 | sm << 3 | sr)
        place(code, sx)
    elif kind == 7:  # clr / neg / not
        op = rng.choice([0x4200, 0x4400, 0x4600])
        sm, sr, sx = operand(rng, code, size, 'write')
        emit_word(code, op | size << 6 | sm << 3 | sr)
        place(code, sx)
    elif kind == 8:  # ext.w / ext.l
        emit_word(code, rng.choice([0x4880, 0x48c0]) | d)
    elif kind == 9:  # addq / subq to Dn, An or memory
        q = rng.randrange(8)
        if rng.randrange(4) == 0:
            emit_word(code, 0x5000 | q << 9 | rng.randrange(2) << 8 | rng.choice([1, 2]) << 6 | 1 << 3 | an)
        else:
            sm, sr, sx = operand(rng, code, size, 'write')
            emit_word(code, 0x5000 | q << 9 | rng.randrange(2) << 8 | size << 6 | sm << 3 | sr)
            place(code, sx)
    elif kind == 10:  # add / sub / cmp / and / or <ea>,Dn
        hi = rng.choice([0xd, 0x9, 0xb, 0xc, 0x8])
        sm, sr, sx = operand(rng, code, size, 'read')
        if hi in (0x8, 0xc) and sm == 1:
            sm, sr = 0, sr  # and/or have no An source
        emit_word(code, hi << 12 | d << 9 | size << 6 | sm << 3 | sr)
        place(code, sx)
    elif kind == 11:  # add / sub Dn,<ea>
        sm, sr, sx = operand(rng, code, size, 'memory')
        emit_word(code, rng.choice([0xd, 0x9]) << 12 | d << 9 | (4 + size) << 6 | sm << 3 | sr)
        place(code, sx)
    elif kind == 12:  # adda / suba / cmpa
        long_size = rng.randrange(2)
        sm, sr, sx = operand(rng, code, 2 if long_size else 1, 'read')
        emit_word(code, rng.choice([0xd, 0x9, 0xb]) << 12 | an << 9 | (7 if long_size else 3) << 6 | sm << 3 | sr)
        place(code, sx)
    elif kind == 13:  # addx / subx Dy,Dx
        emit_word(code, rng.choice([0xd, 0x9]) << 12 | d << 9 | 1 << 8 | size << 6 | rng.randrange(8))
    elif kind == 14:  # exg
        form = rng.randrange(3)
        if form == 0:
            emit_word(code, 0xc140 | d << 9 | rng.randrange(8))
        elif form == 1:
            emit_word(code, 0xc148 | an << 9 | rng.randrange(7))
        else:
            emit_word(code, 0xc188 | d << 9 | an)
    else:  # link / unlk around a stack write
        emit_word(code, 0x4e56)  # link a6,#disp
        emit_word(code, rng.choice([0, -4, -8, -32]))
        emit_word(code, 0x2f00 | rng.randrange(8))  # move.l Dn,-(sp)
        emit_word(code, 0x4e5e)  # unlk a6


def observe_flags(code, index, condition, word_branch=False):
    """Exercise Bcc while flags are lazy, then save SR without changing it.

    The conditional save records whether the branch was taken; the unconditional
    save catches flag errors even if the next generated instruction overwrites CCR.
    Separate addresses keep all observations alive until the harness hashes memory.
    """
    emit_word(code, 0x6000 | condition << 8 | (0 if word_branch else 6))
    if word_branch:
        emit_word(code, 8)
    emit_word(code, 0x40f9)  # move.w SR,abs.l; skipped when the branch is taken
    emit_long(code, 0x5000 + index * 2)
    emit_word(code, 0x40f9)
    emit_long(code, 0x4000 + index * 2)


def write_programs(path, count, seed, checkpoints=False):
    rng = random.Random(seed)
    probes = random.Random(seed ^ 0x68000)  # Preserve the instruction stream with checkpoints enabled.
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
            for index in range(64):
                src, dst, kind = rng.randrange(8), rng.randrange(8), rng.randrange(47)
                if kind == 46:  # cmpi.b/.w/.l #imm,Dn
                    size = rng.randrange(3)
                    word(0x0c00 | size << 6 | src)
                    value = rng.choice(EDGES) if rng.randrange(2) else rng.getrandbits(32)
                    if size == 2:
                        long(value)
                    else:
                        word(value)  # Byte immediates also exercise ignored upper bits.
                elif kind >= 23:
                    wide_instruction(rng, code)
                elif kind == 0:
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
                if checkpoints:
                    observe_flags(code, index, probes.choice([0, *range(2, 16)]), bool(index & 1))
            word(0x40f9)  # Save SR without changing condition codes.
            long(0x2800)
            word(0x4e40)  # trap #0 ends the program
            word(0x4e71)  # next fetch is valid when the stop flag is checked
            f.write(struct.pack('<19I', *d, *a, status, int(n % 97 == 0), len(code)))
            f.write(code)


def write_flag_cases(path):
    """Cover every branch condition/CCR combination and CMPI size/edge pair."""
    programs = []

    def save(code, d, status):
        code += struct.pack('>HH', 0x4e40, 0x4e71)
        a = [DATA + i * 0x200 for i in range(7)] + [0xf000]
        programs.append(struct.pack('<19I', *d, *a, status, 0, len(code)) + code)

    for status in range(32):
        for condition in [0, *range(2, 16)]:  # Encoding 1 is BSR, not a condition.
            for word_branch in (False, True):
                code = bytearray(struct.pack('>HH', 0x44fc, status))
                observe_flags(code, 0, condition, word_branch)
                save(code, [0] * 8, status)

    for size in range(3):
        for left in EDGES:
            for right in EDGES:
                for status in (0, 0x1f):  # CMPI must preserve X and replace NZVC.
                    reg = len(programs) % 8
                    d = [0xdeadbeef] * 8
                    d[reg] = left
                    code = bytearray(struct.pack('>HHH', 0x44fc, status, 0x0c00 | size << 6 | reg))
                    if size == 2:
                        emit_long(code, right)
                    else:
                        emit_word(code, right)
                    observe_flags(code, 0, (len(programs) % 14) + 2)
                    save(code, d, status)
    path.write_bytes(struct.pack('<I', len(programs)) + b''.join(programs))
    return len(programs)


class FastPathTests(unittest.TestCase):
    def test_saved_random_programs(self):
        compiler = shlex.split(os.environ.get('CXX', '')) or [shutil.which('clang++') or shutil.which('g++') or '']
        if not compiler[0]:
            self.skipTest('A native GNU-compatible C++ compiler is required')
        with tempfile.TemporaryDirectory(prefix='m68-fast-path-') as folder:
            folder = Path(folder)
            write_programs(folder / 'sequences.bin', COUNT, SEED)
            write_programs(folder / 'checkpoints.bin', COUNT, SEED, checkpoints=True)
            flag_count = write_flag_cases(folder / 'flags.bin')
            corpora = [('sequences', COUNT), ('checkpoints', COUNT), ('flags', flag_count)]
            results = {}
            def check(item):
                name, flags = item
                command = compiler + ['-std=c++17', '-O2', '-DNDEBUG', '-DM68', '-fsigned-char', '-I' + str(ROOT),
                                      *flags, str(ROOT / 'tests/fast_path_fuzz.cxx'), '-o', str(folder / name)]
                built = subprocess.run(command, capture_output=True, text=True, timeout=1800)
                self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
                cpu = subprocess.run([str(folder / name), '--cpu-tests'], capture_output=True, text=True, timeout=30)
                self.assertEqual(cpu.returncode, 0, name + ': ' + cpu.stdout + cpu.stderr)
                for corpus, count in corpora:
                    result = subprocess.run([str(folder / name), str(folder / (corpus + '.bin'))],
                                            capture_output=True, text=True, timeout=1800)
                    self.assertEqual(result.returncode, 0, name + '/' + corpus + ': ' + result.stdout[-1000:] + result.stderr[-1000:])
                    results[name, corpus] = result.stdout.splitlines()
                    self.assertEqual(len(results[name, corpus]), count)
            workers = min(2, int(os.environ.get('EMULATOR_TEST_JOBS', str(os.cpu_count() or 1))))
            with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
                list(pool.map(check, [('fast', []), ('original', ['-DM68_NO_FAST_PATH'])]))
            for corpus, count in corpora:
                with self.subTest(corpus=corpus, seed=SEED):
                    differences = [i for i in range(count) if results['fast', corpus][i] != results['original', corpus][i]]
                    self.assertFalse(differences, 'seed %d; first differing programs: %s' % (SEED, differences[:10]))


if __name__ == '__main__':
    unittest.main()
