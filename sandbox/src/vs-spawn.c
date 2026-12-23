/* flatpak-spawn inside an app's sandbox (vs-bwrap.h lays it read-only over /usr/bin there).
 *
 * The sandbox looks like Flatpak's (/.flatpak-info), and some libraries then start their helpers through Flatpak's
 * flatpak-spawn rather than in a bubblewrap of their own. glycin does: GdkPixbuf and GTK hand every image but PNG and
 * JPEG to it (the icons of GTK 3's and GTK 4's themes are SVG), and in Flatpak it starts its decoder with
 * `flatpak-spawn --sandbox --watch-bus --directory=/ --forward-fd=N prlimit … glycin-svg --dbus-fd N`, its
 * environment cleared, so glibc looks for flatpak-spawn in /bin and /usr/bin only. With no flatpak-spawn there, no
 * image loads: GTK 3 aborts the app on the first icon it cannot draw (LibreOffice, 12-19), GTK 4 apps show none.
 *
 * Here there is no Flatpak portal to ask and no host to reach. The command runs in this same sandbox, which is all the
 * app may have anyway (a sandbox inside it is what --sandbox asks for: the app's own is that). What it is asked:
 *   --directory=DIR   the command starts there
 *   --forward-fd=FD   FD stays open for it
 *   --clear-env       an empty environment, then
 *   --env=VAR=VALUE   VAR set (--unset-env=VAR: taken out)
 *   --sandbox, --watch-bus, --no-network, --sandbox-expose…, --sandbox-flag=…, --expose-pids, --share-pids,
 *   --latest-version, --verbose   nothing more to do here (the network is the app's: none without its permission)
 *   --host, --app-path=, --usr-path=   refused: nothing outside the sandbox, no other /app or /usr
 * Options end at "--" or at the first argument that is not one, as flatpak-spawn's do. The exit status is the
 * command's; 127 when it cannot be started, 1 for an option refused or not known. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *const ignored[] = {
  "--sandbox", "--watch-bus", "--no-network", "--expose-pids", "--share-pids", "--latest-version", "--verbose", "-v",
  NULL,
};
/* ignored, with a value (--name=value or --name value) */
static const char *const ignored_value[] = {
  "--sandbox-expose", "--sandbox-expose-ro", "--sandbox-expose-path", "--sandbox-expose-path-ro", "--sandbox-flag",
  NULL,
};
static const char *const refused[] = { "--host", "--app-path", "--usr-path", NULL };

static int
in_list (const char *const *list, const char *name, size_t n)
{
  for (int i = 0; list[i]; i++)
    if (strlen (list[i]) == n && !strncmp (list[i], name, n))
      return 1;
  return 0;
}

static int
fail (const char *what, const char *arg)
{
  fprintf (stderr, "flatpak-spawn: %s: %s\n", what, arg);
  return 1;
}

int
main (int argc, char **argv)
{
  int i = 1;
  /* what to do once the options are read: the environment last, so --clear-env clears only what came before */
  int clear = 0;
  const char *dir = NULL;
  char **env_ops = calloc (argc + 1, sizeof *env_ops);
  int n_env = 0;
  if (!env_ops)
    return 1;

  for (; i < argc; i++) {
    const char *arg = argv[i];
    if (!strcmp (arg, "--")) {
      i++;
      break;
    }
    if (arg[0] != '-')
      break;
    if (!strcmp (arg, "--help") || !strcmp (arg, "-h")) {
      printf ("Usage: flatpak-spawn [OPTION…] COMMAND [ARGUMENT…]\n"
              "VibeOS's stand-in: COMMAND runs in this app's sandbox (--directory, --forward-fd, --env, --unset-env,\n"
              "--clear-env); --host is refused.\n");
      return 0;
    }
    const char *eq = strchr (arg, '=');
    size_t n = eq ? (size_t) (eq - arg) : strlen (arg);
    /* the value: after "=", or the next argument */
    const char *value = eq ? eq + 1 : NULL;
    int takes_value = in_list (ignored_value, arg, n) || (n == 11 && !strncmp (arg, "--directory", n))
                      || (n == 12 && !strncmp (arg, "--forward-fd", n)) || (n == 5 && !strncmp (arg, "--env", n))
                      || (n == 11 && !strncmp (arg, "--unset-env", n));
    if (takes_value && !value) {
      if (i + 1 >= argc)
        return fail ("this option needs a value", arg);
      value = argv[++i];
    }
    if (in_list (refused, arg, n))
      return fail ("not in VibeOS's sandbox: an app's commands run in its own sandbox only", arg);
    if (!eq && in_list (ignored, arg, n))
      continue;
    if (in_list (ignored_value, arg, n))
      continue;
    if (!strcmp (arg, "--clear-env")) {
      clear = 1;
      n_env = 0;
      continue;
    }
    if (n == 11 && !strncmp (arg, "--directory", n)) {
      dir = value;
      continue;
    }
    if (n == 12 && !strncmp (arg, "--forward-fd", n)) {
      char *end = NULL;
      errno = 0;
      long fd = strtol (value, &end, 10);
      int flags;
      if (errno || !*value || *end || fd < 0 || fd > 1 << 20 || (flags = fcntl ((int) fd, F_GETFD)) < 0)
        return fail ("no such file descriptor", value);
      fcntl ((int) fd, F_SETFD, flags & ~FD_CLOEXEC);
      continue;
    }
    if (n == 5 && !strncmp (arg, "--env", n)) {
      if (!strchr (value, '=') || value[0] == '=')
        return fail ("--env wants VAR=VALUE", value);
      env_ops[n_env++] = (char *) value;
      continue;
    }
    if (n == 11 && !strncmp (arg, "--unset-env", n)) {
      if (!*value || strchr (value, '='))
        return fail ("--unset-env wants a variable's name", value);
      env_ops[n_env++] = (char *) value;
      continue;
    }
    return fail ("unknown option", arg);
  }
  if (i >= argc) {
    fprintf (stderr, "flatpak-spawn: no command\n");
    return 1;
  }
  if (clear)
    clearenv ();
  for (int k = 0; k < n_env; k++) {
    char *e = env_ops[k];
    char *eq = strchr (e, '=');
    if (eq) {
      *eq = '\0';
      setenv (e, eq + 1, 1);
      *eq = '=';
    } else {
      unsetenv (e);
    }
  }
  if (dir && chdir (dir) < 0) {
    fprintf (stderr, "flatpak-spawn: %s: %s\n", dir, strerror (errno));
    return 127;
  }
  execvp (argv[i], argv + i);
  fprintf (stderr, "flatpak-spawn: %s: %s\n", argv[i], strerror (errno));
  return 127;
}
