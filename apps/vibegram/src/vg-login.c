/* vg-login: signing in (vg-pages.h).
 *
 * The first page a new user sees. It says first what VibeGram is: an unofficial Telegram client, which uses the
 * Telegram API and the user's Telegram account and is not made by Telegram (as Telegram's API terms ask of an app,
 * in its own words). Under that, one form that follows TDLib's authorization state: the phone number, then the code
 * (or a QR code to scan with the account's phone instead), then the cloud password when the account has one, or a
 * name for a new account. Its ⋮ menu has Settings and About, as every page's has. The app's API key is built in
 * (meson's credentials option): without one the page says so, and signs in to nothing. */
#include "vg-pages.h"

#include "vg-about.h"
#include "vg-ui.h"
#include "qrcodegen/qrcodegen.h"

#include <glib/gi18n.h>
#include <vibeos.h>

typedef struct {
  GtkWidget *page, *stack, *title, *text, *entry, *entry2, *button, *error, *alt, *qr, *spinner, *form, *resend;
  GtkWidget *more;
  char      *shown;           /* the state the form is for */
  char      *qr_link;
  gboolean   busy;
} Login;

static Login *
login_of (GtkWidget *widget)
{
  return g_object_get_data (G_OBJECT (widget), "vg-login");
}

/* ---- the QR code ---- */

static void
qr_snapshot (GtkWidget *widget, GtkSnapshot *snapshot, Login *l)
{
  uint8_t qr[qrcodegen_BUFFER_LEN_MAX], tmp[qrcodegen_BUFFER_LEN_MAX];
  int width = gtk_widget_get_width (widget), size;
  double module, x0;
  GdkRGBA white = { 1, 1, 1, 1 }, black = { 0, 0, 0, 1 };

  if (!l->qr_link || !qrcodegen_encodeText (l->qr_link, tmp, qr, qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN,
                                             qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, TRUE))
    return;
  size = qrcodegen_getSize (qr);
  /* with its quiet zone, four modules wide, white on any theme: scanners want dark on light */
  module = floor (width / (double) (size + 8));
  x0 = (width - module * size) / 2;
  gtk_snapshot_append_color (snapshot, &white, &GRAPHENE_RECT_INIT (x0 - 4 * module, x0 - 4 * module,
                                                                     module * (size + 8), module * (size + 8)));
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++)
      if (qrcodegen_getModule (qr, x, y))
        gtk_snapshot_append_color (snapshot, &black,
                                   &GRAPHENE_RECT_INIT (x0 + x * module, x0 + y * module, module, module));
}

/* a widget drawn by a function, square */
typedef void (*SnapshotFunc) (GtkWidget *widget, GtkSnapshot *snapshot, gpointer data);

#define VG_TYPE_DRAWN (vg_drawn_get_type ())
G_DECLARE_FINAL_TYPE (VgDrawn, vg_drawn, VG, DRAWN, GtkWidget)

struct _VgDrawn {
  GtkWidget    parent;
  SnapshotFunc func;
  gpointer     data;
};

G_DEFINE_FINAL_TYPE (VgDrawn, vg_drawn, GTK_TYPE_WIDGET)

static void
vg_drawn_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgDrawn *self = VG_DRAWN (widget);

  self->func (widget, snapshot, self->data);
}

static void
vg_drawn_class_init (VgDrawnClass *klass)
{
  GTK_WIDGET_CLASS (klass)->snapshot = vg_drawn_snapshot;
}

static void
vg_drawn_init (VgDrawn *self)
{
}

/* ---- requests ---- */

static void
on_answer (VgEvent *answer, gpointer owner)
{
  Login *l = login_of (owner);
  const char *message;

  if (!l)
    return;
  l->busy = FALSE;
  gtk_widget_set_sensitive (l->button, TRUE);
  gtk_widget_set_visible (l->spinner, FALSE);
  if (!g_str_equal (answer->type, "error"))
    return;
  message = answer->text ? answer->text : "";
  if (g_str_has_prefix (message, "PHONE_CODE_INVALID"))
    message = _("That code is not right. Check it and try again.");
  else if (g_str_has_prefix (message, "PHONE_NUMBER_INVALID"))
    message = _("That phone number is not right. Write it with its country code, like +44 20 1234 5678.");
  else if (g_str_has_prefix (message, "PASSWORD_HASH_INVALID"))
    message = _("That password is not right.");
  else if (g_str_has_prefix (message, "PHONE_CODE_EXPIRED"))
    message = _("That code has expired. Ask for a new one.");
  else if (g_str_has_prefix (message, "FLOOD_WAIT") || answer->error_code == 429)
    message = _("Too many tries. Wait a while and try again.");
  else if (g_str_has_prefix (message, "API_ID_INVALID"))
    message = _("VibeGram's API key was not accepted.");
  gtk_label_set_text (GTK_LABEL (l->error), message);
  gtk_widget_set_visible (l->error, TRUE);
}

static void
send (Login *l, JsonObject *req)
{
  l->busy = TRUE;
  gtk_widget_set_sensitive (l->button, FALSE);
  gtk_widget_set_visible (l->spinner, TRUE);
  gtk_widget_set_visible (l->error, FALSE);
  vg_td_send (vg_app ()->td, req, on_answer, l->page);
}

static void
on_next (GtkWidget *button, Login *l)
{
  const char *auth = vg_store_get_auth (vg_app ()->store);
  const char *text = gtk_editable_get_text (GTK_EDITABLE (l->entry));
  JsonObject *req;

  if (l->busy)
    return;
  if (g_str_equal (auth, "authorizationStateWaitPhoneNumber"))
    {
      g_autofree char *phone = g_strstrip (g_strdup (text));

      if (!*phone)
        return;
      req = vg_req ("setAuthenticationPhoneNumber");
      json_object_set_string_member (req, "phone_number", phone);
    }
  else if (g_str_equal (auth, "authorizationStateWaitCode"))
    {
      req = vg_req ("checkAuthenticationCode");
      json_object_set_string_member (req, "code", text);
    }
  else if (g_str_equal (auth, "authorizationStateWaitPassword"))
    {
      req = vg_req ("checkAuthenticationPassword");
      json_object_set_string_member (req, "password", text);
    }
  else if (g_str_equal (auth, "authorizationStateWaitRegistration"))
    {
      req = vg_req ("registerUser");
      json_object_set_string_member (req, "first_name", text);
      json_object_set_string_member (req, "last_name", gtk_editable_get_text (GTK_EDITABLE (l->entry2)));
      json_object_set_boolean_member (req, "disable_notification", TRUE);
    }
  else
    return;
  send (l, req);
}

static void
on_alt (GtkWidget *button, Login *l)
{
  const char *auth = vg_store_get_auth (vg_app ()->store);

  if (g_str_equal (auth, "authorizationStateWaitPhoneNumber"))
    send (l, vg_req ("requestQrCodeAuthentication"));
  else if (g_str_equal (auth, "authorizationStateWaitOtherDeviceConfirmation") ||
           g_str_equal (auth, "authorizationStateWaitCode") || g_str_equal (auth, "authorizationStateWaitPassword"))
    {
      /* back to the phone number: TDLib starts again from there after a log out */
      send (l, vg_req ("logOut"));
    }
}

static void
on_resend (GtkWidget *button, Login *l)
{
  JsonObject *req = vg_req ("resendAuthenticationCode");

  vg_req_child (req, "reason", "resendCodeReasonUserRequest");
  send (l, req);
}

/* ---- the form for each state ---- */

static void
form (Login *l, const char *title, const char *text, const char *hint, gboolean password, const char *button,
      const char *alt)
{
  gtk_stack_set_visible_child (GTK_STACK (l->stack), l->form);
  gtk_label_set_text (GTK_LABEL (l->title), title);
  gtk_label_set_text (GTK_LABEL (l->text), text ? text : "");
  gtk_widget_set_visible (l->text, text != NULL);
  gtk_widget_set_visible (l->entry, hint != NULL);
  gtk_widget_set_visible (l->entry2, FALSE);
  gtk_widget_set_visible (l->qr, FALSE);
  gtk_widget_set_visible (l->error, FALSE);
  gtk_widget_set_visible (l->resend, FALSE);
  if (hint)
    {
      gtk_editable_set_text (GTK_EDITABLE (l->entry), "");
      gtk_entry_set_placeholder_text (GTK_ENTRY (l->entry), hint);
      gtk_entry_set_visibility (GTK_ENTRY (l->entry), !password);
      gtk_entry_set_input_purpose (GTK_ENTRY (l->entry), password ? GTK_INPUT_PURPOSE_PASSWORD
                                                                  : GTK_INPUT_PURPOSE_FREE_FORM);
      gtk_widget_grab_focus (l->entry);
    }
  gtk_widget_set_visible (l->button, button != NULL);
  if (button)
    gtk_button_set_label (GTK_BUTTON (l->button), button);
  gtk_widget_set_visible (l->alt, alt != NULL);
  if (alt)
    gtk_button_set_label (GTK_BUTTON (l->alt), alt);
  gtk_widget_set_sensitive (l->button, TRUE);
  gtk_widget_set_visible (l->spinner, FALSE);
  l->busy = FALSE;
}

static char *
code_text (JsonObject *state)
{
  JsonObject *info = vg_json_object (state, "code_info");
  const char *type = vg_json_member_type (info, "type");
  const char *phone = vg_json_string (info, "phone_number");

  if (g_str_equal (type, "authenticationCodeTypeTelegramMessage"))
    return g_strdup (_("The code was sent as a message to your account, in its app on your other devices."));
  if (g_str_equal (type, "authenticationCodeTypeSms") || g_str_equal (type, "authenticationCodeTypeSmsWord") ||
      g_str_equal (type, "authenticationCodeTypeSmsPhrase"))
    return g_strdup_printf (_("The code was sent by SMS to %s."), phone);
  if (g_str_equal (type, "authenticationCodeTypeCall"))
    return g_strdup_printf (_("You will get a call to %s that says the code."), phone);
  if (g_str_equal (type, "authenticationCodeTypeFlashCall") || g_str_equal (type, "authenticationCodeTypeMissedCall"))
    return g_strdup_printf (_("You will get a call to %s: the code is the last digits of the number calling."),
                            phone);
  if (g_str_equal (type, "authenticationCodeTypeFragment"))
    return g_strdup (_("The code was sent to your anonymous number's inbox."));
  if (g_str_equal (type, "authenticationCodeTypeFirebaseAndroid") ||
      g_str_equal (type, "authenticationCodeTypeFirebaseIos"))
    return g_strdup_printf (_("The code was sent by SMS to %s."), phone);
  return g_strdup (_("Enter the code you were sent."));
}

static void
update (Login *l)
{
  const char *auth = vg_store_get_auth (vg_app ()->store);
  JsonObject *state = vg_store_get_auth_json (vg_app ()->store);

  if (!vg_app ()->has_credentials && !vg_app ()->fake && !g_str_equal (auth, "authorizationStateReady"))
    {
      form (l, _("No API key"),
            _("This build of VibeGram has no API key, so it cannot sign in. The key is the app's own, set when it is "
              "built: see VibeGram's README."),
            NULL, FALSE, NULL, NULL);
      return;
    }
  if (vg_app ()->td_error)
    {
      form (l, _("VibeGram cannot start"), vg_app ()->td_error, NULL, FALSE, NULL, NULL);
      return;
    }
  if (g_strcmp0 (l->shown, auth) == 0 && !g_str_equal (auth, "authorizationStateWaitOtherDeviceConfirmation"))
    return;
  g_free (l->shown);
  l->shown = g_strdup (auth);
  if (g_str_equal (auth, "authorizationStateWaitPhoneNumber"))
    form (l, _("Your phone number"), _("Write it with its country code. A code to sign in will be sent to it."),
          _("Phone number"), FALSE, _("Next"), _("Sign in with a QR code"));
  else if (g_str_equal (auth, "authorizationStateWaitCode"))
    {
      g_autofree char *text = code_text (state);

      form (l, _("The code"), text, _("Code"), FALSE, _("Sign in"), _("Use another number"));
      gtk_widget_set_visible (l->resend, TRUE);
      gtk_entry_set_input_purpose (GTK_ENTRY (l->entry), GTK_INPUT_PURPOSE_DIGITS);
    }
  else if (g_str_equal (auth, "authorizationStateWaitPassword"))
    {
      const char *hint = vg_json_string (state, "password_hint");
      g_autofree char *text = *hint ? g_strdup_printf (_("Your account has a password. Its hint: %s"), hint)
                                    : g_strdup (_("Your account has a password."));

      form (l, _("Your password"), text, _("Password"), TRUE, _("Sign in"), _("Use another number"));
    }
  else if (g_str_equal (auth, "authorizationStateWaitOtherDeviceConfirmation"))
    {
      g_free (l->qr_link);
      l->qr_link = g_strdup (vg_json_string (state, "link"));
      form (l, _("Scan the code"),
            _("On the phone you are signed in on, open the app's Settings, then Devices, then Link Desktop Device, "
              "and point the camera at this code."),
            NULL, FALSE, NULL, _("Use the phone number"));
      gtk_widget_set_visible (l->qr, TRUE);
      gtk_widget_queue_draw (l->qr);
    }
  else if (g_str_equal (auth, "authorizationStateWaitRegistration"))
    {
      form (l, _("Your name"), _("This number has no account yet. The name you give is the one people see."),
            _("First name"), FALSE, _("Create account"), NULL);
      gtk_widget_set_visible (l->entry2, TRUE);
      gtk_editable_set_text (GTK_EDITABLE (l->entry2), "");
    }
  else if (g_str_equal (auth, "authorizationStateWaitEmailAddress") ||
           g_str_equal (auth, "authorizationStateWaitEmailCode"))
    form (l, _("Email needed"),
          _("This account asks for an email address to sign in, which VibeGram cannot set yet. Add one in the app "
            "on another device first, then sign in here again."),
          NULL, FALSE, NULL, _("Use another number"));
  else
    gtk_stack_set_visible_child_name (GTK_STACK (l->stack), "wait");
}

static void
on_auth (VgStore *store, Login *l)
{
  update (l);
}

/* ---- the page ---- */

static void
on_more (GtkWidget *button, Login *l)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vg_window_menu_common (l->page, menu);
  vibeos_menu_present (menu, button);
}

/* what VibeGram is, first: the app's icon, "An unofficial Telegram client", and what that means */
static GtkWidget *
intro_new (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *icon = gtk_image_new_from_icon_name ("vibeos.VibeGram");
  GtkWidget *what = gtk_label_new (_("An unofficial Telegram client"));
  GtkWidget *text = gtk_label_new (_("VibeGram uses the Telegram API: you sign in with your Telegram account, and "
                                     "your chats come from the Telegram network. It is made for VibeOS, not by "
                                     "Telegram."));

  gtk_widget_add_css_class (box, "vg-login-intro");
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 72);
  gtk_widget_set_halign (icon, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (icon), GTK_ACCESSIBLE_PROPERTY_LABEL, _("VibeGram"), -1);
  gtk_box_append (GTK_BOX (box), icon);
  gtk_widget_add_css_class (what, "vibeos-title-large");
  gtk_widget_add_css_class (what, "vg-login-what");
  gtk_label_set_wrap (GTK_LABEL (what), TRUE);
  gtk_label_set_justify (GTK_LABEL (what), GTK_JUSTIFY_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (what), GTK_ACCESSIBLE_PROPERTY_LEVEL, 1, -1);
  gtk_box_append (GTK_BOX (box), what);
  gtk_widget_add_css_class (text, "vibeos-body-medium");
  gtk_widget_add_css_class (text, "vg-login-about");
  gtk_label_set_wrap (GTK_LABEL (text), TRUE);
  gtk_label_set_justify (GTK_LABEL (text), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (box), text);
  return box;
}

static void
login_free (gpointer data)
{
  Login *l = data;

  g_signal_handlers_disconnect_by_data (vg_app ()->store, l);
  g_free (l->shown);
  g_free (l->qr_link);
  g_free (l);
}

GtkWidget *
vg_login_new (void)
{
  Login *l = g_new0 (Login, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16), *wait = gtk_spinner_new ();
  GtkWidget *scroll = gtk_scrolled_window_new (), *clamp, *buttons, *resend, *bar;
  VgDrawn *qr;

  l->stack = gtk_stack_new ();
  l->page = vg_ui_page_new (_("VibeGram"), FALSE, l->stack, &bar);
  gtk_widget_add_css_class (l->page, "vg-login");
  g_object_set_data_full (G_OBJECT (l->page), "vg-login", l, login_free);
  l->more = vg_ui_bar_action (bar, "ic_ab_other", _("More options"));
  g_signal_connect (l->more, "clicked", G_CALLBACK (on_more), l);

  gtk_spinner_set_spinning (GTK_SPINNER (wait), TRUE);
  gtk_widget_set_size_request (wait, 40, 40);
  gtk_widget_set_halign (wait, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (wait, GTK_ALIGN_CENTER);
  gtk_stack_add_named (GTK_STACK (l->stack), wait, "wait");

  gtk_widget_add_css_class (box, "vg-login-form");
  gtk_box_append (GTK_BOX (box), intro_new ());
  l->title = gtk_label_new (NULL);
  gtk_widget_add_css_class (l->title, "vibeos-headline-small");
  gtk_widget_add_css_class (l->title, "vg-login-title");
  gtk_label_set_xalign (GTK_LABEL (l->title), 0);
  gtk_label_set_wrap (GTK_LABEL (l->title), TRUE);
  gtk_box_append (GTK_BOX (box), l->title);
  l->text = gtk_label_new (NULL);
  gtk_widget_add_css_class (l->text, "vg-login-text");
  gtk_label_set_xalign (GTK_LABEL (l->text), 0);
  gtk_label_set_wrap (GTK_LABEL (l->text), TRUE);
  gtk_box_append (GTK_BOX (box), l->text);
  qr = g_object_new (VG_TYPE_DRAWN, NULL);
  qr->func = (SnapshotFunc) qr_snapshot;
  qr->data = l;
  l->qr = GTK_WIDGET (qr);
  gtk_widget_set_size_request (l->qr, 240, 240);
  gtk_widget_set_halign (l->qr, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (l->qr), GTK_ACCESSIBLE_PROPERTY_LABEL, _("QR code to sign in"), -1);
  gtk_box_append (GTK_BOX (box), l->qr);
  l->entry = gtk_entry_new ();
  gtk_widget_add_css_class (l->entry, "vibeos-entry");
  g_signal_connect (l->entry, "activate", G_CALLBACK (on_next), l);
  gtk_box_append (GTK_BOX (box), l->entry);
  l->entry2 = gtk_entry_new ();
  gtk_widget_add_css_class (l->entry2, "vibeos-entry");
  gtk_entry_set_placeholder_text (GTK_ENTRY (l->entry2), _("Last name (optional)"));
  g_signal_connect (l->entry2, "activate", G_CALLBACK (on_next), l);
  gtk_box_append (GTK_BOX (box), l->entry2);
  l->error = gtk_label_new (NULL);
  gtk_widget_add_css_class (l->error, "vg-login-error");
  gtk_label_set_xalign (GTK_LABEL (l->error), 0);
  gtk_label_set_wrap (GTK_LABEL (l->error), TRUE);
  gtk_box_append (GTK_BOX (box), l->error);
  buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  l->alt = gtk_button_new_with_label ("");
  gtk_widget_add_css_class (l->alt, "vibeos-text-button");
  /* its words wrap: with the spinner and the next button beside it, a wide font or a big text size made the row wider
   * than the window (a phone's 360 dp), and a shell that keeps the window at the screen's size refused it */
  if (GTK_IS_LABEL (gtk_button_get_child (GTK_BUTTON (l->alt))))
    {
      GtkLabel *label = GTK_LABEL (gtk_button_get_child (GTK_BUTTON (l->alt)));

      gtk_label_set_wrap (label, TRUE);
      gtk_label_set_wrap_mode (label, PANGO_WRAP_WORD_CHAR);
      gtk_label_set_xalign (label, 0);
    }
  g_signal_connect (l->alt, "clicked", G_CALLBACK (on_alt), l);
  gtk_box_append (GTK_BOX (buttons), l->alt);
  l->spinner = gtk_spinner_new ();
  gtk_spinner_set_spinning (GTK_SPINNER (l->spinner), TRUE);
  gtk_widget_set_hexpand (l->spinner, TRUE);
  gtk_widget_set_halign (l->spinner, GTK_ALIGN_END);
  gtk_box_append (GTK_BOX (buttons), l->spinner);
  l->button = gtk_button_new_with_label ("");
  gtk_widget_add_css_class (l->button, "vibeos-filled-button");
  gtk_widget_set_halign (l->button, GTK_ALIGN_END);
  g_signal_connect (l->button, "clicked", G_CALLBACK (on_next), l);
  gtk_box_append (GTK_BOX (buttons), l->button);
  gtk_box_append (GTK_BOX (box), buttons);
  resend = l->resend = gtk_button_new_with_label (_("Send the code again"));
  gtk_widget_add_css_class (resend, "vibeos-text-button");
  gtk_widget_set_halign (resend, GTK_ALIGN_START);
  g_signal_connect (resend, "clicked", G_CALLBACK (on_resend), l);
  gtk_box_append (GTK_BOX (box), resend);
  clamp = vg_ui_search_clamp_new (box);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), clamp);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  l->form = scroll;
  gtk_stack_add_named (GTK_STACK (l->stack), scroll, "form");
  g_signal_connect (vg_app ()->store, "auth-changed", G_CALLBACK (on_auth), l);
  update (l);
  return l->page;
}

void
vg_login_start (GtkWidget *page, const char *what)
{
  Login *l = login_of (page);

  if (g_str_has_prefix (what, "phone:"))
    {
      gtk_editable_set_text (GTK_EDITABLE (l->entry), what + 6);
      on_next (l->button, l);
    }
  else if (g_str_has_prefix (what, "code:") || g_str_has_prefix (what, "password:"))
    {
      gtk_editable_set_text (GTK_EDITABLE (l->entry), strchr (what, ':') + 1);
      on_next (l->button, l);
    }
  else if (g_str_equal (what, "qr"))
    on_alt (l->alt, l);
  else if (g_str_equal (what, "menu"))
    on_more (l->more, l);
}
