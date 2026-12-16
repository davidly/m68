#!/usr/bin/env python3
"""Portable emulator regression runner. Test lists live in test_suites.json.

This file is shared verbatim by the emulator repositories; each checkout is
self-contained. Shell/batch launchers contain no test or comparison logic.
"""
import argparse
import concurrent.futures
import contextlib
import datetime
import difflib
import fnmatch
import functools
import gzip
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shlex
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
from dataclasses import dataclass, field

OPTS = ['0', '1', '2', '3', 'fast']
CODEGENS = ['6', '8', 'a', 'd', '3', 'i', 'I', 'm', 'o', 'r', 'x']
# These programs mutate/read shared fixtures, enumerate directories, change the
# terminal, or measure elapsed time. Drain the worker pool before running them.
SERIAL_APPS = set('mysort trw trw2 tmmap tdir fileops ff fopentst trename ba glob lenum tfo tenv sleeptm ttime unformatted arrays complexmath recursion characters'.split())
HOST_FOLDERS = {'armos': 'armos', 'rvos': 'rvos', 'm68': 'm68',
                'sparcos': 'sparcos', 'x64os': 'x64os', 'x32os': 'x64os'}

# A script exits with this (the automake convention) when a prerequisite such as a
# cross compiler is unavailable, after printing why and how to get it on stderr.
SKIP_EXIT = 77

@dataclass
class Step:
    binary: str = ''
    args: list = field(default_factory=list)
    label: str = ''
    stdin: str = ''
    emulator_args: list = field(default_factory=list)
    expected: int = 0
    script: str = ''
    transcript: str = ''
    host: bool = False

@dataclass
class Case:
    name: str
    suite: str
    cwd: str = '.'
    steps: list = field(default_factory=list)
    serial: bool = False
    terminal: bool = False
    opt: str = ''
    app: str = ''
    phase: int = 0
    reads: tuple = ()
    writes: tuple = ()
    timing: bool = False
    priority: int = 0
    optional: bool = False
    opt_in: bool = False
    build_hint: str = ''
    guest_safe: bool = False


def words(value):
    return value.split() if isinstance(value, str) else list(value)


def expected_exit(profile, app, suite):
    if suite not in ('c', 'assembly'):
        return 0
    if app == 'simple': return 1
    if app == 'tap': return 1202
    if app in ('hidave', 'glob'): return 37
    if app == 't_setjmp':
        return 642
    return 0


def make_cases(profile, root):
    """Expand the declarative ordered segments without OS-specific test lists."""
    result = []
    policy = profile.get('scheduling', {})
    writers = policy.get('filesystem_writers', {})
    # Lists retain the conservative single-filesystem resource. Audited mappings
    # name independent fixture groups; directory scanners read every such group.
    if not isinstance(writers, dict):
        writers = {app: ('filesystem',) for app in writers}
    filesystem_resources = tuple(sorted({resource for resources in writers.values()
                                         for resource in words(resources)})) or ('filesystem',)

    def add(case, segment):
        # A per-app priority lets one long chain in a large segment start first.
        case.priority = policy.get('priorities', {}).get(case.app.rsplit('/', 1)[-1], segment.get('priority', 0))
        # Scripts need an explicit opt-in plus an audited app policy before
        # losing their barrier. Explicit serial=True always stays exclusive.
        script = any(step.script for step in case.steps)
        if not segment.get('serial', False) and (not script or segment.get('serial') is False):
            app = case.app.rsplit('/', 1)[-1]
            if app in policy.get('timing_apps', []):
                case.serial = True
                case.timing = True
            elif app in writers:
                case.serial = False
                case.writes = tuple(words(writers[app]))
            elif app in policy.get('filesystem_readers', []):
                case.serial = False
                case.reads = filesystem_resources
            elif app in policy.get('parallel_apps', []):
                case.serial = False
        result.append(case)

    for suite in profile['suites']:
        first_case = len(result)
        sid = suite['id']
        suite_opts = suite.get('opts', [''])
        for segment in suite['segments']:
            kind = segment['kind']
            opts = segment.get('opts', suite_opts)
            if kind == 'unittest':
                directory = str((root / segment.get('directory', 'tests')).resolve())
                pattern = segment.get('pattern', 'test_*.py')
                if segment.get('parallel', False):
                    modules = sorted(Path(directory).glob(pattern))
                    # Preserve unittest's diagnostics for an absent directory or empty suite.
                    patterns = [(p.name, p.stem) for p in modules if p.is_file()] or [(pattern, 'unittest')]
                else:
                    patterns = [(pattern, 'unittest')]
                exclusive = segment.get('exclusive_modules', [])
                for module_pattern, module in patterns:
                    selectors = ['']
                    if module in segment.get('split_modules', []):
                        # Discover in a child: importing tests must not alter the runner.
                        listing = ('import unittest,json,sys; '
                                   's=unittest.defaultTestLoader.discover(sys.argv[1],pattern=sys.argv[2]); '
                                   'flatten=lambda s: [i for t in s for i in (flatten(t) if isinstance(t,unittest.TestSuite) else [t.id()])]; '
                                   'print(json.dumps(flatten(s)))')
                        found = subprocess.run([sys.executable, '-c', listing, directory, module_pattern],
                                               capture_output=True, text=True)
                        try:
                            ids = json.loads(found.stdout) if found.returncode == 0 else []
                        except ValueError:
                            ids = []
                        if ids and all(i.startswith(module + '.') for i in ids): selectors = ids
                    for selector in selectors:
                        name = module + ('/' + selector[len(module) + 1:] if selector else '')
                        arguments = ['-m', 'unittest', 'discover', '-s', directory, '-p', module_pattern, '-v']
                        if selector: arguments += ['-k', '*' + selector]
                        add(Case(sid + '/' + name, sid, suite.get('cwd', '.'),
                            [Step(binary=sys.executable, args=arguments, host=True)],
                            serial=not segment.get('parallel', False) or module in exclusive,
                            app=module, guest_safe=module in segment.get('guest_safe_modules', []),
                            opt_in=module in segment.get('opt_in_modules', [])), segment)
                continue
            if kind == 'script':
                add(Case(sid + '/runall', sid, suite.get('cwd', '.'),
                    [Step(script=segment.get('script', 'runall'), transcript=segment['transcript'])],
                    serial=True, app=sid, phase=segment.get('phase', 0)), segment)
                continue
            if kind == 'legacy':
                for folder in words(segment['folders']):
                    add(Case('legacy/' + folder, sid, folder,
                        [Step(script='mall', label='compiler test ' + folder), Step(script='runall')],
                        serial=True, app=folder, phase=segment.get('phase', 0)), segment)
                continue
            if kind == 'once':
                for opt in opts:
                    app = segment['name']
                    name = '/'.join((sid, 'bin' + opt, app)) if opt else app
                    binary = segment['binary'].replace('{opt}', opt)
                    add(Case(name, sid, segment.get('cwd', suite.get('cwd', '.')),
                        [Step(binary=binary, args=segment.get('args', []),
                              label=segment.get('label', ''), stdin=segment.get('stdin', ''),
                              emulator_args=segment.get('emulator_args', []), expected=segment.get('expected', 0))],
                        serial=segment.get('serial', True), app=app, opt=opt,
                        phase=segment.get('phase', 0)), segment)
                continue
            apps = words(segment['apps'])
            for app in apps:
                if segment.get('if_source') and not (root / segment['if_source'].format(app=app)).is_file():
                    continue
                for opt in opts:
                    compilers = segment.get('compilers', [''])
                    special = segment.get('special', False)
                    # A BASIC group owns its unlabelled code-generation output;
                    # keeping it together preserves historical transcript ordering.
                    steps = []
                    for compiler in compilers:
                        binary = segment['binary'].format(app=app, opt=opt, compiler=compiler)
                        label = segment['label'].format(app=app, opt=opt, compiler=compiler, binary=binary)
                        args = [a.format(app=app) for a in segment.get('args', [])]
                        stdin = segment.get('stdin', '')
                        extra = []
                        if special:
                            if app == 'an': args = ['david', 'lee']; label += ' david lee'
                            elif app == 'ba': args = ['c_tests/tp.bas']; label += ' c_tests/tp.bas'
                            elif app == 'ff': args = ['.', 'ff.c']; label = 'test ' + binary + ' . ff.c'
                            elif app == 'tgets': stdin = 'c_tests/tgets.txt'; label = 'test ' + binary
                            elif app == 'targs':
                                args = ['a', 'bb', 'ccc', 'dddd']; label = 'test ' + binary
                                if profile.get('args_environment'):
                                    extra = ['-e:solo=iu;group=i-dle']
                        steps.append(Step(binary, args, label, stdin, extra,
                                          segment.get('expected', expected_exit(profile['name'], app, sid))))
                    if special and app == 'ba':
                        for codegen in CODEGENS:
                            for compiler in segment.get('codegen_compilers', compilers):
                                binary = segment['binary'].format(app=app, opt=opt, compiler=compiler)
                                steps.append(Step(binary, ['-a:' + codegen, '-x', 'c_tests/tp.bas']))
                    # Ordinary cases can run independently, including optimizations
                    # of one app. BASIC code-generation steps stay grouped so they
                    # retain ownership of their shared output.
                    if special and app == 'ba':
                        add(Case(sid + '/' + app + '/' + opt, sid, suite.get('cwd', '.'), steps,
                                           serial=True, app=app, opt=opt, phase=segment.get('phase', 0)), segment)
                    else:
                        for index, step in enumerate(steps):
                            compiler = compilers[index]
                            name = '/'.join(x for x in [sid, compiler + opt, app] if x)
                            add(Case(name, sid, suite.get('cwd', '.'), [step],
                                serial=app in SERIAL_APPS or segment.get('serial', False),
                                terminal=app == 'termiosf', app=app, opt=opt, phase=segment.get('phase', 0)), segment)
        for case in result[first_case:]:
            case.optional = suite.get('optional', False)
            case.build_hint = suite.get('build_hint', '')
    output_order = {suite: i for i, output in enumerate(profile['outputs']) for suite in output['suites']}
    result.sort(key=lambda c: (output_order[c.suite], c.phase))
    names = [c.name for c in result]
    if len(names) != len(set(names)):
        raise ValueError('Duplicate test names in test_suites.json')
    return result


def sibling(root, host):
    folder = HOST_FOLDERS[host]
    direct = root.parent / folder
    if direct.is_dir(): return direct
    for p in root.parent.iterdir():
        if p.name.lower() == folder and p.is_dir(): return p
    return direct


def host_executable(root, name):
    candidates = [root / (name + '.exe'), root / name] if os.name == 'nt' else [root / name, root / (name + '.exe')]
    for p in candidates:
        if p.is_file(): return str(p.resolve())
    found = shutil.which(name)
    if found: return found
    # Leave a concrete path for actionable missing-emulator diagnostics.
    return str(candidates[0])


def guest_file(cwd, name):
    p = Path(name)
    alternatives = [p]
    if p.suffix == '.elf': alternatives.append(p.with_suffix(''))
    elif not p.suffix: alternatives.append(Path(str(p) + '.elf'))
    for candidate in alternatives:
        if (cwd / candidate).is_file(): return candidate.as_posix()
    raise FileNotFoundError('Missing test binary: ' + str(cwd / p))


def runner_command(root, profile, mode, override=None, emulator_args=()):
    name = profile['name']
    if mode == 'native': return []
    executable = str(Path(override).expanduser().resolve()) if override else None
    if mode == 'default': return [executable or host_executable(root, name), *emulator_args]
    aliases = profile.get('aliases', {})
    if mode in aliases:
        alias = aliases[mode]
        cmd = [executable or host_executable(root, alias['executable']), *alias.get('args', [])]
        if alias.get('guest'):
            cmd.append(str((root / guest_file(root, alias['guest'])).resolve()))
        return cmd + list(emulator_args)
    if mode.endswith('cl') and mode[:-2] in HOST_FOLDERS:
        host = mode[:-2]
        cmd = runner_command(root, profile, host, override, emulator_args)
        if not override: cmd[0] = host_executable(sibling(root, host), host + 'cl')
        return cmd
    host = name if mode == 'nested' else mode
    if host not in HOST_FOLDERS: raise ValueError('Unknown emulator mode: ' + mode)
    hostroot = sibling(root, host)
    # One canonical filename per inner emulator on each target ISA.
    folder = 'x32bin' if host == 'x32os' else 'bin'
    candidates = [folder + '/' + name]
    # Read old checkouts too, but always prefer the freshly built bin/<inner>.
    if host == name and profile.get('nested'): candidates.append(profile['nested'])
    if host == 'm68': candidates.append(('x64os' if name == 'x32os' else name) + '/' + name)
    elif host == 'sparcos': candidates += ['bin/' + name + '-sparc.elf', 'bin/' + name + '-sparc']
    elif host != 'x32os': candidates.append('linux/' + name)
    guest = None
    for candidate in candidates:
        try: guest = guest_file(hostroot, candidate); break
        except FileNotFoundError: pass
    if guest is None:
        raise FileNotFoundError('Missing nested emulator; tried ' + ', '.join(str(hostroot / p) for p in candidates)
                                + '. Build it with tools/build-nested-emulators.py in the rvos checkout.')
    cmd = [executable or host_executable(hostroot, host), '-h:' + str(profile.get('heap', 200)),
           str((hostroot / guest).resolve())]
    if name not in ('sparcos', 'm68'): cmd.append('-h:100')
    return cmd + list(emulator_args)


RUNTIME_FIELDS = tuple((re.compile(pattern), replacement) for pattern, replacement in (
    (r"(.*\btz: '[^']*',? year:) \d{4},? month:? \d+,? day:? \d+,? hour:? \d+,? min:? \d+,? sec:? \d+", r'\1 <clock>'),
    (r'(Date:) \d{2}/\d{2}/\d{4} \((?:Monday|Tuesday|Wednesday|Thursday|Friday|Saturday|Sunday)\)', r'\1 <date>'),
    (r'(Time:) \d{2}:\d{2}:\d{2}', r'\1 <time>'),
    (r'\s*[\d,]+(?:\.\d+)? (milliseconds|microseconds(?: \(-?\d+\))?|ms for \d+ iterations)\s*', r'<elapsed> \1'),
    (r'(serial runtime:\s*)\d+(?:\.\d+)?(?:ns|[uµμ]s|ms|s)', r'\1<elapsed>'),
    (r'(\s*(?:dictionary|generate|render|total ms):\s*)\d+', r'\1<elapsed>'),
    (r'\s*[\d,]+ milliseconds total including [\d,]+ loading\+creating dictionary, [\d,]+ generating, [\d,]+ printing\s*',
     r'<elapsed> milliseconds total including <elapsed> loading+creating dictionary, <elapsed> generating, <elapsed> printing'),  # an -t
    (r'(\s*\d+\s+AT_(?:RANDOM|EXECFN|PLATFORM)\s+(?:16-byte|string) address\s+)0x[0-9a-fA-F]+(.*)', r'\1<address>\2'),
    (r'(\s*[rwx-]{9}\s+\d+\s+)\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}(\s+<checkout>/c_tests/ff\.c)', r'\1<mtime>\2'),
))


# Only deployment-specific prefixes are removed; guest-relative filenames remain
# significant (including the executable named in AT_EXECFN).
CHECKOUT_PREFIX = re.compile(r'/github/(?:armos|rvos|sparcos|m68|x64os)/|/(?:Users|home)/[^/\s"\']+/(?:OneDrive|github)/(?:armos|rvos|sparcos|m68|x64os)/')
TYPE_NAME = r'(?:u?int(?:8|16|32|64|128)|float|double|ldouble)'
TYPE_SUMS = re.compile(r'(cast|overflow):types(' + TYPE_NAME + r')\+(' + TYPE_NAME +
                       r'),size(\d+),sumA([^,]+),sumB([^,]+),sumC([^,]+)')


def elf_compiler(path):
    """Read the guest ELF .comment without a host readelf or compiler dependency."""
    data = path.read_bytes()
    if data[:4] != b'\x7fELF' or len(data) < 64 or data[4] not in (1, 2) or data[5] not in (1, 2):
        raise ValueError('Missing or invalid ELF compiler metadata: ' + str(path))
    endian = '<' if data[5] == 1 else '>'
    wide = data[4] == 2
    offset = struct.unpack_from(endian + ('Q' if wide else 'I'), data, 40 if wide else 32)[0]
    size, count, names_index = struct.unpack_from(endian + 'HHH', data, 58 if wide else 46)
    layout = endian + ('IIQQQQIIQQ' if wide else 'IIIIIIIIII')
    def section(index):
        if size < struct.calcsize(layout) or offset + (index + 1) * size > len(data):
            raise ValueError('Invalid ELF section table: ' + str(path))
        return struct.unpack_from(layout, data, offset + index * size)
    # Extended section counts and string-table indexes are defined in section 0.
    if not count: count = section(0)[5]
    if names_index == 0xffff: names_index = section(0)[6]
    if names_index >= count or count > len(data) // max(size, 1):
        raise ValueError('Invalid ELF section indexes: ' + str(path))
    def contents(header):
        start, length = header[4:6]
        if start + length > len(data):
            raise ValueError('Invalid ELF section bounds: ' + str(path))
        return data[start:start + length]
    names = contents(section(names_index))
    comments = []
    for i in range(count):
        header = section(i)
        if names[header[0]:].split(b'\0', 1)[0] == b'.comment':
            comments.extend(x.decode('utf-8', errors='replace').strip()
                            for x in contents(header).split(b'\0') if x)
    # GCC startup objects also appear in Clang executables. Prefer the actual
    # Clang producer; retain its distributor/build string to avoid conflating forks.
    clang = sorted(set(x for x in comments if re.search(r'\bclang version \d', x)))
    if len(clang) == 1: return clang[0]
    if clang: raise ValueError('Ambiguous guest Clang versions: ' + str(path))
    gcc_version = re.compile(r'^GCC: .*? (\d+\.\d+(?:\.\d+)?)(?: \d{8})?$')
    gcc = {match[1] for comment in comments if (match := gcc_version.fullmatch(comment))}
    if len(gcc) == 1: return 'GCC ' + next(iter(gcc))
    raise ValueError('Missing or ambiguous guest compiler version: ' + str(path))


def closest_compiler(identity, references):
    """Prefer the exact producer, then a unique nearby release in its compiler family."""
    if identity in references:
        return identity

    def version(tag):
        match = re.match(r'^(GCC |.*?clang version )(\d+)\.(\d+)(?:\.(\d+))?\b', tag)
        if not match:
            return None
        producer, major, minor, patch = match.groups()
        family = 'GCC' if producer == 'GCC ' else 'Clang'
        return family, (int(major), int(minor), int(patch or 0)), producer

    actual = version(identity)
    if actual is None:
        return None
    family, release, producer = actual
    ranked = []
    for tag in references:
        candidate = version(tag)
        if candidate is None or candidate[0] != family or candidate[1][0] != release[0]:
            continue
        _, candidate_release, candidate_producer = candidate
        distance = tuple(abs(a - b) for a, b in zip(release, candidate_release))
        ranked.append((distance, candidate_producer != producer, tag))
    ranked.sort()
    if ranked and (len(ranked) == 1 or ranked[0][:2] != ranked[1][:2]):
        return ranked[0][2]
    return None


def compiler_reference(root, output, reference, cases):
    """Overlay only verified compiler-sensitive cases on the shared reference."""
    manifest_name = output.get('compiler_references')
    if not manifest_name: return reference, []
    manifest = json.loads(gzip.decompress((root / manifest_name).read_bytes()))
    if manifest.get('version') != 1: raise ValueError('Unsupported compiler reference manifest')
    identities = []
    for binary, entry in manifest['cases'].items():
        steps = [(case, step) for case in cases for step in case.steps
                 if not step.script and (Path(case.cwd) / step.binary).as_posix() == binary]
        if len(steps) != 1:
            raise ValueError('Compiler reference must identify exactly one test: ' + binary)
        case, step = steps[0]
        if case.opt != entry['optimization']:
            raise ValueError('Compiler reference optimization mismatch: ' + binary)
        identity = elf_compiler(root / binary)
        selected = closest_compiler(identity, entry['compilers'])
        if selected is None:
            if entry.get('use_baseline_for_unlisted_compilers', False):
                continue
            raise ValueError('No validated compiler reference for %s: %s (-O%s). '
                             'Verify its output independently before adding a reference.' %
                             (binary, identity, case.opt))
        choice = entry['compilers'][selected]
        label = step.label + '\n'
        start = reference.find(label)
        if start < 0 or (start and reference[start - 1] != '\n') or reference.count(label) != 1:
            raise ValueError('Missing or duplicate reference label: ' + step.label)
        end = reference.find(entry['next_label'] + '\n', start + len(label))
        if end < 0: raise ValueError('Missing reference boundary after: ' + step.label)
        replacement = choice['output']
        if replacement is not None:
            reference = reference[:start + len(label)] + replacement + reference[end:]
        identities.append({'binary': binary, 'compiler': identity, 'reference_compiler': selected,
                           'optimization': case.opt,
                           'sha256': hashlib.sha256((root / binary).read_bytes()).hexdigest()})
    return reference, identities


def portable_runtime_line(line):
    line = CHECKOUT_PREFIX.sub('<checkout>/', line)
    # Watcom's old baseline ran the same guests from ow/; the current runner
    # keeps them in ow/bin and builds ff from the shared C source.
    line = re.sub(r'^(argument 0: )bin/([A-Za-z0-9_]+\.elf)$', r'\1\2', line)
    line = re.sub(r"^(argv\[\s*0\s*\]: ')bin/([A-Za-z0-9_]+\.elf')$", r'\1\2', line)
    line = re.sub(r'^bin/(trw2\.elf completed with great success)$', r'\1', line)
    line = line.replace('<checkout>/ow/ff.c', '<checkout>/c_tests/ff.c')
    # Optional termios macros are compile-time header features, not emulator
    # state. Accept only their known Linux values; wrong values remain visible.
    if re.fullmatch(r'\s*(?:echoke 0x800|extproc 0x10000|echoprt 0x400|echoctl 0x200|iutf8 0x4000)\s*', line):
        return None
    line = re.sub(r'^(c_cc elements: )0x(?:13|20)$', r'\1<header-size>', line)
    # TZ inherited from the historical host is optional. Explicit setenv/timezone
    # tests below this initial observation still compare their values exactly.
    if re.fullmatch(r"\s*(?:environment variable \d+: TZ=.*|penv\[\s*\d+\s*\]: 'TZ=[^']*')\s*", line):
        return None
    line = re.sub(r"^(before TZ is set: tz: )'[^']*'", r"\1'<inherited>'", line)
    # File-search tests report host metadata, but must still find the same file
    # with the same source size. Only the regenerated nested emulator varies in size.
    line = re.sub(r'^(\s*)[rwx-]{9}(\s+\d+\s+)\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}(\s+<checkout>/(?:c_tests/ff\.c|pascal_tests/ff\.pas))$',
                  r'\1<mode>\2<mtime>\3', line)
    line = re.sub(r'^\s*[rwx-]{9}\s+\d+\s+\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\s+/M68\.68K$',
                  '<mode> <build-size> <mtime> /M68.68K', line)
    # 0x69690069 is m68's private AT_EH_FRAME_BEGIN tag (linuxem.h), not
    # an arbitrary unknown aux-vector value. Keep its tag and presence checked.
    line = re.sub(r'^(\s*1768489065\s+UNKNOWN\s+unknown\s+)0x[0-9a-fA-F]+$', r'\1<address>', line)
    return line


def close_printed_float(expected, actual, relative=2e-6):
    if expected == actual:
        return True
    try:
        a, b = float(expected), float(actual)
    except ValueError:
        return False
    # Never hide NaN/Inf changes, signed-zero changes, or small nonzero results.
    if not (math.isfinite(a) and math.isfinite(b)) or a == 0 or b == 0:
        return False
    return math.isclose(a, b, rel_tol=relative, abs_tol=0)


def valid_variant_sum(value, right):
    try:
        number = float(value)
    except ValueError:
        return False
    if not math.isfinite(number):
        return False
    if right in ('int16', 'int32'):
        bits = int(right[3:])
        return number.is_integer() and -(2 ** (bits - 1)) <= number < 2 ** (bits - 1)
    return number > 0


def equivalent_numeric_line(expected, actual, *, allow_type_variants=True):
    """Tolerate only documented compiler-dependent ttypes fields and Rust f32 display."""
    a, b = TYPE_SUMS.fullmatch(''.join(expected.split())), TYPE_SUMS.fullmatch(''.join(actual.split()))
    if allow_type_variants and a and b and a.groups()[:4] == b.groups()[:4]:
        op, left, right, size = a.groups()[:4]
        # ttypes.c deliberately invokes signed overflow and documents that its
        # totals vary by compiler. Limit the exemption to affected sumB pairs;
        # retain sumA/sumC, the operation, types, size, and every row.
        unstable_b = (left, right) in {('int32', 'int16'), ('uint32', 'int32'), ('uint64', 'float')}
        for index, (x, y) in enumerate(zip(a.groups()[4:], b.groups()[4:])):
            if x == y or (index == 1 and unstable_b and valid_variant_sum(x, right) and valid_variant_sum(y, right)):
                continue
            floating = left == 'float' or (index == 1 and right == 'float')
            if not floating or not close_printed_float(x, y):
                return False
        return True
    # Rust/libm versions may differ in the final f32 acos ULP. Whitespace
    # normalization can remove the gap after r32; retain the existing tolerance
    # for this field only, with no global tolerance for other program output.
    a = re.fullmatch(r'r32\s*acos:\s*(\S+)', expected)
    b = re.fullmatch(r'r32\s*acos:\s*(\S+)', actual)
    return bool(a and b and close_printed_float(a[1], b[1], relative=1e-6))


def comparison_actual(expected, actual, *, allow_type_variants=True):
    """Return a diff view; the original transcript remains unchanged on disk."""
    result = list(actual)
    tolerated = 0
    if len(expected) == len(actual):
        for i, (a, b) in enumerate(zip(expected, actual)):
            if a != b and equivalent_numeric_line(a, b, allow_type_variants=allow_type_variants):
                result[i] = a
                tolerated += 1
    return result, tolerated


@functools.lru_cache(maxsize=None)
def portable_line(line):
    """Normalize one line's runtime fields; None drops it. Transcripts repeat many lines."""
    line = portable_runtime_line(line)
    if line is None: return None
    for pattern, replacement in RUNTIME_FIELDS:
        match = pattern.fullmatch(line)
        if match: return match.expand(replacement)
    return line


def normalize(text, whitespace='exact', ignore_lines=(), *, runtime_fields=False, ignore_blank_lines=False):
    lines = text.replace('\r\n', '\n').splitlines()
    # Only boundary timestamps are metadata. Embedded program output stays intact.
    is_date = lambda s: bool(re.match(r'^(?:Mon|Tue|Wed|Thu|Fri|Sat|Sun)\b|^\d{4}-\d\d-\d\d[T ]', s))
    if lines and is_date(lines[0]): lines.pop(0)
    if lines and is_date(lines[-1]): lines.pop()
    if ignore_lines: lines = [s for s in lines if not any(re.fullmatch(pattern, s) for pattern in ignore_lines)]
    if runtime_fields:
        lines = [line for line in map(portable_line, lines) if line is not None]
    if ignore_blank_lines:
        lines = [line for line in lines if line.strip()]
    if whitespace == 'all': lines = [''.join(s.split()) for s in lines]
    elif whitespace == 'collapse': lines = [' '.join(s.split()) for s in lines]
    return lines


def unlink_if_exists(path):
    # Path.unlink(missing_ok=True) was added after Python 3.7.
    try: path.unlink()
    except FileNotFoundError: pass


def atomic_write(path, text):
    path = Path(path); path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile('w', encoding='utf-8', newline='\n', dir=path.parent, delete=False) as f:
        temporary = Path(f.name)
        try: f.write(text)
        except BaseException: unlink_if_exists(temporary); raise
    try: temporary.replace(path)
    finally: unlink_if_exists(temporary)


@contextlib.contextmanager
def checkout_lock(root):
    digest = hashlib.sha256(str(root.resolve()).encode()).hexdigest()[:20]
    path = Path(tempfile.gettempdir()) / ('emulator-runall-' + digest + '.lock')
    try: path.mkdir()
    except FileExistsError:
        raise RuntimeError('Another test run owns ' + str(path) + '; remove it only if that run has stopped.')
    try:
        (path / 'pid').write_text(str(os.getpid()))
        yield
    finally: shutil.rmtree(path)


@contextlib.contextmanager
def preserve_terminal():
    if os.name == 'nt':
        import ctypes
        kernel = ctypes.windll.kernel32
        kernel.GetStdHandle.argtypes = [ctypes.c_uint32]
        kernel.GetStdHandle.restype = ctypes.c_void_p
        kernel.GetConsoleMode.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint)]
        kernel.SetConsoleMode.argtypes = [ctypes.c_void_p, ctypes.c_uint]
        saved = []
        for standard in (-10, -11):
            handle = kernel.GetStdHandle(standard & 0xffffffff)
            mode = ctypes.c_uint()
            if kernel.GetConsoleMode(handle, ctypes.byref(mode)): saved.append((handle, mode.value))
        try: yield
        finally:
            for handle, mode in saved: kernel.SetConsoleMode(handle, mode)
    else:
        import termios
        attrs = termios.tcgetattr(sys.stdin.fileno())
        try: yield
        finally: termios.tcsetattr(sys.stdin.fileno(), termios.TCSANOW, attrs)


class Runner:
    def __init__(self, root, command, args):
        self.root, self.command, self.args = root, command, args
        self.stopped = threading.Event()
        self.lock = threading.Lock()
        self.processes = set()

    @staticmethod
    def kill_tree(p):
        if os.name == 'nt':
            try:
                subprocess.run(['taskkill', '/PID', str(p.pid), '/T', '/F'],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
                if p.poll() is None: p.kill()
            except (OSError, subprocess.TimeoutExpired): p.kill()
        else:
            try: os.killpg(p.pid, signal.SIGKILL)
            except ProcessLookupError: pass
            except PermissionError:
                # macOS refuses killpg once the group leader has exited but not been reaped.
                try: p.kill()
                except OSError: pass

    def stop(self):
        self.stopped.set()
        with self.lock:
            for p in list(self.processes): self.kill_tree(p)

    def run(self, case):
        start = time.monotonic()
        result = {'name': case.name, 'suite': case.suite, 'status': 'passed', 'steps': [], 'stdout': '', 'stderr': ''}
        if self.stopped.is_set(): result['status'] = 'cancelled'; return result
        if case.terminal and not sys.stdin.isatty():
            result.update(status='skipped', reason='Requires an interactive terminal')
            return result
        cwd = (self.root / case.cwd).resolve()
        env = dict(os.environ)
        env['EMULATOR_TEST_JOBS'] = str(getattr(self.args, 'jobs', 1))
        # Legacy compiler build scripts invoke siblings by name. Supply their
        # own directory and an absolute emulator command on both platforms.
        env['PATH'] = str(cwd) + os.pathsep + str(self.root) + os.pathsep + env.get('PATH', '')
        escaped = subprocess.list2cmdline(self.command) if os.name == 'nt' else ' '.join(shlex.quote(arg) for arg in self.command)
        env['_m68runcmd'] = env['_M68runcmd'] = escaped
        for step in case.steps:
            if step.label: result['stdout'] += step.label + '\n'
            record = {'expected_exit': step.expected}
            result['steps'].append(record)
            try:
                if self.stopped.is_set(): result['status'] = 'cancelled'; break
                if step.host:
                    cmd = [step.binary, *step.args]
                elif step.script:
                    if step.transcript:
                        # The child owns building/running; Python owns comparison.
                        env['EMULATOR_RUNALL_CHILD'] = '1'
                        unlink_if_exists(cwd / step.transcript)
                    path = cwd / (step.script + ('.bat' if os.name == 'nt' else '.sh'))
                    if not path.is_file(): raise FileNotFoundError('Missing legacy build script: ' + str(path))
                    cmd = [os.environ.get('COMSPEC', 'cmd.exe'), '/d', '/c', str(path)] if os.name == 'nt' else ['bash', str(path)]
                else:
                    binary = guest_file(cwd, step.binary)
                    cmd = [*self.command, *step.emulator_args, binary, *step.args]
                    if not self.command:
                        cmd[0] = str((cwd / binary).resolve())
                record['command'] = cmd
                data = (cwd / step.stdin).read_bytes() if step.stdin else None
                popen = dict(cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                             stdin=None if case.terminal else subprocess.PIPE)
                if os.name == 'nt': popen['creationflags'] = subprocess.CREATE_NEW_PROCESS_GROUP
                else: popen['start_new_session'] = True
                with self.lock:
                    if self.stopped.is_set(): result['status'] = 'cancelled'; break
                    p = subprocess.Popen(cmd, **popen)
                    self.processes.add(p)
                try:
                    try: out, err = p.communicate(input=data, timeout=self.args.timeout or None)
                    except subprocess.TimeoutExpired:
                        self.kill_tree(p); out, err = p.communicate()
                        result.update(status='failed', reason='Timed out after %g seconds' % self.args.timeout)
                finally:
                    with self.lock: self.processes.discard(p)
                record['exit'] = p.returncode
                if not step.transcript:
                    result['stdout'] += out.decode('utf-8', errors='replace').replace('\r\n', '\n')
                else:
                    result['stderr'] += out.decode('utf-8', errors='replace')
                result['stderr'] += err.decode('utf-8', errors='replace').replace('\r\n', '\n')
                if step.script and p.returncode == SKIP_EXIT:
                    # A missing prerequisite such as a cross compiler: report the
                    # script's explanation and skip its baseline comparison.
                    message = ' '.join(err.decode('utf-8', errors='replace').split())
                    result.update(status='skipped', prerequisite=True, reason=message or 'Prerequisite unavailable')
                    break
                allowed = {step.expected, step.expected & 255}
                if p.returncode not in allowed or p.returncode < 0:
                    reason = err.decode('utf-8', errors='replace').strip().splitlines() if step.script else []
                    result.update(status='failed', reason=result.get('reason', reason[0] if reason else 'Unexpected exit status'))
                if step.transcript:
                    transcript_path = cwd / step.transcript
                    if transcript_path.is_file() or result['status'] != 'failed':
                        # Windows redirection can add CR to a guest's CRLF.
                        transcript = transcript_path.read_bytes().replace(b'\r\r\n', b'\r\n').decode('utf-8', errors='replace')
                        result['stdout'] += '\n'.join(normalize(transcript)) + '\n'
                        record['transcript'] = str(transcript_path)
                if 'hard termination!!!' in (result['stdout'] + result['stderr']).lower():
                    result.update(status='failed', reason='Emulator hard termination')
            except (OSError, ValueError) as e:
                # Missing tests are errors unless explicitly requested otherwise or
                # their suite is optional (it may be unbuilt on this host). Missing
                # emulators, scripts, and fixtures always remain errors.
                missing_binary = isinstance(e, FileNotFoundError) and str(e).startswith('Missing test binary:')
                optional_missing = missing_binary and case.optional
                result.update(status='skipped' if missing_binary and (self.args.skip_missing or case.optional) else 'failed', reason=str(e))
                if optional_missing:
                    result.update(prerequisite=True, reason=('Optional %s test is not built: %s. %s' %
                                  (case.suite, step.binary, case.build_hint)).rstrip())
                break
        result['seconds'] = round(time.monotonic() - start, 6)
        return result


def resource_conflict(left, right):
    """Only audited host modules overlap guests; fixture readers may overlap."""
    left_host, right_host = any(s.host for s in left.steps), any(s.host for s in right.steps)
    if left_host != right_host and not (left.guest_safe if left_host else right.guest_safe):
        return True
    return bool(set(left.writes).intersection(right.reads + right.writes) or
                set(right.writes).intersection(left.reads))


class Scheduler:
    """Workers and fixtures shared by every case list executing at once.

    Each case list keeps its own order and barriers. A case starts only while a
    worker is free and no running case, in any list, holds a conflicting fixture.
    An exclusive case waits until nothing runs anywhere, and blocks new starts
    while it waits. Lists that are waiting for a worker share them evenly.
    """
    def __init__(self, jobs):
        self.jobs = jobs
        self.cond = threading.Condition()
        self.running = {}
        self.hungry = set()
        self.waiting_alone = 0
        self.alone_owner = None

    def busy(self, owner):
        # The caller holds self.cond. True when owner must wait for a worker.
        if self.alone_owner is not None or self.waiting_alone or len(self.running) >= self.jobs:
            return True
        mine = sum(o is owner for _, o in self.running.values())
        return any(sum(o is other for _, o in self.running.values()) < mine
                   for other in self.hungry if other is not owner)

    def set_hungry(self, owner, hungry):
        if hungry: self.hungry.add(owner)
        elif owner in self.hungry:
            self.hungry.discard(owner)
            self.cond.notify_all()

    def conflicts(self, case, earlier):
        return any(resource_conflict(case, other) for other in [*(c for c, _ in self.running.values()), *earlier])

    @contextlib.contextmanager
    def alone(self):
        with self.cond:
            self.waiting_alone += 1
            try:
                while self.alone_owner is not None or self.running:
                    self.cond.wait(1)
            finally: self.waiting_alone -= 1
            self.alone_owner = threading.get_ident()
        try: yield
        finally:
            with self.cond:
                self.alone_owner = None
                self.cond.notify_all()


def execute(cases, runner, jobs, progress_offset=0, progress_total=None, scheduler=None, label=''):
    """Fill workers with independent cases, preserving conflict and output order.

    Pass a shared scheduler to run several case lists at once in separate threads.
    """
    scheduler = scheduler or Scheduler(jobs)
    results = [None] * len(cases)
    finished = 0
    total = len(cases) if progress_total is None else progress_total
    pool = concurrent.futures.ThreadPoolExecutor(max_workers=jobs)
    active = {}
    done = []
    owner = object()

    def completed(index, result):
        nonlocal finished
        results[index] = result
        finished += 1
        count = progress_offset + finished
        if count % 25 == 0 or finished == len(cases):
            print('%s%d/%d finished' % (label, count, total), flush=True)
        if result['status'] != 'passed':
            print(label + result['status'].upper() + ' ' + result['name'] + ': ' + result.get('reason', ''), flush=True)

    def stopped(future):
        with scheduler.cond:
            scheduler.running.pop(id(active[future][1]), None)
            done.append(future)
            scheduler.cond.notify_all()

    def drain(batch):
        waiting = list(batch)
        with scheduler.cond:
            try:
                while waiting or active:
                    hungry = False
                    for index, case in sorted(waiting, key=lambda entry: -entry[1].priority):
                        if scheduler.busy(owner):
                            hungry = True
                            break
                        # Priority chooses only independent work. Conflicting cases
                        # retain their original order, including queued readers/writers.
                        earlier = [other for other_index, other in waiting if other_index < index]
                        if scheduler.conflicts(case, earlier):
                            continue
                        scheduler.running[id(case)] = (case, owner)
                        future = pool.submit(runner.run, case)
                        active[future] = (index, case)
                        waiting.remove((index, case))
                        future.add_done_callback(stopped)
                    scheduler.set_hungry(owner, hungry)
                    if not done:
                        # Another list's progress can also unblock this one.
                        scheduler.cond.wait(1)
                    while done:
                        future = done.pop(0)
                        index, _ = active.pop(future)
                        completed(index, future.result())
            finally: scheduler.set_hungry(owner, False)

    def alone(index, case, manager=None):
        with scheduler.alone(), (manager or contextlib.nullcontext()):
            completed(index, runner.run(case))

    def timing_tests(deferred):
        for index, case in deferred:
            alone(index, case)
        deferred.clear()

    try:
        batch, deferred, terminals = [], [], []
        for index, case in enumerate(cases):
            if (case.terminal and sys.stdin.isatty() and not case.serial
                    and not case.reads and not case.writes):
                # Pure terminal checks need exclusive access, not an ordering
                # barrier. Run them last so later compiler suites can overlap
                # earlier builds. Results retain their original output slots.
                terminals.append((index, case))
            elif case.timing:
                # These tests need quiet CPUs, but do not change shared state.
                # Defer them so they do not fragment the parallel work queue.
                deferred.append((index, case))
            elif (case.serial or case.terminal) and not (case.terminal and not sys.stdin.isatty()):
                drain(batch)
                batch = []
                timing_tests(deferred)
                alone(index, case, preserve_terminal() if case.terminal and sys.stdin.isatty() else None)
            else:
                # Runner skips noninteractive terminal cases without starting a
                # child, so they do not need to drain the worker pool.
                batch.append((index, case))
        drain(batch)
        timing_tests(deferred)
        for index, case in terminals:
            alone(index, case, preserve_terminal())
    except BaseException:
        runner.stop()
        for future in list(active):
            future.cancel()
        raise
    finally:
        pool.shutdown(wait=True)
    return results


def positive(value):
    n = int(value)
    if n < 1: raise argparse.ArgumentTypeError('Must be at least 1')
    return n


def available_cpus():
    count = getattr(os, 'process_cpu_count', lambda: None)()
    if count: return count
    try: return len(os.sched_getaffinity(0)) or 1
    except (AttributeError, OSError): return os.cpu_count() or 1


def main(argv=None, root=None):
    root = Path(root or Path(__file__).resolve().parent).resolve()
    config = json.loads((root / 'test_suites.json').read_text())
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', nargs='?', default='default', help='default, native, nested, a host emulator, or a legacy compiler alias')
    parser.add_argument('--outer', choices=list(HOST_FOLDERS), help='Run this suite through OUTER and its bin/<inner> guest (x32os uses x32bin)')
    parser.add_argument('--variant', choices=[*config['profiles'], 'all'], default=config['default'],
                        help='Test profile; all runs every profile at once, sharing workers and fixtures')
    parser.add_argument('-j', '--jobs', type=positive, default=available_cpus(),
                        help='Concurrent jobs (default: all CPUs available to this process)')
    parser.add_argument('--timeout', type=float, default=0, help='Seconds per process; 0 preserves unlimited legacy runs')
    parser.add_argument('--suite', action='append', help='Select a suite (repeatable); --list shows available tests')
    parser.add_argument('--only', action='append', help='App name or test-name glob (repeatable)')
    parser.add_argument('--opt', action='append', choices=OPTS)
    parser.add_argument('--no-compare', action='store_true', help='Check execution only, without historical text baselines')
    parser.add_argument('--skip-missing', action='store_true', help='Explicitly report missing test binaries as skipped')
    parser.add_argument('--skip-unit-tests', action='store_true', help='Skip configured host Python unittest discovery')
    parser.add_argument('--enable-unit-test', action='append', default=[], metavar='MODULE',
                        help='Also run an opt-in unit test module (repeatable); --list shows them')
    parser.add_argument('--list', action='store_true', help='List tests and exclusive barriers without executing')
    parser.add_argument('--emulator', help='Override the host executable path')
    parser.add_argument('--emulator-arg', action='append', default=[], help='Extra emulator argument; use --emulator-arg=-h:200')
    parser.add_argument('--output-dir', type=Path, help='Write transcripts/reports outside the checkout')
    parser.add_argument('--diff-lines', type=int, default=80, help='Maximum baseline diff lines shown per transcript')
    args = parser.parse_args(argv)
    if args.outer:
        if args.mode != 'default': parser.error('Use either a positional mode or --outer, not both')
        args.mode = args.outer
    if not math.isfinite(args.timeout) or args.timeout < 0 or args.diff_lines < 0: parser.error('Timeout and diff-lines must be nonnegative')
    variants = list(config['profiles']) if args.variant == 'all' else [args.variant]
    plans = []
    suite_names = set()
    opt_in_modules = set()
    for variant in variants:
        profile = config['profiles'][variant]
        all_cases = make_cases(profile, root)
        suite_names.update(s['id'] for s in profile['suites'])
        cases = [c for c in all_cases if (not args.suite or c.suite in args.suite)
                 and (not args.only or any(fnmatch.fnmatchcase(c.name, x) or fnmatch.fnmatchcase(c.app, x) for x in args.only))
                 and (not args.opt or c.opt in args.opt)
                 and (not args.skip_unit_tests or not any(step.host for step in c.steps))
                 and (not c.opt_in or c.app in args.enable_unit_test)]
        opt_in_modules.update(c.app for c in all_cases if c.opt_in)
        # With all, a profile without the selected tests is left out.
        if cases: plans.append((variant, profile, cases, all_cases))
    if args.suite and set(args.suite) - suite_names:
        parser.error('Unknown suite; available: ' + ', '.join(sorted(suite_names)))
    if set(args.enable_unit_test) - opt_in_modules:
        parser.error('Unknown opt-in unit test; available: ' + (', '.join(sorted(opt_in_modules)) or 'none'))
    if not plans: parser.error('No tests selected')
    written = [path for _, profile, _, _ in plans for path in
               [profile.get('report', 'runall_results.json'), *(output['path'] for output in profile['outputs'])]]
    if len(written) != len(set(written)):
        parser.error('These profiles write the same transcript or report; run them one at a time')
    if args.list:
        for variant, profile, cases, all_cases in plans:
            if len(variants) > 1: print('== ' + variant)
            for c in cases:
                tags = (' [exclusive]' if c.serial else '') + (' [terminal]' if c.terminal else '')
                if any(step.host for step in c.steps): tags += ' [host]'
                if c.priority: tags += ' [priority %d]' % c.priority
                if c.timing: tags += ' [deferred timing]'
                if c.reads: tags += ' [reads ' + ', '.join(c.reads) + ']'
                if c.writes: tags += ' [writes ' + ', '.join(c.writes) + ']'
                print(c.name + tags)
            for c in all_cases:
                if c.opt_in and c not in cases and (not args.suite or c.suite in args.suite):
                    print(c.name + ' [opt-in: --enable-unit-test ' + c.app + ']')
        return 0
    filtered = bool(args.only or args.opt)
    if filtered and not args.no_compare: print('Filtered run: historical full-suite comparison disabled.')
    runners = []
    for variant, profile, cases, all_cases in plans:
        try:
            command = [] if all(step.host for case in cases for step in case.steps) else runner_command(
                root, profile, args.mode, args.emulator, args.emulator_arg)
        except (ValueError, FileNotFoundError) as e: parser.error(str(e))
        runners.append(Runner(root, command, args))
    started = time.monotonic()
    for variant, profile, cases, all_cases in plans:
        print('%s: %d tests, %d workers, mode %s' % (variant, len(cases), args.jobs, args.mode), flush=True)
    try:
        with checkout_lock(root):
            scheduler = Scheduler(args.jobs)
            if len(plans) == 1:
                return run_profile(root, args, *plans[0], runners[0], scheduler, started, '')
            # Each profile keeps its own order, transcripts, and report. The shared
            # scheduler keeps their fixture writers apart and limits total workers.
            outcomes = {}
            def work(plan, runner):
                try: outcomes[plan[0]] = run_profile(root, args, *plan, runner, scheduler, started, plan[0] + ': ')
                except BaseException as e:
                    outcomes[plan[0]] = e
                    for other in runners:
                        try: other.stop()
                        except OSError: pass
            threads = [threading.Thread(target=work, args=(plan, runner), daemon=True)
                       for plan, runner in zip(plans, runners)]
            for thread in threads: thread.start()
            try:
                for thread in threads:
                    while thread.is_alive(): thread.join(0.2)
            except KeyboardInterrupt:
                try:
                    for runner in runners: runner.stop()
                finally:
                    for thread in threads: thread.join()
                raise
            for variant, _, _, _ in plans:
                if isinstance(outcomes.get(variant), BaseException): raise outcomes[variant]
            return max(outcomes.values())
    except KeyboardInterrupt:
        print('Interrupted; stopped child process groups.', file=sys.stderr)
        return 130
    except (RuntimeError, OSError) as e:
        print(str(e), file=sys.stderr)
        return 2


def run_profile(root, args, variant, profile, cases, all_cases, runner, scheduler, started, label):
    """Run one profile's selected cases, write its transcripts and report, and return its exit status."""
    windows_gcc16 = (os.name == 'nt' and variant == 'm68'
                     and os.environ.get('M68_GCC_VERSION', '16.2.0') in ('', '16.2.0')
                     and all((root / 'gcc-16.2.0/bin' / tool).is_file()
                             for tool in ('m68k-elf-gcc.exe', 'm68k-elf-as.exe')))
    filtered = bool(args.only or args.opt)
    compare = not args.no_compare and not filtered
    output_root = (args.output_dir or root).resolve()
    results, comparisons = [], []
    run_stamp = datetime.datetime.now().astimezone().isoformat()
    combined = None
    if profile.get('scheduling', {}).get('combine_outputs', False) or any(c.guest_safe for c in cases):
        # Isolated host work starts early; unaudited modules stay behind guests.
        # Existing fixture conflicts and exclusive barriers apply to both kinds.
        early = profile.get('scheduling', {}).get('start_first_suites', [])
        def order(case):
            if any(step.host for step in case.steps):
                return -1 if case.guest_safe else len(early) + 1
            return early.index(case.suite) if case.suite in early else len(early)
        execution_cases = sorted(cases, key=order)
        combined = execute(execution_cases, runner, args.jobs, scheduler=scheduler, label=label)
        by_name = {r['name']: r for r in combined}
        combined = [by_name[c.name] for c in cases if c.name in by_name]
    for output in profile['outputs']:
        chosen = [c for c in cases if c.suite in output['suites']]
        if not chosen: continue
        stamp = run_stamp if combined is not None else datetime.datetime.now().astimezone().isoformat()
        if combined is None:
            group = execute(chosen, runner, args.jobs, progress_offset=len(results), progress_total=len(cases),
                            scheduler=scheduler, label=label)
        else:
            group = [r for r in combined if r['suite'] in output['suites']]
        if runner.stopped.is_set():
            # Another profile failed or the run was interrupted: write nothing.
            raise KeyboardInterrupt
        results.extend(group)
        end_stamp = datetime.datetime.now().astimezone().isoformat()
        baseline_opts = output.get('baseline_opts')
        sections = []
        baseline_sections = []
        for case, result in zip(chosen, group):
            stdout = result['stdout']
            if not baseline_opts or case.opt in baseline_opts:
                baseline_sections.append(stdout)
            if baseline_opts and case.opt and stdout:
                stdout = '=== ' + case.name + ' ===\n' + stdout
            sections.append(stdout)
        transcript = stamp + '\n' + ''.join(sections) + end_stamp + '\n'
        destination = output_root / output['path']
        atomic_write(destination, transcript)
        errors = ''.join('=== ' + r['name'] + ' ===\n' + r['stderr'] for r in group if r['stderr'])
        atomic_write(Path(str(destination) + '.stderr'), errors)
        full_names = {c.name for c in all_cases if c.suite in output['suites']}
        complete = {c.name for c in chosen} == full_names
        compare_output = compare and output.get('compare', True)
        if output.get('compare', True) and not args.no_compare and not complete and not filtered:
            print('Partial transcript: full-baseline comparison disabled for ' + output['path'])
        unavailable = [r for r in group if r.get('prerequisite')]
        if compare_output and complete and unavailable:
            print('Baseline comparison skipped for %s: missing prerequisite for %s' % (output['path'], ', '.join(r['name'] for r in unavailable)))
        elif compare_output and complete:
            linux_baseline = output.get('linux_baseline') if sys.platform == 'linux' or windows_gcc16 else None
            baseline_name = linux_baseline or output['baseline']
            baseline = root / baseline_name
            if not baseline.is_file():
                comparisons.append({'baseline': str(baseline), 'matched': False, 'reason': 'Missing baseline'})
                print('Missing baseline: ' + str(baseline))
            else:
                opener = gzip.open if baseline.suffix == '.gz' else open
                with opener(baseline, 'rt', encoding='utf-8', errors='replace') as reference:
                    reference_text = reference.read()
                try:
                    reference_text, compilers = compiler_reference(root, output, reference_text, chosen)
                except (ValueError, OSError, struct.error, KeyError) as error:
                    comparisons.append({'baseline': str(baseline), 'matched': False, 'reason': str(error)})
                    print('Baseline comparison failed: ' + str(error))
                    continue
                if compilers:
                    print('Compiler references: ' + ', '.join(sorted({
                        c['compiler'] if c['compiler'] == c['reference_compiler']
                        else c['compiler'] + ' -> ' + c['reference_compiler'] for c in compilers
                    })))
                actual_text = stamp + '\n' + ''.join(baseline_sections) + end_stamp + '\n'
                # Linux baselines, and outputs that opt in, store the checkout as a placeholder.
                if linux_baseline or output.get('checkout_placeholder', False):
                    checkout = root.as_posix()
                    actual_text = actual_text.replace(checkout + '/', '<checkout>/')
                    if root.drive:
                        # M68 guest output can omit the Windows drive prefix.
                        actual_text = actual_text.replace(checkout[len(root.drive):] + '/', '<checkout>/')
                whitespace = output.get('whitespace', 'exact')
                ignore_lines = output.get('ignore_lines', [])
                normalization = dict(runtime_fields=True, ignore_blank_lines=output.get('ignore_blank_lines', False))
                expected = normalize(reference_text, whitespace, ignore_lines, **normalization)
                actual = normalize(actual_text, whitespace, ignore_lines, **normalization)
                actual, tolerated = comparison_actual(expected, actual, allow_type_variants=not bool(compilers))
                if tolerated:
                    print('Accepted %d compiler-dependent numeric lines in %s' % (tolerated, output['path']))
                diff = list(difflib.unified_diff(expected, actual, fromfile=str(baseline), tofile=str(destination), lineterm=''))
                comparisons.append({'baseline': str(baseline), 'matched': not diff, 'diff_lines': len(diff), 'tolerated_numeric_lines': tolerated,
                                    **({'compilers': compilers} if compilers else {})})
                if diff:
                    atomic_write(Path(str(destination) + '.diff'), '\n'.join(diff) + '\n')
                    print('\n'.join(diff[:args.diff_lines]))
                    if len(diff) > args.diff_lines: print('Full difference: ' + str(destination) + '.diff')
                else:
                    unlink_if_exists(Path(str(destination) + '.diff'))
    counts = {status: sum(r['status'] == status for r in results) for status in ['passed', 'failed', 'skipped', 'cancelled']}
    report = {'profile': variant, 'mode': args.mode, 'jobs': args.jobs,
              'seconds': round(time.monotonic() - started, 3), 'counts': counts,
              'comparisons': comparisons, 'results': [{k: v for k, v in r.items() if k not in ('stdout', 'stderr')} for r in results]}
    report_path = output_root / profile.get('report', 'runall_results.json')
    atomic_write(report_path, json.dumps(report, indent=2) + '\n')
    print('%s: %d passed, %d failed, %d skipped; %.2fs; %s' %
          (variant, counts['passed'], counts['failed'], counts['skipped'], report['seconds'], report_path))
    return int(bool(counts['failed'] or counts['cancelled'] or any(not c['matched'] for c in comparisons)))


if __name__ == '__main__':
    sys.exit(main())
