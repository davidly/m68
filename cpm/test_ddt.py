"""Exercise the shipped DDT.68K in a real, deterministic debugging session.

Run: python3 cpm/test_ddt.py
Use --output-dir DIR to retain the command script, transcript, and m68 trace.
No CP/M compiler is needed: the tiny absolute program is generated below.
Commands follow section 8 of CPM-68K_Programmers_Guide_Jun83.pdf.
"""
import argparse
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
COMMANDS = [
    'eDDTPROBE.68K', 'l8000,8027', 'x', 'g8000,8006',
    'dw8006,800b', 'dl8040,8047', 't', 'dl8040,8047',
    'xd0', 'a', 't2', 'dl8040,8047', 'u4',
    'g8014,8016', 'dw8016,8019', 't',
    'sl8044', '12345678', '.', 'dl8040,8047', 'g', '\x03',
]
SUMMARY = [
    'DDT: load and disassembly passed',
    'DDT: two breakpoints and instruction restoration passed',
    'DDT: stepping, subroutine return, and register preservation passed',
    'DDT: memory display and modification passed',
    'DDT: illegal-instruction and trace traps passed',
]


def program_image():
    # Address  Instruction                     Expected effect
    # 8000     moveq #1,d0                      D0 = 1
    # 8002     moveq #2,d1                      D1 = 2
    # 8004     add.l d1,d0                     D0 = 3
    # 8006     move.l d0,$8040                 first breakpoint, then store 3
    # 800C     addq.l #1,d0                    DDT changes D0 to A first: B
    # 800E     move.l d0,$8044                 store B
    # 8014     bsr.s $8020                     exercise the user stack
    # 8016     nop                             second breakpoint, restored
    # 8018     illegal                         genuine exception, not a breakpoint
    # 801A     moveq #0,d0; trap #2            unused normal-exit path
    # 8020     addq.l #2,d0                    D0 = D, or F on the second call
    # 8022     ori #$1f,ccr                    test all five saved condition flags
    # 8026     rts                             restore the user stack
    code = bytes.fromhex('7001 7202 d081 23c0 00008040 5280 23c0 00008044 '
                         '610a 4e71 4afc 7000 4e42 4e71 5480 003c 001f 4e75')
    code += bytes.fromhex('4e71') * ((0x40 - len(code)) // 2)
    header = struct.pack('>H6IH', 0x601a, len(code), 8, 0, 0, 0, 0x8000, 1)
    return header + code + bytes(8)


def windows_split(command):
    import ctypes
    from ctypes import wintypes
    split = ctypes.windll.shell32.CommandLineToArgvW
    split.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(ctypes.c_int)]
    split.restype = ctypes.POINTER(wintypes.LPWSTR)
    free = ctypes.windll.kernel32.LocalFree
    free.argtypes = [ctypes.c_void_p]
    free.restype = ctypes.c_void_p
    count = ctypes.c_int()
    argv = split(command, ctypes.byref(count))
    if not argv:
        raise OSError('Cannot parse the inherited emulator command')
    try:
        return [argv[i] for i in range(count.value)]
    finally:
        free(argv)


def emulator_command(executable=None, arguments=()):
    if executable:
        command = [executable, *arguments]
    elif os.environ.get('M68_DDT_COMMAND'):
        command = json.loads(os.environ['M68_DDT_COMMAND'])
        if not isinstance(command, list) or not command or not all(isinstance(x, str) for x in command):
            raise ValueError('M68_DDT_COMMAND must be a JSON array of command arguments')
    else:
        inherited = os.environ.get('_m68runcmd') or os.environ.get('_M68runcmd')
        command = (windows_split(inherited) if os.name == 'nt' else shlex.split(inherited)) if inherited else [
            str(ROOT.parent / ('m68.exe' if os.name == 'nt' else 'm68'))]
    # The session runs in a private directory. Resolve the legacy scripts'
    # relative paths against cpm, including any nested emulator executable.
    resolved = []
    for i, argument in enumerate(command):
        candidate = ROOT / argument
        if not argument.startswith('-') and candidate.exists():
            argument = str(candidate.resolve())
        elif i == 0 and shutil.which(argument):
            argument = str(Path(shutil.which(argument)).resolve())
        resolved.append(argument)
    return resolved


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def validate_session(stdout, trace, exit_code, stderr=''):
    text = re.sub(r'\x1b\[[0-?]*[ -/]*[@-~]', '', stdout.replace('\r', ''))
    # m68's CP/M console returns status 1 for a first-column Ctrl-C reset.
    # This is a deliberate debugger exit, not a guest test failure.
    require(exit_code == 1, 'DDT did not finish with the expected Ctrl-C reset')
    require(not stderr, 'DDT wrote unexpected stderr: ' + stderr)
    require('DDT-68K' in text, 'DDT did not start')
    require(re.search(r'text\s+base\s*=\s*00008000.*data\s+base\s*=\s*00008040', text),
            'BDOS 59 did not load the expected program layout')
    for address, instruction in [('8000', r'moveq\.l\s+#\$1,D0'),
                                 ('8004', r'add\.l\s+D1,D0'),
                                 ('8014', r'bsr\s+\$8020'), ('8026', r'rts')]:
        require(re.search(r'0000' + address + r'\s+' + instruction, text),
                'Incorrect disassembly at ' + address)
    expected_commands = [c for c in COMMANDS if c not in ('a', '12345678', '.', '\x03')]
    require(re.findall(r'^-([^\n]+)\n', text, re.M) == expected_commands,
            'DDT did not consume the complete command session')
    pattern = (r'PC=([0-9A-F]{8}) USP=([0-9A-F]{8}) SSP=([0-9A-F]{8}) ST=([0-9A-F]{4})[^\n]*\n'
               r'D\s+((?:[0-9A-F]{8}\s+){7}[0-9A-F]{8})\n'
               r'A\s+((?:[0-9A-F]{8}\s+){7}[0-9A-F]{8})')
    states = re.findall(pattern, text)
    expected = [(0x8000, 0, 0, 0), (0x8006, 3, 2, 0), (0x800C, 3, 2, 0),
                (0x800E, 11, 2, 0), (0x8014, 11, 2, 0), (0x8016, 13, 2, 0x1f),
                (0x8016, 15, 2, 0x1f), (0x8018, 15, 2, 0x1f)]
    require(len(states) == len(expected), 'Incorrect number of breakpoint/trace states')
    usp, ssp = states[0][1:3]
    require(int(usp, 16) > 0 and int(ssp, 16) > 0, 'Invalid initial stack pointers')
    for state, (pc, d0, d1, expected_sr) in zip(states, expected):
        actual_pc, actual_usp, actual_ssp, sr, data, addresses = state
        require(int(actual_pc, 16) == pc, 'Incorrect PC after breakpoint/step: ' + actual_pc)
        require([int(v, 16) for v in data.split()] == [d0, d1, 0, 0, 0, 0, 0, 0],
                'Incorrect data registers at PC ' + actual_pc)
        require(actual_usp == usp and actual_ssp == ssp and int(sr, 16) == expected_sr,
                'Exception return did not restore stacks/status at PC ' + actual_pc)
        require([int(v, 16) for v in addresses.split()] == [0] * 7 + [int(usp, 16)],
                'Address registers were not preserved at PC ' + actual_pc)
    require(re.search(r'^00008006\s+23C0\s+0000\s+8040', text, re.M),
            'First breakpoint instruction was not restored')
    require(re.search(r'^00008016\s+4E71\s+4AFC', text, re.M),
            'Second breakpoint instruction was not restored')
    memory = re.findall(r'^00008040\s+([0-9A-F]{8})\s+([0-9A-F]{8})', text, re.M)
    require(memory == [('00000000', '00000000'), ('00000003', '00000000'),
                       ('00000003', '0000000B'), ('00000003', '12345678')],
            'Memory display/store/patch results were incorrect')
    require(text.count('Illegal Instruction at 00008018') == 1,
            'The genuine illegal instruction did not reach DDT\'s exception handler')
    require(trace.count('invoked trap 4 == illegal instruction') == 3,
            'Expected illegal-instruction traps for two breakpoints and one real fault')
    require(trace.count('invoked trap 9 == trace') >= 8, 'Single stepping did not use the trace exception')
    require('Unknown Command' not in text and 'no trap handler' not in text,
            'DDT reported a command or exception failure')


def run_session(command, work, timeout=120):
    work = Path(work)
    work.mkdir(parents=True, exist_ok=True)
    for name in ('DDT.68K', 'DDT68000.68K'):
        shutil.copy2(ROOT / name, work / name)
    (work / 'DDTPROBE.68K').write_bytes(program_image())
    script = ('\r'.join(COMMANDS) + '\r').encode('ascii')
    (work / 'session.input').write_bytes(script)
    try:
        result = subprocess.run([*command, '-t', 'DDT.68K'], cwd=work,
                                input=script, capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired as error:
        (work / 'session.stdout').write_bytes(error.stdout or b'')
        (work / 'session.stderr').write_bytes(error.stderr or b'')
        raise
    stdout = result.stdout.decode('ascii', errors='replace')
    stderr = result.stderr.decode('ascii', errors='replace')
    (work / 'session.stdout').write_text(stdout)
    (work / 'session.stderr').write_text(stderr)
    trace = (work / 'm68.log').read_text(errors='replace')
    validate_session(stdout, trace, result.returncode, stderr)
    return stdout, trace, result.returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--emulator', help='Override the native/outer emulator executable')
    parser.add_argument('--emulator-arg', action='append', default=[])
    parser.add_argument('--output-dir', type=Path, help='Retain the input, output, and emulator trace')
    parser.add_argument('--timeout', type=float, default=120)
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error('timeout must be positive')
    try:
        command = emulator_command(args.emulator, args.emulator_arg)
        if args.output_dir:
            run_session(command, args.output_dir, args.timeout)
        else:
            with tempfile.TemporaryDirectory(prefix='m68-ddt-') as directory:
                run_session(command, directory, args.timeout)
    except (AssertionError, OSError, ValueError, subprocess.SubprocessError) as error:
        print('DDT session failed: ' + str(error), file=sys.stderr)
        return 1
    print('\n'.join(SUMMARY))
    return 0


if __name__ == '__main__':
    sys.exit(main())
