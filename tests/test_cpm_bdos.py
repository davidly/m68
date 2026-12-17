"""CP/M-68K base page FCBs and drive functions, checked against the CCP and Programmer's Guide.

Run after building m68: python3 -m unittest discover -s tests -p test_cpm_bdos.py
The FCB checks use a tiny absolute image that returns one base page byte as its exit code.
The rest run Digital Research's STAT, DUMP, and PIP from cpmcv12.
"""
from pathlib import Path
import os
import shutil
import stat
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
EMULATOR = ROOT / ('m68.exe' if os.name == 'nt' else 'm68')
TOOLS = ROOT / 'cpmcv12'

def probe_image(offset):
    """An image that exits with the byte at base page + offset (via the BDOS 108 return code)."""
    code = struct.pack('>HH', 0x206f, 0x0004)          # movea.l 4(sp),a0: the base page
    code += struct.pack('>H', 0x7200)                  # moveq #0,d1
    code += struct.pack('>HH', 0x1228, offset)         # move.b offset(a0),d1
    code += struct.pack('>H', 0x4841)                  # swap d1: BDOS 108 takes the code in the high word
    code += struct.pack('>HH', 0x706c, 0x4e42)         # moveq #108,d0; trap #2
    code += struct.pack('>HH', 0x7000, 0x4e42)         # moveq #0,d0; trap #2
    return struct.pack('>H6IH', 0x601a, len(code), 0, 0, 0, 0, 0x7b00, 1) + code

def fcb_text(drive, name):
    return bytes([drive]) + name.encode()

class CpmBdosTests(unittest.TestCase):
    def setUp(self):
        if not EMULATOR.is_file():
            self.skipTest('Build m68 first')
        self.directory = tempfile.TemporaryDirectory()
        self.dir = Path(self.directory.name)

    def tearDown(self):
        for f in self.dir.iterdir():
            os.chmod(f, stat.S_IWRITE | stat.S_IREAD)
        self.directory.cleanup()

    def run_cpm(self, app, *args, timeout=60):
        result = subprocess.run([str(EMULATOR), app, *args], cwd=self.dir, capture_output=True,
                                stdin=subprocess.DEVNULL, timeout=timeout)
        return result.returncode, (result.stdout + result.stderr).decode('latin-1')

    def read_fcbs(self, tail):
        """FCB 1 (base page 0x5c) and FCB 2 (0x38): drive byte plus 11 name bytes each."""
        images = {}
        for offset in list(range(0x5c, 0x5c + 12)) + list(range(0x38, 0x38 + 12)):
            name = f'P{offset:02X}.68K'
            (self.dir / name).write_bytes(probe_image(offset))
            images[offset] = name
        def fcb(base):
            values = []
            for offset in range(base, base + 12):
                code, output = self.run_cpm(images[offset], *([tail] if tail else []))
                self.assertGreaterEqual(code, 0, output)
                values.append(code)
            return bytes(values)
        return fcb(0x5c), fcb(0x38)

    def test_base_page_fcbs_follow_the_ccp(self):
        # (command tail, FCB 1, FCB 2). The drive is 1 (A) unless named; * fills with ?; names stop at
        # a delimiter and are truncated to 8.3; arguments end at !; a missing argument is blank.
        cases = [
            ('', fcb_text(1, ' ' * 11), fcb_text(1, ' ' * 11)),
            ('*.H', fcb_text(1, '????????H  '), fcb_text(1, ' ' * 11)),
            ('b:foo.c bar', fcb_text(2, 'FOO     C  '), fcb_text(1, 'BAR        ')),
            ('verylongname.text x*.c*', fcb_text(1, 'VERYLONGTEX'), fcb_text(1, 'X???????C??')),
            ('-f file.c', fcb_text(1, ' ' * 11), fcb_text(1, 'FILE    C  ')),
            ('B: a.b!c.d', fcb_text(2, ' ' * 11), fcb_text(1, 'A       B  ')),
        ]
        for tail, first, second in cases:
            with self.subTest(tail=tail):
                got_first, got_second = self.read_fcbs(tail)
                self.assertEqual(got_first, first)
                self.assertEqual(got_second, second)

    def run_image(self, code, stdin_bytes, timeout=20):
        image = self.dir / 'CON.68K'
        image.write_bytes(struct.pack('>H6IH', 0x601a, len(code), 0, 0, 0, 0, 0x7b00, 1) + code)
        try:
            result = subprocess.run([str(EMULATOR), str(image)], cwd=self.dir, capture_output=True,
                                    input=stdin_bytes, timeout=timeout)
        except subprocess.TimeoutExpired:
            self.fail('the app never ended')
        return result.returncode

    def test_console_reads_end_the_app_when_redirected_input_runs_out(self):
        # Each app reads the console forever. Once its redirected input is used up, it must end
        # rather than spin on a character that can never arrive.
        loops = {
            'bdos 1': struct.pack('>HHH', 0x7001, 0x4e42, 0x60fa),                       # moveq #1,d0; trap #2; bra
            'bdos 6 input': struct.pack('>HHIHH', 0x7006, 0x223c, 0xff, 0x4e42, 0x60f4),  # d1 = $ff
            'bios 3': struct.pack('>HHH', 0x7003, 0x4e43, 0x60fa),                       # moveq #3,d0; trap #3; bra
            'bdos 10': struct.pack('>HHHHHHHHHH', 0x206f, 0x0004, 0x41e8, 0x0080,       # a0 = base page + $80
                                   0x10bc, 0x000a, 0x2208, 0x700a, 0x4e42, 0x60f4),      # mx 10; d1 = a0; bdos 10; bra
            # poll status (bdos 6, $fe) until a key is ready, then read it; like an app asking Y/N
            'status then read': struct.pack('>HHIHHHHHIHH', 0x7006, 0x223c, 0xfe, 0x4e42, 0x4a40, 0x67f2,
                                            0x7006, 0x223c, 0xff, 0x4e42, 0x60e6),
        }
        for name, code in loops.items():
            with self.subTest(app=name):
                self.assertEqual(self.run_image(code, b'abc\r\n'), 0)

    def test_status_polls_without_input_keep_running(self):
        # An app that never reads input but checks for an abort key 1000 times, with stdin empty,
        # runs to completion: exit code 42.
        code = struct.pack('>HIHHIHHH', 0x243c, 1000, 0x7006, 0x223c, 0xfe, 0x4e42, 0x5382, 0x66f2)
        code += struct.pack('>HIHH', 0x223c, 42 << 16, 0x706c, 0x4e42)
        code += struct.pack('>HH', 0x7000, 0x4e42)
        self.assertEqual(self.run_image(code, b''), 42)

    def copy_tool(self, name):
        shutil.copy(TOOLS / name, self.dir / name)

    def test_stat_drive_status(self):
        # STAT uses Return Login Vector (24), Get Disk Parameters (31), and Get Disk Free Space (46)
        self.copy_tool('STAT.68K')
        code, output = self.run_cpm('STAT.68K')
        self.assertEqual(code, 0, output)
        self.assertIn('A: RW, FREE SPACE:', output)
        self.assertNotIn('unhandled', output)
        self.assertNotIn('D:', output)   # an unset login vector looked like drives D and E

    def test_stat_wildcard_argument(self):
        self.copy_tool('STAT.68K')
        for name in ['ONE.TXT', 'TWO.TXT', 'OTHER.DAT']:
            (self.dir / name).write_bytes(b'x' * 300)
        code, output = self.run_cpm('STAT.68K', '*.TXT')
        self.assertEqual(code, 0, output)
        self.assertNotIn('INVALID', output)
        self.assertIn('ONE     .TXT', output)
        self.assertIn('TWO     .TXT', output)
        self.assertNotIn('OTHER', output)

    def test_open_read_only_file(self):
        self.copy_tool('DUMP.68K')
        target = self.dir / 'RO.TXT'
        target.write_bytes(b'line one\n')
        os.chmod(target, stat.S_IREAD)
        code, output = self.run_cpm('DUMP.68K', 'RO.TXT')
        self.assertEqual(code, 0, output)
        self.assertNotIn('Unable to open', output)
        self.assertIn('6C69 6E65 206F 6E65', output.upper())

    def test_pip_copy_sets_attributes(self):
        # PIP calls Set File Attributes (30) on the copy
        self.copy_tool('PIP.68K')
        (self.dir / 'SRC.TXT').write_bytes(b'hello world\r\n\x1a')
        code, output = self.run_cpm('PIP.68K', 'DST.TXT=SRC.TXT')
        self.assertEqual(code, 0, output)
        self.assertNotIn('unhandled', output)
        self.assertEqual((self.dir / 'DST.TXT').read_bytes().rstrip(b'\x1a'), b'hello world\r\n')

if __name__ == '__main__': unittest.main()
