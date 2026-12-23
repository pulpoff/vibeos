/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (c) 2026 pulpoff <pashkovsky@gmail.com>
 *
 * sleepd: when a phone sleeps.  Built as s10e-sleepd for the Galaxy S10e and
 * as r8s-sleepd for the Galaxy S20 FE (build.sh: their settings file, the
 * kernel command line's no-sleep word and the Wi-Fi wake IRQ differ).
 *
 * A phone sleeps whenever its screen is off and nothing needs it, and wakes
 * for a call, an SMS, the power button, a double tap or the charger.
 * GNOME's own policy is a laptop's: gsd-power suspends after 15 idle
 * minutes through logind, and everything then takes the resume for a lid
 * opening (the shell turns the screen on).  So this daemon suspends the kernel
 * itself, as Android does, and logind's suspend targets stay masked: none
 * of userspace hears about a sleep, and a call that wakes the phone rings
 * on a screen that only the call turns on.
 *
 * Asleep is s2idle ("freeze"), or with state=deep the SoC's own sleep ("mem"
 * with mem_sleep "deep") whenever deep_hook says it is safe, s2idle when not.
 * "deep_hook prepare" runs before each one, ahead of the wakeup_count read (so
 * that what it does cannot cancel the sleep): exit 0, armed for a deep sleep;
 * exit 3 and a reason on its stdout, not now (the S10e: the charger in, Wi-Fi
 * just loaded, a Bluetooth device connected), s2idle this time; anything else
 * a failure.  "deep_hook resume ERRNO" runs after it (0: the SoC slept; an
 * errno: the state write failed; -1: no sleep was tried after all), and once at
 * the start, for a daemon stopped between the two.  On the S10e the hook arms
 * the SoC sleep and takes down and brings back what the drivers cannot carry
 * through it (s10e-deep).  deep_tries deep sleeps in a row that did not happen
 * (a refusal, an early wake-up, the hook failing) mean s2idle for deep_backoff
 * seconds, twice that after the next such run, up to an hour; a deep sleep that
 * works resets it.  A sleep cancelled by a wakeup event (one came between the
 * wakeup_count read and the state write, or during the way down) is tried
 * again a second later; but with a charger in, cancel_tries of them in a row
 * mean a wait of cancel_backoff seconds, twice that after the next such run
 * and no more: a full battery on a charger raises the charger's and the fuel
 * gauge's interrupts every second or two, and a sleep tried each second was
 * cancelled each time (246 times in 30 min at 96-99 %, the S10e, 2026-12-21),
 * each try freezing and thawing every task for nothing.  A sleep that happens,
 * the screen coming on or the charger going out ends the wait.  A kernel with
 * no "mem" state (ENODEV, EACCES) means s2idle until the daemon restarts.
 * Before each deep sleep it leaves a mark on disk
 * (/var/lib/NAME/deep-asleep, NAME the daemon's) and removes it at the wake: a
 * boot that finds the mark of an earlier boot ended in a deep sleep that never
 * came back (a hang, or the user's forced restart of a phone that would not
 * wake), and deep sleep is then off for good (deep-off says when and why;
 * removing it turns deep sleep on again at the daemon's next start), unless the
 * battery was nearly empty (15 % or less then, 5 % or less now): that was the
 * battery running out.  Each sleep is one line in the log: how it slept, how
 * long, what woke it.  It stays awake while
 *  - the screen is on: org.gnome.ScreenSaver of the active session (with
 *    the AOD the panel stays lit, but the screen saver is active);
 *  - a logind block inhibitor covers sleep (an install, a test, a service
 *    that must hear the network while the Wi-Fi cannot wake the phone; with
 *    brcmfmac's host-wake line it can: a unicast frame wakes it, as IRQ
 *    brcmf_host_wake);
 *  - a session inhibitor covers suspend (gnome-session, GtkApplication);
 *  - ModemManager has a call that has not ended;
 *  - an ALSA PCM runs (music, a ringtone, call audio);
 *  - Bluetooth audio runs, which no ALSA PCM shows: a BlueZ media transport
 *    streams (A2DP music to a car or headphones, LE audio), or the controller
 *    has an SCO link (a call's voice on a car's hands-free kit: PipeWire runs
 *    HFP itself, so BlueZ has no transport for it);
 *  - a kernel wakeup source is active: reading wakeup_count waits for it.
 *    cpd holds cpd-sms for 10 s per SMS and cpd-call through a call, the
 *    modem driver 1 s per CP message;
 *  - for wake_hold seconds after anything but its own clock alarm woke it,
 *    wifi_hold after a packet did (handing one to its socket takes a moment;
 *    a call or SMS it starts holds the phone by itself);
 *  - for the first boot_grace seconds after boot (the CP's one-off file
 *    requests about a minute in);
 *  - once a shutdown or reboot has begun, for good: a sleep in the middle
 *    of one stops it there, with the panel off, until a forced restart
 *    (the POCO X3 NFC hung so when a sleep inhibitor ended just before a
 *    reboot).  logind's PrepareForShutdown says so at once, and systemd's
 *    SystemState "stopping" is asked again right before each sleep.
 *
 * The panel keeps its last frame while asleep, so with the AOD showing an
 * RTC alarm wakes the phone every so many minutes (Settings' choice, which
 * the shell's vibeos.Shell AodInterval gives, 5 or 15; without a shell that
 * says, aod_interval, 15 by default), on the interval's boundaries, for
 * aod_hold seconds, for the shell to draw the new time and battery.  Any
 * other wake (the charger going in or out, a call, a key) redraws it too:
 * the shell's clock is a wall-clock timer and its battery line follows
 * UPower, so both catch up as soon as it thaws.  A wake every
 * minute cost 60 resumes an hour, which is why the alarm was off for a while
 * and the AOD stood still all night.  Unless the panel ticks a clock of its
 * own (the S6E3FA7's self_clock): then it wakes once an hour, for the date
 * and the battery.
 *
 * Before the first sleep after the screen goes off it runs before_sleep, a
 * command line, and sleeps when that has ended (or after BEFORE_MAX_S), and
 * after_sleep when the screen comes on again: on the S10e the GNSS stop and
 * s10e-minimal (Wi-Fi, mobile data and the sensor hub off, so that apps'
 * server traffic does not wake the phone about once a minute), on the S20 FE
 * the GNSS stop.  Both must take a second run of either: a restart with the
 * screen off (a package upgrade at night) runs before_sleep again with no
 * after_sleep between, and a new daemon runs after_sleep when it first finds
 * the screen on, for whatever a daemon before it left off.
 *
 * Settings: /etc/s10e-sleepd.conf (/etc/r8s-sleepd.conf), group [sleep];
 * s10e.nosleep (r8s.nosleep) on the kernel command line, or enabled=false,
 * keeps it awake.  SIGUSR1 logs what holds it.  A test run, `s10e-sleepd -v
 * --for SECONDS`, sleeps only until then (wall clock, an RTC alarm wakes it
 * for the end) and stays awake after: a phone that sleeps drops Wi-Fi and
 * USB, and with them the ssh that started it; --aod-every SECONDS ticks the
 * AOD's clock alarm faster, for a test of many sleeps in a row.
 */
#define _GNU_SOURCE
#define G_LOG_DOMAIN "sleepd"
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* one source for each phone: the POCO X3 NFC's build (surya-sleepd) names its own file, kernel argument and Wi-Fi
 * wake interrupt with -D */
#ifndef CONF
#define CONF "/etc/s10e-sleepd.conf"
#endif
/* on the kernel command line: stay awake */
#ifndef NOSLEEP_ARG
#define NOSLEEP_ARG "s10e.nosleep"
#endif
#define MM_CALL_STATE_TERMINATED 7
#define GSM_INHIBITOR_FLAG_SUSPEND 4
/* the longest it waits for before_sleep */
#define BEFORE_MAX_S 20
/* deep_hook's exit status for "not now": s2idle this time */
#define HOOK_NOT_NOW 3
/* the longest a backoff from deep sleep lasts, in seconds */
#define DEEP_BACKOFF_MAX 3600
/* the longest first wait after sleeps cancelled in a row on a charger (cancel_backoff), in seconds */
#define CANCEL_BACKOFF_MAX 600

/* Desk tests only (sleepd-test.sh): ROOT stands in for / for the files it reads and writes, the session bus is
 * ROOT's, the AOD's alarm a plain CLOCK_REALTIME timer (CLOCK_REALTIME_ALARM needs CAP_WAKE_ALARM), files are
 * truncated as they are written (a regular file is no sysfs attribute), and FAKE_SUSPEND STATE stands in for the
 * write of STATE to /sys/power/state: it takes as long as the sleep, and its exit status is the write's errno. */
#ifndef ROOT
#define ROOT ""
#endif
#ifndef AOD_CLOCK
#define AOD_CLOCK CLOCK_REALTIME_ALARM
#endif
#ifndef WRITE_FLAGS
#define WRITE_FLAGS (O_WRONLY | O_CLOEXEC)
#endif

static struct {
	/* settings, in seconds */
	gboolean enabled, aod;
	guint delay, wake_hold, wifi_hold, aod_hold, boot_grace, poll;
	guint aod_step;		/* the AOD's clock alarm, every this many seconds: aod_interval's, or the shell's */
	gboolean aod_test;	/* --aod-every: aod_step is the test's, whatever the shell says */
	guint aod_said;		/* the step the log last named */
	char *before_sleep;	/* a command line, or NULL */
	char *after_sleep;	/* run when the screen comes on after before_sleep ran, or NULL */
	gboolean deep;		/* state=deep: the SoC's sleep when deep_hook says it is safe, not s2idle */
	char **deep_hook;	/* argv, or NULL */
	guint deep_tries;	/* this many deep sleeps in a row that did not happen: a backoff */
	guint deep_backoff;	/* its first length, in seconds */
	guint deep_fails;	/* deep sleeps in a row that did not happen */
	guint backoff_now;	/* the last backoff's length (0: none since the last deep sleep that worked) */
	gint64 deep_retry_at;	/* monotonic µs: no deep sleep before this */
	char *not_now;		/* deep_hook's last "not now", logged when it changes */
	guint cancel_tries;	/* this many sleeps in a row cancelled by wakeup events, on a charger: a wait */
	guint cancel_backoff;	/* its first length, in seconds; the next one is twice that, and no more */
	guint cancels;		/* sleeps cancelled in a row since the last sleep or wait */
	guint cancel_wait;	/* the last wait's length (0: none since a sleep, the screen on or no charger) */
	gint64 cancel_until;	/* monotonic µs: no try before this while the charger is in */
	char *mark;		/* the deep-asleep mark's path */

	GMainLoop *loop;
	GDBusConnection *sys;
	/* the active session's bus, connected as its user */
	GDBusConnection *sess;
	uid_t sess_uid;
	guint ss_watch, ss_sub;
	gboolean screen_off;	/* its screen saver is active */
	gboolean shutdown;	/* a shutdown or reboot has begun: no more sleeps */

	guint timer;		/* the next try */
	gint64 hold_until;	/* monotonic µs */
	gboolean busy;		/* a step in a thread */
	guint gen;		/* bumped when the screen comes on: a step in flight is void */
	int aod_fd;		/* CLOCK_REALTIME_ALARM timerfd */
	gboolean before_due;	/* the screen went off: run before_sleep before sleeping */
	gboolean before_ran;	/* before_sleep ran since the screen went off: after_sleep is due when it comes on */
	gboolean screen_known;	/* the screen's state has been heard of since the start */
	GSubprocess *before;	/* before_sleep, while it runs */
	gint64 before_until;	/* monotonic µs: sleep anyway after this */
	time_t until;		/* a test run's end (realtime), or 0 */
	char *held;		/* what kept it awake last, logged when it changes */
} d = { .aod_fd = -1 };

static void try_sleep (void);
static void hold (guint seconds);

static void
schedule (guint ms)
{
	g_clear_handle_id (&d.timer, g_source_remove);
	d.timer = g_timeout_add_once (ms, (GSourceOnceFunc)try_sleep, NULL);
}

static void
unschedule (void)
{
	g_clear_handle_id (&d.timer, g_source_remove);
}

/* after_sleep, not waited for: the screen is on, nothing sleeps until it goes off again (GLib reaps it) */
static void
after_start (void)
{
	g_autoptr (GError) err = NULL;
	g_auto (GStrv) argv = NULL;
	g_autoptr (GSubprocess) p = NULL;
	if (!d.after_sleep)
		return;
	if (!g_shell_parse_argv (d.after_sleep, NULL, &argv, &err) ||
	    !(p = g_subprocess_newv ((const char *const *)argv, G_SUBPROCESS_FLAGS_NONE, &err)))
		g_warning ("after_sleep: %s", err->message);
	else
		g_debug ("screen on: running %s", d.after_sleep);
}

/* ---- the screen: the active session's screen saver ---- */

static void
set_screen_off (gboolean off)
{
	/* the first word on the screen after the start: the screen on, after_sleep for what a daemon before this one
	 * may have left off (stopped with the screen off, after its before_sleep: before_ran starts TRUE) */
	gboolean first = !d.screen_known;
	d.screen_known = TRUE;
	if (off == d.screen_off && !(first && !off))
		return;
	if (first && !off && d.before_ran && d.after_sleep)
		g_message ("the screen is on at the start: after_sleep, for what a daemon before this one may have left off");
	d.screen_off = off;
	g_debug ("screen %s", off ? "off" : "on");
	if (off) {
		d.before_due = d.before_sleep != NULL;
		schedule (d.delay * 1000);
	} else {
		d.gen++;
		unschedule ();
		d.cancels = 0;
		d.cancel_wait = 0;
		d.cancel_until = 0;
		if (d.before_ran) {
			d.before_ran = FALSE;
			after_start ();
		}
	}
}

static void
on_active_changed (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
		   GVariant *params, gpointer data)
{
	gboolean active;
	if (g_variant_is_of_type (params, G_VARIANT_TYPE ("(b)"))) {
		g_variant_get (params, "(b)", &active);
		set_screen_off (active);
	}
}

static void
on_get_active (GObject *src, GAsyncResult *res, gpointer data)
{
	g_autoptr (GError) err = NULL;
	g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &err);
	gboolean active = FALSE;
	if (v)
		g_variant_get (v, "(b)", &active);
	else
		g_debug ("GetActive: %s", err->message);
	set_screen_off (active);
}

static void
on_ss_appeared (GDBusConnection *c, const char *name, const char *owner, gpointer data)
{
	g_dbus_connection_call (c, "org.gnome.ScreenSaver", "/org/gnome/ScreenSaver", "org.gnome.ScreenSaver", "GetActive",
				NULL, G_VARIANT_TYPE ("(b)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, on_get_active, NULL);
}

static void
on_ss_vanished (GDBusConnection *c, const char *name, gpointer data)
{
	/* no shell: nobody knows the screen is off */
	set_screen_off (FALSE);
}

static void
session_drop (void)
{
	if (!d.sess)
		return;
	g_clear_handle_id (&d.ss_watch, g_bus_unwatch_name);
	if (d.ss_sub)
		g_dbus_connection_signal_unsubscribe (d.sess, d.ss_sub);
	d.ss_sub = 0;
	g_clear_object (&d.sess);
	set_screen_off (FALSE);
}

static void
on_sess_closed (GDBusConnection *c, gboolean remote, GError *err, gpointer data)
{
	g_message ("session bus of uid %u closed", d.sess_uid);
	session_drop ();
}

/* the active seat0 session's user, or -1 */
static uid_t
active_uid (void)
{
	g_autoptr (GVariant) v = g_dbus_connection_call_sync (
		d.sys, "org.freedesktop.login1", "/org/freedesktop/login1/seat/seat0", "org.freedesktop.DBus.Properties",
		"Get", g_variant_new ("(ss)", "org.freedesktop.login1.Seat", "ActiveSession"), G_VARIANT_TYPE ("(v)"),
		G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
	if (!v)
		return (uid_t)-1;
	g_autoptr (GVariant) sv = NULL;
	g_variant_get (v, "(v)", &sv);
	const char *path = NULL;
	if (!g_variant_is_of_type (sv, G_VARIANT_TYPE ("(so)")))
		return (uid_t)-1;
	g_variant_get (sv, "(&s&o)", NULL, &path);
	if (!path || !strcmp (path, "/"))
		return (uid_t)-1;
	g_autoptr (GVariant) u = g_dbus_connection_call_sync (
		d.sys, "org.freedesktop.login1", path, "org.freedesktop.DBus.Properties", "Get",
		g_variant_new ("(ss)", "org.freedesktop.login1.Session", "User"), G_VARIANT_TYPE ("(v)"),
		G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
	if (!u)
		return (uid_t)-1;
	g_autoptr (GVariant) uv = NULL;
	g_variant_get (u, "(v)", &uv);
	guint32 uid;
	if (!g_variant_is_of_type (uv, G_VARIANT_TYPE ("(uo)")))
		return (uid_t)-1;
	g_variant_get (uv, "(u&o)", &uid, NULL);
	return uid;
}

/* A user's bus takes only that user: connect with it as the effective uid
 * (the peer credentials are the connect()'s, EXTERNAL sends geteuid()). */
static GDBusConnection *
connect_as (uid_t uid, GError **err)
{
	g_autofree char *addr = g_strdup_printf ("unix:path=" ROOT "/run/user/%u/bus", uid);
	uid_t was = geteuid ();
	if (setresuid ((uid_t)-1, uid, (uid_t)-1) < 0) {
		g_set_error (err, G_IO_ERROR, g_io_error_from_errno (errno), "seteuid %u: %s", uid, g_strerror (errno));
		return NULL;
	}
	GDBusConnection *c = g_dbus_connection_new_for_address_sync (
		addr, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL,
		NULL, err);
	if (setresuid ((uid_t)-1, was, (uid_t)-1) < 0)
		g_error ("cannot become uid %u again: %s", was, g_strerror (errno));
	return c;
}

static gboolean
session_check (gpointer data)
{
	uid_t uid = active_uid ();
	if (d.sess && uid == d.sess_uid)
		return G_SOURCE_CONTINUE;
	session_drop ();
	if (uid == (uid_t)-1)
		return G_SOURCE_CONTINUE;
	g_autoptr (GError) err = NULL;
	d.sess = connect_as (uid, &err);
	if (!d.sess) {
		g_debug ("session bus of uid %u: %s", uid, err->message);
		return G_SOURCE_CONTINUE;
	}
	d.sess_uid = uid;
	g_dbus_connection_set_exit_on_close (d.sess, FALSE);
	g_signal_connect (d.sess, "closed", G_CALLBACK (on_sess_closed), NULL);
	d.ss_sub = g_dbus_connection_signal_subscribe (d.sess, "org.gnome.ScreenSaver", "org.gnome.ScreenSaver",
						       "ActiveChanged", "/org/gnome/ScreenSaver", NULL,
						       G_DBUS_SIGNAL_FLAGS_NONE, on_active_changed, NULL, NULL);
	d.ss_watch = g_bus_watch_name_on_connection (d.sess, "org.gnome.ScreenSaver", G_BUS_NAME_WATCHER_FLAGS_NONE,
						     on_ss_appeared, on_ss_vanished, NULL, NULL);
	g_message ("following the screen of uid %u", uid);
	return G_SOURCE_CONTINUE;
}

/* ---- what holds it awake ---- */

static char *
logind_blocker (void)
{
	g_autoptr (GVariant) v = g_dbus_connection_call_sync (d.sys, "org.freedesktop.login1", "/org/freedesktop/login1",
							      "org.freedesktop.login1.Manager", "ListInhibitors", NULL,
							      G_VARIANT_TYPE ("(a(ssssuu))"), G_DBUS_CALL_FLAGS_NONE,
							      2000, NULL, NULL);
	if (!v)
		return NULL;
	g_autoptr (GVariantIter) it = NULL;
	const char *what, *who, *why, *mode;
	g_variant_get (v, "(a(ssssuu))", &it);
	while (g_variant_iter_next (it, "(&s&s&s&suu)", &what, &who, &why, &mode, NULL, NULL)) {
		g_auto (GStrv) w = g_strsplit (what, ":", -1);
		if (!strcmp (mode, "block") && g_strv_contains ((const char *const *)w, "sleep"))
			return g_strdup_printf ("%s (%s)", who, why);
	}
	return NULL;
}

static char *
session_blocker (void)
{
	if (!d.sess)
		return NULL;
	g_autoptr (GVariant) v = g_dbus_connection_call_sync (
		d.sess, "org.gnome.SessionManager", "/org/gnome/SessionManager", "org.gnome.SessionManager", "IsInhibited",
		g_variant_new ("(u)", GSM_INHIBITOR_FLAG_SUSPEND), G_VARIANT_TYPE ("(b)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL,
		NULL);
	gboolean inhibited = FALSE;
	if (v)
		g_variant_get (v, "(b)", &inhibited);
	return inhibited ? g_strdup ("an app's session inhibitor") : NULL;
}

static GVariant *
get_prop (GDBusConnection *c, const char *name, const char *path, const char *iface, const char *prop)
{
	g_autoptr (GVariant) v = g_dbus_connection_call_sync (c, name, path, "org.freedesktop.DBus.Properties", "Get",
							      g_variant_new ("(ss)", iface, prop), G_VARIANT_TYPE ("(v)"),
							      G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
	if (!v)
		return NULL;
	GVariant *inner;
	g_variant_get (v, "(v)", &inner);
	return inner;
}

static char *
call_blocker (void)
{
	g_autoptr (GVariant) v = g_dbus_connection_call_sync (
		d.sys, "org.freedesktop.ModemManager1", "/org/freedesktop/ModemManager1", "org.freedesktop.DBus.ObjectManager",
		"GetManagedObjects", NULL, G_VARIANT_TYPE ("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL,
		NULL);
	if (!v)
		return NULL;
	g_autoptr (GVariantIter) objs = NULL;
	g_variant_get (v, "(a{oa{sa{sv}}})", &objs);
	const char *path;
	GVariant *ifaces;
	while (g_variant_iter_next (objs, "{&o@a{sa{sv}}}", &path, &ifaces)) {
		g_autoptr (GVariant) voice = g_variant_lookup_value (ifaces, "org.freedesktop.ModemManager1.Modem.Voice",
								     G_VARIANT_TYPE ("a{sv}"));
		g_variant_unref (ifaces);
		g_autoptr (GVariant) calls = voice ? g_variant_lookup_value (voice, "Calls", G_VARIANT_TYPE ("ao")) : NULL;
		if (!calls)
			continue;
		for (gsize i = 0; i < g_variant_n_children (calls); i++) {
			const char *call;
			g_variant_get_child (calls, i, "&o", &call);
			g_autoptr (GVariant) st = get_prop (d.sys, "org.freedesktop.ModemManager1", call,
							    "org.freedesktop.ModemManager1.Call", "State");
			if (st && g_variant_is_of_type (st, G_VARIANT_TYPE_INT32) &&
			    g_variant_get_int32 (st) != MM_CALL_STATE_TERMINATED)
				return g_strdup ("a call");
		}
	}
	return NULL;
}

static char *
pcm_blocker (void)
{
	glob_t g;
	char *found = NULL;
	if (glob (ROOT "/proc/asound/card*/pcm*/sub*/status", 0, NULL, &g))
		return NULL;
	for (size_t i = 0; i < g.gl_pathc && !found; i++) {
		g_autofree char *s = NULL;
		if (!g_file_get_contents (g.gl_pathv[i], &s, NULL, NULL))
			continue;
		if (strstr (s, "state: RUNNING") || strstr (s, "state: DRAINING")) {
			/* /proc/asound/card0/pcm1p/sub0/status */
			g_auto (GStrv) p = g_strsplit (g.gl_pathv[i] + strlen (ROOT), "/", -1);
			found = g_strdup_printf ("audio (%s %s)", p[3], p[4]);
		}
	}
	globfree (&g);
	return found;
}

/* Bluetooth audio, which no ALSA PCM shows: A2DP (or LE audio) is BlueZ's media transport in state "active" */
static gboolean
bt_streaming (void)
{
	g_autoptr (GVariant) v = g_dbus_connection_call_sync (
		d.sys, "org.bluez", "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", NULL,
		G_VARIANT_TYPE ("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, NULL);
	if (!v)
		return FALSE;
	g_autoptr (GVariantIter) objs = NULL;
	g_variant_get (v, "(a{oa{sa{sv}}})", &objs);
	const char *path;
	GVariant *ifaces;
	gboolean found = FALSE;
	while (!found && g_variant_iter_next (objs, "{&o@a{sa{sv}}}", &path, &ifaces)) {
		g_autoptr (GVariant) t =
			g_variant_lookup_value (ifaces, "org.bluez.MediaTransport1", G_VARIANT_TYPE ("a{sv}"));
		const char *state;
		found = t && g_variant_lookup (t, "State", "&s", &state) && !strcmp (state, "active");
		g_variant_unref (ifaces);
	}
	return found;
}

/* ... and a call's voice on a hands-free kit is an SCO (or eSCO) link, which PipeWire's HFP opens itself: the
 * controllers' connection lists (HCIGETCONNLIST on an HCI socket; the kernel's structs, which the addresses in them
 * are only read into) */
#define BT_HCIGETCONNLIST _IOR ('H', 212, int)
#define BT_SCO_LINK 0x00
#define BT_ESCO_LINK 0x02
#define BT_CONNS 16
struct bt_conn_info {
	uint16_t handle;
	uint8_t bdaddr[6];
	uint8_t type, out;
	uint16_t state;
	uint32_t link_mode;
};
struct bt_conn_list {
	uint16_t dev_id, conn_num;
	struct bt_conn_info conn[BT_CONNS];
};
G_STATIC_ASSERT (sizeof (struct bt_conn_info) == 16 && G_STRUCT_OFFSET (struct bt_conn_list, conn) == 4);

static gboolean
bt_sco (void)
{
	int fd = socket (AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, 1 /* BTPROTO_HCI */);
	if (fd < 0)
		return FALSE;
	gboolean found = FALSE;
	/* hci0..hci3; one that is not there is ENODEV */
	for (uint16_t dev = 0; dev < 4 && !found; dev++) {
		struct bt_conn_list l = { .dev_id = dev, .conn_num = BT_CONNS };
		if (ioctl (fd, BT_HCIGETCONNLIST, &l) < 0)
			continue;
		for (guint i = 0; i < l.conn_num && i < BT_CONNS; i++)
			found |= l.conn[i].type == BT_SCO_LINK || l.conn[i].type == BT_ESCO_LINK;
	}
	close (fd);
	return found;
}

static char *
bt_blocker (void)
{
	if (bt_streaming ())
		return g_strdup ("Bluetooth audio");
	if (bt_sco ())
		return g_strdup ("a Bluetooth call (SCO)");
	return NULL;
}

/* what keeps it awake now, or NULL */
static char *
blocker (void)
{
	char *why;
	if ((why = logind_blocker ()) || (why = session_blocker ()) || (why = call_blocker ()) || (why = pcm_blocker ()) ||
	    (why = bt_blocker ()))
		return why;
	return NULL;
}

static void
note_held (const char *why)
{
	if (g_strcmp0 (why, d.held)) {
		if (why)
			g_message ("awake: %s", why);
		else if (d.held)
			g_message ("nothing holds it awake now");
		g_free (d.held);
		d.held = g_strdup (why);
	}
}

/* ---- the clock alarm for the AOD ---- */

/* The AOD is up: the shell's vibeos.Shell AodShowing (power.js, service.js). A panel with a low power mode (the
 * S10e's) stays lit for black too, the AOD off, so the panel alone cannot tell them apart, and the clock alarm woke
 * the phone every AodInterval minutes for an AOD that was not there. With no shell answering (none, or one from
 * before 11-30), the built-in panel lit, with the screen saver active, is taken for the AOD, as before. */
static gboolean
aod_showing (void)
{
	if (d.sess) {
		g_autoptr (GVariant) v = get_prop (d.sess, "vibeos.Shell", "/vibeos/Shell", "vibeos.Shell", "AodShowing");
		if (v && g_variant_is_of_type (v, G_VARIANT_TYPE_BOOLEAN))
			return g_variant_get_boolean (v);
	}
	glob_t g;
	gboolean on = FALSE;
	if (glob (ROOT "/sys/class/drm/card*-DSI-*/dpms", 0, NULL, &g))
		return FALSE;
	for (size_t i = 0; i < g.gl_pathc && !on; i++) {
		g_autofree char *s = NULL;
		on = g_file_get_contents (g.gl_pathv[i], &s, NULL, NULL) && g_str_has_prefix (s, "On");
	}
	globfree (&g);
	return on;
}

/* the panel draws and ticks the clock itself */
static gboolean
panel_clock (void)
{
	glob_t g;
	gboolean on = FALSE;
	if (glob (ROOT "/sys/bus/mipi-dsi/devices/*/self_clock", 0, NULL, &g))
		return FALSE;
	for (size_t i = 0; i < g.gl_pathc && !on; i++) {
		g_autofree char *s = NULL;
		on = g_file_get_contents (g.gl_pathv[i], &s, NULL, NULL) && g_str_has_prefix (s, "analog");
	}
	globfree (&g);
	return on;
}

/* the AOD's step in seconds: the shell's AodInterval (vibeos.Shell aod-interval, Settings' choice), asked before each
 * sleep with the AOD up, or aod_interval's when no shell says (none, an older one: 0) */
static guint
aod_step (void)
{
	guint step = d.aod_step;
	if (!d.aod_test && d.sess) {
		g_autoptr (GVariant) v = get_prop (d.sess, "vibeos.Shell", "/vibeos/Shell", "vibeos.Shell", "AodInterval");
		if (v && g_variant_is_of_type (v, G_VARIANT_TYPE_UINT32) && g_variant_get_uint32 (v) >= 1 &&
		    g_variant_get_uint32 (v) <= 60)
			step = g_variant_get_uint32 (v) * 60;
	}
	if (step != d.aod_said) {
		if (d.aod_said)
			g_message ("AOD clock alarm every %u %s now", step % 60 ? step : step / 60, step % 60 ? "s" : "min");
		d.aod_said = step;
	}
	return step;
}

/* at the next aod_step for the AOD, counted from the hour (the next hour
 * with the panel's clock), at a test run's end, or off */
static void
aod_arm (gboolean on, gboolean hourly)
{
	struct itimerspec it = { 0 };
	if (on) {
		struct timespec now;
		time_t step = hourly ? 3600 : aod_step ();
		clock_gettime (CLOCK_REALTIME, &now);
		it.it_value.tv_sec = (now.tv_sec / step + 1) * step;
	}
	if (d.until && (!it.it_value.tv_sec || d.until < it.it_value.tv_sec))
		it.it_value.tv_sec = d.until;
	if (timerfd_settime (d.aod_fd, TFD_TIMER_ABSTIME, &it, NULL) < 0)
		g_warning ("clock alarm: %s", g_strerror (errno));
}

/* whether the alarm went off; it is off after */
static gboolean
aod_fired (void)
{
	guint64 n = 0;
	gboolean fired = read (d.aod_fd, &n, sizeof n) == sizeof n && n > 0;
	struct itimerspec off = { 0 };
	timerfd_settime (d.aod_fd, 0, &off, NULL);
	return fired;
}

/* ---- sleeping: wakeup_count, then the state ---- */

static gboolean
write_file (const char *path, const char *s)
{
	int fd = open (path, WRITE_FLAGS);
	if (fd < 0)
		return FALSE;
	ssize_t n = write (fd, s, strlen (s));
	int e = errno;
	close (fd);
	errno = e;
	return n == (ssize_t)strlen (s);
}

static double
boottime (void)
{
	struct timespec t;
	clock_gettime (CLOCK_BOOTTIME, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

typedef struct {
	guint gen;
	char count[32];
	int err;		/* of the suspend: 0 = slept */
	gboolean count_err;	/* err is the wakeup_count write's: a wakeup event, no sleep was tried */
	double slept;
	gboolean deep;		/* this one: the SoC's sleep (deep_hook prepared it) */
	gboolean hook_failed;	/* deep_hook prepare failed: s2idle this time, and a deep sleep that did not happen */
	char not_now[160];	/* deep_hook's "not now": s2idle this time */
} Step;

/* deep_hook ARG...: waited for; its output goes to the journal, or with *out (when not NULL) its first line there.
 * Its exit status, or -1 when it could not be run or did not exit */
static int
run_hook (const char *arg, const char *arg2, char **out)
{
	if (!d.deep_hook)
		return -1;
	guint n = g_strv_length (d.deep_hook);
	g_autofree const char **argv = g_new0 (const char *, n + 3);
	for (guint i = 0; i < n; i++)
		argv[i] = d.deep_hook[i];
	argv[n] = arg;
	argv[n + 1] = arg2;
	g_autoptr (GError) err = NULL;
	g_autofree char *o = NULL;
	int status = 0;
	if (!g_spawn_sync (NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_CHILD_INHERITS_STDIN, NULL, NULL,
			   out ? &o : NULL, NULL, &status, &err)) {
		g_warning ("deep_hook %s: %s", arg, err->message);
		return -1;
	}
	if (out) {
		char *nl = o ? strchr (o, '\n') : NULL;
		if (nl)
			*nl = 0;
		*out = g_strdup (o && *o ? g_strstrip (o) : "");
	}
	if (WIFEXITED (status))
		return WEXITSTATUS (status);
	g_warning ("deep_hook %s: did not exit (status %d)", arg, status);
	return -1;
}

/* ---- shutdown ---- */

/* systemd is stopping the system: a shutdown or reboot has begun.  Called
 * from the sleep thread too (GDBus is thread safe). */
static gboolean
system_stopping (void)
{
	g_autoptr (GVariant) v = g_dbus_connection_call_sync (
		d.sys, "org.freedesktop.systemd1", "/org/freedesktop/systemd1", "org.freedesktop.DBus.Properties", "Get",
		g_variant_new ("(ss)", "org.freedesktop.systemd1.Manager", "SystemState"), G_VARIANT_TYPE ("(v)"),
		G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL);
	g_autoptr (GVariant) state = NULL;
	if (!v)
		return FALSE;
	g_variant_get (v, "(v)", &state);
	return g_variant_is_of_type (state, G_VARIANT_TYPE_STRING) && !strcmp (g_variant_get_string (state, NULL), "stopping");
}

static void
shutdown_begun (void)
{
	if (d.shutdown)
		return;
	d.shutdown = TRUE;
	unschedule ();
	g_message ("the system is shutting down: no more sleeps");
}

static void
on_prepare_for_shutdown (GDBusConnection *c, const char *sender, const char *path, const char *iface,
			 const char *signal, GVariant *params, gpointer data)
{
	gboolean start;
	g_variant_get (params, "(b)", &start);
	if (start) {
		shutdown_begun ();
	} else if (d.shutdown) {
		/* a shutdown that was cancelled */
		g_message ("shutdown cancelled: sleeping again");
		d.shutdown = FALSE;
		if (d.screen_off && !d.busy)
			schedule (0);
	}
}

/* ---- the mark of a deep sleep on disk ---- */

/* the battery's charge in %, or -1 */
static int
battery_capacity (void)
{
	glob_t g;
	int cap = -1;
	if (glob (ROOT "/sys/class/power_supply/*/type", 0, NULL, &g))
		return -1;
	for (size_t i = 0; i < g.gl_pathc && cap < 0; i++) {
		g_autofree char *type = NULL, *dir = g_path_get_dirname (g.gl_pathv[i]), *c = NULL;
		g_autofree char *cpath = g_build_filename (dir, "capacity", NULL);
		if (g_file_get_contents (g.gl_pathv[i], &type, NULL, NULL) && !strcmp (g_strstrip (type), "Battery") &&
		    g_file_get_contents (cpath, &c, NULL, NULL))
			cap = atoi (c);
	}
	globfree (&g);
	return cap;
}

/* TRUE if a charger or a USB cable is in: any power supply but a battery that says online */
static gboolean
charger_online (void)
{
	glob_t g;
	gboolean on = FALSE;
	if (glob (ROOT "/sys/class/power_supply/*/type", 0, NULL, &g))
		return FALSE;
	for (size_t i = 0; i < g.gl_pathc && !on; i++) {
		g_autofree char *type = NULL, *dir = g_path_get_dirname (g.gl_pathv[i]), *o = NULL;
		g_autofree char *opath = g_build_filename (dir, "online", NULL);
		if (g_file_get_contents (g.gl_pathv[i], &type, NULL, NULL) && strcmp (g_strstrip (type), "Battery") &&
		    g_file_get_contents (opath, &o, NULL, NULL))
			on = atoi (o) == 1;
	}
	globfree (&g);
	return on;
}

/* a sleep cancelled by a wakeup event: the next try in a second, or after a wait (try_sleep) */
static void
cancelled (const char *why)
{
	g_debug ("sleep cancelled by a wakeup event (%s)", why);
	hold (1);
	if (!charger_online ()) {
		d.cancels = 0;
		d.cancel_wait = 0;
		return;
	}
	if (++d.cancels < d.cancel_tries)
		return;
	d.cancel_wait = d.cancel_wait ? MIN (d.cancel_wait * 2, d.cancel_backoff * 2) : d.cancel_backoff;
	d.cancel_until = g_get_monotonic_time () + (gint64)d.cancel_wait * G_USEC_PER_SEC;
	g_message ("%u sleeps in a row cancelled by wakeup events with the charger in: the next try in %u s",
		   d.cancels, d.cancel_wait);
	d.cancels = 0;
}

static char *
boot_id (void)
{
	char *id = NULL;
	if (!g_file_get_contents ("/proc/sys/kernel/random/boot_id", &id, NULL, NULL))
		return g_strdup ("?");
	return g_strstrip (id);
}

/* the mark, written and synced before a deep sleep: this boot, when, the battery */
static void
mark_write (void)
{
	g_autofree char *id = boot_id ();
	g_autoptr (GDateTime) now = g_date_time_new_now_local ();
	g_autofree char *when = g_date_time_format (now, "%F %T");
	g_autofree char *text = g_strdup_printf ("%s\n%s\n%d\n", id, when, battery_capacity ());
	int fd = open (d.mark, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0 || write (fd, text, strlen (text)) != (ssize_t)strlen (text) || fsync (fd) < 0)
		g_warning ("%s: %s", d.mark, g_strerror (errno));
	if (fd >= 0)
		close (fd);
	g_autofree char *dir = g_path_get_dirname (d.mark);
	int dfd = open (dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dfd >= 0) {
		fsync (dfd);
		close (dfd);
	}
}

/* ---- sleeping: deep_hook prepare, wakeup_count, then the state ---- */

/* Reading wakeup_count waits while any wakeup source is active (a CP
 * message, cpd's SMS and call locks, a key).  For a deep sleep, deep_hook
 * prepares it first: what it does (a driver unbound) may itself be a wakeup
 * event, which the count read after it takes in. */
static void
count_thread (GTask *task, gpointer src, gpointer data, GCancellable *c)
{
	Step *s = data;
	if (s->deep && d.deep_hook) {
		g_autofree char *why = NULL;
		int st = run_hook ("prepare", NULL, &why);
		if (st == HOOK_NOT_NOW) {
			s->deep = FALSE;
			g_strlcpy (s->not_now, why && *why ? why : "deep_hook says not now", sizeof s->not_now);
		} else if (st != 0) {
			s->deep = FALSE;
			s->hook_failed = TRUE;
			g_warning ("deep_hook prepare failed (%d%s%s): s2idle this time", st, why && *why ? ": " : "",
				   why ? why : "");
			run_hook ("resume", "-1", NULL);
		}
	}
	int fd = open (ROOT "/sys/power/wakeup_count", O_RDONLY | O_CLOEXEC);
	ssize_t n = fd < 0 ? -1 : read (fd, s->count, sizeof s->count - 1);
	int e = errno;
	if (fd >= 0)
		close (fd);
	if (n <= 0) {
		g_task_return_new_error (task, G_IO_ERROR, g_io_error_from_errno (e), "wakeup_count: %s", g_strerror (e));
		return;
	}
	s->count[n] = 0;
	g_strstrip (s->count);
	g_task_return_boolean (task, TRUE);
}

#ifdef FAKE_SUSPEND
static int
fake_suspend (const char *state)
{
	const char *argv[] = { FAKE_SUSPEND, state, NULL };
	int status = 0;
	if (!g_spawn_sync (NULL, (char **)argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL, &status, NULL) ||
	    !WIFEXITED (status))
		return EIO;
	return WEXITSTATUS (status);
}
#endif

/* Writing the count back fails if a wakeup event came after it was read;
 * a write to the state then fails with EBUSY for one that comes later. */
static void
sleep_thread (GTask *task, gpointer src, gpointer data, GCancellable *c)
{
	Step *s = data;
	gboolean marked = FALSE;
	if (s->deep && !write_file (ROOT "/sys/power/mem_sleep", "deep")) {
		/* "mem" is the SoC's sleep only with mem_sleep "deep" */
		s->err = errno;
	} else if (system_stopping ()) {
		/* begun while this step was on its way */
		s->err = ESHUTDOWN;
	} else {
		if (s->deep && d.mark) {
			mark_write ();
			marked = TRUE;
		}
		if (!write_file (ROOT "/sys/power/wakeup_count", s->count)) {
			s->err = errno;
			s->count_err = TRUE;
		} else {
			double t0 = boottime ();
#ifdef FAKE_SUSPEND
			s->err = fake_suspend (s->deep ? "mem" : "freeze");
#else
			s->err = write_file (ROOT "/sys/power/state", s->deep ? "mem" : "freeze") ? 0 : errno;
#endif
			s->slept = boottime () - t0;
		}
	}
	if (marked)
		unlink (d.mark);
	if (s->deep) {
		char e[16];
		g_snprintf (e, sizeof e, "%d", s->count_err ? -1 : s->err);
		write_file (ROOT "/sys/power/mem_sleep", "s2idle");
		run_hook ("resume", e, NULL);
	}
	g_task_return_boolean (task, TRUE);
}

/* a step that does not go on to a sleep after all, after deep_hook prepared one: "resume -1" (in a thread), then a
 * look again in ms (G_MAXUINT: no look) */
typedef struct {
	guint ms;
} Undo;

static void
undo_thread (GTask *task, gpointer src, gpointer data, GCancellable *c)
{
	run_hook ("resume", "-1", NULL);
	g_task_return_boolean (task, TRUE);
}

static void
on_undone (GObject *src, GAsyncResult *res, gpointer data)
{
	Undo *u = g_task_get_task_data (G_TASK (res));
	d.busy = FALSE;
	if (u->ms != G_MAXUINT && d.screen_off && !d.shutdown)
		schedule (u->ms);
}

static void
step_drop (Step *s, guint ms)
{
	if (s->deep) {
		Undo *u = g_new0 (Undo, 1);
		u->ms = ms;
		d.busy = TRUE;
		g_autoptr (GTask) t = g_task_new (NULL, NULL, on_undone, NULL);
		g_task_set_task_data (t, u, g_free);
		g_task_run_in_thread (t, undo_thread);
		return;
	}
	if (ms != G_MAXUINT && d.screen_off && !d.shutdown)
		schedule (ms);
}

static void
hold (guint seconds)
{
	d.hold_until = MAX (d.hold_until, g_get_monotonic_time () + (gint64)seconds * G_USEC_PER_SEC);
}

/* brcmfmac's out-of-band line: a frame for the phone came in on Wi-Fi */
#ifndef WIFI_WAKE_IRQ
#define WIFI_WAKE_IRQ "brcmf_host_wake"
#endif

/* the wake interrupt, as /proc/interrupts names it (what comes after its trigger type: "Edge", "Level"); *wifi when it
 * was the Wi-Fi */
static char *
wake_irq (gboolean *wifi)
{
	g_autofree char *irq = NULL, *all = NULL;
	*wifi = FALSE;
	if (!g_file_get_contents (ROOT "/sys/power/pm_wakeup_irq", &irq, NULL, NULL))
		return g_strdup ("no interrupt");
	g_strstrip (irq);
	if (g_file_get_contents (ROOT "/proc/interrupts", &all, NULL, NULL)) {
		g_auto (GStrv) lines = g_strsplit (all, "\n", -1);
		for (char **l = lines; *l; l++) {
			const char *p = *l;
			while (*p == ' ')
				p++;
			if (g_str_has_prefix (p, irq) && p[strlen (irq)] == ':') {
				const char *name = NULL, *t;
				if ((t = strstr (p, " Edge ")) || (t = strstr (p, " Level ")))
					name = strchr (t + 1, ' ');
				else if ((t = strrchr (p, ' ')))
					name = t;	/* no trigger type: its last word */
				g_autofree char *n = g_strstrip (g_strdup (name ? name : ""));
				*wifi = !g_strcmp0 (n, WIFI_WAKE_IRQ);
				return g_strdup_printf ("IRQ %s (%s)", irq, *n ? n : "?");
			}
		}
	}
	return g_strdup_printf ("IRQ %s", irq);
}

/* a deep sleep that did not happen (why): after deep_tries in a row, a backoff */
static void
deep_failed (const char *why)
{
	d.deep_fails++;
	if (d.deep_fails < d.deep_tries) {
		g_message ("deep: no sleep, %s (%u of %u in a row)", why, d.deep_fails, d.deep_tries);
		return;
	}
	d.backoff_now = d.backoff_now ? MIN (d.backoff_now * 2, DEEP_BACKOFF_MAX) : d.deep_backoff;
	d.deep_retry_at = g_get_monotonic_time () + (gint64)d.backoff_now * G_USEC_PER_SEC;
	d.deep_fails = 0;
	g_warning ("deep: no sleep, %s: %u in a row, s2idle for %u min", why, d.deep_tries, (d.backoff_now + 59) / 60);
}

static void
on_slept (GObject *src, GAsyncResult *res, gpointer data)
{
	Step *s = g_task_get_task_data (G_TASK (res));
	d.busy = FALSE;
	if (s->err == ESHUTDOWN || d.shutdown) {
		shutdown_begun ();
		return;
	}
	gboolean tick = aod_fired ();
	if (s->hook_failed)
		deep_failed ("deep_hook prepare failed");
	if (s->err && s->count_err) {
		/* a wakeup event in between: whatever it was gets its time; no sleep was tried */
		cancelled (g_strerror (s->err));
	} else if (s->deep && (s->err == ENODEV || s->err == EACCES)) {
		g_warning ("deep: refused by the kernel (%s): s2idle from now on", g_strerror (s->err));
		d.deep = FALSE;
		hold (1);
	} else if (s->deep && s->err) {
		/* EBUSY: a wakeup event during the way down (the charger's interrupts); EOPNOTSUPP: the firmware did not
		 * take the SoC down (an interrupt was pending at the last moment) */
		g_autofree char *why = g_strdup_printf ("errno %d (%s)%s", s->err, g_strerror (s->err),
							 s->err == EBUSY ? ", a wakeup event came first"
							 : s->err == EOPNOTSUPP ? ", the firmware did not take the SoC down" : "");
		deep_failed (why);
		cancelled (why);
	} else if (s->err == EINVAL || s->err == EBUSY) {
		cancelled (g_strerror (s->err));
	} else if (s->err) {
		g_warning ("suspend: %s", g_strerror (s->err));
		hold (d.poll);
	} else {
		gboolean wifi;
		g_autofree char *why = wake_irq (&wifi);
		gboolean own = tick && d.screen_off && s->gen == d.gen && (!d.until || time (NULL) < d.until);
		g_autofree char *how = s->deep ? g_strdup ("deep")
			: s->not_now[0] ? g_strdup_printf ("s2idle (deep not now: %s)", s->not_now)
			: s->hook_failed ? g_strdup ("s2idle (deep_hook failed)")
			: g_strdup ("s2idle");
		g_message ("%s %.1f s, woken by %s%s", how, s->slept, why, own ? ": the AOD's clock" : "");
		if (s->deep) {
			d.deep_fails = 0;
			d.backoff_now = 0;
		}
		d.cancels = 0;
		d.cancel_wait = 0;
		d.cancel_until = 0;
		/* its own alarm: draw the new minute and sleep on */
		hold (own ? d.aod_hold : wifi ? d.wifi_hold : d.wake_hold);
	}
	if (d.screen_off)
		schedule (0);
}

static void
on_count (GObject *src, GAsyncResult *res, gpointer data)
{
	g_autoptr (GError) err = NULL;
	Step *s = g_task_get_task_data (G_TASK (res));
	d.busy = FALSE;
	if (!g_task_propagate_boolean (G_TASK (res), &err)) {
		g_warning ("%s", err->message);
		step_drop (s, d.poll * 1000);
		return;
	}
	/* the screen came on while a wakeup source held it (and maybe went
	 * off again, whose try found this step busy) */
	if (s->gen != d.gen || !d.screen_off) {
		step_drop (s, d.delay * 1000);
		return;
	}
	if (d.shutdown) {
		step_drop (s, G_MAXUINT);
		return;
	}
	/* or something else started */
	g_autofree char *why = blocker ();
	note_held (why);
	if (why) {
		step_drop (s, d.poll * 1000);
		return;
	}
	if (g_strcmp0 (s->not_now[0] ? s->not_now : NULL, d.not_now)) {
		g_free (d.not_now);
		d.not_now = s->not_now[0] ? g_strdup (s->not_now) : NULL;
	}
	Step *n = g_new0 (Step, 1);
	*n = *s;
	gboolean aod = d.aod && aod_showing ();
	gboolean hourly = aod && panel_clock ();
	aod_arm (aod, hourly);
	g_debug ("sleeping%s (wakeup_count %s%s)", n->deep ? ", deep" : "", n->count,
		 hourly ? ", the panel's clock, alarm on the hour" : aod ? ", AOD clock alarm" : "");
	d.busy = TRUE;
	g_autoptr (GTask) t = g_task_new (NULL, NULL, on_slept, NULL);
	g_task_set_task_data (t, n, g_free);
	g_task_run_in_thread (t, sleep_thread);
}

/* ---- before_sleep ---- */

static void
on_before_done (GObject *src, GAsyncResult *res, gpointer data)
{
	g_autoptr (GError) err = NULL;
	if (!g_subprocess_wait_check_finish (G_SUBPROCESS (src), res, &err))
		g_warning ("before_sleep: %s", err->message);
	g_clear_object (&d.before);
	if (d.screen_off && !d.busy)
		schedule (0);
}

/* TRUE if it started */
static gboolean
before_start (void)
{
	g_autoptr (GError) err = NULL;
	g_auto (GStrv) argv = NULL;
	if (!g_shell_parse_argv (d.before_sleep, NULL, &argv, &err) ||
	    !(d.before = g_subprocess_newv ((const char *const *)argv, G_SUBPROCESS_FLAGS_NONE, &err))) {
		g_warning ("before_sleep: %s", err->message);
		return FALSE;
	}
	d.before_until = g_get_monotonic_time () + BEFORE_MAX_S * G_USEC_PER_SEC;
	d.before_ran = TRUE;
	g_subprocess_wait_check_async (d.before, NULL, on_before_done, NULL);
	return TRUE;
}

static void
try_sleep (void)
{
	d.timer = 0;
	if (d.until && time (NULL) >= d.until) {
		g_message ("test run over: staying awake");
		d.until = 0;
		d.enabled = FALSE;
	}
	if (!d.enabled || d.busy || !d.screen_off || d.shutdown)
		return;
	gint64 now = g_get_monotonic_time ();
	double up = boottime ();
	if (up < d.boot_grace) {
		schedule ((guint)((d.boot_grace - up) * 1000) + 100);
		return;
	}
	if (now < d.hold_until) {
		schedule ((guint)((d.hold_until - now) / 1000) + 1);
		return;
	}
	/* sleeps cancelled in a row on the charger: wait, looking every poll seconds whether it is still in */
	if (now < d.cancel_until) {
		if (charger_online ()) {
			schedule ((guint)MIN ((d.cancel_until - now) / 1000 + 1, (gint64)d.poll * 1000));
			return;
		}
		d.cancel_until = 0;
		d.cancel_wait = 0;
	}
	g_autofree char *why = blocker ();
	note_held (why);
	if (why) {
		/* inhibitors, calls and PCMs say nothing when they end: look again */
		schedule (d.poll * 1000);
		return;
	}
	/* it would sleep now: before_sleep first, once a screen-off */
	if (d.before_due && !d.before) {
		d.before_due = FALSE;
		before_start ();
	}
	if (d.before && now < d.before_until) {
		/* on_before_done looks again */
		schedule ((guint)((d.before_until - now) / 1000) + 1);
		return;
	}
	Step *s = g_new0 (Step, 1);
	s->gen = d.gen;
	/* deep, unless a backoff runs: deep_hook prepare has the last word (count_thread) */
	s->deep = d.deep && now >= d.deep_retry_at;
	d.busy = TRUE;
	g_autoptr (GTask) t = g_task_new (NULL, NULL, on_count, NULL);
	g_task_set_task_data (t, s, g_free);
	g_task_run_in_thread (t, count_thread);
}

/* ---- setup ---- */

static guint
conf_uint (GKeyFile *kf, const char *key, guint def)
{
	g_autoptr (GError) err = NULL;
	int v = g_key_file_get_integer (kf, "sleep", key, &err);
	return err || v < 0 ? def : (guint)v;
}

static gboolean
conf_bool (GKeyFile *kf, const char *key, gboolean def)
{
	g_autoptr (GError) err = NULL;
	gboolean v = g_key_file_get_boolean (kf, "sleep", key, &err);
	return err ? def : v;
}

static void
load_conf (void)
{
	g_autoptr (GKeyFile) kf = g_key_file_new ();
	g_autoptr (GError) err = NULL;
	if (!g_key_file_load_from_file (kf, CONF, G_KEY_FILE_NONE, &err) &&
	    !g_error_matches (err, G_FILE_ERROR, G_FILE_ERROR_NOENT))
		g_warning ("%s: %s", CONF, err->message);
	d.enabled = conf_bool (kf, "enabled", TRUE);
	d.aod = conf_bool (kf, "aod_clock", TRUE);
	d.delay = conf_uint (kf, "delay", 5);
	d.wake_hold = conf_uint (kf, "wake_hold", 5);
	d.wifi_hold = conf_uint (kf, "wifi_hold", 2);
	d.aod_hold = conf_uint (kf, "aod_hold", 2);
	/* minutes, 1 to 60 */
	d.aod_step = CLAMP (conf_uint (kf, "aod_interval", 15), 1, 60) * 60;
	d.boot_grace = conf_uint (kf, "boot_grace", 120);
	d.poll = MAX (conf_uint (kf, "poll", 10), 1);
	d.deep_tries = MAX (conf_uint (kf, "deep_tries", 3), 1);
	d.deep_backoff = CLAMP (conf_uint (kf, "deep_backoff", 600), 10, DEEP_BACKOFF_MAX);
	d.cancel_tries = MAX (conf_uint (kf, "cancel_tries", 3), 1);
	d.cancel_backoff = CLAMP (conf_uint (kf, "cancel_backoff", 30), 1, CANCEL_BACKOFF_MAX);
	g_free (d.before_sleep);
	d.before_sleep = g_key_file_get_string (kf, "sleep", "before_sleep", NULL);
	if (d.before_sleep && !*g_strstrip (d.before_sleep))
		g_clear_pointer (&d.before_sleep, g_free);
	g_free (d.after_sleep);
	d.after_sleep = g_key_file_get_string (kf, "sleep", "after_sleep", NULL);
	if (d.after_sleep && !*g_strstrip (d.after_sleep))
		g_clear_pointer (&d.after_sleep, g_free);
	g_autofree char *state = g_key_file_get_string (kf, "sleep", "state", NULL);
	d.deep = state && !strcmp (g_strstrip (state), "deep");
	if (state && !d.deep && strcmp (state, "freeze"))
		g_warning ("%s: state=%s is neither freeze nor deep: freeze", CONF, state);
	g_clear_pointer (&d.deep_hook, g_strfreev);
	g_autofree char *hook = g_key_file_get_string (kf, "sleep", "deep_hook", NULL);
	g_autoptr (GError) herr = NULL;
	if (hook && *g_strstrip (hook) && !g_shell_parse_argv (hook, NULL, &d.deep_hook, &herr))
		g_warning ("%s: deep_hook: %s", CONF, herr->message);
	g_autofree char *cmdline = NULL;
	if (g_file_get_contents (ROOT "/proc/cmdline", &cmdline, NULL, NULL)) {
		g_auto (GStrv) args = g_strsplit_set (g_strstrip (cmdline), " ", -1);
		if (g_strv_contains ((const char *const *)args, NOSLEEP_ARG))
			d.enabled = FALSE;
	}
}

/* At the start, with deep sleep on: is it off for good (deep-off)? Did the last boot end in a deep sleep (its mark)?
 * And deep_hook resume -1, for what a daemon stopped between a prepare and its resume left armed. */
static void
deep_start (void)
{
	g_autofree char *name = g_path_get_basename (CONF);
	char *dot = strrchr (name, '.');
	if (dot)
		*dot = 0;
	g_autofree char *dir = g_build_filename (ROOT "/var/lib", name, NULL);
	g_autofree char *off = g_build_filename (dir, "deep-off", NULL);
	g_free (d.mark);
	d.mark = g_build_filename (dir, "deep-asleep", NULL);
	if (g_mkdir_with_parents (dir, 0755) < 0)
		g_warning ("%s: %s", dir, g_strerror (errno));
	g_autofree char *m = NULL;
	if (g_file_get_contents (d.mark, &m, NULL, NULL)) {
		g_auto (GStrv) f = g_strsplit (m, "\n", -1);
		g_autofree char *id = boot_id ();
		int then = f[0] && f[1] && f[2] ? atoi (f[2]) : -1, now = battery_capacity ();
		if (g_strcmp0 (f[0], id)) {
			if ((then >= 0 && then <= 15) || (now >= 0 && now <= 5)) {
				g_message ("the last boot ended in a deep sleep (begun %s, battery %d %%, now %d %%): "
					   "taken for an empty battery", f[1] ? f[1] : "?", then, now);
			} else {
				g_autofree char *text = g_strdup_printf (
					"the deep sleep begun %s (battery %d %%) never came back: the phone was restarted "
					"out of it, at a battery of %d %% after\n", f[1] ? f[1] : "?", then, now);
				if (!g_file_set_contents (off, text, -1, NULL))
					g_warning ("%s: cannot write", off);
			}
		}
		unlink (d.mark);
	}
	g_autofree char *why = NULL;
	if (g_file_get_contents (off, &why, NULL, NULL)) {
		g_warning ("deep sleep OFF: %s (remove %s to try it again)", g_strstrip (why), off);
		d.deep = FALSE;
	}
	if (d.deep_hook)
		run_hook ("resume", "-1", NULL);
}

static gboolean
on_quit (gpointer data)
{
	g_main_loop_quit (d.loop);
	return G_SOURCE_REMOVE;
}

static gboolean
on_usr1 (gpointer data)
{
	g_autofree char *why = blocker ();
	gint64 left = d.hold_until - g_get_monotonic_time ();
	g_autofree char *hold = left > 0 ? g_strdup_printf (", held after a wake for %.1f s more", left / 1e6) : NULL;
	gint64 cwait = d.cancel_until - g_get_monotonic_time ();
	g_autofree char *cancel = cwait > 0 ? g_strdup_printf (", waiting %.0f s more after cancelled sleeps", cwait / 1e6)
				   : NULL;
	gint64 back = d.deep_retry_at - g_get_monotonic_time ();
	g_autofree char *deep = !d.deep ? g_strdup ("")
		: back > 0 ? g_strdup_printf ("; deep: s2idle for %.0f s more (backoff)", back / 1e6)
		: d.not_now ? g_strdup_printf ("; deep: last not now: %s", d.not_now)
		: g_strdup_printf ("; deep: on, %u failed in a row", d.deep_fails);
	g_message ("screen %s, %s%s%s%s%s", d.screen_off ? "off" : d.sess ? "on" : "unknown (no session)",
		   why ? "held by " : "nothing holds it", why ? why : "", hold ? hold : "", cancel ? cancel : "", deep);
	return G_SOURCE_CONTINUE;
}

int
main (int argc, char **argv)
{
	gboolean verbose = FALSE;
	int test_s = 0;
	char *state = NULL;
	int aod_s = 0;
	GOptionEntry entries[] = {
		{ "verbose", 'v', 0, G_OPTION_ARG_NONE, &verbose, "Log every sleep", NULL },
		{ "for", 0, 0, G_OPTION_ARG_INT, &test_s, "Test run: sleep only for the next SECONDS, then stay awake",
		  "SECONDS" },
		{ "state", 0, 0, G_OPTION_ARG_STRING, &state, "freeze or deep, over the settings' state", "STATE" },
		{ "aod-every", 0, 0, G_OPTION_ARG_INT, &aod_s,
		  "Test run: the AOD's clock alarm every SECONDS (10 or more), over the settings' aod_interval", "SECONDS" },
		{ NULL, 0, 0, 0, NULL, NULL, NULL },
	};
	g_autoptr (GOptionContext) oc = g_option_context_new ("- sleep when the screen is off");
	g_option_context_add_main_entries (oc, entries, NULL);
	g_autoptr (GError) oerr = NULL;
	if (!g_option_context_parse (oc, &argc, &argv, &oerr)) {
		g_printerr ("%s\n", oerr->message);
		return 2;
	}
	if (verbose)
		g_log_set_debug_enabled (TRUE);
	load_conf ();
	if (state)
		d.deep = !strcmp (state, "deep");
	if (aod_s > 0)
		d.aod_step = MAX (aod_s, 10), d.aod_test = TRUE;
	if (test_s > 0) {
		d.until = time (NULL) + test_s;
		d.enabled = TRUE;
		d.boot_grace = 0;
	}
	g_autoptr (GError) err = NULL;
	d.sys = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &err);
	if (!d.sys) {
		g_printerr ("system bus: %s\n", err->message);
		return 1;
	}
	d.aod_fd = timerfd_create (AOD_CLOCK, TFD_NONBLOCK | TFD_CLOEXEC);
	if (d.aod_fd < 0) {
		g_printerr ("CLOCK_REALTIME_ALARM: %s\n", g_strerror (errno));
		return 1;
	}
	d.before_ran = TRUE;	/* by a daemon before this one, maybe: set_screen_off */
	d.loop = g_main_loop_new (NULL, FALSE);
	g_unix_signal_add (SIGTERM, on_quit, NULL);
	g_unix_signal_add (SIGINT, on_quit, NULL);
	g_unix_signal_add (SIGUSR1, on_usr1, NULL);
	g_dbus_connection_signal_subscribe (d.sys, "org.freedesktop.login1", "org.freedesktop.login1.Manager",
					    "PrepareForShutdown", "/org/freedesktop/login1", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
					    on_prepare_for_shutdown, NULL, NULL);
	if (system_stopping ())
		shutdown_begun ();
	d.aod_said = d.aod_step;
	if (d.deep || d.deep_hook)
		deep_start ();
	g_autofree char *aod = !d.aod ? g_strdup ("")
		: d.aod_test ? g_strdup_printf (", AOD clock alarm every %u s, a test's (hour with the panel's clock)", d.aod_step)
		: g_strdup_printf (", AOD clock alarm every %u min, or as Settings has it (hour with the panel's clock)",
				   d.aod_step / 60);
	g_autofree char *deep = d.deep ? g_strdup_printf ("deep sleep when deep_hook says so, s2idle when not (%u failed in a "
							  "row: s2idle for %u min)", d.deep_tries, d.deep_backoff / 60)
				       : g_strdup ("s2idle");
	g_message ("%s: %s %u s after the screen goes off, %u s awake after a wake (%u s after Wi-Fi)%s%s%s%s",
		   d.enabled ? "on" : "OFF", deep, d.delay, d.wake_hold, d.wifi_hold, aod,
		   d.before_sleep ? ", first running " : "", d.before_sleep ? d.before_sleep : "",
		   d.until ? ", test run" : "");
	session_check (NULL);
	/* logind tells of a new session too, but a look every few seconds is
	 * cheaper than following seat0 */
	g_timeout_add_seconds (d.poll, session_check, NULL);
	g_main_loop_run (d.loop);
	session_drop ();
	return 0;
}
