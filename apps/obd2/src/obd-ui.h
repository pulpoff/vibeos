/* What every screen of the app shares: the app's one window and its pages, the connection, the snackbar, the pages'
 * bars and ⋮ menus, values in the user's units, and the sensors a page reads while it shows. */
#pragma once

#include <gtk/gtk.h>
#include <vibeos.h>

#include "obd-session.h"
#include "obd-store.h"

G_BEGIN_DECLS

typedef struct {
  GtkApplication *app;
  GtkWidget      *window, *stack, *snackbar;
  ObdSession     *session;
  VibeosLayout   *layout;
  guint           inhibit;
  gboolean        inhibit_recording;
} ObdApp;

extern ObdApp *obd;

void        obd_toast          (const char *text);
/* text to read in a page that scrolls, for a finger: a touch never selects it (GTK's selectable label claims a touch as
 * it lands, which cancels the page's scroll, so a swipe on it selected instead of scrolling); a long press copies it
 * all ("Copied"); a mouse still selects it. For a GtkLabel. */
void        obd_copyable_label (GtkWidget *label);
/* the same for a log in a GtkScrolledWindow: `view` (a GtkTextView, not editable) takes no touch or click, so a swipe
 * on it scrolls `scroller`; a long press on `scroller` copies the whole log ("Copied") */
void        obd_copyable_log   (GtkWidget *scroller, GtkWidget *view);
/* a page: a bar titled `title` with the back arrow, which closes it, and `content` under it (scrolled if `scroll`) */
GtkWidget  *obd_page_new       (const char *title, GtkWidget *content, gboolean scroll, VibeosTopBar **bar);
/* the scroller a page made by obd_page_new (`scroll`) has its content in */
GtkWidget  *obd_page_scroller  (GtkWidget *page);
void        obd_push           (GtkWidget *page);
void        obd_pop            (void);

/* the ⋮ at the end of `bar`: `fill` puts the page's rows in before About */
typedef void (*ObdMenuFill) (VibeosMenu *menu, gpointer data);
GtkWidget  *obd_add_menu       (VibeosTopBar *bar, ObdMenuFill fill, gpointer data);
/* an icon button on `bar`, named for screen readers */
GtkWidget  *obd_add_action     (VibeosTopBar *bar, const char *icon, const char *label, GCallback callback,
                                gpointer data);
/* A Font Awesome glyph fills its whole box, a Material one (libvibeos's ⋮, refresh, back arrow) about two thirds of
 * it: at this size an icon button's Font Awesome glyph is drawn as large as the other apps' Material glyphs at their
 * 24 px (16 dp: refresh 16x16, ⋮ 16 high, add 14x14), in the button's usual 48 dp. */
#define OBD_FA_BUTTON_SIZE 16
/* `button` (vibeos_icon_button_new, vibeos_top_bar_add_action) with a Font Awesome glyph: drawn at that size */
void        obd_fa_button      (GtkWidget *button);
void        obd_show_about     (GtkWidget *from);

/* the sensor `id` is read while `page` shows */
void        obd_page_watch     (GtkWidget *page, guint32 id);
void        obd_page_unwatch   (GtkWidget *page, guint32 id);
void        obd_page_unwatch_all (GtkWidget *page);

/* a sensor's value in the user's units ("2450"), its unit's symbol in `unit`; a text sensor's text */
char       *obd_format         (const ObdSensor *s, double value, const char **unit);
/* the latest value of `id`, the same way */
char       *obd_format_now     (guint32 id, const char **unit);
/* "Engine" for 7E8, "ECU 7EA", in the user's language */
char       *obd_ecu_name       (guint32 ecu);

/* a page's empty state: a big icon, a title and a line under it */
GtkWidget  *obd_empty_new      (const char *icon, const char *title, const char *text);
/* a label with CSS classes */
GtkWidget  *obd_label_new      (const char *text, const char *classes);
/* libvibeos's filled button (the main action) and tonal one: GtkButtons, their label the first child */
GtkWidget  *obd_filled_button_new (const char *label);
GtkWidget  *obd_tonal_button_new  (const char *label);

gboolean    obd_connected      (void);
/* with no connection, says so and offers to connect; TRUE when connected */
gboolean    obd_need_connection (void);

/* the screens */
GtkWidget  *obd_home_new       (void);
GtkWidget  *obd_dash_new       (void);
GtkWidget  *obd_live_new       (gboolean all);
GtkWidget  *obd_sensor_page_new (guint32 id);
GtkWidget  *obd_codes_new      (void);
GtkWidget  *obd_freeze_new     (void);
GtkWidget  *obd_tests_new      (void);
GtkWidget  *obd_info_new       (void);
GtkWidget  *obd_readiness_new  (void);
GtkWidget  *obd_stats_new      (void);
GtkWidget  *obd_perf_new       (void);
GtkWidget  *obd_record_new     (void);
GtkWidget  *obd_cars_new       (void);
GtkWidget  *obd_car_page_new   (ObdCar *car);
GtkWidget  *obd_settings_new   (void);
GtkWidget  *obd_connection_new (ObdCar *car);
GtkWidget  *obd_terminal_new   (void);
GtkWidget  *obd_welcome_new    (void);

/* connects to the car in use (or the Demo's), showing how it goes */
void        obd_connect        (gboolean demo);
/* a picker of the sensors there are: `picked` gets the one chosen */
typedef void (*ObdSensorPicked) (guint32 id, gpointer data);
GtkWidget  *obd_sensor_picker_new (const char *title, ObdSensorPicked picked, gpointer data);

/* the trip ends: kept when it went anywhere */
void        obd_save_trip      (void);
/* the screen kept on while connected, if the setting says so */
void        obd_update_inhibit (void);
/* a recording is going on (obd-record.c) */
gboolean    obd_recording_on   (void);
/* opens the page `key` names ("dash", "codes" ...) over Home, as its tile does */
void        obd_open_page      (const char *key);
/* a trouble code's sheet, as a stored code of the engine's control unit */
void        obd_show_code      (const char *code);

G_END_DECLS
