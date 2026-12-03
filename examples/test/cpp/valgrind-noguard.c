/* valgrind-noguard.c Copyright (C) 2026 Qore Technologies, s.r.o.

   valgrind-noguard <command> [args...]

   Runs a command with madvise(MADV_GUARD_INSTALL) failing with EINVAL (a seccomp filter); all other system calls are
   unaffected.  glibc 2.42 and later install the guard pages of thread stacks with MADV_GUARD_INSTALL on Linux 6.13 and
   later, which valgrind (up to at least 3.26.0) does not track: its records of the thread stacks then overlap, and
   memcheck can report invalid accesses in frame #0 of a function with a large frame, just below a page boundary
   (https://bugs.kde.org/show_bug.cgi?id=514297).  When the call fails, glibc falls back to mprotect(PROT_NONE) guard
   pages, which valgrind tracks.  See "Running Tests Under valgrind" in CLAUDE.md.

   Build: cc -O2 -o build/valgrind-noguard test/cpp/valgrind-noguard.c
   Use:   build/valgrind-noguard valgrind qore -b ...

   Linux only.  Exit status: that of the command, 127 if it cannot be run, 2 for a usage or set-up error.
*/

#include <errno.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef MADV_GUARD_INSTALL
#define MADV_GUARD_INSTALL 102
#endif

/* the audit architecture of the system calls of this build: the filter allows every call of another architecture */
#if defined(__x86_64__)
#define NOGUARD_AUDIT_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define NOGUARD_AUDIT_ARCH AUDIT_ARCH_AARCH64
#else
#error "valgrind-noguard: unsupported architecture"
#endif

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: valgrind-noguard <command> [args...]\n");
        return 2;
    }
    struct sock_filter filter[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, NOGUARD_AUDIT_ARCH, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_madvise, 0, 3),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[2])),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, MADV_GUARD_INSTALL, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (EINVAL & SECCOMP_RET_DATA)),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog prog = {(unsigned short)(sizeof(filter) / sizeof(filter[0])), filter};
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog)) {
        perror("valgrind-noguard: seccomp");
        return 2;
    }
    execvp(argv[1], argv + 1);
    perror("valgrind-noguard: execvp");
    return 127;
}
