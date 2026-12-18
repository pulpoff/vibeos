/* test-volume-keys: Vibe and the phone's volume keys (vibe-window.c sync_volume_keys ()), on a display and a session
 * bus of its own (tests/test-stage.sh runs it). The shell hands the keys to the app in front that took them
 * (extension/service.js TakeVolumeKeys; its side: extension/tests/aod-showing.js), so what matters here is when Vibe
 * takes them and that it gives them back: the test is vibeos.Shell on its bus, and keeps each TakeVolumeKeys.
 *
 * Vibe takes them only with Vision help on, a card waiting (or a text's yes or no, a quiet-moment line, the lesson)
 * and its window in front; never with Vision help off, never with the window behind. It gives them back the moment
 * the card no longer waits: its step started by volume up (an install runs for minutes, and a press then went
 * nowhere), the card dropped, and a key that reached no card at all. The window going (GTK clears is-active as it
 * unmaps it, the application still set) and the app leaving the bus (the shell's watch) give them back too, as
 * before.
 *
 * vibe-window.c is built in here, with the rest of Vibe's objects: the window state is the test's (a Window of its
 * own, a stage and a card on a real GtkWindow), and three things are set by the test instead of the session: whether
 * the window is in front (GTK's is-active needs a seat, which the test's display has not), Vision help, and whether
 * the phone is locked. */
#include <gtk/gtk.h>
#include "dictate-talk.h"
#include "dictate-vision.h"

static gboolean test_active, test_vision, test_locked;

#define gtk_window_is_active(window) ((void) (window), test_active)
#define dictate_vision_help() test_vision
#define dictate_talk_get_locked(talk) ((void) (talk), test_locked)

#include "../src/vibe-window.c"
#include "dictate-tools-private.h"

static const char SHELL_XML[] =
  "<node><interface name='vibeos.Shell'>"
  "<method name='TakeVolumeKeys'><arg type='s' name='app' direction='in'/><arg type='b' name='take' direction='in'/>"
  "</method></interface></node>";

static GtkApplication *app;
static GPtrArray *calls;        /* "vibeos.Agent take", "vibeos.Agent give back", in order */
static Window *self;
static GtkWidget *cards;
static GMutex step_lock;
static GCond step_cond;
static gboolean step_end;

static gboolean
time_up (gpointer data)
{
  *(gboolean *) data = TRUE;
  return G_SOURCE_REMOVE;
}

/* the main loop run for `ms`: the calls on their way arrive */
static void
run_for (guint ms)
{
  gboolean up = FALSE;

  g_timeout_add (ms, time_up, &up);
  while (!up)
    g_main_context_iteration (NULL, TRUE);
}

static void
on_shell_call (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *method,
               GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data)
{
  const char *id;
  gboolean take;

  g_variant_get (parameters, "(&sb)", &id, &take);
  g_ptr_array_add (calls, g_strdup_printf ("%s %s", id, take ? "take" : "give back"));
  g_dbus_method_invocation_return_value (invocation, NULL);
}

/* the calls since the last look, joined: "" for none */
static char *
calls_since (void)
{
  g_autoptr (GString) joined = g_string_new (NULL);

  run_for (150);
  for (guint i = 0; i < calls->len; i++)
    g_string_append_printf (joined, "%s%s", i ? ", " : "", (char *) calls->pdata[i]);
  g_ptr_array_set_size (calls, 0);
  return g_string_free (g_steal_pointer (&joined), FALSE);
}

#define assert_calls(want) G_STMT_START { g_autofree char *got = calls_since (); g_assert_cmpstr (got, ==, want); } G_STMT_END

/* a step that runs until the test is over (an install's minutes): its card no longer waits, and is not done */
static gboolean
long_step (gpointer data, GCancellable *cancellable, DictateAction **next, GError **error)
{
  g_mutex_lock (&step_lock);
  while (!step_end)
    g_cond_wait (&step_cond, &step_lock);
  g_mutex_unlock (&step_lock);
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "the test is over");
  return FALSE;
}

/* a card on the window, waiting, the one on the stage; read back a moment ago (volume up does it then). Vision help
 * on and the window in front, unless the case says otherwise */
static GtkWidget *
new_card (void)
{
  GtkWidget *widget = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  Card *card = g_new0 (Card, 1);

  test_vision = test_active = TRUE;

  card->action = dictate_action_new_step ("install an app", "Install Notes", "Install", "Installed",
                                          "the app Notes", long_step, NULL, NULL);
  card->state = gtk_label_new (NULL);
  card->stop = g_cancellable_new ();
  gtk_box_append (GTK_BOX (widget), card->state);
  g_object_set_data_full (G_OBJECT (widget), "dictate-card", card, card_free);
  gtk_box_append (GTK_BOX (cards), widget);
  self->card = widget;
  self->read_action = card->action;
  self->read_at = g_get_monotonic_time ();
  self->reading_back = FALSE;
  return widget;
}

static gboolean
waiting (GtkWidget *widget)
{
  return dictate_action_is_waiting (((Card *) g_object_get_data (G_OBJECT (widget), "dictate-card"))->action);
}

/* Vision help off: a card waits, the window is in front, a key is pressed: never taken */
static void
test_vision_off (void)
{
  GtkWidget *card = new_card ();

  test_vision = FALSE;
  test_active = TRUE;
  sync_volume_keys (self);
  assert_calls ("");
  card_drop (self, "the test's next case");
  g_assert_false (waiting (card));
  assert_calls ("");
}

/* Vision help on, a card waiting, the window behind: not taken; in front: taken, once */
static void
test_card_in_front (void)
{
  new_card ();
  test_vision = TRUE;
  test_active = FALSE;
  sync_volume_keys (self);
  assert_calls ("");
  test_active = TRUE;
  sync_volume_keys (self);
  sync_volume_keys (self);
  assert_calls ("vibeos.Agent take");
  /* the window goes behind: given back */
  test_active = FALSE;
  sync_volume_keys (self);
  assert_calls ("vibeos.Agent give back");
  test_active = TRUE;
  sync_volume_keys (self);
  assert_calls ("vibeos.Agent take");
  /* Vision help turned off: given back */
  test_vision = FALSE;
  sync_volume_keys (self);
  assert_calls ("vibeos.Agent give back");
  test_vision = TRUE;
  card_drop (self, "the test's next case");
  assert_calls ("");
}

/* volume up does the card: its step starts, and the keys are the volume's again while it runs */
static void
test_step_started (void)
{
  GtkWidget *card = new_card ();

  sync_volume_keys (self);
  assert_calls ("vibeos.Agent take");
  vibe_window_volume_key (GTK_WIDGET (self->window), 1);
  g_assert_false (waiting (card));
  assert_calls ("vibeos.Agent give back");
  self->card = NULL;
}

/* the card dropped (a call came in, a newer card, the conversation cleared): given back */
static void
test_card_dropped (void)
{
  GtkWidget *card = new_card ();

  sync_volume_keys (self);
  assert_calls ("vibeos.Agent take");
  card_drop (self, "a newer card replaced it");
  g_assert_false (waiting (card));
  assert_calls ("vibeos.Agent give back");
}

/* a key that reaches no card (the card went by a way that did not give them back): given back at that press */
static void
test_key_for_nothing (void)
{
  new_card ();
  sync_volume_keys (self);
  assert_calls ("vibeos.Agent take");
  self->card = NULL;
  vibe_window_volume_key (GTK_WIDGET (self->window), -1);
  assert_calls ("vibeos.Agent give back");
}

int
main (int argc, char **argv)
{
  g_autoptr (GError) error = NULL;
  GDBusConnection *bus;
  g_autoptr (GDBusNodeInfo) node = g_dbus_node_info_new_for_xml (SHELL_XML, NULL);
  static const GDBusInterfaceVTable vtable = { on_shell_call };
  GtkWidget *box;

  gtk_test_init (&argc, &argv, NULL);
  calls = g_ptr_array_new_with_free_func (g_free);
  app = gtk_application_new ("vibeos.Agent", G_APPLICATION_DEFAULT_FLAGS);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, &error));
  g_assert_no_error (error);
  bus = g_application_get_dbus_connection (G_APPLICATION (app));
  g_assert_nonnull (bus);
  g_assert_cmpuint (g_dbus_connection_register_object (bus, "/vibeos/Shell", node->interfaces[0], &vtable, NULL, NULL,
                                                       &error), >, 0);
  g_assert_no_error (error);
  g_bus_own_name_on_connection (bus, "vibeos.Shell", G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL, NULL);
  run_for (200);

  self = g_new0 (Window, 1);
  self->window = gtk_application_window_new (app);
  self->history = g_ptr_array_new ();
  self->stage = dictate_stage_new (NULL);
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  cards = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (box), self->stage);
  gtk_box_append (GTK_BOX (box), cards);
  gtk_window_set_child (GTK_WINDOW (self->window), box);
  g_object_set_data (G_OBJECT (self->window), "dictate-window", self);
  gtk_window_present (GTK_WINDOW (self->window));
  run_for (200);

  g_test_add_func ("/volume-keys/vision-off", test_vision_off);
  g_test_add_func ("/volume-keys/card-in-front", test_card_in_front);
  g_test_add_func ("/volume-keys/step-started", test_step_started);
  g_test_add_func ("/volume-keys/card-dropped", test_card_dropped);
  g_test_add_func ("/volume-keys/key-for-nothing", test_key_for_nothing);
  return g_test_run ();
}
