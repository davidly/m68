"""Validate portable host build commands without requiring both host OSes."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

def load_tests(loader, tests, pattern):
    # These cover the POSIX build scripts used on Linux and macOS. On Windows mr.bat builds the emulator instead, so
    # there is nothing to test here. Without mr.bat, the tests run and fail, since nothing could build the emulator.
    if os.name == 'nt' and (ROOT/'mr.bat').is_file():
        return unittest.TestSuite()
    return tests

class HostBuildTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='host build space ')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        (self.root/'tools').mkdir()
        for name in ['m.sh','mr.sh','tools/build-host.sh']:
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
        self.env=dict(os.environ, PATH=str(self.bin)+os.pathsep+os.environ['PATH'], CXX=str(cxx),
                      BUILD_LOG=str(self.log), BUILD_HOST='Linux',
                      BUILD_MACROS='#define __GNUC__ 14\n#define __x86_64__ 1\n#define __LDBL_MANT_DIG__ 64\n#define __SIZEOF_FLOAT128__ 16')
        for key in ['CPPFLAGS','CXXFLAGS','LDFLAGS','LDLIBS','OUTPUT','STATIC','SDKROOT','MACOSX_DEPLOYMENT_TARGET']:
            self.env.pop(key,None)

    def invoke(self, mode='debug', variant=None, **env):
        command=[str(self.root/('m.sh' if mode=='debug' else 'mr.sh'))]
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

    def test_sparcos_macos_uses_default_compiler_and_softfloat(self):
        # SoftFloat removed the need for GCC's libquadmath, so Apple Clang (g++) is fine.
        for name in ['g++','g++-14']: (self.bin/name).symlink_to('fake compiler')
        env=dict(self.env,BUILD_HOST='Darwin',BUILD_MACROS='#define __GNUC__ 4\n#define __clang__ 1');env.pop('CXX')
        command=[str(self.root/'tools/build-host.sh'),'debug','sparcos']
        result=subprocess.run(command,env=env,capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertIn('with g++ ->',result.stdout)
        calls=[json.loads(x)['args'] for x in self.log.read_text().splitlines()];link=calls[-1]
        self.assertNotIn('-lquadmath',link);self.assertIn('-DSPARCOS_SOFTFLOAT',link)
        self.assertEqual(link[link.index('-isysroot')+1],'/sdk with spaces')
        for args in [x for x in calls if '-dM' not in x][:-1]:
            self.assertEqual(args[args.index('-isysroot')+1],'/sdk with spaces')
        result=subprocess.run(command,env=dict(self.env,BUILD_HOST='Darwin'),capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertIn('fake compiler ->',result.stdout)

if __name__=='__main__': unittest.main()
