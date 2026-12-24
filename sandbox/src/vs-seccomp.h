/* The sandbox's seccomp filter, bubblewrap's --seccomp: socket(AF_NFC) fails with EAFNOSUPPORT, as on a kernel
 * without NFC, and every other call is allowed. The phone's NFC is neard's on the system bus, which a sandbox never
 * has (vs-bwrap.h); this keeps the kernel's own NFC sockets (LLCP to a phone held to it, raw frames) out of reach of an
 * app that has the network, and so the host's network namespace, too. Both the native calls and, on arm64, the 32-bit
 * ones are filtered (their EABI has socket() alone, no socketcall). */
#pragma once

#include <glib.h>
#include <linux/filter.h>

G_BEGIN_DECLS

/* the program: socket(@domain, ...) fails with @error, nothing else is touched (the sandbox's: AF_NFC, EAFNOSUPPORT;
 * the tests try others); @n gets its length in instructions. Static: not to be freed, and only one at a time */
const struct sock_filter *vs_seccomp_program (int domain, int error, gsize *n);
/* a memfd with the sandbox's program, at its start, for bubblewrap's --seccomp; -1 (errno set) when one cannot be made */
int                       vs_seccomp_memfd   (void);

G_END_DECLS
