/* The window and its main screen (nt-window.h). */
#include "nt-window.h"
#include "nt-card.h"
#include "nt-drawer.h"
#include "nt-editor.h"
#include "nt-grid.h"
#include "nt-labels.h"
#include "nt-reminder-ui.h"
#include "nt-remind.h"
#include "nt-search.h"
#include "nt-settings.h"
#include "nt-sheets.h"
#include "nt-widgets.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define WIDE 600                /* from here the rail, and the editor a card over the notes when ... */
#define FLOAT_MIN_HEIGHT 480    /* ... the window is this tall too */

typedef struct {
  NtApp *app;
  GtkWidget *window;
  GtkWidget *row;               /* the rail on a wide window, then the pages */
  VibeosPageStack *pages;       /* the main screen, then what is opened over it */
  GtkWidget *home;              /* the main screen: an overlay */
  GtkWidget *bars;              /* the search pill, a view's top bar, the selection's bar */
  GtkWidget *pill, *pill_toggle, *title_menu;
  GtkWidget *pill_box, *pill_hint, *pill_search, *pill_more, *pill_end;   /* (sync_pill) */
  VibeosTopBar *title_bar;
  GtkWidget *title_toggle, *title_search, *title_more;
  GtkWidget *select_bar, *select_count, *select_pin, *select_remind, *select_color, *select_label, *select_more;
  GtkWidget *scroll, *grid, *empty, *banner;
  GtkWidget *bottom;            /* the bar of new notes */
  GHashTable *cards;            /* note id -> NtCard */
  GHashTable *selected;         /* note ids */
  NtQuery query;
  char *label;                  /* the label view's */
  NtDrawer *drawer;
  GtkWidget *snackbar, *back_marker;
  GtkWidget *editor;            /* the editor open, in the page stack or the card */
  GtkWidget *editor_layer, *editor_card;
  GtkWidget *rail_box, *rail_scrim;     /* the rail, and the editor's scrim over it too */
  VibeosLayout *layout;
  guint refresh_id;
  gboolean wide;                /* the rail instead of the drawer's ☰ */
  gboolean floating;            /* the editor a card over the notes, not a page of its own */
  /* what an undo in a snackbar brings back */
  GPtrArray *undo_notes;
  int undo_kind;
} Win;

static Win *
win_of (GtkWidget *any)
{
  GtkRoot *root = any ? gtk_widget_get_root (any) : NULL;

  if (!root && any && g_object_get_data (G_OBJECT (any), "nt-win"))
    return g_object_get_data (G_OBJECT (any), "nt-win");
  return root ? g_object_get_data (G_OBJECT (root), "nt-win") : NULL;
}

static void refresh (Win *w);
static void update_bars (Win *w);
static void close_editor (Win *w);

/* ---- the notes shown --------------------------------------------------------------------------------------------- */

static void
queue_refresh (Win *w)
{
  if (!w->refresh_id)
    w->refresh_id = g_idle_add_once ((GSourceOnceFunc) refresh, w);
}

static void
on_card_tapped (NtCard *card, Win *w)
{
  NtNote *note = nt_card_get_note (card);

  if (g_hash_table_size (w->selected))
    {
      if (!g_hash_table_remove (w->selected, note->id))
        g_hash_table_add (w->selected, g_strdup (note->id));
      nt_card_set_selected (card, g_hash_table_contains (w->selected, note->id));
      update_bars (w);
      return;
    }
  nt_window_open_note (w->window, note);
}

static void
on_card_held (NtCard *card, Win *w)
{
  NtNote *note = nt_card_get_note (card);

  if (!g_hash_table_remove (w->selected, note->id))
    g_hash_table_add (w->selected, g_strdup (note->id));
  nt_card_set_selected (card, g_hash_table_contains (w->selected, note->id));
  update_bars (w);
}

static GtkWidget *
card_for (Win *w, NtNote *note)
{
  GtkWidget *card = g_hash_table_lookup (w->cards, note->id);

  if (!card)
    {
      card = nt_card_new (w->app->store, note);
      g_signal_connect (card, "tapped", G_CALLBACK (on_card_tapped), w);
      g_signal_connect (card, "held", G_CALLBACK (on_card_held), w);
      g_hash_table_replace (w->cards, g_strdup (note->id), g_object_ref_sink (card));
    }
  nt_card_set_wide (NT_CARD (card), nt_grid_get_list (NT_GRID (w->grid)));
  nt_card_set_selected (NT_CARD (card), g_hash_table_contains (w->selected, note->id));
  return card;
}

static GtkWidget *
section (const char *title)
{
  GtkWidget *label = nt_label_new (title, "nt-section", FALSE);

  gtk_accessible_update_property (GTK_ACCESSIBLE (label), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
  return label;
}

static const char *
empty_text (Win *w, const char **icon)
{
  switch (w->query.view)
    {
    case NT_VIEW_REMINDERS:
      *icon = "nt-fa-bell-symbolic";
      return _ ("Notes with upcoming reminders appear here");
    case NT_VIEW_LABEL:
      *icon = "nt-fa-tag-symbolic";
      return _ ("No notes with this label yet");
    case NT_VIEW_ARCHIVE:
      *icon = "nt-fa-box-archive-symbolic";
      return _ ("Your archived notes appear here");
    case NT_VIEW_TRASH:
      *icon = "nt-fa-trash-can-symbolic";
      return _ ("No notes in Trash");
    default:
      *icon = "nt-fa-lightbulb-symbolic";
      return _ ("Notes you add appear here");
    }
}

static void
refresh (Win *w)
{
  g_autoptr(GPtrArray) notes = NULL;
  g_autoptr(GPtrArray) children = g_ptr_array_new ();
  guint pinned, upcoming;
  const char *icon;

  w->refresh_id = 0;
  notes = nt_query_run (&w->query, w->app->store);
  /* a note being written that is still empty is not one yet */
  for (guint i = notes->len; i > 0; i--)
    if (nt_note_is_empty (notes->pdata[i - 1]))
      g_ptr_array_remove_index (notes, i - 1);
  pinned = nt_query_pinned (&w->query, notes);
  upcoming = w->query.view == NT_VIEW_REMINDERS ? nt_query_upcoming (&w->query, notes) : 0;
  /* the selection keeps only what is still shown */
  {
    GHashTableIter iter;
    gpointer key;

    g_hash_table_iter_init (&iter, w->selected);
    while (g_hash_table_iter_next (&iter, &key, NULL))
      {
        gboolean shown = FALSE;

        for (guint i = 0; i < notes->len && !shown; i++)
          shown = !g_strcmp0 (((NtNote *) notes->pdata[i])->id, key);
        if (!shown)
          g_hash_table_iter_remove (&iter);
      }
  }
  for (guint i = 0; i < notes->len; i++)
    {
      NtNote *note = notes->pdata[i];

      if (i == 0 && pinned > 0)
        g_ptr_array_add (children, section (_ ("Pinned")));
      if (i == pinned && pinned > 0)
        g_ptr_array_add (children, section (_ ("Others")));
      /* the Reminders screen: the upcoming ones, then the sent ones */
      if (w->query.view == NT_VIEW_REMINDERS && upcoming < notes->len && ((i == 0 && upcoming > 0) || i == upcoming))
        g_ptr_array_add (children, section (i == upcoming ? _ ("Sent") : _ ("Upcoming")));
      /* a label's view shows its archived notes after the others */
      if (w->query.view == NT_VIEW_LABEL && note->archived
          && (i == 0 || !((NtNote *) notes->pdata[i - 1])->archived))
        g_ptr_array_add (children, section (C_ ("the archived notes", "Archive")));
      g_ptr_array_add (children, card_for (w, note));
    }
  nt_grid_set_children (NT_GRID (w->grid), children);
  gtk_label_set_text (GTK_LABEL (gtk_widget_get_last_child (w->empty)), empty_text (w, &icon));
  gtk_image_set_from_icon_name (GTK_IMAGE (gtk_widget_get_first_child (w->empty)), icon);
  gtk_widget_set_visible (w->empty, notes->len == 0);
  gtk_widget_set_visible (w->banner, w->query.view == NT_VIEW_TRASH && notes->len > 0);
  update_bars (w);
}

static void
on_note_added (NtStore *store, NtNote *note, Win *w)
{
  queue_refresh (w);
}

static void
on_note_changed (NtStore *store, NtNote *note, Win *w)
{
  GtkWidget *card = g_hash_table_lookup (w->cards, note->id);

  if (card)
    nt_card_update (NT_CARD (card));
  if (w->editor && nt_editor_get_note (NT_EDITOR (w->editor)) == note)
    nt_editor_reload (NT_EDITOR (w->editor));
  queue_refresh (w);
}

static void
on_note_removed (NtStore *store, const char *id, Win *w)
{
  g_hash_table_remove (w->cards, id);
  g_hash_table_remove (w->selected, id);
  queue_refresh (w);
}

static void
on_labels_changed (NtStore *store, Win *w)
{
  GHashTableIter iter;
  gpointer value;

  /* the cards' chips, and a label view whose label went */
  g_hash_table_iter_init (&iter, w->cards);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    nt_card_update (value);
  nt_drawer_refresh (w->drawer);
  if (w->query.view == NT_VIEW_LABEL && !nt_store_find_label (store, w->label))
    nt_window_show_view (w->window, NT_VIEW_NOTES, NULL);
  else
    {
      update_bars (w);
      queue_refresh (w);
    }
}

/* ---- the selection ----------------------------------------------------------------------------------------------- */

static GPtrArray *
selected_notes (Win *w)
{
  GPtrArray *notes = g_ptr_array_new ();
  GHashTableIter iter;
  gpointer key;

  g_hash_table_iter_init (&iter, w->selected);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    {
      NtNote *note = nt_store_lookup (w->app->store, key);

      if (note)
        g_ptr_array_add (notes, note);
    }
  return notes;
}

static void
clear_selection (Win *w)
{
  GHashTableIter iter;
  gpointer key;

  g_hash_table_iter_init (&iter, w->selected);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    {
      GtkWidget *card = g_hash_table_lookup (w->cards, key);

      if (card)
        nt_card_set_selected (NT_CARD (card), FALSE);
    }
  g_hash_table_remove_all (w->selected);
  update_bars (w);
}

static void
remember (Win *w, GPtrArray *notes, int kind)
{
  g_ptr_array_set_size (w->undo_notes, 0);
  for (guint i = 0; i < notes->len; i++)
    g_ptr_array_add (w->undo_notes, g_strdup (((NtNote *) notes->pdata[i])->id));
  w->undo_kind = kind;
}

static void
undo_last (gpointer data)
{
  Win *w = data;

  for (guint i = 0; i < w->undo_notes->len; i++)
    {
      NtNote *note = nt_store_lookup (w->app->store, w->undo_notes->pdata[i]);

      if (!note)
        continue;
      switch (w->undo_kind)
        {
        case NT_CLOSED_ARCHIVED:
          note->archived = FALSE;
          break;
        case NT_CLOSED_UNARCHIVED:
          note->archived = TRUE;
          break;
        case NT_CLOSED_TRASHED:
          note->trashed = 0;
          break;
        case NT_CLOSED_RESTORED:
          note->trashed = g_get_real_time () / G_USEC_PER_SEC;
          break;
        default:
          break;
        }
      nt_store_save (w->app->store, note);
    }
  g_ptr_array_set_size (w->undo_notes, 0);
}

static void
tell (Win *w, int kind, guint n)
{
  const char *text = NULL;

  switch (kind)
    {
    case NT_CLOSED_ARCHIVED:
      text = g_dngettext (NULL, "Note archived", "Notes archived", n);
      break;
    case NT_CLOSED_UNARCHIVED:
      text = g_dngettext (NULL, "Note unarchived", "Notes unarchived", n);
      break;
    case NT_CLOSED_TRASHED:
      text = g_dngettext (NULL, "Note moved to Trash", "Notes moved to Trash", n);
      break;
    case NT_CLOSED_RESTORED:
      text = g_dngettext (NULL, "Note restored", "Notes restored", n);
      break;
    case NT_CLOSED_DELETED:
      text = g_dngettext (NULL, "Note deleted", "Notes deleted", n);
      vibeos_snackbar_show (VIBEOS_SNACKBAR (w->snackbar), text, NULL, NULL, NULL, VIBEOS_SNACKBAR_LONG);
      return;
    case NT_CLOSED_DISCARDED:
      vibeos_snackbar_show (VIBEOS_SNACKBAR (w->snackbar), _ ("Empty note discarded"), NULL, NULL, NULL,
                            VIBEOS_SNACKBAR_LONG);
      return;
    default:
      return;
    }
  vibeos_snackbar_show (VIBEOS_SNACKBAR (w->snackbar), text, _ ("Undo"), undo_last, w, VIBEOS_SNACKBAR_LONG);
}

static void
on_select_close (Win *w)
{
  clear_selection (w);
}

static void
on_select_pin (Win *w)
{
  g_autoptr(GPtrArray) notes = selected_notes (w);
  gboolean all = TRUE;

  for (guint i = 0; i < notes->len; i++)
    all = all && ((NtNote *) notes->pdata[i])->pinned;
  for (guint i = 0; i < notes->len; i++)
    {
      NtNote *note = notes->pdata[i];

      note->pinned = !all;
      /* a pinned archived note comes back among the notes */
      if (note->pinned)
        note->archived = FALSE;
      nt_store_save (w->app->store, note);
    }
  clear_selection (w);
}

static void
after_bulk (gpointer data)
{
  Win *w = data;

  clear_selection (w);
  queue_refresh (w);
}

static void
on_select_remind (Win *w)
{
  g_autoptr(GPtrArray) notes = selected_notes (w);

  nt_reminder_choose (w->window, w->app, notes, G_CALLBACK (after_bulk), w);
}

static void
on_bulk_color (int color, int background, gpointer data)
{
  Win *w = data;
  g_autoptr(GPtrArray) notes = selected_notes (w);

  for (guint i = 0; i < notes->len; i++)
    {
      NtNote *note = notes->pdata[i];

      if (color >= 0)
        note->color = color;
      if (background >= 0)
        note->background = background;
      nt_store_save (w->app->store, note);
    }
}

static void
on_select_color (Win *w)
{
  g_autoptr(GPtrArray) notes = selected_notes (w);
  int color = notes->len ? (int) ((NtNote *) notes->pdata[0])->color : -1;

  for (guint i = 1; i < notes->len; i++)
    if ((int) ((NtNote *) notes->pdata[i])->color != color)
      color = -1;
  nt_sheet_colors (w->window, color, -1, FALSE, on_bulk_color, w);
}

static void
on_select_label (Win *w)
{
  g_autoptr(GPtrArray) notes = selected_notes (w);

  nt_window_push (w->window, nt_labels_picker (w->app, notes, NULL, NULL));
}

static void
bulk (Win *w, int kind)
{
  g_autoptr(GPtrArray) notes = selected_notes (w);
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;

  for (guint i = 0; i < notes->len; i++)
    {
      NtNote *note = notes->pdata[i];

      switch (kind)
        {
        case NT_CLOSED_ARCHIVED:
          note->archived = TRUE;
          note->pinned = FALSE;
          nt_store_save (w->app->store, note);
          break;
        case NT_CLOSED_UNARCHIVED:
          note->archived = FALSE;
          nt_store_save (w->app->store, note);
          break;
        case NT_CLOSED_TRASHED:
          nt_store_trash (w->app->store, note, now);
          break;
        case NT_CLOSED_RESTORED:
          nt_store_restore (w->app->store, note);
          break;
        default:
          break;
        }
    }
  remember (w, notes, kind);
  tell (w, kind, notes->len);
  clear_selection (w);
}

static void bulk_archive (gpointer data) { bulk (data, NT_CLOSED_ARCHIVED); }
static void bulk_unarchive (gpointer data) { bulk (data, NT_CLOSED_UNARCHIVED); }
static void bulk_trash (gpointer data) { bulk (data, NT_CLOSED_TRASHED); }
static void bulk_restore (gpointer data) { bulk (data, NT_CLOSED_RESTORED); }

static void
bulk_copy (gpointer data)
{
  Win *w = data;
  g_autoptr(GPtrArray) notes = selected_notes (w);

  for (guint i = 0; i < notes->len; i++)
    nt_store_copy (w->app->store, notes->pdata[i]);
  clear_selection (w);
}

static void
bulk_send (gpointer data)
{
  Win *w = data;
  g_autoptr(GPtrArray) notes = selected_notes (w);

  if (notes->len == 1)
    nt_sheet_send (w->window, w->app->store, notes->pdata[0]);
}

static void
on_delete_forever (VibeosDialog *dialog, int response, gpointer data)
{
  Win *w = data;
  g_autoptr(GPtrArray) notes = NULL;
  guint n;

  if (response != VIBEOS_RESPONSE_OK)
    return;
  notes = selected_notes (w);
  n = notes->len;
  for (guint i = 0; i < notes->len; i++)
    nt_store_delete (w->app->store, notes->pdata[i]);
  tell (w, NT_CLOSED_DELETED, n);
  clear_selection (w);
}

static void
bulk_delete_forever (gpointer data)
{
  Win *w = data;
  guint n = g_hash_table_size (w->selected);
  VibeosDialog *d = vibeos_dialog_new (NULL);

  vibeos_dialog_set_message (d, g_dngettext (NULL, "Delete this note forever?", "Delete these notes forever?", n));
  vibeos_dialog_add_button (d, _ ("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _ ("Delete"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_delete_forever), w);
  vibeos_dialog_present (d, w->window);
}

static void
on_select_more (Win *w)
{
  VibeosMenu *menu = vibeos_menu_new ();
  guint n = g_hash_table_size (w->selected);

  if (w->query.view == NT_VIEW_TRASH)
    {
      vibeos_menu_append (menu, _ ("Restore"), bulk_restore, w);
      vibeos_menu_append (menu, _ ("Delete forever"), bulk_delete_forever, w);
    }
  else
    {
      if (w->query.view == NT_VIEW_ARCHIVE)
        vibeos_menu_append (menu, _ ("Unarchive"), bulk_unarchive, w);
      else
        vibeos_menu_append (menu, _ ("Archive"), bulk_archive, w);
      vibeos_menu_append (menu, _ ("Delete"), bulk_trash, w);
      vibeos_menu_append (menu, _ ("Make a copy"), bulk_copy, w);
      if (n == 1)
        vibeos_menu_append (menu, _ ("Send"), bulk_send, w);
    }
  vibeos_menu_present (menu, w->select_more);
}

/* ---- the bars ---------------------------------------------------------------------------------------------------- */

static gboolean
has_back (Win *w)
{
  return nt_drawer_is_open (w->drawer) || g_hash_table_size (w->selected) > 0 || w->editor
         || vibeos_page_stack_get_depth (w->pages) > 1 || w->query.view != NT_VIEW_NOTES;
}

static const char *
view_title (Win *w)
{
  NtLabel *label;

  switch (w->query.view)
    {
    case NT_VIEW_REMINDERS:
      return _ ("Reminders");
    case NT_VIEW_ARCHIVE:
      return C_ ("the archived notes", "Archive");
    case NT_VIEW_TRASH:
      return _ ("Trash");
    case NT_VIEW_LABEL:
      label = nt_store_find_label (w->app->store, w->label);
      return label ? label->name : "";
    default:
      return _ ("Notes");
    }
}

static void
update_bars (Win *w)
{
  guint n = g_hash_table_size (w->selected);
  gboolean list = nt_grid_get_list (NT_GRID (w->grid));
  const char *toggle = list ? "nt-fa-table-cells-large-symbolic" : "nt-fa-list-symbolic";
  const char *toggle_name = list ? _ ("Grid view") : _ ("List view");

  if (n > 0)
    {
      g_autofree char *count = g_strdup_printf ("%u", n);
      gboolean trash = w->query.view == NT_VIEW_TRASH;
      g_autoptr(GPtrArray) notes = selected_notes (w);
      gboolean all_pinned = notes->len > 0;

      for (guint i = 0; i < notes->len; i++)
        all_pinned = all_pinned && ((NtNote *) notes->pdata[i])->pinned;
      gtk_label_set_text (GTK_LABEL (w->select_count), count);
      gtk_widget_set_visible (w->select_pin, !trash);
      gtk_widget_set_visible (w->select_remind, !trash);
      gtk_widget_set_visible (w->select_color, !trash);
      gtk_widget_set_visible (w->select_label, !trash);
      vibeos_fab_set_icon (VIBEOS_PRESSABLE (w->select_pin), all_pinned ? "nt-fa-thumbtack-slash-symbolic"
                                                                          : "nt-fa-thumbtack-symbolic");
      gtk_accessible_update_property (GTK_ACCESSIBLE (w->select_pin), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      all_pinned ? _ ("Unpin") : _ ("Pin"), -1);
      gtk_stack_set_visible_child_name (GTK_STACK (w->bars), "select");
    }
  else if (w->query.view == NT_VIEW_NOTES)
    gtk_stack_set_visible_child_name (GTK_STACK (w->bars), "pill");
  else
    {
      vibeos_top_bar_set_title (w->title_bar, view_title (w));
      gtk_widget_set_visible (w->title_more, w->query.view == NT_VIEW_TRASH || w->query.view == NT_VIEW_LABEL);
      gtk_stack_set_visible_child_name (GTK_STACK (w->bars), "title");
    }
  vibeos_fab_set_icon (VIBEOS_PRESSABLE (w->pill_toggle), toggle);
  vibeos_fab_set_icon (VIBEOS_PRESSABLE (w->title_toggle), toggle);
  gtk_accessible_update_property (GTK_ACCESSIBLE (w->pill_toggle), GTK_ACCESSIBLE_PROPERTY_LABEL, toggle_name, -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (w->title_toggle), GTK_ACCESSIBLE_PROPERTY_LABEL, toggle_name, -1);
  /* new notes from the main screen, Reminders and a label's view; none from Archive and Trash */
  gtk_widget_set_visible (w->bottom, n == 0 && w->query.view != NT_VIEW_ARCHIVE && w->query.view != NT_VIEW_TRASH);
  gtk_widget_set_visible (w->back_marker, has_back (w));
}

static void
on_menu (Win *w)
{
  nt_drawer_open (w->drawer, !nt_drawer_is_open (w->drawer));
  update_bars (w);
}

static void
on_toggle_view (Win *w)
{
  gboolean list = !nt_grid_get_list (NT_GRID (w->grid));

  g_settings_set_boolean (w->app->settings, NT_KEY_LIST_VIEW, list);
}

static void
apply_list_view (Win *w)
{
  gboolean list = g_settings_get_boolean (w->app->settings, NT_KEY_LIST_VIEW);
  GHashTableIter iter;
  gpointer value;

  nt_grid_set_list (NT_GRID (w->grid), list);
  g_hash_table_iter_init (&iter, w->cards);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    nt_card_set_wide (value, list);
  update_bars (w);
}

static void
on_search (Win *w)
{
  nt_search_open (w->window, w->app);
}

static void
on_empty_trash_response (VibeosDialog *d, int response, gpointer data)
{
  Win *w = data;

  if (response == VIBEOS_RESPONSE_OK)
    nt_store_empty_trash (w->app->store);
}

static void
empty_trash (gpointer data)
{
  Win *w = data;
  VibeosDialog *d = vibeos_dialog_new (NULL);

  vibeos_dialog_set_message (d, _ ("Empty Trash? All notes in Trash will be deleted forever."));
  vibeos_dialog_add_button (d, _ ("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _ ("Empty Trash"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_empty_trash_response), w);
  vibeos_dialog_present (d, w->window);
}

static void
on_rename_response (VibeosDialog *d, int response, gpointer data)
{
  Win *w = data;
  GtkWidget *entry = g_object_get_data (G_OBJECT (d), "entry");
  NtLabel *label = nt_store_find_label (w->app->store, w->label);

  if (response != VIBEOS_RESPONSE_OK || !label)
    return;
  if (!nt_store_rename_label (w->app->store, label, gtk_editable_get_text (GTK_EDITABLE (entry))))
    vibeos_snackbar_show (VIBEOS_SNACKBAR (w->snackbar), _ ("A label with that name already exists"), NULL, NULL, NULL,
                          VIBEOS_SNACKBAR_LONG);
}

static void
rename_label (gpointer data)
{
  Win *w = data;
  NtLabel *label = nt_store_find_label (w->app->store, w->label);
  VibeosDialog *d;
  GtkWidget *entry;

  if (!label)
    return;
  d = vibeos_dialog_new (_ ("Rename label"));
  entry = gtk_entry_new ();
  gtk_widget_add_css_class (entry, "vibeos-entry");
  gtk_editable_set_text (GTK_EDITABLE (entry), label->name);
  gtk_entry_set_activates_default (GTK_ENTRY (entry), TRUE);
  vibeos_dialog_set_content (d, entry);
  g_object_set_data (G_OBJECT (d), "entry", entry);
  vibeos_dialog_add_button (d, _ ("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _ ("Rename"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_rename_response), w);
  vibeos_dialog_present (d, w->window);
}

static void
on_delete_label_response (VibeosDialog *d, int response, gpointer data)
{
  Win *w = data;
  NtLabel *label = nt_store_find_label (w->app->store, w->label);

  if (response == VIBEOS_RESPONSE_OK && label)
    nt_store_delete_label (w->app->store, label);
}

static void
delete_label (gpointer data)
{
  Win *w = data;
  VibeosDialog *d = vibeos_dialog_new (_ ("Delete label?"));

  vibeos_dialog_set_message (d, _ ("The label is taken off all your notes and deleted. The notes stay."));
  vibeos_dialog_add_button (d, _ ("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _ ("Delete"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_delete_label_response), w);
  vibeos_dialog_present (d, w->window);
}

static const VibeosAboutSection about_legal[] = {
  { N_ ("Icons"), N_ ("Font Awesome Free by Fonticons, Inc., under <a href=\"https://creativecommons.org/licenses/by/4.0/\">CC BY 4.0</a>.") },
  { NULL }
};
static const VibeosAboutInfo about = { .name = N_ ("Notes"), .icon_name = NT_APP_ID, .legal = about_legal };

static void
open_settings (gpointer data)
{
  nt_window_show_settings (((Win *) data)->window);
}

static void
on_more (GtkWidget *button, Win *w)
{
  VibeosMenu *menu = vibeos_menu_new ();

  if (w->query.view == NT_VIEW_TRASH)
    vibeos_menu_append (menu, _ ("Empty Trash"), empty_trash, w);
  else if (w->query.view == NT_VIEW_LABEL)
    {
      vibeos_menu_append (menu, _ ("Rename label"), rename_label, w);
      vibeos_menu_append (menu, _ ("Delete label"), delete_label, w);
    }
  vibeos_menu_append (menu, _ ("Settings"), open_settings, w);
  vibeos_menu_append_about (menu, &about);
  vibeos_menu_present (menu, button);
}

/* As a tablet's window of its own (vibeos-window-mode.h): the view's toggle and the ⋮ out of the pill, at the header's
 * end, the ⋮ one target before the window's × as every header's (the owner's one rule; it was 276 dp from it, the
 * pill in the window's middle: the owner's Mi Pad round, 12-19), and the pill, the search alone, in the window's
 * middle; with too little room left to take hold of the window there, the search its magnifier only
 * (vibeos-search.h). Full screen, the pill as Keep's: ☰, the search, the view's toggle and ⋮. */
static void
sync_pill (Win *w)
{
  gboolean out = gtk_widget_has_css_class (w->window, "vibeos-floating");
  gboolean collapsed = out && gtk_widget_has_css_class (gtk_widget_get_parent (gtk_widget_get_parent (w->pill_box)),
                                                         "vibeos-search-collapsed");
  GtkWidget *to = out ? w->pill_end : w->pill_box;

  gtk_widget_set_visible (w->pill_hint, !collapsed);
  gtk_widget_set_visible (w->pill_search, collapsed);
  if (gtk_widget_get_parent (w->pill_toggle) == to)
    return;
  g_object_ref (w->pill_toggle);
  g_object_ref (w->pill_more);
  gtk_box_remove (GTK_BOX (gtk_widget_get_parent (w->pill_toggle)), w->pill_toggle);
  gtk_box_remove (GTK_BOX (gtk_widget_get_parent (w->pill_more)), w->pill_more);
  gtk_box_append (GTK_BOX (to), w->pill_toggle);
  gtk_box_append (GTK_BOX (to), w->pill_more);
  g_object_unref (w->pill_toggle);
  g_object_unref (w->pill_more);
  gtk_widget_set_visible (w->pill_end, out);
}

static void
on_pill_state (GtkWidget *widget, GParamSpec *pspec, Win *w)
{
  sync_pill (w);
}

static GtkWidget *
make_pill (Win *w)
{
  GtkWidget *pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *menu = nt_icon_button ("vibeos-menu-symbolic", _ ("Open the drawer"));
  GtkWidget *hint = nt_label_new (_ ("Search your notes"), "nt-pill-hint", FALSE);
  GtkWidget *hint_box = vibeos_pressable_new (hint);
  GtkWidget *more = nt_icon_button ("vibeos-more-symbolic", _ ("More options"));

  gtk_widget_add_css_class (pill, "nt-pill");
  /* the hint gives way (…) rather than widen the pill past its window: as a window of its own the pill also makes
   * room for the window's × at its end, and a 360 dp window was then 407 dp wide, which a compositor refuses */
  gtk_label_set_ellipsize (GTK_LABEL (hint), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (hint_box, TRUE);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (hint_box), VIBEOS_RIPPLE_BOUNDED, 0);
  gtk_accessible_update_property (GTK_ACCESSIBLE (hint_box), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Search your notes"), -1);
  g_signal_connect_swapped (menu, "clicked", G_CALLBACK (on_menu), w);
  g_signal_connect_swapped (hint_box, "clicked", G_CALLBACK (on_search), w);
  w->pill_toggle = nt_icon_button ("nt-fa-list-symbolic", _ ("List view"));
  g_signal_connect_swapped (w->pill_toggle, "clicked", G_CALLBACK (on_toggle_view), w);
  g_signal_connect (more, "clicked", G_CALLBACK (on_more), w);
  w->pill = menu;
  w->pill_box = pill;
  w->pill_hint = hint_box;
  w->pill_more = more;
  w->pill_search = nt_icon_button ("system-search-symbolic", _ ("Search your notes"));
  g_signal_connect_swapped (w->pill_search, "clicked", G_CALLBACK (on_search), w);
  gtk_widget_set_visible (w->pill_search, FALSE);
  gtk_box_append (GTK_BOX (pill), menu);
  gtk_box_append (GTK_BOX (pill), hint_box);
  gtk_box_append (GTK_BOX (pill), w->pill_search);
  gtk_box_append (GTK_BOX (pill), w->pill_toggle);
  gtk_box_append (GTK_BOX (pill), more);
  {
    GtkWidget *wrap = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *clamp;

    gtk_widget_add_css_class (wrap, "nt-pill-wrap");
    gtk_box_append (GTK_BOX (wrap), pill);
    /* on a wide window a phone's pill in the middle, the header free at its sides (vibeos-search.h); as a window of
     * its own, the search alone (sync_pill) */
    clamp = vibeos_search_clamp_new (wrap);
    gtk_widget_add_css_class (clamp, "vibeos-search-collapsible");
    gtk_widget_set_hexpand (clamp, TRUE);
    g_signal_connect (clamp, "notify::css-classes", G_CALLBACK (on_pill_state), w);
    gtk_box_append (GTK_BOX (head), clamp);
    /* the view's toggle and ⋮ as a window of its own: moved in for the window's × (vibeos-window-mode.h) */
    w->pill_end = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class (w->pill_end, "nt-pill-end");
    gtk_widget_add_css_class (w->pill_end, "vibeos-header-end");
    gtk_widget_set_valign (w->pill_end, GTK_ALIGN_CENTER);
    gtk_widget_set_visible (w->pill_end, FALSE);
    gtk_box_append (GTK_BOX (head), w->pill_end);
    return head;
  }
}

static GtkWidget *
make_title_bar (Win *w)
{
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *menu = nt_icon_button ("vibeos-menu-symbolic", _ ("Open the drawer"));

  w->title_menu = menu;
  w->title_bar = VIBEOS_TOP_BAR (vibeos_top_bar_new (""));
  gtk_widget_set_hexpand (GTK_WIDGET (w->title_bar), TRUE);
  w->title_search = vibeos_top_bar_add_action (w->title_bar, "nt-fa-magnifying-glass-symbolic");
  nt_icon_button_fit (w->title_search);
  gtk_accessible_update_property (GTK_ACCESSIBLE (w->title_search), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Search"), -1);
  w->title_toggle = vibeos_top_bar_add_action (w->title_bar, "nt-fa-list-symbolic");
  nt_icon_button_fit (w->title_toggle);
  w->title_more = vibeos_top_bar_add_action (w->title_bar, "vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (w->title_more), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("More options"), -1);
  g_signal_connect_swapped (menu, "clicked", G_CALLBACK (on_menu), w);
  g_signal_connect_swapped (w->title_search, "clicked", G_CALLBACK (on_search), w);
  g_signal_connect_swapped (w->title_toggle, "clicked", G_CALLBACK (on_toggle_view), w);
  g_signal_connect (w->title_more, "clicked", G_CALLBACK (on_more), w);
  gtk_widget_set_valign (menu, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (bar, "nt-title-bar");
  gtk_box_append (GTK_BOX (bar), menu);
  gtk_box_append (GTK_BOX (bar), GTK_WIDGET (w->title_bar));
  return bar;
}

static GtkWidget *
make_select_bar (Win *w)
{
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *close = nt_icon_button ("nt-fa-xmark-symbolic", _ ("Close the selection"));

  gtk_widget_add_css_class (bar, "nt-select-bar");
  w->select_count = nt_label_new ("", "nt-select-count vibeos-top-bar-title", FALSE);
  gtk_widget_set_hexpand (w->select_count, TRUE);
  w->select_pin = nt_icon_button ("nt-fa-thumbtack-symbolic", _ ("Pin"));
  w->select_remind = nt_icon_button ("nt-fa-bell-symbolic", _ ("Remind me"));
  w->select_color = nt_icon_button ("nt-fa-palette-symbolic", _ ("Colour"));
  w->select_label = nt_icon_button ("nt-fa-tag-symbolic", _ ("Labels"));
  w->select_more = nt_icon_button ("vibeos-more-symbolic", _ ("More options"));
  gtk_widget_add_css_class (w->select_more, "vibeos-top-bar-end");
  g_signal_connect_swapped (close, "clicked", G_CALLBACK (on_select_close), w);
  g_signal_connect_swapped (w->select_pin, "clicked", G_CALLBACK (on_select_pin), w);
  g_signal_connect_swapped (w->select_remind, "clicked", G_CALLBACK (on_select_remind), w);
  g_signal_connect_swapped (w->select_color, "clicked", G_CALLBACK (on_select_color), w);
  g_signal_connect_swapped (w->select_label, "clicked", G_CALLBACK (on_select_label), w);
  g_signal_connect_swapped (w->select_more, "clicked", G_CALLBACK (on_select_more), w);
  gtk_box_append (GTK_BOX (bar), close);
  gtk_box_append (GTK_BOX (bar), w->select_count);
  gtk_box_append (GTK_BOX (bar), w->select_pin);
  gtk_box_append (GTK_BOX (bar), w->select_remind);
  gtk_box_append (GTK_BOX (bar), w->select_color);
  gtk_box_append (GTK_BOX (bar), w->select_label);
  gtk_box_append (GTK_BOX (bar), w->select_more);
  return bar;
}

static void new_list (Win *w) { nt_window_new_note (w->window, NT_NEW_LIST); }
static void new_drawing (Win *w) { nt_window_new_note (w->window, NT_NEW_DRAWING); }
static void new_recording (Win *w) { nt_window_new_note (w->window, NT_NEW_RECORDING); }
static void new_image (Win *w) { nt_window_new_note (w->window, NT_NEW_IMAGE); }
static void new_text (Win *w) { nt_window_new_note (w->window, NT_NEW_TEXT); }

/* the bar of new notes at the foot: a list, a drawing, a recording, a picture, and + for a note of text */
static GtkWidget *
make_bottom (Win *w)
{
  static const struct { const char *icon, *name; void (*cb) (Win *); } shortcuts[] = {
    { "nt-fa-square-check-symbolic", N_ ("New list"), new_list },
    { "nt-fa-paintbrush-symbolic", N_ ("New drawing"), new_drawing },
    { "nt-fa-microphone-symbolic", N_ ("New recording"), new_recording },
    { "nt-fa-image-symbolic", N_ ("New note with image"), new_image },
  };
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *plus = gtk_image_new_from_icon_name ("nt-fa-plus-symbolic");
  GtkWidget *fab = vibeos_pressable_new (plus);
  GtkWidget *spacer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  gtk_widget_add_css_class (bar, "nt-bottom");
  for (guint i = 0; i < G_N_ELEMENTS (shortcuts); i++)
    {
      GtkWidget *b = nt_icon_button (shortcuts[i].icon, _(shortcuts[i].name));

      g_signal_connect_swapped (b, "clicked", G_CALLBACK (shortcuts[i].cb), w);
      gtk_box_append (GTK_BOX (bar), b);
    }
  gtk_widget_set_hexpand (spacer, TRUE);
  gtk_box_append (GTK_BOX (bar), spacer);
  gtk_accessible_update_property (GTK_ACCESSIBLE (fab), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("New text note"), -1);
  /* a rounded square in the primary container's colour, inside the bar at its end */
  gtk_image_set_pixel_size (GTK_IMAGE (plus), NT_FA_GLYPH);
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (fab), VIBEOS_PRIMARY_CONTAINER, TRUE);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (fab), VIBEOS_RIPPLE_BOUNDED, 16);
  gtk_widget_set_valign (fab, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (fab, "nt-fab");
  g_signal_connect_swapped (fab, "clicked", G_CALLBACK (new_text), w);
  gtk_box_append (GTK_BOX (bar), fab);
  gtk_widget_set_valign (bar, GTK_ALIGN_END);
  return bar;
}

/* ---- the drawer and the views --------------------------------------------------------------------------------- */

static void
on_drawer_picked (NtDrawerPick pick, NtView view, const char *label_id, gpointer data)
{
  Win *w = data;

  nt_drawer_open (w->drawer, FALSE);
  if (pick == NT_DRAWER_SETTINGS)
    nt_window_show_settings (w->window);
  else if (pick == NT_DRAWER_EDIT_LABELS)
    nt_window_show_edit_labels (w->window);
  else
    nt_window_show_view (w->window, view, label_id);
  update_bars (w);
}

void
nt_window_show_view (GtkWidget *any, NtView view, const char *label_id)
{
  Win *w = win_of (any);

  if (!w)
    return;
  clear_selection (w);
  g_free (w->label);
  w->label = g_strdup (label_id);
  w->query = (NtQuery) NT_QUERY_INIT;
  w->query.view = view;
  w->query.label = w->label;
  nt_drawer_set_current (w->drawer, view, label_id);
  vibeos_page_stack_pop_to_root (w->pages);
  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (w->scroll), 0);
  refresh (w);
}

/* ---- the editor ---------------------------------------------------------------------------------------------- */

static void
place_editor (Win *w)
{
  if (!w->editor)
    return;
  g_object_ref (w->editor);
  if (gtk_widget_get_parent (w->editor) == w->editor_card)
    gtk_box_remove (GTK_BOX (w->editor_card), w->editor);
  else if (gtk_widget_get_parent (w->editor))
    {
      /* out of the page stack, at once */
      GtkWidget *parent = gtk_widget_get_parent (w->editor);

      if (VIBEOS_IS_PAGE_STACK (parent) || gtk_widget_get_ancestor (w->editor, VIBEOS_TYPE_PAGE_STACK))
        {
          vibeos_page_stack_set_transition (w->pages, VIBEOS_PAGE_TRANSITION_NONE);
          while (vibeos_page_stack_get_depth (w->pages) > 1)
            vibeos_page_stack_pop (w->pages);
          vibeos_page_stack_set_transition (w->pages, VIBEOS_PAGE_TRANSITION_SHARED_AXIS);
        }
    }
  nt_editor_set_floating (NT_EDITOR (w->editor), w->floating);
  if (w->floating)
    {
      gtk_box_append (GTK_BOX (w->editor_card), w->editor);
      /* over whatever came over the notes since (the search) */
      g_object_ref (w->editor_layer);
      gtk_overlay_remove_overlay (GTK_OVERLAY (w->home), w->editor_layer);
      gtk_overlay_add_overlay (GTK_OVERLAY (w->home), w->editor_layer);
      g_object_unref (w->editor_layer);
      gtk_widget_set_visible (w->editor_layer, TRUE);
    }
  else
    {
      gtk_widget_set_visible (w->editor_layer, FALSE);
      vibeos_page_stack_push (w->pages, w->editor);
    }
  g_object_unref (w->editor);
}

static void
on_editor_closed (NtEditor *editor, int closed, Win *w)
{
  NtNote *note = nt_editor_get_note (editor);
  g_autoptr(GPtrArray) one = g_ptr_array_new ();

  if (note)
    g_ptr_array_add (one, note);
  if (closed != NT_CLOSED_KEPT && closed != NT_CLOSED_DISCARDED && closed != NT_CLOSED_DELETED)
    remember (w, one, closed);
  close_editor (w);
  tell (w, closed, 1);
  queue_refresh (w);
}

static void
close_editor (Win *w)
{
  GtkWidget *editor = w->editor;

  if (!editor)
    return;
  w->editor = NULL;
  if (gtk_widget_get_parent (editor) == w->editor_card)
    {
      gtk_box_remove (GTK_BOX (w->editor_card), editor);
      gtk_widget_set_visible (w->editor_layer, FALSE);
    }
  else if (vibeos_page_stack_get_top (w->pages) == editor)
    vibeos_page_stack_pop (w->pages);
  update_bars (w);
}

static void
open_editor (Win *w, NtNote *note, gboolean fresh, NtNewKind kind)
{
  if (w->editor)
    nt_editor_close (NT_EDITOR (w->editor));
  clear_selection (w);
  w->editor = nt_editor_new (w->app, note, fresh);
  g_signal_connect (w->editor, "closed", G_CALLBACK (on_editor_closed), w);
  place_editor (w);
  if (fresh)
    nt_editor_begin (NT_EDITOR (w->editor), kind);
  update_bars (w);
}

void
nt_window_open_note (GtkWidget *any, NtNote *note)
{
  Win *w = win_of (any);

  if (w && note)
    open_editor (w, note, FALSE, NT_NEW_TEXT);
}

void
nt_window_new_note (GtkWidget *any, NtNewKind kind)
{
  Win *w = win_of (any);
  NtNote *note;

  if (!w)
    return;
  note = nt_store_create (w->app->store);
  if (kind == NT_NEW_LIST)
    nt_note_to_list (note);
  /* a note made in a label's view has the label; in Reminders, a reminder at the next of the day's times */
  if (w->query.view == NT_VIEW_LABEL && w->label)
    nt_note_set_label (note, w->label, TRUE);
  if (w->query.view == NT_VIEW_REMINDERS)
    note->reminder.time = nt_reminder_later_today (w->app, g_get_real_time () / G_USEC_PER_SEC);
  open_editor (w, note, TRUE, kind);
}

static void
on_scrim_pressed (GtkGestureClick *gesture, int n, double x, double y, Win *w)
{
  if (w->editor)
    nt_editor_close (NT_EDITOR (w->editor));
}

/* ---- pages and messages ---------------------------------------------------------------------------------------- */

void
nt_window_push (GtkWidget *any, GtkWidget *page)
{
  Win *w = win_of (any);

  if (!w)
    return;
  /* a settings page's own back arrow */
  if (vibeos_settings_is_page (page))
    g_signal_connect_swapped (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (nt_window_pop), w->window);
  vibeos_page_stack_push (w->pages, page);
  update_bars (w);
}

void
nt_window_pop (GtkWidget *any)
{
  Win *w = win_of (any);

  if (!w)
    return;
  if (w->editor && vibeos_page_stack_get_top (w->pages) == w->editor)
    nt_editor_close (NT_EDITOR (w->editor));
  else
    vibeos_page_stack_pop (w->pages);
  update_bars (w);
}

void
nt_window_show_settings (GtkWidget *any)
{
  Win *w = win_of (any);

  if (w)
    nt_window_push (w->window, nt_settings_page (w->app));
}

void
nt_window_show_edit_labels (GtkWidget *any)
{
  Win *w = win_of (any);

  if (w)
    nt_window_push (w->window, nt_labels_edit_page (w->app));
}

void
nt_window_snackbar (GtkWidget *any, const char *text, const char *action, NtSnackAction cb, gpointer data)
{
  Win *w = win_of (any);

  if (w)
    vibeos_snackbar_show (VIBEOS_SNACKBAR (w->snackbar), text, action, (VibeosSnackbarAction) cb, data,
                          VIBEOS_SNACKBAR_LONG);
}

GtkOverlay *
nt_window_get_home (GtkWidget *any)
{
  Win *w = win_of (any);

  return w ? GTK_OVERLAY (w->home) : NULL;
}

gboolean
nt_window_is_wide (GtkWidget *any)
{
  Win *w = win_of (any);

  return w && w->wide;
}

/* ---- Back ------------------------------------------------------------------------------------------------------ */

static gboolean
on_escape (GtkWidget *widget, GVariant *args, gpointer data)
{
  Win *w = data;

  if (nt_drawer_is_open (w->drawer))
    nt_drawer_open (w->drawer, FALSE);
  else if (vibeos_page_stack_get_depth (w->pages) > 1 && vibeos_page_stack_get_top (w->pages) != w->editor)
    vibeos_page_stack_pop (w->pages);
  else if (w->editor)
    nt_editor_close (NT_EDITOR (w->editor));
  else if (g_hash_table_size (w->selected))
    clear_selection (w);
  else if (w->query.view != NT_VIEW_NOTES)
    nt_window_show_view (w->window, NT_VIEW_NOTES, NULL);
  else
    gtk_window_close (GTK_WINDOW (w->window));
  update_bars (w);
  return TRUE;
}

/* ---- the layout ------------------------------------------------------------------------------------------------ */

static void
on_layout_changed (VibeosLayout *layout, Win *w)
{
  int width = vibeos_layout_get_width (layout);
  gboolean wide = width >= WIDE;
  /* a card needs room above and below it too: a phone on its side opens a note as a page */
  gboolean floating = wide && vibeos_layout_get_height (layout) >= FLOAT_MIN_HEIGHT;

  gtk_widget_set_visible (w->rail_box, wide);
  /* the rail has the pill's ☰ */
  gtk_widget_set_visible (w->pill, !wide);
  gtk_widget_set_visible (w->title_menu, !wide);
  w->wide = wide;
  if (floating != w->floating)
    {
      w->floating = floating;
      place_editor (w);
    }
  update_bars (w);
}

static void
on_top_changed (VibeosPageStack *pages, Win *w)
{
  update_bars (w);
}

static void
win_free (Win *w)
{
  if (w->refresh_id)
    g_source_remove (w->refresh_id);
  g_signal_handlers_disconnect_by_data (w->app->store, w);
  g_signal_handlers_disconnect_by_data (w->app->settings, w);
  if (w->layout)
    g_signal_handlers_disconnect_by_data (w->layout, w);
  g_clear_object (&w->layout);
  nt_drawer_free (w->drawer);
  g_hash_table_unref (w->cards);
  g_hash_table_unref (w->selected);
  g_ptr_array_unref (w->undo_notes);
  g_free (w->label);
  g_free (w);
}

static void
on_list_view_changed (GSettings *settings, const char *key, Win *w)
{
  apply_list_view (w);
}

static gboolean
on_close_request (GtkWindow *window, Win *w)
{
  if (w->editor)
    nt_editor_close (NT_EDITOR (w->editor));
  nt_store_flush (w->app->store);
  return FALSE;
}

GtkWidget *
nt_window_new (NtApp *app)
{
  Win *w = g_new0 (Win, 1);
  GtkWidget *window = vibeos_window_new (app->app);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *content = gtk_overlay_new ();
  GtkEventController *shortcuts = gtk_shortcut_controller_new ();
  GtkOverlay *overlay;

  w->app = app;
  w->window = window;
  w->cards = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
  w->selected = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  w->undo_notes = g_ptr_array_new_with_free_func (g_free);
  w->query = (NtQuery) NT_QUERY_INIT;
  g_object_set_data_full (G_OBJECT (window), "nt-win", w, (GDestroyNotify) win_free);
  gtk_window_set_title (GTK_WINDOW (window), _ ("Notes"));
  gtk_widget_add_css_class (window, "nt-window");

  /* the bars at the top: one of three */
  w->bars = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (w->bars), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_set_transition_duration (GTK_STACK (w->bars), 120);
  gtk_stack_set_hhomogeneous (GTK_STACK (w->bars), FALSE);
  gtk_stack_set_vhomogeneous (GTK_STACK (w->bars), FALSE);
  gtk_stack_add_named (GTK_STACK (w->bars), make_pill (w), "pill");
  g_signal_connect (window, "notify::css-classes", G_CALLBACK (on_pill_state), w);
  gtk_stack_add_named (GTK_STACK (w->bars), make_title_bar (w), "title");
  gtk_stack_add_named (GTK_STACK (w->bars), make_select_bar (w), "select");
  gtk_box_append (GTK_BOX (column), w->bars);

  /* the Trash's line, then the notes */
  {
    g_autofree char *banner = g_strdup_printf (g_dngettext (NULL, "Notes in Trash are deleted after %d day.",
                                                            "Notes in Trash are deleted after %d days.",
                                                            NT_TRASH_DAYS),
                                               NT_TRASH_DAYS);

    w->banner = nt_label_new (banner, "nt-banner", TRUE);
  }
  gtk_label_set_xalign (GTK_LABEL (w->banner), 0.5);
  gtk_box_append (GTK_BOX (column), w->banner);
  w->grid = nt_grid_new ();
  w->scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (w->scroll), w->grid);
  gtk_widget_set_vexpand (w->scroll, TRUE);
  gtk_overlay_set_child (GTK_OVERLAY (content), w->scroll);
  w->empty = nt_empty_new ("nt-fa-lightbulb-symbolic", "");
  gtk_widget_set_can_target (w->empty, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (content), w->empty);
  w->bottom = make_bottom (w);
  gtk_overlay_add_overlay (GTK_OVERLAY (content), w->bottom);
  gtk_widget_set_vexpand (content, TRUE);
  gtk_box_append (GTK_BOX (column), content);

  /* the editor's card on a wide window: over the notes, a scrim round it */
  w->home = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (w->home), column);
  w->editor_layer = gtk_overlay_new ();
  {
    GtkWidget *scrim = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    GtkGesture *click = gtk_gesture_click_new ();

    gtk_widget_add_css_class (scrim, "nt-editor-scrim");
    g_signal_connect (click, "pressed", G_CALLBACK (on_scrim_pressed), w);
    gtk_widget_add_controller (scrim, GTK_EVENT_CONTROLLER (click));
    gtk_overlay_set_child (GTK_OVERLAY (w->editor_layer), scrim);
    w->editor_card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class (w->editor_card, "nt-editor-card");
    gtk_widget_set_halign (w->editor_card, GTK_ALIGN_CENTER);
    gtk_widget_set_valign (w->editor_card, GTK_ALIGN_CENTER);
    gtk_overlay_add_overlay (GTK_OVERLAY (w->editor_layer), w->editor_card);
  }
  gtk_widget_set_visible (w->editor_layer, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (w->home), w->editor_layer);

  w->pages = VIBEOS_PAGE_STACK (vibeos_page_stack_new ());
  vibeos_page_stack_set_backdrop (w->pages, VIBEOS_SURFACE);
  vibeos_page_stack_push (w->pages, w->home);
  g_signal_connect (w->pages, "top-changed", G_CALLBACK (on_top_changed), w);
  gtk_widget_set_hexpand (GTK_WIDGET (w->pages), TRUE);
  w->row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_append (GTK_BOX (w->row), GTK_WIDGET (w->pages));
  vibeos_window_set_content (GTK_WINDOW (window), w->row);

  overlay = vibeos_window_get_overlay (window);
  w->back_marker = g_object_new (GTK_TYPE_BOX, "accessible-role", GTK_ACCESSIBLE_ROLE_DIALOG, NULL);
  gtk_accessible_update_property (GTK_ACCESSIBLE (w->back_marker), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Notes"), -1);
  gtk_widget_set_can_target (w->back_marker, FALSE);
  gtk_widget_set_visible (w->back_marker, FALSE);
  gtk_overlay_add_overlay (overlay, w->back_marker);
  w->drawer = nt_drawer_new (app, on_drawer_picked, w);
  gtk_overlay_add_overlay (overlay, nt_drawer_get_layer (w->drawer));
  w->rail_box = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (w->rail_box), nt_drawer_get_rail (w->drawer));
  {
    GtkGesture *click = gtk_gesture_click_new ();

    w->rail_scrim = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class (w->rail_scrim, "nt-editor-scrim");
    g_signal_connect (click, "pressed", G_CALLBACK (on_scrim_pressed), w);
    gtk_widget_add_controller (w->rail_scrim, GTK_EVENT_CONTROLLER (click));
    gtk_overlay_add_overlay (GTK_OVERLAY (w->rail_box), w->rail_scrim);
    g_object_bind_property (w->editor_layer, "visible", w->rail_scrim, "visible", G_BINDING_SYNC_CREATE);
  }
  gtk_widget_set_visible (w->rail_box, FALSE);
  gtk_box_prepend (GTK_BOX (w->row), w->rail_box);
  w->snackbar = vibeos_snackbar_new ();
  gtk_overlay_add_overlay (overlay, w->snackbar);

  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_alternative_trigger_new (
                                                            gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                                                            gtk_alternative_trigger_new (
                                                              gtk_keyval_trigger_new (GDK_KEY_Back, 0),
                                                              gtk_keyval_trigger_new (GDK_KEY_Left, GDK_ALT_MASK))),
                                                          gtk_callback_action_new (on_escape, w, NULL)));
  gtk_widget_add_controller (window, shortcuts);
  g_signal_connect (window, "close-request", G_CALLBACK (on_close_request), w);

  g_signal_connect (app->store, "note-added", G_CALLBACK (on_note_added), w);
  g_signal_connect (app->store, "note-changed", G_CALLBACK (on_note_changed), w);
  g_signal_connect (app->store, "note-removed", G_CALLBACK (on_note_removed), w);
  g_signal_connect (app->store, "labels-changed", G_CALLBACK (on_labels_changed), w);
  g_signal_connect (app->settings, "changed::" NT_KEY_LIST_VIEW, G_CALLBACK (on_list_view_changed), w);

  apply_list_view (w);
  refresh (w);
  w->layout = g_object_ref (vibeos_layout_get_for_window (GTK_WINDOW (window)));
  g_signal_connect (w->layout, "changed", G_CALLBACK (on_layout_changed), w);
  on_layout_changed (w->layout, w);
  return window;
}

/* ---- pictures of the screens ----------------------------------------------------------------------------------- */

static NtNote *
nth_shown (Win *w, guint n)
{
  g_autoptr(GPtrArray) notes = nt_query_run (&w->query, w->app->store);

  return n < notes->len ? notes->pdata[n] : NULL;
}

/* NT_START: "drawer", "search", "select:0,2", "open:N", "new:list", "view:archive", "view:trash", "view:reminders",
 * "label:NAME", "settings", "labels", with ";" between steps ("open:0;colors") for the editor's own (nt-editor.c
 * reads the rest) */
void
nt_window_start (GtkWidget *window, const char *start)
{
  Win *w = win_of (window);
  g_auto(GStrv) steps = g_strsplit (start ? start : "", ";", -1);

  for (guint i = 0; w && steps[i]; i++)
    {
      const char *s = steps[i];

      if (!g_strcmp0 (s, "drawer"))
        nt_drawer_open (w->drawer, TRUE);
      else if (!g_strcmp0 (s, "search"))
        nt_search_open (w->window, w->app);
      else if (g_str_has_prefix (s, "select:"))
        {
          g_auto(GStrv) ns = g_strsplit (s + 7, ",", -1);

          for (guint k = 0; ns[k]; k++)
            {
              NtNote *note = nth_shown (w, atoi (ns[k]));

              if (note)
                g_hash_table_add (w->selected, g_strdup (note->id));
            }
          refresh (w);
        }
      else if (g_str_has_prefix (s, "open:"))
        nt_window_open_note (window, nth_shown (w, atoi (s + 5)));
      else if (!g_strcmp0 (s, "new:list"))
        nt_window_new_note (window, NT_NEW_LIST);
      else if (!g_strcmp0 (s, "new:text"))
        nt_window_new_note (window, NT_NEW_TEXT);
      else if (!g_strcmp0 (s, "view:archive"))
        nt_window_show_view (window, NT_VIEW_ARCHIVE, NULL);
      else if (!g_strcmp0 (s, "view:trash"))
        nt_window_show_view (window, NT_VIEW_TRASH, NULL);
      else if (!g_strcmp0 (s, "view:reminders"))
        nt_window_show_view (window, NT_VIEW_REMINDERS, NULL);
      else if (g_str_has_prefix (s, "label:"))
        {
          NtLabel *label = nt_store_find_label_by_name (w->app->store, s + 6);

          if (label)
            nt_window_show_view (window, NT_VIEW_LABEL, label->id);
        }
      else if (!g_strcmp0 (s, "settings"))
        nt_window_show_settings (window);
      else if (!g_strcmp0 (s, "labels"))
        nt_window_show_edit_labels (window);
      else if (w->editor)
        nt_editor_run_step (NT_EDITOR (w->editor), s);
    }
}
