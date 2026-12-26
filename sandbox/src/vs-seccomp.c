/* The sandbox's seccomp filter (vs-seccomp.h) */
#define _GNU_SOURCE
#include "vs-seccomp.h"

#include <errno.h>
#include <linux/audit.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#if defined(__aarch64__)
#define NATIVE_ARCH    AUDIT_ARCH_AARCH64
#define COMPAT_ARCH    AUDIT_ARCH_ARM
#define COMPAT_SOCKET  281            /* arch/arm/tools/syscall.tbl; socketcall (102) is OABI's only */
#define NR_MASK        0xffffffffu
#elif defined(__x86_64__)
#define NATIVE_ARCH    AUDIT_ARCH_X86_64
#define COMPAT_ARCH    AUDIT_ARCH_I386
#define COMPAT_SOCKET  359            /* i386's socketcall hides its domain from a filter: x86 builds are the tests' */
#define NR_MASK        (~0x40000000u) /* x32's calls are x86_64's with this bit */
#else
#error "vs-seccomp: the socket() calls of this architecture are not known"
#endif

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "vs-seccomp: reads the low half of socket()'s first argument as a little-endian one"
#endif

#define LD(off)            BPF_STMT (BPF_LD | BPF_W | BPF_ABS, (off))
#define JEQ(k, jt, jf)     BPF_JUMP (BPF_JMP | BPF_JEQ | BPF_K, (k), (jt), (jf))
#define RET(k)             BPF_STMT (BPF_RET | BPF_K, (k))

static struct sock_filter program[] = {
  /* 0 */ LD (offsetof (struct seccomp_data, arch)),
  /* 1 */ JEQ (NATIVE_ARCH, 0, 3),                         /* 2, or 5 */
  /* 2 */ LD (offsetof (struct seccomp_data, nr)),
  /* 3 */ BPF_STMT (BPF_ALU | BPF_AND | BPF_K, NR_MASK),
  /* 4 */ JEQ (__NR_socket, 3, 5),                         /* 8, or 10 */
  /* 5 */ JEQ (COMPAT_ARCH, 0, 4),                         /* 6, or 10 */
  /* 6 */ LD (offsetof (struct seccomp_data, nr)),
  /* 7 */ JEQ (COMPAT_SOCKET, 0, 2),                       /* 8, or 10 */
  /* 8 */ LD (offsetof (struct seccomp_data, args[0])),    /* the domain, an int: the argument's low half */
  /* 9 */ JEQ (0, 1, 0),                                   /* 11, or 10: k is the domain */
  /* 10 */ RET (SECCOMP_RET_ALLOW),
  /* 11 */ RET (SECCOMP_RET_ERRNO),                        /* | the error */
};

const struct sock_filter *
vs_seccomp_program (int domain, int error, gsize *n)
{
  program[9].k = (guint32) domain;
  program[11].k = SECCOMP_RET_ERRNO | ((guint32) error & SECCOMP_RET_DATA);
  *n = G_N_ELEMENTS (program);
  return program;
}

int
vs_seccomp_memfd (void)
{
  gsize n;
  const struct sock_filter *p = vs_seccomp_program (AF_NFC, EAFNOSUPPORT, &n);
  int fd = memfd_create ("seccomp", MFD_CLOEXEC);
  if (fd < 0)
    return -1;
  gsize len = n * sizeof *p;
  if (write (fd, p, len) != (ssize_t) len || lseek (fd, 0, SEEK_SET) < 0) {
    int e = errno;
    close (fd);
    errno = e ? e : EIO;
    return -1;
  }
  return fd;
}
