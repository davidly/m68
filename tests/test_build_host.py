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

class HostBuildTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='host build space ')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        (self.root/'tools').mkdir()
        for name in ['m.sh','mr.sh','tools/build-host.sh']:
            shutil.copy2(ROOT/name, self.root/name)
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
        result,calls=self.invoke(variant='not-a-variant');self.assertEqual(result.returncode,2)
        result,calls=self.invoke(variant='x32os')
        self.assertEqual(result.returncode,0 if (ROOT/'x64os.cxx').is_file() else 2)

    def test_native_binary128_does_not_need_quadmath_or_x86_flags(self):
        for macros,quad,atomic in [('#define __GNUC__ 14\n#define __x86_64__ 1\n#define __SIZEOF_FLOAT128__ 16',True,False),
                                   ('#define __GNUC__ 14\n#define __aarch64__ 1\n#define __LDBL_MANT_DIG__ 113\n#define __LDBL_MAX_EXP__ 16384\n#define __SIZEOF_FLOAT128__ 16',False,False),
                                   ('#define __GNUC__ 14\n#define __riscv 1\n#define __LDBL_MANT_DIG__ 113\n#define __LDBL_MAX_EXP__ 16384',False,True)]:
            env=dict(self.env,BUILD_MACROS=macros)
            result=subprocess.run([str(self.root/'tools/build-host.sh'),'release','sparcos'],env=env,capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            args=json.loads(self.log.read_text().splitlines()[-1])['args']
            self.assertEqual('-lquadmath'in args,quad);self.assertEqual('-latomic'in args,atomic)

    def test_help_probe_failure_and_compile_failure(self):
        result,calls=self.invoke(variant='--help');self.assertEqual(result.returncode,0);self.assertEqual(calls,[])
        result,calls=self.invoke(PROBE_EXIT='19');self.assertEqual(result.returncode,19);self.assertEqual(calls,[])
        result,calls=self.invoke(COMPILE_EXIT='23');self.assertEqual(result.returncode,23)

    def test_sparcos_macos_default_prefers_gcc_but_honors_cxx(self):
        (self.bin/'g++-14').symlink_to('fake compiler')
        env=dict(self.env,BUILD_HOST='Darwin');env.pop('CXX')
        command=[str(self.root/'tools/build-host.sh'),'debug','sparcos']
        result=subprocess.run(command,env=env,capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertIn('with g++-14 ->',result.stdout)
        args=json.loads(self.log.read_text().splitlines()[-1])['args']
        self.assertIn('-lquadmath',args);self.assertIn('-mmacosx-version-min=15.0',args)
        result=subprocess.run(command,env=dict(self.env,BUILD_HOST='Darwin'),capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertIn('fake compiler ->',result.stdout)

if __name__=='__main__': unittest.main()
