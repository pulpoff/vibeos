/*
 * vibeos-set-screen-lock: the screen lock's state as root keeps it, for the user who runs this through pkexec: Swipe,
 * or a PIN or pattern. Swipe is membership of the system group vibeos-swipe. polkit reads the group at every check
 * (45-vibeos-swipe.rules: no prompt to install or uninstall with Swipe), and so do the lock screen and the apps that ask
 * whether the owner has a secret. The user can write no part of it: vibeos.Shell lock-type, in the user's own settings,
 * says only which of the PIN pad or the pattern grid the lock screen shows.
 *
 *   vibeos-set-screen-lock swipe     the current PIN or pattern on stdin, ending in a NUL, checked through PAM (the
 *                                    lock screen's service, "vibeos") with pam_unix's delay after a wrong one; only
 *                                    then does the user join vibeos-swipe
 *   vibeos-set-screen-lock secure    the user leaves vibeos-swipe. That only ever takes a grant away, so no secret
 *
 * Run through pkexec only. polkit's action org.vibeos.set-screen-lock (its exec.path is this program) is granted
 * without a prompt to a process in the active local session and to nothing else (the .policy's defaults and
 * 50-vibeos-set-screen-lock.rules). That is safe because this program trusts nothing from its caller but the secret:
 * the user is the one pkexec names (PKEXEC_UID), never an argument, and never root; Swipe needs the current secret.
 * The group is changed by gpasswd, which locks and rewrites /etc/group and /etc/gshadow as shadow's tools do.
 *
 * Exit status: 0 done (or already so); 1 the secret is wrong (nothing changed); 2 PAM could not run, there is no
 * vibeos-swipe group, or gpasswd failed (nothing changed); 3 a wrong call (not run by pkexec, root, no such user, the
 * input malformed). pkexec itself exits 126 or 127 when polkit refuses.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <security/pam_appl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <syslog.h>
#include <unistd.h>

#define GROUP "vibeos-swipe"
#define SERVICE "vibeos"
#define GPASSWD "/usr/bin/gpasswd"
#define MAX_SECRET 128

enum { DONE = 0, WRONG_SECRET = 1, NOT_DONE = 2, WRONG_CALL = 3 };

static char secret[MAX_SECRET + 1];
static const char *answer;

static void
wipe (void)
{
  explicit_bzero (secret, sizeof secret);
}

static int
converse (int n, const struct pam_message **msg, struct pam_response **resp, void *data)
{
  struct pam_response *r;

  if (n <= 0 || !(r = calloc (n, sizeof *r)))
    return PAM_BUF_ERR;
  for (int i = 0; i < n; i++) {
    switch (msg[i]->msg_style) {
    case PAM_PROMPT_ECHO_OFF:
      if (!answer || !(r[i].resp = strdup (answer)))
        goto fail;
      break;
    case PAM_ERROR_MSG:
    case PAM_TEXT_INFO:
      if (msg[i]->msg)
        fprintf (stderr, "%s\n", msg[i]->msg);
      break;
    default:
      /* asked for something typed in the clear (the user name is set already): there is nothing to answer with */
      goto fail;
    }
  }
  *resp = r;
  return PAM_SUCCESS;

fail:
  for (int i = 0; i < n; i++) {
    if (r[i].resp) {
      explicit_bzero (r[i].resp, strlen (r[i].resp));
      free (r[i].resp);
    }
  }
  free (r);
  return PAM_CONV_ERR;
}

/* the secret from stdin: 1 to 127 bytes and a NUL, nothing after it */
static int
read_secret (void)
{
  size_t len = 0;
  ssize_t got;

  while (len < sizeof secret && (got = read (STDIN_FILENO, secret + len, sizeof secret - len)) != 0) {
    if (got < 0) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    len += got;
  }
  if (len < 2 || len == sizeof secret)
    return -1;
  const char *nul = memchr (secret, '\0', len);
  return nul == secret + len - 1 ? 0 : -1;
}

/* whether @user is listed in vibeos-swipe; -1 when there is no such group */
static int
is_member (const char *user)
{
  struct group *gr = getgrnam (GROUP);

  if (!gr)
    return -1;
  for (char **m = gr->gr_mem; m && *m; m++)
    if (!strcmp (*m, user))
      return 1;
  return 0;
}

/* gpasswd -a or -d @user, with nothing of the caller's environment */
static int
gpasswd (const char *flag, const char *user)
{
  char *const argv[] = { "gpasswd", (char *) flag, (char *) user, GROUP, NULL };
  char *const envp[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "LC_ALL=C", NULL };
  int status;
  pid_t pid = fork ();

  if (pid < 0)
    return -1;
  if (pid == 0) {
    int null = open ("/dev/null", O_RDWR);
    if (null >= 0) {
      dup2 (null, STDIN_FILENO);
      dup2 (null, STDOUT_FILENO);
    }
    execve (GPASSWD, argv, envp);
    _exit (127);
  }
  while (waitpid (pid, &status, 0) < 0)
    if (errno != EINTR)
      return -1;
  return WIFEXITED (status) && WEXITSTATUS (status) == 0 ? 0 : -1;
}

/* the user in (want 1) or out of (want 0) vibeos-swipe, and checked to be so */
static int
set_member (const char *user, int want)
{
  int now = is_member (user);

  if (now < 0) {
    fprintf (stderr, "vibeos-set-screen-lock: there is no group %s\n", GROUP);
    return NOT_DONE;
  }
  if (now == want)
    return DONE;
  if (gpasswd (want ? "-a" : "-d", user) < 0 || is_member (user) != want) {
    fprintf (stderr, "vibeos-set-screen-lock: gpasswd could not %s %s %s\n", want ? "add" : "remove", user,
             want ? "to " GROUP : "from " GROUP);
    return NOT_DONE;
  }
  syslog (LOG_AUTHPRIV | LOG_NOTICE, "screen lock of %s: %s", user, want ? "Swipe (no secret)" : "PIN or pattern");
  return DONE;
}

int
main (int argc, char **argv)
{
  const char *caller = getenv ("PKEXEC_UID");
  char *end;
  unsigned long uid;
  struct passwd *pw;
  char user[256];
  struct pam_conv conv = { converse, NULL };
  pam_handle_t *pam = NULL;
  int rc, swipe;

  if (argc != 2 || (strcmp (argv[1], "swipe") && strcmp (argv[1], "secure")) || getuid () != 0 || !caller || !*caller) {
    fprintf (stderr, "%s: run by VibeOS Settings through pkexec: swipe (the secret on stdin) or secure\n", argv[0]);
    return WRONG_CALL;
  }
  swipe = !strcmp (argv[1], "swipe");
  errno = 0;
  uid = strtoul (caller, &end, 10);
  if (errno || *end || uid == 0 || uid > (unsigned long) (uid_t) -2 || !(pw = getpwuid ((uid_t) uid))
      || strlen (pw->pw_name) >= sizeof user) {
    fprintf (stderr, "%s: not for this user\n", argv[0]);
    return WRONG_CALL;
  }
  strcpy (user, pw->pw_name);
  openlog ("vibeos-set-screen-lock", LOG_PID, LOG_AUTHPRIV);

  if (!swipe)
    return set_member (user, 0);

  /* the secret stays out of swap and is wiped on the way out */
  mlock (secret, sizeof secret);
  atexit (wipe);
  if (read_secret () < 0) {
    fprintf (stderr, "%s: the input is not a secret ending in a NUL\n", argv[0]);
    return WRONG_CALL;
  }
  if (is_member (user) < 0) {
    fprintf (stderr, "%s: there is no group %s\n", argv[0], GROUP);
    return NOT_DONE;
  }

  rc = pam_start (SERVICE, user, &conv, &pam);
  if (rc != PAM_SUCCESS) {
    fprintf (stderr, "%s: PAM: %s\n", argv[0], pam_strerror (pam, rc));
    return NOT_DONE;
  }
  pam_set_item (pam, PAM_RUSER, user);
  answer = secret;
  rc = pam_authenticate (pam, PAM_DISALLOW_NULL_AUTHTOK);
  if (rc == PAM_SUCCESS)
    rc = pam_acct_mgmt (pam, 0);
  answer = NULL;
  pam_end (pam, rc);
  wipe ();
  if (rc == PAM_AUTH_ERR || rc == PAM_USER_UNKNOWN || rc == PAM_MAXTRIES) {
    syslog (LOG_AUTHPRIV | LOG_NOTICE, "screen lock of %s: Swipe refused, the PIN or pattern was wrong", user);
    return WRONG_SECRET;
  }
  if (rc != PAM_SUCCESS) {
    fprintf (stderr, "%s: PAM: %s\n", argv[0], pam_strerror (NULL, rc));
    return NOT_DONE;
  }
  return set_member (user, 1);
}
