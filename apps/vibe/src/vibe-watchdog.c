/* vibe-watchdog: see vibe-watchdog.h. */
#define _GNU_SOURCE             /* gettid */
#include "vibe-watchdog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SCAN_BYTES (32 * 1024)  /* of the main thread's stack, up from where it stopped */
#define SCAN_HITS 40            /* the code addresses on it said, at most */

static GMutex lock;
static GCond held;              /* the first hold came */
static guint holds;
static guint period;            /* ms */
static pid_t main_tid;
static guint asked, answered;   /* the idles handed to the main loop, and the last one it ran */
static gint64 asked_at, answered_at;

static gboolean
on_ping (gpointer data)
{
  g_mutex_lock (&lock);
  answered = GPOINTER_TO_UINT (data);
  answered_at = g_get_monotonic_time ();
  g_mutex_unlock (&lock);
  return G_SOURCE_REMOVE;
}

/* an idle for the main loop, at its own priority: a busy main loop that still turns is not late. Attached, never
 * invoked: g_main_context_invoke () would run it here, on this thread, whenever the main loop is between turns */
static void
ping (guint n)
{
  GSource *source = g_idle_source_new ();

  g_source_set_priority (source, G_PRIORITY_DEFAULT);
  g_source_set_callback (source, on_ping, GUINT_TO_POINTER (n), NULL);
  g_source_set_static_name (source, "vibe-watchdog");
  g_source_attach (source, NULL);
  g_source_unref (source);
}

/* --- what the main thread is doing */

/* a file of a thread's in /proc, its ends stripped; NULL when it cannot be read (its kernel stack, but as root) */
static char *
task_read (pid_t tid, const char *name)
{
  g_autofree char *path = g_strdup_printf ("/proc/self/task/%d/%s", (int) tid, name);
  char *text = NULL;

  if (!g_file_get_contents (path, &text, NULL, NULL))
    return NULL;
  g_strstrip (text);
  return text;
}

/* a thread's state (R, S, D…): in its stat, after its name in parentheses, which may hold anything */
static char
task_state (pid_t tid)
{
  g_autofree char *stat = task_read (tid, "stat");
  const char *close = stat ? strrchr (stat, ')') : NULL;

  return close && close[1] == ' ' && close[2] ? close[2] : '?';
}

typedef struct {
  guintptr start, end, offset;
  char perms[5];
  char *name;                   /* the file's name, "[stack]", or "" */
} Map;

static void
map_clear (gpointer data)
{
  g_free (((Map *) data)->name);
}

static GArray *
read_maps (void)
{
  g_autofree char *text = NULL;
  GArray *maps = g_array_new (FALSE, TRUE, sizeof (Map));

  g_array_set_clear_func (maps, map_clear);
  if (!g_file_get_contents ("/proc/self/maps", &text, NULL, NULL))
    return maps;
  for (char *line = text, *next; line && *line; line = next)
    {
      unsigned long long start, end, offset;
      Map m = { 0 };
      int name_at = 0;

      next = strchr (line, '\n');
      if (next)
        *next++ = '\0';
      if (sscanf (line, "%llx-%llx %4s %llx %*s %*s %n", &start, &end, m.perms, &offset, &name_at) < 4)
        continue;
      m.start = start, m.end = end, m.offset = offset;
      m.name = g_path_get_basename (name_at > 0 && line[name_at] ? line + name_at : "");
      if (!strcmp (m.name, ".") || !strcmp (m.name, "/"))
        g_free (m.name), m.name = g_strdup ("");
      g_array_append_val (maps, m);
    }
  return maps;
}

static const Map *
map_of (GArray *maps, guintptr address, gboolean code)
{
  for (guint i = 0; i < maps->len; i++)
    {
      const Map *m = &g_array_index (maps, Map, i);

      if (address >= m->start && address < m->end && (code ? m->perms[2] == 'x' : m->perms[0] == 'r'))
        return m;
    }
  return NULL;
}

/* where `address` is: "libgio-2.0.so.0+0x8a1c4" (an offset in the file, for addr2line), or NULL */
static char *
code_at (GArray *maps, guintptr address)
{
  const Map *m = map_of (maps, address, TRUE);

  return m ? g_strdup_printf ("%s+0x%" G_GINTPTR_MODIFIER "x", *m->name ? m->name : "?",
                              address - m->start + m->offset)
           : NULL;
}

/* The words on the main thread's stack from `sp` up that point into code: its callers, and some stale ones (no
 * unwinding: Android's debuggerd scans so too without unwind tables). Only inside the mapping `sp` is in, read
 * while the thread stands still; NULL when `sp` is in none (under qemu the kernel's is the host's) */
static char *
scan_stack (GArray *maps, guintptr sp)
{
  const Map *stack = map_of (maps, sp, FALSE);
  GString *out;
  guint hits = 0;

  if (!stack || stack->perms[1] != 'w')
    return NULL;
  out = g_string_new (NULL);
  for (guintptr p = sp & ~(guintptr) (sizeof (guintptr) - 1);
       p + sizeof (guintptr) <= stack->end && p - sp < SCAN_BYTES && hits < SCAN_HITS; p += sizeof (guintptr))
    {
      g_autofree char *at = code_at (maps, *(const guintptr *) p);

      if (at)
        g_string_append_printf (out, "%s%s", hits++ ? " " : "", at);
    }
  return g_string_free (out, hits == 0);
}

/* every thread: its id, name, state and where in the kernel it waits */
static char *
threads_line (void)
{
  g_autoptr (GDir) dir = g_dir_open ("/proc/self/task", 0, NULL);
  GString *out = g_string_new (NULL);
  const char *name;

  while (dir && (name = g_dir_read_name (dir)))
    {
      pid_t tid = atoi (name);
      g_autofree char *comm = task_read (tid, "comm");
      g_autofree char *wchan = task_read (tid, "wchan");

      g_string_append_printf (out, "%s%s %s %c %s", out->len ? "; " : "", name, comm ? comm : "?", task_state (tid),
                              wchan && *wchan && strcmp (wchan, "0") ? wchan : "-");
    }
  return g_string_free (out, FALSE);
}

static void
report (gint64 late)
{
  g_autofree char *wchan = task_read (main_tid, "wchan");
  g_autofree char *syscall = task_read (main_tid, "syscall");
  g_autofree char *kernel = task_read (main_tid, "stack");
  g_autofree char *threads = threads_line ();
  g_autoptr (GArray) maps = read_maps ();
  g_autofree char *pc_at = NULL, *scan = NULL;
  g_auto (GStrv) words = syscall ? g_strsplit (syscall, " ", -1) : NULL;
  guint n = words ? g_strv_length (words) : 0;

  /* "nr args… sp pc" in a system call, "-1 sp pc" out of one, "running" */
  if (n >= 3 && g_str_has_prefix (words[n - 2], "0x"))
    {
      guintptr sp = g_ascii_strtoull (words[n - 2], NULL, 16), pc = g_ascii_strtoull (words[n - 1], NULL, 16);

      pc_at = code_at (maps, pc);
      scan = scan_stack (maps, sp);
    }
  g_message ("watchdog: the main loop has not run for %.1f s: its thread (%d) is %c, in %s, system call %s%s%s",
             late / 1e6, (int) main_tid, task_state (main_tid), wchan && *wchan && strcmp (wchan, "0") ? wchan : "-",
             syscall ? syscall : "?", pc_at ? ", at " : "", pc_at ? pc_at : "");
  if (kernel && *kernel)
    {
      g_strdelimit (kernel, "\n", '|');
      g_message ("watchdog: its kernel stack: %s", kernel);
    }
  if (scan)
    g_message ("watchdog: code addresses on its stack: %s", scan);
  g_message ("watchdog: the threads: %s", threads);
}

/* --- the thread */

static gpointer
watch (gpointer data)
{
  gboolean late = FALSE;

  for (;;)
    {
      gint64 now, since, ran;
      guint n = 0;
      gboolean waiting;

      /* nothing to watch: no wakeups at all until a window comes; an idle handed before, not run yet (the main loop
       * was idle too), counts from then */
      g_mutex_lock (&lock);
      if (!holds)
        {
          while (!holds)
            g_cond_wait (&held, &lock);
          asked_at = g_get_monotonic_time ();
          late = FALSE;
        }
      g_mutex_unlock (&lock);
      g_usleep ((gulong) period * 1000);
      now = g_get_monotonic_time ();
      g_mutex_lock (&lock);
      waiting = answered != asked;
      since = asked_at, ran = answered_at;
      if (!waiting)
        n = ++asked, asked_at = now;
      g_mutex_unlock (&lock);
      if (!waiting)
        {
          if (late)
            g_message ("watchdog: the main loop runs again, after %.1f s", (ran - since) / 1e6);
          late = FALSE;
          ping (n);
        }
      else if (!late && now - since >= (gint64) period * 1000)
        {
          late = TRUE;
          report (now - since);
        }
    }
  return NULL;
}

void
vibe_watchdog_hold (void)
{
  g_mutex_lock (&lock);
  if (holds++ == 0)
    g_cond_signal (&held);
  g_mutex_unlock (&lock);
}

void
vibe_watchdog_release (void)
{
  g_mutex_lock (&lock);
  g_warn_if_fail (holds > 0);
  if (holds)
    holds--;
  g_mutex_unlock (&lock);
}

void
vibe_watchdog_start (guint period_ms)
{
  static gsize started;
  GThread *thread;

  if (!g_once_init_enter (&started))
    return;
  period = period_ms ? period_ms : VIBE_WATCHDOG_MS;
  main_tid = gettid ();
  asked_at = answered_at = g_get_monotonic_time ();
  thread = g_thread_try_new ("vibe-watchdog", watch, NULL, NULL);
  if (thread)
    g_thread_unref (thread);
  g_once_init_leave (&started, 1);
}
