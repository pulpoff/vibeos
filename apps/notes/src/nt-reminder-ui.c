/* Choosing a reminder (nt-reminder-ui.h). */
#include "nt-reminder-ui.h"
#include "nt-format.h"
#include "nt-remind.h"
#include "nt-sheets.h"
#include "nt-widgets.h"
#include "nt-window.h"

#include <glib/gi18n.h>
#include <langinfo.h>
#include <vibeos.h>
#include <vibeos-locale.h>

/* ---- the default times ------------------------------------------------------------------------------------------- */

static void
parse_time (NtApp *app, const char *key, int *hour, int *minute)
{
  g_autofree char *value = g_settings_get_string (app->settings, key);

  *hour = 8;
  *minute = 0;
  if (value)
    sscanf (value, "%d:%d", hour, minute);
  *hour = CLAMP (*hour, 0, 23);
  *minute = CLAMP (*minute, 0, 59);
}

/* `days` from today's date at the setting's time, local */
static gint64
at (NtApp *app, const char *key, gint64 now, int days)
{
  g_autoptr(GDateTime) n = g_date_time_new_from_unix_local (now);
  g_autoptr(GDateTime) day = g_date_time_add_days (n, days);
  g_autoptr(GDateTime) t = NULL;
  int hour, minute;

  parse_time (app, key, &hour, &minute);
  t = g_date_time_new_local (g_date_time_get_year (day), g_date_time_get_month (day),
                             g_date_time_get_day_of_month (day), hour, minute, 0);
  return g_date_time_to_unix (t);
}

gint64
nt_reminder_later_today (NtApp *app, gint64 now)
{
  /* the afternoon's time, or the evening's once that is past; tomorrow's morning after both */
  gint64 t = at (app, NT_KEY_AFTERNOON, now, 0);

  if (t > now + 60)
    return t;
  t = at (app, NT_KEY_EVENING, now, 0);
  if (t > now + 60)
    return t;
  return at (app, NT_KEY_MORNING, now, 1);
}

gint64
nt_reminder_tomorrow (NtApp *app, gint64 now)
{
  return at (app, NT_KEY_MORNING, now, 1);
}

/* the first day of the week: 0 Sunday … 6 Saturday, from the locale (as GtkCalendar reads it) */
static int
week_start (void)
{
#ifdef _NL_TIME_FIRST_WEEKDAY
  union { unsigned int word; char *string; } info;
  int origin = 0, first;

  info.string = nl_langinfo (_NL_TIME_FIRST_WEEKDAY);
  first = info.string[0];
  info.string = nl_langinfo (_NL_TIME_WEEK_1STDAY);
  if (info.word == 19971201)
    origin = 1;
  return ((origin + first - 1) % 7 + 7) % 7;
#else
  return 1;
#endif
}

/* ---- what is being chosen ---------------------------------------------------------------------------------------- */

typedef struct {
  NtApp *app;
  GPtrArray *notes;             /* NtNote, ref'd */
  GCallback changed;
  gpointer data;
  GtkWidget *parent;
  /* the dialog's */
  GDate date;
  int hour, minute;
  NtRepeat repeat;
  GtkWidget *date_row, *time_row, *repeat_row;
} Choice;

static void
choice_free (Choice *c)
{
  g_ptr_array_unref (c->notes);
  g_object_unref (c->parent);
  g_free (c);
}

static void
apply (Choice *c, gint64 time, NtRepeat repeat)
{
  for (guint i = 0; i < c->notes->len; i++)
    {
      NtNote *note = c->notes->pdata[i];

      note->reminder.time = time;
      note->reminder.repeat = time ? repeat : NT_REPEAT_NONE;
      /* a new time is notified anew */
      note->reminder.fired = 0;
      if (nt_store_lookup (c->app->store, note->id) == note && (!nt_note_is_empty (note) || time))
        nt_store_save (c->app->store, note);
    }
  if (c->changed)
    ((void (*) (gpointer)) c->changed) (c->data);
}

static void
pick_later (gpointer data)
{
  Choice *c = data;

  apply (c, nt_reminder_later_today (c->app, g_get_real_time () / G_USEC_PER_SEC), NT_REPEAT_NONE);
}

static void
pick_tomorrow (gpointer data)
{
  Choice *c = data;

  apply (c, nt_reminder_tomorrow (c->app, g_get_real_time () / G_USEC_PER_SEC), NT_REPEAT_NONE);
}

static void
pick_next_week (gpointer data)
{
  Choice *c = data;
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  g_autoptr(GDateTime) n = g_date_time_new_from_unix_local (now);
  /* the next first day of the week, in the morning */
  int today = g_date_time_get_day_of_week (n) % 7;      /* 0 Sunday */
  int days = (week_start () - today + 7) % 7;

  apply (c, at (c->app, NT_KEY_MORNING, now, days ? days : 7), NT_REPEAT_NONE);
}

static void
pick_none (gpointer data)
{
  apply (data, 0, NT_REPEAT_NONE);
}

/* ---- the month ------------------------------------------------------------------------------------------------ */

typedef struct {
  Choice *choice;
  GDate shown;                  /* the month shown: its first day */
  GDate picked;
  GtkWidget *title, *grid;
} Month;

static void month_build (Month *m);

static void
on_day (GtkWidget *button, Month *m)
{
  m->picked = *(GDate *) g_object_get_data (G_OBJECT (button), "nt-date");
  month_build (m);
}

static void
on_month_step (GtkWidget *button, Month *m)
{
  int step = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "nt-step"));

  if (step > 0)
    g_date_add_months (&m->shown, 1);
  else
    g_date_subtract_months (&m->shown, 1);
  month_build (m);
}

static void
month_build (Month *m)
{
  GtkWidget *child;
  g_autoptr(GDateTime) first = g_date_time_new_local (g_date_get_year (&m->shown), g_date_get_month (&m->shown), 1, 12,
                                                     0, 0);
  g_autofree char *title = vibeos_format_date (first, "yMMMM");
  int start = week_start ();
  int lead = (g_date_get_weekday (&m->shown) % 7 - start + 7) % 7;       /* GDate: Monday 1 … Sunday 7 */
  int days = g_date_get_days_in_month (g_date_get_month (&m->shown), g_date_get_year (&m->shown));
  GDate today;

  g_date_clear (&today, 1);
  g_date_set_time_t (&today, time (NULL));
  gtk_label_set_text (GTK_LABEL (m->title), title);
  while ((child = gtk_widget_get_first_child (m->grid)))
    gtk_grid_remove (GTK_GRID (m->grid), child);
  /* the weekdays' initials */
  for (int i = 0; i < 7; i++)
    {
      /* 2026-11-01 was a Sunday */
      g_autoptr(GDateTime) d = g_date_time_new_local (2026, 11, 1 + (start + i) % 7, 12, 0, 0);
      g_autofree char *name = vibeos_format_date (d, "EEEEE");

      gtk_grid_attach (GTK_GRID (m->grid), nt_label_new (name, "nt-weekday", FALSE), i, 0, 1, 1);
      gtk_label_set_xalign (GTK_LABEL (gtk_grid_get_child_at (GTK_GRID (m->grid), i, 0)), 0.5);
    }
  for (int day = 1; day <= days; day++)
    {
      int cell = lead + day - 1;
      g_autofree char *text = g_strdup_printf ("%d", day);
      GtkWidget *label = nt_label_new (text, "nt-day-text", FALSE);
      GtkWidget *button = vibeos_pressable_new (label);
      GDate *date = g_new (GDate, 1);

      g_date_clear (date, 1);
      g_date_set_dmy (date, day, g_date_get_month (&m->shown), g_date_get_year (&m->shown));
      gtk_label_set_xalign (GTK_LABEL (label), 0.5);
      gtk_widget_add_css_class (button, "nt-day");
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_CIRCLE, 20);
      if (!g_date_compare (date, &m->picked))
        gtk_widget_add_css_class (button, "picked");
      else if (!g_date_compare (date, &today))
        gtk_widget_add_css_class (button, "today");
      if (g_date_compare (date, &today) < 0)
        gtk_widget_add_css_class (button, "past");
      {
        g_autoptr(GDateTime) dt = g_date_time_new_local (g_date_get_year (date), g_date_get_month (date),
                                                        g_date_get_day (date), 12, 0, 0);
        g_autofree char *name = vibeos_format_date (dt, "yMMMMEEEEd");

        gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
      }
      g_object_set_data_full (G_OBJECT (button), "nt-date", date, g_free);
      g_signal_connect (button, "clicked", G_CALLBACK (on_day), m);
      gtk_grid_attach (GTK_GRID (m->grid), button, cell % 7, 1 + cell / 7, 1, 1);
    }
}

static void update_rows (Choice *c);

static void
on_month_response (VibeosDialog *d, int response, Month *m)
{
  if (response == VIBEOS_RESPONSE_OK)
    {
      m->choice->date = m->picked;
      update_rows (m->choice);
    }
}

static void
choose_date (GtkWidget *row, Choice *c)
{
  VibeosDialog *d = vibeos_dialog_new (NULL);
  Month *m = g_new0 (Month, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *prev = nt_icon_button ("nt-fa-chevron-left-symbolic", _ ("Previous month"));
  GtkWidget *next = nt_icon_button ("nt-fa-chevron-right-symbolic", _ ("Next month"));

  m->choice = c;
  m->picked = c->date;
  g_date_clear (&m->shown, 1);
  g_date_set_dmy (&m->shown, 1, g_date_get_month (&c->date), g_date_get_year (&c->date));
  m->title = nt_label_new ("", "nt-month-title", FALSE);
  gtk_widget_set_hexpand (m->title, TRUE);
  g_object_set_data (G_OBJECT (prev), "nt-step", GINT_TO_POINTER (-1));
  g_object_set_data (G_OBJECT (next), "nt-step", GINT_TO_POINTER (1));
  g_signal_connect (prev, "clicked", G_CALLBACK (on_month_step), m);
  g_signal_connect (next, "clicked", G_CALLBACK (on_month_step), m);
  gtk_box_append (GTK_BOX (head), m->title);
  gtk_box_append (GTK_BOX (head), prev);
  gtk_box_append (GTK_BOX (head), next);
  m->grid = gtk_grid_new ();
  gtk_grid_set_column_homogeneous (GTK_GRID (m->grid), TRUE);
  gtk_widget_add_css_class (m->grid, "nt-month");
  gtk_box_append (GTK_BOX (box), head);
  gtk_box_append (GTK_BOX (box), m->grid);
  g_object_set_data_full (G_OBJECT (box), "nt-month", m, g_free);
  month_build (m);
  vibeos_dialog_set_content (d, box);
  vibeos_dialog_add_button (d, _ ("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _ ("OK"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_month_response), m);
  vibeos_dialog_present (d, row);
}

/* ---- the time and the repeat --------------------------------------------------------------------------------- */

static void
on_time_chosen (int hour, int minute, gpointer data)
{
  Choice *c = data;

  c->hour = hour;
  c->minute = minute;
  update_rows (c);
}

static void
choose_time (GtkWidget *row, Choice *c)
{
  vibeos_time_picker_dialog (row, c->hour, c->minute, on_time_chosen, c, NULL);
}

typedef struct {
  Choice *choice;
  NtRepeat repeat;
} RepeatPick;

static void
on_repeat (gpointer data)
{
  RepeatPick *r = data;

  r->choice->repeat = r->repeat;
  update_rows (r->choice);
}

static void
choose_repeat (GtkWidget *row, Choice *c)
{
  VibeosMenu *menu = vibeos_menu_new ();
  static RepeatPick picks[NT_N_REPEATS];

  for (int i = 0; i < NT_N_REPEATS; i++)
    {
      picks[i].choice = c;
      picks[i].repeat = i;
      vibeos_menu_append (menu, nt_format_repeat (i), on_repeat, &picks[i]);
    }
  vibeos_menu_present (menu, row);
}

static GtkWidget *
dialog_row (const char *icon, Choice *c, GCallback cb)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *image = gtk_image_new_from_icon_name (icon);
  GtkWidget *text = nt_label_new ("", "nt-dialog-row-text", FALSE);
  GtkWidget *chevron = gtk_image_new_from_icon_name ("nt-fa-chevron-down-symbolic");
  GtkWidget *row;

  gtk_image_set_pixel_size (GTK_IMAGE (image), NT_FA_GLYPH);
  gtk_widget_set_size_request (image, 40, -1);
  gtk_image_set_pixel_size (GTK_IMAGE (chevron), 12);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_box_append (GTK_BOX (box), image);
  gtk_box_append (GTK_BOX (box), text);
  gtk_box_append (GTK_BOX (box), chevron);
  row = vibeos_pressable_new (box);
  gtk_widget_add_css_class (row, "nt-dialog-row");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 8);
  g_object_set_data (G_OBJECT (row), "nt-text", text);
  g_signal_connect (row, "clicked", cb, c);
  return row;
}

static gint64
chosen_time (Choice *c)
{
  g_autoptr(GDateTime) t = g_date_time_new_local (g_date_get_year (&c->date), g_date_get_month (&c->date),
                                                  g_date_get_day (&c->date), c->hour, c->minute, 0);

  return t ? g_date_time_to_unix (t) : 0;
}

static void
set_row (GtkWidget *row, const char *text)
{
  gtk_label_set_text (GTK_LABEL (g_object_get_data (G_OBJECT (row), "nt-text")), text);
  gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
}

static void
update_rows (Choice *c)
{
  gint64 t = chosen_time (c);
  g_autofree char *day = nt_format_day (t, g_get_real_time () / G_USEC_PER_SEC);
  g_autofree char *time = nt_format_time (t);

  set_row (c->date_row, day);
  set_row (c->time_row, time);
  set_row (c->repeat_row, nt_format_repeat (c->repeat));
}

static void
on_dialog_response (VibeosDialog *d, int response, Choice *c)
{
  if (response == VIBEOS_RESPONSE_OK)
    {
      gint64 t = chosen_time (c);

      apply (c, t, c->repeat);
      if (t <= g_get_real_time () / G_USEC_PER_SEC && c->repeat == NT_REPEAT_NONE)
        nt_window_snackbar (c->parent, _ ("This time has passed"), NULL, NULL, NULL);
    }
}

static void
on_delete_clicked (GtkWidget *button, Choice *c)
{
  GtkWidget *dialog = gtk_widget_get_ancestor (button, VIBEOS_TYPE_DIALOG);

  apply (c, 0, NT_REPEAT_NONE);
  if (dialog)
    vibeos_dialog_respond (VIBEOS_DIALOG (dialog), VIBEOS_RESPONSE_CANCEL);
}

static void
open_dialog (Choice *c, gboolean existing)
{
  VibeosDialog *d = vibeos_dialog_new (existing ? _ ("Edit reminder") : _ ("Choose date & time"));
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  NtNote *first = c->notes->len ? c->notes->pdata[0] : NULL;
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  gint64 start = first && first->reminder.time ? nt_remind_shown_time (&first->reminder, now)
                                               : nt_reminder_later_today (c->app, now);
  g_autoptr(GDateTime) t = g_date_time_new_from_unix_local (start);

  g_date_clear (&c->date, 1);
  g_date_set_dmy (&c->date, g_date_time_get_day_of_month (t), g_date_time_get_month (t), g_date_time_get_year (t));
  c->hour = g_date_time_get_hour (t);
  c->minute = g_date_time_get_minute (t);
  c->repeat = first && first->reminder.time ? first->reminder.repeat : NT_REPEAT_NONE;
  c->date_row = dialog_row ("nt-fa-calendar-days-symbolic", c, G_CALLBACK (choose_date));
  c->time_row = dialog_row ("nt-fa-clock-symbolic", c, G_CALLBACK (choose_time));
  c->repeat_row = dialog_row ("nt-fa-repeat-symbolic", c, G_CALLBACK (choose_repeat));
  gtk_box_append (GTK_BOX (box), c->date_row);
  gtk_box_append (GTK_BOX (box), c->time_row);
  gtk_box_append (GTK_BOX (box), c->repeat_row);
  update_rows (c);
  vibeos_dialog_set_content (d, box);
  if (existing)
    {
      GtkWidget *remove = vibeos_dialog_add_neutral_button (d, _ ("Delete"));

      g_signal_connect (remove, "clicked", G_CALLBACK (on_delete_clicked), c);
    }
  vibeos_dialog_add_button (d, _ ("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _ ("Save"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_dialog_response), c);
  g_object_set_data_full (G_OBJECT (d), "nt-choice", c, (GDestroyNotify) choice_free);
  vibeos_dialog_present (d, c->parent);
}

static void
pick_custom (gpointer data)
{
  Choice *c = data;
  Choice *copy = g_new0 (Choice, 1);

  /* the sheet's choice goes with the sheet; the dialog keeps its own */
  *copy = *c;
  copy->notes = g_ptr_array_ref (c->notes);
  copy->parent = g_object_ref (c->parent);
  open_dialog (copy, FALSE);
}

void
nt_reminder_choose (GtkWidget *parent, NtApp *app, GPtrArray *notes, GCallback changed, gpointer data)
{
  Choice *c = g_new0 (Choice, 1);
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  gboolean existing = FALSE;
  g_autofree char *later = NULL, *tomorrow = NULL, *next = NULL;
  g_autofree char *later_t = NULL, *tomorrow_t = NULL;
  GtkWidget *sheet;

  c->app = app;
  c->notes = g_ptr_array_new_with_free_func ((GDestroyNotify) nt_note_unref);
  for (guint i = 0; i < notes->len; i++)
    {
      g_ptr_array_add (c->notes, nt_note_ref (notes->pdata[i]));
      existing = existing || ((NtNote *) notes->pdata[i])->reminder.time;
    }
  c->changed = changed;
  c->data = data;
  c->parent = g_object_ref (parent);
  /* one note with a reminder: its dialog at once, with Delete */
  if (existing && notes->len == 1)
    {
      open_dialog (c, TRUE);
      return;
    }
  later_t = nt_format_time (nt_reminder_later_today (app, now));
  tomorrow_t = nt_format_time (nt_reminder_tomorrow (app, now));
  /* TRANSLATORS: a quick reminder; %s is its time ("18:00") */
  later = g_strdup_printf (_ ("Later today, %s"), later_t);
  /* TRANSLATORS: a quick reminder; %s is its time ("08:00") */
  tomorrow = g_strdup_printf (_ ("Tomorrow, %s"), tomorrow_t);
  {
    g_autoptr(GDateTime) n = g_date_time_new_from_unix_local (now);
    int today = g_date_time_get_day_of_week (n) % 7;
    int days = (week_start () - today + 7) % 7;
    g_autoptr(GDateTime) d = g_date_time_add_days (n, days ? days : 7);
    g_autofree char *weekday = vibeos_format_date (d, "EEEE");

    /* TRANSLATORS: a quick reminder; %1$s the weekday ("Monday"), %2$s the time ("08:00") */
    next = g_strdup_printf (_ ("%1$s, %2$s"), weekday, tomorrow_t);
  }
  {
    NtSheetRow rows[] = {
      { "nt-fa-clock-symbolic", later, pick_later },
      { "nt-fa-clock-symbolic", tomorrow, pick_tomorrow },
      { "nt-fa-clock-symbolic", next, pick_next_week },
      { "nt-fa-calendar-days-symbolic", _ ("Choose a date & time"), pick_custom },
      { NULL },
      { NULL },
    };

    if (existing)
      rows[4] = (NtSheetRow) { "nt-fa-bell-slash-symbolic", _ ("Delete reminder"), pick_none };
    sheet = nt_sheet_rows (parent, _ ("Remind me later"), rows, c);
    /* the labels were the sheet's to copy; the choice is kept with it */
    g_object_set_data_full (G_OBJECT (sheet), "nt-choice", c, (GDestroyNotify) choice_free);
  }
}
