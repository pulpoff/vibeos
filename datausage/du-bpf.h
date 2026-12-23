/* Data usage's counters in the kernel (du-bpf.c): three small eBPF programs on a control group (the root one, so
 * every socket on the system), as Android's netd counts its apps' traffic.
 *
 *  - When a process opens an internet socket (cgroup/sock_create), the socket's cookie is written down with the
 *    process's id (its thread group's, the "pid" ps shows), and the first socket a process opens is announced to the
 *    daemon on a ring buffer: the process is then looked at while it is still there.
 *  - Each packet a socket sends or receives (cgroup_skb egress, ingress) adds its length to a counter for the
 *    socket's control group, the process that opened the socket (0 if it is not known: a socket opened before the
 *    daemon started, or accepted from a listening one) and the interface, unless it is on the loopback or in another
 *    network namespace (a container's apps, counted on the host's side as forwarded traffic; a sandbox without the
 *    network has only its own loopback).
 *
 * Packets the phone forwards (a hotspot's devices, Android's container) pass no socket and are not counted here.
 * Nothing is dropped or changed: the programs let every packet through.
 *
 * The programs are hand-assembled (as systemd's IP accounting is), so there is nothing to compile for BPF and no
 * library or kernel type information (BTF) to need: the kernel needs BPF_SYSCALL, CGROUP_BPF and SOCK_CGROUP_DATA.
 * They are attached with BPF links, which the kernel detaches once the daemon is gone (a crash included). The
 * counters and the sockets' owners are pinned in the BPF file system, so a restart of the daemon (an upgrade) loses
 * neither what was counted meanwhile nor who owns the sockets open then. */
#pragma once

#include <glib.h>

typedef struct _DuBpf DuBpf;

typedef struct {
  guint64 cgroup;           /* the socket's control group (v2) id: its directory's inode number */
  guint32 pid;              /* the process that opened the socket, 0 if not known */
  guint32 ifindex;          /* the interface, in the init network namespace */
  guint64 rx_bytes, rx_packets, tx_bytes, tx_packets;
} DuBpfCount;

/* a process that opened its first internet socket since the daemon started (DuBpfNewProcess gets its pid) */
typedef void (*DuBpfNewProcess) (guint32 pid, gpointer data);

typedef enum {
  DU_BPF_DEFAULT  = 0,
  DU_BPF_LOOPBACK = 1 << 0,     /* the loopback counted too: for the tests, in a network namespace of their own */
} DuBpfFlags;

/* loads the programs, attaches them to the control group @cgroup_dir ("/sys/fs/cgroup" for every socket) and pins
 * the maps under @pin_dir (a directory in the BPF file system, made if need be). NULL and @error when the kernel
 * refuses (the verifier's log is in the message) */
DuBpf   *du_bpf_new   (const char *cgroup_dir, const char *pin_dir, DuBpfFlags flags, DuBpfNewProcess new_process,
                       gpointer data, GError **error);
/* detaches the programs; the pinned maps stay (with what was counted since the last drain) */
void     du_bpf_free  (DuBpf *bpf);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (DuBpf, du_bpf_free)
/* the counters since the last drain (DuBpfCount), each taken out of the kernel's table as it is read */
GArray  *du_bpf_drain (DuBpf *bpf);
/* the new processes announced so far, handed to the callback now (the ring buffer's own wake-up does this) */
void     du_bpf_poll  (DuBpf *bpf);
/* takes the pins away (the daemon's --unpin, a package's removal) */
gboolean du_bpf_unpin (const char *pin_dir, GError **error);
