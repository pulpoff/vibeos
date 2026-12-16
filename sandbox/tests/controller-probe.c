/* controller-probe: what a game sees of the input devices, run in the sandbox by verify-controllers.sh (tests only,
 * not installed).
 *
 * It watches /dev/input from its start, as SDL does (inotify), and notes for each name created there what it was at
 * that moment: a game that opens it then must find a working device. Commands come from the FIFO given (the sandbox's
 * standard input is /dev/null), one line of answer each on standard output:
 *   list                  "list NAME=KIND …": /dev/input; KIND is chr:MAJ:MIN (through a link: lnk>chr:MAJ:MIN), or
 *                         what else it is
 *   devices [MAJOR]       "devices MAJ:MIN …": every input device node (major 13), or MAJOR's (189: USB devices),
 *                         anywhere under /dev, sorted
 *   read PATH             "read PATH ok" once something could be read from it (within 3 s), else "read PATH fail …"
 *   descriptor PATH       "descriptor PATH VVVV:PPPP": the vendor and product of the USB device whose usbfs node it is
 *                         (its device descriptor, read as usbfs gives it), else "descriptor PATH fail …"
 *   wait PATH present|absent
 *                         "wait PATH ok" once it is a device / is gone (within 10 s), else "wait PATH timeout"
 *   created NAME          "created NAME KIND": what NAME was when it was created in /dev/input, "none" if it was not
 *   quit */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

#define INPUT_MAJOR 13

static int watch_fd = -1;
static char created[64][32];
static char created_kind[64][48];
static int n_created;

static void
kind_of (const char *path, char *out, size_t size)
{
  struct stat lst, st;
  if (lstat (path, &lst) < 0) {
    snprintf (out, size, "none");
    return;
  }
  int link = S_ISLNK (lst.st_mode);
  if (link && stat (path, &st) < 0) {
    snprintf (out, size, "lnk>dangling");
    return;
  }
  if (!link)
    st = lst;
  if (S_ISCHR (st.st_mode))
    snprintf (out, size, "%schr:%u:%u", link ? "lnk>" : "", major (st.st_rdev), minor (st.st_rdev));
  else if (S_ISREG (st.st_mode))
    snprintf (out, size, "%sfile", link ? "lnk>" : "");
  else if (S_ISDIR (st.st_mode))
    snprintf (out, size, "%sdir", link ? "lnk>" : "");
  else
    snprintf (out, size, "%sother", link ? "lnk>" : "");
}

/* the names created in /dev/input since the last look, and what each was right then */
static void
drain_inotify (void)
{
  char buf[4096] __attribute__ ((aligned (__alignof__ (struct inotify_event))));
  ssize_t n;
  while (watch_fd >= 0 && (n = read (watch_fd, buf, sizeof buf)) > 0) {
    for (char *p = buf; p < buf + n;) {
      struct inotify_event *ev = (struct inotify_event *) p;
      if (ev->len && (ev->mask & (IN_CREATE | IN_MOVED_TO))) {
        char path[96], kind[48];
        snprintf (path, sizeof path, "/dev/input/%s", ev->name);
        kind_of (path, kind, sizeof kind);
        int i;
        for (i = 0; i < n_created && strcmp (created[i], ev->name); i++)
          ;
        if (i == n_created && n_created < 64)
          n_created++;
        if (i < 64) {
          snprintf (created[i], sizeof created[i], "%s", ev->name);
          snprintf (created_kind[i], sizeof created_kind[i], "%s", kind);
        }
      }
      p += sizeof *ev + ev->len;
    }
  }
}

static int
cmp_str (const void *a, const void *b)
{
  return strcmp (*(char *const *) a, *(char *const *) b);
}

static void
cmd_list (void)
{
  char *names[256];
  int n = 0;
  DIR *d = opendir ("/dev/input");
  struct dirent *e;
  while (d && (e = readdir (d)) && n < 256)
    if (strcmp (e->d_name, ".") && strcmp (e->d_name, ".."))
      names[n++] = strdup (e->d_name);
  if (d)
    closedir (d);
  qsort (names, n, sizeof *names, cmp_str);
  printf ("list");
  for (int i = 0; i < n; i++) {
    char path[300], kind[48];
    snprintf (path, sizeof path, "/dev/input/%s", names[i]);
    kind_of (path, kind, sizeof kind);
    printf (" %s=%s", names[i], kind);
    free (names[i]);
  }
  printf ("\n");
}

static unsigned int walk_major = INPUT_MAJOR;

static void
walk (const char *dir, char **found, int *n)
{
  DIR *d = opendir (dir);
  struct dirent *e;
  while (d && (e = readdir (d))) {
    if (!strcmp (e->d_name, ".") || !strcmp (e->d_name, ".."))
      continue;
    char path[512];
    struct stat st;
    snprintf (path, sizeof path, "%s/%s", dir, e->d_name);
    if (lstat (path, &st) < 0)
      continue;
    if (S_ISDIR (st.st_mode))
      walk (path, found, n);
    else if (S_ISCHR (st.st_mode) && major (st.st_rdev) == walk_major && *n < 256
             && asprintf (&found[*n], "%u:%u", major (st.st_rdev), minor (st.st_rdev)) >= 0)
      (*n)++;
  }
  if (d)
    closedir (d);
}

static void
cmd_devices (const char *major_arg)
{
  char *found[256];
  int n = 0;
  walk_major = major_arg ? (unsigned int) strtoul (major_arg, NULL, 10) : INPUT_MAJOR;
  walk ("/dev", found, &n);
  qsort (found, n, sizeof *found, cmp_str);
  printf ("devices");
  for (int i = 0; i < n; i++) {
    printf (" %s", found[i]);
    free (found[i]);
  }
  printf ("\n");
}

static void
cmd_read (const char *path)
{
  int fd = open (path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    printf ("read %s fail open:%s\n", path, strerror (errno));
    return;
  }
  struct pollfd p = { .fd = fd, .events = POLLIN };
  char buf[64];
  ssize_t got = -1;
  if (poll (&p, 1, 3000) > 0)
    got = read (fd, buf, sizeof buf);
  if (got > 0)
    printf ("read %s ok\n", path);
  else
    printf ("read %s fail %s\n", path, got < 0 ? strerror (errno) : "nothing");
  close (fd);
}

/* usbfs has no POLLIN: a read gives the device descriptor (18 bytes, type 1) then the configurations' */
static void
cmd_descriptor (const char *path)
{
  int fd = open (path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    printf ("descriptor %s fail open:%s\n", path, strerror (errno));
    return;
  }
  unsigned char d[18];
  ssize_t got = read (fd, d, sizeof d);
  close (fd);
  if (got != (ssize_t) sizeof d || d[0] != 18 || d[1] != 1)
    printf ("descriptor %s fail %s\n", path, got < 0 ? strerror (errno) : "not a device descriptor");
  else
    printf ("descriptor %s %02x%02x:%02x%02x\n", path, d[9], d[8], d[11], d[10]);
}

static void
cmd_wait (const char *path, int present)
{
  struct timespec start, now;
  clock_gettime (CLOCK_MONOTONIC, &start);
  for (;;) {
    struct stat st;
    drain_inotify ();
    int is = stat (path, &st) == 0 && S_ISCHR (st.st_mode);
    int gone = lstat (path, &st) < 0 && errno == ENOENT;
    if (present ? is : gone) {
      printf ("wait %s ok\n", path);
      return;
    }
    clock_gettime (CLOCK_MONOTONIC, &now);
    if (now.tv_sec - start.tv_sec >= 10) {
      printf ("wait %s timeout\n", path);
      return;
    }
    struct pollfd p = { .fd = watch_fd, .events = POLLIN };
    poll (&p, watch_fd >= 0 ? 1 : 0, 50);
  }
}

int
main (int argc, char **argv)
{
  setvbuf (stdout, NULL, _IOLBF, 0);
  if (argc != 2) {
    fprintf (stderr, "usage: controller-probe COMMANDS-FIFO\n");
    return 2;
  }
  int in = open (argv[1], O_RDONLY | O_CLOEXEC);
  if (in < 0 || dup2 (in, 0) < 0) {
    printf ("note no commands: %s\n", strerror (errno));
    return 1;
  }
  close (in);
  watch_fd = inotify_init1 (IN_NONBLOCK | IN_CLOEXEC);
  if (watch_fd >= 0 && inotify_add_watch (watch_fd, "/dev/input", IN_CREATE | IN_MOVED_TO | IN_DELETE) < 0) {
    printf ("note no /dev/input to watch: %s\n", strerror (errno));
    close (watch_fd);
    watch_fd = -1;
  }
  char line[512];
  for (;;) {
    /* the names created while it waits for a command are noted as they come, not when the command comes */
    struct pollfd p[2] = { { .fd = 0, .events = POLLIN }, { .fd = watch_fd, .events = POLLIN } };
    if (poll (p, watch_fd >= 0 ? 2 : 1, -1) < 0 && errno != EINTR)
      return 1;
    drain_inotify ();
    if (!(p[0].revents & (POLLIN | POLLHUP)))
      continue;
    if (!fgets (line, sizeof line, stdin))
      return 0;
    line[strcspn (line, "\n")] = 0;
    char *arg = strchr (line, ' ');
    if (arg)
      *arg++ = 0;
    if (!strcmp (line, "list"))
      cmd_list ();
    else if (!strcmp (line, "devices"))
      cmd_devices (arg);
    else if (!strcmp (line, "read") && arg)
      cmd_read (arg);
    else if (!strcmp (line, "descriptor") && arg)
      cmd_descriptor (arg);
    else if (!strcmp (line, "wait") && arg && strchr (arg, ' ')) {
      char *what = strchr (arg, ' ');
      *what++ = 0;
      cmd_wait (arg, !strcmp (what, "present"));
    } else if (!strcmp (line, "created") && arg) {
      drain_inotify ();
      int i;
      for (i = 0; i < n_created && strcmp (created[i], arg); i++)
        ;
      printf ("created %s %s\n", arg, i < n_created ? created_kind[i] : "none");
    } else if (!strcmp (line, "quit"))
      return 0;
    else
      printf ("unknown %s\n", line);
  }
}
