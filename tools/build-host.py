#!/usr/bin/env python3
"""Build the native emulator for the selected guest ISA."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCES = {
    'armos': ('armos.cxx', 'arm64.cxx'),
    'rvos': ('rvos.cxx', 'riscv.cxx'),
    'sparcos': ('sparcos.cxx', 'sparc.cxx'),
    'm68': ('m68.cxx', 'm68000.cxx'),
    'x64os': ('x64os.cxx', 'x64.cxx'),
    'x32os': ('x64os.cxx', 'x64.cxx'),
}
SOFTFLOAT = Path('third_party/softfloat')


def run(args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


def capture(args, **kwargs):
    return run(args, stdout=subprocess.PIPE, text=True, **kwargs).stdout


def windows_environment(env):
    arch = 'arm64' if (env.get('PROCESSOR_ARCHITECTURE', '').upper() == 'ARM64'
                       or env.get('PROCESSOR_ARCHITEW6432', '').upper() == 'ARM64'
                       or env.get('PROCESSOR_IDENTIFIER', '').upper().startswith('ARM')) else 'x64'
    vswhere = Path(env.get('PROGRAMFILES(X86)', r'C:\Program Files (x86)')) / (
        'Microsoft Visual Studio/Installer/vswhere.exe')
    if not vswhere.is_file():
        return env, None, arch
    component = 'ARM64' if arch == 'arm64' else 'x86.x64'
    installation = capture([str(vswhere), '-latest', '-prerelease', '-products', '*', '-requires',
                            'Microsoft.VisualStudio.Component.VC.Tools.' + component,
                            '-property', 'installationPath'], env=env).strip()
    if not installation:
        return env, None, arch
    vs = Path(installation)
    setup = vs / 'VC/Auxiliary/Build' / ('vcvarsarm64.bat' if arch == 'arm64' else 'vcvars64.bat')
    if setup.is_file():
        output = capture([env.get('COMSPEC', 'cmd.exe'), '/d', '/u', '/c',
                          'call', str(setup), '>nul', '&&', 'set'], env=env, encoding='utf-16-le')
        env = dict(line.split('=', 1) for line in output.splitlines() if '=' in line and not line.startswith('='))
        # Python normalizes environment keys to uppercase on Windows.
        env = {key.upper(): value for key, value in env.items()}
    return env, vs, arch


def gnu_windows_kind(compiler, env):
    try:
        target = capture([compiler, '-dumpmachine'], env=env, stderr=subprocess.DEVNULL).strip()
        if 'mingw' in target:
            kind = 'mingw'
        elif 'windows-msvc' in target:
            kind = 'clang-msvc'
        else:
            return None
        run([compiler, '-include', 'windows.h', '-include', 'vector', '-fsyntax-only', '-x', 'c++', '-'],
            env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return kind
    except (OSError, subprocess.CalledProcessError):
        return None


def windows_compiler(env):
    override = env.get('CXX')
    llvm = Path(env.get('PROGRAMFILES', r'C:\Program Files')) / 'LLVM/bin/clang++.exe'
    drive = env.get('SYSTEMDRIVE', 'C:') + '\\'
    if override:
        candidates = [override]
    else:
        def installed(*names):
            for directory in os.get_exec_path(env):
                for name in names:
                    path = Path(directory.strip('"')) / name
                    if path.is_file():
                        yield str(path)
        candidates = [*installed('clang++.exe'), str(llvm),
                      *installed('g++.exe', 'x86_64-w64-mingw32-g++.exe'),
                      str(Path(drive) / 'msys64/ucrt64/bin/g++.exe'),
                      str(Path(drive) / 'msys64/mingw64/bin/g++.exe')]
    for compiler in candidates:
        kind = gnu_windows_kind(compiler, env)
        if kind:
            return compiler, kind, env
    env, vs, arch = windows_environment(env)
    if override:
        compiler = windows_tool(override, env)
        if Path(override).name.lower() in ('cl', 'cl.exe'):
            return compiler, 'msvc', env
        kind = gnu_windows_kind(compiler, env)
        if kind:
            return compiler, kind, env
        raise ValueError('CXX is not a usable Windows C++ compiler: ' + override)
    if vs:
        for path in (vs / 'VC/Tools/Llvm' / arch / 'bin/clang++.exe',
                     vs / 'VC/Tools/Llvm/bin/clang++.exe', llvm):
            kind = gnu_windows_kind(str(path), env)
            if kind:
                return str(path), kind, env
    cl = shutil.which('cl.exe', path=env.get('PATH'))
    if cl:
        return cl, 'msvc', env
    raise ValueError('No usable Clang, MinGW-w64 GCC, or MSVC C++ toolchain was found.')


def windows_tool(name, env):
    path = shutil.which(name, path=env.get('PATH'))
    if not path:
        raise ValueError('Windows build tool not found: ' + name)
    return path


def softfloat_sources():
    source = SOFTFLOAT / 'source'
    if not source.is_dir():
        raise ValueError('Missing ' + str(source))
    return [*sorted(source.glob('*.c')), *sorted((source / '8086-SSE').glob('*.c'))]


def compile_softfloat(compiler, kind, flags, work, env):
    sources = softfloat_sources()
    includes = [SOFTFLOAT, SOFTFLOAT / 'source/include', SOFTFLOAT / 'source/8086-SSE']
    defines = ['SOFTFLOAT_FAST_INT64', 'INLINE_LEVEL=0']
    if kind == 'posix':
        command = [compiler, '-O2', *flags, '-x', 'c', '-w',
                   *('-D' + define for define in defines)]
        for directory in includes:
            command.extend(['-I', str(directory)])
        objects = [work / (source.stem + '.o') for source in sources]
        with ThreadPoolExecutor(max_workers=min(8, os.cpu_count() or 1)) as pool:
            jobs = [pool.submit(run, [*command, '-c', str(source), '-o', str(obj)])
                    for source, obj in zip(sources, objects)]
            for job in jobs:
                job.result()
        return [str(obj) for obj in objects]

    source_list = work / 'sources.rsp'
    source_list.write_text(''.join(f'"{source.resolve().as_posix()}"\n' for source in sources), encoding='utf-8')
    if kind == 'msvc':
        run([compiler, '/nologo', '/c', '/TC', '/W0', '/O2',
             *('/D' + define for define in defines),
             *('/I' + str(directory.resolve()) for directory in includes), '@sources.rsp'], cwd=work, env=env)
        library = work / 'softfloat.lib'
        run([windows_tool('lib.exe', env), '/nologo', '/out:softfloat.lib', *[source.stem + '.obj' for source in sources]],
            cwd=work, env=env)
        return [str(library)]

    # MinGW g++ can compile later .c files in a response file as C++ despite -x c.
    # Use the matching C driver for SoftFloat and keep the C++ driver for linking.
    if kind == 'mingw' and Path(compiler).stem.lower().endswith('g++'):
        driver = Path(compiler)
        compiler = str(driver.with_name(driver.stem[:-3] + 'gcc' + driver.suffix))
    run([compiler, '-x', 'c', '-c', '-O2', '-w', *('-D' + define for define in defines),
         *('-I' + str(directory.resolve()) for directory in includes), '@sources.rsp'], cwd=work, env=env)
    object_list = work / 'objects.rsp'
    object_list.write_text(''.join(f'"{(work / (source.stem + ".o")).as_posix()}"\n' for source in sources),
                           encoding='utf-8')
    return ['@' + str(object_list)]


def posix_compiler(env):
    return env.get('CXX') or ('clang++' if shutil.which('clang++', path=env.get('PATH')) else 'g++')


def posix_build(host, mode, variant, extra, env, work):
    compiler = posix_compiler(env)
    output = env.get('OUTPUT') or variant
    cppflags, cxxflags, ldflags, ldlibs = (env.get(name, '').split()
                                         for name in ('CPPFLAGS', 'CXXFLAGS', 'LDFLAGS', 'LDLIBS'))
    platform_flags = []
    if host == 'Darwin':
        sdk = env.get('SDKROOT') or capture(['xcrun', '--show-sdk-path']).strip()
        platform_flags = ['-isysroot', sdk]
    macros = capture([compiler, *platform_flags, *cppflags, *cxxflags, *extra, '-dM', '-E', '-x', 'c++', os.devnull])
    gcc = '__GNUC__ ' in macros and '__clang__ ' not in macros
    link_flags = []
    libraries = ['-lm']
    if host == 'Darwin':
        if gcc:
            deployment = env.get('MACOSX_DEPLOYMENT_TARGET') or '15.0'
            platform_flags.append('-mmacosx-version-min=' + deployment)
    else:
        static = env.get('STATIC') or ('0' if mode == 'sanitize' else '1')
        if static not in ('0', '1'):
            raise ValueError('STATIC must be 0 or 1')
        if static == '1':
            if mode == 'sanitize':
                raise ValueError('Sanitizers require dynamic linking. Set STATIC=0.')
            link_flags.append('-static')
        if mode == 'release':
            platform_flags.extend(['-ffunction-sections', '-fdata-sections'])
            link_flags.append('-Wl,--gc-sections')
        elif gcc and variant != 'm68':
            platform_flags.append('-Wno-format-truncation')
        if variant in ('x64os', 'x32os'):
            platform_flags.append('-U_FORTIFY_SOURCE')
            if '__x86_64__ ' in macros or '__i386__ ' in macros:
                platform_flags.append('-fcf-protection=none')
        if '__riscv ' in macros:
            libraries.append('-latomic')

    if mode == 'sanitize':
        platform_flags.extend(['-O1', '-g', '-fsanitize=address,undefined',
                               '-fno-sanitize-recover=all', '-fno-omit-frame-pointer'])
        if variant in ('x64os', 'x32os'):
            platform_flags.append('-DX64_SANITIZE')
    objects = []
    if variant == 'sparcos':
        objects = compile_softfloat(compiler, 'posix', platform_flags, work, env)
        platform_flags.append('-DSPARCOS_SOFTFLOAT')
    mode_flags = {'debug': ['-O0', '-g3', '-DDEBUG', '-UNDEBUG'],
                  'sanitize': ['-DDEBUG', '-UNDEBUG'],
                  'release': ['-O3', '-DNDEBUG', '-UDEBUG']}[mode]
    print(f'Building {variant} ({mode}) on {host} with {compiler} -> {output}', flush=True)
    run([compiler, *platform_flags, *cppflags, *cxxflags, '-D' + variant.upper(),
         '-fsigned-char', '-I', '.', *mode_flags, *extra, *SOURCES[variant], *objects,
         '-o', output, *link_flags, *ldflags, *libraries, *ldlibs])


def msvc_flags(mode, variant, env):
    if variant in ('x64os', 'x32os'):
        flags = ['/MP', '/Od', '/DDEBUG', '/Z7'] if mode == 'debug' else ['/MP', '/O2', '/Ob0', '/DNDEBUG']
        return flags, ['/DEBUG', '/OPT:REF'] if mode == 'debug' else ['/OPT:REF']
    if mode == 'debug':
        flags = ['/DDEBUG', '/O2', '/Oi', '/Fa', '/Qpar', '/Zi']
        if variant in ('armos', 'm68'):
            flags.append('/FAs')
        return flags, ['/OPT:REF']
    flags = ['/W4', '/wd4996', '/wd4127', '/DNDEBUG', '/Ot', '/Ox', '/Ob3',
             '/Fa', '/FAs', '/Qpar', '/GS-', '/Zi']
    if variant in ('armos', 'm68'):
        flags.append('/GF')
    if variant == 'armos':
        flags.append('/Oi')
    if variant in ('rvos', 'sparcos'):
        flags.extend(['/GL', '/Oi'])
    if variant == 'sparcos':
        flags.append('/wd4324')
        flags.remove('/GL')
    if variant == 'armos' and env.get('VSCMD_ARG_TGT_ARCH', '').lower() != 'arm64':
        flags.append('/jumptablerdata')
    return flags, []


def windows_build(mode, variant, extra, env, work):
    compiler, kind, env = windows_compiler(env)
    output = env.get('OUTPUT') or variant + '.exe'
    objects = compile_softfloat(compiler, kind, [], work, env) if variant == 'sparcos' else []
    print(f'Building {output} ({mode}) with "{compiler}"', flush=True)
    if kind == 'msvc':
        flags, link = msvc_flags(mode, variant, env)
        run([compiler, '/nologo', '/I.', '/EHsc', '/D' + variant.upper(), *flags, *extra,
             *SOURCES[variant], '/Fe' + output, '/link', *link, 'user32.lib', *objects], env=env)
    else:
        mode_flags = ['-O3', '-DNDEBUG']
        if mode == 'debug':
            optimize = '-O3' if kind == 'mingw' and variant in ('x64os', 'x32os') else '-O2'
            mode_flags = [optimize, '-g', '-DDEBUG']
        libraries = ['-static', '-luser32'] if kind == 'mingw' else ['-luser32.lib']
        softfloat_flags = ['-DSPARCOS_SOFTFLOAT'] if objects else []
        run([compiler, '-D' + variant.upper(), *mode_flags, '-I.', '-std=c++14', '-fsigned-char',
             '-fno-strict-aliasing', '-Wno-format', '-Wno-deprecated-declarations',
             *softfloat_flags, *extra, *SOURCES[variant], *objects, '-o', output, *libraries], env=env)


def main(argv):
    if len(argv) < 2:
        raise ValueError('Usage: build-host.py {debug|release|sanitize} DEFAULT_VARIANT [variant] [compiler arguments...]')
    if argv[0] == '--windows-launcher':
        _, default, mode, *extra = argv
    else:
        mode, default, *extra = argv
    if mode == 'softfloat' and default == 'sparcos' and os.name == 'nt':
        env, _, _ = windows_environment(dict(os.environ))
        work = (SOFTFLOAT / 'build-msvc').resolve()
        work.mkdir(exist_ok=True)
        compile_softfloat(windows_tool('cl.exe', env), 'msvc', [], work, env)
        shutil.copy2(SOFTFLOAT / 'COPYING.txt', work / 'SoftFloat-LICENSE.txt')
        return
    if mode not in ('debug', 'release') and not (mode == 'sanitize' and os.name != 'nt'):
        raise ValueError('Unknown build mode: ' + mode)
    variants = ('x64os', 'x32os') if default == 'x64os' else (default,)
    if extra and extra[0] in ('-h', '--help'):
        print('Usage: m, mr or ms (POSIX) [variant] [compiler arguments...]')
        print('Variant: ' + ' or '.join(variants))
        print('Overrides: CXX and OUTPUT. POSIX also supports CPPFLAGS, CXXFLAGS, LDFLAGS, LDLIBS and STATIC.')
        return
    variant = default
    # Windows compiler arguments can begin with /, and existing variant names
    # are case insensitive and accept an .exe suffix.
    if extra and not extra[0].startswith(('-', '/') if os.name == 'nt' else '-'):
        variant = extra.pop(0)
        if os.name == 'nt':
            variant = variant.lower() or default
            if variant.endswith('.exe'):
                variant = variant[:-4]
    if variant not in variants or variant not in SOURCES:
        raise ValueError(f"Unsupported variant '{variant}' for {default}")
    env = os.environ.copy()
    with tempfile.TemporaryDirectory(prefix='softfloat-') as directory:
        work = Path(directory).resolve()
        if os.name == 'nt':
            windows_build(mode, variant, extra, env, work)
        else:
            host = capture(['uname', '-s']).strip()
            if host not in ('Linux', 'Darwin'):
                raise ValueError('Unsupported host: ' + host)
            posix_build(host, mode, variant, extra, env, work)


if __name__ == '__main__':
    os.chdir(ROOT)
    try:
        main(sys.argv[1:])
    except subprocess.CalledProcessError as error:
        sys.exit(error.returncode)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        sys.exit(2)
