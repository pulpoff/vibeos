/* VibeOS Launcher 2: what the home screen, the dock and the app drawer share. Everything is laid out in device pixels from
 * logical ones (dp (): 1 logical px = 3 device px on the S10e). The grid, the icons' size, the home labels and the
 * drawer's search pill are settings (vibeos.Shell; main.c). */
#pragma once

#include <gio/gdesktopappinfo.h>
#include <glib/gi18n.h>
#include <stdbool.h>

#include "gfx.h"
#include "labels.h"
#include "model.h"
#include "spongy.h"
#include "text.h"
#include "wl.h"

/* ---- geometry (dp unless named _PX) ----------------------------------------------------------------------------- */

#define STATUS_BAR_DP            (116 / 3.0)   /* the shell's status bar, as tall as the cutout makes it */
#define NAV_GESTURE_DP           32            /* the bottom strip the shell's swipe up starts in */
#define DOCK_SLOTS               5             /* the dock's cells, whatever the pages' grid */
#define GRID_MAX                 8             /* the most columns or rows a home or drawer grid has (layout_read) */
#define ICON_DP                  56            /* × desktop-icon-scale / drawer-icon-scale */
#define WS_SIDE_DP               8             /* cell box x: in from each side */
#define WS_TOP_DP                (32 / 3.0)    /* cell box y: below the status bar */
#define WS_CONTENT_DP            85            /* icon + gap + label box: (cell − this)/2 is the icon's top in a cell */
#define LABEL_BASELINE_DP        74.5          /* below the icon's top */
#define LABEL_SP                 12
/* the labels' room in a column of the 5-column grid on a 360 px wide phone; another grid's columns add or take what
 * their width differs by (home_label_width, drawer_label_width) */
#define LABEL_HOME_MAX_DP        52            /* "Play St…" fits, "Play Sto…" does not */
#define LABEL_DRAWER_MAX_DP      54.6          /* "Calculat…" fits, "Messagi…" does not */
#define LABEL_REF_COLS           5
#define HOTSEAT_DP               104           /* the dock: the icon and the room below it */
#define HOTSEAT_CELL_DP          63
#define PAGE_IND_DP              24
#define PAGE_DOT_DP              6
#define PAGE_DOT_GAP_DP          4

/* A tablet (a smallest width of 600 dp or more), as Android 17's launcher lays out the Galaxy Tab S5e: a 6 x 5 grid by
 * default and a 6-cell dock, both centred, their columns a fixed pitch apart; larger icons and labels; the rows a
 * fixed pitch apart from a first row at a fixed height, the dock and the page dots a fixed height above the bottom.
 * Landscape and portrait each have their own. */
#define TABLET_SW_DP             600
/* a TV's home screen (vibeos-launcher --external) is the landscape grid below at the Tab S5e's height in dp: on a
 * 1080p TV a dp is 1.35 px, on a 4K one 2.7 */
#define TV_HEIGHT_DP             800.0
#define TV_SIDE_DP               48            /* the grid's least room at a TV's sides */
#define TV_DOTS_GAP_DP           8             /* and between its last row's labels and the page dots */
#define TAB_STATUS_BAR_DP        28
#define TAB_COLS                 6
#define TAB_ROWS                 5
#define TAB_DOCK_SLOTS           6
#define TAB_ICON_DP              60
#define TAB_LABEL_SP             14
#define TAB_LABEL_BASELINE_DP    80.25         /* below the icon's top */
#define TAB_CONTENT_DP           85            /* icon, gap and label: the icon's top in a cell is (pitch − this)/2 */
typedef struct {
  float pitch_x, pitch_y;          /* from one column / row to the next */
  float first_icon_top;            /* the first row's icons' top */
  float dock_above_bottom;         /* the dock's icons' bottom above the screen's */
  float dots_above_bottom;         /* the page dots' centre above the screen's bottom */
  float label_max;                 /* a label's room */
} TabletGrid;
static const TabletGrid TABLET_LAND = { 184, 120, 58, 40.5f, 112, 120 };
static const TabletGrid TABLET_PORT = { 118, 184, 159.5f, 76.5f, 148, 102 };

/* A tablet's drawer, as Android 17's launcher lays it out on the Galaxy Tab S5e: a sheet of its own width, centred,
 * under the status bar, opaque over the grey scrim and nothing blurred; the search pill and the cells in from its
 * sides, 6 columns sharing its width between the insets, the rows a fixed pitch apart. The pill, the list's top and
 * a label's baseline below its icon are the same either way the screen is turned. */
typedef struct {
  float sheet_w;                   /* the sheet's width */
  float search_side;               /* the search pill in from the sheet's sides */
  float first_icon_top;            /* the first row's icons' top below the list's */
  float row;                       /* from one row to the next */
} TabletDrawer;
static const TabletDrawer TAB_DRAWER_LAND = { 868, 19.5f, 72.5f, 142 };
static const TabletDrawer TAB_DRAWER_PORT = { 648, 21, 80.5f, 158 };
#define TAB_DRAWER_COLS          6
#define TAB_SEARCH_TOP_DP        28
#define TAB_LIST_TOP_DP          74.5
#define TAB_LIST_SIDE_DP         16            /* the cells in from the sheet's sides */
#define TAB_LIST_LABEL_BASELINE_DP 78          /* below the icon's top */
#define TAB_LABEL_SIDE_DP        8             /* a label's room: its cell less this on each side */

#define WALLPAPER_ZOOM           1.10f         /* the wallpaper at home, about the screen centre */
#define CONTENT_SCALE            0.97f         /* workspace + dock behind the drawer and behind a launch */

/* the drawer sheet, its handle, search pill and list (from the sheet's top) */
#define SHEET_RADIUS_DP          28
#define HANDLE_W_DP              32
#define HANDLE_H_DP              4
#define HANDLE_TOP_DP            16
#define SEARCH_TOP_DP            34
#define SEARCH_H_DP              52            /* every search bar's in VibeOS, a tablet's too */
#define SEARCH_SIDE_DP           4.5
/* on a screen wider than this a search field is no wider than a phone's (libvibeos's VIBEOS_SEARCH_WIDE_WINDOW and
 * VIBEOS_SEARCH_FIELD_MAX): the drawer's pill is a phone's in the middle of the sheet */
#define SEARCH_WIDE_SCREEN_DP    720
#define SEARCH_FIELD_MAX_DP      360
#define SEARCH_TEXT_SP           16            /* the hint and the query */
#define LIST_TOP_DP              90            /* the list's window starts here */
                                               /* … or at SEARCH_TOP_DP without the search pill */
#define LIST_ICON_TOP_DP         (77 / 3.0)    /* first icon below the list's top */
#define LIST_ROW_DP              120           /* a cell and the space between rows */
#define LIST_LABEL_BASELINE_DP   (231.5 / 3.0)
#define FASTSCROLL_W_DP          (20 / 3.0)
#define FASTSCROLL_H_DP          52
#define FASTSCROLL_END_DP        (1 / 3.0)
#define FASTSCROLL_TOP_DP        (37 / 3.0)    /* thumb at rest, below the list's top */

typedef struct {
  char        *id;
  GAppInfo    *info;
  GfxTex      *icon;              /* NULL until the icon thread drew it */
  Label        label;             /* the home label */
  Label        dlabel;            /* the drawer label */
  bool         hidden;            /* its window is growing out of it */
  char        *splash_icon;       /* the icon drawn at the splash's size (a cached PNG), or NULL: the theme's */
  bool         icon_missing;      /* drawn with the generic icon, the app's own not found: looked for again as the
                                   * apps change (its file can come after the app's entry, 12-15) */
  guint8      *mirror;            /* its icon's reflection on the Space look's dock tray (tray.h) */
  GfxTex      *mirror_tex;        /* … once the tray drew it */
} Tile;

/* the icon pressed under a finger: 1 → 1.1 in 200 ms (t²) on down, back with 1 − (1 − t)² */
typedef struct {
  Tile   *tile;
  double  t0;
  float   from, to;
  bool    up;
} Press;

typedef struct {
  Wl          *wl;
  int          W, H;
  double       dp;
  bool         tablet;            /* a smallest width of TABLET_SW_DP or more, whichever way it is turned */
  float        status_dp;         /* the shell's status bar: STATUS_BAR_DP, a tablet's TAB_STATUS_BAR_DP */
  double       now;               /* ms, the frame being drawn */
  GHashTable  *tiles;             /* id -> Tile* */
  GPtrArray   *sorted;            /* Tile*, the drawer's A→Z order */
  Model       *model;               /* the home pages' grid is the model's (cols × rows) */
  GSettings   *settings;
  /* the rest of Settings' Home screen layout (main.c layout_read) */
  int          drawer_cols;
  float        icon_dp, drawer_icon_dp;   /* ICON_DP × the scale keys; home.c and drawer.c fit them to their cells */
  bool         labels;            /* the app names under the home screen's icons */
  bool         search;            /* the drawer's search pill */
  TextFont    *label_font;        /* the labels' font at a font size of 1 */
  double       font_scale;        /* the system's Font size the labels follow (labels.h) */
  Press        press;
  GDBusConnection *bus;

  /* launch: the content shrinks to 0.97 while the window grows out of an icon */
  double       launch_t0;         /* 0: none */
  bool         launch_from_drawer;

  /* vibeos-launcher --external: the home screen on a TV plugged into the phone (the shell's tvhome.js). The phone's
   * home and dock as they are, never written (the phone's launcher is their only editor), on a tablet's landscape
   * grid; a mouse (hover, right click for the menu, the wheel) and a keyboard (type to search, arrows, Enter, Esc);
   * no swipes from the shell, no haptics, no on-screen keyboard, no wallpaper following the phone's tilt */
  bool         external;
  Tile        *hover;             /* the icon under the mouse, drawn a little larger */
} Vibeos;

extern Vibeos N;

static inline float dp (double v) { return (float) (v * N.dp); }

/* tiles.c */
void   tiles_load        (int cols, int rows);         /* the apps, their labels, the home layout, the icon thread */
void   tiles_reload_layout (int cols, int rows);       /* the home layout read again (a TV's, as the phone changes it) */
bool   tiles_sync        (void);                       /* the apps again: installed, removed, changed */
void   tiles_reload_icons (void);                      /* every icon again, for new icon settings */
void   tiles_relabel     (void);                       /* every label again, for another grid */
void   tiles_language_changed (void);                  /* every label again, in a new language, sorted again */
void   tiles_font_changed (void);                      /* every label again, in the font picked */
int    tiles_icon_px     (void);                       /* the size the icons are drawn at */
Tile  *tiles_get         (const char *id);
GHashTable *tiles_apps   (void);                       /* id -> GAppInfo, as model_reconcile takes them */
void   tile_draw_icon    (Tile *t, float x, float y, float size, float alpha);
float  press_scale       (Tile *t);                    /* this tile's press scale now */
/* a TV's mouse over a tile (N.hover): the box behind it, its icon and label inside x, y, w, h */
void   tile_hover_draw   (float x, float y, float w, float h);
bool   press_animating   (void);
void   press_down        (Tile *t);
void   press_up          (void);
void   tile_launch       (Tile *t, float x, float y, float size, bool from_drawer);
/* the app's window growing out of a rect (a widget's), its icons left showing */
void   tile_launch_rect  (Tile *t, float x, float y, float w, float h);
float  launch_content_scale (void);                    /* the home content's scale while a launch runs */
void   label_draw        (TextLayout *l, float x, float y, GfxColor c, bool shadow);
void   haptic            (const char *event);              /* feedbackd: HAPTIC_LONG_PRESS, HAPTIC_TICK */
#define HAPTIC_LONG_PRESS "window-close"
#define HAPTIC_TICK       "button-released"

/* home.c */
void   home_layout       (void);
void   home_draw         (float content_scale);          /* pages + widgets + dock + page dots */
bool   home_frame        (void);                         /* animations; true while moving */
bool   home_touch_down   (float x, float y, double t);
void   home_touch_move   (float x, float y, double t, bool *vertical);
void   home_touch_up     (float x, float y, double t);
void   home_touch_cancel (double t);
float  home_stretch      (void);                         /* the horizontal edge stretch amount */
Tile  *home_tile_at      (float x, float y, float *ix, float *iy, ModelPos *pos);
/* the widget at x, y on the screen (the pages at rest) and its box there; its app opened out of that box */
ModelWidget *home_widget_at (float x, float y, float r[4]);
void   home_open_widget  (ModelWidget *w, const float r[4]);
void   home_model_changed (void);                        /* icons added or taken away: the pages reflowed */
bool   home_icon_rect    (const char *id, float r[4]);
/* for a drag. "page" -1 is the dock; a page's cells are in the strip's coordinates (page p from x = p·pitch, before
 * the scroll and the spring-loaded shrink), the dock's on the screen; a page's index is the model's */
void   home_to_screen    (float x, float y, float *sx, float *sy);
void   home_from_screen  (float sx, float sy, float *x, float *y);
float  home_spring_scale (void);
float  home_icon_size    (void);                         /* px, the pages' and the dock's icons */
float  home_label_width  (void);                         /* px */
void   home_label_room   (LabelRoom *room);              /* a home label's room, px (labels.h) */
int    home_n_pages      (void);                         /* with the extra page */
int    home_page         (void);
bool   home_snapping     (void);
bool   home_dragging     (void);                         /* a finger moves the pages */
void   home_snap         (int page, double ms);          /* ms 0: the scroller's 750 */
void   home_set_extra_page (bool on);
int    home_page_at      (float x);
void   home_card         (int page, float r[4]);         /* the page's cell area */
int    home_cells        (int page);
void   home_grid         (int *cols, int *rows);
void   home_cell_grid    (int page, int index, int *col, int *row);
void   home_cell_box     (int page, int index, float r[4]);
void   home_icon_pos     (int page, int index, float *x, float *y);
int    home_cell_nearest (int page, float x, float y);   /* the cell nearest x, y (a widget's too) */
/* w × h cells from col, row of a page: their box in the strip's coordinates (false: no rectangle on a TV's grid) */
bool   home_span_box     (int page, int col, int row, int w, int h, float r[4]);
void   home_cell_size    (float *w, float *h);           /* px */
bool   home_cell_at      (int page, float x, float y, int *col, int *row);
bool   home_in_dock      (float sx, float sy);
int    home_dock_nearest (float sx);
float  home_dock_top     (void);                         /* the hotseat's top, px */
float  home_page_left    (int page);                     /* the page's left edge in the strip */
void   home_tidy_pages   (void);
/* a TV's keyboard on the home screen: the arrows move a focus over the current page's cells and the dock (and on
 * to the next page at a side), Enter opens the app in focus, Page Up and Page Down turn the pages (true: the key was
 * taken); the mouse moving takes the focus away */
bool   home_focus_key    (guint32 keysym);
void   home_focus_off    (void);

/* nav.c: gesture navigation, the launcher's half (the shell drives it over D-Bus) */
void   nav_init          (void);
bool   nav_frame         (void);                         /* true while the home reveal runs */
float  nav_depth         (void);                         /* the depth an app over the launcher puts on it */
bool   nav_blurs         (void);                         /* that depth blurs (not during the reveal) */
float  nav_home_scale    (void);                         /* the workspace and dock's scale and alpha */
float  nav_home_alpha    (void);
float  nav_home_ty       (void);                         /* … and how far down it is moved */
float  nav_scrim_alpha   (void);                         /* back's scrim over it all: black at this alpha */
float  nav_scrim_blur    (void);                         /* … over a blur of this radius (px) */
void   nav_drawer        (bool open);                    /* tell the shell the drawer opened or closed */
void   nav_icons_changed (void);                         /* the page or the dock's icons moved */
void   nav_shell_call    (const char *method, GVariant *args);   /* vibeos.Shell's method, not waited for */
void   nav_shown         (guint64 frame);                /* that frame is on screen (wl's shown) */
void   nav_back          (void);                         /* Back: what is open over the home closes */

/* drawer.c */
void   drawer_layout     (void);
void   drawer_language_changed (void);                   /* the search's texts again, in a new language */
void   drawer_font_changed (void);                       /* the search's texts again, in the font picked */
float  drawer_progress   (void);                         /* f: 0 home, 1 all apps */
bool   drawer_frame      (void);
void   drawer_draw       (void);
bool   drawer_cover      (float r[4]);                   /* the screen rect the sheet covers whole this frame */
bool   drawer_is_open    (void);
/* a drag handed over from home (finger moved up past the slop); y_down is where it went down */
void   drawer_drag_begin (float y_down, float y, double t);
bool   drawer_touch_down (float x, float y, double t);       /* false: not the drawer's */
void   drawer_touch_move (float x, float y, double t);
void   drawer_touch_up   (float x, float y, double t);
void   drawer_touch_cancel (double t);
void   drawer_close_now  (void);
void   drawer_back       (void);                         /* close on back: 200 ms ACCELERATE */
void   drawer_open       (void);                         /* open it as a settle from where it is */
void   drawer_close_for_drag (void);
/* the tile under a finger held still on the list (a long press), and its icon box; NULL when it scrolled */
Tile  *drawer_hold_tile  (float x, float y, float *ix, float *iy);
bool   drawer_dragging   (void);
float  drawer_icon_size  (void);                         /* px */
float  drawer_label_width (void);                        /* px */
void   drawer_label_room (LabelRoom *room);              /* a drawer label's room, px (labels.h) */
/* the drawer's search pill: text typed into it from the on-screen keyboard (text-input-v3's
 * commit and delete, in bytes) or a hardware keyboard (a key with its xkb keysym and text) */
bool   drawer_search_key (guint32 keysym, const char *utf8);   /* true: the field took the key */
void   drawer_search_text (const char *utf8);
void   drawer_search_erase (int before, int after);
void   drawer_search_submit (void);                       /* Enter: the first app found opens */
bool   drawer_search_back (void);                         /* back leaves a search first: true when it did */
/* a TV's: a character typed anywhere opens the drawer with it in the search (false: not a character); the wheel
 * over the open drawer's list (px down); the tile under the mouse in the open drawer, NULL for none */
bool   drawer_type       (const char *utf8);
void   drawer_scroll     (float dy);
Tile  *drawer_tile_at    (float x, float y, float *ix, float *iy);
/* the swipe up from the bar while the drawer is open: home (false from down: not the drawer's) */
bool   drawer_home_down  (float x, float y, double t);
void   drawer_home_move  (float x, float y, double t);
bool   drawer_home_up    (float x, float y, double t);   /* true: it goes home */
void   drawer_home_cancel (double t);

/* main.c: the shell took the finger (a back swipe began over the launcher): drop it, as on a touch cancel */
void   touch_drop        (void);

/* popup.c: the long-press menus (an icon's, the wallpaper's options) */
void   popup_open_icon   (Tile *t, ModelPos pos, bool from_drawer, float ix, float iy, float isz);
void   popup_open_options (float x, float y);
/* a widget's menu, over its frame (top: the frame's top; bottom: its bottom, if it goes below) */
void   popup_open_widget (const char *id, bool settings, float cx, float top, float bottom);
bool   popup_is_open     (void);                         /* open, not closing: a touch goes to it */
bool   popup_showing     (void);                         /* open or closing: its icon's tile is in use */
void   popup_close       (void);
void   popup_font_changed (void);                        /* the next menu in the font picked */
void   popup_close_now   (void);
bool   popup_frame       (void);
void   popup_draw        (void);
void   popup_touch_down  (float x, float y);
void   popup_touch_move  (float x, float y);
void   popup_touch_up    (float x, float y);
void   popup_touch_cancel (void);
GfxTex *svg_texture      (const char *svg, int px);
void   home_remove_icon  (const char *id, ModelPos pos);   /* Remove: this copy, or the app off the home screen */
void   home_unhide       (const char *id);

/* drag.c: moving an icon (drag and drop) */
void   drag_hold         (Tile *t, ModelPos from, bool from_drawer, float ix, float iy, float down_x, float down_y);
bool   drag_holding      (void);                         /* a held icon, or a drag: the finger is the drag's */
void   drag_move         (float x, float y);
void   drag_up           (float x, float y);
void   drag_cancel       (bool now);                     /* now: no 500 ms before the workspace comes back */
bool   drag_busy         (void);                         /* landing or the workspace coming back: touches wait */
void   drag_language_changed (void);                     /* the drop bar's words again, in a new language */
void   drag_font_changed (void);                         /* the drop bar in the font picked when it next shows */
void   drag_hurry        (void);
bool   drag_frame        (void);
float  drag_spring       (void);                         /* 0 normal .. 1 zoomed out for the drop, eased */
int    drag_over_page    (void);                         /* the page under the drag, or -1 */
bool   drag_hides        (int page, int index);
void   drag_offset       (int page, int index, float *dx, float *dy);
void   drag_draw_cells   (int page);                     /* the drop preview, in the page's coordinates */
void   drag_draw_scrim   (void);                         /* over the wallpaper, under the workspace */
void   drag_draw         (void);                         /* the drop bar and the drag view */
Tile  *drag_drawer_tile  (void);                         /* the drawer's icon being held or dragged */
/* the drop bar, for a widget's drag too: Remove, or Cancel (cancel) for one from the picker */
void   drag_bar_draw     (float alpha, bool hover, bool cancel);
bool   drag_bar_hit      (float x, float y, bool cancel);
void   drag_bar_glyph    (bool cancel, float *x, float *y);     /* the X's centre */
float  drag_zoom_out     (float t);                      /* the spring-loaded zoom's curve */

/* widget-draw.c: the widgets' faces, in a rect of the screen (or the strip); what they show kept up to date */
void   wdraw_init        (void);
void   wdraw             (const char *id, const char *kind, const char *style, float x, float y, float w, float h,
                          float alpha);
bool   wdraw_tap         (const char *id, const char *kind, float tx, float ty, float x, float y, float w, float h);
void   wdraw_tick        (void);                         /* the minute: the clocks and the month again */
void   wdraw_shown       (bool shown);                   /* the home shown again, or hidden */
void   wdraw_added       (void);                         /* a widget put on the home */
/* the home's look: VibeOS's, or Business's or Space's while the UI is (vibeos.Theme ui-theme) or the icon pack is */
typedef enum { WDRAW_LOOK_VIBEOS, WDRAW_LOOK_BUSINESS, WDRAW_LOOK_SPACE } WdrawLook;
WdrawLook wdraw_look     (void);
const char *wdraw_look_name (void);                      /* "business", "space", or NULL for VibeOS's */
/* of three, the one for the home's look */
#define WDRAW_LOOK_PICK(vibeos, business, space) \
  (wdraw_look () == WDRAW_LOOK_BUSINESS ? (business) : wdraw_look () == WDRAW_LOOK_SPACE ? (space) : (vibeos))
void   wdraw_texts_changed (void);                       /* a new language or font */
/* the clocks and the month at `now` from now on, as at the minute, instead of the time (NULL: the time again); for a
 * script's clock step (main.c) */
void   wdraw_clock_set   (GDateTime *now);

/* wedit.c: putting widgets on the home, moving, resizing and removing them */
bool   wedit_hides       (const ModelWidget *w);         /* it is being dragged, not drawn in its cells */
void   wedit_span        (const ModelWidget *w, int *col, int *row, int *ww, int *hh);   /* as being resized */
void   wedit_offset      (int page, int index, float *dx, float *dy);     /* an icon moving aside for a widget */
void   wedit_draw_page   (int page);                     /* the outline of a drop, the resize frame (the strip's) */
void   wedit_draw        (void);                         /* the drag view, the picker, the chooser, the snackbar */
bool   wedit_frame       (void);                         /* animations: true while moving */
float  wedit_spring      (void);                         /* a widget's drag zooms the workspace out as an icon's does */
float  wedit_scrim       (void);
/* a long press on a widget: lifted, its menu over it; a move past the slop drags it, a release shows its frame */
void   wedit_hold        (ModelWidget *w, const float r[4], float x, float y);
bool   wedit_holding     (void);                         /* held or dragged: the finger is the drag's */
void   wedit_move        (float x, float y);
void   wedit_up          (float x, float y);
void   wedit_cancel      (bool now);
bool   wedit_busy        (void);                         /* landing or the workspace coming back */
/* a touch going down: true when the editing takes it (the picker, the chooser, a frame's handle, the snackbar);
 * anything else of it that shows and the touch is outside of goes */
bool   wedit_touch_down  (float x, float y, double t);
void   wedit_touch_move  (float x, float y, double t);
void   wedit_touch_up    (float x, float y, double t);
void   wedit_touch_cancel (double t);
void   wedit_hold_timeout (float x, float y);             /* a long press on what wedit_touch_down took */
bool   wedit_back        (void);                          /* back: true when it closed something of the editing */
bool   wedit_showing     (void);                          /* the picker or the chooser over the home */
void   wedit_picker_open (void);
void   wedit_remove      (const char *id);                /* the widget's menu: Remove */
/* an icon's Remove done (popup.c home_remove_icon): the snackbar, its Undo putting it back at `pos` (`hidden`: the app
 * went into hidden-from-home; `page_dropped`: its page, left empty, goes) */
void   wedit_icon_removed (const char *id, ModelPos pos, bool hidden, bool page_dropped);
void   wedit_settings    (const char *id);                /* the widget's menu: Settings (its style) */
void   wedit_close_all   (void);                          /* everything of the editing gone at once */
void   wedit_texts_changed (void);
