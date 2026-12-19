/* What an app needs to run in the sandbox, which has Wayland and no X11 (no DISPLAY, ever), by the toolkit its
 * package is made with: the rules in companions.conf (/usr/share/vibeos-sandbox, VIBEOS_SANDBOX_COMPANIONS for the
 * tests), one group per toolkit, named as the user is told:
 *
 *   [LibreOffice]
 *   Match=libreoffice-core                   the app's package is one of these, or depends on one directly
 *   Install=libreoffice-gtk3                 the toolkit's part for Wayland, installed with the app
 *   Environment=SAL_USE_VCLPLUGIN=gtk3;GDK_BACKEND=wayland   set in its sandbox at every start
 *
 *   [GTK 2]
 *   Match=libgtk2.0-0t64;libgtk2.0-0
 *   X11Only=true                             no Wayland at all: the app cannot run on VibeOS (yet)
 *
 *   [GTK 3]
 *   Match=libgtk-3-0t64;libgtk-3-0           a toolkit with Wayland of its own: nothing to add
 *
 * An X11-only rule counts only when no other rule matches: an app made with GTK 3 that also links GTK 2 for a plugin
 * runs.
 *
 * Used where an app comes: App Installer's install adds Install= to its own transaction and refuses an X11-only app
 * (vibeos-sandbox companions, which it runs); vibeos-sandbox sync, after apt from a terminal, asks App Installer for
 * what a sandboxed app is missing; and the sandbox sets Environment= at every start (vs-run.c, from the app's record,
 * which registering it writes). */
#pragma once

#include "vs-registry.h"

G_BEGIN_DECLS

#define VS_COMPANIONS_PATH "/usr/share/vibeos-sandbox/companions.conf"

typedef struct {
  GPtrArray *install;    /* char *: packages besides its own */
  GPtrArray *env;        /* char *: NAME=VALUE */
  char      *x11_only;   /* the toolkit it is made with, which has no Wayland; NULL: it can run here */
} VsNeeds;

/* the rules: VIBEOS_SANDBOX_COMPANIONS, or the sysroot's VS_COMPANIONS_PATH; none (an empty set) when there is no
 * such file */
GKeyFile *vs_companions_load (const VsDirs *dirs);
/* what an app of `package` needs, which depends on `depends` (its Depends and Pre-Depends, names only) */
VsNeeds  *vs_needs_for       (GKeyFile *rules, const char *package, const char *const *depends);
void      vs_needs_free      (VsNeeds *needs);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (VsNeeds, vs_needs_free)

/* the names a Depends field lists ("a (>= 1), b:any | c" gives a, b, c) */
char    **vs_depends_names   (const char *field);

/* a sandboxed app's package whose toolkit's part is not installed (apt installed or updated it, or the rules are new) */
typedef struct {
  char *companion;   /* what is missing */
  char *package;     /* the registered package that needs it, and its version */
  char *version;
} VsMissing;

/* VsMissing *, one per missing companion (the first package that needs it); `installed` as vs_dpkg_installed gives */
GPtrArray *vs_companions_missing (const VsDirs *dirs, GKeyFile *rules, GHashTable *installed);
/* App Installer was asked for it for this version of the package already (the asked record, in the sandbox's data);
 * marking it says it was */
gboolean   vs_companion_asked    (const VsDirs *dirs, const VsMissing *missing);
void       vs_companion_mark     (const VsDirs *dirs, const VsMissing *missing);

/* After apt (vibeos-sandbox sync --wait, after dpkg): asks App Installer (vibeos.Installer1.InstallPackage on `bus`,
 * or the session bus) for each companion missing and not asked for yet for that version of the app, and marks the
 * ones it reached. The number asked. */
guint      vs_companions_ask     (const VsDirs *dirs, GDBusConnection *bus);

G_END_DECLS
