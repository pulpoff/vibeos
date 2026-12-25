/* vg-storage-page: Data and Storage, Storage Usage and the automatic download (vg-storage-page.h), on Telegram's
 * sectioned lists (vg-tg-cells.h). The owner's settings are VibeGram's own: the cache's limit (1 to 10 GB), how long
 * media not opened is kept, and in which chats each kind of media downloads by itself on Wi-Fi and on mobile data. */
#include "vg-storage-page.h"

#include "vg-app.h"
#include "vg-format.h"
#include "vg-storage.h"
#include "vg-tg-action-bar.h"
#include "vg-tg-cells.h"
#include "vg-tg-theme.h"
#include "vg-ui.h"

#include <glib/gi18n.h>
#include <math.h>
#include <vibeos.h>

#define STORAGE_TOP    0xFF4F85F6   /* DataSettingsActivity's msg_filled_storageusage tile */
#define STORAGE_BOTTOM 0xFF3568E8

static GSettings *
gs (void)
{
  return vg_app ()->settings;
}

static GtkWidget *
sub_page (const char *title, GtkWidget **column)
{
  GtkWidget *bar, *page = vg_ui_page_new (title, TRUE, vg_tg_list_new (column), &bar);

  vg_tg_action_bar_set_simple (VG_TG_ACTION_BAR (bar), TRUE);
  gtk_widget_add_css_class (page, "tg-settings-page");
  return page;
}

/* ======== Storage Usage ======== */

typedef struct {
  GtkWidget *page, *usage, *keep, *scale, *value;
  gboolean   syncing;
  gint64     used;           /* bytes, -1: not known yet */
} StorageUi;

static StorageUi *
ui_of (gpointer page)
{
  return page ? g_object_get_data (G_OBJECT (page), "vg-storage-ui") : NULL;
}

static void
show_usage (StorageUi *ui)
{
  int limit = g_settings_get_int (gs (), "storage-limit-gb");
  g_autofree char *of = g_strdup_printf (_("%d GB"), limit), *used = NULL, *text = NULL;

  if (ui->used < 0)
    {
      vg_tg_cell_set_title (ui->usage, vg_storage_get_default () ? _("Counting…") : _("Not known"));
      return;
    }
  used = vg_format_size (ui->used);
  /* TRANSLATORS: what VibeGram's downloaded files take, and the limit: "Using 1.2 GB of 2 GB" */
  text = g_strdup_printf (_("Using %s of %s"), used, of);
  vg_tg_cell_set_title (ui->usage, text);
}

static void
on_fast_usage (const VgStorageUsage *usage, gpointer owner)
{
  StorageUi *ui = ui_of (owner);

  /* the exact count may have come first */
  if (!ui || !usage || ui->used >= 0)
    return;
  ui->used = usage->total;
  show_usage (ui);
}

static void
on_exact_usage (const VgStorageUsage *usage, gpointer owner)
{
  StorageUi *ui = ui_of (owner);
  g_autoptr (GString) kinds = g_string_new (NULL);
  struct {
    const char *name;
    gint64      bytes;
  } parts[5];

  if (!ui)
    return;
  if (!usage)
    {
      vg_tg_cell_set_subtitle (ui->usage, _("Not known"));
      return;
    }
  ui->used = usage->total;
  show_usage (ui);
  parts[0].name = _("Photos");
  parts[0].bytes = usage->photos;
  parts[1].name = _("Videos");
  parts[1].bytes = usage->videos;
  parts[2].name = _("Voice and music");
  parts[2].bytes = usage->voice;
  parts[3].name = _("Files");
  parts[3].bytes = usage->files;
  /* TRANSLATORS: thumbnails, avatars and stickers, in Settings > Storage's list of what the files take */
  parts[4].name = _("Previews and stickers");
  parts[4].bytes = usage->other;
  for (guint i = 0; i < G_N_ELEMENTS (parts); i++)
    if (parts[i].bytes > 0)
      {
        g_autofree char *size = vg_format_size (parts[i].bytes);

        if (kinds->len)
          g_string_append (kinds, " · ");
        /* TRANSLATORS: a kind of file and what it takes: "Photos 120 MB" */
        g_string_append_printf (kinds, C_ ("storage kind and size", "%s %s"), parts[i].name, size);
      }
  vg_tg_cell_set_subtitle (ui->usage, kinds->len ? kinds->str : _("Nothing downloaded"));
}

static void
count_usage (StorageUi *ui)
{
  VgStorage *storage = vg_storage_get_default ();

  ui->used = -1;
  show_usage (ui);
  if (!storage)
    return;
  vg_tg_cell_set_subtitle (ui->usage, _("Counting…"));
  vg_storage_get_usage (storage, FALSE, on_fast_usage, ui->page);
  vg_storage_get_usage (storage, TRUE, on_exact_usage, ui->page);
}

/* ---- the limit ---- */

static void
update_limit (GSettings *settings, const char *key, gpointer page)
{
  StorageUi *ui = ui_of (page);
  int limit = g_settings_get_int (settings, "storage-limit-gb");
  g_autofree char *value = g_strdup_printf (_("%d GB"), limit);

  if (!ui)
    return;
  ui->syncing = TRUE;
  gtk_range_set_value (GTK_RANGE (ui->scale), limit);
  ui->syncing = FALSE;
  gtk_label_set_text (GTK_LABEL (ui->value), value);
  show_usage (ui);
}

static void
on_limit_moved (GtkRange *range, StorageUi *ui)
{
  int limit = CLAMP ((int) round (gtk_range_get_value (range)), VG_STORAGE_LIMIT_MIN, VG_STORAGE_LIMIT_MAX);

  if (!ui->syncing && limit != g_settings_get_int (gs (), "storage-limit-gb"))
    g_settings_set_int (gs (), "storage-limit-gb", limit);
}

/* Telegram's SeekBarView with its value at the end, as Chat Settings' text size */
static void
limit_row (StorageUi *ui, GtkWidget *section)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  gtk_widget_add_css_class (row, "tg-slider-row");
  ui->scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, VG_STORAGE_LIMIT_MIN, VG_STORAGE_LIMIT_MAX, 1);
  gtk_scale_set_draw_value (GTK_SCALE (ui->scale), FALSE);
  gtk_range_set_round_digits (GTK_RANGE (ui->scale), 0);
  gtk_widget_set_hexpand (ui->scale, TRUE);
  gtk_widget_set_valign (ui->scale, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (ui->scale), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Maximum cache size"),
                                  -1);
  gtk_box_append (GTK_BOX (row), ui->scale);
  ui->value = gtk_label_new (NULL);
  gtk_widget_add_css_class (ui->value, "tg-slider-value");
  gtk_box_append (GTK_BOX (row), ui->value);
  gtk_box_append (GTK_BOX (section), row);
  update_limit (gs (), "storage-limit-gb", ui->page);
  g_signal_connect (ui->scale, "value-changed", G_CALLBACK (on_limit_moved), ui);
  g_signal_connect_object (gs (), "changed::storage-limit-gb", G_CALLBACK (update_limit), ui->page, 0);
}

/* ---- keep media ---- */

static const char *const keep_ids[] = { "3-days", "1-week", "1-month", "3-months", "forever" };
static const char *const keep_names[] = { N_("3 days"), N_("1 week"), N_("1 month"), N_("3 months"), N_("Forever") };

static guint
keep_index (void)
{
  g_autofree char *now = g_settings_get_string (gs (), "keep-media");

  for (guint i = 0; i < G_N_ELEMENTS (keep_ids); i++)
    if (g_str_equal (now, keep_ids[i]))
      return i;
  return 1;
}

static void
update_keep (GSettings *settings, const char *key, gpointer cell)
{
  vg_tg_cell_set_value (cell, _(keep_names[keep_index ()]));
}

static void
on_keep_picked (guint index, gpointer data)
{
  g_settings_set_string (gs (), "keep-media", keep_ids[index]);
}

static void
open_keep (GtkWidget *from)
{
  const char *labels[G_N_ELEMENTS (keep_ids) + 1] = { NULL };

  for (guint i = 0; i < G_N_ELEMENTS (keep_ids); i++)
    labels[i] = _(keep_names[i]);
  vg_tg_choice_new (from, _("Keep Media"), labels, keep_index (), on_keep_picked, NULL);
}

static void
on_keep (GtkWidget *cell, StorageUi *ui)
{
  open_keep (ui->page);
}

/* ---- Clear Cache ---- */

static void
on_cleared (gint64 freed, gpointer owner)
{
  StorageUi *ui = ui_of (owner);
  g_autofree char *size = NULL, *text = NULL;

  if (freed < 0)
    vg_ui_toast (owner, _("The cache could not be cleared"));
  else if (freed == 0)
    vg_ui_toast (owner, _("There was nothing to clear"));
  else
    {
      size = vg_format_size (freed);
      /* TRANSLATORS: after Clear cache: "120 MB freed" */
      text = g_strdup_printf (_("%s freed"), size);
      vg_ui_toast (owner, text);
    }
  if (ui)
    count_usage (ui);
}

static void
clear_confirmed (gpointer data)
{
  if (vg_storage_get_default ())
    vg_storage_clear (vg_storage_get_default (), on_cleared, data);
}

void
vg_storage_confirm_clear (GtkWidget *from)
{
  vg_ui_confirm (from, _("Clear the cache?"),
                 _("Downloaded photos, videos, voice messages and files are deleted from this device. They stay in "
                   "Telegram, and download again when you open them."),
                 _("Clear"), clear_confirmed, from);
}

static void
on_clear (GtkWidget *cell, StorageUi *ui)
{
  vg_storage_confirm_clear (ui->page);
}

static GtkWidget *
usage_page_new (void)
{
  StorageUi *ui = g_new0 (StorageUi, 1);
  GtkWidget *column, *section, *cell;

  ui->page = sub_page (_("Storage Usage"), &column);
  ui->used = -1;
  g_object_set_data_full (G_OBJECT (ui->page), "vg-storage-ui", ui, g_free);

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("On this device"));
  ui->usage = vg_tg_cell_new (section, NULL, _("Counting…"));
  gtk_widget_set_can_target (ui->usage, FALSE);
  cell = vg_tg_cell_new (section, "msg_clearcache", _("Clear Cache"));
  vg_tg_cell_set_color (cell, VG_TG_WINDOW_BACKGROUND_WHITE_BLUE_TEXT4);
  g_signal_connect (cell, "clicked", G_CALLBACK (on_clear), ui);
  vg_tg_shadow_new (column, _("All media will stay in the Telegram cloud and can be re-downloaded if you need it "
                              "again."));

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Keep Media"));
  ui->keep = vg_tg_cell_new (section, NULL, _("All chats"));
  g_signal_connect (ui->keep, "clicked", G_CALLBACK (on_keep), ui);
  g_signal_connect_object (gs (), "changed::keep-media", G_CALLBACK (update_keep), ui->keep, 0);
  update_keep (gs (), "keep-media", ui->keep);
  vg_tg_shadow_new (column, _("Media not opened for longer than this is deleted from this device. It stays in "
                              "Telegram, and downloads again when you open it."));

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Maximum cache size"));
  limit_row (ui, section);
  vg_tg_shadow_new (column, _("When the cache passes this size, the media opened longest ago is deleted. What you "
                              "saved elsewhere is never deleted."));
  count_usage (ui);
  return ui->page;
}

/* ======== the automatic download on one network ======== */

static const char *const level_names[VG_AUTO_N_LEVELS] = {
  N_("Never"), N_("In private chats"), N_("In private chats and groups"), N_("In all chats, channels too"),
};

static const char *const media_names[VG_AUTO_N_MEDIA] = { N_("Photos"), N_("Videos"), N_("Files") };

static void
update_level (GSettings *settings, const char *key, gpointer cell)
{
  g_autofree char *choice = g_settings_get_string (settings, key);

  vg_tg_cell_set_value (cell, _(level_names[vg_storage_auto_level (choice)]));
}

static void
on_level_picked (guint index, gpointer data)
{
  g_settings_set_string (gs (), data, vg_storage_auto_choices[index]);
}

static void
open_level (GtkWidget *from, VgAutoMedia media, gboolean metered)
{
  const char *labels[VG_AUTO_N_LEVELS + 1] = { NULL };
  const char *key = vg_storage_auto_key (media, metered);
  g_autofree char *choice = g_settings_get_string (gs (), key);

  for (guint i = 0; i < VG_AUTO_N_LEVELS; i++)
    labels[i] = _(level_names[i]);
  vg_tg_choice_new (from, _(media_names[media]), labels, vg_storage_auto_level (choice), on_level_picked,
                    (gpointer) key);
}

static void
on_level (GtkWidget *cell, gpointer page)
{
  open_level (page, GPOINTER_TO_INT (g_object_get_data (G_OBJECT (cell), "vg-media")),
              GPOINTER_TO_INT (g_object_get_data (G_OBJECT (cell), "vg-metered")));
}

static GtkWidget *
auto_page_new (gboolean metered)
{
  GtkWidget *column, *section;
  GtkWidget *page = sub_page (metered ? _("When using mobile data") : _("When connected on Wi-Fi"), &column);
  g_autofree char *note = NULL;

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Types of media"));
  for (VgAutoMedia m = 0; m < VG_AUTO_N_MEDIA; m++)
    {
      const char *key = vg_storage_auto_key (m, metered);
      g_autofree char *signal = g_strconcat ("changed::", key, NULL);
      GtkWidget *cell = vg_tg_cell_new (section, NULL, _(media_names[m]));

      g_object_set_data (G_OBJECT (cell), "vg-media", GINT_TO_POINTER (m));
      g_object_set_data (G_OBJECT (cell), "vg-metered", GINT_TO_POINTER (metered));
      g_signal_connect (cell, "clicked", G_CALLBACK (on_level), page);
      g_signal_connect_object (gs (), signal, G_CALLBACK (update_level), cell, 0);
      update_level (gs (), key, cell);
    }
  note = g_strdup_printf (_("Where they do not download by themselves, photos show as small previews and videos as "
                            "their first picture: a tap downloads one. Videos download by themselves up to %d MB, "
                            "files up to %d MB."),
                          (int) (vg_storage_auto_max_size (VG_AUTO_VIDEOS, metered) / 1000000),
                          (int) (vg_storage_auto_max_size (VG_AUTO_FILES, metered) / 1000000));
  vg_tg_shadow_new (column, note);
  return page;
}

/* ======== Data and Storage ======== */

typedef struct {
  GtkWidget *page, *storage, *mobile, *wifi, *reset;
} Data;

/* what downloads by itself on a network: "Photos, Videos", or Off */
static char *
auto_summary (gboolean metered)
{
  g_autoptr (GString) s = g_string_new (NULL);

  for (VgAutoMedia m = 0; m < VG_AUTO_N_MEDIA; m++)
    {
      g_autofree char *choice = g_settings_get_string (gs (), vg_storage_auto_key (m, metered));

      if (vg_storage_auto_level (choice) != VG_AUTO_NEVER)
        g_string_append_printf (s, "%s%s", s->len ? ", " : "", _(media_names[m]));
    }
  return g_strdup (s->len ? s->str : _("Off"));
}

static gboolean
auto_is_default (void)
{
  for (VgAutoMedia m = 0; m < VG_AUTO_N_MEDIA; m++)
    for (int metered = 0; metered < 2; metered++)
      {
        g_autoptr (GVariant) value = g_settings_get_user_value (gs (), vg_storage_auto_key (m, metered));

        if (value)
          return FALSE;
      }
  return TRUE;
}

static void
update_auto (GSettings *settings, const char *key, Data *d)
{
  g_autofree char *mobile = auto_summary (TRUE), *wifi = auto_summary (FALSE);

  if (key && !g_str_has_prefix (key, "download-"))
    return;
  vg_tg_cell_set_value (d->mobile, mobile);
  vg_tg_cell_set_value (d->wifi, wifi);
  gtk_widget_set_visible (d->reset, !auto_is_default ());
}

static void
on_data_usage (const VgStorageUsage *usage, gpointer owner)
{
  Data *d = g_object_get_data (owner, "vg-data");
  g_autofree char *size = usage && usage->total > 0 ? vg_format_size (usage->total) : NULL;

  if (d)
    vg_tg_cell_set_value (d->storage, size);
}

static void
on_storage (GtkWidget *cell, Data *d)
{
  vg_ui_push (d->page, usage_page_new ());
}

static void
on_auto (GtkWidget *cell, Data *d)
{
  vg_ui_push (d->page, auto_page_new (cell == d->mobile));
}

static void
reset_confirmed (gpointer data)
{
  for (VgAutoMedia m = 0; m < VG_AUTO_N_MEDIA; m++)
    for (int metered = 0; metered < 2; metered++)
      g_settings_reset (gs (), vg_storage_auto_key (m, metered));
}

static void
on_reset (GtkWidget *cell, Data *d)
{
  vg_ui_confirm (d->page, _("Reset settings"), _("Are you sure you want to reset auto-download settings?"),
                 _("Reset"), reset_confirmed, NULL);
}

static void
on_data_mapped (GtkWidget *page, Data *d)
{
  if (vg_storage_get_default ())
    vg_storage_get_usage (vg_storage_get_default (), FALSE, on_data_usage, d->page);
}

static void
data_free (gpointer data)
{
  Data *d = data;

  g_signal_handlers_disconnect_by_data (gs (), d);
  g_free (d);
}

GtkWidget *
vg_storage_page_new (void)
{
  Data *d = g_new0 (Data, 1);
  GtkWidget *column, *section;

  d->page = sub_page (_("Data and Storage"), &column);
  g_object_set_data_full (G_OBJECT (d->page), "vg-data", d, data_free);
  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Disk and network usage"));
  d->storage = vg_tg_cell_new (section, "msg_filled_storageusage", _("Storage Usage"));
  vg_tg_cell_set_tile (d->storage, STORAGE_TOP, STORAGE_BOTTOM);
  g_signal_connect (d->storage, "clicked", G_CALLBACK (on_storage), d);
  vg_tg_shadow_new (column, NULL);

  section = vg_tg_section_new (column);
  vg_tg_header_new (section, _("Automatic media download"));
  d->mobile = vg_tg_cell_new (section, NULL, _("When using mobile data"));
  g_signal_connect (d->mobile, "clicked", G_CALLBACK (on_auto), d);
  d->wifi = vg_tg_cell_new (section, NULL, _("When connected on Wi-Fi"));
  g_signal_connect (d->wifi, "clicked", G_CALLBACK (on_auto), d);
  d->reset = vg_tg_cell_new (section, NULL, _("Reset Auto-Download Settings"));
  vg_tg_cell_set_color (d->reset, VG_TG_TEXT_RED_REGULAR);
  g_signal_connect (d->reset, "clicked", G_CALLBACK (on_reset), d);
  vg_tg_shadow_new (column, NULL);
  update_auto (gs (), NULL, d);
  g_signal_connect (gs (), "changed", G_CALLBACK (update_auto), d);
  g_signal_connect (d->page, "map", G_CALLBACK (on_data_mapped), d);
  return d->page;
}

gboolean
vg_storage_page_open (GtkWidget *page, const char *what)
{
  GtkWidget *data, *usage;

  if (g_str_equal (what, "data"))
    {
      vg_ui_push (page, vg_storage_page_new ());
      return TRUE;
    }
  if (g_str_equal (what, "storage") || g_str_equal (what, "keep-media") || g_str_equal (what, "clear-cache") ||
      g_str_has_prefix (what, "storage-limit:"))
    {
      data = vg_storage_page_new ();
      vg_ui_push (page, data);
      usage = usage_page_new ();
      vg_ui_push (page, usage);
      if (g_str_equal (what, "keep-media"))
        open_keep (usage);
      else if (g_str_equal (what, "clear-cache"))
        vg_storage_confirm_clear (usage);
      else if (g_str_has_prefix (what, "storage-limit:"))
        gtk_range_set_value (GTK_RANGE (ui_of (usage)->scale), g_ascii_strtod (what + 14, NULL));
      return TRUE;
    }
  if (g_str_equal (what, "download-mobile") || g_str_equal (what, "download-wifi"))
    {
      vg_ui_push (page, vg_storage_page_new ());
      vg_ui_push (page, auto_page_new (g_str_equal (what, "download-mobile")));
      return TRUE;
    }
  for (VgAutoMedia m = 0; m < VG_AUTO_N_MEDIA; m++)
    for (int metered = 0; metered < 2; metered++)
      if (g_str_equal (what, vg_storage_auto_key (m, metered)))
        {
          GtkWidget *auto_page = auto_page_new (metered);

          vg_ui_push (page, vg_storage_page_new ());
          vg_ui_push (page, auto_page);
          open_level (auto_page, m, metered);
          return TRUE;
        }
  return FALSE;
}
