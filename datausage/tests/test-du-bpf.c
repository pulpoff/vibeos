/* The counters in the kernel (du-bpf.h), for real: the programs loaded (the kernel's verifier takes them or says why)
 * and attached to a control group of the test's own, in a network namespace of the test's own whose loopback
 * carries the packets (DU_BPF_LOOPBACK), so nothing of the machine's own traffic is counted or touched. Needs root:
 * skipped otherwise (exit 77), and when DU_TEST_CGROUP (an empty control group the test may join) is not given.
 * DU_TEST_PINS: where the maps are pinned (a directory in the BPF file system), taken away at the end.
 *
 *   sudo mkdir /sys/fs/cgroup/vibeos-du-test
 *   sudo env DU_TEST_CGROUP=/sys/fs/cgroup/vibeos-du-test DU_TEST_PINS=/sys/fs/bpf/vibeos-datausage-test ./test-du-bpf
 *   sudo rmdir /sys/fs/cgroup/vibeos-du-test */
#define _GNU_SOURCE 1
#include "../du-bpf.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *cgroup, *pins;
static GArray *announced;

static void
new_process (guint32 pid, gpointer data)
{
  g_array_append_val (announced, pid);
}

static void
loopback_up (void)
{
  int s = socket (AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  struct ifreq ifr = { 0 };
  g_strlcpy (ifr.ifr_name, "lo", sizeof (ifr.ifr_name));
  g_assert_cmpint (ioctl (s, SIOCGIFFLAGS, &ifr), ==, 0);
  ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
  g_assert_cmpint (ioctl (s, SIOCSIFFLAGS, &ifr), ==, 0);
  close (s);
}

static void
join (const char *dir)
{
  g_autofree char *procs = g_build_filename (dir, "cgroup.procs", NULL);
  g_autofree char *pid = g_strdup_printf ("%d\n", getpid ());
  g_autoptr (GError) error = NULL;
  g_assert_true (g_file_set_contents_full (procs, pid, -1, G_FILE_SET_CONTENTS_NONE, 0644, &error));
}

static guint64
cgroup_id (const char *dir)
{
  struct stat st;
  g_assert_cmpint (stat (dir, &st), ==, 0);
  return st.st_ino;
}

/* @n datagrams of @size bytes from one UDP socket to another, over the loopback; the sockets are opened here, after
 * the programs are on, so their owner is known */
static void
send_udp (int n, size_t size)
{
  int rx = socket (AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), tx = socket (AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl (INADDR_LOOPBACK) };
  socklen_t len = sizeof (a);
  g_assert_cmpint (bind (rx, (struct sockaddr *) &a, sizeof (a)), ==, 0);
  g_assert_cmpint (getsockname (rx, (struct sockaddr *) &a, &len), ==, 0);
  g_autofree char *buf = g_malloc0 (size);
  for (int i = 0; i < n; i++) {
    g_assert_cmpint (sendto (tx, buf, size, 0, (struct sockaddr *) &a, sizeof (a)), ==, (ssize_t) size);
    g_assert_cmpint (recv (rx, buf, size, 0), ==, (ssize_t) size);
  }
  close (rx);
  close (tx);
}

static void
sum_for (GArray *counts, guint64 cg, guint32 pid, guint64 *rx, guint64 *tx, guint64 *rxp, guint64 *txp)
{
  *rx = *tx = *rxp = *txp = 0;
  for (guint i = 0; i < counts->len; i++) {
    DuBpfCount *c = &g_array_index (counts, DuBpfCount, i);
    g_test_message ("cgroup %" G_GUINT64_FORMAT " pid %u if %u: rx %" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT
                    " tx %" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT, c->cgroup, c->pid, c->ifindex, c->rx_bytes,
                    c->rx_packets, c->tx_bytes, c->tx_packets);
    if (c->cgroup != cg || c->pid != pid || c->ifindex != 1)
      continue;
    *rx += c->rx_bytes;
    *tx += c->tx_bytes;
    *rxp += c->rx_packets;
    *txp += c->tx_packets;
  }
}

static void
test_counts (void)
{
  g_autoptr (GError) error = NULL;
  announced = g_array_new (FALSE, FALSE, sizeof (guint32));
  g_autoptr (DuBpf) bpf = du_bpf_new (cgroup, pins, DU_BPF_LOOPBACK, new_process, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (bpf);
  g_autoptr (GArray) none = du_bpf_drain (bpf);
  g_assert_cmpuint (none->len, ==, 0);

  send_udp (3, 1000);
  du_bpf_poll (bpf);
  g_assert_cmpuint (announced->len, ==, 1);
  g_assert_cmpuint (g_array_index (announced, guint32, 0), ==, (guint32) getpid ());

  /* the IP and UDP headers (20 + 8) are counted with each datagram, as the interfaces count them */
  g_autoptr (GArray) counts = du_bpf_drain (bpf);
  guint64 rx, tx, rxp, txp;
  sum_for (counts, cgroup_id (cgroup), (guint32) getpid (), &rx, &tx, &rxp, &txp);
  g_assert_cmpuint (tx, ==, 3 * 1028);
  g_assert_cmpuint (rx, ==, 3 * 1028);
  g_assert_cmpuint (txp, ==, 3);
  g_assert_cmpuint (rxp, ==, 3);
  /* drained: nothing the second time */
  g_autoptr (GArray) again = du_bpf_drain (bpf);
  g_assert_cmpuint (again->len, ==, 0);

  /* a process is announced once */
  send_udp (1, 100);
  du_bpf_poll (bpf);
  g_assert_cmpuint (announced->len, ==, 1);

  /* what is counted while no daemon runs stays in the pinned table for the next one; the next one announces the
   * processes again */
  g_clear_pointer (&bpf, du_bpf_free);
  g_autoptr (GArray) left = NULL;
  bpf = du_bpf_new (cgroup, pins, DU_BPF_LOOPBACK, new_process, NULL, &error);
  g_assert_no_error (error);
  left = du_bpf_drain (bpf);
  sum_for (left, cgroup_id (cgroup), (guint32) getpid (), &rx, &tx, &rxp, &txp);
  g_assert_cmpuint (tx, ==, 128);
  send_udp (1, 10);
  du_bpf_poll (bpf);
  g_assert_cmpuint (announced->len, ==, 2);
  g_clear_pointer (&bpf, du_bpf_free);
  g_assert_true (du_bpf_unpin (pins, &error));
  g_assert_no_error (error);
  g_assert_false (g_file_test (pins, G_FILE_TEST_EXISTS));
  g_array_unref (announced);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  cgroup = g_getenv ("DU_TEST_CGROUP");
  pins = g_getenv ("DU_TEST_PINS");
  if (geteuid () != 0 || !cgroup || !pins) {
    g_print ("skipped: needs root, DU_TEST_CGROUP and DU_TEST_PINS (see the file)\n");
    return 77;
  }
  /* a network namespace of the test's own (its loopback down until brought up), then the control group */
  if (unshare (CLONE_NEWNET) < 0) {
    g_print ("skipped: no network namespace of its own: %s\n", g_strerror (errno));
    return 77;
  }
  loopback_up ();
  join (cgroup);
  g_test_add_func ("/datausage/bpf/counts", test_counts);
  return g_test_run ();
}
