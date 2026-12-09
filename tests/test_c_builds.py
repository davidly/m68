import contextlib
import io
import runpy
import tempfile
import threading
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch


class BuildScheduleTests(unittest.TestCase):
    def test_levels_compile_ttypes_together_and_copy_the_primary_output(self):
        builder_path = Path(__file__).resolve().parents[1] / 'c_tests/build-tests.py'
        build = runpy.run_path(str(builder_path))['build']
        overlap = threading.Barrier(2, timeout=5)
        startups = []
        objects = set()

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)

            def builder(opt):
                output = root / ('bin' + opt)

                def setup(flags, name):
                    objects.add(name)
                    return root / name

                def compile_app(app, obj):
                    self.assertEqual(obj, root / ('newlib68_app_' + opt))
                    if app == 'ttypes':
                        overlap.wait()
                    (output / (app + '.elf')).write_text(opt)

                return SimpleNamespace(
                    opt=opt, output=output, startup=str(root / 'startup.o'),
                    tc={'assembler': 'assembler'}, run=lambda *args: startups.append(args),
                    newlib=setup, app_flags=lambda: [], build_c=compile_app,
                )

            unoptimized, primary = builder('0'), builder('2')
            with patch.dict(build.__globals__, ROOT=root), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(build(['e', 'ttypes'], [], False, [unoptimized, primary], primary, 2), 0)
            self.assertEqual(len(startups), 1)
            self.assertEqual(objects, {'newlib68_app_0', 'newlib68_app_2'})
            self.assertEqual((root / 'ttypes.elf').read_text(), '2')
            self.assertEqual((unoptimized.output / 'ttypes.elf').read_text(), '0')
