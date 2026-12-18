/* pod-home: see pod-home.h */
#include "pod-home.h"
#include "pod-actions.h"
#include "pod-lists.h"
#include "pod-player.h"
#include "pod-settings.h"
#include "pod-store.h"
#include "pod-widgets.h"
#include "pod-window.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <stdlib.h>
#include <string.h>
#include <vibeos.h>

/* how many each section shows */
#define N_CARDS   10
#define N_ROWS    4
#define N_TILES   12
/* a card's cover and a podcast's tile: a phone shows two and a part of the third, a peek that says the row scrolls */
#define CARD_SIZE        112
#define CARD_SIZE_TABLET 136
#define TILE_SIZE        96
#define TILE_SIZE_TABLET 120

typedef enum {
  SEC_CONTINUE,
  SEC_QUEUE,
  SEC_INBOX,
  SEC_SURPRISE,
  SEC_CLASSICS,
  SEC_DOWNLOADS,
  N_SECTIONS,
} SectionId;

/* the sections, by their names in home-sections, in the order Customize lists them */
static const struct {
  const char *id, *title, *about;
} sections[N_SECTIONS] = {
  { "continue", N_("Continue listening"), N_("Episodes you started and have not finished") },
  { "queue", N_("Queue"), N_("What plays next") },
  { "inbox", N_("New"), N_("The newest episodes in the inbox") },
  { "surprise", N_("Surprise"), N_("Unplayed episodes picked at random") },
  { "classics", N_("Rediscover"), N_("The podcasts you have played most") },
  { "downloads", N_("Downloads"), N_("The episodes downloaded lately") },
};

typedef struct _Home Home;

typedef struct {
  Home      *home;
  SectionId  id;
  GtkWidget *box, *content;
  char      *signature;         /* what it shows now: its items' ids */
} Section;

struct _Home {
  GtkWidget *page, *bar, *stack, *scroll, *column, *welcome;
  Section    sections[N_SECTIONS];
  gboolean   dirty, welcome_shown;
  int        built_tablet;      /* the sizes the cards were made at: a tablet's (1), a phone's (0), none yet (-1) */
  guint      idle, welcome_timeout;
  GtkWidget *dialog;            /* weak */
};

static void rebuild (Home *home);

static PodStore *
store (void)
{
  return pod_store_get_default ();
}

/* ---- an episode's card: its cover, how far it was heard, its title and podcast ----------------------------------- */

typedef struct {
  Home       *home;
  PodEpisode *episode;
  GtkWidget  *progress, *title, *caption;
  gboolean    play;             /* a tap plays it (Continue listening, the queue), else opens it */
} Card;

static void
card_free (gpointer data)
{
  Card *card = data;

  g_clear_object (&card->episode);
  g_free (card);
}

static void
card_update (PodEpisode *e, Card *card)
{
  gboolean started = pod_episode_in_progress (e) && e->duration_ms > 0;
  g_autofree char *caption = NULL;

  gtk_label_set_text (GTK_LABEL (card->title), e->title ? e->title : "");
  if (started)
    gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (card->progress), (double) e->position_ms / e->duration_ms);
  /* the bar keeps its place, so that the titles line up */
  gtk_widget_set_opacity (card->progress, started ? 1 : 0);
  if (started && card->play)
    {
      g_autofree char *left = pod_format_duration (e->duration_ms - e->position_ms);

      /* TRANSLATORS: under an episode started: "12 min left" */
      caption = g_strdup_printf (_("%s left"), left);
    }
  else
    caption = g_strdup (e->feed_title ? e->feed_title : "");
  gtk_label_set_text (GTK_LABEL (card->caption), caption);
}

static void
on_card_changed (PodEpisode *e, GtkWidget *pressable)
{
  card_update (e, g_object_get_data (G_OBJECT (pressable), "pod-card"));
}

static void
on_card_clicked (GtkWidget *pressable, Card *card)
{
  if (card->play)
    pod_action_play (pressable, card->episode);
  else
    pod_window_open_episode (pressable, card->episode);
}

static void
on_card_held (GtkWidget *pressable, Card *card)
{
  pod_action_episode_menu (pressable, pressable, card->episode);
}

static gboolean
is_tablet (Home *home)
{
  VibeosLayout *layout = vibeos_layout_get (home->page);

  return layout && vibeos_layout_is_tablet (layout);
}

static GtkWidget *
episode_card (Home *home, PodEpisode *e, gboolean play)
{
  int size = is_tablet (home) ? CARD_SIZE_TABLET : CARD_SIZE;
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *cover = pod_cover_new (size), *pressable;
  Card *card = g_new0 (Card, 1);
  g_autofree char *described = NULL;

  card->home = home;
  card->episode = g_object_ref (e);
  card->play = play;
  pod_cover_set (POD_COVER (cover), pod_episode_get_image (e), e->feed_title);
  gtk_box_append (GTK_BOX (box), cover);
  card->progress = gtk_progress_bar_new ();
  gtk_widget_add_css_class (card->progress, "pod-progress");
  gtk_widget_add_css_class (card->progress, "pod-card-progress");
  gtk_box_append (GTK_BOX (box), card->progress);
  card->title = gtk_label_new (NULL);
  gtk_widget_add_css_class (card->title, "pod-card-title");
  gtk_label_set_xalign (GTK_LABEL (card->title), 0);
  gtk_label_set_wrap (GTK_LABEL (card->title), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (card->title), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (card->title), 2);
  gtk_label_set_ellipsize (GTK_LABEL (card->title), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (card->title), 1);
  gtk_box_append (GTK_BOX (box), card->title);
  card->caption = gtk_label_new (NULL);
  gtk_widget_add_css_class (card->caption, "pod-card-caption");
  gtk_label_set_xalign (GTK_LABEL (card->caption), 0);
  gtk_label_set_ellipsize (GTK_LABEL (card->caption), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (card->caption), 1);
  gtk_box_append (GTK_BOX (box), card->caption);
  gtk_widget_set_size_request (box, size, -1);
  card_update (e, card);

  pressable = vibeos_pressable_new (box);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (pressable), VIBEOS_RIPPLE_BOUNDED, 12);
  gtk_widget_add_css_class (pressable, "pod-card");
  gtk_widget_set_valign (pressable, GTK_ALIGN_START);
  described = g_strdup_printf ("%s, %s", e->title ? e->title : "", e->feed_title ? e->feed_title : "");
  gtk_accessible_update_property (GTK_ACCESSIBLE (pressable), GTK_ACCESSIBLE_PROPERTY_LABEL, described, -1);
  g_object_set_data_full (G_OBJECT (pressable), "pod-card", card, card_free);
  g_signal_connect (pressable, "clicked", G_CALLBACK (on_card_clicked), card);
  g_signal_connect (pressable, "long-pressed", G_CALLBACK (on_card_held), card);
  /* it follows the episode (how far it was heard) while it is shown */
  g_signal_connect_object (e, "changed", G_CALLBACK (on_card_changed), pressable, 0);
  return pressable;
}

/* ---- rows and tiles ---------------------------------------------------------------------------------------------- */

static void
on_row_activate (PodEpisodeRow *row, Home *home)
{
  PodEpisode *e = pod_episode_row_get_episode (row);

  if (e)
    pod_window_open_episode (GTK_WIDGET (row), e);
}

static void
on_row_menu (PodEpisodeRow *row, Home *home)
{
  PodEpisode *e = pod_episode_row_get_episode (row);

  if (e)
    pod_action_episode_menu (GTK_WIDGET (row), GTK_WIDGET (row), e);
}

static GtkWidget *
episode_row (Home *home, PodEpisode *e)
{
  GtkWidget *row = pod_episode_row_new (POD_ROW_COVER);

  pod_episode_row_set_episode (POD_EPISODE_ROW (row), e);
  g_signal_connect (row, "activate", G_CALLBACK (on_row_activate), home);
  g_signal_connect (row, "menu", G_CALLBACK (on_row_menu), home);
  return row;
}

static GtkWidget *
feed_tile (Home *home, PodFeed *feed)
{
  return pod_feed_card_new (feed, is_tablet (home) ? TILE_SIZE_TABLET : TILE_SIZE);
}

/* a row of cards or tiles that scrolls sideways, inside the page that scrolls down */
static GtkWidget *
strip_new (GtkWidget **row)
{
  GtkWidget *strip = spongy_scroll_view_new ();

  *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_add_css_class (*row, "pod-strip");
  gtk_orientable_set_orientation (GTK_ORIENTABLE (strip), GTK_ORIENTATION_HORIZONTAL);
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (strip), *row);
  gtk_widget_set_vexpand (strip, FALSE);
  return strip;
}

/* ---- the sections ------------------------------------------------------------------------------------------------ */

static guint32
surprise_seed (gboolean again)
{
  g_autofree char *value = again ? NULL : pod_store_get_meta (store (), "home-surprise-seed");
  guint32 seed = value && *value ? (guint32) strtoul (value, NULL, 10) : 0;

  /* kept, so that the same surprise shows until shuffled again */
  if (!seed)
    {
      g_autofree char *text = NULL;

      seed = g_random_int () | 1;
      text = g_strdup_printf ("%u", seed);
      pod_store_set_meta (store (), "home-surprise-seed", text);
    }
  return seed;
}

static char *
signature_of (GPtrArray *items, gboolean feeds)
{
  GString *out = g_string_new (NULL);

  for (guint i = 0; i < items->len; i++)
    g_string_append_printf (out, "%" G_GINT64_FORMAT ",",
                            feeds ? ((PodFeed *) items->pdata[i])->id : ((PodEpisode *) items->pdata[i])->id);
  return g_string_free (out, FALSE);
}

static GPtrArray *
items_of (SectionId id, gboolean tablet)
{
  PodQuery q = { 0 };

  switch (id)
    {
    case SEC_CONTINUE:
      /* the ones played last first */
      q.history = TRUE;
      q.filter = POD_FILTER_PAUSED;
      q.limit = N_CARDS;
      return pod_store_episodes (store (), &q);
    case SEC_QUEUE:
      {
        GPtrArray *queue = pod_store_queue (store ());

        if (queue->len > N_CARDS)
          g_ptr_array_set_size (queue, N_CARDS);
        return queue;
      }
    case SEC_INBOX:
      q.filter = POD_FILTER_NEW;
      q.sort = POD_SORT_DATE_NEW;
      q.limit = tablet ? N_ROWS + 2 : N_ROWS;
      return pod_store_episodes (store (), &q);
    case SEC_SURPRISE:
      return pod_store_random (store (), N_CARDS - 2, surprise_seed (FALSE));
    case SEC_CLASSICS:
      return pod_store_classics (store (), N_TILES);
    case SEC_DOWNLOADS:
      {
        GPtrArray *downloads;

        q.downloads = TRUE;
        q.filter = POD_FILTER_DOWNLOADED;
        downloads = pod_store_episodes (store (), &q);
        if (downloads->len > (tablet ? N_ROWS + 2 : N_ROWS) - 1)
          g_ptr_array_set_size (downloads, (tablet ? N_ROWS + 2 : N_ROWS) - 1);
        return downloads;
      }
    default:
      return g_ptr_array_new ();
    }
}

/* the section's items again; built anew only when they changed (an episode's own changes its card follows) */
static void
fill (Section *section)
{
  Home *home = section->home;
  g_autoptr (GPtrArray) items = items_of (section->id, is_tablet (home));
  g_autofree char *signature = signature_of (items, section->id == SEC_CLASSICS);
  GtkWidget *child, *row = NULL;

  gtk_widget_set_visible (section->box, items->len > 0);
  if (!g_strcmp0 (signature, section->signature))
    return;
  g_free (section->signature);
  section->signature = g_steal_pointer (&signature);
  while ((child = gtk_widget_get_first_child (section->content)))
    gtk_box_remove (GTK_BOX (section->content), child);
  switch (section->id)
    {
    case SEC_CONTINUE:
    case SEC_QUEUE:
    case SEC_SURPRISE:
      gtk_box_append (GTK_BOX (section->content), strip_new (&row));
      for (guint i = 0; i < items->len; i++)
        gtk_box_append (GTK_BOX (row), episode_card (home, items->pdata[i], section->id != SEC_SURPRISE));
      break;
    case SEC_CLASSICS:
      gtk_box_append (GTK_BOX (section->content), strip_new (&row));
      for (guint i = 0; i < items->len; i++)
        gtk_box_append (GTK_BOX (row), feed_tile (home, items->pdata[i]));
      break;
    case SEC_INBOX:
    case SEC_DOWNLOADS:
      for (guint i = 0; i < items->len; i++)
        gtk_box_append (GTK_BOX (section->content), episode_row (home, items->pdata[i]));
      break;
    default:
      break;
    }
}

static void
on_more (GtkWidget *link, Section *section)
{
  switch (section->id)
    {
    case SEC_CONTINUE:
      pod_window_push (link, pod_list_page_new_filtered (POD_LIST_EPISODES, POD_FILTER_PAUSED));
      break;
    case SEC_QUEUE:
      pod_window_show_tab (link, POD_TAB_QUEUE);
      break;
    case SEC_INBOX:
      pod_window_show_tab (link, POD_TAB_INBOX);
      break;
    case SEC_CLASSICS:
      pod_window_show_tab (link, POD_TAB_SUBSCRIPTIONS);
      break;
    case SEC_DOWNLOADS:
      pod_window_open_list (link, POD_LIST_DOWNLOADS);
      break;
    default:
      break;
    }
}

static void
on_shuffle (GtkWidget *button, Section *section)
{
  surprise_seed (TRUE);
  fill (section);
}

static void
section_init (Home *home, Section *section, SectionId id)
{
  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8), *title = gtk_label_new (_(sections[id].title));
  GtkWidget *link;

  section->home = home;
  section->id = id;
  section->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (section->box, "pod-home-section");
  gtk_widget_add_css_class (header, "pod-home-header");
  gtk_widget_add_css_class (title, "pod-home-title");
  gtk_label_set_xalign (GTK_LABEL (title), 0);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (title, TRUE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (title), GTK_ACCESSIBLE_PROPERTY_LABEL, _(sections[id].title), -1);
  gtk_box_append (GTK_BOX (header), title);
  if (id == SEC_SURPRISE)
    {
      /* the surprise's other link: another pick */
      link = vibeos_icon_button_new ("pod-shuffle-symbolic");
      gtk_accessible_update_property (GTK_ACCESSIBLE (link), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Shuffle"), -1);
      gtk_widget_set_tooltip_text (link, _("Shuffle"));
      g_signal_connect (link, "clicked", G_CALLBACK (on_shuffle), section);
      gtk_widget_add_css_class (link, "pod-home-shuffle");
    }
  else
    {
      GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2), *text = gtk_label_new (_("More"));
      GtkWidget *chevron = gtk_image_new_from_icon_name ("pod-collapse-symbolic");

      /* "More ›": the screen the section is a glimpse of */
      gtk_widget_add_css_class (chevron, "pod-home-chevron");
      gtk_box_append (GTK_BOX (box), text);
      gtk_box_append (GTK_BOX (box), chevron);
      link = vibeos_pressable_new (box);
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (link), VIBEOS_RIPPLE_BOUNDED, 18);
      gtk_widget_add_css_class (link, "pod-home-more");
      {
        /* TRANSLATORS: a Home section's link to its screen: "More: Queue" */
        g_autofree char *label = g_strdup_printf (_("More: %s"), _(sections[id].title));

        gtk_accessible_update_property (GTK_ACCESSIBLE (link), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
      }
      g_signal_connect (link, "clicked", G_CALLBACK (on_more), section);
    }
  gtk_widget_set_valign (link, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (header), link);
  gtk_box_append (GTK_BOX (section->box), header);
  section->content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (section->box), section->content);
  gtk_widget_set_visible (section->box, FALSE);
  gtk_box_append (GTK_BOX (home->column), section->box);
}

/* ---- the whole page ---------------------------------------------------------------------------------------------- */

/* the sections in home-sections' order, the others hidden */
static void
arrange (Home *home)
{
  g_auto (GStrv) order = g_settings_get_strv (pod_settings (), "home-sections");
  GtkWidget *previous = NULL;

  for (guint i = 0; i < N_SECTIONS; i++)
    g_object_set_data (G_OBJECT (home->sections[i].box), "pod-shown", NULL);
  for (guint i = 0; order[i]; i++)
    for (guint s = 0; s < N_SECTIONS; s++)
      if (!strcmp (order[i], sections[s].id))
        {
          gtk_box_reorder_child_after (GTK_BOX (home->column), home->sections[s].box, previous);
          previous = home->sections[s].box;
          g_object_set_data (G_OBJECT (home->sections[s].box), "pod-shown", GINT_TO_POINTER (1));
        }
}

static void
rebuild (Home *home)
{
  g_autoptr (GPtrArray) feeds = pod_store_feeds (store (), 0);

  home->dirty = FALSE;
  g_clear_handle_id (&home->idle, g_source_remove);
  if (!feeds->len || home->welcome_shown)
    {
      gtk_stack_set_visible_child (GTK_STACK (home->stack), home->welcome);
      return;
    }
  gtk_stack_set_visible_child (GTK_STACK (home->stack), home->scroll);
  /* made before the page was in a window, or the screen's class changed: made again at the right size */
  if (home->built_tablet != is_tablet (home))
    {
      home->built_tablet = is_tablet (home);
      for (guint i = 0; i < N_SECTIONS; i++)
        g_clear_pointer (&home->sections[i].signature, g_free);
    }
  arrange (home);
  for (guint i = 0; i < N_SECTIONS; i++)
    {
      Section *section = &home->sections[i];

      if (g_object_get_data (G_OBJECT (section->box), "pod-shown"))
        fill (section);
      else
        gtk_widget_set_visible (section->box, FALSE);
    }
}

static gboolean
rebuild_now (gpointer data)
{
  Home *home = data;

  home->idle = 0;
  rebuild (home);
  return G_SOURCE_REMOVE;
}

static void
on_changed (gpointer source, Home *home)
{
  if (!gtk_widget_get_mapped (home->page))
    {
      home->dirty = TRUE;
      return;
    }
  if (!home->idle)
    home->idle = g_idle_add (rebuild_now, home);
}

static void
on_setting (GSettings *settings, const char *key, Home *home)
{
  if (!strcmp (key, "home-sections"))
    on_changed (settings, home);
}

static void
on_mapped (GtkWidget *page, Home *home)
{
  if (home->dirty || home->built_tablet != is_tablet (home))
    rebuild (home);
}

static void
on_unmapped (GtkWidget *page, Home *home)
{
  if (home->dialog)
    vibeos_dialog_respond (VIBEOS_DIALOG (home->dialog), VIBEOS_RESPONSE_CANCEL);
}

/* ---- Customize Home: a switch per section ------------------------------------------------------------------------ */

static void
on_section_switched (GtkWidget *toggle, GParamSpec *pspec, Home *home)
{
  GPtrArray *ids = g_ptr_array_new ();
  GtkWidget *box = gtk_widget_get_parent (gtk_widget_get_parent (toggle));
  GtkWidget *row = gtk_widget_get_first_child (box);

  /* the sections on, in Customize's order */
  for (guint s = 0; s < N_SECTIONS && row; s++, row = gtk_widget_get_next_sibling (row))
    {
      GtkWidget *sw = gtk_widget_get_last_child (row);

      if (vibeos_switch_get_active (VIBEOS_SWITCH (sw)))
        g_ptr_array_add (ids, (gpointer) sections[s].id);
    }
  g_ptr_array_add (ids, NULL);
  g_settings_set_strv (pod_settings (), "home-sections", (const char *const *) ids->pdata);
  g_ptr_array_free (ids, TRUE);
}

static void
customize (Home *home)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Customize Home"));
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  g_auto (GStrv) shown = g_settings_get_strv (pod_settings (), "home-sections");

  for (guint s = 0; s < N_SECTIONS; s++)
    {
      GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12), *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
      GtkWidget *title = gtk_label_new (_(sections[s].title)), *about = gtk_label_new (_(sections[s].about));
      GtkWidget *sw = vibeos_switch_new ();

      gtk_label_set_xalign (GTK_LABEL (title), 0);
      gtk_label_set_xalign (GTK_LABEL (about), 0);
      gtk_label_set_wrap (GTK_LABEL (title), TRUE);
      gtk_label_set_wrap (GTK_LABEL (about), TRUE);
      gtk_widget_add_css_class (about, "pod-caption");
      gtk_box_append (GTK_BOX (text), title);
      gtk_box_append (GTK_BOX (text), about);
      gtk_widget_set_hexpand (text, TRUE);
      gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (row), text);
      vibeos_switch_set_active (VIBEOS_SWITCH (sw), g_strv_contains ((const char *const *) shown, sections[s].id));
      gtk_accessible_update_property (GTK_ACCESSIBLE (sw), GTK_ACCESSIBLE_PROPERTY_LABEL, _(sections[s].title), -1);
      gtk_widget_set_valign (sw, GTK_ALIGN_CENTER);
      g_signal_connect (sw, "notify::active", G_CALLBACK (on_section_switched), home);
      gtk_box_append (GTK_BOX (row), sw);
      gtk_widget_add_css_class (row, "pod-choice-switch");
      gtk_box_append (GTK_BOX (box), row);
    }
  gtk_widget_add_css_class (box, "pod-choices");
  vibeos_dialog_set_content (dialog, box);
  vibeos_dialog_add_button (dialog, _("Done"), VIBEOS_RESPONSE_OK);
  g_set_weak_pointer (&home->dialog, GTK_WIDGET (dialog));
  vibeos_dialog_present (dialog, home->page);
}

/* ---- the bar ----------------------------------------------------------------------------------------------------- */

static void
on_search (GtkWidget *button, Home *home)
{
  pod_window_push (home->page, pod_search_page_new (NULL));
}

static void
menu_refresh (gpointer data)
{
  Home *home = data;

  pod_action_refresh_all (home->page);
}

static void
menu_customize (gpointer data)
{
  customize (data);
}

static void
on_menu (GtkWidget *button, Home *home)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, _("Refresh"), menu_refresh, home);
  vibeos_menu_append (menu, _("Customize Home"), menu_customize, home);
  vibeos_menu_present (menu, button);
}

static void
on_add (GtkWidget *button, Home *home)
{
  pod_window_open_add (home->page);
}

/* no podcast yet: a welcome, and the way to the first one */
static GtkWidget *
welcome_new (Home *home)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *icon = gtk_image_new_from_icon_name ("vibeos.Podcasts");
  GtkWidget *title = gtk_label_new (_("Welcome to Podcasts")), *text, *add;

  /* near the top, under the bar, as the original's */
  gtk_widget_add_css_class (box, "pod-welcome");
  gtk_widget_set_valign (box, GTK_ALIGN_START);
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 64);
  gtk_widget_add_css_class (icon, "pod-welcome-icon");
  gtk_box_append (GTK_BOX (box), icon);
  gtk_widget_add_css_class (title, "pod-welcome-title");
  gtk_label_set_wrap (GTK_LABEL (title), TRUE);
  gtk_label_set_justify (GTK_LABEL (title), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (box), title);
  text = gtk_label_new (_("You do not follow any podcast yet. Add one, and its new episodes will be waiting for you "
                          "here."));
  gtk_widget_add_css_class (text, "pod-welcome-text");
  gtk_label_set_wrap (GTK_LABEL (text), TRUE);
  gtk_label_set_justify (GTK_LABEL (text), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (box), text);
  /* a filled button: the pill and its padding are the CSS's */
  add = vibeos_pressable_new (gtk_label_new (_("Add podcast")));
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (add), VIBEOS_RIPPLE_BOUNDED, 20);
  gtk_widget_add_css_class (add, "pod-filled-button");
  gtk_widget_set_halign (add, GTK_ALIGN_CENTER);
  g_signal_connect (add, "clicked", G_CALLBACK (on_add), home);
  gtk_box_append (GTK_BOX (box), add);
  return pod_scroll_new (pod_clamp (box));
}

/* ---- steps ------------------------------------------------------------------------------------------------------- */

static gboolean
welcome_over (gpointer data)
{
  Home *home = data;

  home->welcome_timeout = 0;
  home->welcome_shown = FALSE;
  rebuild (home);
  return G_SOURCE_REMOVE;
}

static gboolean
step (GtkWidget *page, const char *what, const char *arg)
{
  Home *home = g_object_get_data (G_OBJECT (page), "pod-home");

  if (!strcmp (what, "search"))
    {
      pod_window_push (page, pod_search_page_new (arg));
      return TRUE;
    }
  if (!strcmp (what, "customize"))
    {
      customize (home);
      return TRUE;
    }
  if (!strcmp (what, "welcome"))
    {
      /* the welcome, shown whatever the library has, for its screenshot: for a few seconds */
      home->welcome_shown = TRUE;
      rebuild (home);
      g_clear_handle_id (&home->welcome_timeout, g_source_remove);
      home->welcome_timeout = g_timeout_add_seconds (3, welcome_over, home);
      return TRUE;
    }
  if (!strcmp (what, "shuffle"))
    {
      on_shuffle (NULL, &home->sections[SEC_SURPRISE]);
      return TRUE;
    }
  return FALSE;
}

static void
on_destroy (GtkWidget *page, Home *home)
{
  g_signal_handlers_disconnect_by_data (store (), home);
  g_signal_handlers_disconnect_by_data (pod_settings (), home);
  g_clear_handle_id (&home->idle, g_source_remove);
  g_clear_handle_id (&home->welcome_timeout, g_source_remove);
  g_clear_weak_pointer (&home->dialog);
}

static void
home_free (gpointer data)
{
  Home *home = data;

  for (guint i = 0; i < N_SECTIONS; i++)
    g_free (home->sections[i].signature);
  g_free (home);
}

GtkWidget *
pod_home_new (void)
{
  Home *home = g_new0 (Home, 1);
  GtkWidget *button;

  home->built_tablet = -1;
  home->page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (home->page, "pod-page");
  gtk_widget_add_css_class (home->page, "pod-home");
  g_object_set_data_full (G_OBJECT (home->page), "pod-home", home, home_free);
  g_object_set_data (G_OBJECT (home->page), "pod-step", (gpointer) step);

  home->bar = vibeos_top_bar_new (_("Home"));
  button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (home->bar), "pod-search-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Search"), -1);
  gtk_widget_set_tooltip_text (button, _("Search"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_search), home);
  button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (home->bar), "pod-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  gtk_widget_add_css_class (button, "vibeos-top-bar-end");
  g_signal_connect (button, "clicked", G_CALLBACK (on_menu), home);
  gtk_box_append (GTK_BOX (home->page), home->bar);

  home->column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (home->column, "pod-home-column");
  for (guint i = 0; i < N_SECTIONS; i++)
    section_init (home, &home->sections[i], i);
  home->scroll = pod_scroll_new (pod_clamp (home->column));
  home->welcome = welcome_new (home);
  home->stack = gtk_stack_new ();
  gtk_stack_add_child (GTK_STACK (home->stack), home->scroll);
  gtk_stack_add_child (GTK_STACK (home->stack), home->welcome);
  gtk_widget_set_vexpand (home->stack, TRUE);
  gtk_box_append (GTK_BOX (home->page), home->stack);

  g_signal_connect (store (), "episodes-changed", G_CALLBACK (on_changed), home);
  g_signal_connect (store (), "feeds-changed", G_CALLBACK (on_changed), home);
  g_signal_connect (store (), "queue-changed", G_CALLBACK (on_changed), home);
  g_signal_connect (pod_settings (), "changed", G_CALLBACK (on_setting), home);
  g_signal_connect (home->page, "map", G_CALLBACK (on_mapped), home);
  g_signal_connect (home->page, "unmap", G_CALLBACK (on_unmapped), home);
  g_signal_connect (home->page, "destroy", G_CALLBACK (on_destroy), home);
  rebuild (home);
  return home->page;
}
