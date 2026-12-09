"""Exercise real clone syscalls through the nested release emulators.

Run after tools/build-nested-emulators.py in the sibling rvos checkout.
Each Linux guest must reject clone(), and a 68000-hosted emulator must
return ENOSYS for clone3() so pthread_create can fail without a fork.
Stack setup's mprotect must succeed without unknown-syscall diagnostics.
"""
import importlib.util
import os
from pathlib import Path
import platform
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
WORKSPACE = ROOT.parent
NAMES = ('armos', 'rvos', 'sparcos', 'm68', 'x64os', 'x32os')
SOURCE = r'''
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
static void *worker(void *unused) { (void)unused; _exit(9); }
int main(int argc, char **argv) {
    (void)argv;
    errno = 0;
    if (syscall(SYS_clone, 0, 0, 0, 0, 0) != -1 || errno != EACCES) {
        fprintf(stderr, "clone errno %d, expected %d\n", errno, EACCES);
        return 1;
    }
    void *page = mmap(0, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED || mprotect(page, 4096, PROT_READ | PROT_WRITE) != 0) {
        perror("mprotect");
        return 4;
    }
    *(volatile char *)page = 42;
    if (munmap(page, 4096) != 0) return 5;
    if (argc > 1) {
#ifdef SYS_clone3
        if (argc > 2) {
            uint64_t spawn_args[11] = { 0 };
            spawn_args[4] = SIGCHLD;
            long child = syscall(SYS_clone3, spawn_args, sizeof(spawn_args));
            if (child == 0) _exit(7);
            int status = 0;
            if (child < 0 || waitpid(child, &status, 0) != child ||
                !WIFEXITED(status) || WEXITSTATUS(status) != 7) return 6;
            puts("clone checks passed");
            return 0;
        }
        /* Include CLONE_THREAD; other bits make byte-swapped traces obvious. */
        uint64_t args[11] = { UINT64_C(0x1122334455677788) };
        errno = 0;
        if (syscall(SYS_clone3, args, sizeof(args)) != -1 || errno != ENOSYS) {
            fprintf(stderr, "clone3 errno %d, expected %d\n", errno, ENOSYS);
            return 2;
        }
#endif
        pthread_t thread;
        int error = pthread_create(&thread, 0, worker, 0);
        /* Some libcs stop at clone3's ENOSYS instead of trying clone. */
        if (error != EACCES && error != ENOSYS) {
            fprintf(stderr, "pthread_create returned %d, expected EACCES or ENOSYS\n", error);
            return 3;
        }
    }
    puts("clone checks passed");
    return 0;
}
'''


def repo(name):
    return WORKSPACE / ('x64os' if name == 'x32os' else name)


class NestedCloneTests(unittest.TestCase):
    def compiler(self, inner):
        builder_path = WORKSPACE / 'rvos/tools/build-nested-emulators.py'
        if not builder_path.is_file():
            self.skipTest('The sibling rvos nested builder is required')
        spec = importlib.util.spec_from_file_location('clone_builder', builder_path)
        builder = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(builder)
        # The builder also accepts NESTED_<ISA>_CXX for custom installations.
        if platform.system() == 'Linux' and not os.environ.get('NESTED_' + inner.upper() + '_CXX'):
            targets = {'armos': 'aarch64', 'rvos': 'riscv64', 'x64os': 'x86_64', 'x32os': 'i686'}
            if inner in targets:
                target = targets[inner] + '-buildroot-linux-gnu'
                candidate = repo(inner) / 'toolchains' / (target + '-linux') / 'bin' / (target + '-g++')
            else:
                candidate = repo(inner) / 'gcc-14.3.0/bin/sparc-linux-g++'
            if candidate.is_file():
                return str(candidate)[:-3] + 'gcc'
        try:
            return builder.compiler(WORKSPACE, inner)[:-3] + 'gcc'
        except FileNotFoundError as error:
            self.skipTest(str(error))

    def probe(self, inner, fallback, spawn=False):
        compiler = self.compiler(inner)
        outers = (None,) if spawn else (None,) + NAMES
        with tempfile.TemporaryDirectory(prefix='nested-clone-') as directory:
            work = Path(directory)
            binary = work / 'probe'
            built = subprocess.run([compiler, '-static', '-pthread', '-O2', '-x', 'c', '-', '-o', str(binary)],
                                   input=SOURCE, text=True, capture_output=True, timeout=120)
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
            for outer in outers:
                with self.subTest(inner=inner, outer=outer or 'native'):
                    if outer:
                        host = repo(outer) / outer
                        guest = repo(outer) / ('x32bin' if outer == 'x32os' else 'bin') / inner
                        command = [str(host), '-h:200', str(guest), '-h:100']
                    else:
                        host = repo(inner) / inner
                        guest = host
                        command = [str(host)]
                    if not host.is_file() or not guest.is_file():
                        self.skipTest('Build native and nested emulators first: ' + str(guest))
                    if fallback:
                        command.append('-t')
                    command.append(str(binary))
                    if fallback:
                        command.append('fallback')
                    if spawn:
                        command.extend(['fallback', 'spawn'])
                    result = subprocess.run(command, cwd=work, text=True, capture_output=True, timeout=180)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertEqual(result.stdout, 'clone checks passed\n')
                    self.assertEqual(result.stderr, '')
                    # SPARC's installed uClibc headers have no clone3 syscall;
                    # x32 intentionally returns ENOSYS before decoding flags.
                    if fallback and inner not in ('sparcos', 'x32os'):
                        trace = (work / (inner + '.log')).read_text()
                        self.assertIn('SYS_clone3, flags 0x1122334455677788', trace)


def make_test(inner, fallback):
    def test(self):
        self.probe(inner, fallback)
    return test


for _inner in ('armos', 'rvos', 'sparcos', 'x64os', 'x32os'):
    for _fallback in (False, True):
        setattr(NestedCloneTests, 'test_' + _inner + ('_thread_fallback' if _fallback else '_clone_mapping'),
                make_test(_inner, _fallback))

for _inner in ('armos', 'rvos', 'x64os'):
    def _spawn_test(self, inner=_inner):
        self.probe(inner, False, spawn=True)
    setattr(NestedCloneTests, 'test_' + _inner + '_process_spawn', _spawn_test)


if __name__ == '__main__':
    unittest.main()
