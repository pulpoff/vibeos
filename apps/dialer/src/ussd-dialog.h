/* The Phone app's side of the codes typed on its dialpad (mmi.h), shown as Android's phone app shows them:
 *  - a USSD code: "Running USSD code…" with Cancel while the network answers; then its text, which can be selected
 *    and copied; a menu's question with a field for the answer, Cancel and Send; or why nothing came, in plain words;
 *  - the network's own text or question, which the call service hands the app ("show-ussd"), the same way;
 *  - *#06#: the IMEI;
 *  - a code this phone does not do (yet): so, and that nothing was sent.
 * One dialog at a time: a new one takes the place of the one up. The session itself is the call service's (ussd.h):
 * a dialog closed with Cancel, or the app closed with a question up, ends it. */
#pragma once

#include <gtk/gtk.h>

#include "mmi.h"

G_BEGIN_DECLS

/* sends @code (MMI_USSD, as mmi_classify gave it) and shows what comes, over @parent's window */
void ussd_dialog_run (GtkWidget *parent, const char *code);
/* what the service's "show-ussd" brings: @kind "message", "request" (an answer is awaited) or "error" */
void ussd_dialog_show (GtkWidget *parent, const char *kind, const char *text);
/* *#06# */
void ussd_dialog_show_imei (GtkWidget *parent);
/* a code of @kind (not MMI_NUMBER, MMI_USSD or MMI_IMEI) that is not sent */
void ussd_dialog_show_unsupported (GtkWidget *parent, MmiKind kind, MmiService service);

G_END_DECLS
