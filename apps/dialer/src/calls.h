/* The calls: the heart of the Phone's service. It keeps the list of calls the modem has, in the states of
 * call-types.h, and does what each change of a call asks for:
 *
 *  - a call comes: it rings (ringer.h), shows the answer screen over the lock screen, or a heads-up with Answer and
 *    Decline when the phone is in use (call-notifications.h);
 *  - a call is up: the call audio is switched in (callaudiod), the ongoing-call notification counts on, and with
 *    "Record every call" on it is recorded (call-recorder.h) until it is held or ends;
 *  - a call ends: it stays a moment as "Call ended", goes into the call log (call-log.h), and a missed one gets its
 *    notification.
 *
 * What the user asks (dial, answer, hang up, mute) comes in from the D-Bus side (calls-service.c), which is also
 * the one that tells the apps what changed. */
#pragma once

#include <gio/gio.h>

#include "call-log.h"
#include "call-types.h"
#include "modem.h"

typedef struct _Calls Calls;

typedef struct {
  /* the calls, a call's state, mute, speaker, the status or what the modem can do changed: the Calls property */
  void (*changed) (gpointer data);
  /* a row came into the call log or went: the apps read it again */
  void (*log_changed) (gpointer data);
  /* call @id's recording did not start after all; @message is what the user is told */
  void (*recording_failed) (guint id, const char *message, gpointer data);
  /* call @id's keypad tones cannot be sent, neither by the modem nor in-band; told once in a call */
  void (*tones_failed) (guint id, const char *message, gpointer data);
} CallsCallbacks;

Calls      *calls_new (GDBusConnection *session, GDBusConnection *system, GSettings *settings, CallLog *log,
                       const CallsCallbacks *callbacks, gpointer data);
void        calls_free (Calls *self);

/* the calls as the service hands them out: aa{sv}, oldest first. Each has "id" (u), "number" (s), "presentation"
 * (u, Presentation), "direction" (u, CallDirection), "state" (u, CallState), "end" (u, CallEnd), "created" and
 * "connected" (x, Unix ms; connected is 0 until the call is first up), "multiparty" (b), "post-dial-wait" (s: the
 * tones after a wait in the number dialled, "Send the following tones?"; "" when it is not waiting) and "recording"
 * (x, Unix ms when its recording started; 0 when it is not being recorded) */
GVariant   *calls_get_calls (Calls *self);
gboolean    calls_get_muted (Calls *self);
gboolean    calls_get_speaker (Calls *self);
/* where the call's sound goes while its audio is on (from dialling until the last call is over): "speaker" (turned
 * on), "bluetooth" (a hands-free device connected), "headset" (one plugged in), "earpiece"; "" with no call audio, or
 * while the sound server has not said (call-route.h). The shell turns the screen off at the ear only on "earpiece" */
const char *calls_get_audio_route (Calls *self);
/* "ready"; "no-modem"; "emergency-only" (no SIM, or not registered); "gateway" (a SIP gateway has the modem) */
const char *calls_get_status (Calls *self);
/* what the modem can do besides calling and answering: "hold" (and so swap and answer-and-hold); and "dtmf", always
 * (keypad tones go in-band when the modem does not send them) */
GStrv       calls_get_features (Calls *self);
/* the network's country, "DE"; "" while unknown */
const char *calls_get_country (Calls *self);
/* a call can be recorded: the sound card has the call's capture (call-audio-ucm.h), and with "Announce recording"
 * on, the announcement can be played into the call (it has the PCM for it, and the announcement's sound) */
gboolean    calls_get_can_record (Calls *self);

/* a call is up, ringing or held: where 0-5 are GSM's call control (mmi.h) */
gboolean    calls_in_call (Calls *self);
/* the modem the calls go through, for USSD (ussd.h) */
Modem      *calls_get_modem (Calls *self);

/* a SIP gateway took the modem (gateway mode) or gave it back: the service stands aside meanwhile */
void        calls_set_gateway (Calls *self, gboolean gateway);

/* the user's asks. Each answers with an error when it cannot be done; the call's state says when it is done.
 * calls_dial refuses a code (mmi.h): only a number is called */
guint       calls_dial (Calls *self, const char *number, GError **error);
gboolean    calls_answer (Calls *self, guint id, GError **error);
/* answer a waiting call and end the one that is up (GSM's CHLD=1) */
gboolean    calls_answer_and_release (Calls *self, guint id, GError **error);
gboolean    calls_decline (Calls *self, guint id, GError **error);
gboolean    calls_hangup (Calls *self, guint id, GError **error);
gboolean    calls_set_held (Calls *self, guint id, gboolean held, GError **error);
/* the in-call keypad's tones (0-9, *, #, A-D), sent once the call is up, after those on their way */
gboolean    calls_send_dtmf (Calls *self, guint id, const char *tones, GError **error);
/* the answer to "Send the following tones?": the rest of the number's tones go out, or not */
gboolean    calls_continue_post_dial (Calls *self, guint id, gboolean proceed, GError **error);
void        calls_set_muted (Calls *self, gboolean muted);
void        calls_set_speaker (Calls *self, gboolean speaker);
/* the Record button: the call, which is up, recorded from now on (another call's recording ends: one at a time), or
 * its recording ended. A recording the user ended is not started again by "Record every call" */
gboolean    calls_set_recording (Calls *self, guint id, gboolean recording, GError **error);
/* the ringing stops, the call goes on ringing silently (a volume key) */
void        calls_silence_ringer (Calls *self);
/* Settings' ringtone preview (NULL stops it) and the main dialpad's keypad tones (ringer.h); none while there is a
 * call, whose sound has the speaker */
void        calls_preview_ringtone (Calls *self, const char *uri);
void        calls_play_tone (Calls *self, char key);
void        calls_stop_tone (Calls *self);
void        calls_prepare_tones (Calls *self);
void        calls_release_tones (Calls *self);
/* the in-call screen is in front, or no longer: an incoming call's notification then does not peek over it */
void        calls_set_incall_visible (Calls *self, gboolean visible);
/* the missed calls are seen: their notification goes */
void        calls_missed_seen (Calls *self);
/* these missed calls are seen (their row in Recents was opened): their notifications go */
void        calls_calls_seen (Calls *self, const gint64 *ids, guint n);
