/* ptprof.c - where the tank's frame time goes, on the device.
 *
 * LD_PRELOAD it (built for the device by rt/build.sh tools): every millisecond
 * of CPU a thread burns, its program counter is taken (SIGPROF from
 * ITIMER_PROF). At exit they are written to PTPROF_OUT (/tmp/ptprof.txt) with
 * the executable's load address, for rt/tools/ptsym.py to name against the
 * unstripped build, each with the address it was called from. The main thread's are kept; the LLM's and the sound's are
 * counted apart. PTPROF_MS is the sample's period (default 1).
 */
#define _GNU_SOURCE

#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <ucontext.h>
#include <unistd.h>

#define MAX 2000000

static volatile unsigned long pcs[MAX];
static volatile unsigned n, other;
static long main_tid;

static void handler(int sig, siginfo_t *info, void *uc) {
    (void)sig; (void)info;
    ucontext_t *u = uc;
#if defined(__arm__)
    unsigned long pc = u->uc_mcontext.arm_pc, lr = u->uc_mcontext.arm_lr;
    pc -= pc & 1 ? 2 : 4;                 /* the instruction that was interrupted, not the next one */
#elif defined(__aarch64__)
    unsigned long pc = u->uc_mcontext.pc - 4, lr = u->uc_mcontext.regs[30];
#elif defined(__x86_64__)
    unsigned long pc = u->uc_mcontext.gregs[REG_RIP], lr = 0;
#else
    unsigned long pc = 0, lr = 0;
#endif
    if (syscall(SYS_gettid) != main_tid) { other++; return; }
    unsigned i = n;
    if (i < MAX) { pcs[i] = pc; n = i + 1; }
}

/* ---- the copies: memcpy by way of the PLT is counted by who called it (only there is the caller's address
   sound on ARM: a compiler keeps its leaf and near-leaf functions' link register as a general one). Large ones
   (a frame is 1.8 MB) are listed in the dump, the rest counted by size. */
static void *(*real_memcpy)(void *, const void *, size_t);
static volatile int in_dlsym;
struct big_copy { unsigned long caller, calls, bytes; };
static struct big_copy big_copies[96];
static unsigned long small_copies[2];   /* 256 B..4 KB, 4 KB..64 KB: calls */

void *memcpy(void *dst, const void *src, size_t n) {
    if (!real_memcpy) {
        if (in_dlsym) {                      /* dlsym itself copies: the plain way, no recursion */
            unsigned char *d = dst; const unsigned char *s = src;
            while (n--) *d++ = *s++;
            return dst;
        }
        in_dlsym = 1;
        real_memcpy = (void *(*)(void *, const void *, size_t))dlsym(RTLD_NEXT, "memcpy");
        in_dlsym = 0;
        if (!real_memcpy) _exit(127);
    }
    void *r = real_memcpy(dst, src, n);
    if (syscall(SYS_gettid) == main_tid) {
        if (n >= 256) small_copies[n < 4096 ? 0 : 1]++;
        if (n >= 4096) {
            unsigned long caller = (unsigned long)__builtin_return_address(0);
            for (unsigned i = 0; i < sizeof big_copies / sizeof big_copies[0]; i++) {
                if (big_copies[i].caller == caller || !big_copies[i].caller) {
                    big_copies[i].caller = caller ? caller : 1;
                    big_copies[i].calls++; big_copies[i].bytes += n;
                    break;
                }
            }
        }
    }
    return r;
}

static void dump(void) {
    const char *path = getenv("PTPROF_OUT");
    FILE *f = fopen(path ? path : "/tmp/ptprof.txt", "w");
    if (!f) return;
    unsigned long base = 0;
    char exe[600]; ssize_t l = readlink("/proc/self/exe", exe, sizeof exe - 1);
    FILE *m = fopen("/proc/self/maps", "r");
    if (m && l > 0) {
        exe[l] = 0;
        char line[1024];
        while (fgets(line, sizeof line, m)) if (strstr(line, exe)) { base = strtoul(line, NULL, 16); break; }
    }
    if (m) fclose(m);
    fprintf(f, "base %lx main %u other %u\n", base, n, other);
    for (unsigned i = 0; i < n; i++) fprintf(f, "%lx\n", pcs[i]);
    for (unsigned i = 0; i < sizeof big_copies / sizeof big_copies[0]; i++)
        if (big_copies[i].calls) fprintf(f, "copy %lx %lu %lu\n", big_copies[i].caller, big_copies[i].calls, big_copies[i].bytes);
    fprintf(f, "copies %lu %lu\n", small_copies[0], small_copies[1]);
    fclose(f);
    struct itimerval off; memset(&off, 0, sizeof off);
    setitimer(ITIMER_PROF, &off, NULL);       /* no signal after the handlers are gone */
}

__attribute__((constructor)) static void start(void) {
    main_tid = syscall(SYS_gettid);
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = handler; sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGPROF, &sa, NULL);
    long ms = getenv("PTPROF_MS") ? atol(getenv("PTPROF_MS")) : 1;
    struct itimerval it = { { 0, ms * 1000 }, { 0, ms * 1000 } };
    setitimer(ITIMER_PROF, &it, NULL);
    atexit(dump);
}
