/* vg-chat-list-page: the chat list (vg-pages.h).
 *
 * A GtkListView of VgChatRow over the store's VgChatList, so that only the rows on screen exist, whatever the number
 * of chats: the main list with the archive's row at its top, a folder's (its tab), or the archive. More chats are
 * asked for from TDLib as the end comes near. A tap opens the chat; a long press offers pin, mute, archive, read and
 * lock. The magnifier opens the search: chats by name at once, messages a moment after the typing stops.
 *
 * With folders, a swipe sideways goes to the next or the previous one (vg-swipe.h): the list follows the finger, the
 * next folder's beside it (made, and its chats asked for, once the swipe goes that way), the line under the tabs with
 * it; let go past a third of the width, or flung, it goes on to that folder, otherwise back. A touch from the screen's
 * edges is the shell's back gesture's, and one that goes along the list is the list's scroll (or a long press). With
 * Reduce animations on, the folder changes at once as the finger is lifted.
 *
 * The header is Telegram's (DialogsActivity, SPEC A1 §1): its ActionBar (the title, the passcode lock while a PIN is
 * set, ⋮), the search field under it and the folders' tabs, over the list, which runs under them and under the
 * bottom tab bar (spacer rows at its ends hold Telegram's list paddings). As the list scrolls its first 48 dp the
 * search field goes up with it and fades, the header's fill shrinking under it; once it has gone the bar's search
 * icon shows, and once a row is under the header the shadow does. */
#include "vg-pages.h"

#include "vg-archive.h"
#include "vg-about.h"

#include "vg-chat-row.h"
#include "vg-contacts.h"
#include "vg-format.h"
#include "vg-swipe.h"
#include "vg-ui.h"
#include "vg-tg-action-bar.h"
#include "vg-tg-fab.h"
#include "vg-tg-filter-tabs.h"
#include "vg-tg-item-options.h"
#include "vg-tg-motion.h"
#include "vg-tg-search-field.h"
#include "vg-tg-theme.h"

#include <glib/gi18n.h>
#include <math.h>
#include <string.h>
#include <spongy-gtk.h>
#include <vibeos.h>

typedef struct _Page Page;

/* one list on the pager: the main one, a folder's, the archive */
typedef struct {
  Page        *p;
  int          list;
  GtkWidget   *stack, *view, *scroll, *empty;
} Pane;

struct _Page {
  GtkWidget   *page, *bar, *tabs, *pager;
  GtkWidget   *header, *search_field, *shadow, *search_item, *lock_item;
  GListStore  *top_spacer, *bottom_spacer;   /* one plain GObject each: the list's paddings */
  GObject     *top_item, *bottom_item;       /* theirs */
  double       scroll_y;      /* Telegram's scrollYOffset: 0 at rest, -48 once the search field has gone */
  gboolean     shadow_on;
  VgTgAnim    *shadow_anim;
  /* the pane shown, and those beside it while a swipe shows them (NULL until one does) */
  Pane        *pane, *left, *right;
  GtkWidget   *view, *scroll;   /* the shown pane's */
  int          list;          /* VG_LIST_MAIN (with the tabs) or VG_LIST_ARCHIVE */
  int          shown;         /* the list shown: the main one, a folder */
  int          tab;           /* its tab */
  VgSwipe      swipe;
  SpongyVelocity velocity;
  double       shift;         /* the pages moved: -1 the previous one in place, 1 the next one */
  VibeosAnim  *settle;
  double       settle_from;
  int          settle_to;
  GListStore  *archive_row;   /* 0 or 1 VgChat: the archive's row */
  VgChat      *archive;
  VgChatList  *archive_list;
  GtkWidget   *search, *search_box;
  guint        search_chats_id, search_messages_id;
  GPtrArray   *search_rows;
  guint        search_seq;
  GtkWidget   *more;
  /* a row's swipe (the setting's action, A1 §4) instead of the folders': the row (held weakly) and what it does */
  GtkWidget   *swipe_row;
  int          row_action;
  gint64       swipe_chat;
  /* the search field left half way when the list stops: shown or gone (checkAutoscrollToStories) */
  gboolean     touching;
  guint        snap_id;
  VgTgAnim    *snap_anim;
  GtkWidget   *fab;               /* New Message (the main list's) */
  double       fab_y;             /* the list's value when the button was last moved */
  /* the archive's row hidden above the list (SharedConfig.archiveHidden) and pulled down (DialogsActivity's
   * archivePullViewState, PullForegroundDrawable) */
  int          archive_state;     /* ARCHIVE_PINNED, _HIDDEN, _SHOWED */
  GtkWidget   *archive_widget;    /* the main pane's row bound to it, held weakly */
  double       pull, over;        /* dp of it pulled into view (0..its height), and the stretch past that */
  double       out;               /* the pull's drawing faded (0..1) as the row is let show */
  gboolean     pull_claimed, pull_tracking, can_show;
  double       pull_last;         /* the drag's dy as last moved */
  gint64       pull_start;        /* when it started showing (startArchivePullingTime), µs */
  VgTgAnim    *pull_anim;
  double       pull_from[3], pull_to[3];   /* pull, over, out */
  int          pull_then;         /* the state once the animation is over; -1 none running */
  gboolean     rehiding;          /* hidden again a moment ago: the list's jump is not a scroll */
};

enum { ARCHIVE_PINNED, ARCHIVE_HIDDEN, ARCHIVE_SHOWED };

/* what a row's swipe does (Telegram's SwipeGestureSettingsView values, and the archive's own) */
enum { SWIPE_NONE = -1, SWIPE_PIN, SWIPE_READ, SWIPE_ARCHIVE, SWIPE_MUTE, SWIPE_DELETE, SWIPE_FOLDERS,
       SWIPE_UNARCHIVE, SWIPE_HIDE_ARCHIVE };

static int  row_swipe_action (Page *p);
static gboolean row_swipe_begin (Page *p, double x, double y, double root_x, double root_w);
static void row_swipe_update (Page *p, GtkGesture *gesture, VgSwipePhase was, VgSwipePhase phase, double dx);
static void row_swipe_end (Page *p, double dx, float vx, float vy);
static void row_swipe_cancel (Page *p);

static Page *
page_of (GtkWidget *widget)
{
  return g_object_get_data (G_OBJECT (widget), "vg-chat-list-page");
}

/* ---- the archive's row ---- */

static void
update_archive (Page *p)
{
  guint n = g_list_model_get_n_items (G_LIST_MODEL (p->archive_list));
  GString *titles = g_string_new (NULL);
  /* the row's names, each after '1' when unread (drawn bold, as DialogCell does) */
  GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
  int unread = 0;

  for (guint i = 0; i < n && i < 40; i++)
    {
      g_autoptr (VgChat) chat = g_list_model_get_item (G_LIST_MODEL (p->archive_list), i);
      gboolean chat_unread = chat->unread_count > 0 || chat->marked_unread;

      if (i < 4)
        g_string_append_printf (titles, "%s%s", i ? ", " : "", chat->title);
      if (i < 10)
        g_ptr_array_add (names, g_strdup_printf ("%c%s", chat_unread ? '1' : '0', chat->title));
      if (chat_unread)
        unread++;
      if (i == 0)
        {
          g_set_object (&p->archive->last_message, chat->last_message);
          g_clear_pointer (&p->archive->time_text, g_free);
        }
    }
  g_free (p->archive->preview_text);
  p->archive->preview_text = g_string_free (titles, FALSE);
  p->archive->unread_count = unread;
  g_object_set_data_full (G_OBJECT (p->archive), "vg-archive-names", names, (GDestroyNotify) g_ptr_array_unref);
  g_signal_emit_by_name (p->archive, "changed");
  if (n > 0 && g_list_model_get_n_items (G_LIST_MODEL (p->archive_row)) == 0)
    g_list_store_append (p->archive_row, p->archive);
  else if (n == 0 && g_list_model_get_n_items (G_LIST_MODEL (p->archive_row)) > 0)
    g_list_store_remove_all (p->archive_row);
}

static void
on_archive_changed (GListModel *model, guint position, guint removed, guint added, Page *p)
{
  /* only the first rows say anything: their titles and the newest time */
  if (position < 40)
    update_archive (p);
}

/* ---- the list ---- */

/* the header's parts (DialogsActivity): the ActionBar, SEARCH_FIELD_HEIGHT, the folder tabs' room in the list
 * (36 + 14 - 5), and the room left over the bottom tab bar (MAIN_TABS_HEIGHT_WITH_MARGINS) */
#define BAR_H          56.0
#define SEARCH_H       48.0
#define TABS_ROOM      45.0
#define MAIN_TABS_ROOM 72.0
/* the shadow shows once the list is this far up (the first row 5 dp under the header) */
#define SHADOW_AFTER   (SEARCH_H + 5)

static gboolean
is_spacer (gpointer item)
{
  return item && !VG_IS_CHAT (item);
}

/* the rows that are chats (the archive's among them): the model less its spacers */
static guint
chat_rows (Page *p, GListModel *model)
{
  guint n = g_list_model_get_n_items (model);
  guint spacers = (p->top_spacer ? 1 : 0) + (p->list == VG_LIST_MAIN && p->bottom_spacer ? 1 : 0);

  return n > spacers ? n - spacers : 0;
}

static int
top_room (Page *p)
{
  return (int) (BAR_H + SEARCH_H + (p->tabs && gtk_widget_get_visible (p->tabs) ? TABS_ROOM : 0));
}

static void
update_empty (Pane *pane)
{
  GListModel *model = G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (pane->view)));
  gboolean empty = chat_rows (pane->p, model) == 0;

  gtk_stack_set_visible_child (GTK_STACK (pane->stack), empty ? pane->empty : pane->scroll);
}

static void
on_items_changed (GListModel *model, guint position, guint removed, guint added, Pane *pane)
{
  update_empty (pane);
}

static void apply_pull (Page *p);

static void
on_setup (GtkSignalListItemFactory *factory, GtkListItem *item, Pane *pane)
{
  gtk_list_item_set_child (item, vg_chat_row_new ());
}

static void
on_bind (GtkSignalListItemFactory *factory, GtkListItem *item, Pane *pane)
{
  gpointer object = gtk_list_item_get_item (item);
  VgChatRow *row = VG_CHAT_ROW (gtk_list_item_get_child (item));

  if (is_spacer (object))
    {
      vg_chat_row_bind_spacer (row, object == pane->p->top_item ? top_room (pane->p) : (int) MAIN_TABS_ROOM);
      gtk_list_item_set_activatable (item, FALSE);
      return;
    }
  gtk_list_item_set_activatable (item, TRUE);
  vg_chat_row_bind (row, object, pane->list);
  /* the archive's: drawn as the hidden state has it */
  if (object == pane->p->archive && pane->list == VG_LIST_MAIN && pane->p->list == VG_LIST_MAIN)
    {
      g_set_weak_pointer (&pane->p->archive_widget, GTK_WIDGET (row));
      apply_pull (pane->p);
    }
}

static void
on_unbind (GtkSignalListItemFactory *factory, GtkListItem *item, Pane *pane)
{
  GtkWidget *row = gtk_list_item_get_child (item);

  if (row == pane->p->archive_widget)
    g_clear_weak_pointer (&pane->p->archive_widget);
  /* rows are bound again to other chats: an ordinary one */
  vg_chat_row_set_pull (VG_CHAT_ROW (row), -1, FALSE, 0);
  vg_chat_row_unbind (VG_CHAT_ROW (row));
}

static void
on_activate (GtkListView *view, guint position, Pane *pane)
{
  GListModel *model = G_LIST_MODEL (gtk_list_view_get_model (view));
  g_autoptr (GObject) item = g_list_model_get_item (model, position);
  VgChat *chat = item && VG_IS_CHAT (item) ? VG_CHAT (item) : NULL;

  if (!chat)
    return;
  if (!chat->id)
    vg_window_open_archive (pane->p->page);
  else
    vg_window_open_chat (pane->p->page, chat->id, 0, NULL);
}

/* ---- the archive hidden above the list (DialogsActivity's archivePullViewState: the list's pull 4120-4270, its
 * release 2232-2290, toggleArchiveHidden 2129-2160; PullForegroundDrawable) ---- */

#define PULL_SNAP        0.85    /* SNAP_HEIGHT: the share of the row out that lets it show */
#define PULL_MIN_TIME    200     /* minPullingTime, ms */
#define PULL_PARALLAX_0  0.45    /* startPullParallax: the finger's move taken at first, ... */
#define PULL_PARALLAX_1  0.25    /* ... less endPullParallax as the row comes out */
#define PULL_OVER        0.2     /* startPullOverScroll: past the row */
#define PULL_OVER_MAX    72.0    /* getMaxOverscroll */
#define PULL_SLOP        4.0     /* dp down at the top before the pull takes the touch (under the list's own slop) */

static JsonObject *list_json (int list);

static gboolean
archive_hidden_setting (void)
{
  return vg_app ()->settings && g_settings_get_boolean (vg_app ()->settings, "archive-hidden");
}

static gboolean
has_archive_row (Page *p)
{
  return p->list == VG_LIST_MAIN && p->archive_row && g_list_model_get_n_items (G_LIST_MODEL (p->archive_row)) > 0;
}

static GtkAdjustment *
list_adjustment (Page *p)
{
  return p->scroll ? spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (p->scroll)) : NULL;
}

/* the row as the state has it: an ordinary one, or what of it is pulled out */
static void
apply_pull (Page *p)
{
  if (!p->archive_widget)
    return;
  if (p->archive_state == ARCHIVE_HIDDEN || p->pull_then >= 0)
    vg_chat_row_set_pull (VG_CHAT_ROW (p->archive_widget), p->pull + p->over, p->can_show, p->out);
  else
    vg_chat_row_set_pull (VG_CHAT_ROW (p->archive_widget), -1, FALSE, 0);
}

static void
on_pull_frame (VgTgAnim *anim, double t, gpointer data)
{
  Page *p = data;

  p->pull = p->pull_from[0] + (p->pull_to[0] - p->pull_from[0]) * t;
  p->over = p->pull_from[1] + (p->pull_to[1] - p->pull_from[1]) * t;
  p->out = p->pull_from[2] + (p->pull_to[2] - p->pull_from[2]) * t;
  if (t >= 1)
    {
      p->archive_state = p->pull_then;
      p->pull_then = -1;
      if (p->archive_state == ARCHIVE_HIDDEN)
        {
          p->pull = p->over = p->out = 0;
          p->can_show = FALSE;
        }
    }
  apply_pull (p);
}

/* to (pull, over, out) in `ms`, then `then` */
static void
animate_pull (Page *p, double pull, double over, double out, guint ms, VgTgCurve curve, int then)
{
  if (!p->pull_anim)
    p->pull_anim = vg_tg_anim_new (p->page, on_pull_frame, p);
  p->pull_from[0] = p->pull;
  p->pull_from[1] = p->over;
  p->pull_from[2] = p->out;
  p->pull_to[0] = pull;
  p->pull_to[1] = over;
  p->pull_to[2] = out;
  p->pull_then = then;
  vg_tg_anim_start (p->pull_anim, 0, 1, ms, 0, curve);
}

/* the finger `d` dp further down (> 0) or up: the row comes out slower than the finger, slower still as it does
 * (parallax 0.45 down to 0.2), then stretches past itself; back up, the stretch goes, then the row, then the list
 * scrolls */
static void
pull_move (Page *p, double d)
{
  double h = VG_CHAT_ROW_HEIGHT;

  if (d > 0)
    {
      if (p->pull < h)
        {
          p->pull += d * (PULL_PARALLAX_0 - PULL_PARALLAX_1 * (p->pull / h));
          if (p->pull > h)
            {
              p->over += (p->pull - h) * PULL_OVER;
              p->pull = h;
            }
        }
      else
        p->over += d * PULL_OVER * MAX (0, 1 - p->over / PULL_OVER_MAX);
    }
  else if (d < 0)
    {
      double take = MIN (-d, p->over);

      p->over -= take;
      d += take;
      if (d < 0)
        {
          double rest = p->pull + d;

          p->pull = MAX (0, rest);
          if (rest < 0 && list_adjustment (p))
            gtk_adjustment_set_value (list_adjustment (p), gtk_adjustment_get_value (list_adjustment (p)) - rest);
        }
    }
  /* startArchivePullingTime: from when it shows */
  if (p->pull > 0 && !p->pull_start)
    p->pull_start = g_get_monotonic_time ();
  else if (p->pull <= 0)
    p->pull_start = 0;
  p->can_show = p->pull / h > PULL_SNAP && p->pull_start &&
                (g_get_monotonic_time () - p->pull_start) / 1000 > PULL_MIN_TIME + 20;
  apply_pull (p);
}

/* let go: shown (out far enough, for long enough), the row opening out of the drawing; else back up */
static void
pull_release (Page *p)
{
  double h = VG_CHAT_ROW_HEIGHT;
  gint64 ms = p->pull_start ? (g_get_monotonic_time () - p->pull_start) / 1000 : 0;

  p->pull_start = 0;
  if (p->pull < h * PULL_SNAP || ms < PULL_MIN_TIME)
    {
      p->can_show = FALSE;
      animate_pull (p, 0, 0, 0, 250, VG_TG_EASE_OUT_QUINT, ARCHIVE_HIDDEN);
      return;
    }
  p->can_show = TRUE;
  animate_pull (p, h, 0, 1, (guint) MAX (100, 350 - 120 * p->over / PULL_OVER_MAX), VG_TG_EASE_OUT_QUINT,
                ARCHIVE_SHOWED);
}

static void
on_pull_begin (GtkGestureDrag *drag, double x, double y, Pane *pane)
{
  Page *p = pane->p;

  p->pull_claimed = FALSE;
  p->pull_last = 0;
  p->pull_tracking = pane == p->pane && p->archive_state == ARCHIVE_HIDDEN && p->pull_then < 0 &&
                     has_archive_row (p) && !p->search;
}

static void
on_pull_update (GtkGestureDrag *drag, double dx, double dy, Pane *pane)
{
  Page *p = pane->p;

  if (!p->pull_tracking)
    return;
  if (!p->pull_claimed)
    {
      /* at the top, down first: the pull's; anything else the list's (or the pager's) */
      if (!list_adjustment (p) || gtk_adjustment_get_value (list_adjustment (p)) > 0.5 || fabs (dx) > fabs (dy) ||
          dy < -PULL_SLOP)
        {
          p->pull_tracking = FALSE;
          return;
        }
      if (dy < PULL_SLOP)
        return;
      gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED);
      p->pull_claimed = TRUE;
      p->pull_last = PULL_SLOP;
    }
  pull_move (p, dy - p->pull_last);
  p->pull_last = dy;
}

static void
on_pull_end (GtkGesture *gesture, GdkEventSequence *sequence, Pane *pane)
{
  Page *p = pane->p;

  if (p->pull_claimed)
    pull_release (p);
  p->pull_claimed = p->pull_tracking = FALSE;
}

/* shown, then scrolled out of sight (its foot under the header, the search field gone) and at rest: hidden again,
 * the list where it was */
static gboolean rehiding_done (gpointer data);

static void
archive_rehide (Page *p)
{
  p->archive_state = ARCHIVE_HIDDEN;
  p->pull = p->over = p->out = 0;
  p->can_show = FALSE;
  p->rehiding = TRUE;
  g_timeout_add_full (G_PRIORITY_DEFAULT, 200, rehiding_done, g_object_ref (p->page), g_object_unref);
  apply_pull (p);
}

static gboolean
rehiding_done (gpointer data)
{
  Page *p = page_of (data);

  if (p)
    p->rehiding = FALSE;
  return G_SOURCE_REMOVE;
}

static void
archive_snackbar (Page *p, const char *title, const char *info)
{
  GtkRoot *root = gtk_widget_get_root (p->page);
  GtkWidget *snackbar = root ? g_object_get_data (G_OBJECT (root), "vg-snackbar") : NULL;
  g_autofree char *text = g_strdup_printf ("%s\n%s", title, info);

  /* UndoView's ACTION_ARCHIVE_HIDDEN and _PINNED: a title and its line, no Undo */
  if (snackbar)
    vibeos_snackbar_show (VIBEOS_SNACKBAR (snackbar), text, NULL, NULL, NULL, 5000);
}

/* Hide above the list / Pin in the list (the row's long press or its swipe) */
static void
toggle_archive_hidden (Page *p)
{
  gboolean hidden = !archive_hidden_setting ();

  if (vg_app ()->settings)
    g_settings_set_boolean (vg_app ()->settings, "archive-hidden", hidden);
  if (p->pull_then >= 0)
    vg_tg_anim_stop (p->pull_anim);
  p->pull_then = -1;
  if (hidden)
    {
      /* the row goes up under the header (smoothScrollBy its height, EASE_OUT) */
      p->pull = VG_CHAT_ROW_HEIGHT;
      p->over = 0;
      p->out = 1;
      p->can_show = FALSE;
      p->archive_state = ARCHIVE_HIDDEN;
      animate_pull (p, 0, 0, 1, 300, VG_TG_EASE_OUT, ARCHIVE_HIDDEN);
      archive_snackbar (p, _("Archive hidden."), _("Swipe down to see the archive."));
    }
  else
    {
      p->archive_state = ARCHIVE_PINNED;
      apply_pull (p);
      archive_snackbar (p, _("Archive pinned."), _("Swipe left on the archive to hide it."));
    }
}

/* the first chat into an empty archive pins it again (DialogsActivity 2541-2545) */
static void
archive_repin (Page *p)
{
  if (!archive_hidden_setting ())
    return;
  if (vg_app ()->settings)
    g_settings_set_boolean (vg_app ()->settings, "archive-hidden", FALSE);
  if (p)
    {
      if (p->pull_then >= 0)
        vg_tg_anim_stop (p->pull_anim);
      p->pull_then = -1;
      p->archive_state = ARCHIVE_PINNED;
      apply_pull (p);
    }
}

static void
act_archive_read (gpointer data)
{
  JsonObject *req = vg_req ("readChatList");

  json_object_set_object_member (req, "chat_list", list_json (VG_LIST_ARCHIVE));
  vg_td_send (vg_app ()->td, req, NULL, NULL);
}

static void
act_archive_toggle (gpointer data)
{
  Page *p = page_of (data);

  if (p)
    toggle_archive_hidden (p);
}

/* onArchiveLongPress: Mark all as read (with unread chats there), Pin in the list or Hide above the list */
static void
archive_menu (Page *p, GtkWidget *anchor)
{
  VibeosMenu *menu = vibeos_menu_new ();

  if (p->archive && p->archive->unread_count > 0)
    vibeos_menu_append (menu, _("Mark all as read"), act_archive_read, p->page);
  vibeos_menu_append (menu, archive_hidden_setting () ? _("Pin in the list") : _("Hide above the list"),
                      act_archive_toggle, p->page);
  vibeos_menu_present (menu, anchor);
}

static void header_follow (Page *p);
static void fab_follow (Page *p, double value);
static void update_top_room (Page *p);

/* ---- the header's snap: a list come to rest with the search field part gone scrolls it back or away, the nearer
 * (DialogsActivity.checkAutoscrollToStories at SCROLL_STATE_IDLE: RecyclerListViewScroller's 200 ms, DEFAULT) ---- */

#define SNAP_AFTER 120          /* ms without a move, no finger down: at rest */

static void
on_snap_frame (VgTgAnim *anim, double value, gpointer data)
{
  Page *p = data;

  if (p->scroll)
    gtk_adjustment_set_value (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (p->scroll)), value);
}

static gboolean
snap_header (gpointer data)
{
  Page *p = data;
  GtkAdjustment *adjustment;
  double value;

  p->snap_id = 0;
  if (!p->scroll || p->touching || p->search)
    return G_SOURCE_REMOVE;
  adjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (p->scroll));
  value = gtk_adjustment_get_value (adjustment);
  /* a shown archive out of sight (its foot under the header, the search field gone) is hidden again
   * (archivePullViewState back to HIDDEN once its row has scrolled away) */
  if (p->archive_state == ARCHIVE_SHOWED && p->pull_then < 0 && value >= VG_CHAT_ROW_HEIGHT + SEARCH_H)
    {
      archive_rehide (p);
      return G_SOURCE_REMOVE;
    }
  if (value <= 0.5 || value >= SEARCH_H - 0.5)
    return G_SOURCE_REMOVE;
  if (!p->snap_anim)
    p->snap_anim = vg_tg_anim_new (p->page, on_snap_frame, p);
  vg_tg_anim_start (p->snap_anim, value, value < SEARCH_H / 2 ? 0 : SEARCH_H, 200, 0, VG_TG_DEFAULT);
  return G_SOURCE_REMOVE;
}

static void
snap_later (Page *p)
{
  g_clear_handle_id (&p->snap_id, g_source_remove);
  if (!p->touching && !(p->snap_anim && vg_tg_anim_is_running (p->snap_anim)))
    p->snap_id = g_timeout_add (SNAP_AFTER, snap_header, p);
}

/* a finger (or the mouse's button) down on the list or up: it is at rest only once none is */
static gboolean
on_list_event (GtkEventControllerLegacy *controller, GdkEvent *event, Pane *pane)
{
  Page *p = pane->p;

  switch (gdk_event_get_event_type (event))
    {
    case GDK_TOUCH_BEGIN:
    case GDK_BUTTON_PRESS:
      p->touching = TRUE;
      g_clear_handle_id (&p->snap_id, g_source_remove);
      if (p->snap_anim)
        vg_tg_anim_stop (p->snap_anim);
      break;
    case GDK_TOUCH_END:
    case GDK_TOUCH_CANCEL:
    case GDK_BUTTON_RELEASE:
      p->touching = FALSE;
      if (pane == p->pane)
        snap_later (p);
      break;
    default:
      break;
    }
  return GDK_EVENT_PROPAGATE;
}

static void
on_scrolled (GtkAdjustment *adjustment, Pane *pane)
{
  double value = gtk_adjustment_get_value (adjustment), page = gtk_adjustment_get_page_size (adjustment);

  if (value + page * 3 >= gtk_adjustment_get_upper (adjustment))
    vg_store_load_more (vg_app ()->store, pane->list);
  if (pane == pane->p->pane)
    {
      header_follow (pane->p);
      snap_later (pane->p);
      fab_follow (pane->p, value);
    }
}

static void on_long_press (GtkGestureLongPress *gesture, double x, double y, Pane *pane);

/* the list `list` in a pane of its own, its chats asked for (the store's list is made on first use) */
static Pane *
pane_new (Page *p, int list)
{
  Pane *pane = g_new0 (Pane, 1);
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();
  GtkGesture *long_press = gtk_gesture_long_press_new ();
  GtkNoSelection *selection;
  GListModel *model;
  GtkAdjustment *vadjustment;

  pane->p = p;
  pane->list = list;
  g_signal_connect (factory, "setup", G_CALLBACK (on_setup), pane);
  g_signal_connect (factory, "bind", G_CALLBACK (on_bind), pane);
  g_signal_connect (factory, "unbind", G_CALLBACK (on_unbind), pane);
  pane->view = gtk_list_view_new (NULL, factory);
  gtk_widget_add_css_class (pane->view, "vg-chat-list");
  gtk_list_view_set_single_click_activate (GTK_LIST_VIEW (pane->view), TRUE);
  g_signal_connect (pane->view, "activate", G_CALLBACK (on_activate), pane);
  g_signal_connect (long_press, "pressed", G_CALLBACK (on_long_press), pane);
  gtk_widget_add_controller (pane->view, GTK_EVENT_CONTROLLER (long_press));
  pane->scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (pane->scroll), pane->view);
  vadjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (pane->scroll));
  g_signal_connect (vadjustment, "value-changed", G_CALLBACK (on_scrolled), pane);
  g_signal_connect (vadjustment, "changed", G_CALLBACK (on_scrolled), pane);
  {
    GtkEventController *legacy = gtk_event_controller_legacy_new ();

    gtk_event_controller_set_propagation_phase (legacy, GTK_PHASE_CAPTURE);
    g_signal_connect (legacy, "event", G_CALLBACK (on_list_event), pane);
    gtk_widget_add_controller (pane->scroll, legacy);
  }
  /* an empty archive: Telegram's ArchiveHelp in its place (DialogsAdapter's LastEmptyView) */
  pane->empty = p->list == VG_LIST_ARCHIVE ? vg_archive_help_new ()
                                           : vg_ui_empty_state ("vg-chats-symbolic", _("No chats yet"), NULL);
  pane->stack = gtk_stack_new ();
  gtk_stack_add_child (GTK_STACK (pane->stack), pane->scroll);
  gtk_stack_add_child (GTK_STACK (pane->stack), pane->empty);
  g_object_ref_sink (pane->stack);
  if (list == VG_LIST_MAIN && p->list == VG_LIST_MAIN)
    {
      /* the hidden archive's pull: a touch down from the top, taken before the list's scroll takes it */
      GtkGesture *pull = gtk_gesture_drag_new ();

      gtk_gesture_single_set_touch_only (GTK_GESTURE_SINGLE (pull), TRUE);
      gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (pull), GTK_PHASE_CAPTURE);
      g_signal_connect (pull, "drag-begin", G_CALLBACK (on_pull_begin), pane);
      g_signal_connect (pull, "drag-update", G_CALLBACK (on_pull_update), pane);
      g_signal_connect (pull, "end", G_CALLBACK (on_pull_end), pane);
      g_signal_connect (pull, "cancel", G_CALLBACK (on_pull_end), pane);
      gtk_widget_add_controller (pane->stack, GTK_EVENT_CONTROLLER (pull));
    }

  {
    /* the room under the header, the archive's row on the main list, the chats, the room over the tab bar */
    GListStore *parts = g_list_store_new (G_TYPE_LIST_MODEL);

    g_list_store_append (parts, p->top_spacer);
    if (list == VG_LIST_MAIN)
      g_list_store_append (parts, p->archive_row);
    g_list_store_append (parts, vg_store_get_list (vg_app ()->store, list));
    if (p->list == VG_LIST_MAIN)
      g_list_store_append (parts, p->bottom_spacer);
    model = G_LIST_MODEL (gtk_flatten_list_model_new (G_LIST_MODEL (parts)));
  }
  selection = gtk_no_selection_new (model);
  /* the selection lives in the view, which goes before the pane does */
  g_signal_connect (selection, "items-changed", G_CALLBACK (on_items_changed), pane);
  gtk_list_view_set_model (GTK_LIST_VIEW (pane->view), GTK_SELECTION_MODEL (selection));
  g_object_unref (selection);
  update_empty (pane);
  return pane;
}

static void
pane_free (Pane *pane)
{
  GtkSelectionModel *model;

  if (!pane)
    return;
  /* the view's model and adjustment may outlive it a little: nothing of theirs calls the pane after this */
  model = gtk_list_view_get_model (GTK_LIST_VIEW (pane->view));
  if (model)
    g_signal_handlers_disconnect_by_data (model, pane);
  g_signal_handlers_disconnect_by_data (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (pane->scroll)), pane);
  gtk_list_view_set_model (GTK_LIST_VIEW (pane->view), NULL);
  if (gtk_widget_get_parent (pane->stack))
    gtk_widget_unparent (pane->stack);
  g_object_unref (pane->stack);
  g_free (pane);
}

/* ---- the pager: the shown pane, and those beside it in a swipe ---- */

#define VG_TYPE_PAGER (vg_pager_get_type ())
G_DECLARE_FINAL_TYPE (VgPager, vg_pager, VG, PAGER, GtkWidget)

struct _VgPager {
  GtkWidget parent_instance;
  Page     *p;
};

G_DEFINE_FINAL_TYPE (VgPager, vg_pager, GTK_TYPE_WIDGET)

static void
vg_pager_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                  int *minimum_baseline, int *natural_baseline)
{
  Page *p = VG_PAGER (widget)->p;

  *minimum = *natural = 0;
  if (p && p->pane)
    gtk_widget_measure (p->pane->stack, orientation, for_size, minimum, natural, NULL, NULL);
}

static void
place (Pane *pane, double x, int width, int height)
{
  gboolean seen = pane && x > -width && x < width;

  if (!pane)
    return;
  gtk_widget_set_child_visible (pane->stack, seen);
  if (seen)
    {
      int minimum;

      /* GTK lays out only what was measured */
      gtk_widget_measure (pane->stack, GTK_ORIENTATION_VERTICAL, width, &minimum, NULL, NULL, NULL);
      gtk_widget_size_allocate (pane->stack, &(GtkAllocation) { (int) round (x), 0, width, height }, -1);
    }
}

static void
vg_pager_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  Page *p = VG_PAGER (widget)->p;
  double x;

  if (!p || !p->pane)
    return;
  x = -p->shift * width;
  place (p->pane, x, width, height);
  place (p->left, x - width, width, height);
  place (p->right, x + width, width, height);
}

static void
vg_pager_dispose (GObject *object)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (vg_pager_parent_class)->dispose (object);
}

static void
vg_pager_class_init (VgPagerClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = vg_pager_dispose;
  GTK_WIDGET_CLASS (klass)->measure = vg_pager_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = vg_pager_size_allocate;
}

static void
vg_pager_init (VgPager *self)
{
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
}

static void
pager_add (Page *p, Pane *pane)
{
  if (pane && !gtk_widget_get_parent (pane->stack))
    gtk_widget_set_parent (pane->stack, p->pager);
}

/* the folder of tab `index`: the main list (All Chats, at main_chat_list_position among the folders), or a folder's
 * id */
static int
list_of_tab (int index)
{
  GArray *folders = vg_store_get_folders (vg_app ()->store);
  int main = vg_store_get_main_position (vg_app ()->store);

  if (index < 0 || index == main || index > (int) folders->len)
    return VG_LIST_MAIN;
  return g_array_index (folders, VgFolder, index < main ? index : index - 1).id;
}

/* the tab of the `i`th folder */
static int
tab_of_folder (guint i)
{
  return (int) i < vg_store_get_main_position (vg_app ()->store) ? (int) i : (int) i + 1;
}

static void
set_shift (Page *p, double shift)
{
  p->shift = shift;
  gtk_widget_queue_allocate (p->pager);
  if (gtk_widget_get_visible (p->tabs))
    vg_tg_filter_tabs_set_position (VG_TG_FILTER_TABS (p->tabs), p->tab + shift);
}

/* the pane shown now `pane`; those beside it kept when they are still beside it */
static void
set_current (Page *p, int tab, Pane *pane)
{
  Pane *was[3] = { p->pane, p->left, p->right };

  p->left = p->right = NULL;
  p->pane = pane;
  p->tab = tab;
  p->shown = pane->list;
  p->view = pane->view;
  p->scroll = pane->scroll;
  /* the old pane and its neighbours: beside the new one, or gone */
  for (int i = 0; i < 3; i++)
    {
      Pane *q = was[i];

      if (!q || q == pane)
        continue;
      if (!p->left && tab > 0 && q->list == list_of_tab (tab - 1))
        p->left = q;
      else if (!p->right && tab + 1 < (int) vg_tg_filter_tabs_get_count (VG_TG_FILTER_TABS (p->tabs)) && q->list == list_of_tab (tab + 1))
        p->right = q;
      else
        pane_free (q);
    }
  pager_add (p, pane);
  p->shift = 0;
  gtk_widget_queue_resize (p->pager);
  vg_tg_filter_tabs_set_selected (VG_TG_FILTER_TABS (p->tabs), tab, TRUE);
  header_follow (p);
}

/* the list shown: a tab's, at once (a tap on the tab, the folders changed) */
static void
show_tab (Page *p, int tab)
{
  int list = p->list == VG_LIST_MAIN ? list_of_tab (tab) : p->list;
  Pane *pane = NULL;

  if (p->settle)
    vibeos_anim_stop (p->settle);
  vg_swipe_cancel (&p->swipe);
  for (Pane **q = (Pane *[]) { p->pane, p->left, p->right }, **end = q + 3; q < end && !pane; q++)
    if (*q && (*q)->list == list)
      pane = *q;
  if (pane && pane == p->pane && tab == p->tab)
    {
      set_shift (p, 0);
      return;
    }
  if (!pane)
    pane = pane_new (p, list);
  else if (pane != p->pane)
    spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (pane->scroll), 0);
  set_current (p, tab, pane);
}

static void
show_list (Page *p, int list)
{
  GArray *folders = vg_store_get_folders (vg_app ()->store);
  int tab = vg_store_get_main_position (vg_app ()->store);

  for (guint i = 0; list != VG_LIST_MAIN && i < folders->len; i++)
    if (g_array_index (folders, VgFolder, i).id == list)
      tab = tab_of_folder (i);
  show_tab (p, tab);
}

static gboolean
animations_enabled (GtkWidget *widget)
{
  gboolean enabled = TRUE;

  g_object_get (gtk_widget_get_settings (widget), "gtk-enable-animations", &enabled, NULL);
  return enabled;
}

/* the swipe let go: on to `tab`, the pane beside, or back */
static void
settle_done (Page *p, int tab)
{
  Pane *pane = tab > p->tab ? p->right : tab < p->tab ? p->left : NULL;

  if (pane)
    set_current (p, tab, pane);
  else
    set_shift (p, 0);
}

static void
on_settle (VibeosAnim *anim, double value, gpointer data)
{
  Page *p = data;

  set_shift (p, value);
  if (!vibeos_anim_is_running (anim))
    settle_done (p, p->settle_to);
}

static void
settle (Page *p, int tab)
{
  double to = tab - p->tab;

  p->settle_to = tab;
  if (!animations_enabled (p->pager) || !gtk_widget_get_mapped (p->pager) || fabs (to - p->shift) < 0.001)
    {
      settle_done (p, tab);
      return;
    }
  if (!p->settle)
    p->settle = vibeos_anim_new (p->pager, on_settle, p);
  /* the rest of the way at the pace it went: shorter for a short way */
  vibeos_anim_start (p->settle, p->shift, to, (guint) CLAMP (300 * fabs (to - p->shift), 120, 300), 0,
                     SPONGY_FAST_OUT_SLOW_IN);
}

/* the panes beside the shown one, made when a swipe first shows them */
static void
make_neighbours (Page *p)
{
  guint count = vg_tg_filter_tabs_get_count (VG_TG_FILTER_TABS (p->tabs));

  if (!p->left && p->tab > 0)
    {
      p->left = pane_new (p, list_of_tab (p->tab - 1));
      pager_add (p, p->left);
    }
  if (!p->right && p->tab + 1 < (int) count)
    {
      p->right = pane_new (p, list_of_tab (p->tab + 1));
      pager_add (p, p->right);
    }
}

static double
event_time (GtkGesture *gesture)
{
  return gtk_event_controller_get_current_event_time (GTK_EVENT_CONTROLLER (gesture));
}

static void
on_swipe_begin (GtkGestureDrag *gesture, double x, double y, Page *p)
{
  GtkWidget *root = GTK_WIDGET (gtk_widget_get_root (p->pager));
  graphene_point_t at;
  int count = gtk_widget_get_visible (p->tabs) ? (int) vg_tg_filter_tabs_get_count (VG_TG_FILTER_TABS (p->tabs)) : 1;

  if (!root || !gtk_widget_compute_point (p->pager, root, &GRAPHENE_POINT_INIT (x, y), &at))
    at.x = x;
  /* a touch while it settles: it goes on from there */
  if (p->settle && vibeos_anim_is_running (p->settle))
    vibeos_anim_finish (p->settle);
  /* the rows' swipe, when the setting gives it to them here */
  if (!p->search && row_swipe_action (p) != SWIPE_NONE)
    {
      if (!row_swipe_begin (p, x, y, at.x, root ? gtk_widget_get_width (root) : gtk_widget_get_width (p->pager)))
        gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      else
        {
          spongy_velocity_clear (&p->velocity);
          spongy_velocity_add (&p->velocity, event_time (GTK_GESTURE (gesture)), x, y);
        }
      return;
    }
  if (p->search || p->list != VG_LIST_MAIN ||
      !vg_swipe_begin (&p->swipe, at.x, root ? gtk_widget_get_width (root) : gtk_widget_get_width (p->pager),
                       gtk_widget_get_width (p->pager), p->tab, count))
    {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  spongy_velocity_clear (&p->velocity);
  spongy_velocity_add (&p->velocity, event_time (GTK_GESTURE (gesture)), x, y);
}

static void
on_swipe_update (GtkGestureDrag *gesture, double dx, double dy, Page *p)
{
  VgSwipePhase was = p->swipe.phase, phase = vg_swipe_update (&p->swipe, dx, dy);
  double x, y;

  gtk_gesture_drag_get_start_point (gesture, &x, &y);
  spongy_velocity_add (&p->velocity, event_time (GTK_GESTURE (gesture)), x + dx, y + dy);
  if (p->swipe_row)
    {
      row_swipe_update (p, GTK_GESTURE (gesture), was, phase, dx);
      return;
    }
  if (phase == VG_SWIPE_ALONG)
    {
      /* the list's: its scroll, its long press */
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      vg_swipe_cancel (&p->swipe);
      return;
    }
  if (phase != VG_SWIPE_ACROSS)
    return;
  if (was != VG_SWIPE_ACROSS)
    {
      /* the pager's from now on: the list's tap, scroll and long press let go of it */
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
      make_neighbours (p);
    }
  set_shift (p, vg_swipe_position (&p->swipe) - p->tab);
}

static void
on_swipe_end (GtkGestureDrag *gesture, double dx, double dy, Page *p)
{
  float vx = 0, vy = 0;

  if (p->swipe_row)
    {
      spongy_velocity_get (&p->velocity, event_time (GTK_GESTURE (gesture)), &vx, &vy);
      row_swipe_end (p, dx, vx, vy);
      return;
    }
  if (p->swipe.phase != VG_SWIPE_ACROSS)
    {
      vg_swipe_cancel (&p->swipe);
      return;
    }
  vg_swipe_update (&p->swipe, dx, dy);
  spongy_velocity_get (&p->velocity, event_time (GTK_GESTURE (gesture)), &vx, &vy);
  settle (p, vg_swipe_end (&p->swipe, vx));
}

static void
on_swipe_cancel (GtkGesture *gesture, GdkEventSequence *sequence, Page *p)
{
  gboolean across = p->swipe.phase == VG_SWIPE_ACROSS;

  if (p->swipe_row)
    {
      row_swipe_cancel (p);
      return;
    }
  vg_swipe_cancel (&p->swipe);
  if (across)
    settle (p, p->tab);
}

/* ---- a chat's menu ---- */

typedef struct {
  Page   *page;
  gint64  chat;
} ChatAction;

static ChatAction *
chat_action (Page *p, VgChat *chat)
{
  /* kept with the page: a menu's items take a pointer that outlives the menu */
  ChatAction *a = g_new0 (ChatAction, 1);

  a->page = p;
  a->chat = chat->id;
  g_object_set_data_full (G_OBJECT (p->page), "vg-chat-action", a, g_free);
  return a;
}

static JsonObject *
list_json (int list)
{
  JsonObject *o = json_object_new ();

  if (list == VG_LIST_MAIN)
    json_object_set_string_member (o, "@type", "chatListMain");
  else if (list == VG_LIST_ARCHIVE)
    json_object_set_string_member (o, "@type", "chatListArchive");
  else
    {
      json_object_set_string_member (o, "@type", "chatListFolder");
      json_object_set_int_member (o, "chat_folder_id", list);
    }
  return o;
}

static void
on_done (VgEvent *answer, gpointer owner)
{
  if (g_str_equal (answer->type, "error"))
    vg_ui_toast (owner, answer->text && *answer->text ? answer->text : _("That did not work"));
}

static void
act_pin (gpointer data)
{
  ChatAction *a = data;
  VgChat *chat = vg_store_get_chat (vg_app ()->store, a->chat);
  const VgPosition *pos = chat ? vg_chat_get_position (chat, a->page->shown) : NULL;
  JsonObject *req = vg_req ("toggleChatIsPinned");

  json_object_set_object_member (req, "chat_list", list_json (a->page->shown));
  json_object_set_int_member (req, "chat_id", a->chat);
  json_object_set_boolean_member (req, "is_pinned", !(pos && pos->pinned));
  vg_td_send (vg_app ()->td, req, on_done, a->page->page);
}

static void
act_mute (gpointer data)
{
  ChatAction *a = data;
  VgChat *chat = vg_store_get_chat (vg_app ()->store, a->chat);

  if (chat)
    vg_td_send (vg_app ()->td, vg_chat_mute_request (chat, !vg_chat_is_muted (chat)), on_done, a->page->page);
}

static void
act_archive (gpointer data)
{
  ChatAction *a = data;
  VgChat *chat = vg_store_get_chat (vg_app ()->store, a->chat);
  gboolean archived = chat && vg_chat_get_position (chat, VG_LIST_ARCHIVE);
  JsonObject *req = vg_req ("addChatToList");

  /* into an empty archive: its row pinned again */
  if (!archived && g_list_model_get_n_items (G_LIST_MODEL (vg_store_get_list (vg_app ()->store, VG_LIST_ARCHIVE))) == 0)
    archive_repin (a->page->list == VG_LIST_MAIN ? a->page : NULL);

  json_object_set_int_member (req, "chat_id", a->chat);
  json_object_set_object_member (req, "chat_list", list_json (archived ? VG_LIST_MAIN : VG_LIST_ARCHIVE));
  vg_td_send (vg_app ()->td, req, on_done, a->page->page);
}

static void
act_read (gpointer data)
{
  ChatAction *a = data;
  VgChat *chat = vg_store_get_chat (vg_app ()->store, a->chat);
  JsonObject *req;

  if (!chat)
    return;
  if (chat->unread_count > 0 || chat->marked_unread)
    {
      if (chat->last_message)
        {
          gint64 id = chat->last_message->id;

          req = vg_req ("viewMessages");
          json_object_set_int_member (req, "chat_id", chat->id);
          vg_req_ids (req, "message_ids", &id, 1);
          json_object_set_boolean_member (req, "force_read", TRUE);
          vg_td_send (vg_app ()->td, req, NULL, NULL);
        }
      if (chat->marked_unread)
        {
          req = vg_req ("toggleChatIsMarkedAsUnread");
          json_object_set_int_member (req, "chat_id", chat->id);
          json_object_set_boolean_member (req, "is_marked_as_unread", FALSE);
          vg_td_send (vg_app ()->td, req, NULL, NULL);
        }
    }
  else
    {
      req = vg_req ("toggleChatIsMarkedAsUnread");
      json_object_set_int_member (req, "chat_id", chat->id);
      json_object_set_boolean_member (req, "is_marked_as_unread", TRUE);
      vg_td_send (vg_app ()->td, req, on_done, a->page->page);
    }
}

static void
pin_chosen (gboolean ok, gpointer data)
{
  ChatAction *a = data;

  if (ok)
    vg_lock_set_locked (vg_app ()->lock, a->chat, TRUE);
}

static void
unlock_checked (gboolean ok, gpointer data)
{
  ChatAction *a = data;

  if (ok)
    vg_lock_set_locked (vg_app ()->lock, a->chat, FALSE);
}

static ChatAction *
action_copy (ChatAction *a)
{
  return g_memdup2 (a, sizeof *a);
}

static void
act_lock (gpointer data)
{
  ChatAction *a = data;
  VgLock *lock = vg_app ()->lock;

  if (vg_lock_is_locked (lock, a->chat) && vg_lock_has_pin (lock))
    vg_ui_push (a->page->page, vg_lock_page_new (TRUE, _("Unlock chat"), unlock_checked, action_copy (a), g_free));
  else if (vg_lock_has_pin (lock))
    vg_lock_set_locked (lock, a->chat, TRUE);
  else
    vg_ui_push (a->page->page, vg_lock_page_new (FALSE, _("Choose a PIN"), pin_chosen, action_copy (a), g_free));
}

static void
chat_menu (Page *p, VgChat *chat, GtkWidget *anchor)
{
  VibeosMenu *menu = vibeos_menu_new ();
  ChatAction *a = chat_action (p, chat);
  const VgPosition *pos = vg_chat_get_position (chat, p->shown);
  gboolean archived = vg_chat_get_position (chat, VG_LIST_ARCHIVE) != NULL;
  gboolean locked = vg_lock_is_locked (vg_app ()->lock, chat->id) && vg_lock_has_pin (vg_app ()->lock);

  vibeos_menu_append (menu, pos && pos->pinned ? _("Unpin") : _("Pin"), act_pin, a);
  vibeos_menu_append (menu, vg_chat_is_muted (chat) ? _("Unmute") : _("Mute"), act_mute, a);
  vibeos_menu_append (menu, archived ? _("Unarchive") : _("Archive"), act_archive, a);
  vibeos_menu_append (menu, chat->unread_count > 0 || chat->marked_unread ? _("Mark as read") : _("Mark as unread"),
                      act_read, a);
  vibeos_menu_append (menu, locked ? _("Unlock chat") : _("Lock chat"), act_lock, a);
  vibeos_menu_present (menu, anchor);
}

static void
on_long_press (GtkGestureLongPress *gesture, double x, double y, Pane *pane)
{
  Page *p = pane->p;
  GtkWidget *picked = gtk_widget_pick (pane->view, x, y, GTK_PICK_DEFAULT);
  GtkWidget *row = picked ? gtk_widget_get_ancestor (picked, VG_TYPE_CHAT_ROW) : NULL;
  VgChat *chat = row ? vg_chat_row_get_chat (VG_CHAT_ROW (row)) : NULL;

  if (!chat)
    return;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  if (!chat->id)
    archive_menu (p, row);
  else
    chat_menu (p, chat, row);
}

/* ---- a row's swipe (A1 §4: DialogsActivity's SwipeController, DialogCell's drawing) ---- */

#define SWIPE_ESCAPE 1200.0     /* px/s: ItemTouchHelper's escape velocity (3500 device px) */

/* the setting, as Telegram reads it (SharedConfig.getChatSwipeAction): unset, Change Folder with folders, else
 * Archive; Change Folder without folders is Archive */
static int
swipe_setting (void)
{
  static const char *const names[] = { "pin", "read", "archive", "mute", "delete", "folders" };
  g_autofree char *value = vg_app ()->settings ? g_settings_get_string (vg_app ()->settings, "chat-swipe-action")
                                               : g_strdup ("default");
  GArray *folders = vg_store_get_folders (vg_app ()->store);
  gboolean has_folders = folders && folders->len > 0;

  for (int i = 0; i < (int) G_N_ELEMENTS (names); i++)
    if (g_str_equal (value, names[i]))
      return i == SWIPE_FOLDERS && !has_folders ? SWIPE_ARCHIVE : i;
  return has_folders ? SWIPE_FOLDERS : SWIPE_ARCHIVE;
}

/* what a row's swipe does on this page now, or SWIPE_NONE when the list swipes between folders instead (Change
 * Folder; Archive on a folder of the user's) */
static int
row_swipe_action (Page *p)
{
  int action;

  if (p->list == VG_LIST_ARCHIVE)
    return SWIPE_UNARCHIVE;
  if (p->list != VG_LIST_MAIN)
    return SWIPE_NONE;
  action = swipe_setting ();
  if (action == SWIPE_FOLDERS || (action == SWIPE_ARCHIVE && p->shown != VG_LIST_MAIN))
    return SWIPE_NONE;
  return action;
}

static VgChat *
swipe_chat (Page *p)
{
  if (p->row_action == SWIPE_HIDE_ARCHIVE)
    return p->archive;
  return p->swipe_chat ? vg_store_get_chat (vg_app ()->store, p->swipe_chat) : NULL;
}

static void
swipe_look (Page *p, VgChat *chat, VgChatRowSwipe *look)
{
  const VgPosition *pos = vg_chat_get_position (chat, p->shown);

  look->back = VG_TG_CHATS_ARCHIVE_BACKGROUND;
  look->reveal = VG_TG_CHATS_ARCHIVE_PIN_BACKGROUND;
  switch (p->row_action)
    {
    case SWIPE_PIN:
      look->icon = pos && pos->pinned ? "swipe_unpin" : "swipe_pin";
      look->label = pos && pos->pinned ? _("Unpin") : _("Pin");
      break;
    case SWIPE_READ:
      look->icon = chat->unread_count > 0 || chat->marked_unread ? "swipe_read" : "swipe_unread";
      look->label = chat->unread_count > 0 || chat->marked_unread ? _("Read") : _("Unread");
      break;
    case SWIPE_MUTE:
      look->icon = vg_chat_is_muted (chat) ? "swipe_unmute" : "swipe_mute";
      look->label = vg_chat_is_muted (chat) ? _("Unmute") : _("Mute");
      break;
    case SWIPE_DELETE:
      look->icon = "swipe_delete";
      look->label = _("Delete");
      look->back = VG_TG_DIALOG_SWIPE_REMOVE;
      break;
    case SWIPE_UNARCHIVE:
      look->icon = "chats_unarchive";
      look->label = _("Unarchive");
      look->back = VG_TG_CHATS_ARCHIVE_PIN_BACKGROUND;
      look->reveal = VG_TG_CHATS_ARCHIVE_BACKGROUND;
      break;
    case SWIPE_HIDE_ARCHIVE:
      /* the archive's own row (DialogCell 3922-3933): Hide while pinned, Pin once pulled out of hiding */
      if (archive_hidden_setting ())
        {
          look->icon = "chats_unhide";
          look->label = _("Pin");
          look->back = VG_TG_CHATS_ARCHIVE_PIN_BACKGROUND;
          look->reveal = VG_TG_CHATS_ARCHIVE_BACKGROUND;
        }
      else
        {
          look->icon = "chats_hide";
          look->label = _("Hide");
        }
      break;
    default:
      look->icon = "chats_archive";
      look->label = _("Archive");
      break;
    }
}

static gboolean
row_swipe_begin (Page *p, double x, double y, double root_x, double root_w)
{
  GtkWidget *picked = gtk_widget_pick (p->pager, x, y, GTK_PICK_DEFAULT);
  GtkWidget *row = picked ? gtk_widget_get_ancestor (picked, VG_TYPE_CHAT_ROW) : NULL;
  VgChat *chat = row ? vg_chat_row_get_chat (VG_CHAT_ROW (row)) : NULL;
  int action = row_swipe_action (p);

  /* the archive's row hides or pins (as swipes go on the main list); not Saved Messages or Telegram's notifications
   * to archive */
  if (!chat)
    return FALSE;
  if (!chat->id)
    {
      if (p->list != VG_LIST_MAIN || p->shown != VG_LIST_MAIN)
        return FALSE;
      action = SWIPE_HIDE_ARCHIVE;
    }
  if (action == SWIPE_ARCHIVE && (chat->id == vg_store_get_my_id (vg_app ()->store) || chat->id == 777000))
    return FALSE;
  /* one row and no pages: the swipe's slop and edges only */
  if (!vg_swipe_begin (&p->swipe, root_x, root_w, gtk_widget_get_width (p->pager), 0, 2))
    return FALSE;
  g_set_weak_pointer (&p->swipe_row, row);
  p->row_action = action;
  p->swipe_chat = chat->id;
  return TRUE;
}

static void
row_swipe_update (Page *p, GtkGesture *gesture, VgSwipePhase was, VgSwipePhase phase, double dx)
{
  VgChat *chat = swipe_chat (p);
  VgChatRowSwipe look;

  /* along the list, or to the right (a row swipes to the left only; the right is the page's way back) */
  if (phase == VG_SWIPE_ALONG || !chat || (phase == VG_SWIPE_ACROSS && was != VG_SWIPE_ACROSS && dx > 0))
    {
      if (gesture)
        gtk_gesture_set_state (gesture, GTK_EVENT_SEQUENCE_DENIED);
      vg_swipe_cancel (&p->swipe);
      row_swipe_cancel (p);
      return;
    }
  if (phase != VG_SWIPE_ACROSS)
    return;
  if (was != VG_SWIPE_ACROSS && gesture)
    gtk_gesture_set_state (gesture, GTK_EVENT_SEQUENCE_CLAIMED);
  swipe_look (p, chat, &look);
  /* to the left only */
  vg_chat_row_set_swipe (VG_CHAT_ROW (p->swipe_row), MIN (0, dx), &look);
}

typedef struct {
  GWeakRef page;
  gint64   chat;
  int      action;
} SwipeDone;

static void
undo_archive (gpointer data)
{
  SwipeDone *d = data;
  JsonObject *req = vg_req ("addChatToList");

  json_object_set_int_member (req, "chat_id", d->chat);
  json_object_set_object_member (req, "chat_list", list_json (VG_LIST_MAIN));
  vg_td_send (vg_app ()->td, req, NULL, NULL);
}

static void
delete_confirmed (gpointer data)
{
  SwipeDone *d = data;
  VgChat *chat = vg_store_get_chat (vg_app ()->store, d->chat);
  JsonObject *req;

  if (!chat)
    return;
  /* a group or a channel the user is in: left; then its history gone from the list, as Telegram's Delete chat */
  if (chat->kind == VG_CHAT_SUPERGROUP || chat->kind == VG_CHAT_CHANNEL || chat->kind == VG_CHAT_GROUP)
    {
      req = vg_req ("leaveChat");
      json_object_set_int_member (req, "chat_id", d->chat);
      vg_td_send (vg_app ()->td, req, NULL, NULL);
    }
  if (chat->kind != VG_CHAT_SUPERGROUP && chat->kind != VG_CHAT_CHANNEL)
    {
      req = vg_req ("deleteChatHistory");
      json_object_set_int_member (req, "chat_id", d->chat);
      json_object_set_boolean_member (req, "remove_from_chat_list", TRUE);
      json_object_set_boolean_member (req, "revoke", FALSE);
      vg_td_send (vg_app ()->td, req, NULL, NULL);
    }
}

/* a row gone out whose chat did not leave the list (the request failed): back in place */
static gboolean
unswipe_later (gpointer data)
{
  if (gtk_widget_get_parent (data) && vg_chat_row_get_swipe (data) < 0)
    vg_chat_row_settle_swipe (data, 0, NULL, NULL);
  return G_SOURCE_REMOVE;
}

/* the row back in place or gone out: what the swipe does */
static void
on_row_settled (VgChatRow *row, gpointer data)
{
  SwipeDone *d = data;
  g_autoptr (GtkWidget) page = g_weak_ref_get (&d->page);
  Page *p = page ? page_of (page) : NULL;
  VgChat *chat = vg_store_get_chat (vg_app ()->store, d->chat);
  ChatAction *a;

  if (p && d->action == SWIPE_HIDE_ARCHIVE)
    {
      toggle_archive_hidden (p);
      goto out;
    }
  if (!p || !chat)
    goto out;
  a = chat_action (p, chat);
  switch (d->action)
    {
    case SWIPE_PIN:
      act_pin (a);
      break;
    case SWIPE_READ:
      act_read (a);
      break;
    case SWIPE_MUTE:
      act_mute (a);
      break;
    case SWIPE_DELETE:
      {
        SwipeDone *copy = g_new0 (SwipeDone, 1);

        copy->chat = d->chat;
        copy->action = d->action;
        g_object_set_data_full (G_OBJECT (p->page), "vg-swipe-delete", copy, (GDestroyNotify) g_free);
        vg_ui_confirm (p->page, _("Delete chat"),
                       chat->kind == VG_CHAT_CHANNEL ? _("Are you sure you want to leave this channel?")
                       : chat->kind == VG_CHAT_SUPERGROUP || chat->kind == VG_CHAT_GROUP
                         ? _("Are you sure you want to leave and delete this group?")
                         : _("Are you sure you want to delete this chat?"),
                       _("Delete"), delete_confirmed, copy);
      }
      break;
    case SWIPE_ARCHIVE:
      act_archive (a);
      {
        GtkRoot *root = gtk_widget_get_root (p->page);
        GtkWidget *snackbar = root ? g_object_get_data (G_OBJECT (root), "vg-snackbar") : NULL;
        SwipeDone *undo = g_new0 (SwipeDone, 1);

        undo->chat = d->chat;
        g_object_set_data_full (G_OBJECT (p->page), "vg-swipe-undo", undo, g_free);
        /* UndoView ACTION_ARCHIVE: 5 s, with Undo */
        if (snackbar)
          vibeos_snackbar_show (VIBEOS_SNACKBAR (snackbar), _("Chat archived."), _("Undo"), undo_archive, undo, 5000);
      }
      break;
    case SWIPE_UNARCHIVE:
      act_archive (a);
      break;
    default:
      break;
    }
  if ((d->action == SWIPE_ARCHIVE || d->action == SWIPE_UNARCHIVE) && vg_chat_row_get_swipe (row) < 0)
    g_timeout_add_full (G_PRIORITY_DEFAULT, 2000, unswipe_later, g_object_ref (row), g_object_unref);
out:
  g_weak_ref_clear (&d->page);
  g_free (d);
}

static void
row_swipe_end (Page *p, double dx, float vx, float vy)
{
  GtkWidget *row = p->swipe_row;
  double width;
  gboolean swiped, out;
  SwipeDone *d;

  g_clear_weak_pointer (&p->swipe_row);
  if (!row || p->swipe.phase != VG_SWIPE_ACROSS)
    {
      vg_swipe_cancel (&p->swipe);
      if (row)
        vg_chat_row_settle_swipe (VG_CHAT_ROW (row), 0, NULL, NULL);
      return;
    }
  vg_swipe_cancel (&p->swipe);
  width = gtk_widget_get_width (row);
  /* past 0.45 of the width, or flung left */
  swiped = vg_chat_row_is_swiped_past (VG_CHAT_ROW (row)) || (vx <= -SWIPE_ESCAPE && fabs (vx) > fabs (vy) && dx < 0);
  if (!swiped)
    {
      vg_chat_row_settle_swipe (VG_CHAT_ROW (row), 0, NULL, NULL);
      return;
    }
  d = g_new0 (SwipeDone, 1);
  g_weak_ref_init (&d->page, p->page);
  d->chat = p->swipe_chat;
  d->action = p->row_action;
  /* Archive and Unarchive take the row away; the others are "swipe back": it comes back, then they act */
  out = p->row_action == SWIPE_ARCHIVE || p->row_action == SWIPE_UNARCHIVE;
  vg_chat_row_settle_swipe (VG_CHAT_ROW (row), out ? -width : 0, on_row_settled, d);
}

static void
row_swipe_cancel (Page *p)
{
  GtkWidget *row = p->swipe_row;

  g_clear_weak_pointer (&p->swipe_row);
  vg_swipe_cancel (&p->swipe);
  if (row)
    vg_chat_row_settle_swipe (VG_CHAT_ROW (row), 0, NULL, NULL);
}

/* ---- the folders ---- */

/* the tabs' counters (FilterTabsView: the folder's unread chats, not muted; All Chats: the main count, messages in
 * chats not muted) */
static void
update_counters (Page *p)
{
  GArray *folders = vg_store_get_folders (vg_app ()->store);
  VgTgFilterTabs *tabs = VG_TG_FILTER_TABS (p->tabs);

  if (!vg_tg_filter_tabs_get_count (tabs))
    return;
  vg_tg_filter_tabs_set_counter (tabs, vg_store_get_main_position (vg_app ()->store),
                                 vg_store_get_unread (vg_app ()->store, VG_LIST_MAIN, FALSE, TRUE));
  for (guint i = 0; i < folders->len && tab_of_folder (i) < (int) vg_tg_filter_tabs_get_count (tabs); i++)
    vg_tg_filter_tabs_set_counter (tabs, tab_of_folder (i),
                                   vg_store_get_unread (vg_app ()->store, g_array_index (folders, VgFolder, i).id,
                                                        TRUE, TRUE));
}

/* the selected tab tapped again: the list to its top (DialogsActivity's scrollToTop) */
static void
scroll_to_top (Page *p)
{
  if (p->scroll)
    spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (p->scroll), 0);
}

static void
on_tab (GtkWidget *tabs, int index, gpointer data)
{
  show_tab (data, index);
}

static void
update_tabs (Page *p)
{
  GArray *folders = vg_store_get_folders (vg_app ()->store);
  int main = vg_store_get_main_position (vg_app ()->store), selected = main;
  gboolean found = p->shown == VG_LIST_MAIN;

  vg_tg_filter_tabs_clear (VG_TG_FILTER_TABS (p->tabs));
  if (gtk_widget_get_visible (p->tabs) != (folders->len > 0))
    {
      gtk_widget_set_visible (p->tabs, folders->len > 0);
      update_top_room (p);
    }
  if (!folders->len)
    {
      show_list (p, VG_LIST_MAIN);
      return;
    }
  for (guint i = 0; i <= folders->len; i++)
    {
      VgFolder *folder = i < folders->len ? &g_array_index (folders, VgFolder, i) : NULL;

      if ((int) i == main)
        vg_tg_filter_tabs_append (VG_TG_FILTER_TABS (p->tabs), _("All Chats"), _("All"));
      if (!folder)
        break;
      vg_tg_filter_tabs_append (VG_TG_FILTER_TABS (p->tabs), folder->name, NULL);
      if (folder->id == p->shown)
        {
          selected = tab_of_folder (i);
          found = TRUE;
        }
    }
  update_counters (p);
  /* the folder shown kept, at its tab now; the panes beside it made again when a swipe shows them */
  if (p->pane)
    {
      Pane *pane = p->pane;

      /* the folder shown is gone: All Chats */
      if (!found)
        pane = NULL;
      if (p->settle)
        vibeos_anim_stop (p->settle);
      vg_swipe_cancel (&p->swipe);
      g_clear_pointer (&p->left, pane_free);
      g_clear_pointer (&p->right, pane_free);
      if (pane)
        set_current (p, selected, pane);
      else
        show_tab (p, main);
    }
  else
    vg_tg_filter_tabs_set_selected (VG_TG_FILTER_TABS (p->tabs), selected, FALSE);
}

/* ---- search ---- */

static void
search_clear (Page *p)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (p->search_box)))
    gtk_box_remove (GTK_BOX (p->search_box), child);
}

static void
on_result_pressed (GtkGestureClick *gesture, int n, double x, double y, Page *p)
{
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  VgChat *chat = vg_chat_row_get_chat (VG_CHAT_ROW (row));
  gint64 *id = g_object_get_data (G_OBJECT (row), "vg-message");
  gint64 message = id ? *id : 0;

  if (!chat)
    return;
  vibeos_search_view_close (VIBEOS_SEARCH_VIEW (p->search));
  vg_window_open_chat (p->page, chat->id, message, NULL);
}

static GtkWidget *
result_row (Page *p, VgChat *chat, VgMessage *message)
{
  GtkWidget *row = vg_chat_row_new ();
  GtkGesture *click = gtk_gesture_click_new ();

  if (message)
    {
      vg_chat_row_bind_message (VG_CHAT_ROW (row), chat, message);
      g_object_set_data_full (G_OBJECT (row), "vg-message", g_memdup2 (&message->id, sizeof message->id), g_free);
    }
  else
    vg_chat_row_bind (VG_CHAT_ROW (row), chat, VG_LIST_MAIN);
  g_signal_connect (click, "released", G_CALLBACK (on_result_pressed), p);
  gtk_widget_add_controller (row, GTK_EVENT_CONTROLLER (click));
  gtk_widget_set_cursor_from_name (row, "pointer");
  return row;
}

static GtkWidget *
section_label (const char *text)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_widget_add_css_class (label, "vg-search-section");
  return label;
}

static void
on_found_chats (VgEvent *answer, gpointer owner)
{
  Page *p = page_of (owner);

  if (!p || !p->search || GPOINTER_TO_UINT (g_object_get_data (owner, "vg-search-seq")) != p->search_seq)
    return;
  if (!answer->ids || !answer->ids->len)
    return;
  {
    GtkWidget *label = section_label (_("Chats"));

    gtk_box_prepend (GTK_BOX (p->search_box), label);
    for (guint i = 0; i < answer->ids->len; i++)
      {
        VgChat *chat = vg_store_get_chat (vg_app ()->store, g_array_index (answer->ids, gint64, i));

        if (chat)
          {
            GtkWidget *row = result_row (p, chat, NULL);

            gtk_box_insert_child_after (GTK_BOX (p->search_box), row, label);
            label = row;
          }
      }
  }
}

static void
on_found_messages (VgEvent *answer, gpointer owner)
{
  Page *p = page_of (owner);

  if (!p || !p->search || GPOINTER_TO_UINT (g_object_get_data (owner, "vg-search-seq")) != p->search_seq)
    return;
  if (!answer->messages || !answer->messages->len)
    return;
  gtk_box_append (GTK_BOX (p->search_box), section_label (_("Messages")));
  for (guint i = 0; i < answer->messages->len; i++)
    {
      VgMessage *m = answer->messages->pdata[i];
      VgChat *chat = vg_store_get_chat (vg_app ()->store, m->chat_id);

      if (chat && !(vg_lock_is_locked (vg_app ()->lock, chat->id) && vg_lock_has_pin (vg_app ()->lock)))
        gtk_box_append (GTK_BOX (p->search_box), result_row (p, chat, m));
    }
}

static gboolean
search_messages (gpointer data)
{
  Page *p = data;
  const char *text = vibeos_search_view_get_text (VIBEOS_SEARCH_VIEW (p->search));
  JsonObject *req = vg_req ("searchMessages");

  p->search_messages_id = 0;
  json_object_set_string_member (req, "query", text);
  json_object_set_string_member (req, "offset", "");
  json_object_set_int_member (req, "limit", 30);
  vg_td_send (vg_app ()->td, req, on_found_messages, p->page);
  return G_SOURCE_REMOVE;
}

static gboolean
search_chats (gpointer data)
{
  Page *p = data;
  const char *text = vibeos_search_view_get_text (VIBEOS_SEARCH_VIEW (p->search));
  JsonObject *req = vg_req ("searchChats");

  p->search_chats_id = 0;
  json_object_set_string_member (req, "query", text);
  json_object_set_int_member (req, "limit", 20);
  vg_td_send (vg_app ()->td, req, on_found_chats, p->page);
  return G_SOURCE_REMOVE;
}

static void
on_search_changed (GtkWidget *view, const char *text, Page *p)
{
  g_clear_handle_id (&p->search_chats_id, g_source_remove);
  g_clear_handle_id (&p->search_messages_id, g_source_remove);
  p->search_seq++;
  g_object_set_data (G_OBJECT (p->page), "vg-search-seq", GUINT_TO_POINTER (p->search_seq));
  search_clear (p);
  if (!text || !*text)
    return;
  p->search_chats_id = g_timeout_add (150, search_chats, p);
  p->search_messages_id = g_timeout_add (600, search_messages, p);
}

static void
on_search_closed (GtkWidget *view, Page *p)
{
  g_clear_handle_id (&p->search_chats_id, g_source_remove);
  g_clear_handle_id (&p->search_messages_id, g_source_remove);
  p->search_seq++;
  g_object_set_data (G_OBJECT (p->page), "vg-search-seq", GUINT_TO_POINTER (p->search_seq));
  g_clear_object (&p->search);
  if (p->fab)
    vg_tg_fab_set_shown (VG_TG_FAB (p->fab), TRUE, TRUE);
}

static void
on_search (GtkWidget *button, Page *p)
{
  GtkWidget *scroll = spongy_scroll_view_new ();

  if (p->search)
    return;
  p->search = g_object_ref_sink (vibeos_search_view_new (_("Search chats and messages")));
  p->search_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (p->search_box, "vg-search-results");
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), p->search_box);
  vibeos_search_view_set_content (VIBEOS_SEARCH_VIEW (p->search), scroll);
  g_signal_connect (p->search, "search-changed", G_CALLBACK (on_search_changed), p);
  g_signal_connect (p->search, "search-activated", G_CALLBACK (on_search_changed), p);
  g_signal_connect (p->search, "closed", G_CALLBACK (on_search_closed), p);
  /* the button is hidden while searching */
  if (p->fab)
    vg_tg_fab_set_shown (VG_TG_FAB (p->fab), FALSE, TRUE);
  vibeos_search_view_open (VIBEOS_SEARCH_VIEW (p->search), p->page);
}

static void
on_search_field (GtkWidget *field, Page *p)
{
  on_search (field, p);
}

gboolean
vg_chat_list_page_back (GtkWidget *page)
{
  Page *p = g_object_get_data (G_OBJECT (page), "vg-chat-list-page");

  if (!p || !p->search)
    return FALSE;
  vibeos_search_view_close (VIBEOS_SEARCH_VIEW (p->search));
  return TRUE;
}

/* ---- the header ---- */

#define VG_TYPE_LIST_HEADER (vg_list_header_get_type ())
G_DECLARE_FINAL_TYPE (VgListHeader, vg_list_header, VG, LIST_HEADER, GtkWidget)

struct _VgListHeader {
  GtkWidget parent_instance;
  Page     *p;
};

G_DEFINE_FINAL_TYPE (VgListHeader, vg_list_header, GTK_TYPE_WIDGET)

/* the search field's alpha: gone over the first 48 dp the list scrolls (checkUi_searchFieldVisibility) */
static double
search_alpha (Page *p)
{
  return 1 - CLAMP (-p->scroll_y / SEARCH_H, 0, 1);
}

/* where the folder tabs are: under the search field, 4 dp up into it while it shows (updateContextViewPosition) */
static double
tabs_top (Page *p)
{
  return BAR_H + SEARCH_H + p->scroll_y - 4 * search_alpha (p);
}

/* the header's fill reaches this far down: the bar and the search field's room, less the scroll */
static double
fill_bottom (Page *p)
{
  return BAR_H + SEARCH_H + p->scroll_y;
}

static int
tabs_height (Page *p)
{
  int h = 0;

  if (gtk_widget_get_visible (p->tabs))
    gtk_widget_measure (p->tabs, GTK_ORIENTATION_VERTICAL, -1, NULL, &h, NULL, NULL);
  return h;
}

static void
vg_list_header_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                        int *minimum_baseline, int *natural_baseline)
{
  Page *p = VG_LIST_HEADER (widget)->p;

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    gtk_widget_measure (p->bar, orientation, -1, minimum, natural, NULL, NULL);
  else
    *minimum = *natural = (int) ceil (MAX (BAR_H + SEARCH_H + VG_TG_HEADER_SHADOW,
                                           gtk_widget_get_visible (p->tabs) ? BAR_H + SEARCH_H - 4 + tabs_height (p)
                                                                            : 0));
}

static void
put (GtkWidget *child, double x, double y, int w, int h)
{
  gtk_widget_allocate (child, w, h, -1, gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, y)));
}

static void
vg_list_header_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  Page *p = VG_LIST_HEADER (widget)->p;
  double a = search_alpha (p);

  put (p->bar, 0, 0, width, (int) BAR_H);
  /* the field 7 dp from the sides, its top 2 dp up into the bar (createFrame (MATCH_PARENT, 48, TOP, 7, -2, 7, 0)),
   * moved with the list */
  gtk_widget_set_child_visible (p->search_field, a > 0);
  gtk_widget_set_opacity (p->search_field, a);
  put (p->search_field, 7, BAR_H - 2 + p->scroll_y, MAX (0, width - 14), VG_TG_SEARCH_FIELD_HEIGHT);
  /* createFrame (MATCH_PARENT, WRAP_CONTENT, TOP, 4, 0, 4, 0) */
  if (gtk_widget_get_visible (p->tabs))
    put (p->tabs, 4, tabs_top (p), MAX (0, width - 8), tabs_height (p));
  put (p->shadow, 0, fill_bottom (p), width, VG_TG_HEADER_SHADOW);
}

static void
vg_list_header_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  Page *p = VG_LIST_HEADER (widget)->p;
  GdkRGBA fill = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE);

  /* DialogsActivity's drawBlurRect with actionBarDefaultPaint: windowBackgroundWhite, under the bar and the field */
  gtk_snapshot_append_color (snapshot, &fill, &GRAPHENE_RECT_INIT (0, 0, gtk_widget_get_width (widget),
                                                                   fill_bottom (p)));
  /* in Telegram's order: the tabs, the bar, the field over it as it goes up, the shadow */
  if (gtk_widget_get_visible (p->tabs))
    gtk_widget_snapshot_child (widget, p->tabs, snapshot);
  gtk_widget_snapshot_child (widget, p->bar, snapshot);
  gtk_widget_snapshot_child (widget, p->search_field, snapshot);
  gtk_widget_snapshot_child (widget, p->shadow, snapshot);
}

/* only what shows takes touches: below it, the list's rows */
static gboolean
vg_list_header_contains (GtkWidget *widget, double x, double y)
{
  Page *p = VG_LIST_HEADER (widget)->p;
  double bottom = fill_bottom (p);

  if (gtk_widget_get_visible (p->tabs))
    bottom = MAX (bottom, tabs_top (p) + tabs_height (p));
  return y >= 0 && y < bottom && x >= 0 && x < gtk_widget_get_width (widget);
}

static void
vg_list_header_dispose (GObject *object)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (vg_list_header_parent_class)->dispose (object);
}

static void
vg_list_header_class_init (VgListHeaderClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_list_header_dispose;
  widget_class->measure = vg_list_header_measure;
  widget_class->size_allocate = vg_list_header_size_allocate;
  widget_class->snapshot = vg_list_header_snapshot;
  widget_class->contains = vg_list_header_contains;
  gtk_widget_class_set_css_name (widget_class, "vg-list-header");
}

static void
vg_list_header_init (VgListHeader *self)
{
  gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_START);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (gtk_widget_queue_draw), self,
                           G_CONNECT_SWAPPED);
}

static void
on_shadow (VgTgAnim *anim, double value, gpointer data)
{
  Page *p = data;

  /* DialogsActivity draws it at half its alpha */
  vg_tg_header_shadow_set_alpha (p->shadow, value / 2);
}

/* the header after the shown list's scroll (DialogsActivity's dispatchDraw and onScrolled) */
static void
header_follow (Page *p)
{
  GtkAdjustment *adjustment;
  double value, scroll_y;
  gboolean shadow, gone;

  if (!p->header || !p->scroll)
    return;
  adjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (p->scroll));
  value = MAX (0, gtk_adjustment_get_value (adjustment));
  scroll_y = -MIN (value, SEARCH_H);
  if (scroll_y != p->scroll_y)
    {
      p->scroll_y = scroll_y;
      gtk_widget_queue_allocate (p->header);
      gtk_widget_queue_draw (p->header);
    }
  /* the bar's search icon once the field has gone (alpha <= 0.01) */
  gone = search_alpha (p) <= 0.01;
  vg_tg_action_bar_set_item_shown (VG_TG_ACTION_BAR (p->bar), p->search_item, gone, TRUE);
  shadow = value > SHADOW_AFTER;
  if (shadow != p->shadow_on)
    {
      p->shadow_on = shadow;
      vg_tg_anim_start (p->shadow_anim, vg_tg_anim_get_value (p->shadow_anim), shadow ? 1 : 0, 350, 0,
                        VG_TG_EASE_OUT_QUINT);
    }
}

/* the list's room under the header: again when the folder tabs come or go */
static void
update_top_room (Page *p)
{
  if (p->top_spacer)
    {
      /* held while the splice takes it out (the store's is its only reference) and puts it back */
      g_autoptr (GObject) item = g_object_ref (p->top_item);

      g_list_store_splice (p->top_spacer, 0, 1, (gpointer *) &item, 1);
    }
  gtk_widget_queue_resize (p->header);
}

/* TDLib's connection state in place of the title (LaunchActivity's setTitleOverlayText) */
static void
update_connection (Page *p)
{
  const char *state = vg_store_get_connection (vg_app ()->store);
  const char *text = NULL;

  if (g_str_equal (state, "connectionStateWaitingForNetwork"))
    text = _("Waiting for network...");
  else if (g_str_equal (state, "connectionStateConnectingToProxy"))
    text = _("Connecting to proxy...");
  else if (g_str_equal (state, "connectionStateConnecting"))
    text = _("Connecting...");
  else if (g_str_equal (state, "connectionStateUpdating"))
    text = _("Updating...");
  vg_tg_action_bar_set_overlay (VG_TG_ACTION_BAR (p->bar), text);
}

/* the passcode lock's item: there while a PIN is set; a tap locks the locked chats again */
static void
update_lock (Page *p)
{
  if (p->lock_item)
    vg_tg_action_bar_set_item_shown (VG_TG_ACTION_BAR (p->bar), p->lock_item, vg_lock_has_pin (vg_app ()->lock),
                                     TRUE);
}

static void
on_lock_item (GtkWidget *item, Page *p)
{
  vg_lock_relock (vg_app ()->lock, 0);
  vg_ui_toast (p->page, _("Locked chats are locked again"));
}

/* ---- the menu: Telegram's ⋮ (DialogsActivity.showItemOptions, SPEC A1 §7) ---- */

/* Night Mode / Day Mode: VibeGram's own theme, dark or light (D7: VibeGram's alone, not the system's) */
static void
menu_theme (gpointer data)
{
  g_settings_set_string (vg_app ()->settings, "theme", vg_tg_dark () ? "light" : "dark");
}

static void
on_saved_chat (VgEvent *answer, gpointer owner)
{
  if (!g_str_equal (answer->type, "error"))
    vg_window_open_chat (owner, vg_store_get_my_id (vg_app ()->store), 0, NULL);
}

/* Saved Messages: the user's chat with themself, made first when TDLib has not loaded it */
static void
menu_saved (gpointer data)
{
  Page *p = data;
  gint64 me = vg_store_get_my_id (vg_app ()->store);
  JsonObject *req;

  if (!me)
    return;
  if (vg_store_get_chat (vg_app ()->store, me))
    {
      vg_window_open_chat (p->page, me, 0, NULL);
      return;
    }
  req = vg_req ("createPrivateChat");
  json_object_set_int_member (req, "user_id", me);
  json_object_set_boolean_member (req, "force", FALSE);
  vg_td_send (vg_app ()->td, req, on_saved_chat, p->page);
}

static void
menu_settings (gpointer data)
{
  vg_window_open_settings (((Page *) data)->page);
}

static void
menu_about (gpointer data)
{
  vg_about_present (((Page *) data)->page);
}

static void
menu_contacts (gpointer data)
{
  vg_ui_push (((Page *) data)->page, vg_contacts_page_new (VG_CONTACTS_LIST));
}

static void
menu_new_group (gpointer data)
{
  vg_ui_push (((Page *) data)->page, vg_new_group_page_new ());
}

static void
menu_window_mode (gpointer data)
{
  GtkRoot *root = gtk_widget_get_root (((Page *) data)->page);

  if (GTK_IS_WINDOW (root))
    vg_ui_window_mode_toggle (GTK_WINDOW (root));
}

static void
menu_archive_settings (gpointer data)
{
  vg_ui_push (((Page *) data)->page, vg_archive_settings_new ());
}

static void
menu_archive_help (gpointer data)
{
  vg_archive_help_present (((Page *) data)->page);
}

static gboolean
under_main_tabs (GtkWidget *widget)
{
  for (GtkWidget *w = gtk_widget_get_parent (widget); w; w = gtk_widget_get_parent (w))
    if (g_object_get_data (G_OBJECT (w), "vg-main-tabs"))
      return TRUE;
  return FALSE;
}

/* ---- New Message's button ---- */

/* hidden while the list scrolls down, back as it scrolls up (DialogsActivity 4460-4483: more than 1 px) */
static void
fab_follow (Page *p, double value)
{
  double dy = value - p->fab_y;

  if (!p->fab || p->search)
    return;
  if (p->rehiding)
    {
      p->fab_y = value;
      return;
    }
  if (fabs (dy) <= 1)
    return;
  vg_tg_fab_set_shown (VG_TG_FAB (p->fab), dy < 0 || value <= 0, TRUE);
  p->fab_y = value;
}

static void
on_fab (VgTgFab *fab, Page *p)
{
  vg_ui_push (p->page, vg_contacts_page_new (VG_CONTACTS_NEW_MESSAGE));
}

/* over the bottom tabs it rides 64 dp higher (MAIN_TABS_HEIGHT + MAIN_TABS_MARGIN) */
static void
on_page_map (GtkWidget *page, Page *p)
{
  gtk_widget_set_margin_bottom (p->fab, 14 + (under_main_tabs (page) ? 64 : 0));
}

static void
on_more (GtkWidget *button, Page *p)
{
  VgTgItemOptions *io = vg_tg_item_options_new ();
  GtkRoot *root = gtk_widget_get_root (p->page);
  const char *window_mode = GTK_IS_WINDOW (root) ? vg_ui_window_mode_label (GTK_WINDOW (root)) : NULL;

  /* text and icons in actionBarDefaultTitle, the screen dimmed 0x08 (DialogsActivity 13545-13547) */
  vg_tg_item_options_set_colors (io, VG_TG_ACTION_BAR_DEFAULT_TITLE, VG_TG_ACTION_BAR_DEFAULT_TITLE);
  vg_tg_item_options_set_dim (io, 0x08);
  if (p->list == VG_LIST_ARCHIVE)
    {
      /* the archive's own two (DialogsActivity 13587-13593), and nothing after them */
      vg_tg_item_options_add (io, "msg_customize", _("Archive Settings"), menu_archive_settings, p);
      vg_tg_item_options_add (io, "msg_help", _("How does it work?"), menu_archive_help, p);
      vg_tg_item_options_present (io, button);
      vg_tg_item_options_set_translation_y (io, -64);
      return;
    }
  if (p->list == VG_LIST_MAIN)
    {
      /* Night Mode or Day Mode; Business is always dark, its own theme */
      if (vg_tg_mode () != VG_TG_BUSINESS)
        {
          gboolean dark = vg_tg_dark ();

          vg_tg_item_options_add (io, dark ? "menu_day_mode_24" : "menu_night_mode_24",
                                  dark ? _("Day Mode") : _("Night Mode"), menu_theme, p);
          vg_tg_item_options_add_gap (io);
        }
      /* Contacts, then (with a call list, which VibeGram does not have yet) Calls; a gap; New Group, Saved Messages */
      vg_tg_item_options_add (io, "msg_contacts", _("Contacts"), menu_contacts, p);
      vg_tg_item_options_add_gap (io);
      vg_tg_item_options_add (io, "outline_groups_24", _("New Group"), menu_new_group, p);
      vg_tg_item_options_add (io, "outline_saved_24", _("Saved Messages"), menu_saved, p);
      /* Settings is a bottom tab; the ⋮ has it only where there are no main tabs (Telegram: with the Calls tab) */
      if (!under_main_tabs (p->page))
        vg_tg_item_options_add (io, "msg_settings_old", _("Settings"), menu_settings, p);
    }
  /* VibeOS's own, after Telegram's: the window mode on a tablet, and About (that VibeGram is unofficial, its
   * licence) */
  vg_tg_item_options_add_gap (io);
  if (window_mode)
    vg_tg_item_options_add (io, NULL, window_mode, menu_window_mode, p);
  vg_tg_item_options_add (io, "msg_info", _("About"), menu_about, p);
  vg_tg_item_options_present (io, button);
  /* over its button: the card's top at the bar's (ItemOptions.setTranslationY (-64 dp)) */
  vg_tg_item_options_set_translation_y (io, -64);
}

/* ---- the page ---- */

static void
page_free (gpointer data)
{
  Page *p = data;

  g_clear_weak_pointer (&p->swipe_row);
  g_clear_weak_pointer (&p->archive_widget);
  g_clear_pointer (&p->pull_anim, vg_tg_anim_free);
  g_clear_handle_id (&p->snap_id, g_source_remove);
  g_clear_pointer (&p->snap_anim, vg_tg_anim_free);
  g_clear_handle_id (&p->search_chats_id, g_source_remove);
  g_clear_handle_id (&p->search_messages_id, g_source_remove);
  g_clear_pointer (&p->settle, vibeos_anim_free);
  g_clear_pointer (&p->shadow_anim, vg_tg_anim_free);
  g_signal_handlers_disconnect_by_data (vg_app ()->lock, p);
  g_clear_pointer (&p->pane, pane_free);
  g_clear_pointer (&p->left, pane_free);
  g_clear_pointer (&p->right, pane_free);
  if (p->archive_list)
    g_signal_handlers_disconnect_by_data (p->archive_list, p);
  g_signal_handlers_disconnect_by_data (vg_app ()->store, p);
  g_clear_object (&p->archive_row);
  g_clear_object (&p->archive);
  g_clear_object (&p->search);
  g_clear_object (&p->top_spacer);
  g_clear_object (&p->bottom_spacer);
  g_free (p);
}

GtkWidget *
vg_chat_list_page_new (int list)
{
  Page *p = g_new0 (Page, 1);
  GtkGesture *drag = gtk_gesture_drag_new ();
  VgListHeader *header;

  p->list = p->shown = list;
  p->top_spacer = g_list_store_new (G_TYPE_OBJECT);
  p->top_item = g_object_new (G_TYPE_OBJECT, NULL);
  g_list_store_append (p->top_spacer, p->top_item);
  g_object_unref (p->top_item);
  p->bottom_spacer = g_list_store_new (G_TYPE_OBJECT);
  p->bottom_item = g_object_new (G_TYPE_OBJECT, NULL);
  g_list_store_append (p->bottom_spacer, p->bottom_item);
  g_object_unref (p->bottom_item);

  /* the list under the header (an overlay over it) */
  p->page = gtk_overlay_new ();
  gtk_widget_add_css_class (p->page, "vg-page");
  gtk_widget_add_css_class (p->page, "vg-chat-list-page");
  g_object_set_data_full (G_OBJECT (p->page), "vg-chat-list-page", p, page_free);
  p->pager = g_object_new (VG_TYPE_PAGER, NULL);
  VG_PAGER (p->pager)->p = p;
  gtk_widget_set_vexpand (p->pager, TRUE);
  gtk_overlay_set_child (GTK_OVERLAY (p->page), p->pager);

  /* the header: Telegram's ActionBar ("Archived Chats" with a back arrow, or the app's name on the main list), the
   * search field, the folders */
  header = g_object_new (VG_TYPE_LIST_HEADER, NULL);
  header->p = p;
  p->header = GTK_WIDGET (header);
  p->bar = vg_tg_action_bar_new (list == VG_LIST_ARCHIVE ? _("Archived Chats") : _("VibeGram"));
  vg_tg_action_bar_set_main (VG_TG_ACTION_BAR (p->bar), list == VG_LIST_MAIN);
  vg_tg_action_bar_set_back (VG_TG_ACTION_BAR (p->bar), list == VG_LIST_ARCHIVE);
  g_signal_connect_swapped (p->bar, "back", G_CALLBACK (vg_ui_pop), p->page);
  gtk_widget_add_css_class (p->bar, "tg-list-bar");
  /* Telegram's items, left to right: search (once the field has scrolled away), the passcode lock, ⋮ */
  p->search_item = vg_ui_bar_action (p->bar, "outline_header_search", _("Search"));
  g_signal_connect (p->search_item, "clicked", G_CALLBACK (on_search), p);
  vg_tg_action_bar_set_item_shown (VG_TG_ACTION_BAR (p->bar), p->search_item, FALSE, FALSE);
  if (list == VG_LIST_MAIN)
    {
      p->lock_item = vg_ui_bar_action (p->bar, "outline_header_lock_24", _("Lock chats"));
      g_signal_connect (p->lock_item, "clicked", G_CALLBACK (on_lock_item), p);
      vg_tg_action_bar_set_item_shown (VG_TG_ACTION_BAR (p->bar), p->lock_item, FALSE, FALSE);
      g_signal_connect_swapped (vg_app ()->lock, "changed", G_CALLBACK (update_lock), p);
      update_lock (p);
    }
  p->more = vg_ui_bar_action (p->bar, "ic_ab_other", _("More options"));
  g_signal_connect (p->more, "clicked", G_CALLBACK (on_more), p);
  gtk_widget_set_parent (p->bar, p->header);
  p->search_field = vg_tg_search_field_new (_("Search Chats"));
  g_signal_connect (p->search_field, "activate", G_CALLBACK (on_search_field), p);
  gtk_widget_set_parent (p->search_field, p->header);
  p->tabs = vg_tg_filter_tabs_new ();
  g_signal_connect (p->tabs, "selected", G_CALLBACK (on_tab), p);
  g_signal_connect_swapped (p->tabs, "reselected", G_CALLBACK (scroll_to_top), p);
  gtk_widget_set_visible (p->tabs, FALSE);
  gtk_widget_set_parent (p->tabs, p->header);
  p->shadow = vg_tg_header_shadow_new ();
  vg_tg_header_shadow_set_alpha (p->shadow, 0);
  gtk_widget_set_parent (p->shadow, p->header);
  p->shadow_anim = vg_tg_anim_new (p->shadow, on_shadow, p);
  gtk_overlay_add_overlay (GTK_OVERLAY (p->page), p->header);
  if (list == VG_LIST_MAIN)
    {
      g_signal_connect_swapped (vg_app ()->store, "connection-changed", G_CALLBACK (update_connection), p);
      update_connection (p);
    }
  /* the swipe between folders: it sees the touch before the list does, and has it only once it goes across */
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (drag), GTK_PHASE_CAPTURE);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_swipe_begin), p);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_swipe_update), p);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_swipe_end), p);
  g_signal_connect (drag, "cancel", G_CALLBACK (on_swipe_cancel), p);
  gtk_widget_add_controller (p->pager, GTK_EVENT_CONTROLLER (drag));

  p->archive_row = g_list_store_new (VG_TYPE_CHAT);
  p->pull_then = -1;
  p->archive_state = archive_hidden_setting () ? ARCHIVE_HIDDEN : ARCHIVE_PINNED;
  if (list == VG_LIST_MAIN)
    {
      p->archive = g_object_new (VG_TYPE_CHAT, NULL);
      p->archive->kind = VG_CHAT_CHANNEL;
      p->archive_list = vg_store_get_list (vg_app ()->store, VG_LIST_ARCHIVE);
      g_signal_connect (p->archive_list, "items-changed", G_CALLBACK (on_archive_changed), p);
      update_archive (p);
      g_signal_connect_swapped (vg_app ()->store, "folders-changed", G_CALLBACK (update_tabs), p);
      g_signal_connect_swapped (vg_app ()->store, "unread-changed", G_CALLBACK (update_counters), p);
      update_tabs (p);
    }
  if (list == VG_LIST_MAIN)
    {
      /* New Message: filled_fab_compose_32 at its own size (DialogsActivity 4670-4690, 8905-8911) */
      p->fab = vg_tg_fab_new ("filled_fab_compose_32", NULL, 32, _("New Message"));
      gtk_widget_set_margin_end (p->fab, 20);
      gtk_widget_set_margin_bottom (p->fab, 14);
      g_signal_connect (p->fab, "clicked", G_CALLBACK (on_fab), p);
      gtk_overlay_add_overlay (GTK_OVERLAY (p->page), p->fab);
      g_signal_connect (p->page, "map", G_CALLBACK (on_page_map), p);
    }
  if (!p->pane)
    show_list (p, list);
  return p->page;
}

GtkWidget *
vg_chat_list_page_get_scroller (GtkWidget *page)
{
  return page_of (page)->scroll;
}

gboolean
vg_chat_list_page_get_swipe (GtkWidget *page, VgListSwipe *state)
{
  Page *p = page_of (page);

  memset (state, 0, sizeof *state);
  if (!p)
    return FALSE;
  state->tab = p->tab;
  state->list = p->shown;
  state->shift = p->shift;
  state->left = p->left ? p->left->list : G_MININT;
  state->right = p->right ? p->right->list : G_MININT;
  state->settling = p->settle && vibeos_anim_is_running (p->settle);
  state->rows = chat_rows (p, G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (p->view))));
  state->line = vg_tg_filter_tabs_get_pill (VG_TG_FILTER_TABS (p->tabs), &state->line_width);
  return TRUE;
}

/* a finger on the pager from (x, y), `dx` across and `dy` along in `steps` moves over `ms`, then lifted (with
 * `lift` FALSE: held there, for a picture): the pager's drag gesture's handlers called as GTK would, the velocity
 * from the moves' times */
static void
fake_swipe (Page *p, double x, double y, double dx, double dy, int steps, double ms, gboolean lift)
{
  GtkGesture *drag = NULL;
  GListModel *controllers = gtk_widget_observe_controllers (p->pager);
  double t0 = g_get_monotonic_time () / 1000.0;
  GtkWidget *root = GTK_WIDGET (gtk_widget_get_root (p->pager));
  graphene_point_t at;
  float vx = 0, vy = 0;

  for (guint i = 0; i < g_list_model_get_n_items (controllers) && !drag; i++)
    {
      g_autoptr (GObject) c = g_list_model_get_item (controllers, i);

      if (GTK_IS_GESTURE_DRAG (c))
        drag = GTK_GESTURE (c);
    }
  g_object_unref (controllers);
  if (!drag)
    return;
  if (!root || !gtk_widget_compute_point (p->pager, root, &GRAPHENE_POINT_INIT (x, y), &at))
    at.x = x;
  if (p->settle && vibeos_anim_is_running (p->settle))
    vibeos_anim_finish (p->settle);
  if (p->search || !vg_swipe_begin (&p->swipe, at.x, root ? gtk_widget_get_width (root) : 0,
                                    gtk_widget_get_width (p->pager), p->tab,
                                    gtk_widget_get_visible (p->tabs) ? (int) vg_tg_filter_tabs_get_count (VG_TG_FILTER_TABS (p->tabs)) : 1))
    return;
  spongy_velocity_clear (&p->velocity);
  spongy_velocity_add (&p->velocity, t0, x, y);
  for (int i = 1; i <= steps; i++)
    {
      VgSwipePhase was = p->swipe.phase, phase = vg_swipe_update (&p->swipe, dx * i / steps, dy * i / steps);

      spongy_velocity_add (&p->velocity, t0 + ms * i / steps, x + dx * i / steps, y + dy * i / steps);
      if (phase == VG_SWIPE_ALONG)
        {
          vg_swipe_cancel (&p->swipe);
          return;
        }
      if (phase == VG_SWIPE_ACROSS)
        {
          if (was != VG_SWIPE_ACROSS)
            make_neighbours (p);
          set_shift (p, vg_swipe_position (&p->swipe) - p->tab);
        }
    }
  if (!lift)
    return;
  if (p->swipe.phase != VG_SWIPE_ACROSS)
    {
      vg_swipe_cancel (&p->swipe);
      return;
    }
  spongy_velocity_get (&p->velocity, t0 + ms, &vx, &vy);
  settle (p, vg_swipe_end (&p->swipe, vx));
}

/* VIBEGRAM_START's: tab:N, menu, search:TEXT, chatmenu:N (a row's long press), swipe:X:DX:DY:MS[:hold] (a finger
 * from X px of the pager's width, DX across and DY along in MS, then lifted; with hold, kept there), swipeend:V (the
 * finger held, lifted at V px/s) */
void
vg_chat_list_page_start (GtkWidget *page, const char *what)
{
  Page *p = page_of (page);
  g_auto (GStrv) parts = g_strsplit (what, ":", 2);
  const char *arg = parts[1] ? parts[1] : "";

  if (g_str_equal (parts[0], "tab") && atoi (arg) < (int) vg_tg_filter_tabs_get_count (VG_TG_FILTER_TABS (p->tabs)))
    {
      vg_tg_filter_tabs_set_selected (VG_TG_FILTER_TABS (p->tabs), atoi (arg), TRUE);
      on_tab (p->tabs, atoi (arg), p);
    }
  else if (g_str_equal (parts[0], "menu"))
    on_more (p->more, p);
  else if (g_str_equal (parts[0], "search"))
    {
      on_search (NULL, p);
      vibeos_search_view_set_text (VIBEOS_SEARCH_VIEW (p->search), arg);
    }
  else if (g_str_equal (parts[0], "swipe"))
    {
      g_auto (GStrv) a = g_strsplit (arg, ":", 5);

      if (g_strv_length (a) >= 4)
        fake_swipe (p, g_ascii_strtod (a[0], NULL), gtk_widget_get_height (p->pager) / 2.0,
                    g_ascii_strtod (a[1], NULL), g_ascii_strtod (a[2], NULL), 12, g_ascii_strtod (a[3], NULL),
                    !(a[4] && g_str_equal (a[4], "hold")));
    }
  else if (g_str_equal (parts[0], "swipeend") && p->swipe.phase == VG_SWIPE_ACROSS)
    /* the finger held by swipe:…:hold, lifted at `arg` px/s */
    settle (p, vg_swipe_end (&p->swipe, g_ascii_strtod (arg, NULL)));
  else if (g_str_equal (parts[0], "rowswipe"))
    {
      /* rowswipe:N:DX[:hold]: a finger on row N of the chats from the middle, DX across in 12 moves, then lifted
       * (at rest: no fling) or, with hold, kept there */
      g_auto (GStrv) a = g_strsplit (arg, ":", 3);
      double w = gtk_widget_get_width (p->pager), y, dx;
      GtkWidget *root = GTK_WIDGET (gtk_widget_get_root (p->pager));
      int archive_row = has_archive_row (p) && p->archive_state != ARCHIVE_HIDDEN ? 1 : 0;

      if (g_strv_length (a) < 2)
        return;
      y = top_room (p) + (atoi (a[0]) + archive_row) * VG_CHAT_ROW_HEIGHT + VG_CHAT_ROW_HEIGHT / 2.0;
      dx = g_ascii_strtod (a[1], NULL);
      if (row_swipe_action (p) == SWIPE_NONE ||
          !row_swipe_begin (p, w / 2, y, w / 2, root ? gtk_widget_get_width (root) : w))
        return;
      for (int i = 1; i <= 12; i++)
        {
          VgSwipePhase was = p->swipe.phase, phase = vg_swipe_update (&p->swipe, dx * i / 12, 0);

          row_swipe_update (p, NULL, was, phase, dx * i / 12);
          if (!p->swipe_row)
            return;
        }
      if (!(a[2] && g_str_equal (a[2], "hold")))
        row_swipe_end (p, dx, 0, 0);
    }
  else if (g_str_equal (parts[0], "scrollto") && p->scroll)
    {
      /* scrollto:PX: the shown list there, as a finger lifted there leaves it (a snap on its way stopped, as a touch
       * stops it) */
      p->touching = FALSE;
      if (p->snap_anim)
        vg_tg_anim_stop (p->snap_anim);
      gtk_adjustment_set_value (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (p->scroll)),
                                g_ascii_strtod (arg, NULL));
    }
  else if (g_str_equal (parts[0], "rowswipeend"))
    row_swipe_end (p, -1, 0, 0);
  else if (g_str_equal (parts[0], "archivepull") && has_archive_row (p) && p->archive_state == ARCHIVE_HIDDEN)
    {
      /* archivepull:DY:MS[:hold]: a finger down from the list's top, DY dp in 20 moves over MS ms (the pull's slop
       * taken), then lifted or, with hold, kept there */
      g_auto (GStrv) a = g_strsplit (arg, ":", 3);
      double dy = a[0] ? g_ascii_strtod (a[0], NULL) : 0;
      guint ms = a[0] && a[1] ? (guint) atoi (a[1]) : 400;

      p->pull_claimed = TRUE;
      for (int i = 1; i <= 20; i++)
        pull_move (p, dy / 20);
      /* as if it took MS: shown since then */
      if (p->pull_start)
        p->pull_start -= (gint64) ms * 1000;
      pull_move (p, 0);
      if (!(a[1] && a[2] && g_str_equal (a[2], "hold")))
        {
          pull_release (p);
          p->pull_claimed = FALSE;
        }
    }
  else if (g_str_equal (parts[0], "archivepullend") && p->pull_claimed)
    {
      pull_release (p);
      p->pull_claimed = FALSE;
    }
  else if (g_str_equal (parts[0], "archivemenu") && has_archive_row (p) && p->archive_widget)
    archive_menu (p, p->archive_widget);
  else if (g_str_equal (parts[0], "chatmenu"))
    {
      /* row N of the chats: after the room under the header */
      GListModel *model = G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (p->view)));
      g_autoptr (GObject) item = g_list_model_get_item (model, atoi (arg) + 1);

      if (item && VG_IS_CHAT (item) && VG_CHAT (item)->id)
        chat_menu (p, VG_CHAT (item), p->view);
    }
}
