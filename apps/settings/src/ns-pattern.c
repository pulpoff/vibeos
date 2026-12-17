/*
 * "Set pattern" / "Set PIN" (Lock screen): draw an unlock pattern, draw it again to confirm, and it becomes
 * the user's password: the dots joined in order as digits ("1478"), which VibeOS's lock screen (keyguard.js,
 * bouncer.js) hands vibeos-auth, and vibeos-auth to PAM, when the same pattern is drawn there. The current pattern (or
 * PIN/password) comes first, on this page, checked through PAM like the lock screen does (as Android asks for the
 * current PIN before a new one). The password is then set by vibeos-set-own-password, run through pkexec: polkit lets
 * the active local session run that helper, and only it, without a prompt, and the helper checks the current secret
 * through PAM again before PAM sets the new one (see vibeos-set-own-password.c). No polkit text prompt, which
 * AccountsService's SetPassword brought up (auth_admin) and which wanted the pattern typed as digits.
 * The login keyring then gets the same password (vibeos-keyring-rekey), so that
 * unlocking the lock screen unlocks it too (pam_gnome_keyring) and apps find their secrets. A PIN (or a password)
 * goes the same way, typed instead of drawn: on the lock screen's PIN pad, not the keyboard (owner, 2026-11-12: the
 * current PIN and a new one are typed on "the same numeric keyboard like on lock screen", the phone's first password
 * being a PIN). A current password that is not digits still has a text field, behind "Use password".
 *
 * Swipe (ns_pattern_dialog_present_swipe) asks for the current PIN or pattern only, on the same page, and hands it to
 * vibeos-set-screen-lock through pkexec, which checks it through PAM again and puts the user in the group
 * vibeos-swipe: root's state for Swipe, which polkit follows (no prompt to install or uninstall software) and every
 * reader of "is the screen lock secure" too (ns_screen_lock_swipe ()). The password stays: a PIN or pattern set again
 * later asks for it first. A new PIN or pattern takes the user out of that group again (vibeos-set-own-password).
 *
 * lock-type (vibeos.Shell: how the lock screen asks, the pattern or the PIN pad) is written here, the moment the root
 * side said yes to a new PIN or pattern: from then on the password has that form, whatever becomes of this page or of
 * the keyring's step. While the helpers run the page cannot be closed (Back waits), and it closes when they are done,
 * back on the page it was opened from; when they said no it stays, with why. The second entry of a new PIN or
 * pattern confirms it as soon as it is the first one again; one that is not starts both over, as a first entry
 * mistyped (or a digit the pad missed) could never be confirmed and the page stayed on the second entry for good.
 *
 * The login keyring follows, in both directions, and only once the root side said yes (ns-lockstep.c): with Swipe it
 * has no password (vibeos-keyring-rekey --new-empty: nothing at the lock screen would unlock it, so apps would ask for
 * the old PIN in a text field), and a PIN or pattern set again gives it that one (--current-empty). A rekey that fails
 * leaves the keyring with the password it had, which the owner knows: the PIN or pattern just entered, or none.
 *
 * Taken from a Mobile Settings plugin written for the Poco X3 (ms-plugin-surya), VibeOS's author's own code. It was
 * GPL-3.0-or-later there because Phosh's Mobile Settings loaded it; its author relicensed it here (2026-12-17).
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */



#include "ns-pattern.h"
#include "ns-caps.h"
#include "ns-dots.h"
#include "ns-lockstep.h"
#include "ns-touches.h"
#include "ns-ui.h"

#include <grp.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <security/pam_appl.h>
#include <stdlib.h>
#include <string.h>
#include <string.h>
#include <unistd.h>

#define MIN_DOTS 4
#define MIN_PIN 4

/* the lock screen's PIN pad (extension/bouncer.js), in px: 3 x 4 squircle keys (|x|^4 + |y|^4, squarer pressed) */
#define PAD_KEY 68.0
#define PAD_COLUMN 96.0
#define PAD_ROW 82.0
#define PAD_DIGIT_PX 30
#define PAD_KEYS 12
static const char *const pad_keys[PAD_KEYS] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "delete", "0", "enter" };

typedef enum {
  STAGE_CURRENT,
  STAGE_DRAW,
  STAGE_CONFIRM,
} Stage;

typedef struct {
  GtkWidget      *dialog;       /* the page it is on */
  GtkWidget      *area;
  GtkWidget      *entry;        /* a current password that is not digits ("Use password") */
  GtkWidget      *pad;          /* the PIN pad: a current PIN, a new one */
  GtkWidget      *dots;         /* what the pad typed, as dots */
  GtkWidget      *use_text;     /* the current password in a text field instead */
  gboolean        text_mode;
  char            typed[128];
  guint           typed_len;
  NsTouches       touches;      /* the pad's fingers (and the mouse), each on the key it landed on */
  gboolean        current_is_pattern;
  char            current[128];
  GtkWidget      *message;
  GtkWidget      *cancel;
  GtkWidget      *next;
  Stage           stage;
  gboolean        pin;          /* a PIN typed, not a pattern drawn */
  gboolean        swipe;        /* the current secret only, for Swipe */
  char            seq[10];
  guint           len;
  char            first[128];
  double          x, y;
  double          sx, sy;       /* where the stroke began */
  gboolean        drawing;
  gboolean        error;
  gboolean        done;
  gboolean        reported;     /* the callback has had its answer */
  gboolean        running;      /* the check or the helpers: their answer comes to this dialog */
  gboolean        closed;       /* the page went while they ran: their answer frees the dialog */
  GSettings      *shell;        /* vibeos.Shell (lock-type), or NULL without its schema */
  const char     *title;        /* the page's own title: "Set PIN", "Set pattern", "Swipe" */
  NsPatternDone   callback;
  NsPatternSecret secret_callback;  /* Fingerprint's: the new secret itself */
  NsPatternBefore before;       /* Swipe's step of the caller's own, before the screen lock changes */
  gboolean        before_done;  /* ... and it said go on */
  gpointer        user_data;
} PatternDialog;


static void
geometry (GtkWidget *w, double *x0, double *y0, double *cell)
{
  double width = gtk_widget_get_width (w), height = gtk_widget_get_height (w);
  double side = MIN (width, height);

  *cell = side / 3.0;
  *x0 = (width - side) / 2.0;
  *y0 = (height - side) / 2.0;
}


static void
dot_center (GtkWidget *w, guint dot, double *cx, double *cy)
{
  double x0, y0, cell;

  geometry (w, &x0, &y0, &cell);
  *cx = x0 + cell * (dot % 3) + cell / 2.0;
  *cy = y0 + cell * (dot / 3) + cell / 2.0;
}


static gboolean
has_dot (PatternDialog *pd, guint dot)
{
  for (guint i = 0; i < pd->len; i++) {
    if (pd->seq[i] == '1' + dot)
      return TRUE;
  }
  return FALSE;
}


/* as on the lock screen: a dot passed over on the way joins the pattern first, and each dot the finger reaches gives
 * the lock screen's tick (ns-dots.c), whether the pattern drawn is the current one, a new one or its confirmation */
static void
hit (PatternDialog *pd, double x, double y)
{
  double x0, y0, cell;

  geometry (pd->area, &x0, &y0, &cell);
  for (guint dot = 0; dot < 9; dot++) {
    double cx, cy;

    dot_center (pd->area, dot, &cx, &cy);
    if (hypot (x - cx, y - cy) > cell * 0.3 || has_dot (pd, dot))
      continue;
    g_autoptr (GDBusConnection) session = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
    ns_dots_reach (session, "vibeos.Settings", pd->seq, &pd->len, dot);
    return;
  }
}


static void
draw_func (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  PatternDialog *pd = data;
  GtkWidget *w = GTK_WIDGET (area);
  double x0, y0, cell, cx, cy;
  GdkRGBA fg;

  geometry (w, &x0, &y0, &cell);
  gtk_widget_get_color (w, &fg);
  GdkRGBA line = vibeos_color_alpha (pd->error ? VIBEOS_ERROR : VIBEOS_PRIMARY, 0.9f);
  GdkRGBA on_dot = vibeos_color (pd->error ? VIBEOS_ERROR : VIBEOS_PRIMARY);
  if (pd->len > 0) {
    gdk_cairo_set_source_rgba (cr, &line);
    cairo_set_line_width (cr, cell * 0.05);
    cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
    for (guint i = 0; i < pd->len; i++) {
      dot_center (w, pd->seq[i] - '1', &cx, &cy);
      if (i == 0)
        cairo_move_to (cr, cx, cy);
      else
        cairo_line_to (cr, cx, cy);
    }
    if (pd->drawing)
      cairo_line_to (cr, pd->x, pd->y);
    cairo_stroke (cr);
  }
  for (guint dot = 0; dot < 9; dot++) {
    gboolean on = has_dot (pd, dot);

    dot_center (w, dot, &cx, &cy);
    if (on)
      gdk_cairo_set_source_rgba (cr, &on_dot);
    else
      cairo_set_source_rgba (cr, fg.red, fg.green, fg.blue, 0.85);
    cairo_arc (cr, cx, cy, cell * (on ? 0.08 : 0.055), 0, 2 * G_PI);
    cairo_fill (cr);
  }
}


static gboolean
pad_shown (PatternDialog *pd)
{
  return pd->stage == STAGE_CURRENT ? !pd->current_is_pattern && !pd->text_mode : pd->pin;
}


/* the PIN or password typed: on the pad, or in the text field */
static const char *
typed_text (PatternDialog *pd)
{
  return pad_shown (pd) ? pd->typed : gtk_editable_get_text (GTK_EDITABLE (pd->entry));
}


static void
clear_typed (PatternDialog *pd)
{
  memset (pd->typed, 0, sizeof pd->typed);
  pd->typed_len = 0;
  gtk_editable_set_text (GTK_EDITABLE (pd->entry), "");
  gtk_widget_queue_draw (pd->dots);
}


static void update_next (PatternDialog *pd);
static void mismatch (PatternDialog *pd);
static void on_next (PatternDialog *pd);


static void
set_stage (PatternDialog *pd, Stage stage)
{
  pd->stage = stage;
  pd->len = 0;
  pd->seq[0] = '\0';
  pd->error = FALSE;
  gboolean draw = stage == STAGE_CURRENT ? pd->current_is_pattern : !pd->pin;
  gboolean pad = pad_shown (pd);
  gtk_widget_set_visible (pd->area, draw);
  gtk_widget_set_visible (pd->pad, pad);
  gtk_widget_set_visible (pd->dots, pad);
  gtk_widget_set_visible (pd->entry, !draw && !pad);
  gtk_widget_set_visible (pd->use_text, stage == STAGE_CURRENT && !pd->current_is_pattern);
  gtk_button_set_label (GTK_BUTTON (pd->use_text), pd->text_mode ? _("Use the PIN pad") : _("Use password"));
  clear_typed (pd);
  /* the current secret's step says so in the bar, in the form the password has (lock-type): from Swipe or from the
   * other kind too, so that a PIN being set that asks for the pattern first says why */
  ns_page_set_title (pd->dialog, stage != STAGE_CURRENT ? pd->title
                                 : pd->current_is_pattern ? _("Current pattern")
                                 : pd->text_mode        ? _("Current password")
                                                        : _("Current PIN"));
  if (stage == STAGE_CURRENT) {
    gtk_label_set_text (GTK_LABEL (pd->message),
                        pd->current_is_pattern ? _("Draw your current pattern.")
                        : pd->text_mode        ? _("Enter your current password.")
                                               : _("Enter your current PIN."));
    gtk_button_set_label (GTK_BUTTON (pd->next), _("Continue"));
    if (!pd->current_is_pattern && pd->text_mode)
      gtk_widget_grab_focus (pd->entry);
  } else if (stage == STAGE_DRAW) {
    gtk_label_set_text (GTK_LABEL (pd->message),
                        pd->pin ? _("Enter a new PIN of at least 4 digits. It becomes your password.")
                                : _("Draw your unlock pattern. It becomes your password: connect at least 4 dots."));
    gtk_button_set_label (GTK_BUTTON (pd->next), _("Continue"));
  } else {
    gtk_label_set_text (GTK_LABEL (pd->message), pd->pin ? _("Enter the PIN again to confirm.")
                                                         : _("Draw the pattern again to confirm."));
    gtk_button_set_label (GTK_BUTTON (pd->next), _("Confirm"));
  }
  gtk_widget_set_sensitive (pd->next, FALSE);
  gtk_widget_queue_draw (pd->area);
}


static void
on_drag_begin (GtkGestureDrag *drag, double x, double y, PatternDialog *pd)
{
  pd->len = 0;
  pd->seq[0] = '\0';
  pd->error = FALSE;
  pd->drawing = TRUE;
  pd->x = pd->sx = x;
  pd->y = pd->sy = y;
  /* the touch is the pattern's: the dialog's own drag (a bottom sheet swipes down to close) took it after the
   * first dot and the pattern ended there */
  gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED);
  gtk_widget_set_sensitive (pd->next, FALSE);
  hit (pd, x, y);
  gtk_widget_queue_draw (pd->area);
}


static void
on_drag_update (GtkGestureDrag *drag, double dx, double dy, PatternDialog *pd)
{
  /* from where drag-begin said the stroke began (the gesture's own start point is there only while it holds its
   * touch, and was read uninitialized otherwise) */
  pd->x = pd->sx + dx;
  pd->y = pd->sy + dy;
  hit (pd, pd->x, pd->y);
  gtk_widget_queue_draw (pd->area);
}


static void
on_drag_end (GtkGestureDrag *drag, double dx, double dy, PatternDialog *pd)
{
  pd->drawing = FALSE;
  if (pd->len == 0)
    return;
  if (pd->stage == STAGE_CURRENT) {
    gtk_widget_set_sensitive (pd->next, TRUE);
  } else if (pd->len < MIN_DOTS) {
    pd->error = TRUE;
    gtk_label_set_text (GTK_LABEL (pd->message), _("Connect at least 4 dots. Try again."));
  } else if (pd->stage == STAGE_CONFIRM && g_strcmp0 (pd->seq, pd->first) != 0) {
    mismatch (pd);
  } else if (pd->stage == STAGE_CONFIRM) {
    /* the same pattern again: confirmed as the finger lifts, without Confirm */
    gtk_widget_set_sensitive (pd->next, TRUE);
    on_next (pd);
  } else {
    gtk_label_set_text (GTK_LABEL (pd->message), _("Pattern recorded."));
    gtk_widget_set_sensitive (pd->next, TRUE);
  }
  gtk_widget_queue_draw (pd->area);
}


/* the callback's answer, once */
static void
report (PatternDialog *pd, gboolean ok)
{
  if (pd->reported)
    return;
  pd->reported = TRUE;
  if (pd->callback)
    pd->callback (ok, pd->user_data);
  /* the new one: the first entry, which the second confirmed (Swipe sets none) */
  if (pd->secret_callback)
    pd->secret_callback (ok && !pd->swipe && pd->first[0] ? pd->first : NULL, pd->user_data);
}


static void
dialog_free (PatternDialog *pd)
{
  g_clear_object (&pd->shell);
  g_free (pd);
}


/* a check or the helpers answered: FALSE when the page went meanwhile (the dialog is freed then, nothing is shown) */
static gboolean
answered (PatternDialog *pd)
{
  pd->running = FALSE;
  if (!pd->closed)
    return TRUE;
  dialog_free (pd);
  return FALSE;
}


static void
finish (PatternDialog *pd, gboolean ok)
{
  if (pd->done)
    return;
  pd->done = TRUE;
  report (pd, ok);
  ns_page_set_busy (pd->dialog, FALSE);
  ns_pop (pd->dialog);
}


/* the helpers' input: the current secret, a NUL, the new one, a NUL (Swipe: the current one and a NUL); wiped when the
 * subprocess is done with it */
#define SECRETS_SIZE (2 * sizeof ((PatternDialog *) 0)->current)

static void
secrets_free (gpointer data)
{
  explicit_bzero (data, SECRETS_SIZE);
  g_free (data);
}


/* --- Swipe: vibeos-set-screen-lock, through pkexec ------------------------------------------------------------ */

int
ns_screen_lock_swipe (void)
{
  struct group *gr = getgrnam (NS_SWIPE_GROUP);
  const char *me = g_get_user_name ();

  if (!gr)
    return -1;
  for (char **m = gr->gr_mem; m && *m; m++)
    if (!g_strcmp0 (*m, me))
      return 1;
  return 0;
}


const char *
ns_screen_lock_form (void)
{
  g_autofree char *path = g_build_filename (NS_SCREEN_LOCK_FORMS, g_get_user_name (), NULL);
  g_autofree char *text = NULL;

  if (!g_file_get_contents (path, &text, NULL, NULL))
    return NULL;
  g_strstrip (text);
  return !strcmp (text, "pin") ? "pin" : !strcmp (text, "pattern") ? "pattern" : NULL;
}


/* the keyring's step started: the root side said yes. A new PIN or pattern is the password from now on, and lock-type
 * says so at once: written here, not once the keyring's step is done too, so that nothing in between (the page
 * closed, the app stopped) leaves the lock screen asking for the password in the form it had ("Change pattern" over
 * a PIN). Swipe leaves it as it is: the kind of the password kept. */
static void
on_keyring_next (gpointer data)
{
  PatternDialog *pd = data;

  if (!pd->swipe && pd->shell)
    g_settings_set_string (pd->shell, "lock-type", pd->pin ? "pin" : "pattern");
  report (pd, TRUE);
  if (!pd->closed)
    gtk_label_set_text (GTK_LABEL (pd->message), _("Moving the keyring to the new password…"));
}


/* the root side said yes: the screen lock changed; the keyring kept the password it had when its step said no */
static void
keyring_followed (int keyring_status)
{
  if (keyring_status != 0)
    g_warning ("The login keyring kept the password it had (vibeos-keyring-rekey: %d)", keyring_status);
}


static void
on_swipe_set (int status, int keyring_status, gpointer data)
{
  PatternDialog *pd = data;

  if (!answered (pd))
    return;
  ns_page_set_busy (pd->dialog, FALSE);
  if (status == 0) {
    keyring_followed (keyring_status);
    finish (pd, TRUE);
    return;
  }
  /* 1: the current secret changed since this page checked it; 126, 127: pkexec, polkit said no. The keyring was left
   * alone. The page asks for the current one again. */
  memset (pd->current, 0, sizeof pd->current);
  set_stage (pd, STAGE_CURRENT);
  pd->error = TRUE;
  gtk_label_set_text (GTK_LABEL (pd->message),
                      status == 1 ? _("The current one was not accepted: nothing changed.")
                      : status == 126 || status == 127
                          ? ns_device_text (_("Only the person using the phone can change it: nothing changed."),
                                            _("Only the person using the tablet can change it: nothing changed."))
                          : _("The screen lock was not changed. Try again."));
  gtk_widget_set_sensitive (pd->cancel, TRUE);
  gtk_widget_set_sensitive (pd->pad, TRUE);
}


/* a copy of @text (at most SECRETS_SIZE: two secrets and two ends) that is wiped when its last reference goes */
static GBytes *
secret_bytes (const char *text, gsize length)
{
  char *mem = g_malloc0 (SECRETS_SIZE);
  g_assert (length <= SECRETS_SIZE);
  memcpy (mem, text, length);
  return g_bytes_new_with_free_func (mem, length, secrets_free, mem);
}


static void before_run (PatternDialog *pd);

/* vibeos-set-screen-lock swipe reads the current secret and a NUL; then the keyring, from the current secret to none
 * (its input: the new password, empty, and the current one, a line each). The caller's own step first, once the
 * helpers can run at all. */
static void
set_swipe (PatternDialog *pd)
{
  const char *lock[] = { "pkexec", NS_SET_SCREEN_LOCK, "swipe", NULL };
  const char *keyring[] = { NS_REKEY, "--new-empty", NULL };
  g_autoptr (GBytes) lock_input = NULL, keyring_input = NULL;
  g_autofree char *pkexec = g_find_program_in_path ("pkexec");
  char line[SECRETS_SIZE];
  size_t current = strlen (pd->current);

  if (!pkexec) {
    gtk_label_set_text (GTK_LABEL (pd->message), _("pkexec is not installed: the screen lock was not changed."));
    return;
  }
  if (pd->before && !pd->before_done) {
    before_run (pd);
    return;
  }
  lock_input = secret_bytes (pd->current, current + 1);
  line[0] = '\n';
  memcpy (line + 1, pd->current, current);
  line[current + 1] = '\n';
  keyring_input = secret_bytes (line, current + 2);
  explicit_bzero (line, sizeof line);
  gtk_widget_set_sensitive (pd->next, FALSE);
  gtk_widget_set_sensitive (pd->cancel, FALSE);
  gtk_widget_set_sensitive (pd->pad, FALSE);
  gtk_label_set_text (GTK_LABEL (pd->message), _("Setting Swipe…"));
  /* the page stays until the answer is in: on_swipe_set writes to it */
  ns_page_set_busy (pd->dialog, TRUE);
  pd->running = TRUE;
  ns_lockstep_run (lock, lock_input, keyring, keyring_input, on_keyring_next, on_swipe_set, pd);
}


/* Swipe's step of the caller's own (the fingerprints deleted), with the current secret accepted: the page waits as it
 * does for the helpers, and ns_pattern_dialog_go_on () answers */
static void
before_run (PatternDialog *pd)
{
  gtk_widget_set_sensitive (pd->next, FALSE);
  gtk_widget_set_sensitive (pd->cancel, FALSE);
  gtk_widget_set_sensitive (pd->pad, FALSE);
  gtk_label_set_text (GTK_LABEL (pd->message), _("Setting Swipe…"));
  ns_page_set_busy (pd->dialog, TRUE);
  pd->running = TRUE;
  pd->before (pd->current, pd, pd->user_data);
}


void
ns_pattern_dialog_go_on (gpointer dialog, gboolean ok)
{
  PatternDialog *pd = dialog;

  if (!answered (pd))
    return;
  ns_page_set_busy (pd->dialog, FALSE);
  if (ok) {
    pd->before_done = TRUE;
    set_swipe (pd);
    return;
  }
  memset (pd->current, 0, sizeof pd->current);
  set_stage (pd, STAGE_CURRENT);
  pd->error = TRUE;
  gtk_label_set_text (GTK_LABEL (pd->message), _("The screen lock was not changed. Try again."));
  gtk_widget_set_sensitive (pd->cancel, TRUE);
  gtk_widget_set_sensitive (pd->pad, TRUE);
}


/* --- setting the password: vibeos-set-own-password, through pkexec ------------------------------------------ */

/* the helpers are done: the page closes, back where it was opened from (the Lock screen page, which shows the new
 * kind), or it stays and says why nothing changed */
static void
on_password_set (int status, int keyring_status, gpointer data)
{
  PatternDialog *pd = data;

  if (!answered (pd))
    return;
  ns_page_set_busy (pd->dialog, FALSE);
  if (status == 0) {
    keyring_followed (keyring_status);
    finish (pd, TRUE);
    return;
  }
  /* 1: the current secret changed since this page checked it (asked for again); 126, 127: pkexec, polkit said no
   * (not the active session on this device); 2: PAM did not set it; 4: still Swipe (the password kept). The keyring
   * was left alone. The new one stays entered: Confirm tries again, Cancel gives up. */
  gtk_widget_set_sensitive (pd->cancel, TRUE);
  gtk_widget_set_sensitive (pd->pad, TRUE);
  if (status == 1) {
    memset (pd->current, 0, sizeof pd->current);
    set_stage (pd, STAGE_CURRENT);
  } else {
    gtk_widget_set_sensitive (pd->next, TRUE);
  }
  pd->error = TRUE;
  gtk_label_set_text (GTK_LABEL (pd->message),
                      status == 1 ? _("The current one was not accepted: nothing changed.")
                      : status == 126 || status == 127
                          ? ns_device_text (_("Only the person using the phone can change it: nothing changed."),
                                            _("Only the person using the tablet can change it: nothing changed."))
                          : _("The password was not changed. Try again."));
  gtk_widget_queue_draw (pd->area);
  gtk_widget_queue_draw (pd->dots);
}


/* vibeos-set-own-password reads the current secret, a NUL, the new one, a NUL; then the keyring, from the current
 * secret (or none, after Swipe) to the new one: the new password and the current one, a line each */
static void
set_password (PatternDialog *pd)
{
  /* the new password's form goes with it: root keeps it, and the lock screen and the admin prompts ask by it */
  const char *lock[] = { "pkexec", NS_SET_PASSWORD, pd->pin ? "pin" : "pattern", NULL };
  /* after Swipe the keyring may have no password: none is tried first, then the current one */
  const char *keyring[] = { NS_REKEY, ns_screen_lock_swipe () > 0 ? "--current-empty" : NULL, NULL };
  g_autoptr (GBytes) lock_input = NULL, keyring_input = NULL;
  g_autofree char *pkexec = g_find_program_in_path ("pkexec");
  char secrets[SECRETS_SIZE];
  size_t current = strlen (pd->current), first = strlen (pd->first);

  if (!pkexec) {
    gtk_label_set_text (GTK_LABEL (pd->message), _("pkexec is not installed: the password was not changed."));
    gtk_widget_set_sensitive (pd->cancel, TRUE);
    return;
  }
  memcpy (secrets, pd->current, current + 1);
  memcpy (secrets + current + 1, pd->first, first + 1);
  lock_input = secret_bytes (secrets, current + 1 + first + 1);
  memcpy (secrets, pd->first, first);
  secrets[first] = '\n';
  memcpy (secrets + first + 1, pd->current, current);
  secrets[first + 1 + current] = '\n';
  keyring_input = secret_bytes (secrets, first + 1 + current + 1);
  explicit_bzero (secrets, sizeof secrets);
  gtk_widget_set_sensitive (pd->next, FALSE);
  gtk_widget_set_sensitive (pd->cancel, FALSE);
  gtk_widget_set_sensitive (pd->pad, FALSE);
  /* the page stays until the answer is in, as for Swipe: on_password_set writes to it. Back while the helper ran
   * closed it and left the password changed (root's step goes on) with lock-type as it was. */
  ns_page_set_busy (pd->dialog, TRUE);
  pd->running = TRUE;
  ns_lockstep_run (lock, lock_input, keyring, keyring_input, on_keyring_next, on_password_set, pd);
}


/* --- the current password, checked as the lock screen checks it ---------------------------------------------- */

static int
pam_answer (int n, const struct pam_message **msg, struct pam_response **resp, void *data)
{
  struct pam_response *r = calloc (n, sizeof *r);

  if (!r)
    return PAM_BUF_ERR;
  for (int i = 0; i < n; i++) {
    if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF || msg[i]->msg_style == PAM_PROMPT_ECHO_ON)
      r[i].resp = strdup (data);
  }
  *resp = r;
  return PAM_SUCCESS;
}


static void
check_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  struct pam_conv conv = { pam_answer, data };
  pam_handle_t *handle = NULL;
  /* the lock screen's own PAM service (vibeos-auth's "vibeos", /etc/pam.d/vibeos), so what unlocks the
   * phone is what is asked for here */
  int rc = pam_start ("vibeos", g_get_user_name (), &conv, &handle);

  if (rc == PAM_SUCCESS)
    rc = pam_authenticate (handle, 0);
  pam_end (handle, rc);
  g_task_return_boolean (task, rc == PAM_SUCCESS);
}


static void
on_checked (GObject *source, GAsyncResult *res, gpointer data)
{
  PatternDialog *pd = data;

  if (!answered (pd))
    return;
  ns_page_set_busy (pd->dialog, FALSE);
  gtk_widget_set_sensitive (pd->cancel, TRUE);
  gtk_widget_set_sensitive (pd->pad, TRUE);
  if (g_task_propagate_boolean (G_TASK (res), NULL)) {
    if (pd->swipe)
      set_swipe (pd);
    else
      set_stage (pd, STAGE_DRAW);
    return;
  }
  memset (pd->current, 0, sizeof pd->current);
  pd->error = TRUE;
  gtk_label_set_text (GTK_LABEL (pd->message),
                      pd->current_is_pattern ? _("That is not your current pattern. Try again.")
                                               : pd->text_mode         ? _("That is not your current password.")
                                                                       : _("That is not your current PIN."));
  clear_typed (pd);
  gtk_widget_queue_draw (pd->area);
}


static void
check_current (PatternDialog *pd)
{
  g_autoptr (GTask) task = g_task_new (NULL, NULL, on_checked, pd);

  g_strlcpy (pd->current, pd->current_is_pattern ? pd->seq : typed_text (pd), sizeof pd->current);
  gtk_widget_set_sensitive (pd->next, FALSE);
  gtk_widget_set_sensitive (pd->cancel, FALSE);
  gtk_widget_set_sensitive (pd->pad, FALSE);
  gtk_label_set_text (GTK_LABEL (pd->message), _("Checking…"));
  /* the page stays until the answer is in: on_checked writes to it */
  ns_page_set_busy (pd->dialog, TRUE);
  pd->running = TRUE;
  g_task_set_task_data (task, g_strdup (pd->current), g_free);
  g_task_run_in_thread (task, check_thread);
}


static void
update_next (PatternDialog *pd)
{
  const char *t = typed_text (pd);
  if (pd->stage == STAGE_CURRENT && !pd->current_is_pattern)
    gtk_widget_set_sensitive (pd->next, *t != '\0');
  else if (pd->stage != STAGE_CURRENT && pd->pin) {
    gboolean digits = strlen (t) >= MIN_PIN && strlen (t) < sizeof pd->first;
    for (const char *c = t; *c; c++)
      digits = digits && g_ascii_isdigit (*c);
    gtk_widget_set_sensitive (pd->next, digits);
  }
}


/* the second entry was not the first: both again. Asked for the second one again instead, a first entry mistyped (or
 * a digit the pad missed) could never be confirmed: the page stayed on the second entry for good. */
static void
mismatch (PatternDialog *pd)
{
  memset (pd->first, 0, sizeof pd->first);
  set_stage (pd, STAGE_DRAW);
  pd->error = TRUE;
  gtk_label_set_text (GTK_LABEL (pd->message), pd->pin ? _("The PINs did not match. Enter a new PIN.")
                                                       : _("The patterns did not match. Draw a new pattern."));
}


static void
on_next (PatternDialog *pd)
{
  gboolean ready = gtk_widget_get_sensitive (pd->next);

  if (pd->stage == STAGE_CURRENT) {
    if (ready)
      check_current (pd);
    return;
  }
  /* ✓ on the pad with too few digits for a PIN: said, not ignored (a second entry that short is not the first) */
  if (!ready && pd->pin && pd->typed_len > 0 && gtk_widget_get_sensitive (pd->pad)) {
    if (pd->stage == STAGE_CONFIRM) {
      mismatch (pd);
    } else {
      pd->error = TRUE;
      gtk_label_set_text (GTK_LABEL (pd->message),
                          _("Enter a new PIN of at least 4 digits. It becomes your password."));
      gtk_widget_queue_draw (pd->dots);
    }
    return;
  }
  if (!ready)
    return;
  if (pd->stage == STAGE_DRAW) {
    g_strlcpy (pd->first, pd->pin ? typed_text (pd) : pd->seq, sizeof pd->first);
    set_stage (pd, STAGE_CONFIRM);
    return;
  }
  if (pd->pin && g_strcmp0 (pd->first, typed_text (pd))) {
    mismatch (pd);
    return;
  }
  gtk_label_set_text (GTK_LABEL (pd->message), pd->pin ? _("Setting the PIN as your password…")
                                                         : _("Setting the pattern as your password…"));
  set_password (pd);
}


/* --- the PIN pad ------------------------------------------------------------------------------------------------ */

/* the lock screen's key click (haptics.js click(): feedbackd's button-released) as the finger lands */
static void
pad_click (void)
{
  g_autoptr (GDBusConnection) session = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  if (session)
    g_dbus_connection_call (session, "org.sigxcpu.Feedback", "/org/sigxcpu/Feedback", "org.sigxcpu.Feedback",
                            "TriggerFeedback", g_variant_new ("(ssa{sv}i)", "vibeos.Settings",
                                                              "button-released", NULL, -1),
                            NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, -1, NULL, NULL, NULL);
}


static void
pad_center (GtkWidget *w, int key, double *cx, double *cy)
{
  *cx = gtk_widget_get_width (w) / 2.0 + (key % 3 - 1) * PAD_COLUMN;
  *cy = PAD_ROW / 2.0 + (key / 3) * PAD_ROW;
}


static int
pad_key_at (GtkWidget *w, double x, double y)
{
  for (int k = 0; k < PAD_KEYS; k++) {
    double cx, cy;
    pad_center (w, k, &cx, &cy);
    if (fabs (x - cx) <= PAD_COLUMN / 2.0 && fabs (y - cy) <= PAD_ROW / 2.0)
      return k;
  }
  return -1;
}


static void
squircle (cairo_t *cr, double cx, double cy, double r, double n)
{
  cairo_new_path (cr);
  for (int i = 0; i < 96; i++) {
    double t = 2 * G_PI * i / 96, c = cos (t), s = sin (t);
    double x = cx + r * copysign (pow (fabs (c), 2 / n), c), y = cy + r * copysign (pow (fabs (s), 2 / n), s);
    if (i == 0)
      cairo_move_to (cr, x, y);
    else
      cairo_line_to (cr, x, y);
  }
  cairo_close_path (cr);
}


static void
pad_draw (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  PatternDialog *pd = data;
  GtkWidget *w = GTK_WIDGET (area);
  GdkRGBA fg;
  gtk_widget_get_color (w, &fg);
  GdkRGBA pressed_fill = vibeos_color (VIBEOS_PRIMARY_CONTAINER), pressed_ink = vibeos_color (VIBEOS_ON_PRIMARY_CONTAINER);
  PangoLayout *layout = gtk_widget_create_pango_layout (w, NULL);
  /* the lock screen's digits: a size that fits the key whatever Font size is, a weight that follows Bold text */
  PangoFontDescription *font = pango_font_description_from_string (vibeos_font_families ("Google Sans Flex"));
  pango_font_description_set_weight (font, vibeos_font_weight (300));
  pango_font_description_set_absolute_size (font, PAD_DIGIT_PX * PANGO_SCALE);
  pango_layout_set_font_description (layout, font);

  for (int k = 0; k < PAD_KEYS; k++) {
    double cx, cy;
    gboolean action = k == 9 || k == 11, pressed = ns_touches_pressed (&pd->touches, k);
    pad_center (w, k, &cx, &cy);
    squircle (cr, cx, cy, PAD_KEY / 2, pressed ? 5 : 4);
    if (pressed)
      gdk_cairo_set_source_rgba (cr, &pressed_fill);
    else
      cairo_set_source_rgba (cr, fg.red, fg.green, fg.blue, action ? 0.10 : 0.14);
    cairo_fill (cr);
    cairo_set_source_rgba (cr, fg.red, fg.green, fg.blue, 1);
    if (k == 9) {
      /* delete: a key cap pointing left, with an x */
      double s = PAD_KEY * 0.16;
      cairo_set_line_width (cr, 2);
      cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
      cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
      cairo_move_to (cr, cx - 1.6 * s, cy);
      cairo_line_to (cr, cx - 0.8 * s, cy - s);
      cairo_line_to (cr, cx + 1.4 * s, cy - s);
      cairo_line_to (cr, cx + 1.4 * s, cy + s);
      cairo_line_to (cr, cx - 0.8 * s, cy + s);
      cairo_close_path (cr);
      cairo_move_to (cr, cx - 0.1 * s, cy - 0.45 * s);
      cairo_line_to (cr, cx + 0.8 * s, cy + 0.45 * s);
      cairo_move_to (cr, cx + 0.8 * s, cy - 0.45 * s);
      cairo_line_to (cr, cx - 0.1 * s, cy + 0.45 * s);
      cairo_stroke (cr);
    } else if (k == 11) {
      /* enter: a tick */
      double s = PAD_KEY * 0.16;
      cairo_set_line_width (cr, 2.5);
      cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
      cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
      cairo_move_to (cr, cx - 1.1 * s, cy + 0.05 * s);
      cairo_line_to (cr, cx - 0.3 * s, cy + 0.85 * s);
      cairo_line_to (cr, cx + 1.2 * s, cy - 0.75 * s);
      cairo_stroke (cr);
    } else {
      int tw, th;
      if (pressed)
        gdk_cairo_set_source_rgba (cr, &pressed_ink);
      pango_layout_set_text (layout, pad_keys[k], -1);
      pango_layout_get_pixel_size (layout, &tw, &th);
      cairo_move_to (cr, cx - tw / 2.0, cy - th / 2.0);
      pango_cairo_show_layout (cr, layout);
    }
  }
  pango_font_description_free (font);
  g_object_unref (layout);
}


static void
dots_draw (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  PatternDialog *pd = data;
  GdkRGBA fg;
  gtk_widget_get_color (GTK_WIDGET (area), &fg);
  double step = 18, r = 5, x0 = width / 2.0 - (pd->typed_len - 1) * step / 2.0;
  cairo_set_source_rgba (cr, fg.red, fg.green, fg.blue, 1);
  for (guint i = 0; i < pd->typed_len; i++) {
    cairo_arc (cr, x0 + i * step, height / 2.0, r, 0, 2 * G_PI);
    cairo_fill (cr);
  }
}


static void
pad_key (PatternDialog *pd, int k)
{
  if (!gtk_widget_get_sensitive (pd->pad))
    return;
  if (k == 9) {
    if (pd->typed_len > 0)
      pd->typed[--pd->typed_len] = '\0';
  } else if (k == 11) {
    on_next (pd);
    return;
  } else if (pd->typed_len < 16) {
    pd->typed[pd->typed_len++] = pad_keys[k][0];
    pd->typed[pd->typed_len] = '\0';
  }
  pd->error = FALSE;
  gtk_widget_queue_draw (pd->dots);
  update_next (pd);
  /* the second entry is the first one again: confirmed as its last digit is typed, without Confirm */
  if (pd->stage == STAGE_CONFIRM && pd->pin && k != 9 && !g_strcmp0 (pd->typed, pd->first))
    on_next (pd);
}


/* The pad's fingers, each its own (ns-touches.h): a second one landing before the first lifts is a press of its own,
 * where a click gesture, which follows one at a time, lost it. Touches come here; the mouse through the click gesture
 * below. */
static char pad_mouse;          /* the mouse's id among the fingers */

/* @event's position over the pad */
static gboolean
pad_point (PatternDialog *pd, GdkEvent *event, double *x, double *y)
{
  GtkNative *native = gtk_widget_get_native (pd->pad);
  double ex, ey, sx, sy;
  graphene_point_t p;

  if (!native || !gdk_event_get_position (event, &ex, &ey))
    return FALSE;
  gtk_native_get_surface_transform (native, &sx, &sy);
  if (!gtk_widget_compute_point (GTK_WIDGET (native), pd->pad, &GRAPHENE_POINT_INIT ((float) (ex - sx),
                                                                                     (float) (ey - sy)), &p))
    return FALSE;
  *x = p.x;
  *y = p.y;
  return TRUE;
}

static gboolean
pad_touch (GtkEventControllerLegacy *legacy, GdkEvent *event, PatternDialog *pd)
{
  GdkEventType type = gdk_event_get_event_type (event);
  GdkEventSequence *finger = gdk_event_get_event_sequence (event);
  double x, y;
  int k = -1;

  if (type != GDK_TOUCH_BEGIN && type != GDK_TOUCH_UPDATE && type != GDK_TOUCH_END && type != GDK_TOUCH_CANCEL)
    return GDK_EVENT_PROPAGATE;
  if (type == GDK_TOUCH_UPDATE)
    return GDK_EVENT_STOP;
  if (type == GDK_TOUCH_CANCEL) {
    ns_touches_cancel (&pd->touches, finger);
    gtk_widget_queue_draw (pd->pad);
    return GDK_EVENT_STOP;
  }
  if (pad_point (pd, event, &x, &y))
    k = pad_key_at (pd->pad, x, y);
  if (type == GDK_TOUCH_BEGIN) {
    if (ns_touches_down (&pd->touches, finger, k))
      pad_click ();
    gtk_widget_queue_draw (pd->pad);
    return GDK_EVENT_STOP;
  }
  k = ns_touches_up (&pd->touches, finger, k);
  gtk_widget_queue_draw (pd->pad);
  if (k >= 0)
    pad_key (pd, k);
  return GDK_EVENT_STOP;
}

/* the mouse (a touch is pad_touch's: the gesture has a sequence for it) */
static void
pad_pressed (GtkGestureClick *click, int n, double x, double y, PatternDialog *pd)
{
  if (gtk_gesture_single_get_current_sequence (GTK_GESTURE_SINGLE (click)))
    return;
  if (ns_touches_down (&pd->touches, &pad_mouse, pad_key_at (pd->pad, x, y)))
    pad_click ();
  gtk_widget_queue_draw (pd->pad);
}


static void
pad_released (GtkGestureClick *click, int n, double x, double y, PatternDialog *pd)
{
  int k;

  if (gtk_gesture_single_get_current_sequence (GTK_GESTURE_SINGLE (click)))
    return;
  k = ns_touches_up (&pd->touches, &pad_mouse, pad_key_at (pd->pad, x, y));
  gtk_widget_queue_draw (pd->pad);
  if (k >= 0)
    pad_key (pd, k);
}


static void
pad_cancelled (PatternDialog *pd)
{
  ns_touches_cancel (&pd->touches, &pad_mouse);
  gtk_widget_queue_draw (pd->pad);
}


/* out of reach (insensitive while root's step runs, or hidden): no finger down on it, none of their ends will come */
static void
pad_reset (PatternDialog *pd)
{
  ns_touches_clear (&pd->touches);
  gtk_widget_queue_draw (pd->pad);
}


/* a hardware keyboard types on the pad too */
static gboolean
pad_key_pressed (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, PatternDialog *pd)
{
  if (!gtk_widget_get_visible (pd->pad))
    return GDK_EVENT_PROPAGATE;
  guint32 c = gdk_keyval_to_unicode (keyval);
  if (c >= '0' && c <= '9')
    pad_key (pd, c == '0' ? 10 : (int) (c - '1'));
  else if (keyval == GDK_KEY_BackSpace)
    pad_key (pd, 9);
  else if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter)
    pad_key (pd, 11);
  else
    return GDK_EVENT_PROPAGATE;
  return GDK_EVENT_STOP;
}


static void
on_use_text (PatternDialog *pd)
{
  pd->text_mode = !pd->text_mode;
  set_stage (pd, STAGE_CURRENT);
}


static void
on_cancel (PatternDialog *pd)
{
  finish (pd, FALSE);
}


/* the page went: the callback hears "not done" unless the root side said yes already. While a check or the helpers
 * run (the app quitting under them: Back waits), their answer frees the dialog; lock-type is still written then. */
static void
on_closed (PatternDialog *pd)
{
  report (pd, FALSE);
  memset (pd->current, 0, sizeof pd->current);
  memset (pd->first, 0, sizeof pd->first);
  memset (pd->typed, 0, sizeof pd->typed);
  if (pd->running) {
    pd->closed = TRUE;
    return;
  }
  dialog_free (pd);
}


static PatternDialog *
present (GtkWidget *parent, gboolean pin, gboolean swipe, NsPatternDone callback, gpointer user_data)
{
  PatternDialog *pd = g_new0 (PatternDialog, 1);
  GtkWidget *box, *buttons;
  GtkGesture *drag;

  pd->callback = callback;
  pd->user_data = user_data;
  pd->pin = pin;
  pd->swipe = swipe;
  ns_touches_clear (&pd->touches);
  {
    /* what unlocks the phone now: the dot grid for a pattern, a text field for a PIN or a password. Root's record of
     * the password's form first: lock-type, the user's own, can be wrong (on the S20, 12-05, it said PIN over a
     * pattern) */
    GSettingsSchema *schema = g_settings_schema_source_lookup (g_settings_schema_source_get_default (),
                                                               "vibeos.Shell", TRUE);
    if (schema && g_settings_schema_has_key (schema, "lock-type")) {
      /* made from the schema just found: g_settings_new () on a schema that is not installed aborts the app */
      g_autofree char *type = NULL;

      pd->shell = g_settings_new_full (schema, NULL, NULL);
      type = g_settings_get_string (pd->shell, "lock-type");
      pd->current_is_pattern = g_strcmp0 (type, "pattern") == 0;
    }
    g_clear_pointer (&schema, g_settings_schema_unref);
    if (ns_screen_lock_form ())
      pd->current_is_pattern = !strcmp (ns_screen_lock_form (), "pattern");
  }
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 18);
  gtk_widget_add_css_class (box, "ns-pattern");
  gtk_widget_set_margin_start (box, 18);
  gtk_widget_set_margin_end (box, 18);
  gtk_widget_set_margin_top (box, 12);
  gtk_widget_set_margin_bottom (box, 18);

  pd->message = gtk_label_new (NULL);
  gtk_label_set_wrap (GTK_LABEL (pd->message), TRUE);
  gtk_label_set_justify (GTK_LABEL (pd->message), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (box), pd->message);

  pd->area = gtk_drawing_area_new ();
  gtk_widget_set_size_request (pd->area, 260, 260);
  gtk_widget_set_vexpand (pd->area, TRUE);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (pd->area), draw_func, pd, NULL);
  drag = gtk_gesture_drag_new ();
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), pd);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), pd);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), pd);
  gtk_widget_add_controller (pd->area, GTK_EVENT_CONTROLLER (drag));
  gtk_box_append (GTK_BOX (box), pd->area);

  pd->entry = gtk_password_entry_new ();
  gtk_widget_add_css_class (pd->entry, "vibeos-entry");
  gtk_password_entry_set_show_peek_icon (GTK_PASSWORD_ENTRY (pd->entry), TRUE);
  gtk_widget_set_valign (pd->entry, GTK_ALIGN_START);
  gtk_widget_set_vexpand (pd->entry, TRUE);
  g_signal_connect_swapped (pd->entry, "changed", G_CALLBACK (update_next), pd);
  g_signal_connect_swapped (pd->entry, "activate", G_CALLBACK (on_next), pd);
  gtk_box_append (GTK_BOX (box), pd->entry);

  pd->dots = gtk_drawing_area_new ();
  gtk_widget_set_size_request (pd->dots, -1, 24);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (pd->dots), dots_draw, pd, NULL);
  gtk_box_append (GTK_BOX (box), pd->dots);

  pd->pad = gtk_drawing_area_new ();
  gtk_widget_set_size_request (pd->pad, (int) (3 * PAD_COLUMN), (int) (4 * PAD_ROW));
  gtk_widget_set_vexpand (pd->pad, TRUE);
  gtk_widget_set_valign (pd->pad, GTK_ALIGN_CENTER);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (pd->pad), pad_draw, pd, NULL);
  g_signal_connect_object (vibeos_text_get_default (), "changed", G_CALLBACK (gtk_widget_queue_draw), pd->pad,
                           G_CONNECT_SWAPPED);
  {
    GtkEventController *fingers = gtk_event_controller_legacy_new ();
    GtkGesture *click = gtk_gesture_click_new ();

    g_signal_connect (fingers, "event", G_CALLBACK (pad_touch), pd);
    gtk_widget_add_controller (pd->pad, fingers);
    g_signal_connect (click, "pressed", G_CALLBACK (pad_pressed), pd);
    g_signal_connect (click, "released", G_CALLBACK (pad_released), pd);
    g_signal_connect_swapped (click, "cancel", G_CALLBACK (pad_cancelled), pd);
    gtk_widget_add_controller (pd->pad, GTK_EVENT_CONTROLLER (click));
    g_signal_connect_swapped (pd->pad, "notify::sensitive", G_CALLBACK (pad_reset), pd);
    g_signal_connect_swapped (pd->pad, "unmap", G_CALLBACK (pad_reset), pd);
  }
  gtk_box_append (GTK_BOX (box), pd->pad);

  pd->use_text = gtk_button_new_with_label (_("Use password"));
  gtk_widget_add_css_class (pd->use_text, "vibeos-text-button");
  gtk_widget_set_halign (pd->use_text, GTK_ALIGN_CENTER);
  g_signal_connect_swapped (pd->use_text, "clicked", G_CALLBACK (on_use_text), pd);
  gtk_box_append (GTK_BOX (box), pd->use_text);

  buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_box_set_homogeneous (GTK_BOX (buttons), TRUE);
  pd->cancel = ns_button_new (_("Cancel"), FALSE);
  pd->next = ns_button_new (_("Continue"), TRUE);
  g_signal_connect_swapped (pd->cancel, "clicked", G_CALLBACK (on_cancel), pd);
  g_signal_connect_swapped (pd->next, "clicked", G_CALLBACK (on_next), pd);
  gtk_box_append (GTK_BOX (buttons), pd->cancel);
  gtk_box_append (GTK_BOX (buttons), pd->next);
  gtk_box_append (GTK_BOX (box), buttons);

  /* a page of its own that does not scroll: a scrolling page would take the stroke that draws a pattern */
  pd->title = swipe ? _("Swipe") : pin ? _("Set PIN") : _("Set pattern");
  pd->dialog = ns_page_new_fixed (pd->title, box);
  g_signal_connect_swapped (pd->dialog, "destroy", G_CALLBACK (on_closed), pd);
  {
    GtkEventController *keys = gtk_event_controller_key_new ();
    g_signal_connect (keys, "key-pressed", G_CALLBACK (pad_key_pressed), pd);
    gtk_widget_add_controller (GTK_WIDGET (pd->dialog), keys);
  }

  set_stage (pd, STAGE_CURRENT);
  ns_push (pd->dialog);
  return pd;
}


void
ns_pattern_dialog_present (GtkWidget *parent, gboolean pin, NsPatternDone callback, gpointer user_data)
{
  present (parent, pin, FALSE, callback, user_data);
}


void
ns_pattern_dialog_present_secret (GtkWidget *parent, gboolean pin, NsPatternSecret callback, gpointer user_data)
{
  /* nothing is reported before an entry: the callback set now hears it */
  present (parent, pin, FALSE, NULL, user_data)->secret_callback = callback;
}


void
ns_pattern_dialog_present_swipe_after (GtkWidget *parent, NsPatternBefore before, NsPatternDone callback,
                                       gpointer user_data)
{
  present (parent, FALSE, TRUE, callback, user_data)->before = before;
}


void
ns_pattern_dialog_present_swipe (GtkWidget *parent, NsPatternDone callback, gpointer user_data)
{
  present (parent, FALSE, TRUE, callback, user_data);
}
