"""CP/M reset/boot ignores D1, preserving explicit BDOS return codes.

Run after building m68: python3 -m unittest discover -s tests -p test_cpm_exit.py
Tiny absolute CP/M images avoid dependencies on historical compiler tools.
"""
from pathlib import Path
import os
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent

class CpmExitTests(unittest.TestCase):
    def test_cpm_shutdown_preserves_only_explicit_return_codes(self):
        emulator = ROOT / ('m68.exe' if os.name == 'nt' else 'm68')
        if not emulator.is_file(): self.skipTest('Build m68 first')
        # BDOS reset, BIOS cold boot, BIOS warm boot, and RTS.
        for trap, function in [(2, 0), (3, 0), (3, 1), (None, 0)]:
            for explicit in [None, 37]:
                with self.subTest(trap=trap, function=function, explicit=explicit):
                    code = b''
                    if explicit is not None:
                        # Existing BDOS 108 extension sets the code from D1 high word.
                        code += struct.pack('>HIHH', 0x223c, explicit << 16, 0x706c, 0x4e42)
                    # D1 is a scratch register, not a shutdown argument.
                    code += struct.pack('>HIH', 0x223c, 0x12345690, 0x7071)
                    if trap is None:
                        code += struct.pack('>H', 0x4e75)  # RTS to system-supplied address
                    else:
                        code += struct.pack('>HH', 0x7000 | function, 0x4e40 | trap)
                    header = struct.pack('>H6IH', 0x601a, len(code), 0, 0, 0, 0, 0x7b00, 1)
                    with tempfile.TemporaryDirectory() as directory:
                        image = Path(directory) / 'exit.68K'
                        image.write_bytes(header + code)
                        result = subprocess.run([str(emulator), str(image)], capture_output=True, timeout=10)
                    self.assertEqual(result.returncode, explicit or 0, result.stdout + result.stderr)

if __name__ == '__main__': unittest.main()
