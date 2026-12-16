/* A project as an installable .deb (docs/developer/architecture.md, A10).
 *
 * The package is made in the developer sandbox, like a build (devd-jobs.c plans the steps): the project is configured
 * a second time with the prefix /usr in a build directory of its own, compiled, and installed by Meson into a tree
 * there (DESTDIR). The project's code can write that build directory and tree, and nothing else. Then devd checks the
 * tree (below), writes the app's permissions into its desktop file and the package's DEBIAN/control, and dpkg-deb
 * makes the .deb in a directory the project's code never gets to write (devd_package_out_dir). lintian checks it
 * when it is installed; its findings are advice, the tree's checks decide.
 *
 * The package's name is provisional (architecture.md §6, decision 1 is open): "localapp-" and the app id in lower
 * case, an underscore as "-" and each capital letter as "+" and the letter, so that two ids never get one name and
 * no name is ever VibeOS's own (vibeos, vibeos-*, which App Installer and the sandbox treat as the system's) or an
 * archive package's: top.example.notes is localapp-top.example.notes, org.example.Text_Pad is
 * localapp-org.example.+text-+pad.
 *
 * What the tree may hold: the app's own files, and nothing that would change what the system or another app does.
 *   usr/bin/<program>                                          its programs, by names the system does not
 *                                                              have (dpkg does not see that /bin is /usr/bin)
 *   usr/lib/<package>/…, usr/libexec/<package>/…               its private libraries and helpers
 *   usr/share/<app id>/…, usr/share/<package>/…                its data
 *   usr/share/doc/<package>/…
 *   usr/share/applications/<app id>.desktop                    required, one: Type=Application, Exec a program of
 *                                                              the package, Icon the app id
 *   usr/share/metainfo/<app id>.metainfo.xml (or .appdata.xml) required
 *   usr/share/icons/hicolor/<size>/apps/<app id>[-symbolic].svg|.png   at least one
 *   usr/share/locale/<lang>/LC_MESSAGES/<app id>.mo (or <package>.mo)
 *   usr/share/glib-2.0/schemas/<app id>.gschema.xml
 * Plain files, directories, and links that point (relatively) inside usr/; no set-id or world-writable modes, no
 * device, pipe or socket; at most 20000 entries, 32 levels and 1 GiB. Anything else is a problem: a file in a place
 * the system reads (systemd, udev, polkit, D-Bus, GIO modules, thumbnailers…) would run with more than the app's
 * rights. Maintainer scripts never come from the project: devd writes DEBIAN/control and nothing else there. */
#pragma once

#include <gio/gio.h>

#include "vd-manifest.h"

G_BEGIN_DECLS

/* the app's local package name; NULL for an id that is not valid */
char     *devd_package_name        (const char *app_id);
/* the packages' architecture: dpkg's (arm64 on a phone). NULL with the reason when dpkg cannot say */
char     *devd_package_arch        (GError **error);
/* FALSE, with the reason in `error` (G_DBUS_ERROR_FAILED), when the project cannot be packaged as it is: its manifest
 * has problems, its id is in VibeOS's own namespace (vibeos.*) */
gboolean  devd_package_check_project (const char *app_id, GError **error);

/* Checks the tree `root` against the rules above, for the app `app_id`: each problem as "where: what" in `problems`;
 * the ELF files (relative paths) in `elf`; its size in bytes. `made`: the tree as devd finished it, whose DEBIAN
 * directory (devd's, with DEBIAN/control at most) is not a problem; otherwise, as Meson installed it, any DEBIAN is.
 * FALSE with `error` only when the tree cannot be read. */
gboolean  devd_package_check_tree  (const char *root, const char *app_id, gboolean made, GPtrArray *problems,
                                    GPtrArray *elf, guint64 *size, GError **error);
/* makes the tree's DEBIAN directory, empty (dpkg-shlibdeps finds the package's root by it); there must be none */
gboolean  devd_package_make_debian (const char *root, GError **error);
/* writes X-VibeOS-Permissions (the manifest's permissions, `;`-separated, empty for none) into the tree's desktop file,
 * and X-VibeOS-USB-Devices (the manifest's usb:, the key taken out when there are none): what vibeos-sandbox registers
 * the installed app with. `note` gets a line when the desktop file had another value. */
gboolean  devd_package_set_permissions (const char *root, const char *app_id, char **permissions, char **usb,
                                        GString *note, GError **error);
/* the Depends dpkg-shlibdeps wrote into `substvars` ("" when it found none); NULL with the reason when it is not one */
char     *devd_package_read_depends (const char *substvars, GError **error);
/* writes DEBIAN/control into the tree */
gboolean  devd_package_write_control (const char *root, const VdManifest *m, const char *app_id, const char *arch,
                                      const char *depends, guint64 size, GError **error);

/* The record of the package made last (package.ini in its out directory) */
typedef struct {
  char    *name, *version, *arch, *file, *sha256, *depends, *lintian;
  guint64  size;
  gint64   built;
  char   **permissions;
  char   **usb;            /* the USB devices its desktop file has, as the manifest listed them */
  char   **lintian_tags;
  char   **problems;
} DevdPackageRecord;

void               devd_package_record_free (DevdPackageRecord *r);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (DevdPackageRecord, devd_package_record_free)
DevdPackageRecord *devd_package_record_load (const char *app_id);
gboolean           devd_package_record_save (const char *app_id, const DevdPackageRecord *r, GError **error);
/* the record's .deb, by its absolute path */
char              *devd_package_record_path (const char *app_id, const DevdPackageRecord *r);
/* a file's SHA-256 (hex); NULL with `error` */
char              *devd_package_sha256      (const char *path, guint64 *size, GError **error);

/* What is wrong with the package made last, as it is now: none made, its .deb gone or changed since, made from
 * another version or other permissions or USB devices than the manifest has now, or the problems its checks found. Empty: it can be
 * installed. */
GPtrArray         *devd_package_problems    (const char *app_id);
/* GetPackage's answer (dbus/vibeos.Devd1.xml) */
GVariant          *devd_package_info        (const char *app_id, GError **error);

G_END_DECLS
