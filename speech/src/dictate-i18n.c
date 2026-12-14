/* What the library sets up for the user's language when it is loaded, before an app makes its first dialog: its own
 * strings' translations are in their gettext domain, vibeos-speech-1 (GETTEXT_PACKAGE), apart from the app's. */
#include <glib/gi18n-lib.h>

__attribute__ ((constructor)) static void
dictate_i18n_init (void)
{
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
}
