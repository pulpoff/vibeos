/* vibeos-car-home: the car's screen, the home on the car's monitor (car-screen.h). A rail down its left side, as in
 * the car screens drivers know: the clock, the pages (Home, Navi, Media, Phone, Messages), the apps and Vibe's
 * microphone; and the page in front. Navi and the other apps open on the car's monitor as windows of their own, right
 * of the rail (the shell keeps the rail's strip free for it: extension/car.js, vibeos.CarShell).
 *
 * Big targets (a finger in a moving car), the car's night in the look, and while the car moves (vibeos.Car's
 * Driving) no typing, short lists and no message text on the screen: messages are read out. */
#pragma once

#include <gtk/gtk.h>
#include <stdbool.h>

#define HOME_PAGE_DASH "dash"
#define HOME_PAGE_MEDIA "media"
#define HOME_PAGE_PHONE "phone"
#define HOME_PAGE_MESSAGES "messages"
#define HOME_PAGE_APPS "apps"

/* while driving: the most rows a list shows */
#define HOME_DRIVING_ROWS 6

typedef struct _Home Home;

struct _Home {
    GtkApplication *app;
    GtkWidget *win;
    GtkWidget *stack;
    GtkWidget *rail;
    GtkWidget *clock;
    GHashTable *rail_buttons;          /* page or app id -> its rail button */
    GDBusConnection *bus;
    guint car_watch;
    bool car_here;
    bool driving, night;
    char *monitor;                     /* the car's monitor's connector */
    guint clock_id;

    struct HomeMedia *media;
    struct HomePhone *phone;
    struct HomeMessages *messages;
    GtkWidget *dash_media, *dash_phone, *dash_messages;
    GtkWidget *dash_navi_sub;          /* the dashboard's Navi card's line: "Navi", or where to get it */
    GtkWidget *apps_grid;
    GAppInfoMonitor *apps_monitor;     /* apps installed and removed (Navi comes from Software) */
};

/* ---- home-main.c ---- */

/* the page in front, on the car home itself (the apps' windows on the car go out of the way) */
void home_show_page (Home *home, const char *page);
/* an app (its desktop id) on the car's monitor, right of the rail; one the phone does not have (Navi comes from
 * Software): Software on its page, on the phone */
void home_open_app (Home *home, const char *desktop_id);
/* the car's own screens back */
void home_exit (Home *home);
/* Vibe listens */
void home_assistant (Home *home);
/* a Font Awesome glyph from the car's set, as an image of this size */
GtkWidget *home_icon (const char *name, int size);
/* a big round icon button with a label under it, for the grids */
GtkWidget *home_tile (const char *icon, const char *label);

/* ---- home-media.c: the players (MPRIS) ---- */

struct HomeMedia *home_media_new (Home *home);
void home_media_free (struct HomeMedia *media);
GtkWidget *home_media_page (struct HomeMedia *media);
/* the dashboard's "now playing" card */
GtkWidget *home_media_card (struct HomeMedia *media);

/* ---- home-phone.c: calls (vibeos.Dialer.Calls) ---- */

struct HomePhone *home_phone_new (Home *home);
void home_phone_free (struct HomePhone *phone);
GtkWidget *home_phone_page (struct HomePhone *phone);
GtkWidget *home_phone_card (struct HomePhone *phone);
/* the call in progress over everything (incoming, dialling, up) */
GtkWidget *home_phone_overlay (struct HomePhone *phone);
void home_phone_driving_changed (struct HomePhone *phone);

/* ---- home-pages.c: the dashboard and the apps ---- */

/* the dashboard's Navi card says "Navi", or, without Navi on the phone, where to get it */
void home_dash_navi_update (Home *home);

/* ---- home-messages.c: texts (vibeos.Messaging.Sms, bugle_db) ---- */

struct HomeMessages *home_messages_new (Home *home);
void home_messages_free (struct HomeMessages *messages);
GtkWidget *home_messages_page (struct HomeMessages *messages);
GtkWidget *home_messages_card (struct HomeMessages *messages);
void home_messages_driving_changed (struct HomeMessages *messages);

/* ---- home-pages.c: the dashboard and the apps ---- */

GtkWidget *home_dash_page (Home *home);
GtkWidget *home_apps_page (Home *home);
