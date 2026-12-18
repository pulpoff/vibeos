/*
 * vibeos-set-own-password: changes the calling user's own password, after checking the current one, for VibeOS
 * Settings' "Set PIN" and "Set pattern". It does what passwd(1) does, without passwd's length and similarity rules
 * for a user (a PIN is four digits) and without a terminal.
 *
 * Run through pkexec only. polkit's action org.vibeos.set-own-password (its exec.path is this program) is granted
 * without a prompt to a process in the active local session and to nothing else (the .policy's defaults and
 * 50-vibeos-set-own-password.rules), so nothing about it is a password text box: Settings has already asked for the
 * current PIN or pattern on its own page. That grant is safe because this program trusts nothing from its caller but
 * the two secrets:
 *
 *   - the user is the one pkexec names (PKEXEC_UID), never an argument; root's own password is refused;
 *   - the current secret is checked through PAM (the vibeos-set-own-password service: the lock screen's stack,
 *     common-auth and common-account) before anything changes, with pam_unix's delay after a wrong one;
 *   - the new one is set by pam_chauthtok as root, through pam_unix alone (the service's password stage), so the
 *     shadow file is written the way passwd writes it;
 *   - a new PIN or pattern is a secure screen lock: before the password changes, the user leaves vibeos-swipe, root's
 *     state for the Swipe lock (vibeos-set-screen-lock), by gpasswd. Should that fail, nothing changes; should PAM
 *     then not set the new password, the lock is secure with the current one, which the user has just entered.
 *
 * So whoever can run it can do nothing that passwd does not let them do already, given the current secret.
 *
 * The new password's form, the one argument ("pin" or "pattern", from Settings), is kept as root keeps the rest, in
 * FORM_DIR/USER (root's, 0644): how the lock screen and the admin prompts ask for the password (extension/secret.js),
 * which the user's own vibeos.Shell lock-type said alone until now, and could say wrongly. It is written once the
 * password is the new one, and removed when that one comes without a form (an older caller): an unknown form is
 * asked for in a password field. Swipe (vibeos-set-screen-lock) keeps the password, and so the file.
 *
 * Input, on stdin: the current secret, a NUL, the new one, a NUL; nothing else, each 1 to 127 bytes.
 * Exit status: 0 changed; 1 the current secret is wrong (nothing changed); 2 PAM did not change it; 3 a wrong call
 * (not run by pkexec, root, no such user, the input malformed); 4 the screen lock could not leave Swipe (nothing
 * changed). pkexec itself exits 126 or 127 when polkit refuses.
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
#include <sys/stat.h>
#include <sys/wait.h>
#include <syslog.h>
#include <unistd.h>

#define SERVICE "vibeos-set-own-password"
#define MAX_SECRET 128
#define SWIPE_GROUP "vibeos-swipe"
#define GPASSWD "/usr/bin/gpasswd"
#define FORM_DIR "/var/lib/vibeos/screen-lock"

enum { CHANGED = 0, WRONG_CURRENT = 1, NOT_CHANGED = 2, WRONG_CALL = 3, STILL_SWIPE = 4 };

/* both secrets as read, and the one the conversation answers with now (the current one while authenticating, the new
 * one while changing) */
static char input[2 * MAX_SECRET + 1];
static const char *answer;

static void
wipe (void)
{
  explicit_bzero (input, sizeof input);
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
      /* "Password:", "New password:", "Retype new password:" */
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

/* the user out of vibeos-swipe (there is no such group, or the user is not in it: nothing to do); -1 when gpasswd
 * failed and the user is still in it */
static int
leave_swipe (const char *user)
{
  char *const argv[] = { "gpasswd", "-d", (char *) user, SWIPE_GROUP, NULL };
  char *const envp[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "LC_ALL=C", NULL };
  struct group *gr = getgrnam (SWIPE_GROUP);
  int member = 0, status;
  pid_t pid;

  for (char **m = gr ? gr->gr_mem : NULL; m && *m; m++)
    member |= !strcmp (*m, user);
  if (!member)
    return 0;
  if ((pid = fork ()) < 0)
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
  if (!WIFEXITED (status) || WEXITSTATUS (status) != 0)
    return -1;
  gr = getgrnam (SWIPE_GROUP);
  for (char **m = gr ? gr->gr_mem : NULL; m && *m; m++)
    if (!strcmp (*m, user))
      return -1;
  syslog (LOG_AUTHPRIV | LOG_NOTICE, "screen lock of %s: PIN or pattern, no longer Swipe", user);
  return 0;
}

/* the two secrets from stdin into `input`; the second one's offset in `second` */
static int
read_secrets (size_t *second)
{
  size_t len = 0;
  ssize_t got;

  while (len < sizeof input && (got = read (STDIN_FILENO, input + len, sizeof input - len)) != 0) {
    if (got < 0) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    len += got;
  }
  if (len == sizeof input)
    return -1;                  /* longer than two secrets can be */
  /* "current\0new\0": the first NUL ends the current one, the second ends the input */
  const char *nul = memchr (input, '\0', len);
  if (!nul || nul == input || nul - input >= MAX_SECRET)
    return -1;
  *second = nul - input + 1;
  size_t rest = len - *second;
  const char *end = memchr (input + *second, '\0', rest);
  if (!end || end == input + *second || end != input + len - 1 || (size_t) (end - (input + *second)) >= MAX_SECRET)
    return -1;
  return 0;
}

/* @form ("pin", "pattern", or NULL: unknown) kept for @user in FORM_DIR, written to a new file and renamed over the
 * old one; NULL removes it. Its directories are made root's, 0755. -1 when it could not be kept */
static int
keep_form (const char *user, const char *form)
{
  char path[sizeof FORM_DIR + 256 + 8], tmp[sizeof path + 8];
  int fd, ok;

  snprintf (path, sizeof path, "%s/%s", FORM_DIR, user);
  if (!form)
    return unlink (path) == 0 || errno == ENOENT ? 0 : -1;
  if ((mkdir ("/var/lib/vibeos", 0755) < 0 && errno != EEXIST) || (mkdir (FORM_DIR, 0755) < 0 && errno != EEXIST))
    return -1;
  snprintf (tmp, sizeof tmp, "%s.new", path);
  fd = open (tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
  if (fd < 0)
    return -1;
  ok = dprintf (fd, "%s\n", form) > 0 && fchmod (fd, 0644) == 0 && fsync (fd) == 0;
  ok = close (fd) == 0 && ok;
  if (!ok || rename (tmp, path) < 0) {
    unlink (tmp);
    return -1;
  }
  return 0;
}

int
main (int argc, char **argv)
{
  const char *caller = getenv ("PKEXEC_UID");
  char *end;
  unsigned long uid;
  struct passwd *pw;
  char user[256];
  size_t second;
  struct pam_conv conv = { converse, NULL };
  pam_handle_t *pam = NULL;
  const char *form = argc == 2 ? argv[1] : NULL;
  int rc, status;

  if (argc > 2 || (form && strcmp (form, "pin") && strcmp (form, "pattern")) || getuid () != 0 || !caller || !*caller) {
    fprintf (stderr, "%s: run by VibeOS Settings through pkexec, with the secrets on stdin and pin or pattern\n",
             argv[0]);
    return WRONG_CALL;
  }
  errno = 0;
  uid = strtoul (caller, &end, 10);
  if (errno || *end || uid == 0 || uid > (unsigned long) (uid_t) -2 || !(pw = getpwuid ((uid_t) uid))
      || strlen (pw->pw_name) >= sizeof user) {
    fprintf (stderr, "%s: not for this user\n", argv[0]);
    return WRONG_CALL;
  }
  strcpy (user, pw->pw_name);
  openlog ("vibeos-set-own-password", LOG_PID, LOG_AUTHPRIV);

  /* the secrets stay out of swap and are wiped on the way out */
  mlock (input, sizeof input);
  atexit (wipe);
  if (read_secrets (&second) < 0) {
    fprintf (stderr, "%s: the input is not two secrets, each ending in a NUL\n", argv[0]);
    return WRONG_CALL;
  }

  rc = pam_start (SERVICE, user, &conv, &pam);
  if (rc != PAM_SUCCESS) {
    fprintf (stderr, "%s: PAM: %s\n", argv[0], pam_strerror (pam, rc));
    return NOT_CHANGED;
  }
  pam_set_item (pam, PAM_RUSER, user);

  answer = input;
  rc = pam_authenticate (pam, PAM_DISALLOW_NULL_AUTHTOK);
  if (rc == PAM_SUCCESS) {
    rc = pam_acct_mgmt (pam, 0);
    /* an expired password is what is being changed */
    if (rc == PAM_NEW_AUTHTOK_REQD)
      rc = PAM_SUCCESS;
    status = rc == PAM_SUCCESS ? CHANGED : NOT_CHANGED;
  } else {
    status = WRONG_CURRENT;
  }

  if (status == CHANGED && leave_swipe (user) < 0) {
    fprintf (stderr, "%s: the screen lock is still Swipe (gpasswd could not take %s out of %s)\n", argv[0], user,
             SWIPE_GROUP);
    status = STILL_SWIPE;
  }
  if (status == CHANGED) {
    answer = input + second;
    rc = pam_chauthtok (pam, PAM_SILENT);
    if (rc != PAM_SUCCESS) {
      fprintf (stderr, "%s: PAM: %s\n", argv[0], pam_strerror (pam, rc));
      status = NOT_CHANGED;
    }
  }
  answer = NULL;
  pam_end (pam, rc);
  wipe ();
  /* the password is the new one: its form with it. Not kept is no failure of the change: the prompts ask in a
   * password field then, and the lock screen as lock-type says */
  if (status == CHANGED) {
    if (keep_form (user, form) < 0)
      fprintf (stderr, "%s: %s/%s: %s\n", argv[0], FORM_DIR, user, strerror (errno));
    else
      syslog (LOG_NOTICE, "the password of %s is now a %s", user, form ? form : "secret of unknown form");
  }
  return status;
}
