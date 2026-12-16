/* dictate-projects-page: see dictate-projects-page.h. */
#include "dictate-projects-page.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vd-icon.h>

#define DEVD_NAME    "vibeos.Devd"
#define DEVD_PATH    "/vibeos/Devd"
#define DEVD_TIMEOUT 8000

/* a small set of the icon's own colours (vd-icon.c's "the Material 600s"), to choose among in the picker */
static const char *const icon_picker_colors[] = {
  "#e53935", "#d81b60", "#8e24aa", "#3949ab", "#1e88e5", "#00897b", "#43a047", "#fb8c00", "#6d4c41", "#546e7a",
};

/* ---------------- the steps, from what is known ---------------- */

static gboolean
is (const char *state, const char *what)
{
  return state && !strcmp (state, what);
}

/* a job's or session's state as a step's: the end that is not a success is a failure, a cancel is a step to do again */
static DictateStepState
of_state (const char *state)
{
  if (!state)
    return DICTATE_STEP_TODO;
  if (is (state, "succeeded"))
    return DICTATE_STEP_DONE;
  if (is (state, "running") || is (state, "queued") || is (state, "starting"))
    return DICTATE_STEP_ACTIVE;
  if (is (state, "cancelled"))
    return DICTATE_STEP_TODO;
  return DICTATE_STEP_FAILED;
}

void
dictate_project_steps (const DictateProjectFacts *f, DictateStepState steps[DICTATE_N_STEPS])
{
  steps[0] = DICTATE_STEP_DONE;
  steps[1] = of_state (f->session_state);
  steps[2] = of_state (f->build_state);
  if (steps[2] != DICTATE_STEP_ACTIVE && steps[2] != DICTATE_STEP_FAILED && f->built)
    steps[2] = DICTATE_STEP_DONE;
  steps[3] = of_state (f->run_state);
  steps[4] = f->published ? DICTATE_STEP_DONE : DICTATE_STEP_TODO;
  /* an app that was built and run was written, whoever wrote it */
  if (steps[1] == DICTATE_STEP_TODO && (steps[2] == DICTATE_STEP_DONE || steps[3] == DICTATE_STEP_DONE))
    steps[1] = DICTATE_STEP_DONE;
}

const char *
dictate_step_name (guint step)
{
  switch (step)
    {
    case 0: return C_("a step of making an app", "Create");
    case 1: return C_("a step of making an app", "Write");
    case 2: return C_("a step of making an app", "Build");
    case 3: return C_("a step of making an app", "Try");
    case 4: return C_("a step of making an app", "Publish");
    }
  return "";
}

const char *
dictate_step_glyph (DictateStepState state)
{
  switch (state)
    {
    case DICTATE_STEP_DONE: return "dictate-check-symbolic";
    case DICTATE_STEP_ACTIVE: return "dictate-step-active-symbolic";
    case DICTATE_STEP_FAILED: return "dictate-close-symbolic";
    default: return "dictate-radio-off-symbolic";
    }
}

char *
dictate_project_status (const DictateProjectFacts *f)
{
  DictateStepState s[DICTATE_N_STEPS];

  dictate_project_steps (f, s);
  if (s[1] == DICTATE_STEP_ACTIVE)
    return g_strdup (_("The coding agent is writing it"));
  if (s[1] == DICTATE_STEP_FAILED)
    return g_strdup (_("The coding agent stopped: ask again"));
  if (s[2] == DICTATE_STEP_ACTIVE)
    return g_strdup (_("Building"));
  if (s[2] == DICTATE_STEP_FAILED)
    return g_strdup (_("The build failed"));
  if (s[3] == DICTATE_STEP_ACTIVE)
    return g_strdup (_("Running"));
  if (s[3] == DICTATE_STEP_FAILED)
    return g_strdup (_("It did not run"));
  if (s[1] == DICTATE_STEP_TODO)
    return g_strdup (_("Nothing written yet"));
  if (s[2] == DICTATE_STEP_TODO)
    return g_strdup (_("Written, to build"));
  if (s[3] == DICTATE_STEP_TODO)
    return g_strdup (_("Built, to try"));
  if (s[4] == DICTATE_STEP_TODO)
    return g_strdup (_("Works, not published"));
  return g_strdup (_("Published"));
}

/* ---------------- what devd says ---------------- */

typedef struct {
  char *id, *name, *version;
  DictateProjectFacts facts;
  char *session_state, *build_state, *run_state;
  char *session_name;                   /* the coding agent's, "Codex" */
  gboolean valid;
} Item;

typedef struct {
  GtkWidget *window, *page, *holder;
  VibeosPageStack *pages;
  DictateProjectsHooks hooks;
  char *project;                        /* the page of this one; NULL: the list */
  GPtrArray *items;                     /* Item, once devd has said */
  gboolean failed;
  guint pending;
  guint refresh_id;
  guint signals;
  GDBusConnection *bus;
  GCancellable *cancellable;
  GtkWidget *icon_image;                /* the project page's icon, tapped to change it; NULL: the list */
} Page;

static void show (Page *p);
static void fetch (Page *p);
static void open_project (Page *p, const char *id);
static char *icon_path (const char *project);

static void
item_free (gpointer data)
{
  Item *i = data;

  g_free (i->id);
  g_free (i->name);
  g_free (i->version);
  g_free (i->session_state);
  g_free (i->build_state);
  g_free (i->run_state);
  g_free (i->session_name);
  g_free (i);
}

static void
item_facts (Item *i)
{
  i->facts.session_known = i->session_state != NULL;
  i->facts.session_state = i->session_state;
  i->facts.build_state = i->build_state;
  i->facts.run_state = i->run_state;
}

static void
finish_one (Page *p)
{
  if (--p->pending > 0)
    return;
  for (guint k = 0; k < p->items->len; k++)
    item_facts (p->items->pdata[k]);
  show (p);
}

static void
on_info (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  gpointer *pair = data;
  Page *p = pair[0];
  Item *i = pair[1];

  g_free (pair);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (reply)
    {
      g_autoptr (GVariant) info = g_variant_get_child_value (reply, 0);

      g_variant_lookup (info, "built", "b", &i->facts.built);
      g_variant_lookup (info, "valid", "b", &i->valid);
    }
  finish_one (p);
}

static void
on_jobs (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  gpointer *pair = data;
  Page *p = pair[0];
  Item *i = pair[1];

  g_free (pair);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (reply)
    {
      g_autoptr (GVariant) jobs = g_variant_get_child_value (reply, 0);

      /* the newest first: the first of each kind is the one */
      for (gsize k = 0; k < g_variant_n_children (jobs); k++)
        {
          const char *kind, *state;
          guint32 id;
          gint32 status;

          g_variant_get_child (jobs, k, "(u&s&si)", &id, &kind, &state, &status);
          if (!i->build_state && !strcmp (kind, "build"))
            i->build_state = g_strdup (state);
          else if (!i->run_state && !strcmp (kind, "run"))
            i->run_state = g_strdup (state);
        }
    }
  finish_one (p);
}

static void
on_sessions (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  gpointer *pair = data;
  Page *p = pair[0];
  Item *i = pair[1];

  g_free (pair);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (reply)
    {
      g_autoptr (GVariant) list = g_variant_get_child_value (reply, 0);
      guint32 newest = 0;

      for (gsize k = 0; k < g_variant_n_children (list); k++)
        {
          g_autoptr (GVariant) s = g_variant_get_child_value (list, k);
          const char *kind = "", *state = "", *name = "";
          guint32 id = 0;

          g_variant_lookup (s, "kind", "&s", &kind);
          g_variant_lookup (s, "state", "&s", &state);
          g_variant_lookup (s, "name", "&s", &name);
          g_variant_lookup (s, "id", "u", &id);
          if (strcmp (kind, "agent") || id < newest)
            continue;
          newest = id;
          g_free (i->session_state);
          g_free (i->session_name);
          i->session_state = g_strdup (state);
          i->session_name = g_strdup (name);
        }
    }
  finish_one (p);
}

static void
ask_about (Page *p, Item *i)
{
  gpointer *a = g_new (gpointer, 2), *b = g_new (gpointer, 2), *c = g_new (gpointer, 2);

  a[0] = b[0] = c[0] = p;
  a[1] = b[1] = c[1] = i;
  p->pending += 3;
  g_dbus_connection_call (p->bus, DEVD_NAME, DEVD_PATH, "vibeos.Devd1.Projects", "GetProject",
                          g_variant_new ("(s)", i->id), G_VARIANT_TYPE ("(a{sv})"), G_DBUS_CALL_FLAGS_NONE,
                          DEVD_TIMEOUT, p->cancellable, on_info, a);
  g_dbus_connection_call (p->bus, DEVD_NAME, DEVD_PATH, "vibeos.Devd1.Builds", "ListJobs",
                          g_variant_new ("(s)", i->id), G_VARIANT_TYPE ("(a(ussi))"), G_DBUS_CALL_FLAGS_NONE,
                          DEVD_TIMEOUT, p->cancellable, on_jobs, b);
  g_dbus_connection_call (p->bus, DEVD_NAME, DEVD_PATH, "vibeos.Devd1.Sessions", "ListSessions",
                          g_variant_new ("(s)", i->id), G_VARIANT_TYPE ("(aa{sv})"), G_DBUS_CALL_FLAGS_NONE,
                          DEVD_TIMEOUT, p->cancellable, on_sessions, c);
}

static void
on_projects (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  Page *p = data;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  g_ptr_array_set_size (p->items, 0);
  p->failed = reply == NULL;
  if (!reply)
    {
      g_message ("projects: %s", error->message);
      show (p);
      return;
    }
  {
    g_autoptr (GVariant) list = g_variant_get_child_value (reply, 0);

    p->pending = 1;
    for (gsize k = 0; k < g_variant_n_children (list); k++)
      {
        const char *id, *name, *version, *path;
        Item *i;

        g_variant_get_child (list, k, "(&s&s&s&s)", &id, &name, &version, &path);
        if (p->project && strcmp (p->project, id))
          continue;
        i = g_new0 (Item, 1);
        i->id = g_strdup (id);
        i->name = g_strdup (name);
        i->version = g_strdup (version);
        g_ptr_array_add (p->items, i);
        ask_about (p, i);
      }
    finish_one (p);
  }
}

static void
fetch (Page *p)
{
  if (!p->bus)
    {
      p->failed = TRUE;
      show (p);
      return;
    }
  g_dbus_connection_call (p->bus, DEVD_NAME, DEVD_PATH, "vibeos.Devd1.Projects", "ListProjects", NULL,
                          G_VARIANT_TYPE ("(a(ssss))"), G_DBUS_CALL_FLAGS_NONE, DEVD_TIMEOUT, p->cancellable,
                          on_projects, p);
}

static gboolean
refresh_now (gpointer data)
{
  Page *p = data;

  p->refresh_id = 0;
  /* (not while a fetch is on its way: its answer is as new) */
  if (p->pending == 0)
    fetch (p);
  return G_SOURCE_REMOVE;
}

static void
on_devd_signal (GDBusConnection *bus, const char *sender, const char *path, const char *interface, const char *signal,
                GVariant *parameters, gpointer data)
{
  Page *p = data;

  /* what the agent writes (SessionOutput, four a second) changes none of the steps */
  if (!strcmp (signal, "SessionOutput") || !strcmp (signal, "JobProgress"))
    return;
  if (!p->refresh_id)
    p->refresh_id = g_timeout_add (400, refresh_now, p);
}

/* ---------------- the page ---------------- */

static GtkWidget *
glyph_label (DictateStepState state)
{
  GtkWidget *image = gtk_image_new_from_icon_name (dictate_step_glyph (state));

  gtk_image_set_pixel_size (GTK_IMAGE (image), 24);
  gtk_widget_add_css_class (image, "dictate-step");
  gtk_widget_add_css_class (image, state == DICTATE_STEP_DONE ? "step-done"
                                   : state == DICTATE_STEP_FAILED ? "step-failed"
                                   : state == DICTATE_STEP_ACTIVE ? "step-active" : "step-todo");
  return image;
}

static const char *
step_word (DictateStepState state)
{
  switch (state)
    {
    case DICTATE_STEP_DONE: return C_("a step of making an app", "Done");
    case DICTATE_STEP_ACTIVE: return C_("a step of making an app", "Now");
    case DICTATE_STEP_FAILED: return C_("a step of making an app", "Failed");
    default: return C_("a step of making an app", "To do");
    }
}

static void
on_new_app (VibeosListRow *row, Page *p)
{
  p->hooks.say (_("I want to make a new app."), p->hooks.data);
}

static void
on_project_row (VibeosListRow *row, Page *p)
{
  open_project (p, g_object_get_data (G_OBJECT (row), "dictate-project"));
}

static void
call_devd_v (Page *p, const char *interface, const char *method, GVariant *params)
{
  g_dbus_connection_call (p->bus, DEVD_NAME, DEVD_PATH, interface, method, params, NULL, G_DBUS_CALL_FLAGS_NONE,
                          DEVD_TIMEOUT, p->cancellable, NULL, NULL);
}

static void
call_devd (Page *p, const char *interface, const char *method, const char *project)
{
  call_devd_v (p, interface, method, g_variant_new ("(s)", project));
}

static void
on_build (VibeosListRow *row, Page *p)
{
  call_devd (p, "vibeos.Devd1.Builds", "StartBuild", p->project);
}

/* a token from this tap (xdg-activation, as any app launch passes one): the preview's window takes the front with
 * it, the same way a freshly started app's does (ns-system.c's start_over) */
static void
on_run (VibeosListRow *row, Page *p)
{
  g_autoptr (GdkAppLaunchContext) context = gdk_display_get_app_launch_context (gtk_widget_get_display (GTK_WIDGET (row)));
  g_autofree char *token = g_app_launch_context_get_startup_notify_id (G_APP_LAUNCH_CONTEXT (context), NULL, NULL);

  call_devd_v (p, "vibeos.Devd1.Runtime", "Launch", g_variant_new ("(ss)", p->project, token ? token : ""));
}

typedef struct {
  Page *page;
  GtkWidget *sheet, *view;
} TaskSheet;

static void
on_task_continue (GtkWidget *button, gpointer data)
{
  TaskSheet *t = data;
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (t->view));
  GtkTextIter start, end;
  g_autofree char *task = NULL;

  gtk_text_buffer_get_bounds (buffer, &start, &end);
  task = g_strstrip (gtk_text_buffer_get_text (buffer, &start, &end, FALSE));
  if (!*task)
    return;
  /* the project's id and the task are the page's and the user's: copied before the sheet goes */
  {
    g_autofree char *project = g_strdup (t->page->project);

    vibeos_sheet_close (VIBEOS_SHEET (t->sheet));
    if (project)
      t->page->hooks.ask (project, task, t->page->hooks.data);
  }
}

/* "Ask the coding agent": what it should do, written here, then the card that asks it. A sheet as tall as the window,
 * so the field and its button stay above the on-screen keyboard */
static void
on_ask_agent (VibeosListRow *row, Page *p)
{
  Item *i = p->items->len ? p->items->pdata[0] : NULL;
  TaskSheet *t;
  GtkWidget *box, *message, *scroll, *button;
  g_autofree char *title = NULL;

  if (!i)
    return;
  t = g_new0 (TaskSheet, 1);
  t->page = p;
  /* TRANSLATORS: a sheet's title; %s is the coding agent's name: Codex */
  title = g_strdup_printf (_("Ask %s"), i->session_name && *i->session_name ? i->session_name : _("the coding agent"));
  t->sheet = vibeos_sheet_new (title);
  vibeos_sheet_set_full_height (VIBEOS_SHEET (t->sheet), TRUE);
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_start (box, 24);
  gtk_widget_set_margin_end (box, 24);
  gtk_widget_set_margin_bottom (box, 16);
  message = gtk_label_new (_("What should it write or change? The next screen shows exactly what is sent."));
  gtk_label_set_wrap (GTK_LABEL (message), TRUE);
  gtk_label_set_xalign (GTK_LABEL (message), 0);
  gtk_widget_add_css_class (message, "dictate-task-hint");
  t->view = gtk_text_view_new ();
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (t->view), GTK_WRAP_WORD_CHAR);
  gtk_widget_add_css_class (t->view, "dictate-task-field");
  scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), t->view);
  gtk_scrolled_window_set_min_content_height (GTK_SCROLLED_WINDOW (scroll), 140);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), 200);
  button = vibeos_text_button_new (_("Continue"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_task_continue), t);
  g_signal_connect_swapped (t->sheet, "destroy", G_CALLBACK (g_free), t);
  gtk_box_append (GTK_BOX (box), message);
  gtk_box_append (GTK_BOX (box), scroll);
  gtk_box_append (GTK_BOX (box), button);
  vibeos_sheet_set_content (VIBEOS_SHEET (t->sheet), box);
  vibeos_sheet_present (VIBEOS_SHEET (t->sheet), p->window);
  gtk_widget_grab_focus (t->view);
}

static GtkWidget *
action_row (GtkWidget *cards, const char *title, const char *summary, GCallback callback, Page *p)
{
  GtkWidget *row = vibeos_list_row_new (title, summary);

  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
  g_signal_connect (row, "clicked", callback, p);
  vibeos_card_list_append (VIBEOS_CARD_LIST (cards), row);
  return row;
}

static void
list_rows (Page *p, GtkWidget *cards)
{
  GtkWidget *row;

  row = vibeos_list_row_new (_("New app"), _("Tell Vibe what it should do"));
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
  g_signal_connect (row, "clicked", G_CALLBACK (on_new_app), p);
  vibeos_card_list_append (VIBEOS_CARD_LIST (cards), row);
  if (p->failed)
    {
      row = vibeos_list_row_new (_("The developer tools did not answer"), _("Go back and open this page again"));
      vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
      vibeos_card_list_append (VIBEOS_CARD_LIST (cards), row);
      return;
    }
  if (!p->items->len)
    return;
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (cards), _("Your apps"));
  for (guint k = 0; k < p->items->len; k++)
    {
      Item *i = p->items->pdata[k];
      g_autofree char *status = dictate_project_status (&i->facts);
      g_autofree char *path = icon_path (i->id);
      GtkWidget *icon = g_file_test (path, G_FILE_TEST_IS_REGULAR) ? gtk_image_new_from_file (path)
                                                                    : gtk_image_new_from_icon_name ("image-missing-symbolic");

      gtk_image_set_pixel_size (GTK_IMAGE (icon), 32);
      row = vibeos_list_row_new (i->name, status);
      vibeos_list_row_set_start_widget (VIBEOS_LIST_ROW (row), icon);
      vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
      g_object_set_data_full (G_OBJECT (row), "dictate-project", g_strdup (i->id), g_free);
      g_signal_connect (row, "clicked", G_CALLBACK (on_project_row), p);
      vibeos_card_list_append (VIBEOS_CARD_LIST (cards), row);
    }
}

static void
project_rows (Page *p, GtkWidget *cards)
{
  Item *i = p->items->len ? p->items->pdata[0] : NULL;
  DictateStepState steps[DICTATE_N_STEPS];
  g_autofree char *status = NULL;

  if (!i)
    {
      GtkWidget *row = vibeos_list_row_new (p->failed ? _("The developer tools did not answer")
                                                      : _("This app is no longer here"), NULL);

      vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
      vibeos_card_list_append (VIBEOS_CARD_LIST (cards), row);
      return;
    }
  dictate_project_steps (&i->facts, steps);
  status = dictate_project_status (&i->facts);
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (cards), status);
  for (guint k = 0; k < DICTATE_N_STEPS; k++)
    {
      GtkWidget *row = vibeos_list_row_new (dictate_step_name (k), NULL);

      vibeos_list_row_set_start_widget (VIBEOS_LIST_ROW (row), glyph_label (steps[k]));
      vibeos_list_row_set_value (VIBEOS_LIST_ROW (row), step_word (steps[k]));
      vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
      vibeos_card_list_append (VIBEOS_CARD_LIST (cards), row);
    }
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (cards), _("Next"));
  {
    g_autofree char *who = g_strdup_printf (_("Ask %s to write or change it"),
                                            i->session_name && *i->session_name ? i->session_name : _("the coding agent"));

    action_row (cards, who, NULL, G_CALLBACK (on_ask_agent), p);
  }
  if (steps[1] == DICTATE_STEP_DONE || steps[2] == DICTATE_STEP_DONE)
    action_row (cards, steps[2] == DICTATE_STEP_DONE ? _("Build again") : _("Build"), NULL, G_CALLBACK (on_build), p);
  if (steps[2] == DICTATE_STEP_DONE)
    action_row (cards, _("Try it"), _("Opens it, as the finished app would run"), G_CALLBACK (on_run), p);
}

static void
show (Page *p)
{
  GtkWidget *cards = vibeos_card_list_new (), *old;

  if (p->project)
    project_rows (p, cards);
  else
    list_rows (p, cards);
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (cards), 8, 24);
  while ((old = gtk_widget_get_first_child (p->holder)))
    gtk_box_remove (GTK_BOX (p->holder), old);
  gtk_box_append (GTK_BOX (p->holder), cards);
}

static void
on_back (VibeosTopBar *bar, Page *p)
{
  vibeos_page_stack_pop (p->pages);
}

static void
page_free (gpointer data)
{
  Page *p = data;

  if (p->refresh_id)
    g_source_remove (p->refresh_id);
  if (p->signals && p->bus)
    g_dbus_connection_signal_unsubscribe (p->bus, p->signals);
  g_cancellable_cancel (p->cancellable);
  g_clear_object (&p->cancellable);
  g_clear_object (&p->bus);
  g_ptr_array_unref (p->items);
  g_free (p->project);
  g_free (p);
}

/* ---------------- the icon, and the picker that changes it ---------------- */

/* where a project's icon lives, never installed: data/<id>.svg beside its vibeos-app.yaml (devd-project.c's own
 * layout for a project, ~/.local/share/vibeos/projects/<id>/, which this is also the running preview's: Bug 3's
 * fix, vibeos-style.c, looks for the same file by the same name from there) */
static char *
icon_path (const char *project)
{
  g_autofree char *name = g_strdup_printf ("%s.svg", project);

  return g_build_filename (g_get_user_data_dir (), "vibeos", "projects", project, "data", name, NULL);
}

/* `glyph` on `color`, the icon's own look (vd_icon_svg), rendered; NULL when either is not good */
static GdkTexture *
glyph_texture (const char *glyph, const char *color)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *svg = vd_icon_svg (glyph, color, &error);
  g_autoptr (GBytes) bytes = svg ? g_bytes_new (svg, strlen (svg)) : NULL;

  return bytes ? gdk_texture_new_from_bytes (bytes, NULL) : NULL;
}

/* the same, as a square image; a generic one when glyph_texture has nothing */
static GtkWidget *
glyph_image (const char *glyph, const char *color, int size)
{
  g_autoptr (GdkTexture) texture = glyph_texture (glyph, color);
  GtkWidget *image = texture ? gtk_image_new_from_paintable (GDK_PAINTABLE (texture))
                             : gtk_image_new_from_icon_name ("image-missing-symbolic");

  gtk_image_set_pixel_size (GTK_IMAGE (image), size);
  return image;
}

typedef struct {
  Page *page;
  GtkWidget *sheet;
  char *glyph;      /* chosen on the picker's first page; NULL until then */
} IconPicker;

static void
icon_picker_free (IconPicker *ip)
{
  g_free (ip->glyph);
  g_free (ip);
}

static void
on_color_picked (GtkFlowBox *flow, GtkFlowBoxChild *child, IconPicker *ip)
{
  const char *color = g_object_get_data (G_OBJECT (child), "dictate-icon-color");

  g_autoptr (GdkTexture) texture = glyph_texture (ip->glyph, color);

  call_devd_v (ip->page, "vibeos.Devd1.Projects", "SetIcon",
              g_variant_new ("(sss)", ip->page->project, ip->glyph, color));
  /* the page's own picture, ahead of devd's answer: what was just chosen, not what is on disk yet */
  if (ip->page->icon_image && texture)
    gtk_image_set_from_paintable (GTK_IMAGE (ip->page->icon_image), GDK_PAINTABLE (texture));
  vibeos_sheet_close (VIBEOS_SHEET (ip->sheet));
}

static GtkWidget *
color_grid (IconPicker *ip)
{
  GtkWidget *flow = gtk_flow_box_new ();

  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (flow), TRUE);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (flow), 5);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (flow), 5);
  gtk_flow_box_set_activate_on_single_click (GTK_FLOW_BOX (flow), TRUE);
  for (guint i = 0; i < G_N_ELEMENTS (icon_picker_colors); i++)
    {
      GtkWidget *image = glyph_image (ip->glyph, icon_picker_colors[i], 48);
      GtkWidget *child;

      gtk_flow_box_append (GTK_FLOW_BOX (flow), image);
      child = gtk_widget_get_parent (image);
      g_object_set_data (G_OBJECT (child), "dictate-icon-color", (gpointer) icon_picker_colors[i]);
    }
  g_signal_connect (flow, "child-activated", G_CALLBACK (on_color_picked), ip);
  return flow;
}

static void
on_glyph_picked (GtkFlowBox *flow, GtkFlowBoxChild *child, IconPicker *ip)
{
  g_free (ip->glyph);
  ip->glyph = g_strdup (g_object_get_data (G_OBJECT (child), "dictate-icon-glyph"));
  vibeos_sheet_push (VIBEOS_SHEET (ip->sheet), _("Choose a colour"), color_grid (ip));
}

static GtkWidget *
glyph_grid (IconPicker *ip)
{
  GtkWidget *scroll = spongy_scroll_view_new ();
  GtkWidget *flow = gtk_flow_box_new ();

  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (flow), TRUE);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (flow), 5);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (flow), 5);
  gtk_flow_box_set_activate_on_single_click (GTK_FLOW_BOX (flow), TRUE);
  for (const VdIconGlyph *g = vd_icon_glyphs; g->name; g++)
    {
      GtkWidget *image = glyph_image (g->name, "#546e7a", 40);
      GtkWidget *child;

      gtk_flow_box_append (GTK_FLOW_BOX (flow), image);
      child = gtk_widget_get_parent (image);
      g_object_set_data (G_OBJECT (child), "dictate-icon-glyph", (gpointer) g->name);
    }
  g_signal_connect (flow, "child-activated", G_CALLBACK (on_glyph_picked), ip);
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), flow);
  return scroll;
}

/* the icon tapped: always the picker, whether the project has its default icon or one already chosen (there is no
 * separate "change" affordance, tapping is the one way in either state) */
static void
on_icon_tapped (VibeosPressable *button, Page *p)
{
  IconPicker *ip = g_new0 (IconPicker, 1);

  ip->page = p;
  ip->sheet = vibeos_sheet_new (_("Choose an icon"));
  vibeos_sheet_set_full_height (VIBEOS_SHEET (ip->sheet), TRUE);
  g_signal_connect_swapped (ip->sheet, "destroy", G_CALLBACK (icon_picker_free), ip);
  vibeos_sheet_set_content (VIBEOS_SHEET (ip->sheet), glyph_grid (ip));
  vibeos_sheet_present (VIBEOS_SHEET (ip->sheet), p->window);
}

/* the project's icon, centred under the top bar: a tap always opens the picker (on_icon_tapped) */
static GtkWidget *
icon_row (Page *p)
{
  g_autofree char *path = icon_path (p->project);
  GtkWidget *button;

  p->icon_image = g_file_test (path, G_FILE_TEST_IS_REGULAR) ? gtk_image_new_from_file (path)
                                                             : gtk_image_new_from_icon_name ("image-missing-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (p->icon_image), 96);
  button = vibeos_pressable_new (p->icon_image);
  gtk_widget_set_halign (button, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_top (button, 16);
  gtk_widget_set_margin_bottom (button, 8);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_CIRCLE, 56);
  g_signal_connect (button, "clicked", G_CALLBACK (on_icon_tapped), p);
  return button;
}

static GtkWidget *
page_new (GtkWidget *window, VibeosPageStack *pages, const DictateProjectsHooks *hooks, const char *project,
          const char *title)
{
  Page *p = g_new0 (Page, 1);
  GtkWidget *bar = vibeos_top_bar_new (title), *scroll = spongy_scroll_view_new ();
  GtkWidget *scrolled = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  p->window = window;
  p->pages = pages;
  p->hooks = *hooks;
  p->project = g_strdup (project);
  p->items = g_ptr_array_new_with_free_func (item_free);
  p->cancellable = g_cancellable_new ();
  p->bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  p->page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  p->holder = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (p->page, "dictate-settings");
  vibeos_top_bar_set_compact (VIBEOS_TOP_BAR (bar), TRUE);
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  g_signal_connect (bar, "back", G_CALLBACK (on_back), p);
  gtk_box_append (GTK_BOX (p->page), bar);
  if (project)
    gtk_box_append (GTK_BOX (scrolled), icon_row (p));
  gtk_box_append (GTK_BOX (scrolled), vibeos_clamp_new (p->holder, VIBEOS_CLAMP_SETTINGS));
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), scrolled);
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_box_append (GTK_BOX (p->page), scroll);
  g_object_set_data_full (G_OBJECT (p->page), "dictate-projects", p, page_free);
  if (p->bus)
    p->signals = g_dbus_connection_signal_subscribe (p->bus, DEVD_NAME, NULL, NULL, DEVD_PATH, NULL,
                                                     G_DBUS_SIGNAL_FLAGS_NONE, on_devd_signal, p, NULL);
  show (p);
  fetch (p);
  return p->page;
}

static void
open_project (Page *p, const char *id)
{
  const char *name = id;

  for (guint k = 0; k < p->items->len; k++)
    {
      Item *i = p->items->pdata[k];

      if (!strcmp (i->id, id))
        name = i->name;
    }
  vibeos_page_stack_push (p->pages, page_new (p->window, p->pages, &p->hooks, id, name));
}

GtkWidget *
dictate_projects_page_new (GtkWidget *window, VibeosPageStack *pages, const DictateProjectsHooks *hooks)
{
  return page_new (window, pages, hooks, NULL, _("Projects"));
}
