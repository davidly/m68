"""Validate portable host build commands without requiring both host OSes."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import shlex
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]

@unittest.skipIf(os.name == 'nt', 'Exercises the POSIX host build scripts')
class HostBuildTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='host build space ')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        (self.root/'tools').mkdir()
        for name in ['m.sh','mr.sh','ms.sh','tools/build-host.sh','tools/build-host.py']:
            shutil.copy2(ROOT/name, self.root/name)
        # Stand-in SoftFloat sources: sparcos builds compile every .c in both directories.
        for name in ['third_party/softfloat/source/f128_sqrt.c','third_party/softfloat/source/8086-SSE/softfloat_raiseFlags.c']:
            (self.root/name).parent.mkdir(parents=True,exist_ok=True);(self.root/name).write_text('')
        self.bin = self.root/'mock tools'; self.bin.mkdir()
        self.log = self.root/'compiler.jsonl'
        cxx = self.bin/'fake compiler'
        cxx.write_text('#!'+sys.executable+'\nimport json,os,sys\n'
                       'with open(os.environ["BUILD_LOG"],"a") as f: f.write(json.dumps({"args":sys.argv[1:],"cwd":os.getcwd()})+"\\n")\n'
                       'if "-dM" in sys.argv: print(os.environ["BUILD_MACROS"]); sys.exit(int(os.environ.get("PROBE_EXIT","0")))\n'
                       'sys.exit(int(os.environ.get("COMPILE_EXIT","0")))\n')
        cxx.chmod(0o755)
        for name, code in [('uname','echo "$BUILD_HOST"'), ('xcrun','echo "/sdk with spaces"')]:
            p=self.bin/name; p.write_text('#!/bin/bash\n'+code+'\n');p.chmod(0o755)
        # Apple's /usr/bin/python3 launcher consults SDKROOT and prepends Xcode's
        # tools to PATH, defeating our SDK and xcrun fixtures. Use this interpreter
        # directly when the shell launcher invokes python3.
        python = self.bin/'python3'
        python.write_text('#!/bin/bash\nexec ' + shlex.quote(sys.executable) + ' "$@"\n')
        python.chmod(0o755)
        self.env=dict(os.environ, PATH=str(self.bin)+os.pathsep+os.environ['PATH'], CXX=str(cxx),
                      BUILD_LOG=str(self.log), BUILD_HOST='Linux',
                      BUILD_MACROS='#define __GNUC__ 14\n#define __x86_64__ 1\n#define __LDBL_MANT_DIG__ 64\n#define __SIZEOF_FLOAT128__ 16')
        for key in ['CPPFLAGS','CXXFLAGS','LDFLAGS','LDLIBS','OUTPUT','STATIC','SDKROOT','MACOSX_DEPLOYMENT_TARGET']:
            self.env.pop(key,None)

    def invoke(self, mode='debug', variant=None, **env):
        script = {'debug':'m.sh', 'release':'mr.sh', 'sanitize':'ms.sh'}[mode]
        command=[str(self.root/script)]
        if variant is not None: command.append(variant)
        result=subprocess.run(command,cwd='/',env=dict(self.env,**env),capture_output=True,text=True)
        calls=[json.loads(x) for x in self.log.read_text().splitlines()] if self.log.exists() else []
        return result,[x for x in calls if '-dM' not in x['args']]

    def test_debug_symbols_assertions_and_paths_from_another_directory(self):
        result,calls=self.invoke(OUTPUT=str(self.root/'output with spaces'),CPPFLAGS='-DUSER_FLAG=1',CXXFLAGS='-fno-omit-frame-pointer')
        self.assertEqual(result.returncode,0,result.stderr)
        args=calls[-1]['args']
        for flag in ['-O0','-g3','-DDEBUG','-UNDEBUG','-fsigned-char','-static','-DUSER_FLAG=1','-fno-omit-frame-pointer']:
            self.assertIn(flag,args)
        self.assertNotIn('-DNDEBUG',args);self.assertNotIn('-Ofast',args)
        self.assertEqual(args[args.index('-o')+1],str(self.root/'output with spaces'))
        self.assertTrue(os.path.samefile(calls[-1]['cwd'],self.root))

    def test_sanitizers_cover_host_and_softfloat(self):
        for host in ('Linux', 'Darwin'):
            self.log.unlink(missing_ok=True)
            result, calls = self.invoke('sanitize', BUILD_HOST=host)
            self.assertEqual(result.returncode, 0, result.stderr)
            for call in calls:
                for flag in ('-O1', '-g', '-fsanitize=address,undefined',
                             '-fno-sanitize-recover=all', '-fno-omit-frame-pointer'):
                    self.assertIn(flag, call['args'])
                self.assertNotIn('-static', call['args'])
            self.assertIn('-DDEBUG', calls[-1]['args'])
            self.assertIn('-UNDEBUG', calls[-1]['args'])
        result, _ = self.invoke('sanitize', STATIC='1')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('STATIC=0', result.stderr)

    def test_release_optimization_and_linux_link_flags(self):
        result,calls=self.invoke('release',LDFLAGS='-L/custom/lib',LDLIBS='-lpthread')
        self.assertEqual(result.returncode,0,result.stderr)
        args=calls[-1]['args']
        for flag in ['-O3','-DNDEBUG','-UDEBUG','-static','-ffunction-sections','-Wl,--gc-sections','-L/custom/lib','-lpthread']:
            self.assertIn(flag,args)
        for flag in ['-Ofast','-g3','-DDEBUG','-flto']:self.assertNotIn(flag,args)

    def test_dynamic_linux_option_and_bad_static_value(self):
        result,calls=self.invoke(STATIC='0');self.assertEqual(result.returncode,0,result.stderr)
        self.assertNotIn('-static',calls[-1]['args'])
        result,calls=self.invoke(STATIC='invalid');self.assertEqual(result.returncode,2)
        self.assertIn('STATIC must be',result.stderr)

    def test_macos_uses_sdk_and_gcc_deployment_target_without_linux_flags(self):
        result,calls=self.invoke(BUILD_HOST='Darwin',MACOSX_DEPLOYMENT_TARGET='14.7',SDKROOT='/selected SDK')
        self.assertEqual(result.returncode,0,result.stderr);args=calls[-1]['args']
        self.assertEqual(args[args.index('-isysroot')+1],'/selected SDK')
        self.assertIn('-mmacosx-version-min=14.7',args)
        for flag in ['-static','-Wl,--gc-sections','-fcf-protection=none']:self.assertNotIn(flag,args)

    def test_clang_is_not_mistaken_for_gcc_on_macos(self):
        result,calls=self.invoke(BUILD_HOST='Darwin',BUILD_MACROS='#define __GNUC__ 4\n#define __clang__ 1')
        self.assertEqual(result.returncode,0,result.stderr);args=calls[-1]['args']
        self.assertEqual(args[args.index('-isysroot')+1],'/sdk with spaces')
        self.assertFalse(any(a.startswith('-mmacosx-version-min=') for a in args))

    def test_variant_selection_and_host_architecture_are_distinct(self):
        # Exercise every metadata selection through the shared helper. x32os
        # selects emulation code, not -m32 for the host compiler.
        for variant,cpu in [('armos','arm64'),('rvos','riscv'),('sparcos','sparc'),('m68','m68000'),('x64os','x64'),('x32os','x64')]:
            result=subprocess.run([str(self.root/'tools/build-host.sh'),'release',variant],env=self.env,cwd='/',capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            args=json.loads(self.log.read_text().splitlines()[-1])['args']
            self.assertIn('-D'+variant.upper(),args);self.assertIn(cpu+'.cxx',args)
            self.assertIn(('x64os'if variant=='x32os'else variant)+'.cxx',args)
            self.assertNotIn('-m32',args)
            self.assertEqual('-DSPARCOS_SOFTFLOAT'in args,variant=='sparcos')
        result,calls=self.invoke(variant='not-a-variant');self.assertEqual(result.returncode,2)
        result,calls=self.invoke(variant='x32os')
        self.assertEqual(result.returncode,0 if (ROOT/'x64os.cxx').is_file() else 2)

    def test_sparcos_always_links_softfloat_never_host_binary128(self):
        # Host __float128/libquadmath and binary128 long double differ in rounding, so
        # every host compiles the bundled SoftFloat sources, as the Windows build does.
        for macros,atomic in [('#define __GNUC__ 14\n#define __x86_64__ 1\n#define __SIZEOF_FLOAT128__ 16',False),
                              ('#define __GNUC__ 14\n#define __aarch64__ 1\n#define __LDBL_MANT_DIG__ 113\n#define __LDBL_MAX_EXP__ 16384\n#define __SIZEOF_FLOAT128__ 16',False),
                              ('#define __GNUC__ 14\n#define __riscv 1\n#define __LDBL_MANT_DIG__ 113\n#define __LDBL_MAX_EXP__ 16384',True)]:
            if self.log.exists(): self.log.unlink()
            env=dict(self.env,BUILD_MACROS=macros)
            result=subprocess.run([str(self.root/'tools/build-host.sh'),'release','sparcos'],env=env,capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            calls=[json.loads(x)['args'] for x in self.log.read_text().splitlines()]
            calls=[x for x in calls if '-dM' not in x];link=calls[-1]
            self.assertNotIn('-lquadmath',link);self.assertIn('-DSPARCOS_SOFTFLOAT',link)
            self.assertEqual('-latomic'in link,atomic)
            softfloat=[x for x in calls if '-x' in x and x[x.index('-x')+1]=='c']
            self.assertEqual(len(softfloat),2)
            for args in softfloat:
                self.assertIn('-DSOFTFLOAT_FAST_INT64',args);self.assertIn(args[args.index('-o')+1],link)

    def test_help_probe_failure_and_compile_failure(self):
        result,calls=self.invoke(variant='--help');self.assertEqual(result.returncode,0);self.assertEqual(calls,[])
        result,calls=self.invoke(PROBE_EXIT='19');self.assertEqual(result.returncode,19);self.assertEqual(calls,[])
        result,calls=self.invoke(COMPILE_EXIT='23');self.assertEqual(result.returncode,23)

    def test_macos_x86_defaults_to_clang_and_honors_override(self):
        (self.bin/'clang++').symlink_to('fake compiler')
        for variant in ['x64os', 'x32os']:
            for mode in ['debug', 'release']:
                env=dict(self.env, BUILD_HOST='Darwin', BUILD_MACROS='#define __clang__ 1')
                env.pop('CXX')
                command=[str(self.root/'tools/build-host.sh'), mode, 'x64os', variant]
                result=subprocess.run(command,env=env,capture_output=True,text=True)
                self.assertEqual(result.returncode,0,result.stderr)
                self.assertIn('with clang++ ->',result.stdout)
                result=subprocess.run(command,env=dict(env,CXX=str(self.bin/'fake compiler')),
                                      capture_output=True,text=True)
                self.assertEqual(result.returncode,0,result.stderr)
                self.assertIn('fake compiler ->',result.stdout)

    def test_sparcos_macos_uses_default_compiler_and_softfloat(self):
        # SoftFloat supports the preferred Clang compiler without libquadmath.
        for name in ['clang++','g++','g++-14']: (self.bin/name).symlink_to('fake compiler')
        env=dict(self.env,BUILD_HOST='Darwin',BUILD_MACROS='#define __GNUC__ 4\n#define __clang__ 1');env.pop('CXX')
        command=[str(self.root/'tools/build-host.sh'),'debug','sparcos']
        result=subprocess.run(command,env=env,capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertIn('with clang++ ->',result.stdout)
        calls=[json.loads(x)['args'] for x in self.log.read_text().splitlines()];link=calls[-1]
        self.assertNotIn('-lquadmath',link);self.assertIn('-DSPARCOS_SOFTFLOAT',link)
        self.assertEqual(link[link.index('-isysroot')+1],'/sdk with spaces')
        for args in [x for x in calls if '-dM' not in x][:-1]:
            self.assertEqual(args[args.index('-isysroot')+1],'/sdk with spaces')
        result=subprocess.run(command,env=dict(self.env,BUILD_HOST='Darwin'),capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertIn('fake compiler ->',result.stdout)


class BuildCommandTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        spec = importlib.util.spec_from_file_location('build_host', ROOT / 'tools/build-host.py')
        cls.builder = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cls.builder)

    def windows_command(self, mode, variant, kind, env=None):
        env = dict(env or {})
        with patch.object(self.builder, 'windows_compiler', return_value=('compiler', kind, env)), \
                patch.object(self.builder, 'compile_softfloat', return_value=['softfloat-input']) as softfloat, \
                patch.object(self.builder, 'run') as run, patch('builtins.print'):
            self.builder.windows_build(mode, variant, ['/extra'], env, ROOT)
        if variant == 'sparcos':
            softfloat.assert_called_once_with('compiler', kind, [], ROOT, env)
        else:
            softfloat.assert_not_called()
        run.assert_called_once()
        return run.call_args.args[0]

    def test_posix_compiler_preference_fallback_and_override(self):
        with patch.object(self.builder.shutil, 'which', return_value='/tools/clang++') as which:
            self.assertEqual(self.builder.posix_compiler({'PATH':'/tools'}), 'clang++')
            which.assert_called_once_with('clang++', path='/tools')
        with patch.object(self.builder.shutil, 'which', return_value=None):
            self.assertEqual(self.builder.posix_compiler({}), 'g++')
        with patch.object(self.builder.shutil, 'which', side_effect=AssertionError('override must win')):
            self.assertEqual(self.builder.posix_compiler({'CXX':'custom compiler'}), 'custom compiler')

    def test_mingw_softfloat_uses_matching_c_driver(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(self.builder, 'run') as run, \
                patch.object(self.builder, 'SOFTFLOAT', Path(temp)):
            source = Path(temp) / 'source'
            source.mkdir()
            (source / 'f128_add.c').touch()
            for prefix in ('', 'x86_64-w64-mingw32-'):
                driver = Path(temp) / (prefix + 'g++.exe')
                self.builder.compile_softfloat(str(driver), 'mingw', [], Path(temp), {})
                args = run.call_args.args[0]
                self.assertEqual(args[0], str(Path(temp) / (prefix + 'gcc.exe')))
                self.assertIn('@sources.rsp', args)

    def test_windows_clang_and_mingw_release_flags(self):
        for kind, libraries in (('clang-msvc', ['-luser32.lib']), ('mingw', ['-static', '-luser32'])):
            with self.subTest(kind=kind):
                args = self.windows_command('release', 'sparcos', kind)
                self.assertTrue({'-DSPARCOS', '-O3', '-DNDEBUG', '-DSPARCOS_SOFTFLOAT',
                                 'sparcos.cxx', 'sparc.cxx', 'softfloat-input', '/extra'} <= set(args))
                self.assertNotIn('-DDEBUG', args)
                self.assertEqual(args[args.index('-o') + 1], 'sparcos.exe')
                self.assertEqual(args[-len(libraries):], libraries)

    def test_windows_x32_debug_flags_and_custom_output(self):
        for kind, optimization in (('clang-msvc', '-O2'), ('mingw', '-O3')):
            with self.subTest(kind=kind):
                args = self.windows_command('debug', 'x32os', kind, {'OUTPUT': 'custom emulator.exe'})
                self.assertTrue({'-DX32OS', optimization, '-g', '-DDEBUG', 'x64os.cxx', 'x64.cxx'} <= set(args))
                self.assertNotIn('-DNDEBUG', args)
                self.assertEqual(args[args.index('-o') + 1], 'custom emulator.exe')

    def test_windows_msvc_preserves_host_and_mode_flags(self):
        arm = self.windows_command('release', 'armos', 'msvc', {'VSCMD_ARG_TGT_ARCH': 'arm64'})
        x64 = self.windows_command('release', 'armos', 'msvc')
        debug = self.windows_command('debug', 'x32os', 'msvc')
        self.assertTrue({'/DARMOS', '/DNDEBUG', '/Ox', '/Fearmos.exe', 'user32.lib'} <= set(arm))
        self.assertNotIn('/jumptablerdata', arm)
        self.assertIn('/jumptablerdata', x64)
        self.assertTrue({'/DX32OS', '/DDEBUG', '/Od', '/Z7', '/DEBUG', '/Fex32os.exe'} <= set(debug))

    def test_windows_driver_probe_and_failure(self):
        for target, kind in (('aarch64-pc-windows-msvc', 'clang-msvc'), ('x86_64-w64-mingw32', 'mingw')):
            with self.subTest(target=target):
                with patch.object(self.builder, 'capture', return_value=target), patch.object(self.builder, 'run') as run:
                    self.assertEqual(self.builder.gnu_windows_kind('compiler', {}), kind)
                    self.assertIn('-fsyntax-only', run.call_args.args[0])
                    run.side_effect = subprocess.CalledProcessError(1, 'compiler')
                    self.assertIsNone(self.builder.gnu_windows_kind('compiler', {}))

    def test_native_launchers_forward_help_and_status_from_another_directory(self):
        with tempfile.TemporaryDirectory(prefix='host build checkout ') as temp:
            checkout = Path(temp) / 'checkout with spaces'
            (checkout / 'tools').mkdir(parents=True)
            suffix = '.bat' if os.name == 'nt' else '.sh'
            for name in ('m' + suffix, 'mr' + suffix, 'tools/build-host' + suffix, 'tools/build-host.py'):
                shutil.copy2(ROOT / name, checkout / name)
            prefix = ['cmd.exe', '/d', '/c', 'call'] if os.name == 'nt' else []
            for name in ('m', 'mr'):
                command = [*prefix, str(checkout / (name + suffix))]
                result = subprocess.run([*command, '--help'], cwd=temp, capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn('Variant:', result.stdout)
                result = subprocess.run([*command, 'invalid'], cwd=temp, capture_output=True, text=True)
                self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
                self.assertIn('Unsupported variant', result.stderr)


if __name__=='__main__': unittest.main()
