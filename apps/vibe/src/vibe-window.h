/* Vibe's window: the conversation on the stage (dictate-stage.h), its Settings and introduction as pages over it.
 *
 * What is said is heard by the speech engine Dictate has too (apps/dictate/src, dictate-engine.h), a turn at a time,
 * and goes to the model (dictate-talk.h), whose reply is written and spoken. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *vibe_window_new           (GtkApplication *app);
/* what a tap does: listen, or stop (the "dictate" action, for other programs) */
void       vibe_window_toggle        (GtkWidget *window);
/* a volume key the shell passed on (1 up, -1 down), Vibe having taken them in Vision help while a card waits */
void       vibe_window_volume_key    (GtkWidget *window, int direction);
/* the power key pressed once in Vision help: speaking, listening and writing stop */
void       vibe_window_quiet         (GtkWidget *window);
/* in Vision help, opened: it listens, unless it does already */
void       vibe_window_listen        (GtkWidget *window);
/* the power key held (`held`) and let go: Vibe listens from the hold, through any pause while the key is held, and
 * once it is let go until the speaker pauses; then answers. `locked`: the shell's word, for the log; the talk reads
 * the lock itself on each turn (dictate-lock.h) */
void       vibe_window_hold          (GtkWidget *window, gboolean held, gboolean locked);
/* the hold given up while the key is still down (it became part of a key chord): listening stops, nothing is sent */
void       vibe_window_hold_cancel   (GtkWidget *window);

/* the call `id` rings, and is said aloud, then Vibe listens for what to do (the window need not be on the screen); it
 * stopped ringing; the calls now (DictateCall, dictate-calls.h), for what the model is told goes on */
void       vibe_window_announce_call (GtkWidget *window, guint id, gint64 created);
/* a11y-r3 item 10: a new text (bugle_db's message `id`) said in Vision help; its words only when asked */
void       vibe_window_announce_message (GtkWidget *window, gint64 id, const char *from, const char *text);
/* `gone`: no longer among the calls (not answered): a missed call is said in Vision help */
void       vibe_window_call_stopped  (GtkWidget *window, guint id, gboolean gone);
void       vibe_window_calls_changed (GtkWidget *window, GPtrArray *calls);
/* the Clock's alarm or a timer rings (TRUE) or has stopped (normal-r1 P2-1) */
void       vibe_window_alarm         (GtkWidget *window, gboolean ringing);

G_END_DECLS
