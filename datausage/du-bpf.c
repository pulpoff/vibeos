/* Data usage's counters in the kernel: see du-bpf.h. */
#include "du-bpf.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <linux/bpf.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef SO_NETNS_COOKIE
#define SO_NETNS_COOKIE 71
#endif

/* the tables' sizes: counters for that many (control group, process, interface) at once between two drains, owners
 * for that many open sockets (the oldest forgotten first), that many processes announced */
#define COUNTERS_MAX 4096
#define OWNERS_MAX   8192
#define SEEN_MAX     2048
#define RING_BYTES   (16 * 1024)
#define LOG_BYTES    (256 * 1024)

/* ---- the instructions (the kernel's own macros, include/linux/filter.h, are not in its uapi) ---- */

#define INSN(c, d, s, o, i) ((struct bpf_insn) { .code = (c), .dst_reg = (d), .src_reg = (s), .off = (o), .imm = (i) })
#define MOV64_REG(d, s)      INSN (BPF_ALU64 | BPF_MOV | BPF_X, d, s, 0, 0)
#define MOV64_IMM(d, i)      INSN (BPF_ALU64 | BPF_MOV | BPF_K, d, 0, 0, i)
#define ADD64_IMM(d, i)      INSN (BPF_ALU64 | BPF_ADD | BPF_K, d, 0, 0, i)
#define RSH64_IMM(d, i)      INSN (BPF_ALU64 | BPF_RSH | BPF_K, d, 0, 0, i)
#define LDX_W(d, s, o)       INSN (BPF_LDX | BPF_W | BPF_MEM, d, s, o, 0)
#define STX_W(d, s, o)       INSN (BPF_STX | BPF_W | BPF_MEM, d, s, o, 0)
#define STX_DW(d, s, o)      INSN (BPF_STX | BPF_DW | BPF_MEM, d, s, o, 0)
#define ST_W(d, o, i)        INSN (BPF_ST | BPF_W | BPF_MEM, d, 0, o, i)
#define ST_DW(d, o, i)       INSN (BPF_ST | BPF_DW | BPF_MEM, d, 0, o, i)
#define XADD_DW(d, s, o)     INSN (BPF_STX | BPF_DW | BPF_ATOMIC, d, s, o, BPF_ADD)
#define JEQ_IMM(d, i, o)     INSN (BPF_JMP | BPF_JEQ | BPF_K, d, 0, o, i)
#define JNE_IMM(d, i, o)     INSN (BPF_JMP | BPF_JNE | BPF_K, d, 0, o, i)
#define JNE_REG(d, s, o)     INSN (BPF_JMP | BPF_JNE | BPF_X, d, s, o, 0)
#define JA(o)                INSN (BPF_JMP | BPF_JA, 0, 0, o, 0)
#define CALL(f)              INSN (BPF_JMP | BPF_CALL, 0, 0, 0, f)
#define EXIT()               INSN (BPF_JMP | BPF_EXIT, 0, 0, 0, 0)
/* a 64-bit constant takes two instructions; a map's is its file descriptor */
#define LD_IMM64_LO(d, s, v) INSN (BPF_LD | BPF_DW | BPF_IMM, d, s, 0, (gint32) (guint32) (v))
#define LD_IMM64_HI(v)       INSN (0, 0, 0, 0, (gint32) (guint32) ((guint64) (v) >> 32))
#define LD_MAP(d, fd)        LD_IMM64_LO (d, BPF_PSEUDO_MAP_FD, fd), LD_IMM64_HI (0)
#define LD_U64(d, v)         LD_IMM64_LO (d, 0, v), LD_IMM64_HI (v)
/* a place a jump goes to (not an instruction: assemble () takes it out), and a jump's offset to it */
#define LABEL(n)             INSN (0xff, 0, 0, 0, n)
#define TO(n)                (0x7000 + (n))
enum { OUT, ADD };

enum { R0, R1, R2, R3, R4, R5, R6, R7, R8, R9, R10 };

typedef struct {
  guint64 cgroup;
  guint32 pid;
  guint32 ifindex;
} Key;

typedef struct {
  guint64 rx_bytes, rx_packets, tx_bytes, tx_packets;
} Value;

struct _DuBpf {
  int counters, owners, seen, ring;       /* the maps */
  int progs[3], links[3];
  int cgroup;
  void *consumer, *producer;              /* the ring buffer's pages */
  guint ring_watch;
  DuBpfNewProcess new_process;
  gpointer data;
};

static int
sys_bpf (int cmd, union bpf_attr *attr)
{
  return (int) syscall (__NR_bpf, cmd, attr, sizeof (*attr));
}

static gboolean
fail (GError **error, const char *what)
{
  int e = errno;
  g_set_error (error, G_IO_ERROR, g_io_error_from_errno (e), "%s: %s", what, g_strerror (e));
  return FALSE;
}

/* ---- the maps, pinned ---- */

typedef struct {
  const char *name;
  guint32 type, key, value, max, flags;
} MapSpec;

static const MapSpec COUNTERS = { "counters", BPF_MAP_TYPE_HASH, sizeof (Key), sizeof (Value), COUNTERS_MAX,
                                  BPF_F_NO_PREALLOC };
/* socket cookie -> pid */
static const MapSpec OWNERS = { "owners", BPF_MAP_TYPE_LRU_HASH, sizeof (guint64), sizeof (guint32), OWNERS_MAX, 0 };

static gboolean
map_matches (int fd, const MapSpec *spec)
{
  struct bpf_map_info info = { 0 };
  union bpf_attr attr = { 0 };
  attr.info.bpf_fd = (guint32) fd;
  attr.info.info_len = sizeof (info);
  attr.info.info = (guint64) (uintptr_t) &info;
  return sys_bpf (BPF_OBJ_GET_INFO_BY_FD, &attr) == 0 && info.type == spec->type && info.key_size == spec->key &&
         info.value_size == spec->value && info.max_entries == spec->max && info.map_flags == spec->flags;
}

static int
map_create (const MapSpec *spec)
{
  union bpf_attr attr = { 0 };
  attr.map_type = spec->type;
  attr.key_size = spec->key;
  attr.value_size = spec->value;
  attr.max_entries = spec->max;
  attr.map_flags = spec->flags;
  g_strlcpy (attr.map_name, spec->name, sizeof (attr.map_name));
  return sys_bpf (BPF_MAP_CREATE, &attr);
}

/* the map pinned at @dir/NAME if it is there and of this kind; else a new one, pinned there */
static int
map_pinned (const char *dir, const MapSpec *spec, GError **error)
{
  g_autofree char *path = g_build_filename (dir, spec->name, NULL);
  union bpf_attr attr = { 0 };
  attr.pathname = (guint64) (uintptr_t) path;
  int fd = sys_bpf (BPF_OBJ_GET, &attr);
  if (fd >= 0) {
    if (map_matches (fd, spec))
      return fd;
    g_message ("%s is of another kind: made again", path);
    close (fd);
    unlink (path);
  }
  fd = map_create (spec);
  if (fd < 0) {
    fail (error, spec->name);
    return -1;
  }
  memset (&attr, 0, sizeof (attr));
  attr.pathname = (guint64) (uintptr_t) path;
  attr.bpf_fd = (guint32) fd;
  if (sys_bpf (BPF_OBJ_PIN, &attr) < 0)
    g_warning ("%s not pinned: %s (what is counted is lost if the daemon stops before a drain)", path,
               g_strerror (errno));
  return fd;
}

/* ---- the programs ---- */

/* @insns with the labels taken out and the jumps to them given their offsets */
static GArray *
assemble (const struct bpf_insn *insns, guint n)
{
  int at[8];
  guint pos = 0;
  for (guint i = 0; i < n; i++) {
    if (insns[i].code == 0xff)
      at[insns[i].imm] = (int) pos;
    else
      pos++;
  }
  GArray *out = g_array_sized_new (FALSE, FALSE, sizeof (struct bpf_insn), pos);
  for (guint i = 0; i < n; i++) {
    struct bpf_insn in = insns[i];
    if (in.code == 0xff)
      continue;
    if (BPF_CLASS (in.code) == BPF_JMP && BPF_OP (in.code) != BPF_CALL && BPF_OP (in.code) != BPF_EXIT &&
        in.off >= TO (0))
      in.off = (gint16) (at[in.off - TO (0)] - (int) out->len - 1);
    g_array_append_val (out, in);
  }
  return out;
}

static int
prog_load (guint32 type, guint32 attach, const struct bpf_insn *source, guint n, const char *name, GError **error)
{
  g_autoptr (GArray) code = assemble (source, n);
  const struct bpf_insn *insns = (const struct bpf_insn *) code->data;
  n = code->len;
  /* the log only when the kernel refuses it (EACCES and EINVAL are the verifier's): a second try with the log on
   * says why */
  for (int verbose = 0;; verbose++) {
    g_autofree char *log = verbose ? g_malloc0 (LOG_BYTES) : NULL;
    union bpf_attr attr = { 0 };
    attr.prog_type = type;
    attr.expected_attach_type = attach;
    attr.insns = (guint64) (uintptr_t) insns;
    attr.insn_cnt = n;
    /* the licence is the project's, GPL-3.0-or-later, which the kernel takes as "GPL" (the programs call no
     * GPL-only helper either way) */
    attr.license = (guint64) (uintptr_t) "GPL";
    g_strlcpy (attr.prog_name, name, sizeof (attr.prog_name));
    if (log) {
      attr.log_level = 1;
      attr.log_buf = (guint64) (uintptr_t) log;
      attr.log_size = LOG_BYTES;
    }
    int fd = sys_bpf (BPF_PROG_LOAD, &attr);
    if (fd >= 0)
      return fd;
    int e = errno;
    if (!verbose && (e == EACCES || e == EINVAL))
      continue;
    g_set_error (error, G_IO_ERROR, g_io_error_from_errno (e), "program %s refused: %s%s%s", name, g_strerror (e),
                 log && *log ? "\n" : "", log ? log : "");
    return -1;
  }
}

/* cgroup/sock_create: the socket's owner, and the owner's first socket announced */
static int
sock_create_prog (DuBpf *b, GError **error)
{
  const struct bpf_insn insns[] = {
    MOV64_REG (R6, R1),
    CALL (BPF_FUNC_get_socket_cookie),        /* r1: the socket */
    STX_DW (R10, R0, -8),                     /* key: the cookie */
    CALL (BPF_FUNC_get_current_pid_tgid),
    RSH64_IMM (R0, 32),                       /* the thread group's id */
    MOV64_REG (R7, R0),
    STX_W (R10, R7, -16),                     /* value: the pid */
    LD_MAP (R1, b->owners),
    MOV64_REG (R2, R10), ADD64_IMM (R2, -8),
    MOV64_REG (R3, R10), ADD64_IMM (R3, -16),
    MOV64_IMM (R4, BPF_ANY),
    CALL (BPF_FUNC_map_update_elem),
    /* announced already? */
    STX_W (R10, R7, -20),
    LD_MAP (R1, b->seen),
    MOV64_REG (R2, R10), ADD64_IMM (R2, -20),
    CALL (BPF_FUNC_map_lookup_elem),
    JNE_IMM (R0, 0, TO (OUT)),
    ST_W (R10, -24, 1),
    LD_MAP (R1, b->seen),
    MOV64_REG (R2, R10), ADD64_IMM (R2, -20),
    MOV64_REG (R3, R10), ADD64_IMM (R3, -24),
    MOV64_IMM (R4, BPF_NOEXIST),
    CALL (BPF_FUNC_map_update_elem),
    JNE_IMM (R0, 0, TO (OUT)),               /* another thread of it was first */
    STX_W (R10, R7, -32),
    ST_W (R10, -28, 0),
    LD_MAP (R1, b->ring),
    MOV64_REG (R2, R10), ADD64_IMM (R2, -32),
    MOV64_IMM (R3, 8),
    MOV64_IMM (R4, 0),
    CALL (BPF_FUNC_ringbuf_output),
    LABEL (OUT),
    MOV64_IMM (R0, 1),
    EXIT (),
  };
  return prog_load (BPF_PROG_TYPE_CGROUP_SOCK, BPF_CGROUP_INET_SOCK_CREATE, insns, G_N_ELEMENTS (insns),
                    "du_sock_create", error);
}

/* cgroup_skb: a packet's length on its counter; @offset is the received half's or the sent half's */
static int
skb_prog (DuBpf *b, guint64 netns, gboolean egress, gboolean loopback, GError **error)
{
  const gint16 off = egress ? offsetof (Value, tx_bytes) : offsetof (Value, rx_bytes);
  const struct bpf_insn insns[] = {
    MOV64_REG (R6, R1),
    /* in the init network namespace only */
    CALL (BPF_FUNC_get_netns_cookie),         /* r1: the packet */
    LD_U64 (R1, netns),
    JNE_REG (R0, R1, TO (OUT)),
    LDX_W (R7, R6, offsetof (struct __sk_buff, ifindex)),
    JEQ_IMM (R7, loopback ? 0 : 1, TO (OUT)), /* the loopback (but in the tests) */
    /* the key: the control group, the owner, the interface */
    MOV64_REG (R1, R6),
    CALL (BPF_FUNC_skb_cgroup_id),
    STX_DW (R10, R0, -16),
    STX_W (R10, R7, -4),
    MOV64_REG (R1, R6),
    CALL (BPF_FUNC_get_socket_cookie),
    STX_DW (R10, R0, -24),
    LD_MAP (R1, b->owners),
    MOV64_REG (R2, R10), ADD64_IMM (R2, -24),
    CALL (BPF_FUNC_map_lookup_elem),
    MOV64_IMM (R1, 0),
    JEQ_IMM (R0, 0, 1),
    LDX_W (R1, R0, 0),
    STX_W (R10, R1, -8),
    /* its counter, made if need be */
    LD_MAP (R1, b->counters),
    MOV64_REG (R2, R10), ADD64_IMM (R2, -16),
    CALL (BPF_FUNC_map_lookup_elem),
    JNE_IMM (R0, 0, TO (ADD)),
    ST_DW (R10, -56, 0), ST_DW (R10, -48, 0), ST_DW (R10, -40, 0), ST_DW (R10, -32, 0),
    LD_MAP (R1, b->counters),
    MOV64_REG (R2, R10), ADD64_IMM (R2, -16),
    MOV64_REG (R3, R10), ADD64_IMM (R3, -56),
    MOV64_IMM (R4, BPF_NOEXIST),
    CALL (BPF_FUNC_map_update_elem),
    LD_MAP (R1, b->counters),
    MOV64_REG (R2, R10), ADD64_IMM (R2, -16),
    CALL (BPF_FUNC_map_lookup_elem),
    JEQ_IMM (R0, 0, TO (OUT)),               /* the table is full */
    LABEL (ADD),
    LDX_W (R1, R6, offsetof (struct __sk_buff, len)),
    XADD_DW (R0, R1, off),
    MOV64_IMM (R1, 1),
    XADD_DW (R0, R1, off + 8),
    LABEL (OUT),
    MOV64_IMM (R0, 1),
    EXIT (),
  };
  return prog_load (BPF_PROG_TYPE_CGROUP_SKB, egress ? BPF_CGROUP_INET_EGRESS : BPF_CGROUP_INET_INGRESS, insns,
                    G_N_ELEMENTS (insns), egress ? "du_egress" : "du_ingress", error);
}

static int
link_create (int prog, int cgroup, guint32 attach)
{
  union bpf_attr attr = { 0 };
  attr.link_create.prog_fd = (guint32) prog;
  attr.link_create.target_fd = (guint32) cgroup;
  attr.link_create.attach_type = attach;
  return sys_bpf (BPF_LINK_CREATE, &attr);
}

/* ---- the ring buffer: the processes announced ---- */

static gboolean
ring_ready (int fd, GIOCondition cond, gpointer data)
{
  du_bpf_poll (data);
  return G_SOURCE_CONTINUE;
}

void
du_bpf_poll (DuBpf *b)
{
  if (!b->consumer)
    return;
  gulong *consumer = b->consumer;
  const gulong *producer = b->producer;
  const guint8 *ring = (const guint8 *) b->producer + sysconf (_SC_PAGESIZE);
  const gulong mask = RING_BYTES - 1;
  gulong pos = __atomic_load_n (consumer, __ATOMIC_ACQUIRE);
  gulong end = __atomic_load_n (producer, __ATOMIC_ACQUIRE);
  while (pos < end) {
    const guint32 *head = (const guint32 *) (ring + (pos & mask));
    guint32 len = __atomic_load_n (head, __ATOMIC_ACQUIRE);
    if (len & BPF_RINGBUF_BUSY_BIT)
      break;
    gboolean discarded = (len & BPF_RINGBUF_DISCARD_BIT) != 0;
    len &= ~(BPF_RINGBUF_BUSY_BIT | BPF_RINGBUF_DISCARD_BIT);
    if (!discarded && len >= sizeof (guint32)) {
      guint32 pid;
      memcpy (&pid, ring + ((pos + BPF_RINGBUF_HDR_SZ) & mask), sizeof (pid));
      if (b->new_process)
        b->new_process (pid, b->data);
    }
    pos += (len + BPF_RINGBUF_HDR_SZ + 7) & ~7ul;
    __atomic_store_n (consumer, pos, __ATOMIC_RELEASE);
  }
}

static gboolean
ring_map (DuBpf *b, GError **error)
{
  long page = sysconf (_SC_PAGESIZE);
  b->consumer = mmap (NULL, (size_t) page, PROT_READ | PROT_WRITE, MAP_SHARED, b->ring, 0);
  if (b->consumer == MAP_FAILED) {
    b->consumer = NULL;
    return fail (error, "ring buffer");
  }
  b->producer = mmap (NULL, (size_t) page + 2 * RING_BYTES, PROT_READ, MAP_SHARED, b->ring, page);
  if (b->producer == MAP_FAILED) {
    b->producer = NULL;
    return fail (error, "ring buffer");
  }
  b->ring_watch = g_unix_fd_add (b->ring, G_IO_IN, ring_ready, b);
  return TRUE;
}

/* ---- the whole ---- */

/* the init network namespace's cookie: this process's own, which is the one the system's services run in */
static gboolean
netns_cookie (guint64 *cookie, GError **error)
{
  int s = socket (AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  socklen_t len = sizeof (*cookie);
  if (s < 0)
    return fail (error, "socket");
  int r = getsockopt (s, SOL_SOCKET, SO_NETNS_COOKIE, cookie, &len);
  int e = errno;
  close (s);
  errno = e;
  return r == 0 ? TRUE : fail (error, "the network namespace's cookie");
}

DuBpf *
du_bpf_new (const char *cgroup_dir, const char *pin_dir, DuBpfFlags flags, DuBpfNewProcess new_process,
            gpointer data, GError **error)
{
  g_autoptr (DuBpf) b = g_new0 (DuBpf, 1);
  b->counters = b->owners = b->seen = b->ring = b->cgroup = -1;
  for (guint i = 0; i < 3; i++)
    b->progs[i] = b->links[i] = -1;
  b->new_process = new_process;
  b->data = data;

  guint64 netns;
  if (!netns_cookie (&netns, error))
    return NULL;
  if (g_mkdir_with_parents (pin_dir, 0700) < 0 && errno != EEXIST) {
    fail (error, pin_dir);
    return NULL;
  }
  b->counters = map_pinned (pin_dir, &COUNTERS, error);
  if (b->counters < 0)
    return NULL;
  b->owners = map_pinned (pin_dir, &OWNERS, error);
  if (b->owners < 0)
    return NULL;
  /* the processes announced: this run's own, so every process is announced again to a new daemon */
  static const MapSpec SEEN = { "seen", BPF_MAP_TYPE_LRU_HASH, sizeof (guint32), sizeof (guint32), SEEN_MAX, 0 };
  static const MapSpec RING = { "ring", BPF_MAP_TYPE_RINGBUF, 0, 0, RING_BYTES, 0 };
  b->seen = map_create (&SEEN);
  b->ring = b->seen < 0 ? -1 : map_create (&RING);
  if (b->ring < 0) {
    fail (error, "the announcements' tables");
    return NULL;
  }
  if (!ring_map (b, error))
    return NULL;

  b->progs[0] = sock_create_prog (b, error);
  if (b->progs[0] < 0)
    return NULL;
  b->progs[1] = skb_prog (b, netns, FALSE, flags & DU_BPF_LOOPBACK, error);
  if (b->progs[1] < 0)
    return NULL;
  b->progs[2] = skb_prog (b, netns, TRUE, flags & DU_BPF_LOOPBACK, error);
  if (b->progs[2] < 0)
    return NULL;

  b->cgroup = open (cgroup_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (b->cgroup < 0) {
    fail (error, cgroup_dir);
    return NULL;
  }
  static const guint32 attach[3] = { BPF_CGROUP_INET_SOCK_CREATE, BPF_CGROUP_INET_INGRESS, BPF_CGROUP_INET_EGRESS };
  for (guint i = 0; i < 3; i++) {
    b->links[i] = link_create (b->progs[i], b->cgroup, attach[i]);
    if (b->links[i] < 0) {
      fail (error, "attaching to the control group");
      return NULL;
    }
  }
  return g_steal_pointer (&b);
}

void
du_bpf_free (DuBpf *b)
{
  if (!b)
    return;
  g_clear_handle_id (&b->ring_watch, g_source_remove);
  long page = sysconf (_SC_PAGESIZE);
  if (b->consumer)
    munmap (b->consumer, (size_t) page);
  if (b->producer)
    munmap (b->producer, (size_t) page + 2 * RING_BYTES);
  /* the links first: closing their last descriptor detaches the programs */
  for (guint i = 0; i < 3; i++) {
    if (b->links[i] >= 0)
      close (b->links[i]);
    if (b->progs[i] >= 0)
      close (b->progs[i]);
  }
  int fds[] = { b->cgroup, b->counters, b->owners, b->seen, b->ring };
  for (guint i = 0; i < G_N_ELEMENTS (fds); i++)
    if (fds[i] >= 0)
      close (fds[i]);
  g_free (b);
}

GArray *
du_bpf_drain (DuBpf *b)
{
  GArray *out = g_array_new (FALSE, FALSE, sizeof (DuBpfCount));
  /* the keys first (going on through a table while taking from it may skip some), then each taken out */
  g_autoptr (GArray) keys = g_array_new (FALSE, FALSE, sizeof (Key));
  Key key, next;
  union bpf_attr attr = { 0 };
  attr.map_fd = (guint32) b->counters;
  attr.key = 0;
  attr.next_key = (guint64) (uintptr_t) &next;
  while (sys_bpf (BPF_MAP_GET_NEXT_KEY, &attr) == 0 && keys->len < COUNTERS_MAX * 2) {
    g_array_append_val (keys, next);
    key = next;
    attr.key = (guint64) (uintptr_t) &key;
  }
  for (guint i = 0; i < keys->len; i++) {
    Key *k = &g_array_index (keys, Key, i);
    Value v;
    memset (&attr, 0, sizeof (attr));
    attr.map_fd = (guint32) b->counters;
    attr.key = (guint64) (uintptr_t) k;
    attr.value = (guint64) (uintptr_t) &v;
    if (sys_bpf (BPF_MAP_LOOKUP_AND_DELETE_ELEM, &attr) < 0)
      continue;
    DuBpfCount c = { k->cgroup, k->pid, k->ifindex, v.rx_bytes, v.rx_packets, v.tx_bytes, v.tx_packets };
    g_array_append_val (out, c);
  }
  return out;
}

gboolean
du_bpf_unpin (const char *pin_dir, GError **error)
{
  static const char *const names[] = { "counters", "owners" };
  for (guint i = 0; i < G_N_ELEMENTS (names); i++) {
    g_autofree char *path = g_build_filename (pin_dir, names[i], NULL);
    if (unlink (path) < 0 && errno != ENOENT)
      return fail (error, path);
  }
  if (rmdir (pin_dir) < 0 && errno != ENOENT)
    return fail (error, pin_dir);
  return TRUE;
}
