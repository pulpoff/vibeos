/* Device nodes an app has whatever is plugged in when: the ones there when it starts, bubblewrap binds; the supervisor
 * (vs-run.c) follows udev while the app runs, and puts in the ones plugged in after the start: a copy of the host's
 * node (open_tree, in a user and mount namespace of its own) is mounted in the kind's hotplug_dir in the sandbox
 * (joining the sandbox's user and mount namespaces, which the user owns), and its name under the kind's dir is a link
 * to it, so the node is a working device the moment its name appears there. One unplugged goes again, link, node and
 * mount; so does one whose number a device the sandbox may not have has taken since.
 *
 * The app cannot move what the supervisor takes away: dir and hotplug_dir are mounts of their own (bubblewrap's
 * --tmpfs) and each node a mount, which nothing in the sandbox can rename or remove.
 *
 * The kinds: the game controllers (vs-input.h) and the USB devices an app declares (vs-usb.h). Without udev (not
 * running, or no libudev) there are none: the app runs without them. */
#pragma once

#include <glib.h>
#include <libudev.h>
#include <sys/types.h>

G_BEGIN_DECLS

typedef struct {
  const char *what, *whats;   /* "game controller", "game controllers": what the messages call them */
  const char *subsystem;      /* udev's, for the monitor and the enumeration */
  const char *devtype;        /* udev's, or NULL */
  const char *property;       /* a udev property every one has, to enumerate fewer (or NULL), and its value */
  const char *property_value;
  unsigned    major;          /* its nodes' */
  const char *dir;            /* where their nodes are, on the host and in the sandbox: under /dev, its own mount */
  const char *hotplug_dir;    /* in the sandbox: where those plugged in after the start are mounted, under /dev */
  /* the device (its node is under dir, a character device of major) is one the sandbox may have; data is
   * vs_follow_new's */
  gboolean  (*wanted) (struct udev_device *device, gconstpointer data);
} VsFollowKind;

typedef struct _VsFollow VsFollow;

/* starts following udev and finds the kind's devices plugged in now; NULL without udev. data goes to the kind's
 * wanted (and must last as long as the follower) */
VsFollow           *vs_follow_new   (const VsFollowKind *kind, gconstpointer data);
/* the nodes of those plugged in now, for bubblewrap (NULL-terminated, owned by `f`) */
const char *const  *vs_follow_nodes (VsFollow *f);
/* from now on, follows them plugged in and out for the sandbox whose first process is `pid`. `block_fd` is the end
 * bubblewrap's --block-fd was written to (taken): the sandbox is made once bubblewrap has read the byte, and nothing
 * goes in or out before. FALSE when it cannot (it then still closes `block_fd`). */
gboolean            vs_follow_start (VsFollow *f, pid_t pid, int block_fd);
void                vs_follow_free  (VsFollow *f);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (VsFollow, vs_follow_free)

G_END_DECLS
