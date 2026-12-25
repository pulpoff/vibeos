/* vg-folders: Chat Folders as Telegram Android 13.4.6 has them (vg-folders.h). FiltersSetupActivity.java:96-310,
 * 640-700, 740-800, 1000-1110; FilterCreateActivity.java:255-445, 880-1060, 1254-1298, 1600-1830;
 * UsersSelectActivity.java:176-330, 449-905, 1015-1072, 1105-1380; EditEmojiTextCell.java:76-300;
 * ProgressButton.java:26-40. */
#include "vg-folders.h"

#include "vg-app.h"
#include "vg-avatar.h"
#include "vg-contact-row.h"
#include "vg-draw.h"
#include "vg-json.h"
#include "vg-td.h"
#include "vg-ui.h"
#include "vg-window.h"
#include "tg/vg-tg-action-bar.h"
#include "tg/vg-tg-cells.h"
#include "tg/vg-tg-fab.h"
#include "tg/vg-tg-icon.h"
#include "tg/vg-tg-item-options.h"
#include "tg/vg-tg-lottie.h"
#include "tg/vg-tg-theme.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

#define MAX_NAME        12      /* FilterCreateActivity.MAX_NAME_LENGTH */
#define MAX_CHATS       100     /* dialogFiltersChatsLimitDefault, until TDLib's option says */
#define SUGGEST_BELOW   10      /* the recommended ones show while there are fewer folders */
#define CREATE_BELOW    20      /* dialogFiltersLimitPremium: Create New Folder shows below it */
#define SHOW_FEW        8       /* a folder's chats: from 8 on, 5 and Show N More Chats */
#define SHOW_FIRST      5
#define FAB_RIGHT       20
#define FAB_BOTTOM      14
#define HINT_IMAGE      90
#define RESPONSE_DISCARD 2

/* MessagesController.DIALOG_FILTER_FLAG_* */
enum {
  F_CONTACTS = 1,
  F_NON_CONTACTS = 2,
  F_GROUPS = 4,
  F_CHANNELS = 8,
  F_BOTS = 16,
  F_EX_MUTED = 32,
  F_EX_READ = 64,
  F_EX_ARCHIVED = 128,
};
#define F_ALL_CHATS (F_CONTACTS | F_NON_CONTACTS | F_GROUPS | F_CHANNELS | F_BOTS)

/* the chat types: the five a folder includes, then the three it leaves out; their avatars vg_contact_draw_type's */
typedef struct {
  const char *type, *member, *name;
  int         flag;
} ChatType;

static const ChatType types[] = {
  { "contacts", "include_contacts", N_("Contacts"), F_CONTACTS },
  { "non_contacts", "include_non_contacts", N_("Non Contacts"), F_NON_CONTACTS },
  { "groups", "include_groups", N_("Groups"), F_GROUPS },
  { "channels", "include_channels", N_("Channels"), F_CHANNELS },
  { "bots", "include_bots", N_("Bots"), F_BOTS },
  { "muted", "exclude_muted", N_("Muted"), F_EX_MUTED },
  { "read", "exclude_read", N_("Read"), F_EX_READ },
  { "archived", "exclude_archived", N_("Archived"), F_EX_ARCHIVED },
};
#define N_INCLUDED 5

static const ChatType *
type_named (const char *type)
{
  for (guint i = 0; i < G_N_ELEMENTS (types); i++)
    if (g_strcmp0 (types[i].type, type) == 0)
      return &types[i];
  return NULL;
}

static gboolean
type_includes (const ChatType *t)
{
  return t - types < N_INCLUDED;
}

/* ---- a chatFolder's parts ---- */

static int
folder_flags (JsonObject *folder)
{
  int flags = 0;

  for (guint i = 0; i < G_N_ELEMENTS (types); i++)
    if (vg_json_bool (folder, types[i].member))
      flags |= types[i].flag;
  return flags;
}

static GArray *
folder_ids (JsonObject *folder, const char *member)
{
  JsonArray *a = vg_json_array (folder, member);
  GArray *ids = g_array_new (FALSE, FALSE, sizeof (gint64));

  for (guint i = 0; a && i < json_array_get_length (a); i++)
    {
      gint64 id = json_node_get_int (json_array_get_element (a, i));

      g_array_append_val (ids, id);
    }
  return ids;
}

static const char *
folder_name (JsonObject *folder)
{
  return vg_json_string (vg_json_object (vg_json_object (folder, "name"), "text"), "text");
}

static gboolean
has_id (GArray *ids, gint64 id)
{
  for (guint i = 0; ids && i < ids->len; i++)
    if (g_array_index (ids, gint64, i) == id)
      return TRUE;
  return FALSE;
}

static void
remove_id (GArray *ids, gint64 id)
{
  for (guint i = 0; i < ids->len; i++)
    if (g_array_index (ids, gint64, i) == id)
      {
        g_array_remove_index (ids, i);
        return;
      }
}

static int
compare_ids (gconstpointer a, gconstpointer b)
{
  gint64 x = *(const gint64 *) a, y = *(const gint64 *) b;

  return x < y ? -1 : x > y;
}

/* the same chats, in any order */
static gboolean
same_ids (GArray *a, GArray *b)
{
  g_autoptr (GArray) x = NULL, y = NULL;

  if (a->len != b->len)
    return FALSE;
  x = g_array_copy (a);
  y = g_array_copy (b);
  g_array_sort (x, compare_ids);
  g_array_sort (y, compare_ids);
  return memcmp (x->data, y->data, x->len * sizeof (gint64)) == 0;
}

/* a chat's name as Telegram's rows show it: the title, Saved Messages for the account's own */
static const char *
chat_name (VgChat *chat)
{
  if (chat->kind == VG_CHAT_PRIVATE && chat->id == vg_store_get_my_id (vg_app ()->store))
    return _("Saved Messages");
  return chat->title ? chat->title : "";
}

static VgTd *
td (void)
{
  return vg_app ()->td;
}

/* the widget holding `key` as its "vg-folders-key" (rows, their buttons) */
static void
set_key (GtkWidget *widget, const char *key)
{
  g_object_set_data_full (G_OBJECT (widget), "vg-folders-key", g_strdup (key), g_free);
}

static GtkWidget *
keyed (GtkWidget *widget, const char *key)
{
  if (gtk_widget_get_mapped (widget) && g_strcmp0 (g_object_get_data (G_OBJECT (widget), "vg-folders-key"), key) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = keyed (child, key);

      if (found)
        return found;
    }
  return NULL;
}

/* what the tests read of a row ("vg-folders-line"), and the lines of a page's rows in order */
static void
set_line (GtkWidget *widget, const char *line)
{
  g_object_set_data_full (G_OBJECT (widget), "vg-folders-line", g_strdup (line), g_free);
}

static void
collect_lines (GtkWidget *widget, GString *out)
{
  const char *line = g_object_get_data (G_OBJECT (widget), "vg-folders-line");

  if (line)
    g_string_append_printf (out, "%s\n", line);
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    collect_lines (child, out);
}

/* ---- the alerts ---- */

typedef void (*Answered) (GtkWidget *owner, int response, gpointer data);

typedef struct {
  Answered       answered;
  GtkWidget     *owner;
  gpointer       data;
  GDestroyNotify destroy;
} Alert;

static void
on_alert_response (VibeosDialog *dialog, int response, gpointer user)
{
  Alert *a = user;

  if (response != VIBEOS_RESPONSE_CANCEL)
    a->answered (a->owner, response, a->data);
  if (a->destroy)
    a->destroy (a->data);
  g_object_unref (a->owner);
  g_free (a);
}

/* AlertDialog: `negative` (its response: Cancel, or Discard that does something), `positive` (in text_RedBold when
 * `red`, as Telegram colours Delete and Remove) */
static void
alert (GtkWidget *owner, const char *title, const char *text, const char *negative, int negative_response,
       const char *positive, gboolean red, Answered answered, gpointer data, GDestroyNotify destroy)
{
  VibeosDialog *dialog = vibeos_dialog_new (title);
  Alert *a = g_new0 (Alert, 1);
  GtkWidget *button;

  a->answered = answered;
  a->owner = g_object_ref (owner);
  a->data = data;
  a->destroy = destroy;
  vibeos_dialog_set_message (dialog, text);
  vibeos_dialog_add_button (dialog, negative, negative_response);
  button = vibeos_dialog_add_button (dialog, positive, VIBEOS_RESPONSE_OK);
  if (red)
    gtk_widget_add_css_class (button, "tg-alert-red");
  g_signal_connect (dialog, "response", G_CALLBACK (on_alert_response), a);
  vibeos_dialog_present (dialog, owner);
}

/* ======== the cells ======== */

/* FiltersSetupActivity's FilterCell, SuggestedFilterCell and TextCell (Create New Folder), FilterCreateActivity's
 * ButtonCell; drawn, with their one button (⋮, Add) as a child */
typedef enum {
  CELL_FILTER,        /* 50 dp: the name 16 sp at 21 (no reorder handle: Telegram's 64 less its 43), ⋮ 6 dp from the end */
  CELL_SUGGESTED,     /* 64 dp: the name 16 sp at (22, 10), the description 13 sp at (22, 35), Add 14 dp from the end */
  CELL_CREATE,        /* 50 dp: poll_add_circle and poll_add_plus at 20, the text 16 sp windowBackgroundWhiteBlueText2
                       * at 64 */
  CELL_BUTTON,        /* 48 dp: the icon 24 at 24, the text 16 sp at 72 (24 without an icon), the last one with an
                       * icon 7 dp further back */
} CellKind;

#define VG_TYPE_FOLDER_CELL (vg_folder_cell_get_type ())
G_DECLARE_FINAL_TYPE (VgFolderCell, vg_folder_cell, VG, FOLDER_CELL, GtkWidget)

struct _VgFolderCell {
  GtkWidget    parent;
  CellKind     kind;
  char        *icon;
  gboolean     red;
  PangoLayout *title, *subtitle;
  GtkWidget   *child;
};

G_DEFINE_FINAL_TYPE (VgFolderCell, vg_folder_cell, GTK_TYPE_WIDGET)

static int
cell_height (CellKind kind)
{
  return kind == CELL_SUGGESTED ? 64 : kind == CELL_BUTTON ? 48 : 50;
}

static void
vg_folder_cell_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                        int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = orientation == GTK_ORIENTATION_VERTICAL ? cell_height (VG_FOLDER_CELL (widget)->kind) : 0;
}

/* the section's row the widget is (its pressable, or itself) */
static GtkWidget *
row_of (GtkWidget *widget)
{
  GtkWidget *parent = gtk_widget_get_parent (widget);

  return parent && VIBEOS_IS_PRESSABLE (parent) ? parent : widget;
}

/* another row under it in its section (needDivider) */
static gboolean
followed (GtkWidget *widget)
{
  for (GtkWidget *next = gtk_widget_get_next_sibling (row_of (widget)); next; next = gtk_widget_get_next_sibling (next))
    if (gtk_widget_get_visible (next))
      return TRUE;
  return FALSE;
}

static gboolean
is_rtl (GtkWidget *widget)
{
  return gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL;
}

/* a box at x, `w` wide, as it lies right to left (LocaleController.isRTL mirrors the cells) */
static double
mx (gboolean rtl, double width, double x, double w)
{
  return rtl ? width - x - w : x;
}

static void
vg_folder_cell_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgFolderCell *self = VG_FOLDER_CELL (widget);
  gboolean rtl = is_rtl (widget);
  int min, w, h;

  if (!self->child)
    return;
  gtk_widget_measure (self->child, GTK_ORIENTATION_HORIZONTAL, -1, &min, &w, NULL, NULL);
  gtk_widget_measure (self->child, GTK_ORIENTATION_VERTICAL, w, &min, &h, NULL, NULL);
  if (self->kind == CELL_FILTER)
    gtk_widget_size_allocate (self->child,
                              &(GtkAllocation) { (int) mx (rtl, width, width - 6 - 40, 40), (height - 40) / 2, 40, 40 },
                              -1);
  else
    gtk_widget_size_allocate (self->child, &(GtkAllocation) { (int) mx (rtl, width, width - 14 - w, w), 18, w, 28 },
                              -1);
}

/* a line of text from x (its start left to right), its extents taken into account right to left */
static void
put_text (GtkSnapshot *snapshot, PangoLayout *layout, gboolean rtl, double width, double x, double y,
          const GdkRGBA *color)
{
  PangoRectangle logical;

  pango_layout_get_pixel_extents (layout, NULL, &logical);
  vg_draw_text (snapshot, layout, rtl ? width - x - logical.x - logical.width : x, y, color);
}

static double
layout_height (PangoLayout *layout)
{
  int h;

  vg_draw_size (layout, NULL, &h);
  return h;
}

static void
fit (PangoLayout *layout, double room)
{
  pango_layout_set_width (layout, MAX (1, (int) room) * PANGO_SCALE);
  pango_layout_set_ellipsize (layout, PANGO_ELLIPSIZE_END);
}

static void
vg_folder_cell_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgFolderCell *self = VG_FOLDER_CELL (widget);
  double width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  gboolean rtl = is_rtl (widget), divider = followed (widget);
  GdkRGBA color, line = vg_tg_color (VG_TG_DIVIDER);

  switch (self->kind)
    {
    case CELL_FILTER:
      color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT);
      fit (self->title, width - 21 - 80);
      put_text (snapshot, self->title, rtl, width, 21, (height - layout_height (self->title)) / 2, &color);
      /* from 2 dp before the text, as Telegram's from 62 */
      if (divider)
        gtk_snapshot_append_color (snapshot, &line, &GRAPHENE_RECT_INIT (mx (rtl, width, 19, width - 19), height - 1,
                                                                        width - 19, 1));
      break;
    case CELL_SUGGESTED:
      {
        int w = 0;

        if (self->child)
          gtk_widget_measure (self->child, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &w, NULL, NULL);
        color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT);
        fit (self->title, width - 22 - 14 - w - 8);
        put_text (snapshot, self->title, rtl, width, 22, 10, &color);
        color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT2);
        fit (self->subtitle, width - 22 - 14 - w - 8);
        put_text (snapshot, self->subtitle, rtl, width, 22, 35, &color);
        if (divider)
          gtk_snapshot_append_color (snapshot, &line, &GRAPHENE_RECT_INIT (0, height - 1, width, 1));
        break;
      }
    case CELL_CREATE:
      {
        GdkRGBA circle = vg_tg_color (VG_TG_SWITCH_TRACK_CHECKED), plus = vg_tg_color (VG_TG_CHECKBOX_CHECK);

        vg_tg_icon_snapshot (snapshot, widget, "poll_add_circle", mx (rtl, width, 20, 24), 13, 24, &circle);
        vg_tg_icon_snapshot (snapshot, widget, "poll_add_plus", mx (rtl, width, 20, 24), 13, 24, &plus);
        color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_BLUE_TEXT2);
        fit (self->title, width - 64 - 23);
        put_text (snapshot, self->title, rtl, width, 64, (height - layout_height (self->title)) / 2, &color);
        break;
      }
    case CELL_BUTTON:
      {
        double tx = self->icon ? 72 : 24, shift = !divider && self->icon ? -7 : 0;

        if (self->icon)
          {
            color = vg_tg_color (self->red ? VG_TG_TEXT_RED_BOLD : VG_TG_WINDOW_BACKGROUND_WHITE_BLUE_TEXT2);
            vg_tg_icon_snapshot (snapshot, widget, self->icon, mx (rtl, width, 24, 24), 12, 24, &color);
          }
        color = vg_tg_color (self->red ? VG_TG_TEXT_RED_REGULAR : VG_TG_WINDOW_BACKGROUND_WHITE_BLUE_TEXT4);
        fit (self->title, width - tx - 24);
        put_text (snapshot, self->title, rtl, width, tx + shift, (height - layout_height (self->title)) / 2, &color);
        if (divider)
          gtk_snapshot_append_color (snapshot, &line, &GRAPHENE_RECT_INIT (mx (rtl, width, tx, width - tx), height - 1,
                                                                          width - tx, 1));
        break;
      }
    }
  if (self->child)
    gtk_widget_snapshot_child (widget, self->child, snapshot);
}

static void
vg_folder_cell_dispose (GObject *object)
{
  VgFolderCell *self = VG_FOLDER_CELL (object);

  g_clear_pointer (&self->child, gtk_widget_unparent);
  g_clear_object (&self->title);
  g_clear_object (&self->subtitle);
  g_clear_pointer (&self->icon, g_free);
  G_OBJECT_CLASS (vg_folder_cell_parent_class)->dispose (object);
}

static void
vg_folder_cell_class_init (VgFolderCellClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_folder_cell_dispose;
  widget_class->measure = vg_folder_cell_measure;
  widget_class->size_allocate = vg_folder_cell_size_allocate;
  widget_class->snapshot = vg_folder_cell_snapshot;
  gtk_widget_class_set_css_name (widget_class, "vg-folder-cell");
}

static void
vg_folder_cell_init (VgFolderCell *self)
{
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (gtk_widget_queue_draw), self,
                           G_CONNECT_SWAPPED);
}

/* the row above `section`'s new one draws its divider now */
static void
append_row (GtkWidget *section, GtkWidget *row)
{
  GtkWidget *last = gtk_widget_get_last_child (section);

  gtk_box_append (GTK_BOX (section), row);
  if (last)
    {
      gtk_widget_queue_draw (last);
      if (VIBEOS_IS_PRESSABLE (last) && vibeos_pressable_get_child (VIBEOS_PRESSABLE (last)))
        gtk_widget_queue_draw (vibeos_pressable_get_child (VIBEOS_PRESSABLE (last)));
    }
}

/* a cell at the end of `section`: in a pressable (the list's ripple) unless it is a suggestion, whose Add is what
 * takes the tap */
static GtkWidget *
cell_new (GtkWidget *section, CellKind kind, const char *icon, const char *title, const char *subtitle,
          GtkWidget *child)
{
  VgFolderCell *self = g_object_new (VG_TYPE_FOLDER_CELL, NULL);
  GtkWidget *row;

  self->kind = kind;
  self->icon = g_strdup (icon);
  self->title = vg_draw_layout (GTK_WIDGET (self), 16, 400);
  pango_layout_set_text (self->title, title, -1);
  pango_layout_set_single_paragraph_mode (self->title, TRUE);
  if (subtitle)
    {
      self->subtitle = vg_draw_layout (GTK_WIDGET (self), 13, 400);
      pango_layout_set_text (self->subtitle, subtitle, -1);
      pango_layout_set_single_paragraph_mode (self->subtitle, TRUE);
    }
  if (child)
    {
      self->child = child;
      gtk_widget_set_parent (child, GTK_WIDGET (self));
    }
  if (kind == CELL_SUGGESTED)
    row = GTK_WIDGET (self);
  else
    {
      row = vibeos_pressable_new (GTK_WIDGET (self));
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 0);
    }
  gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, title,
                                  GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, subtitle ? subtitle : "", -1);
  append_row (section, row);
  return row;
}

/* a ButtonCell (Add Chats, Show N More Chats, Delete Folder) */
static GtkWidget *
button_new (GtkWidget *section, const char *icon, const char *text, gboolean red)
{
  GtkWidget *row = cell_new (section, CELL_BUTTON, icon, text, NULL, NULL);

  VG_FOLDER_CELL (vibeos_pressable_get_child (VIBEOS_PRESSABLE (row)))->red = red;
  return row;
}

/* the type of a folder's chat type (AvatarDrawable AVATAR_TYPE_FILTER_*), for the spans */
#define VG_TYPE_KIND_AVATAR (vg_kind_avatar_get_type ())
G_DECLARE_FINAL_TYPE (VgKindAvatar, vg_kind_avatar, VG, KIND_AVATAR, GtkWidget)

struct _VgKindAvatar {
  GtkWidget   parent;
  const char *type;
};

G_DEFINE_FINAL_TYPE (VgKindAvatar, vg_kind_avatar, GTK_TYPE_WIDGET)

static void
vg_kind_avatar_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                        int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 32;
}

static void
vg_kind_avatar_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  vg_contact_draw_type (snapshot, widget, VG_KIND_AVATAR (widget)->type, 0, 0, 32);
}

static void
vg_kind_avatar_class_init (VgKindAvatarClass *klass)
{
  GTK_WIDGET_CLASS (klass)->measure = vg_kind_avatar_measure;
  GTK_WIDGET_CLASS (klass)->snapshot = vg_kind_avatar_snapshot;
}

static void
vg_kind_avatar_init (VgKindAvatar *self)
{
  gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_CENTER);
}

/* ======== the folders (FiltersSetupActivity) ======== */

typedef struct {
  GtkWidget  *page, *column, *hint, *picture;
  VgTgLottie *lottie;
  GPtrArray  *suggested;      /* recommendedChatFolder JsonObjects */
  JsonObject *adding;         /* the one whose Add is on its way */
  gboolean    opening, played;
} Setup;

static GtkWidget *editor_new (int id, JsonObject *folder);

static void
setup_free (gpointer data)
{
  Setup *s = data;

  if (vg_app ()->store)
    g_signal_handlers_disconnect_by_data (vg_app ()->store, s);
  g_ptr_array_unref (s->suggested);
  g_clear_object (&s->lottie);
  g_free (s);
}

static Setup *
setup_of (GtkWidget *page)
{
  return page ? g_object_get_data (G_OBJECT (page), "vg-folders-setup") : NULL;
}

static void setup_fill (Setup *s);

/* a folder's editor, once TDLib has given the folder */
static void
on_folder (VgEvent *answer, gpointer owner)
{
  Setup *s = setup_of (owner);
  JsonObject *o = answer->json ? json_node_get_object (answer->json) : NULL;

  if (!s)
    return;
  s->opening = FALSE;
  if (o && g_strcmp0 (answer->type, "chatFolder") == 0)
    vg_ui_push (s->page, editor_new (GPOINTER_TO_INT (g_object_get_data (G_OBJECT (s->page), "vg-folders-opening")), o));
  else if (answer->text)
    vg_ui_toast (s->page, answer->text);
}

static void
open_folder (Setup *s, int id)
{
  JsonObject *req;

  if (s->opening)
    return;
  s->opening = TRUE;
  req = vg_req ("getChatFolder");
  json_object_set_int_member (req, "chat_folder_id", id);
  g_object_set_data (G_OBJECT (s->page), "vg-folders-opening", GINT_TO_POINTER (id));
  vg_td_send (td (), req, on_folder, s->page);
}

static void
on_folder_cell (GtkWidget *row, Setup *s)
{
  int id = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "vg-folder-id"));

  /* All Chats has no editor */
  if (id > 0)
    open_folder (s, id);
}

static void
on_create (GtkWidget *row, Setup *s)
{
  vg_ui_push (s->page, editor_new (0, NULL));
}

static void
on_deleted (VgEvent *answer, gpointer owner)
{
  if (g_strcmp0 (answer->type, "ok") != 0 && answer->text)
    vg_ui_toast (owner, answer->text);
}

static void
delete_folder (GtkWidget *owner, int id, VgTdReply done)
{
  JsonObject *req = vg_req ("deleteChatFolder");

  json_object_set_int_member (req, "chat_folder_id", id);
  vg_req_ids (req, "leave_chat_ids", NULL, 0);
  vg_td_send (td (), req, done, owner);
}

static void
on_delete_answer (GtkWidget *owner, int response, gpointer data)
{
  if (response == VIBEOS_RESPONSE_OK)
    delete_folder (owner, GPOINTER_TO_INT (data), on_deleted);
}

typedef struct {
  Setup *setup;
  int    id;
} MenuFolder;

static void
act_edit (gpointer data)
{
  MenuFolder *m = data;

  open_folder (m->setup, m->id);
}

static void
act_delete (gpointer data)
{
  MenuFolder *m = data;

  alert (m->setup->page, _("Delete Folder"), _("Are you sure you want to delete this folder?"), _("Cancel"),
         VIBEOS_RESPONSE_CANCEL, _("Delete"), TRUE, on_delete_answer, GINT_TO_POINTER (m->id), NULL);
}

/* ⋮: ItemOptions with Edit and Delete (red), the row bright over the dim */
static void
on_folder_menu (GtkWidget *button, Setup *s)
{
  GtkWidget *row = row_of (gtk_widget_get_parent (button));
  VgTgItemOptions *menu = vg_tg_item_options_new ();
  MenuFolder *m = g_new0 (MenuFolder, 1);
  double top, bottom;

  m->setup = s;
  m->id = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "vg-folder-id"));
  g_object_set_data_full (G_OBJECT (menu), "vg-folders-menu", m, g_free);
  vg_tg_item_options_add (menu, "msg_edit", C_("folder", "Edit"), act_edit, m);
  vg_tg_item_options_set_colors (menu, VG_TG_TEXT_RED_REGULAR, VG_TG_TEXT_RED_REGULAR);
  vg_tg_item_options_add (menu, "msg_delete", C_("folder", "Delete"), act_delete, m);
  vg_tg_item_options_set_gravity_left (menu, is_rtl (row));
  vg_tg_cell_get_corners (row, &top, &bottom);
  vg_tg_item_options_set_scrim (menu, VG_TG_WINDOW_BACKGROUND_WHITE, top, bottom, 0);
  vg_tg_item_options_present (menu, row);
}

static void
on_added (VgEvent *answer, gpointer owner)
{
  Setup *s = setup_of (owner);

  if (!s)
    return;
  if (g_strcmp0 (answer->type, "chatFolderInfo") == 0 && s->adding)
    {
      g_ptr_array_remove (s->suggested, s->adding);
      setup_fill (s);
    }
  else if (answer->text)
    vg_ui_toast (s->page, answer->text);
  s->adding = NULL;
}

/* Add: the recommended folder made as it is */
static void
on_add (GtkWidget *button, Setup *s)
{
  JsonObject *suggestion = g_object_get_data (G_OBJECT (button), "vg-suggestion"), *req;

  if (s->adding || !suggestion || !vg_json_object (suggestion, "folder"))
    return;
  s->adding = suggestion;
  req = vg_req ("createChatFolder");
  json_object_set_object_member (req, "folder", json_object_ref (vg_json_object (suggestion, "folder")));
  vg_td_send (td (), req, on_added, s->page);
}

static void
on_recommended (VgEvent *answer, gpointer owner)
{
  Setup *s = setup_of (owner);
  JsonObject *o = answer->json ? json_node_get_object (answer->json) : NULL;
  JsonArray *a = o ? vg_json_array (o, "chat_folders") : NULL;

  if (!s || !a)
    return;
  g_ptr_array_set_size (s->suggested, 0);
  for (guint i = 0; i < json_array_get_length (a); i++)
    if (JSON_NODE_HOLDS_OBJECT (json_array_get_element (a, i)))
      g_ptr_array_add (s->suggested, json_object_ref (json_array_get_object_element (a, i)));
  setup_fill (s);
}

static GtkWidget *
add_button_new (Setup *s, JsonObject *suggestion, guint index)
{
  GtkWidget *label = gtk_label_new (_("Add")), *button = vibeos_pressable_new (label);
  g_autofree char *key = g_strdup_printf ("add:%u", index);
  GdkRGBA pressed = vg_tg_color (VG_TG_FEATURED_STICKERS_ADD_BUTTON_PRESSED);

  gtk_widget_add_css_class (button, "tg-folder-add");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_BOUNDED, 14);
  vibeos_pressable_set_ripple_color (VIBEOS_PRESSABLE (button), &pressed);
  gtk_widget_set_overflow (button, GTK_OVERFLOW_HIDDEN);
  g_object_set_data (G_OBJECT (button), "vg-suggestion", suggestion);
  set_key (button, key);
  g_signal_connect (button, "clicked", G_CALLBACK (on_add), s);
  return button;
}

static GtkWidget *
menu_button_new (Setup *s, int id)
{
  GtkWidget *button = vibeos_pressable_new (vg_tg_icon_image ("msg_actions", 0));
  g_autofree char *key = g_strdup_printf ("menu:%d", id);
  GdkRGBA ripple = vg_tg_color (VG_TG_LIST_SELECTOR);

  gtk_widget_add_css_class (button, "tg-folder-menu");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_CIRCLE, 20);
  vibeos_pressable_set_ripple_color (VIBEOS_PRESSABLE (button), &ripple);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  set_key (button, key);
  g_signal_connect (button, "clicked", G_CALLBACK (on_folder_menu), s);
  return button;
}

/* updateRows: the hint; Recommended Folders; Folders (All Chats where the account keeps it) and Create New Folder in
 * one section, or the button alone; the gap */
static void
setup_fill (Setup *s)
{
  VgStore *store = vg_app ()->store;
  GArray *folders = vg_store_get_folders (store);
  guint n = folders->len ? folders->len + 1 : 0;
  int main_at = vg_store_get_main_position (store);
  GtkWidget *child, *section, *row;

  while ((child = gtk_widget_get_next_sibling (s->hint)))
    gtk_box_remove (GTK_BOX (s->column), child);
  if (s->suggested->len && n < SUGGEST_BELOW)
    {
      section = vg_tg_section_new (s->column);
      vg_tg_header_new (section, _("Recommended Folders"));
      for (guint i = 0; i < s->suggested->len; i++)
        {
          JsonObject *suggestion = s->suggested->pdata[i];
          JsonObject *folder = vg_json_object (suggestion, "folder");
          g_autofree char *key = g_strdup_printf ("suggested:%u", i);
          g_autofree char *line = g_strdup_printf ("suggested:%s:%s", folder_name (folder),
                                                   vg_json_string (suggestion, "description"));

          row = cell_new (section, CELL_SUGGESTED, NULL, folder_name (folder), vg_json_string (suggestion, "description"),
                          add_button_new (s, suggestion, i));
          set_key (row, key);
          set_line (row, line);
        }
      vg_tg_shadow_new (s->column, NULL);
    }
  section = vg_tg_section_new (s->column);
  if (n)
    {
      vg_tg_header_new (section, _("Folders"));
      for (guint i = 0, f = 0; i < n; i++)
        {
          gboolean all = (int) i == MIN (main_at, (int) folders->len);
          VgFolder *folder = all ? NULL : &g_array_index (folders, VgFolder, f++);
          int id = folder ? folder->id : 0;
          const char *name = folder ? folder->name : _("All Chats");
          g_autofree char *key = g_strdup_printf ("folder:%d", id);
          g_autofree char *line = g_strdup_printf ("folder:%d:%s", id, name);

          row = cell_new (section, CELL_FILTER, NULL, name, NULL, folder ? menu_button_new (s, id) : NULL);
          g_object_set_data (G_OBJECT (row), "vg-folder-id", GINT_TO_POINTER (id));
          set_key (row, key);
          set_line (row, line);
          g_signal_connect (row, "clicked", G_CALLBACK (on_folder_cell), s);
        }
    }
  if (n < CREATE_BELOW)
    {
      row = cell_new (section, CELL_CREATE, NULL, _("Create New Folder"), NULL, NULL);
      set_key (row, "create");
      set_line (row, "create");
      g_signal_connect (row, "clicked", G_CALLBACK (on_create), s);
    }
  vg_tg_shadow_new (s->column, NULL);
}

static void
on_folders_changed (VgStore *store, Setup *s)
{
  setup_fill (s);
}

/* HintInnerCell's Lottie: played once as the page first shows, again on a tap once it has stopped */
static void
on_hint_map (GtkWidget *picture, Setup *s)
{
  if (s->lottie && !s->played)
    {
      s->played = TRUE;
      vg_tg_lottie_play (s->lottie, picture, 0, -1, FALSE);
    }
}

static void
on_hint_tap (GtkGestureClick *gesture, int n, double x, double y, Setup *s)
{
  if (s->lottie && !vg_tg_lottie_is_playing (s->lottie))
    {
      vg_tg_lottie_set_frame (s->lottie, 0);
      vg_tg_lottie_play (s->lottie, s->picture, 0, -1, FALSE);
    }
}

GtkWidget *
vg_folders_page_new (void)
{
  Setup *s = g_new0 (Setup, 1);
  GtkWidget *bar, *label;
  GtkGesture *tap;

  s->suggested = g_ptr_array_new_with_free_func ((GDestroyNotify) json_object_unref);
  s->page = vg_ui_page_new (_("Folders"), TRUE, vg_tg_list_new (&s->column), &bar);
  vg_tg_action_bar_set_simple (VG_TG_ACTION_BAR (bar), TRUE);
  gtk_widget_add_css_class (s->page, "tg-settings-page");
  /* the hint, on the list's grey */
  s->hint = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  s->lottie = vg_tg_lottie_new_from_resource ("/vibeos/VibeGram/tg/lottie/filters.json", HINT_IMAGE);
  /* at its 90 dp (a GtkPicture would grow with the width) */
  s->picture = gtk_image_new_from_paintable (s->lottie ? GDK_PAINTABLE (s->lottie) : NULL);
  gtk_image_set_pixel_size (GTK_IMAGE (s->picture), HINT_IMAGE);
  gtk_widget_set_halign (s->picture, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (s->picture, "tg-folders-hint-image");
  gtk_accessible_update_state (GTK_ACCESSIBLE (s->picture), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
  g_signal_connect (s->picture, "map", G_CALLBACK (on_hint_map), s);
  tap = gtk_gesture_click_new ();
  g_signal_connect (tap, "released", G_CALLBACK (on_hint_tap), s);
  gtk_widget_add_controller (s->picture, GTK_EVENT_CONTROLLER (tap));
  gtk_box_append (GTK_BOX (s->hint), s->picture);
  label = gtk_label_new (_("Create folders for different groups of chats and quickly switch between them."));
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class (label, "tg-folders-hint-text");
  gtk_box_append (GTK_BOX (s->hint), label);
  gtk_box_append (GTK_BOX (s->column), s->hint);
  g_object_set_data_full (G_OBJECT (s->page), "vg-folders-setup", s, setup_free);
  g_signal_connect (vg_app ()->store, "folders-changed", G_CALLBACK (on_folders_changed), s);
  setup_fill (s);
  vg_td_send (td (), vg_req ("getRecommendedChatFolders"), on_recommended, s->page);
  return s->page;
}

/* ======== a folder (FilterCreateActivity) ======== */

typedef struct {
  GtkWidget  *page, *bar, *done, *column, *name, *left, *rest;
  int         id;               /* 0: a new folder */
  JsonObject *folder;           /* as TDLib gave it; NULL for a new one */
  char       *was_name, *name_now;
  int         was_flags, flags;
  GArray     *was_in, *was_out; /* the chats it had (pinned and included; excluded) */
  GArray     *pinned, *in, *out;
  gboolean    typed;            /* nameChangedManually */
  gboolean    in_more, out_more;
  gboolean    busy, leaving;
} Editor;

static void picker_open (Editor *e, gboolean include);

static void
editor_free (gpointer data)
{
  Editor *e = data;

  g_clear_pointer (&e->folder, json_object_unref);
  g_free (e->was_name);
  g_free (e->name_now);
  g_array_unref (e->was_in);
  g_array_unref (e->was_out);
  g_array_unref (e->pinned);
  g_array_unref (e->in);
  g_array_unref (e->out);
  g_free (e);
}

static Editor *
editor_of (GtkWidget *page)
{
  return page ? g_object_get_data (G_OBJECT (page), "vg-folders-editor") : NULL;
}

static gboolean
is_new (Editor *e)
{
  return e->id == 0;
}

/* hasChanges: the name, the types, the chats */
static gboolean
has_changes (Editor *e)
{
  return g_strcmp0 (e->name_now, e->was_name) != 0 || e->flags != e->was_flags || !same_ids (e->in, e->was_in) ||
         !same_ids (e->out, e->was_out);
}

/* checkDoneButton: a name of 1 to 12, a chat type or a chat in it; for a folder that was there, a change */
static void
check_done (Editor *e, gboolean animate)
{
  glong length = g_utf8_strlen (e->name_now, -1);
  gboolean active = length > 0 && length <= MAX_NAME && ((e->flags & F_ALL_CHATS) || e->in->len > 0) &&
                    (is_new (e) || has_changes (e));

  vg_tg_action_bar_set_done_active (VG_TG_ACTION_BAR (e->bar), active, animate);
}

/* EditEmojiTextCell's count: what is left of 12, only once there is text */
static void
update_left (Editor *e)
{
  int left = MAX_NAME - (int) g_utf8_strlen (e->name_now, -1);
  g_autofree char *text = *e->name_now ? g_strdup_printf ("%d", left) : g_strdup ("");

  gtk_label_set_text (GTK_LABEL (e->left), text);
  if (left <= 0)
    gtk_widget_add_css_class (e->left, "tg-limit-none");
  else
    gtk_widget_remove_css_class (e->left, "tg-limit-none");
}

/* afterTextChanged: a name typed (not the one fillFilterName put there) is the user's; the title follows it */
static void
on_name_changed (GtkEditable *text, Editor *e)
{
  const char *now = gtk_editable_get_text (text);

  if (g_strcmp0 (now, e->name_now) != 0)
    {
      g_free (e->name_now);
      e->name_now = g_strdup (now);
      e->typed = *now != 0;
      vg_tg_action_bar_set_title (VG_TG_ACTION_BAR (e->bar), is_new (e) && !*now ? _("New Folder") : now);
    }
  update_left (e);
  check_done (e, TRUE);
}

/* fillFilterName: a new folder's name, until one is typed, from what it holds: Unread or Not Muted for every type
 * with read or muted chats left out, or the one type's name */
static void
fill_name (Editor *e)
{
  int flags = e->flags & F_ALL_CHATS;
  const char *name = "";

  if (!is_new (e) || (*e->name_now && e->typed))
    return;
  if (flags == F_ALL_CHATS)
    {
      if (e->flags & F_EX_READ)
        name = _("Unread");
      else if (e->flags & F_EX_MUTED)
        name = _("Not Muted");
    }
  else
    for (guint i = 0; i < N_INCLUDED; i++)
      if (flags == types[i].flag)
        name = _(types[i].name);
  if (g_utf8_strlen (name, -1) > MAX_NAME)
    name = "";
  /* set as the folder's before the field shows it, so that it does not count as typed (nor change the title) */
  g_free (e->name_now);
  e->name_now = g_strdup (name);
  gtk_editable_set_text (GTK_EDITABLE (e->name), name);
}

/* ---- the rows ---- */

typedef struct {
  gboolean        include;
  const ChatType *type;
  gint64          chat;
} Exception;

static void editor_fill (Editor *e);

static void
on_remove_answer (GtkWidget *owner, int response, gpointer data)
{
  Editor *e = editor_of (owner);
  Exception *x = data;

  if (!e || response != VIBEOS_RESPONSE_OK)
    return;
  if (x->type)
    e->flags &= ~x->type->flag;
  else
    remove_id (x->include ? e->in : e->out, x->chat);
  fill_name (e);
  editor_fill (e);
  check_done (e, TRUE);
}

/* showRemoveAlert: a chat type or a chat taken off after it asks */
static void
on_exception (GtkWidget *row, Editor *e)
{
  Exception *x = g_memdup2 (g_object_get_data (G_OBJECT (row), "vg-exception"), sizeof (Exception));
  VgChat *chat = x->type ? NULL : vg_store_get_chat (vg_app ()->store, x->chat);
  g_autofree char *text = NULL;
  const char *name = x->type ? _(x->type->name) : chat ? chat_name (chat) : "";

  text = g_strdup_printf (x->include ? _("Are you sure you want to remove \"%s\" from always included chats?")
                                     : _("Are you sure you want to remove \"%s\" from always excluded chats?"),
                          name);
  alert (e->page, _("Remove exception"), text, _("Cancel"), VIBEOS_RESPONSE_CANCEL, _("Remove"), TRUE,
         on_remove_answer, x, g_free);
}

/* UserCell's status of a folder's chat: bot, Contact or Non-Contact; a group's members, a channel's subscribers */
static char *
chat_status (VgChat *chat)
{
  int members;

  if (chat->kind == VG_CHAT_PRIVATE || chat->kind == VG_CHAT_SECRET)
    {
      const VgUserData *user = vg_store_get_user (vg_app ()->store, chat->type_id);

      if (user && user->bot)
        return g_strdup (_("bot"));
      return g_strdup (user && user->contact ? _("Contact") : _("Non-Contact"));
    }
  members = vg_store_member_count (vg_app ()->store, chat);
  if (members > 0)
    return chat->kind == VG_CHAT_CHANNEL ? g_strdup_printf (ngettext ("%d subscriber", "%d subscribers", members), members)
                                         : g_strdup_printf (ngettext ("%d member", "%d members", members), members);
  return g_strdup (chat->kind == VG_CHAT_CHANNEL ? _("Private Channel") : _("Private Group"));
}

/* a type's or a chat's row: UserCell(6, 0), in a pressable that takes its tap and its long press */
static GtkWidget *
exception_row (GtkWidget *section, Editor *e, gboolean include, const ChatType *type, VgChat *chat)
{
  VgContactItem *item = vg_contact_item_new (VG_CONTACT_FOLDER);
  GtkWidget *view = vg_contact_row_new (), *row = vibeos_pressable_new (view);
  Exception x = { include, type, chat ? chat->id : 0 };
  g_autofree char *key = NULL, *line = NULL;

  if (type)
    {
      item->type = g_strdup (type->type);
      item->text = g_strdup (_(type->name));
      key = g_strdup_printf ("%s:type:%s", include ? "in" : "out", type->type);
      line = g_strdup (key);
    }
  else
    {
      item->chat = chat->id;
      item->status = chat_status (chat);
      key = g_strdup_printf ("%s:chat:%" G_GINT64_FORMAT, include ? "in" : "out", chat->id);
      line = g_strdup_printf ("%s:%s:%s", key, chat_name (chat), item->status);
    }
  vg_contact_row_bind (VG_CONTACT_ROW (view), item);
  g_object_unref (item);
  /* the row draws its own ripple */
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_NONE, 0);
  g_object_set_data_full (G_OBJECT (row), "vg-exception", g_memdup2 (&x, sizeof x), g_free);
  set_key (row, key);
  set_line (row, line);
  g_signal_connect (row, "clicked", G_CALLBACK (on_exception), e);
  g_signal_connect (row, "long-pressed", G_CALLBACK (on_exception), e);
  gtk_box_append (GTK_BOX (section), row);
  return row;
}

/* the UserCells' dividers: each but the section's last */
static void
fix_dividers (GtkWidget *section)
{
  for (GtkWidget *row = gtk_widget_get_first_child (section); row; row = gtk_widget_get_next_sibling (row))
    {
      GtkWidget *view = VIBEOS_IS_PRESSABLE (row) ? vibeos_pressable_get_child (VIBEOS_PRESSABLE (row)) : NULL;

      if (view && VG_IS_CONTACT_ROW (view))
        {
          VgContactItem *item = vg_contact_row_get_item (VG_CONTACT_ROW (view));

          item->divider = gtk_widget_get_next_sibling (row) != NULL;
          gtk_widget_queue_resize (view);
        }
    }
}

static void
on_add_chats (GtkWidget *row, Editor *e)
{
  picker_open (e, GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "vg-include")));
}

static void
on_more (GtkWidget *row, Editor *e)
{
  if (GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "vg-include")))
    e->in_more = TRUE;
  else
    e->out_more = TRUE;
  editor_fill (e);
}

/* Included Chats or Excluded Chats: the header, Add Chats (Remove Chats), the types, the chats (5 of 8 or more, and
 * Show N More Chats), the note under them */
static void
exceptions_fill (Editor *e, gboolean include)
{
  GtkWidget *section = vg_tg_section_new (e->column), *row;
  GArray *ids = include ? e->in : e->out;
  gboolean more = include ? e->in_more : e->out_more;
  guint shown = more || ids->len < SHOW_FEW ? ids->len : SHOW_FIRST;
  const char *side = include ? "in" : "out";
  g_autofree char *key = g_strdup_printf ("%s:add", side);

  vg_tg_header_new (section, include ? _("Included Chats") : _("Excluded Chats"));
  row = button_new (section, "msg2_chats_add", include ? _("Add Chats") : _("Remove Chats"), FALSE);
  g_object_set_data (G_OBJECT (row), "vg-include", GINT_TO_POINTER (include));
  set_key (row, key);
  set_line (row, key);
  g_signal_connect (row, "clicked", G_CALLBACK (on_add_chats), e);
  for (guint i = include ? 0 : N_INCLUDED; i < (include ? N_INCLUDED : G_N_ELEMENTS (types)); i++)
    if (e->flags & types[i].flag)
      exception_row (section, e, include, &types[i], NULL);
  for (guint i = 0; i < shown; i++)
    {
      VgChat *chat = vg_store_get_chat (vg_app ()->store, g_array_index (ids, gint64, i));

      if (chat)
        exception_row (section, e, include, NULL, chat);
    }
  if (shown < ids->len)
    {
      guint rest = ids->len - SHOW_FIRST;
      g_autofree char *text = g_strdup_printf (ngettext ("Show %d More Chat", "Show %d More Chats", rest), rest);
      g_autofree char *more_key = g_strdup_printf ("%s:more", side);
      g_autofree char *line = g_strdup_printf ("%s:%s", more_key, text);

      row = button_new (section, "arrow_more", text, FALSE);
      g_object_set_data (G_OBJECT (row), "vg-include", GINT_TO_POINTER (include));
      set_key (row, more_key);
      set_line (row, line);
      g_signal_connect (row, "clicked", G_CALLBACK (on_more), e);
    }
  fix_dividers (section);
  vg_tg_shadow_new (e->column, include ? _("Choose chats and types of chats that will appear in this folder.")
                                       : _("Choose chats and types of chats that will not appear in this folder."));
}

static void
on_editor_deleted (VgEvent *answer, gpointer owner)
{
  Editor *e = editor_of (owner);

  if (!e)
    return;
  if (g_strcmp0 (answer->type, "ok") == 0)
    {
      e->leaving = TRUE;
      vg_ui_pop (e->page);
    }
  else if (answer->text)
    vg_ui_toast (e->page, answer->text);
}

static void
on_editor_delete_answer (GtkWidget *owner, int response, gpointer data)
{
  Editor *e = editor_of (owner);

  if (e && response == VIBEOS_RESPONSE_OK)
    delete_folder (e->page, e->id, on_editor_deleted);
}

static void
on_delete_cell (GtkWidget *row, Editor *e)
{
  alert (e->page, _("Delete Folder"), _("Are you sure you want to delete this folder?"), _("Cancel"),
         VIBEOS_RESPONSE_CANCEL, _("Delete"), TRUE, on_editor_delete_answer, NULL, NULL);
}

/* updateRows, after the name: the two sides, and Delete Folder for a folder that was there */
static void
editor_fill (Editor *e)
{
  GtkWidget *child, *section, *row;

  while ((child = gtk_widget_get_next_sibling (e->rest)))
    gtk_box_remove (GTK_BOX (e->column), child);
  exceptions_fill (e, TRUE);
  exceptions_fill (e, FALSE);
  if (!is_new (e))
    {
      section = vg_tg_section_new (e->column);
      row = button_new (section, NULL, _("Delete Folder"), TRUE);
      set_key (row, "delete");
      set_line (row, "delete");
      g_signal_connect (row, "clicked", G_CALLBACK (on_delete_cell), e);
      vg_tg_shadow_new (e->column, NULL);
    }
}

/* the folder as it is now, for createChatFolder and editChatFolder: what is not edited here (the icon, the colour,
 * the name's custom emoji while the name stays) as TDLib had it */
static JsonObject *
folder_request (Editor *e)
{
  JsonObject *f = vg_req ("chatFolder"), *old_name = e->folder ? vg_json_object (e->folder, "name") : NULL;
  g_autoptr (GArray) pinned = g_array_new (FALSE, FALSE, sizeof (gint64));
  g_autoptr (GArray) included = g_array_new (FALSE, FALSE, sizeof (gint64));

  if (old_name && g_strcmp0 (e->name_now, e->was_name) == 0)
    json_object_set_object_member (f, "name", json_object_ref (old_name));
  else
    {
      JsonObject *name = vg_req_child (f, "name", "chatFolderName");
      JsonObject *text = vg_req_child (name, "text", "formattedText");

      json_object_set_string_member (text, "text", e->name_now);
      json_object_set_array_member (text, "entities", json_array_new ());
      json_object_set_boolean_member (name, "animate_custom_emoji",
                                      old_name ? vg_json_bool (old_name, "animate_custom_emoji") : TRUE);
    }
  if (e->folder && vg_json_object (e->folder, "icon"))
    json_object_set_object_member (f, "icon", json_object_ref (vg_json_object (e->folder, "icon")));
  json_object_set_int_member (f, "color_id", e->folder ? vg_json_int (e->folder, "color_id") : -1);
  json_object_set_boolean_member (f, "is_shareable", e->folder && vg_json_bool (e->folder, "is_shareable"));
  /* the pinned that are still in it stay pinned, in their order */
  for (guint i = 0; i < e->pinned->len; i++)
    if (has_id (e->in, g_array_index (e->pinned, gint64, i)))
      g_array_append_val (pinned, g_array_index (e->pinned, gint64, i));
  for (guint i = 0; i < e->in->len; i++)
    if (!has_id (pinned, g_array_index (e->in, gint64, i)))
      g_array_append_val (included, g_array_index (e->in, gint64, i));
  vg_req_ids (f, "pinned_chat_ids", (const gint64 *) pinned->data, pinned->len);
  vg_req_ids (f, "included_chat_ids", (const gint64 *) included->data, included->len);
  vg_req_ids (f, "excluded_chat_ids", (const gint64 *) e->out->data, e->out->len);
  for (guint i = 0; i < G_N_ELEMENTS (types); i++)
    json_object_set_boolean_member (f, types[i].member, (e->flags & types[i].flag) != 0);
  return f;
}

static void
on_saved (VgEvent *answer, gpointer owner)
{
  Editor *e = editor_of (owner);

  if (!e)
    return;
  e->busy = FALSE;
  if (g_strcmp0 (answer->type, "chatFolderInfo") == 0)
    {
      e->leaving = TRUE;
      vg_ui_pop (e->page);
    }
  else if (answer->text)
    vg_ui_toast (e->page, answer->text);
}

/* processDone: the folder made or changed, then the page closes */
static void
editor_save (Editor *e)
{
  JsonObject *req;

  if (e->busy || !vg_tg_action_bar_get_done_active (VG_TG_ACTION_BAR (e->bar)))
    return;
  e->busy = TRUE;
  req = vg_req (is_new (e) ? "createChatFolder" : "editChatFolder");
  if (!is_new (e))
    json_object_set_int_member (req, "chat_folder_id", e->id);
  json_object_set_object_member (req, "folder", folder_request (e));
  vg_td_send (td (), req, on_saved, e->page);
}

static void
on_done (GtkWidget *button, Editor *e)
{
  editor_save (e);
}

static void
on_discard_answer (GtkWidget *owner, int response, gpointer data)
{
  Editor *e = editor_of (owner);

  if (!e)
    return;
  if (response == VIBEOS_RESPONSE_OK)
    editor_save (e);
  else if (response == RESPONSE_DISCARD)
    {
      e->leaving = TRUE;
      vg_ui_pop (e->page);
    }
}

/* checkDiscard: with Create or Save shown, Back asks first */
static gboolean
editor_back (GtkWidget *page, gpointer data)
{
  Editor *e = editor_of (page);

  if (!e || e->leaving || !vg_tg_action_bar_get_done_active (VG_TG_ACTION_BAR (e->bar)))
    return FALSE;
  if (is_new (e))
    alert (e->page, _("Create Folder?"), _("You have not finished creating the folder yet. Create now?"),
           _("Discard"), RESPONSE_DISCARD, _("Create"), FALSE, on_discard_answer, NULL, NULL);
  else
    alert (e->page, _("Apply Changes?"), _("You have edited this folder. Apply changes?"), _("Discard"),
           RESPONSE_DISCARD, _("Apply"), FALSE, on_discard_answer, NULL, NULL);
  return TRUE;
}

/* `folder` the chatFolder of folder `id`, or NULL and 0 for a new one */
static GtkWidget *
editor_new (int id, JsonObject *folder)
{
  Editor *e = g_new0 (Editor, 1);
  GtkWidget *section, *overlay, *body;

  e->id = id;
  e->folder = folder ? json_object_ref (folder) : NULL;
  e->was_name = g_strdup (folder ? folder_name (folder) : "");
  e->name_now = g_strdup (e->was_name);
  e->was_flags = e->flags = folder ? folder_flags (folder) : 0;
  e->pinned = folder ? folder_ids (folder, "pinned_chat_ids") : g_array_new (FALSE, FALSE, sizeof (gint64));
  /* Telegram's alwaysShow: the pinned and the included together */
  e->in = g_array_copy (e->pinned);
  if (folder)
    {
      g_autoptr (GArray) included = folder_ids (folder, "included_chat_ids");

      g_array_append_vals (e->in, included->data, included->len);
    }
  e->out = folder ? folder_ids (folder, "excluded_chat_ids") : g_array_new (FALSE, FALSE, sizeof (gint64));
  e->was_in = g_array_copy (e->in);
  e->was_out = g_array_copy (e->out);
  e->typed = folder != NULL;

  body = vg_tg_list_new (&e->column);
  e->page = vg_ui_page_new (folder ? e->was_name : _("New Folder"), TRUE, body, &e->bar);
  vg_tg_action_bar_set_simple (VG_TG_ACTION_BAR (e->bar), TRUE);
  gtk_widget_add_css_class (e->page, "tg-settings-page");
  e->done = vg_tg_action_bar_add_done (VG_TG_ACTION_BAR (e->bar), folder ? _("Save") : _("Create"));
  set_key (e->done, "done");
  g_signal_connect (e->done, "clicked", G_CALLBACK (on_done), e);

  /* the name: Folder name over EditEmojiTextCell (no emoji button here) */
  section = vg_tg_section_new (e->column);
  vg_tg_header_new (section, _("Folder name"));
  overlay = gtk_overlay_new ();
  e->name = gtk_text_new ();
  gtk_text_set_placeholder_text (GTK_TEXT (e->name), _("Folder name"));
  gtk_text_set_max_length (GTK_TEXT (e->name), MAX_NAME);
  gtk_editable_set_text (GTK_EDITABLE (e->name), e->was_name);
  gtk_widget_add_css_class (e->name, "tg-edit-cell");
  gtk_widget_add_css_class (e->name, "tg-folder-name");
  gtk_accessible_update_property (GTK_ACCESSIBLE (e->name), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Folder name"), -1);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), e->name);
  e->left = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (e->left), 1);
  /* on the right in either direction (limit.setGravity (Gravity.RIGHT), its bounds from the cell's right) */
  gtk_widget_set_direction (e->left, GTK_TEXT_DIR_LTR);
  gtk_widget_set_halign (e->left, GTK_ALIGN_END);
  gtk_widget_set_valign (e->left, GTK_ALIGN_CENTER);
  gtk_widget_set_can_target (e->left, FALSE);
  gtk_widget_add_css_class (e->left, "tg-limit");
  gtk_widget_add_css_class (e->left, "tg-folder-name-left");
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), e->left);
  gtk_box_append (GTK_BOX (section), overlay);
  e->rest = vg_tg_shadow_new (e->column, NULL);
  g_signal_connect (e->name, "changed", G_CALLBACK (on_name_changed), e);

  g_object_set_data_full (G_OBJECT (e->page), "vg-folders-editor", e, editor_free);
  vg_ui_page_set_back (e->page, editor_back, NULL);
  update_left (e);
  editor_fill (e);
  check_done (e, FALSE);
  return e->page;
}

/* the picker's answer (selectChatsFor): the side's chats and the types; a chat on one side leaves the other, and
 * the pinned that are not included any more are not pinned */
static void
editor_picked (Editor *e, gboolean include, GArray *ids, int flags)
{
  e->flags = flags;
  if (include)
    {
      g_array_set_size (e->in, 0);
      g_array_append_vals (e->in, ids->data, ids->len);
      for (guint i = 0; i < e->in->len; i++)
        remove_id (e->out, g_array_index (e->in, gint64, i));
      for (guint i = e->pinned->len; i-- > 0;)
        if (!has_id (e->in, g_array_index (e->pinned, gint64, i)))
          g_array_remove_index (e->pinned, i);
    }
  else
    {
      g_array_set_size (e->out, 0);
      g_array_append_vals (e->out, ids->data, ids->len);
      for (guint i = 0; i < e->out->len; i++)
        {
          remove_id (e->in, g_array_index (e->out, gint64, i));
          remove_id (e->pinned, g_array_index (e->out, gint64, i));
        }
    }
  fill_name (e);
  check_done (e, FALSE);
  editor_fill (e);
}

/* ======== the chats chosen (UsersSelectActivity TYPE_FILTER) ======== */

/* SpansContainer: the spans 13 dp in, 32 tall, 9 apart, lines 8 apart from 10 dp down; the field 16 dp after the
 * last on its line (on the next when less than a third of a phone's room would be left), 10 dp under */
#define VG_TYPE_SPANS (vg_spans_get_type ())
G_DECLARE_FINAL_TYPE (VgSpans, vg_spans, VG, SPANS, GtkWidget)

struct _VgSpans {
  GtkWidget  parent;
  GtkWidget *entry;
};

G_DEFINE_FINAL_TYPE (VgSpans, vg_spans, GTK_TYPE_WIDGET)

static int
spans_layout (VgSpans *self, int width, gboolean allocate)
{
  gboolean rtl = is_rtl (GTK_WIDGET (self));
  int max = width - 26, x = 0, y = 10, room = MAX (0, (width - 26 - 18 - 57 * 2) / 3);

  for (GtkWidget *child = gtk_widget_get_first_child (GTK_WIDGET (self)); child; child = gtk_widget_get_next_sibling (child))
    {
      int min, w;

      if (child == self->entry || !gtk_widget_get_visible (child))
        continue;
      gtk_widget_measure (child, GTK_ORIENTATION_HORIZONTAL, -1, &min, &w, NULL, NULL);
      w = MAX (min, MIN (w, max));
      if (x > 0 && x + w > max)
        {
          y += 32 + 8;
          x = 0;
        }
      if (allocate)
        gtk_widget_size_allocate (child, &(GtkAllocation) { (int) mx (rtl, width, 13 + x, w), y, w, 32 }, -1);
      x += w + 9;
    }
  if (max - x < room)
    {
      x = 0;
      y += 32 + 8;
    }
  if (allocate && self->entry)
    {
      int min, w = MAX (1, max - x);

      gtk_widget_measure (self->entry, GTK_ORIENTATION_HORIZONTAL, -1, &min, NULL, NULL, NULL);
      w = MAX (w, min);
      gtk_widget_size_allocate (self->entry, &(GtkAllocation) { (int) mx (rtl, width, x + 16, w), y, w, 32 }, -1);
    }
  return y + 32 + 10;
}

static GtkSizeRequestMode
vg_spans_get_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
vg_spans_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                  int *minimum_baseline, int *natural_baseline)
{
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *minimum = *natural = 0;
  else
    *minimum = *natural = spans_layout (VG_SPANS (widget), for_size > 0 ? for_size : 360, FALSE);
}

static void
vg_spans_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  spans_layout (VG_SPANS (widget), width, TRUE);
}

static void
vg_spans_dispose (GObject *object)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  VG_SPANS (object)->entry = NULL;
  G_OBJECT_CLASS (vg_spans_parent_class)->dispose (object);
}

static void
vg_spans_class_init (VgSpansClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_spans_dispose;
  widget_class->get_request_mode = vg_spans_get_request_mode;
  widget_class->measure = vg_spans_measure;
  widget_class->size_allocate = vg_spans_size_allocate;
  gtk_widget_class_set_css_name (widget_class, "vg-spans");
}

static void
vg_spans_init (VgSpans *self)
{
}

typedef struct {
  const ChatType *type;       /* a chat type's span, or */
  gint64          chat;       /* a chat's */
} Span;

typedef struct {
  GtkWidget  *page, *bar, *view, *spans, *entry, *fab, *empty, *editor;
  GListStore *store;
  gboolean    include;
  GArray     *chosen;         /* Span, in the order chosen */
  GArray     *chats;          /* the chats listed (ids) */
  int         max;
  char       *subtitle;
} Picker;

static void
picker_free (gpointer data)
{
  Picker *k = data;

  g_clear_object (&k->store);
  g_clear_object (&k->editor);
  g_array_unref (k->chosen);
  g_array_unref (k->chats);
  g_free (k->subtitle);
  g_free (k);
}

static Picker *
picker_of (GtkWidget *page)
{
  return page ? g_object_get_data (G_OBJECT (page), "vg-folders-picker") : NULL;
}

static int
span_index (Picker *k, const ChatType *type, gint64 chat)
{
  for (guint i = 0; i < k->chosen->len; i++)
    {
      Span *s = &g_array_index (k->chosen, Span, i);

      if (type ? s->type == type : !s->type && s->chat == chat)
        return (int) i;
    }
  return -1;
}

static guint
chats_chosen (Picker *k)
{
  guint n = 0;

  for (guint i = 0; i < k->chosen->len; i++)
    n += g_array_index (k->chosen, Span, i).type == NULL;
  return n;
}

/* updateHint: "up to 100 chats", "2 of 100 selected" (the chats; the types do not count) */
static void
update_hint (Picker *k)
{
  guint n = chats_chosen (k);

  g_free (k->subtitle);
  if (!n)
    {
      g_autofree char *chats = g_strdup_printf (ngettext ("%d chat", "%d chats", k->max), k->max);

      k->subtitle = g_strdup_printf (_("up to %s"), chats);
    }
  else
    k->subtitle = g_strdup_printf (_("%d of %d selected"), n, k->max);
  vg_tg_action_bar_set_subtitle (VG_TG_ACTION_BAR (k->bar), k->subtitle);
}

/* the folders a chat is in, as the list's second line */
static char *
folders_of (VgChat *chat)
{
  GArray *folders = vg_store_get_folders (vg_app ()->store);
  GString *s = g_string_new (NULL);

  for (guint i = 0; i < folders->len; i++)
    {
      VgFolder *f = &g_array_index (folders, VgFolder, i);
      const VgPosition *p = vg_chat_get_position (chat, f->id);

      if (p && p->order)
        g_string_append_printf (s, "%s%s", s->len ? ", " : "", f->name);
    }
  return g_string_free (s, FALSE);
}

static gboolean
matches (VgChat *chat, const char *query)
{
  g_autofree char *name = g_utf8_casefold (chat_name (chat), -1);

  return strstr (name, query) != NULL;
}

/* Chat types and Chats under their GraySectionCells; searching, the chats that match only */
static void
picker_fill (Picker *k)
{
  g_autoptr (GPtrArray) items = g_ptr_array_new_with_free_func (g_object_unref);
  g_autofree char *query = g_utf8_casefold (gtk_editable_get_text (GTK_EDITABLE (k->entry)), -1);
  guint found = 0;
  VgContactItem *item;

  g_strstrip (query);
  if (!*query)
    {
      item = vg_contact_item_new (VG_CONTACT_SECTION);
      item->text = g_strdup (_("Chat types"));
      g_ptr_array_add (items, item);
      for (guint i = k->include ? 0 : N_INCLUDED; i < (k->include ? N_INCLUDED : G_N_ELEMENTS (types)); i++)
        {
          item = vg_contact_item_new (VG_CONTACT_PICK);
          item->type = g_strdup (types[i].type);
          item->text = g_strdup (_(types[i].name));
          item->checked = span_index (k, &types[i], 0) >= 0;
          g_ptr_array_add (items, item);
        }
      item = vg_contact_item_new (VG_CONTACT_SECTION);
      item->text = g_strdup (_("Chats"));
      g_ptr_array_add (items, item);
    }
  for (guint i = 0; i < k->chats->len; i++)
    {
      VgChat *chat = vg_store_get_chat (vg_app ()->store, g_array_index (k->chats, gint64, i));

      if (!chat || (*query && !matches (chat, query)))
        continue;
      item = vg_contact_item_new (VG_CONTACT_PICK);
      item->chat = chat->id;
      item->status = *query ? NULL : folders_of (chat);
      item->checked = span_index (k, NULL, chat->id) >= 0;
      g_ptr_array_add (items, item);
      found++;
    }
  g_list_store_splice (k->store, 0, g_list_model_get_n_items (G_LIST_MODEL (k->store)), items->pdata, items->len);
  gtk_widget_set_visible (k->empty, *query && !found);
}

static void picker_toggle (Picker *k, const ChatType *type, gint64 chat);

static void
on_span (GtkWidget *button, Picker *k)
{
  Span *s = g_object_get_data (G_OBJECT (button), "vg-span");

  picker_toggle (k, s->type, s->chat);
}

/* GroupCreateSpan: the avatar 32 (a type's drawn), the name 14 sp; a tap takes it off */
static GtkWidget *
span_new (Picker *k, const Span *span)
{
  VgChat *chat = span->type ? NULL : vg_store_get_chat (vg_app ()->store, span->chat);
  const char *name = span->type ? _(span->type->name) : chat ? chat_name (chat) : "";
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 9), *label = gtk_label_new (name), *button, *avatar;
  g_autofree char *line = span->type ? g_strdup_printf ("span:type:%s", span->type->type)
                                     : g_strdup_printf ("span:chat:%" G_GINT64_FORMAT, span->chat);

  if (span->type)
    {
      avatar = g_object_new (VG_TYPE_KIND_AVATAR, NULL);
      VG_KIND_AVATAR (avatar)->type = span->type->type;
    }
  else
    {
      avatar = vg_avatar_new (32);
      if (chat)
        vg_avatar_set_chat (VG_AVATAR (avatar), chat);
    }
  gtk_box_append (GTK_BOX (box), avatar);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 14);
  gtk_widget_add_css_class (label, "vg-chip-name");
  gtk_box_append (GTK_BOX (box), label);
  button = vibeos_pressable_new (box);
  gtk_widget_add_css_class (button, "vg-chip");
  g_object_set_data_full (G_OBJECT (button), "vg-span", g_memdup2 (span, sizeof *span), g_free);
  set_line (button, line);
  g_signal_connect (button, "clicked", G_CALLBACK (on_span), k);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  return button;
}

static void
update_spans (Picker *k)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (k->spans)) && child != k->entry)
    gtk_widget_unparent (child);
  for (guint i = 0; i < k->chosen->len; i++)
    gtk_widget_insert_before (span_new (k, &g_array_index (k->chosen, Span, i)), k->spans, k->entry);
  /* the hint only while there is no span */
  gtk_text_set_placeholder_text (GTK_TEXT (k->entry), k->chosen->len ? "" : _("Search for users and groups..."));
  gtk_widget_queue_resize (k->spans);
}

/* a tap on a row: its span added or taken off, the rows' boxes following; a search ends */
static void
picker_toggle (Picker *k, const ChatType *type, gint64 chat)
{
  GListModel *model = G_LIST_MODEL (k->store);
  int at = span_index (k, type, chat);
  gboolean on = at < 0;

  if (on && !type && chats_chosen (k) >= (guint) k->max)
    {
      g_autofree char *text = g_strdup_printf (_("Sorry, you can't add more than %d chats to a folder. Please create a "
                                                 "new one."), k->max);

      vg_ui_toast (k->page, text);
      return;
    }
  if (on)
    {
      Span s = { type, chat };

      g_array_append_val (k->chosen, s);
    }
  else
    g_array_remove_index (k->chosen, at);
  for (guint i = 0; i < g_list_model_get_n_items (model); i++)
    {
      g_autoptr (VgContactItem) item = g_list_model_get_item (model, i);

      if (item->kind == VG_CONTACT_PICK && (type ? g_strcmp0 (item->type, type->type) == 0 : !item->type && item->chat == chat))
        item->checked = on;
    }
  for (GtkWidget *w = gtk_widget_get_first_child (k->view); w; w = gtk_widget_get_next_sibling (w))
    {
      GtkWidget *row = gtk_widget_get_first_child (w);
      VgContactItem *item = row && VG_IS_CONTACT_ROW (row) ? vg_contact_row_get_item (VG_CONTACT_ROW (row)) : NULL;

      if (item && item->kind == VG_CONTACT_PICK &&
          (type ? g_strcmp0 (item->type, type->type) == 0 : !item->type && item->chat == chat))
        vg_contact_row_update_check (VG_CONTACT_ROW (row), TRUE);
    }
  update_spans (k);
  update_hint (k);
  if (*gtk_editable_get_text (GTK_EDITABLE (k->entry)))
    gtk_editable_set_text (GTK_EDITABLE (k->entry), "");
}

static void
on_pick_activate (GtkListView *view, guint position, Picker *k)
{
  g_autoptr (VgContactItem) item = g_list_model_get_item (G_LIST_MODEL (k->store), position);

  if (item && item->kind == VG_CONTACT_PICK)
    picker_toggle (k, item->type ? type_named (item->type) : NULL, item->chat);
}

static void
on_query (GtkEditable *entry, Picker *k)
{
  picker_fill (k);
}

/* ✓: the chats (in the order chosen) and the types to the folder */
static void
picker_done (Picker *k)
{
  Editor *e = editor_of (k->editor);
  g_autoptr (GArray) ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  int flags = 0;

  for (guint i = 0; i < k->chosen->len; i++)
    {
      Span *s = &g_array_index (k->chosen, Span, i);

      if (s->type)
        flags |= s->type->flag;
      else
        g_array_append_val (ids, s->chat);
    }
  if (e)
    {
      /* the types of the other side as they were */
      for (guint i = 0; i < G_N_ELEMENTS (types); i++)
        if (type_includes (&types[i]) != k->include)
          flags |= e->flags & types[i].flag;
      editor_picked (e, k->include, ids, flags);
    }
  vg_ui_pop (k->page);
}

static void
on_fab (GtkWidget *fab, Picker *k)
{
  picker_done (k);
}

static void
on_setup (GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
  gtk_list_item_set_child (item, vg_contact_row_new ());
}

static void
on_bind (GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
  VgContactItem *it = gtk_list_item_get_item (item);

  vg_contact_row_bind (VG_CONTACT_ROW (gtk_list_item_get_child (item)), it);
  gtk_list_item_set_activatable (item, it->kind == VG_CONTACT_PICK);
}

static void
on_unbind (GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
  vg_contact_row_unbind (VG_CONTACT_ROW (gtk_list_item_get_child (item)));
}

static void
on_max (VgEvent *answer, gpointer owner)
{
  Picker *k = picker_of (owner);
  JsonObject *o = answer->json ? json_node_get_object (answer->json) : NULL;

  if (k && o && g_strcmp0 (answer->type, "optionValueInteger") == 0 && vg_json_int (o, "value") > 0)
    {
      k->max = (int) vg_json_int (o, "value");
      update_hint (k);
    }
}

/* the chats the account has (the main list's, then the archive's), but secret chats */
static GArray *
all_chats (void)
{
  GArray *ids = g_array_new (FALSE, FALSE, sizeof (gint64));

  for (int list = VG_LIST_MAIN; list >= VG_LIST_ARCHIVE; list--)
    {
      GListModel *model = G_LIST_MODEL (vg_store_get_list (vg_app ()->store, list));

      for (guint i = 0; i < g_list_model_get_n_items (model); i++)
        {
          g_autoptr (VgChat) chat = g_list_model_get_item (model, i);

          if (chat->kind != VG_CHAT_SECRET && !has_id (ids, chat->id))
            g_array_append_val (ids, chat->id);
        }
    }
  return ids;
}

/* the field kept in sight as the spans grow (requestChildRectangleOnScreen): it is always the last */
static void
on_spans_changed (GtkAdjustment *adjustment, gpointer data)
{
  gtk_adjustment_set_value (adjustment, gtk_adjustment_get_upper (adjustment) - gtk_adjustment_get_page_size (adjustment));
}

static void
picker_open (Editor *e, gboolean include)
{
  Picker *k = g_new0 (Picker, 1);
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();
  GtkWidget *body, *scroll, *list, *overlay, *box;
  JsonObject *req;

  k->include = include;
  k->max = MAX_CHATS;
  k->editor = g_object_ref (e->page);
  k->chosen = g_array_new (FALSE, FALSE, sizeof (Span));
  k->chats = all_chats ();
  /* the spans it starts with: the side's types, then its chats */
  for (guint i = include ? 0 : N_INCLUDED; i < (include ? N_INCLUDED : G_N_ELEMENTS (types)); i++)
    if (e->flags & types[i].flag)
      {
        Span s = { &types[i], 0 };

        g_array_append_val (k->chosen, s);
      }
  for (guint i = 0; i < (include ? e->in : e->out)->len; i++)
    {
      Span s = { NULL, g_array_index (include ? e->in : e->out, gint64, i) };

      if (vg_store_get_chat (vg_app ()->store, s.chat))
        g_array_append_val (k->chosen, s);
    }

  body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (body, "tg-folder-picker");
  /* the spans and the field, at most 144 dp before they scroll */
  k->spans = g_object_new (VG_TYPE_SPANS, NULL);
  gtk_widget_add_css_class (k->spans, "tg-folder-spans");
  k->entry = gtk_text_new ();
  gtk_text_set_placeholder_text (GTK_TEXT (k->entry), _("Search for users and groups..."));
  gtk_accessible_update_property (GTK_ACCESSIBLE (k->entry), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("Search for users and groups..."), -1);
  gtk_widget_set_parent (k->entry, k->spans);
  VG_SPANS (k->spans)->entry = k->entry;
  g_signal_connect (k->entry, "changed", G_CALLBACK (on_query), k);
  scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), 144);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), k->spans);
  g_signal_connect (gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (scroll)), "changed",
                    G_CALLBACK (on_spans_changed), NULL);
  gtk_box_append (GTK_BOX (body), scroll);

  /* the list, the header's shadow drawn over its top (drawHeaderShadow at the spans' foot) */
  k->store = g_list_store_new (VG_TYPE_CONTACT_ITEM);
  g_signal_connect (factory, "setup", G_CALLBACK (on_setup), NULL);
  g_signal_connect (factory, "bind", G_CALLBACK (on_bind), NULL);
  g_signal_connect (factory, "unbind", G_CALLBACK (on_unbind), NULL);
  k->view = gtk_list_view_new (GTK_SELECTION_MODEL (gtk_no_selection_new (G_LIST_MODEL (g_object_ref (k->store)))),
                               factory);
  gtk_widget_add_css_class (k->view, "vg-contact-list");
  gtk_list_view_set_single_click_activate (GTK_LIST_VIEW (k->view), TRUE);
  g_signal_connect (k->view, "activate", G_CALLBACK (on_pick_activate), k);
  list = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (list), k->view);
  overlay = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (overlay), list);
  k->empty = gtk_label_new (_("No results"));
  gtk_widget_add_css_class (k->empty, "tg-folder-empty");
  gtk_widget_set_valign (k->empty, GTK_ALIGN_CENTER);
  gtk_widget_set_visible (k->empty, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), k->empty);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), vg_tg_header_shadow_new ());
  gtk_widget_set_vexpand (overlay, TRUE);
  gtk_box_append (GTK_BOX (body), overlay);

  box = vg_ui_page_new (include ? _("Include Chats") : _("Exclude Chats"), TRUE, body, &k->bar);
  k->fab = vg_tg_fab_new ("floating_check", NULL, 24, _("Next"));
  g_signal_connect (k->fab, "clicked", G_CALLBACK (on_fab), k);
  k->page = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (k->page), box);
  gtk_widget_set_halign (k->fab, GTK_ALIGN_END);
  gtk_widget_set_valign (k->fab, GTK_ALIGN_END);
  gtk_widget_set_margin_end (k->fab, FAB_RIGHT);
  gtk_widget_set_margin_bottom (k->fab, FAB_BOTTOM);
  gtk_overlay_add_overlay (GTK_OVERLAY (k->page), k->fab);
  gtk_widget_add_css_class (k->page, "vg-page");
  g_object_set_data_full (G_OBJECT (k->page), "vg-folders-picker", k, picker_free);

  update_spans (k);
  update_hint (k);
  picker_fill (k);
  req = vg_req ("getOption");
  json_object_set_string_member (req, "name", "chat_folder_chosen_chat_count_max");
  vg_td_send (td (), req, on_max, k->page);
  vg_ui_push (e->page, k->page);
}

/* ======== Settings' and the tests' ======== */

gboolean
vg_folders_page_open (GtkWidget *page, const char *what)
{
  GtkWidget *setup;

  if (g_str_equal (what, "folders") || g_str_equal (what, "folders-new"))
    {
      setup = vg_folders_page_new ();
      vg_ui_push (page, setup);
      if (g_str_equal (what, "folders-new"))
        vg_ui_push (page, editor_new (0, NULL));
      return TRUE;
    }
  return FALSE;
}

gboolean
vg_folders_step (GtkWidget *window, const char *what)
{
  GtkWidget *top = vg_window_get_top_page (window), *widget;
  Editor *e = editor_of (top);
  Picker *k = picker_of (top);

  if (!top)
    return FALSE;
  if (g_str_has_prefix (what, "tap:") || g_str_has_prefix (what, "hold:"))
    {
      gboolean hold = g_str_has_prefix (what, "hold:");

      widget = keyed (top, strchr (what, ':') + 1);
      if (!widget)
        return FALSE;
      g_signal_emit_by_name (widget, hold ? "long-pressed" : "clicked");
      return TRUE;
    }
  if (g_str_has_prefix (what, "name:") && e)
    {
      gtk_editable_set_text (GTK_EDITABLE (e->name), what + 5);
      return TRUE;
    }
  if (g_str_equal (what, "done") && e)
    {
      if (!vg_tg_action_bar_get_done_active (VG_TG_ACTION_BAR (e->bar)))
        return FALSE;
      editor_save (e);
      return TRUE;
    }
  if (g_str_has_prefix (what, "pick:") && k)
    {
      const char *arg = what + 5;

      if (g_str_has_prefix (arg, "type:") && type_named (arg + 5))
        picker_toggle (k, type_named (arg + 5), 0);
      else if (g_str_has_prefix (arg, "chat:"))
        picker_toggle (k, NULL, g_ascii_strtoll (arg + 5, NULL, 10));
      else
        return FALSE;
      return TRUE;
    }
  if (g_str_has_prefix (what, "search:") && k)
    {
      gtk_editable_set_text (GTK_EDITABLE (k->entry), what + 7);
      return TRUE;
    }
  if (g_str_equal (what, "ok") && k)
    {
      picker_done (k);
      return TRUE;
    }
  return FALSE;
}

char *
vg_folders_describe (GtkWidget *window)
{
  GtkWidget *top = vg_window_get_top_page (window);
  Editor *e = editor_of (top);
  Picker *k = picker_of (top);
  GString *out;

  if (!top || (!setup_of (top) && !e && !k))
    return NULL;
  out = g_string_new (NULL);
  if (e)
    g_string_append_printf (out, "title:%s\ndone:%d\nname:%s\nleft:%s\n",
                            vg_tg_action_bar_get_title (VG_TG_ACTION_BAR (e->bar)),
                            vg_tg_action_bar_get_done_active (VG_TG_ACTION_BAR (e->bar)), e->name_now,
                            gtk_label_get_text (GTK_LABEL (e->left)));
  if (k)
    {
      GListModel *model = G_LIST_MODEL (k->store);

      g_string_append_printf (out, "title:%s\nsubtitle:%s\nplaceholder:%s\n",
                              vg_tg_action_bar_get_title (VG_TG_ACTION_BAR (k->bar)), k->subtitle,
                              gtk_text_get_placeholder_text (GTK_TEXT (k->entry)));
      collect_lines (k->spans, out);
      for (guint i = 0; i < g_list_model_get_n_items (model); i++)
        {
          g_autoptr (VgContactItem) item = g_list_model_get_item (model, i);

          if (item->kind == VG_CONTACT_SECTION)
            g_string_append_printf (out, "section:%s\n", item->text);
          else if (item->type)
            g_string_append_printf (out, "row:type:%s:%d\n", item->type, item->checked);
          else
            {
              VgChat *chat = vg_store_get_chat (vg_app ()->store, item->chat);

              g_string_append_printf (out, "row:chat:%" G_GINT64_FORMAT ":%s:%s:%d\n", item->chat,
                                      chat ? chat_name (chat) : "", item->status ? item->status : "", item->checked);
            }
        }
      if (gtk_widget_get_visible (k->empty))
        g_string_append (out, "empty\n");
      return g_string_free (out, FALSE);
    }
  collect_lines (top, out);
  return g_string_free (out, FALSE);
}
