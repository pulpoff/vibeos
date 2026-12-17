/* vibeos-focus: the keyboard focus that GTK and libvibeos hand out by themselves, as a window first shows, a page is
 * pushed or a dialog is presented, kept where it went before pressables and switches took the focus (normal-r1 P1-5).
 *
 * VibeosPressable and VibeosSwitch take the focus so that Tab, a keyboard and a screen reader reach them. But then
 * the first one on a page was also what GTK focused by itself as the window showed (it gives a window with no focus
 * the first widget that takes it), and what a page pushed or a dialog presented was given: the Back button, the first
 * row, a dialog's Cancel, in place of the text field that had it before, or of nothing. A field no longer focused
 * kept the on-screen keyboard away; a button focused would take a hardware keyboard's Enter.
 *
 * So, while the focus is handed out by itself, pressables and switches decline it (vibeos_focus_declined, in their
 * focus and grab_focus): it goes where it went before they took it at all. A window watches for that from the moment
 * one of them is in it (vibeos_focus_watch_root). Once the keyboard is in use (the focus ring showing, or a pressable
 * or switch holding the focus, which a tap never gives them), a page pushed or a dialog presented gives its first
 * control the focus as it is, pressables too: Tab and a screen reader's keys then go on from there.
 *
 * Private to libvibeos: not installed. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* whether `widget`, a pressable or a switch, declines a focus handed out by itself now */
gboolean vibeos_focus_declined     (GtkWidget *widget);
/* `widget`'s window, once it is in one, gives its first focus as it did before pressables took it: called as a
 * pressable or switch is rooted */
void     vibeos_focus_watch_root   (GtkWidget *widget);
/* gtk_widget_grab_focus () and gtk_widget_child_focus () for a focus libvibeos hands out by itself (a page pushed, a
 * dialog presented): pressables and switches decline it unless the keyboard is in use */
gboolean vibeos_focus_grab_quietly  (GtkWidget *widget);
gboolean vibeos_focus_child_quietly (GtkWidget *widget, GtkDirectionType direction);

G_END_DECLS
