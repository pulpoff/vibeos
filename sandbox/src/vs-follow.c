/* Device nodes plugged in and out while an app runs (vs-follow.h) */
#define _GNU_SOURCE
#include "vs-follow.h"

#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <linux/nsfs.h>
#include <linux/openat2.h>
#include <sched.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- the devices plugged in ---- */

typedef struct {
  dev_t  rdev;
  char  *syspath;   /* the device's in /sys */
} Node;

static void
node_free (Node *n)
{
  g_free (n->syspath);
  g_free (n);
}

struct _VsFollow {
  const VsFollowKind  *kind;
  gconstpointer        data;
  struct udev         *udev;
  struct udev_monitor *monitor;    /* NULL: none plugged in or out after the start */
  GHashTable          *nodes;      /* devnode → Node: the ones the sandbox has */
  GPtrArray           *at_start;   /* the nodes for bubblewrap */
  int                  user_ns;    /* the sandbox's (the one that owns its mount namespace), -1 */
  int                  mount_ns;
  int                  block_fd;   /* until bubblewrap has read it */
  guint                ready_watch;
  guint                udev_watch;
};

/* devnode → Node: the kind's devices there are now that the sandbox may have, as udev has them */
static GHashTable *
devices_now (VsFollow *f)
{
  const VsFollowKind *kind = f->kind;
  GHashTable *now = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) node_free);
  struct udev_enumerate *e = udev_enumerate_new (f->udev);
  if (!e)
    return now;
  udev_enumerate_add_match_subsystem (e, kind->subsystem);
  if (kind->property)
    udev_enumerate_add_match_property (e, kind->property, kind->property_value);
  if (udev_enumerate_scan_devices (e) == 0) {
    struct udev_list_entry *entry;
    udev_list_entry_foreach (entry, udev_enumerate_get_list_entry (e)) {
      struct udev_device *d = udev_device_new_from_syspath (f->udev, udev_list_entry_get_name (entry));
      if (!d)
        continue;
      const char *devnode = udev_device_get_devnode (d);
      dev_t rdev = udev_device_get_devnum (d);
      gsize n = strlen (kind->dir);
      struct stat st;
      /* and the node on the host is that device's */
      if (devnode && !strncmp (devnode, kind->dir, n) && devnode[n] == '/'
          && (!kind->devtype || !g_strcmp0 (udev_device_get_devtype (d), kind->devtype))
          && major (rdev) == kind->major && kind->wanted (d, f->data)
          && lstat (devnode, &st) == 0 && S_ISCHR (st.st_mode) && st.st_rdev == rdev) {
        Node *node = g_new0 (Node, 1);
        node->rdev = rdev;
        node->syspath = g_strdup (udev_device_get_syspath (d));
        g_hash_table_replace (now, g_strdup (devnode), node);
      }
      udev_device_unref (d);
    }
  }
  udev_enumerate_unref (e);
  return now;
}

VsFollow *
vs_follow_new (const VsFollowKind *kind, gconstpointer data)
{
  struct udev *udev = udev_new ();
  if (!udev)
    return NULL;
  VsFollow *f = g_new0 (VsFollow, 1);
  f->kind = kind;
  f->data = data;
  f->udev = udev;
  f->user_ns = f->mount_ns = f->block_fd = -1;
  /* following first, so that one plugged in or out while they are found is not missed */
  f->monitor = udev_monitor_new_from_netlink (udev, "udev");
  if (f->monitor && (udev_monitor_filter_add_match_subsystem_devtype (f->monitor, kind->subsystem, kind->devtype) < 0
                     || udev_monitor_enable_receiving (f->monitor) < 0))
    g_clear_pointer (&f->monitor, udev_monitor_unref);
  f->nodes = devices_now (f);
  f->at_start = g_ptr_array_new_with_free_func (g_free);
  GHashTableIter it;
  gpointer key;
  g_hash_table_iter_init (&it, f->nodes);
  while (g_hash_table_iter_next (&it, &key, NULL))
    g_ptr_array_add (f->at_start, g_strdup (key));
  g_ptr_array_add (f->at_start, NULL);
  return f;
}

const char *const *
vs_follow_nodes (VsFollow *f)
{
  return (const char *const *) f->at_start->pdata;
}

/* ---- the sandbox's /dev, from outside ----
 *
 * Each step runs in a child process of its own: one that enters a namespace must have a single thread, and this one
 * has GLib's. The children only make system calls (no allocation, no locks), and say how it went by their exit
 * status. */

static gboolean
write_file (const char *path, const char *text)
{
  int fd = open (path, O_WRONLY | O_CLOEXEC);
  if (fd < 0)
    return FALSE;
  gboolean ok = write (fd, text, strlen (text)) == (ssize_t) strlen (text);
  close (fd);
  return ok;
}

static int
wait_child (pid_t pid)
{
  int status;
  while (waitpid (pid, &status, 0) < 0)
    if (errno != EINTR)
      return -1;
  return WIFEXITED (status) ? WEXITSTATUS (status) : -1;
}

/* a mount of the host's node `devnode`, not attached anywhere: what is moved into the sandbox. It is made in a user
 * and mount namespace of its own (copying a mount needs CAP_SYS_ADMIN where the mount is), and handed back over a
 * socket. -1 when it cannot, or the node is not `rdev` any more. */
static int
clone_node (const char *devnode, dev_t rdev)
{
  char uid_map[32], gid_map[32];
  g_snprintf (uid_map, sizeof uid_map, "%u %u 1", (guint) getuid (), (guint) getuid ());
  g_snprintf (gid_map, sizeof gid_map, "%u %u 1", (guint) getgid (), (guint) getgid ());
  int sv[2];
  if (socketpair (AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) < 0)
    return -1;
  pid_t pid = fork ();
  if (pid < 0) {
    close (sv[0]);
    close (sv[1]);
    return -1;
  }
  if (pid == 0) {
    int tree = -1;
    if (unshare (CLONE_NEWUSER | CLONE_NEWNS) == 0 && write_file ("/proc/self/setgroups", "deny")
        && write_file ("/proc/self/uid_map", uid_map) && write_file ("/proc/self/gid_map", gid_map))
      tree = open_tree (AT_FDCWD, devnode, OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC | AT_SYMLINK_NOFOLLOW);
    if (tree < 0)
      _exit (1);
    char byte = 'x';
    char control[CMSG_SPACE (sizeof (int))];
    memset (control, 0, sizeof control);
    struct iovec iov = { &byte, 1 };
    struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof control };
    struct cmsghdr *h = CMSG_FIRSTHDR (&msg);
    h->cmsg_level = SOL_SOCKET;
    h->cmsg_type = SCM_RIGHTS;
    h->cmsg_len = CMSG_LEN (sizeof (int));
    memcpy (CMSG_DATA (h), &tree, sizeof (int));
    _exit (sendmsg (sv[1], &msg, MSG_NOSIGNAL) == 1 ? 0 : 1);
  }
  close (sv[1]);
  int tree = -1;
  char byte;
  char control[CMSG_SPACE (sizeof (int))];
  struct iovec iov = { &byte, 1 };
  struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof control };
  ssize_t n;
  while ((n = recvmsg (sv[0], &msg, MSG_CMSG_CLOEXEC)) < 0 && errno == EINTR)
    ;
  struct cmsghdr *h = n == 1 ? CMSG_FIRSTHDR (&msg) : NULL;
  if (h && h->cmsg_level == SOL_SOCKET && h->cmsg_type == SCM_RIGHTS && h->cmsg_len == CMSG_LEN (sizeof (int)))
    memcpy (&tree, CMSG_DATA (h), sizeof (int));
  close (sv[0]);
  wait_child (pid);
  struct stat st;
  if (tree >= 0 && (fstat (tree, &st) < 0 || !S_ISCHR (st.st_mode) || st.st_rdev != rdev)) {
    close (tree);
    tree = -1;
  }
  return tree;
}

static int
open_dir (int dirfd, const char *path)
{
  struct open_how how = { .flags = O_PATH | O_DIRECTORY | O_CLOEXEC, .resolve = RESOLVE_NO_SYMLINKS };
  return (int) syscall (SYS_openat2, dirfd, path, &how, sizeof how);
}

/* takes away whatever is at `name` in `dir`: a node's mount (a device node there is only ever a mount: nothing in
 * the sandbox can make one), then the file. TRUE when nothing is left. */
static gboolean
take_out (int dir, const char *name)
{
  struct stat st;
  for (int i = 0; i < 4; i++) {
    if (fstatat (dir, name, &st, AT_SYMLINK_NOFOLLOW) < 0)
      return errno == ENOENT;
    if (!S_ISCHR (st.st_mode))
      break;
    if (fchdir (dir) < 0 || umount2 (name, MNT_DETACH | UMOUNT_NOFOLLOW) < 0)
      return FALSE;
  }
  return unlinkat (dir, name, 0) == 0 || errno == ENOENT;
}

/* where a node goes, made before the child is: its name under the kind's dir is `name` ("event7") or `sub`/`name`
 * ("001/005"); in hotplug_dir it is `flat` ("001-005"); `link` leads from the one to the other */
typedef struct {
  char sub[16], name[64], flat[64], link[128];
} Place;

static gboolean
place_of (const VsFollowKind *kind, const char *devnode, Place *p)
{
  const char *rel = devnode + strlen (kind->dir) + 1;
  const char *slash = strchr (rel, '/');
  memset (p, 0, sizeof *p);
  if (!*rel || strstr (rel, "..") || (slash && (slash == rel || !slash[1] || strchr (slash + 1, '/'))))
    return FALSE;
  if (slash) {
    if ((gsize) (slash - rel) >= sizeof p->sub)
      return FALSE;
    memcpy (p->sub, rel, slash - rel);
  }
  if (g_strlcpy (p->name, slash ? slash + 1 : rel, sizeof p->name) >= sizeof p->name
      || g_strlcpy (p->flat, rel, sizeof p->flat) >= sizeof p->flat)
    return FALSE;
  g_strdelimit (p->flat, "/", '-');
  /* from the link's directory up to /dev: one for each part of dir under /dev, and one for sub */
  GString *link = g_string_new (NULL);
  for (const char *c = kind->dir + strlen ("/dev"); *c; c++)
    if (*c == '/')
      g_string_append (link, "../");
  if (slash)
    g_string_append (link, "../");
  g_string_append_printf (link, "%s/%s", kind->hotplug_dir + strlen ("/dev/"), p->flat);
  gboolean ok = g_strlcpy (p->link, link->str, sizeof p->link) < sizeof p->link;
  g_string_free (link, TRUE);
  return ok;
}

enum { STEP_OK = 0, STEP_NO_SANDBOX = 2, STEP_NO_DIRS, STEP_STALE, STEP_TARGET, STEP_MOUNT, STEP_LINK };

/* in the sandbox: `tree` (or, -1, nothing) as the node at `p` */
static int
sandbox_step (VsFollow *f, const Place *p, int tree)
{
  const char *dir = f->kind->dir + strlen ("/dev/"), *hotplug_dir = f->kind->hotplug_dir + strlen ("/dev/");
  pid_t pid = fork ();
  if (pid < 0)
    return -1;
  if (pid == 0) {
    if (setns (f->user_ns, CLONE_NEWUSER) < 0 || setns (f->mount_ns, CLONE_NEWNS) < 0)
      _exit (STEP_NO_SANDBOX);
    int dev = open_dir (AT_FDCWD, "/dev");
    int top = dev < 0 ? -1 : open_dir (dev, dir);
    int hotplug = dev < 0 ? -1 : open_dir (dev, hotplug_dir);
    if (top < 0 || hotplug < 0)
      _exit (STEP_NO_DIRS);
    int parent = top;
    if (p->sub[0]) {
      if (tree >= 0 && mkdirat (top, p->sub, 0755) < 0 && errno != EEXIST)
        _exit (STEP_NO_DIRS);
      parent = open_dir (top, p->sub);
      /* nothing in it to take out: only the mount */
      if (parent < 0 && (tree >= 0 || errno != ENOENT))
        _exit (STEP_NO_DIRS);
    }
    /* the one before (or whatever the app left at its name) */
    if ((parent >= 0 && !take_out (parent, p->name)) || !take_out (hotplug, p->flat))
      _exit (STEP_STALE);
    if (tree < 0)
      _exit (STEP_OK);
    int target = openat (hotplug, p->flat, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (target < 0)
      _exit (STEP_TARGET);
    close (target);
    if (move_mount (tree, "", hotplug, p->flat, MOVE_MOUNT_F_EMPTY_PATH) < 0)
      _exit (STEP_MOUNT);
    /* its name last: by then it is a device */
    if (symlinkat (p->link, parent, p->name) < 0)
      _exit (STEP_LINK);
    _exit (STEP_OK);
  }
  return wait_child (pid);
}

static gboolean
put_in (VsFollow *f, const char *devnode, const Node *n)
{
  Place p;
  if (!place_of (f->kind, devnode, &p))
    return FALSE;
  int tree = clone_node (devnode, n->rdev);
  /* and it was this device's node when it was copied: its device is still there */
  if (tree >= 0 && access (n->syspath, F_OK) < 0)
    g_clear_fd (&tree, NULL);
  if (tree < 0) {
    g_printerr ("vibeos-sandbox: the %s %s could not be copied\n", f->kind->what, devnode);
    return FALSE;
  }
  int status = sandbox_step (f, &p, tree);
  close (tree);
  if (status != STEP_OK)
    g_printerr ("vibeos-sandbox: the %s %s did not go in (%d)\n", f->kind->what, devnode, status);
  return status == STEP_OK;
}

static gboolean
take_away (VsFollow *f, const char *devnode)
{
  Place p;
  if (!place_of (f->kind, devnode, &p))
    return TRUE;
  int status = sandbox_step (f, &p, -1);
  if (status != STEP_OK)
    g_printerr ("vibeos-sandbox: the %s %s did not go (%d)\n", f->kind->what, devnode, status);
  return status == STEP_OK;
}

/* the sandbox's devices made the same as the host's */
static void
sync_nodes (VsFollow *f)
{
  g_autoptr (GHashTable) now = devices_now (f);
  GHashTableIter it;
  gpointer key, value;
  /* the ones gone, or whose number is another device's now. One that could not be taken away stays listed, and is
   * tried again the next time */
  g_hash_table_iter_init (&it, f->nodes);
  while (g_hash_table_iter_next (&it, &key, &value)) {
    Node *had = value, *is = g_hash_table_lookup (now, key);
    if (is && is->rdev == had->rdev && !g_strcmp0 (is->syspath, had->syspath))
      continue;
    if (take_away (f, key))
      g_hash_table_iter_remove (&it);
  }
  /* the ones new */
  g_hash_table_iter_init (&it, now);
  while (g_hash_table_iter_next (&it, &key, &value)) {
    if (g_hash_table_contains (f->nodes, key) || !put_in (f, key, value))
      continue;
    g_hash_table_iter_steal (&it);
    g_hash_table_insert (f->nodes, key, value);
  }
}

static gboolean
on_udev (int fd, GIOCondition condition, gpointer data)
{
  VsFollow *f = data;
  struct udev_device *d;
  /* whatever came (and if events were lost, ENOBUFS, the same): the host's devices are looked at again */
  while ((d = udev_monitor_receive_device (f->monitor)))
    udev_device_unref (d);
  sync_nodes (f);
  return G_SOURCE_CONTINUE;
}

static void
start_following (VsFollow *f)
{
  g_clear_fd (&f->block_fd, NULL);
  if (f->monitor)
    f->udev_watch = g_unix_fd_add (udev_monitor_get_fd (f->monitor), G_IO_IN, on_udev, f);
  /* what changed while bubblewrap made the sandbox */
  sync_nodes (f);
}

/* bubblewrap reads the byte on --block-fd after it has made the sandbox (its mounts, then the user namespace that
 * cannot make others), and only then starts the app */
static gboolean
check_ready (gpointer data)
{
  VsFollow *f = data;
  int left = 0;
  if (ioctl (f->block_fd, FIONREAD, &left) < 0 || left > 0)
    return G_SOURCE_CONTINUE;
  f->ready_watch = 0;
  start_following (f);
  return G_SOURCE_REMOVE;
}

gboolean
vs_follow_start (VsFollow *f, pid_t pid, int block_fd)
{
  g_autofree char *path = g_strdup_printf ("/proc/%d/ns/mnt", (int) pid);
  f->block_fd = block_fd;
  f->mount_ns = pid > 0 ? open (path, O_RDONLY | O_CLOEXEC) : -1;
  /* the user namespace bubblewrap made first, which owns the mount namespace (the app is in one inside it) */
  f->user_ns = f->mount_ns < 0 ? -1 : ioctl (f->mount_ns, NS_GET_USERNS);
  if (f->user_ns < 0) {
    g_printerr ("vibeos-sandbox: the sandbox's namespaces: %s; the %s plugged in from now on stay out\n",
                g_strerror (errno), f->kind->whats);
    g_clear_fd (&f->mount_ns, NULL);
    g_clear_fd (&f->block_fd, NULL);
    return FALSE;
  }
  if (check_ready (f) == G_SOURCE_CONTINUE)
    f->ready_watch = g_timeout_add (10, check_ready, f);
  return TRUE;
}

void
vs_follow_free (VsFollow *f)
{
  if (!f)
    return;
  g_clear_handle_id (&f->ready_watch, g_source_remove);
  g_clear_handle_id (&f->udev_watch, g_source_remove);
  g_clear_fd (&f->block_fd, NULL);
  g_clear_fd (&f->user_ns, NULL);
  g_clear_fd (&f->mount_ns, NULL);
  g_clear_pointer (&f->monitor, udev_monitor_unref);
  g_clear_pointer (&f->at_start, g_ptr_array_unref);
  g_clear_pointer (&f->nodes, g_hash_table_unref);
  udev_unref (f->udev);
  g_free (f);
}
