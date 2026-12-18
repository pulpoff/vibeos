/* The Gallery's window (gal-window.h). */
#include "gal-window.h"
#include "gal-actions.h"
#include "gal-albums.h"
#include "gal-details.h"
#include "gal-grid.h"
#include "gal-library.h"
#include "gal-trash.h"
#include "gal-viewer.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

/* the least tile, dp: four columns on a phone upright (LineageOS's gallery: 96 dp tiles on its 432 dp screens) */
#define TILE_PHONE   76.0
#define TILE_TABLET  110.0
#define ALBUM_PHONE  100.0
#define ALBUM_TABLET 150.0

enum { TAB_PHOTOS, TAB_ALBUMS };

typedef struct _Win Win;

/* a grid of photos with its bar: the Photos tab, or an album */
typedef struct {
  Win       *win;
  GtkWidget *box, *bar, *scroll, *grid, *empty, *more, *done;
  char      *album;        /* NULL: every item */
  char      *title;
} Page;

struct _Win {
  GtkWidget    *window, *area, *rail, *nav, *tab_stack, *stack, *snackbar, *viewer;
  Page         *photos;
  GtkWidget    *albums_page, *albums_bar, *albums_scroll, *albums, *albums_empty;
  GPtrArray    *album_list;
  int           tab;
  Page         *viewer_page;   /* the page the viewer was opened from; NULL for a file opened from elsewhere */
  GalMedia     *viewer_file;   /* a file opened from elsewhere */
  gboolean      only;          /* the window was made for a file: closing the viewer closes it */
  VibeosLayout *layout;
  VibeosAnim   *viewer_fade;
  gboolean      started;
  GPtrArray    *undo;          /* paths of the last deletion, for Undo */
  /* the pick mode */
  gboolean      picking, pick_multiple, pick_answered;
  char        **pick_types;
  char         *pick_title;
  GHashTable   *pick_selected; /* paths */
  GalPickFunc   pick_done;
  gpointer      pick_data;
  GtkWidget    *albums_done;
};

static Win *
win_of (GtkWidget *widget)
{
  GtkRoot *root = widget ? gtk_widget_get_root (widget) : NULL;

  return root ? g_object_get_data (G_OBJECT (root), "gal-win") : NULL;
}

static void
toast (GtkWidget *from, const char *text)
{
  Win *win = win_of (from);

  if (win)
    vibeos_snackbar_show (VIBEOS_SNACKBAR (win->snackbar), text, NULL, NULL, NULL, VIBEOS_SNACKBAR_SHORT);
}

/* ---- pages ------------------------------------------------------------------------------------------------------- */

/* every item, or a pick's kinds of them */
static GPtrArray *
library_media (Win *win)
{
  GPtrArray *all = gal_library_get_media (gal_library_get_default ());

  if (!all)
    return NULL;
  return win->picking ? gal_media_filter_types (all, (const char *const *) win->pick_types) : g_ptr_array_ref (all);
}

static GPtrArray *
page_media (Page *page)
{
  g_autoptr(GPtrArray) all = library_media (page->win);

  if (!all)
    return g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);
  return page->album ? gal_media_filter_album (all, page->album) : g_ptr_array_ref (all);
}

static void pick_update (Win *win);

static void
page_update_selection (Page *page)
{
  GalGrid *grid = GAL_GRID (page->grid);

  if (page->win->picking)
    {
      pick_update (page->win);
      return;
    }
  if (gal_grid_get_selection_mode (grid))
    {
      guint n = gal_grid_get_n_selected (grid);
      g_autofree char *title = g_strdup_printf (ngettext ("%u selected", "%u selected", n), n);

      vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (page->bar), title);
    }
  else
    vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (page->bar), NULL);
}

static void
page_refresh (Page *page)
{
  g_autoptr(GPtrArray) media = page_media (page);
  gboolean loaded = gal_library_get_media (gal_library_get_default ()) != NULL;

  gal_grid_set_media (GAL_GRID (page->grid), media, TRUE);
  gtk_widget_set_visible (page->empty, loaded && media->len == 0);
  gtk_widget_set_visible (page->scroll, media->len > 0);
}

static void open_viewer (Win *win, Page *page, int index);
static void pick_finish (Win *win, GPtrArray *picked);

static void
on_grid_activate (GalGrid *grid, int index, Page *page)
{
  GPtrArray *media = gal_grid_get_media (grid);

  /* picking one: the tap picks it */
  if (page->win->picking)
    {
      g_autoptr(GPtrArray) one = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);

      if (media && index >= 0 && index < (int) media->len)
        {
          g_ptr_array_add (one, gal_media_ref (media->pdata[index]));
          pick_finish (page->win, one);
        }
      return;
    }
  open_viewer (page->win, page, index);
}

static void
on_grid_selection_changed (GalGrid *grid, Page *page)
{
  page_update_selection (page);
}

static void
on_selection_closed (VibeosTopBar *bar, Page *page)
{
  if (page->win->picking)
    pick_finish (page->win, NULL);
  else
    gal_grid_set_selection_mode (GAL_GRID (page->grid), FALSE);
}

static void
on_select_all (GtkWidget *button, Page *page)
{
  gal_grid_select_all (GAL_GRID (page->grid));
}

static void
on_share_selected (GtkWidget *button, Page *page)
{
  g_autoptr(GPtrArray) selected = gal_grid_get_selected (GAL_GRID (page->grid));

  gal_share (button, selected);
}

static void delete_media (Win *win, GPtrArray *media);

static void
on_delete_selected (GtkWidget *button, Page *page)
{
  g_autoptr(GPtrArray) selected = gal_grid_get_selected (GAL_GRID (page->grid));

  gal_grid_set_selection_mode (GAL_GRID (page->grid), FALSE);
  delete_media (page->win, selected);
}

static void
on_page_back (VibeosTopBar *bar, Page *page)
{
  vibeos_page_stack_pop (VIBEOS_PAGE_STACK (page->win->stack));
}

static const VibeosAboutSection about_legal[] = {
  /* TRANSLATORS: keep the links' markup as it is */
  { "libexif", N_("When and where a photo was taken is read by <a href=\"https://libexif.github.io/\">libexif</a>, "
                  "under the GNU LGPL 2.1 or later.") },
  /* TRANSLATORS: keep the links' markup as it is */
  { "Material Symbols", N_("The icons are Google's <a href=\"https://fonts.google.com/icons\">Material Symbols</a>, "
                           "under the Apache License 2.0.") },
  { NULL }
};

static const VibeosAboutInfo about = { .name = N_("Gallery"), .icon_name = "vibeos.Gallery", .legal = about_legal };

static void
menu_select (gpointer data)
{
  Page *page = data;

  gal_grid_set_selection_mode (GAL_GRID (page->grid), TRUE);
  page_update_selection (page);
}

static void
on_more_clicked (GtkWidget *button, Page *page)
{
  VibeosMenu *menu = vibeos_menu_new ();
  GPtrArray *media = gal_grid_get_media (GAL_GRID (page->grid));

  if (media && media->len)
    vibeos_menu_append (menu, _("Select"), menu_select, page);
  vibeos_menu_append_about (menu, &about);
  vibeos_menu_present (menu, button);
}

static void
page_free (Page *page)
{
  g_free (page->album);
  g_free (page->title);
  g_free (page);
}

static GtkWidget *
empty_state (const char *title, const char *text)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *image = gtk_image_new_from_icon_name ("gal-empty-symbolic");
  GtkWidget *heading = gtk_label_new (title), *body = gtk_label_new (text);

  gtk_image_set_pixel_size (GTK_IMAGE (image), 64);
  gtk_widget_add_css_class (image, "gal-empty-icon");
  gtk_widget_add_css_class (heading, "gal-empty-title");
  gtk_widget_add_css_class (heading, "vibeos-title-large");
  gtk_widget_add_css_class (body, "gal-empty-text");
  gtk_widget_add_css_class (body, "vibeos-body-medium");
  gtk_label_set_wrap (GTK_LABEL (body), TRUE);
  gtk_label_set_justify (GTK_LABEL (body), GTK_JUSTIFY_CENTER);
  gtk_label_set_max_width_chars (GTK_LABEL (body), 30);
  gtk_box_append (GTK_BOX (box), image);
  gtk_box_append (GTK_BOX (box), heading);
  gtk_box_append (GTK_BOX (box), body);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (box, TRUE);
  gtk_widget_set_margin_start (box, 32);
  gtk_widget_set_margin_end (box, 32);
  gtk_widget_set_visible (box, FALSE);
  return box;
}

static void
apply_layout_to_page (Win *win, Page *page)
{
  gal_grid_set_target_size (GAL_GRID (page->grid), vibeos_layout_is_tablet (win->layout) ? TILE_TABLET : TILE_PHONE);
}

/* the bar's More, and Select all, Share and Delete for the selection */
static void
page_add_actions (Page *page)
{
  GtkWidget *action;

  page->more = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (page->bar), "vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (page->more), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (page->more, "clicked", G_CALLBACK (on_more_clicked), page);
  action = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (page->bar), "gal-select-all-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (action), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Select all"), -1);
  g_signal_connect (action, "clicked", G_CALLBACK (on_select_all), page);
  action = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (page->bar), "gal-share-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (action), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Share"), -1);
  g_signal_connect (action, "clicked", G_CALLBACK (on_share_selected), page);
  action = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (page->bar), "gal-delete-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (action), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Delete"), -1);
  g_signal_connect (action, "clicked", G_CALLBACK (on_delete_selected), page);
}

static void pick_done_clicked (Win *win);

static Page *
page_new (Win *win, const char *title, const char *album, gboolean back)
{
  Page *page = g_new0 (Page, 1);

  page->win = win;
  page->album = g_strdup (album);
  page->title = g_strdup (title);
  page->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (page->box, "gal-page");
  g_object_set_data_full (G_OBJECT (page->box), "gal-page", page, (GDestroyNotify) page_free);
  page->bar = vibeos_top_bar_new (title);
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (page->bar), back);
  g_signal_connect (page->bar, "back", G_CALLBACK (on_page_back), page);
  g_signal_connect (page->bar, "selection-closed", G_CALLBACK (on_selection_closed), page);
  gtk_box_append (GTK_BOX (page->box), page->bar);
  page->grid = gal_grid_new ();
  if (win->picking)
    {
      /* picking: the bar says what to do, ✕ cancels (an album's ← goes back to the albums); Done for several */
      if (win->pick_multiple)
        {
          page->done = back ? vibeos_top_bar_add_action (VIBEOS_TOP_BAR (page->bar), "gal-check-symbolic")
                            : vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (page->bar), "gal-check-symbolic");
          gtk_accessible_update_property (GTK_ACCESSIBLE (page->done), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Done"), -1);
          g_signal_connect_swapped (page->done, "clicked", G_CALLBACK (pick_done_clicked), win);
          gtk_widget_set_visible (page->done, g_hash_table_size (win->pick_selected) > 0);
          gal_grid_set_pick_selection (GAL_GRID (page->grid), win->pick_selected);
        }
      else
        gal_grid_set_selectable (GAL_GRID (page->grid), FALSE);
    }
  else
    page_add_actions (page);
  g_signal_connect (page->grid, "activate", G_CALLBACK (on_grid_activate), page);
  g_signal_connect (page->grid, "selection-changed", G_CALLBACK (on_grid_selection_changed), page);
  page->scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (page->scroll), page->grid);
  gtk_widget_set_vexpand (page->scroll, TRUE);
  gtk_box_append (GTK_BOX (page->box), page->scroll);
  page->empty = album ? empty_state (_("No photos"), _("This folder has no photos or videos any more."))
                      : empty_state (_("No photos yet"),
                                     _("Photos and videos you take, save or download show here."));
  gtk_box_append (GTK_BOX (page->box), page->empty);
  apply_layout_to_page (win, page);
  page_refresh (page);
  if (win->picking)
    pick_update (win);
  return page;
}

/* ---- albums ------------------------------------------------------------------------------------------------------ */

static void
albums_refresh (Win *win)
{
  g_autoptr(GPtrArray) all = library_media (win);

  g_clear_pointer (&win->album_list, g_ptr_array_unref);
  win->album_list = all ? gal_albums (all) : NULL;
  gal_albums_set_albums (GAL_ALBUMS (win->albums), win->album_list);
  gtk_widget_set_visible (win->albums_empty, all && !win->album_list->len);
  gtk_widget_set_visible (win->albums_scroll, win->album_list && win->album_list->len);
}

static void
push_album (Win *win, GalAlbum *album, GtkWidget *from)
{
  g_autofree char *title = gal_album_title (album);
  Page *page = page_new (win, title, album->id, TRUE);

  if (from)
    vibeos_page_stack_push_from (VIBEOS_PAGE_STACK (win->stack), page->box, from);
  else
    vibeos_page_stack_push (VIBEOS_PAGE_STACK (win->stack), page->box);
}

static void
on_album_activate (GalAlbums *albums, GalAlbum *album, GtkWidget *card, Win *win)
{
  push_album (win, album, card);
}

static void
on_albums_more (GtkWidget *button, Win *win)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append_about (menu, &about);
  vibeos_menu_present (menu, button);
}

/* ---- the viewer -------------------------------------------------------------------------------------------------- */

static void
on_viewer_fade (VibeosAnim *anim, double value, gpointer data)
{
  Win *win = data;

  gtk_widget_set_opacity (win->viewer, value);
  if (value <= 0 && !vibeos_anim_is_running (anim))
    {
      gtk_widget_set_visible (win->viewer, FALSE);
      gal_viewer_set_media (GAL_VIEWER (win->viewer), NULL, 0);
    }
}

static gboolean
viewer_open (Win *win)
{
  return gtk_widget_get_visible (win->viewer) && vibeos_anim_get_to (win->viewer_fade) > 0;
}

static void
show_viewer (Win *win, GPtrArray *media, int index)
{
  gal_viewer_set_media (GAL_VIEWER (win->viewer), media, index);
  gal_viewer_set_bars_visible (GAL_VIEWER (win->viewer), TRUE);
  gtk_widget_set_visible (win->viewer, TRUE);
  vibeos_anim_start (win->viewer_fade, gtk_widget_get_opacity (win->viewer), 1, 150, 0, SPONGY_FAST_OUT_SLOW_IN);
  gtk_widget_grab_focus (win->viewer);
}

static void
open_viewer (Win *win, Page *page, int index)
{
  g_autoptr(GPtrArray) media = NULL;

  media = g_ptr_array_ref (gal_grid_get_media (GAL_GRID (page->grid)));
  win->viewer_page = page;
  g_clear_pointer (&win->viewer_file, gal_media_unref);
  show_viewer (win, media, index);
}

static void
close_viewer (Win *win, gboolean pulled)
{
  if (!viewer_open (win))
    return;
  /* opened for a file from another app: back to it */
  if (win->only)
    {
      gtk_window_close (GTK_WINDOW (win->window));
      return;
    }
  /* pulled down, the photo has gone already: the rest fades quickly */
  vibeos_anim_start (win->viewer_fade, gtk_widget_get_opacity (win->viewer), 0, pulled ? 100 : 150, 0,
                     SPONGY_FAST_OUT_LINEAR_IN);
  if (win->viewer_page)
    gtk_widget_grab_focus (win->viewer_page->grid);
}

static void
on_viewer_close (GalViewer *viewer, Win *win)
{
  close_viewer (win, TRUE);
}

static void
on_viewer_index_changed (GalViewer *viewer, Win *win)
{
  /* the grid behind follows, so that the photo's tile is there when the viewer closes */
  if (win->viewer_page && gal_viewer_get_media (viewer) == gal_grid_get_media (GAL_GRID (win->viewer_page->grid)))
    gal_grid_scroll_to_item (GAL_GRID (win->viewer_page->grid), gal_viewer_get_index (viewer));
}

static void
on_viewer_action (GalViewer *viewer, const char *name, Win *win)
{
  GalMedia *m = gal_viewer_get_current (viewer);
  g_autoptr(GPtrArray) one = NULL;

  if (!m)
    return;
  one = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);
  g_ptr_array_add (one, gal_media_ref (m));
  if (!strcmp (name, "share"))
    gal_share (GTK_WIDGET (viewer), one);
  else if (!strcmp (name, "delete"))
    delete_media (win, one);
  else if (!strcmp (name, "details"))
    gal_details_present (GTK_WIDGET (viewer), m);
  else if (!strcmp (name, "wallpaper"))
    gal_wallpaper_ask (GTK_WIDGET (viewer), m);
  else if (!strcmp (name, "play"))
    gal_play (GTK_WIDGET (viewer), m);
}

/* ---- a file from another app ------------------------------------------------------------------------------------- */

static void
on_folder_scanned (GObject *source, GAsyncResult *result, gpointer data)
{
  Win *win = data;
  g_autoptr(GPtrArray) media = g_task_propagate_pointer (G_TASK (result), NULL);
  GalMedia *file = g_task_get_task_data (G_TASK (result));
  gboolean found = FALSE;

  /* still showing that file: the others of its folder come in beside it (and it, a kind of picture the folder's
   * scan does not look for, among them) */
  if (media && viewer_open (win) && !win->viewer_page && win->viewer_file == file)
    {
      for (guint i = 0; i < media->len && !found; i++)
        found = !strcmp (((GalMedia *) media->pdata[i])->path, file->path);
      if (!found)
        {
          g_ptr_array_add (media, gal_media_ref (file));
          g_ptr_array_sort (media, gal_media_compare);
        }
      gal_viewer_update_media (GAL_VIEWER (win->viewer), media);
      g_debug ("%s: %u in its folder, shown at %d", file->path, media->len, gal_viewer_get_index (GAL_VIEWER (win->viewer)));
    }
  g_object_unref (win->window);
}

static void
scan_folder_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  g_task_return_pointer (task, gal_scan_folder (((GalMedia *) data)->dir, NULL), (GDestroyNotify) g_ptr_array_unref);
}

void
gal_window_open_file (GtkWidget *window, GFile *file, gboolean only)
{
  Win *win = g_object_get_data (G_OBJECT (window), "gal-win");
  g_autofree char *path = g_file_get_path (file);
  g_autoptr(GalMedia) media = path ? gal_media_new_for_picture (path) : NULL;
  g_autoptr(GPtrArray) one = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);
  g_autoptr(GTask) task = NULL;

  if (!media)
    {
      toast (window, _("Could not open the file"));
      return;
    }
  /* (a file opened while the window was in use: the window stays when the viewer closes) */
  win->only = only && !gtk_widget_get_mapped (window);
  g_ptr_array_add (one, gal_media_ref (media));
  win->viewer_page = NULL;
  g_clear_pointer (&win->viewer_file, gal_media_unref);
  win->viewer_file = gal_media_ref (media);
  show_viewer (win, one, 0);
  /* the others in its folder, as they are found */
  task = g_task_new (NULL, NULL, on_folder_scanned, win);
  g_object_ref (win->window);
  g_task_set_task_data (task, gal_media_ref (media), (GDestroyNotify) gal_media_unref);
  g_task_run_in_thread (task, scan_folder_thread);
}

/* ---- delete ------------------------------------------------------------------------------------------------------ */

static void
on_undo (gpointer data)
{
  Win *win = data;
  guint failed = 0;

  for (guint i = 0; win->undo && i < win->undo->len; i++)
    {
      g_autoptr(GError) error = NULL;

      if (!gal_trash_restore (win->undo->pdata[i], &error))
        {
          g_warning ("Could not put back %s: %s", (char *) win->undo->pdata[i], error->message);
          failed++;
        }
    }
  g_clear_pointer (&win->undo, g_ptr_array_unref);
  gal_library_refresh (gal_library_get_default ());
  if (failed)
    toast (win->window, _("Could not put everything back"));
}

static void
delete_media (Win *win, GPtrArray *media)
{
  g_autoptr(GPtrArray) gone = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *text = NULL;
  guint failed = 0;

  for (guint i = 0; i < media->len; i++)
    {
      GalMedia *m = media->pdata[i];
      g_autoptr(GError) error = NULL;

      if (gal_trash_file (m->path, NULL, &error))
        {
          g_ptr_array_add (gone, g_strdup (m->path));
        }
      else
        {
          g_warning ("Could not move %s to the Recycle Bin: %s", m->path, error->message);
          failed++;
        }
    }
  /* out of the library at once, all together (one refresh), before the watch sees them go */
  gal_library_remove (gal_library_get_default (), gone);
  /* a photo opened from another app's folder is not in the library: out of the viewer by hand */
  if (viewer_open (win) && !win->viewer_page && gone->len)
    {
      GPtrArray *shown = gal_viewer_get_media (GAL_VIEWER (win->viewer));
      g_autoptr(GPtrArray) left = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);

      for (guint i = 0; shown && i < shown->len; i++)
        if (!g_ptr_array_find_with_equal_func (gone, ((GalMedia *) shown->pdata[i])->path, g_str_equal, NULL))
          g_ptr_array_add (left, gal_media_ref (shown->pdata[i]));
      if (left->len)
        gal_viewer_update_media (GAL_VIEWER (win->viewer), left);
      else
        close_viewer (win, FALSE);
    }
  if (failed && !gone->len)
    {
      toast (win->window, _("Could not delete"));
      return;
    }
  g_clear_pointer (&win->undo, g_ptr_array_unref);
  win->undo = g_ptr_array_ref (gone);
  text = gone->len == 1 ? g_strdup (_("Moved to the Recycle Bin"))
                        : g_strdup_printf (ngettext ("%u item moved to the Recycle Bin",
                                                     "%u items moved to the Recycle Bin", gone->len), gone->len);
  vibeos_snackbar_show (VIBEOS_SNACKBAR (win->snackbar), text, _("Undo"), on_undo, win, VIBEOS_SNACKBAR_LONG);
}

/* ---- the pick mode ----------------------------------------------------------------------------------------------- */

static void
pick_update (Win *win)
{
  guint n = win->pick_selected ? g_hash_table_size (win->pick_selected) : 0;
  g_autofree char *count = n ? g_strdup_printf (ngettext ("%u selected", "%u selected", n), n) : NULL;
  const char *title = count ? count : win->pick_title;
  VibeosPageStack *stack = win->stack ? VIBEOS_PAGE_STACK (win->stack) : NULL;

  if (win->photos)
    {
      vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (win->photos->bar), title);
      if (win->photos->done)
        gtk_widget_set_visible (win->photos->done, n > 0);
    }
  if (win->albums_bar)
    vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (win->albums_bar), title);
  if (win->albums_done)
    gtk_widget_set_visible (win->albums_done, n > 0);
  for (guint i = 1; stack && i < vibeos_page_stack_get_depth (stack); i++)
    {
      Page *page = g_object_get_data (G_OBJECT (vibeos_page_stack_get_page (stack, i)), "gal-page");

      if (!page)
        continue;
      /* an album keeps its ← back to the albums: its title is the count while there is one */
      if (page->done)
        {
          gtk_widget_set_visible (page->done, n > 0);
          vibeos_top_bar_set_title (VIBEOS_TOP_BAR (page->bar), count ? count : page->title);
        }
      /* the same selection, every grid shows it */
      gal_grid_sync_selection (GAL_GRID (page->grid));
    }
  if (win->photos && win->pick_multiple)
    gal_grid_sync_selection (GAL_GRID (win->photos->grid));
}

/* the items picked: the selected ones, newest first */
static GPtrArray *
pick_selection (Win *win)
{
  g_autoptr(GPtrArray) all = library_media (win);
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);

  for (guint i = 0; all && i < all->len; i++)
    if (g_hash_table_contains (win->pick_selected, ((GalMedia *) all->pdata[i])->path))
      g_ptr_array_add (out, gal_media_ref (all->pdata[i]));
  return out;
}

/* the answer, once; NULL: cancelled */
static gboolean
pick_answer (Win *win, GPtrArray *picked)
{
  if (!win->picking || win->pick_answered)
    return FALSE;
  win->pick_answered = TRUE;
  g_debug ("pick: %s %u", picked ? "picked" : "cancelled", picked ? picked->len : 0);
  if (win->pick_done)
    win->pick_done (picked, win->pick_data);
  return TRUE;
}

/* the answer, and the window closes */
static void
pick_finish (Win *win, GPtrArray *picked)
{
  if (pick_answer (win, picked))
    gtk_window_close (GTK_WINDOW (win->window));
}

static void
pick_done_clicked (Win *win)
{
  g_autoptr(GPtrArray) picked = pick_selection (win);

  if (picked->len)
    pick_finish (win, picked);
}

static gboolean
on_close_request (GtkWindow *window, Win *win)
{
  /* closed from outside (the shell, the app quitting): cancelled */
  pick_answer (win, NULL);
  return FALSE;
}

/* a pick's selection keeps only what is still there */
static void
pick_prune (Win *win)
{
  g_autoptr(GPtrArray) all = library_media (win);
  g_autoptr(GHashTable) present = g_hash_table_new (g_str_hash, g_str_equal);
  GHashTableIter iter;
  gpointer key;

  if (!all || !win->pick_selected)
    return;
  for (guint i = 0; i < all->len; i++)
    g_hash_table_add (present, ((GalMedia *) all->pdata[i])->path);
  g_hash_table_iter_init (&iter, win->pick_selected);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    if (!g_hash_table_contains (present, key))
      g_hash_table_iter_remove (&iter);
}

static void select_tab (Win *win, int tab);

/* GAL_PICK_AUTO (gal-window.h), for the tests */
static gboolean
pick_auto (gpointer window)
{
  Win *win = g_object_get_data (window, "gal-win");
  const char *steps = g_getenv ("GAL_PICK_AUTO");
  g_auto(GStrv) list = steps ? g_strsplit (steps, ";", -1) : NULL;

  if (!win || win->pick_answered)
    return G_SOURCE_REMOVE;

  for (char **step = list; step && *step; step++)
    {
      VibeosPageStack *stack = VIBEOS_PAGE_STACK (win->stack);
      GtkWidget *top = vibeos_page_stack_get_top (stack);
      Page *page = top ? g_object_get_data (G_OBJECT (top), "gal-page") : NULL;

      if (!page)
        page = win->photos;
      if (g_str_has_prefix (*step, "select:"))
        {
          g_auto(GStrv) items = g_strsplit (*step + 7, ",", -1);

          for (char **item = items; *item; item++)
            {
              int n = atoi (*item);

              if (win->pick_multiple)
                gal_grid_set_selected (GAL_GRID (page->grid), n, TRUE);
              else
                on_grid_activate (GAL_GRID (page->grid), n, page);
            }
        }
      else if (g_str_has_prefix (*step, "album:"))
        {
          int n = atoi (*step + 6);

          if (win->album_list && n >= 0 && n < (int) win->album_list->len)
            push_album (win, win->album_list->pdata[n], NULL);
        }
      else if (!strcmp (*step, "albums"))
        select_tab (win, TAB_ALBUMS);
      else if (!strcmp (*step, "done"))
        pick_done_clicked (win);
      else if (!strcmp (*step, "cancel"))
        pick_finish (win, NULL);
      if (win->pick_answered)
        break;
    }
  return G_SOURCE_REMOVE;
}

/* ---- the library ------------------------------------------------------------------------------------------------- */

static void start_state (Win *win);

/* the first frame drawn with the library in the grid */
static void
on_first_paint (GdkFrameClock *clock, Win *win)
{
  GPtrArray *media = gal_grid_get_media (GAL_GRID (win->photos->grid));

  g_signal_handlers_disconnect_by_func (clock, on_first_paint, win);
  g_debug ("first grid: %u items, drawn %.0f ms after the start", media ? media->len : 0,
           (g_get_monotonic_time () - gal_started) / 1000.0);
}

static void
on_library_changed (GalLibrary *library, Win *win)
{
  if (win->picking)
    pick_prune (win);
  page_refresh (win->photos);
  albums_refresh (win);
  for (guint i = 1; i < vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->stack)); i++)
    {
      Page *page = g_object_get_data (G_OBJECT (vibeos_page_stack_get_page (VIBEOS_PAGE_STACK (win->stack), i)),
                                      "gal-page");

      if (page)
        page_refresh (page);
    }
  /* the viewer pages through the grid it came from, as it is now */
  if (viewer_open (win) && win->viewer_page)
    {
      GPtrArray *media = gal_grid_get_media (GAL_GRID (win->viewer_page->grid));

      if (media && media->len)
        gal_viewer_update_media (GAL_VIEWER (win->viewer), media);
      else
        close_viewer (win, FALSE);
    }
  if (win->picking)
    pick_update (win);
  if (!win->started)
    {
      GdkFrameClock *clock = gtk_widget_get_frame_clock (win->window);

      if (clock)
        g_signal_connect (clock, "after-paint", G_CALLBACK (on_first_paint), win);
      start_state (win);
    }
}

/* ---- tabs, layout, back ------------------------------------------------------------------------------------------ */

static void
select_tab (Win *win, int tab)
{
  win->tab = tab;
  gtk_stack_set_visible_child (GTK_STACK (win->tab_stack), tab == TAB_PHOTOS ? win->photos->box : win->albums_page);
  vibeos_nav_bar_set_selected (VIBEOS_NAV_BAR (win->nav), tab);
  vibeos_nav_rail_set_selected (VIBEOS_NAV_RAIL (win->rail), tab);
}

static void
on_nav_selected (GtkWidget *nav, int tab, Win *win)
{
  if (tab == win->tab && tab == TAB_PHOTOS)
    {
      /* the tab again: back to the newest */
      spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (win->photos->scroll), 0);
      return;
    }
  select_tab (win, tab);
}

static void
update_layout (Win *win)
{
  gboolean tablet = vibeos_layout_is_tablet (win->layout);

  gtk_widget_set_visible (win->nav, !tablet);
  gtk_widget_set_visible (win->rail, tablet);
  vibeos_nav_bar_set_horizontal_items (VIBEOS_NAV_BAR (win->nav), vibeos_layout_is_landscape (win->layout));
  apply_layout_to_page (win, win->photos);
  gal_albums_set_target_size (GAL_ALBUMS (win->albums), tablet ? ALBUM_TABLET : ALBUM_PHONE);
  for (guint i = 1; i < vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->stack)); i++)
    {
      Page *page = g_object_get_data (G_OBJECT (vibeos_page_stack_get_page (VIBEOS_PAGE_STACK (win->stack), i)),
                                      "gal-page");

      if (page)
        apply_layout_to_page (win, page);
    }
}

static Page *
top_page (Win *win)
{
  GtkWidget *top = vibeos_page_stack_get_top (VIBEOS_PAGE_STACK (win->stack));
  Page *page = top ? g_object_get_data (G_OBJECT (top), "gal-page") : NULL;

  return page ? page : win->tab == TAB_PHOTOS ? win->photos : NULL;
}

static gboolean
back (Win *win)
{
  Page *page = top_page (win);

  if (viewer_open (win))
    {
      close_viewer (win, FALSE);
      return TRUE;
    }
  if (win->picking)
    {
      /* an album back to the albums; otherwise the pick is cancelled */
      if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->stack)) > 1)
        vibeos_page_stack_pop (VIBEOS_PAGE_STACK (win->stack));
      else
        pick_finish (win, NULL);
      return TRUE;
    }
  if (page && gal_grid_get_selection_mode (GAL_GRID (page->grid)))
    {
      gal_grid_set_selection_mode (GAL_GRID (page->grid), FALSE);
      return TRUE;
    }
  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->stack)) > 1)
    {
      vibeos_page_stack_pop (VIBEOS_PAGE_STACK (win->stack));
      return TRUE;
    }
  if (win->tab != TAB_PHOTOS)
    {
      select_tab (win, TAB_PHOTOS);
      return TRUE;
    }
  gtk_window_close (GTK_WINDOW (win->window));
  return TRUE;
}

static gboolean
on_back_key (GtkWidget *widget, GVariant *args, gpointer data)
{
  return back (data);
}

/* GAL_START (gal-window.h): a state to show, for the tests' pictures */
static void
start_state (Win *win)
{
  const char *start = g_getenv ("GAL_START");
  GPtrArray *media = win->photos ? gal_grid_get_media (GAL_GRID (win->photos->grid)) : NULL;
  int n;

  win->started = TRUE;
  if (win->picking)
    {
      /* after the window is made and given to the caller's request */
      if (g_getenv ("GAL_PICK_AUTO"))
        g_idle_add_full (G_PRIORITY_LOW, pick_auto, g_object_ref (win->window), g_object_unref);
      return;
    }
  if (!start || !*start || !media)
    return;
  if (!strcmp (start, "albums"))
    select_tab (win, TAB_ALBUMS);
  else if (g_str_has_prefix (start, "album:"))
    {
      n = atoi (start + 6);
      select_tab (win, TAB_ALBUMS);
      if (win->album_list && n >= 0 && n < (int) win->album_list->len)
        push_album (win, win->album_list->pdata[n], NULL);
    }
  else if (g_str_has_prefix (start, "select:"))
    {
      g_auto(GStrv) list = g_strsplit (start + 7, ",", -1);

      gal_grid_set_selection_mode (GAL_GRID (win->photos->grid), TRUE);
      for (char **l = list; *l; l++)
        gal_grid_set_selected (GAL_GRID (win->photos->grid), atoi (*l), TRUE);
    }
  else
    {
      const char *colon = strchr (start, ':');

      n = colon ? atoi (colon + 1) : 0;
      if (n < 0 || n >= (int) media->len)
        return;
      open_viewer (win, win->photos, n);
      if (g_str_has_prefix (start, "details:"))
        gal_details_present (win->viewer, media->pdata[n]);
      else if (g_str_has_prefix (start, "delete:"))
        on_viewer_action (GAL_VIEWER (win->viewer), "delete", win);
      else if (g_str_has_prefix (start, "bars:"))
        gal_viewer_set_bars_visible (GAL_VIEWER (win->viewer), FALSE);
    }
}

/* ---- the window -------------------------------------------------------------------------------------------------- */

static void
win_free (gpointer data)
{
  Win *win = data;

  g_signal_handlers_disconnect_by_data (gal_library_get_default (), win);
  g_clear_pointer (&win->viewer_fade, vibeos_anim_free);
  g_clear_pointer (&win->album_list, g_ptr_array_unref);
  g_clear_pointer (&win->undo, g_ptr_array_unref);
  g_clear_pointer (&win->viewer_file, gal_media_unref);
  /* a pick window gone without an answer (the app quit): cancelled */
  if (win->picking && !win->pick_answered && win->pick_done)
    win->pick_done (NULL, win->pick_data);
  g_clear_pointer (&win->pick_types, g_strfreev);
  g_clear_pointer (&win->pick_title, g_free);
  g_clear_pointer (&win->pick_selected, g_hash_table_unref);
  if (win->layout)
    {
      g_signal_handlers_disconnect_by_data (win->layout, win);
      g_object_unref (win->layout);
    }
  g_free (win);
}

static GtkWidget *
window_new (GtkApplication *app, Win *win)
{
  GtkWidget *window = vibeos_window_new (app), *root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *tabs = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *content = gtk_overlay_new (), *albums_more;
  GtkEventController *shortcuts = gtk_shortcut_controller_new ();
  GtkShortcutAction *action;
  static const char *const icons[] = { "gal-photos-symbolic", "gal-albums-symbolic" };
  static const char *const labels[] = { N_("Photos"), N_("Albums") };

  win->window = window;
  g_object_set_data_full (G_OBJECT (window), "gal-win", win, win_free);
  gtk_window_set_title (GTK_WINDOW (window), win->picking ? win->pick_title : _("Gallery"));
  gtk_widget_add_css_class (window, "gal-window");
  win->layout = g_object_ref (vibeos_layout_get_for_window (GTK_WINDOW (window)));

  /* the tabs */
  win->tab_stack = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (win->tab_stack), GTK_STACK_TRANSITION_TYPE_NONE);
  gtk_widget_set_vexpand (win->tab_stack, TRUE);
  win->photos = page_new (win, _("Gallery"), NULL, FALSE);
  gtk_stack_add_child (GTK_STACK (win->tab_stack), win->photos->box);
  win->albums_page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (win->albums_page, "gal-page");
  win->albums_bar = vibeos_top_bar_new (_("Albums"));
  if (win->picking)
    {
      g_signal_connect_swapped (win->albums_bar, "selection-closed", G_CALLBACK (back), win);
      if (win->pick_multiple)
        {
          win->albums_done = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (win->albums_bar),
                                                                  "gal-check-symbolic");
          gtk_accessible_update_property (GTK_ACCESSIBLE (win->albums_done), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Done"),
                                          -1);
          g_signal_connect_swapped (win->albums_done, "clicked", G_CALLBACK (pick_done_clicked), win);
        }
    }
  else
    {
      albums_more = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (win->albums_bar), "vibeos-more-symbolic");
      gtk_accessible_update_property (GTK_ACCESSIBLE (albums_more), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      _("More options"), -1);
      g_signal_connect (albums_more, "clicked", G_CALLBACK (on_albums_more), win);
    }
  gtk_box_append (GTK_BOX (win->albums_page), win->albums_bar);
  win->albums = gal_albums_new ();
  g_signal_connect (win->albums, "activate", G_CALLBACK (on_album_activate), win);
  win->albums_scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (win->albums_scroll), win->albums);
  gtk_widget_set_vexpand (win->albums_scroll, TRUE);
  gtk_box_append (GTK_BOX (win->albums_page), win->albums_scroll);
  win->albums_empty = empty_state (_("No albums yet"), _("Each folder with photos or videos is an album."));
  gtk_box_append (GTK_BOX (win->albums_page), win->albums_empty);
  gtk_stack_add_child (GTK_STACK (win->tab_stack), win->albums_page);
  gtk_box_append (GTK_BOX (tabs), win->tab_stack);

  /* the bar at the bottom (a phone), or the rail at the side (a tablet) */
  win->nav = vibeos_nav_bar_new ();
  win->rail = vibeos_nav_rail_new ();
  for (int i = 0; i < 2; i++)
    {
      vibeos_nav_bar_append (VIBEOS_NAV_BAR (win->nav), icons[i], _(labels[i]));
      vibeos_nav_rail_append (VIBEOS_NAV_RAIL (win->rail), icons[i], _(labels[i]));
    }
  g_signal_connect (win->nav, "selected", G_CALLBACK (on_nav_selected), win);
  g_signal_connect (win->rail, "selected", G_CALLBACK (on_nav_selected), win);
  g_signal_connect (win->rail, "reselected", G_CALLBACK (on_nav_selected), win);
  gtk_box_append (GTK_BOX (tabs), win->nav);

  /* an album opens over the tabs, beside the rail */
  win->stack = vibeos_page_stack_new ();
  vibeos_page_stack_set_backdrop (VIBEOS_PAGE_STACK (win->stack), VIBEOS_SURFACE);
  vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (win->stack), tabs);
  gtk_widget_set_hexpand (win->stack, TRUE);
  gtk_box_append (GTK_BOX (row), win->rail);
  gtk_box_append (GTK_BOX (row), win->stack);
  gtk_widget_set_vexpand (row, TRUE);
  gtk_overlay_set_child (GTK_OVERLAY (content), row);

  /* the viewer over everything, the rail too; the snackbar over it */
  win->viewer = gal_viewer_new ();
  gtk_widget_set_visible (win->viewer, FALSE);
  gtk_widget_set_opacity (win->viewer, 0);
  win->viewer_fade = vibeos_anim_new (win->viewer, on_viewer_fade, win);
  g_signal_connect (win->viewer, "close", G_CALLBACK (on_viewer_close), win);
  g_signal_connect (win->viewer, "index-changed", G_CALLBACK (on_viewer_index_changed), win);
  g_signal_connect (win->viewer, "action", G_CALLBACK (on_viewer_action), win);
  gtk_overlay_add_overlay (GTK_OVERLAY (content), win->viewer);
  win->snackbar = vibeos_snackbar_new ();
  gtk_overlay_add_overlay (GTK_OVERLAY (content), win->snackbar);
  g_object_set_data (G_OBJECT (window), "gal-snackbar", win->snackbar);
  win->area = content;
  gtk_box_append (GTK_BOX (root), content);
  gtk_widget_set_vexpand (content, TRUE);
  vibeos_window_set_content (GTK_WINDOW (window), root);

  action = gtk_callback_action_new (on_back_key, win, NULL);
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Left, GDK_ALT_MASK),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Back, 0), action));
  gtk_widget_add_controller (window, shortcuts);

  g_signal_connect_swapped (win->layout, "changed", G_CALLBACK (update_layout), win);
  g_signal_connect (gal_library_get_default (), "changed", G_CALLBACK (on_library_changed), win);
  select_tab (win, TAB_PHOTOS);
  update_layout (win);
  albums_refresh (win);
  if (win->picking)
    {
      g_signal_connect (window, "close-request", G_CALLBACK (on_close_request), win);
      pick_update (win);
    }
  if (gal_library_get_media (gal_library_get_default ()))
    on_library_changed (gal_library_get_default (), win);
  return window;
}

GtkWidget *
gal_window_new (GtkApplication *app)
{
  return window_new (app, g_new0 (Win, 1));
}

GtkWidget *
gal_window_new_pick (GtkApplication *app, gboolean multiple, const char *const *types, const char *title,
                     GalPickFunc done, gpointer data)
{
  Win *win = g_new0 (Win, 1);

  win->picking = TRUE;
  win->pick_multiple = multiple;
  win->pick_types = g_strdupv ((char **) types);
  win->pick_title = g_strdup (title && *title ? title : multiple ? _("Select pictures") : _("Select a picture"));
  win->pick_selected = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  win->pick_done = done;
  win->pick_data = data;
  return window_new (app, win);
}

gboolean
gal_window_is_pick (GtkWidget *window)
{
  Win *win = g_object_get_data (G_OBJECT (window), "gal-win");

  return win && win->picking;
}

void
gal_window_abandon_pick (GtkWidget *window)
{
  Win *win = g_object_get_data (G_OBJECT (window), "gal-win");

  if (!win || !win->picking || win->pick_answered)
    return;
  win->pick_answered = TRUE;
  g_debug ("pick: abandoned, unanswered (the app that asked has gone, or cancelled it)");
  gtk_window_close (GTK_WINDOW (window));
}
