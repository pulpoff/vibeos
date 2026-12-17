/* dictate-offline: Agent's commands when its model cannot be reached (no network, or VibeOS's server down): a fixed
 * grammar in Agent's seven languages (en, de, es, fr, it, ru, uk) for the core of what it does, each command run with
 * the same tools the model uses, and the reply written from the tool's result in the user's language.
 *
 * The commands: the time; the battery; an alarm or a timer set, cancelled or listed; Wi-Fi or Bluetooth on or off;
 * an app opened; "call X" and "text X saying Y" (the confirm card, as always); the latest messages read; undo;
 * "what did you just do?"; and a ringing call answered or declined, an ongoing one hung up.
 *
 * The words are matched loosely: lower case, the punctuation gone, numbers said in words read as numbers ("sept
 * heures trente" is 7:30), so that what Moonshine and Vosk write both work. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* runs the tool `name` with `arguments` (JSON): its result (JSON), owned by the caller */
typedef char *(*DictateOfflineRun) (const char *name, const char *arguments, gpointer data);

/* the reply to `said` in `language`, the tools it needs run through `run`; `private_speaker`: the loudspeaker is on in
 * private mode, so no names or message texts in it. Never NULL: what it cannot do, it says it cannot do offline */
char       *dictate_offline_reply  (const char *language, const char *said, gboolean private_speaker,
                                    DictateOfflineRun run, gpointer data);
/* the line said once, before the first reply offline */
const char *dictate_offline_notice (const char *language);

/* what the whole of a turn says about a card waiting on the screen ("send it", "cancel"), the model not asked */
typedef enum {
  DICTATE_CONFIRM_WORD_NONE,    /* something else: a correction, a question; for the model */
  DICTATE_CONFIRM_WORD_CONFIRM, /* "send", "yes", "call", "go ahead": dictate_talk_confirm_async () */
  DICTATE_CONFIRM_WORD_CANCEL,  /* "cancel", "no", "stop", "don't": dictate_action_cancel () */
} DictateConfirmWord;
DictateConfirmWord dictate_offline_confirm_word (const char *language, const char *text);

/* V3: the whole of a turn turns Vision help (dictate-vision.h) on (1: "turn on vision help", "I can't see the
 * screen") or off (0: "turn off vision help"); -1 when it is anything else, for the model. Done on the phone, before
 * the model and without it, so that it works offline and locked */
int         dictate_offline_vision_word (const char *language, const char *said);
/* what Vibe says to it, in `language` */
typedef enum {
  DICTATE_VISION_ON,            /* turned on: what the mode is, and how to talk to Vibe */
  DICTATE_VISION_ALREADY_ON,
  DICTATE_VISION_ASK_OFF,       /* the card: turning it off is asked first */
  DICTATE_VISION_ALREADY_OFF,
  DICTATE_VISION_MISSING,       /* libvibeos has no such key */
  DICTATE_VISION_OFF_DONE,      /* turned off: how to turn it back on (a11y-r5 #9) */
  DICTATE_VISION_OFF_HOLD,      /* the same, where power twice opens something else but the hold talks to Vibe */
  DICTATE_VISION_OFF_ASK,       /* the same, where neither reaches Vibe: someone sighted turns it on (a11y-r6 P2) */
  DICTATE_VISION_N_LINES,
} DictateVisionLine;
const char *dictate_offline_vision_line (const char *language, DictateVisionLine line);

/* a11y-r3 item 8: Vibe's own speech, asked by a whole turn ("repeat", "faster", "what can I say"): answered on the
 * phone, the model not asked */
typedef enum {
  DICTATE_SPEECH_NONE,
  DICTATE_SPEECH_REPEAT,
  DICTATE_SPEECH_FASTER,
  DICTATE_SPEECH_SLOWER,
  DICTATE_SPEECH_LOUDER,
  DICTATE_SPEECH_QUIETER,
  DICTATE_SPEECH_HELP,
  DICTATE_SPEECH_WAITING,
  DICTATE_SPEECH_NORMAL,        /* normal speed */
  DICTATE_SPEECH_COLOURS,       /* what do the colours mean (Vision help's band, a11y-r3 item 13) */
  DICTATE_SPEECH_STATUS,        /* "what's happening", "what do I do now" (a11y-redesign-r7 2.8, 7.3): the moment's
                                 * answer (DictateStatusLine), the card if one waits. Not "what's new" nor "where am
                                 * I" (the place, for a blind user above all), which stay the model's */
  DICTATE_SPEECH_HOME,          /* "go home": the face, Vision help's home (a11y-redesign-r7 2.7, 5.1) */
  DICTATE_SPEECH_LESSON,        /* "lesson", "teach me again": the first-run lesson (a11y-redesign-r7 7.2) */
  DICTATE_SPEECH_N,
} DictateSpeechCommand;
DictateSpeechCommand dictate_offline_speech_command (const char *language, const char *said);
/* a11y-redesign-r7 7.2: the whole of a turn ends the lesson ("skip", "skip the lesson", "stop the lesson", "later");
 * "skip" in a longer request ("skip this song") does not */
gboolean    dictate_offline_lesson_skip_word (const char *language, const char *said);
typedef enum {
  DICTATE_SPEECH_NOTHING_YET,
  DICTATE_SPEECH_FASTER_LINE,
  DICTATE_SPEECH_FASTEST,
  DICTATE_SPEECH_SLOWER_LINE,
  DICTATE_SPEECH_SLOWEST,
  DICTATE_SPEECH_LOUDER_LINE,
  DICTATE_SPEECH_QUIETER_LINE,
  DICTATE_SPEECH_NO_VOLUME,
  DICTATE_SPEECH_HELP_LINE,
  DICTATE_SPEECH_HELP_KEYS,     /* said first in Vision help: how to talk to Vibe and answer it */
  DICTATE_SPEECH_NOTHING_WAITING,
  DICTATE_SPEECH_CARD_WAITING,
  DICTATE_SPEECH_CARD_KEYS,     /* in Vision help */
  DICTATE_SPEECH_UNLOCK_FIRST,  /* "repeat" on a locked phone, of what was said unlocked */
  DICTATE_SPEECH_QUIETEST,      /* Vision help's floor (20 %) */
  DICTATE_SPEECH_NORMAL_LINE,
  DICTATE_SPEECH_COLOURS_LINE,
  DICTATE_SPEECH_HELP_RINGS,    /* added in Vision help, after the help line: a call's and an alarm's keys */
  DICTATE_SPEECH_CODE_SAY_IT,   /* Vision help's two-finger tap after a code: the code only by voice (its checks) */
  DICTATE_SPEECH_N_LINES,
} DictateSpeechLine;
const char *dictate_offline_speech_line (const char *language, DictateSpeechLine line);

/* a11y-r3 item 10: a new text announced in Vision help, and the whole turn after it that asks for it ("read it") */
gboolean dictate_offline_message_read_word (const char *language, const char *said, gboolean right_after);
typedef enum {
  DICTATE_MESSAGE_NEW_KEYS,     /* %s who; Vibe in front, its keys taken */
  DICTATE_MESSAGE_NEW_VOICE,    /* %s who; not in front: by voice */
  DICTATE_MESSAGE_CODE,         /* %s who: a code, which the user may not have asked for: the warning */
  DICTATE_MESSAGE_SAYS,         /* %s who, %s the text (codes hidden) */
  DICTATE_MESSAGE_LOCKED,
  DICTATE_MESSAGE_GONE,
  DICTATE_MESSAGE_NUMBER,       /* %s the last digits, spoken: who, for a sender with no name */
  DICTATE_MESSAGE_BUSY,         /* %s who: a text that came while Vibe was busy, said at the next quiet moment */
  DICTATE_MESSAGE_N_LINES,
} DictateMessageLine;
const char *dictate_offline_message_line (const char *language, DictateMessageLine line);

/* a11y-r3 item 13 (ui-r3-settings.md §3.5): each colour of Vision help's band named once, the first time it shows */
typedef enum {
  DICTATE_COLOUR_LISTENING,
  DICTATE_COLOUR_WORKING,
  DICTATE_COLOUR_SPEAKING,
  DICTATE_COLOUR_NOT_DONE,
  DICTATE_COLOUR_WAITING,
  DICTATE_COLOUR_CALLS,
  DICTATE_COLOUR_MESSAGES,
  DICTATE_COLOUR_TIME,
  DICTATE_COLOUR_DONE,
  DICTATE_COLOUR_N_LINES,
} DictateColourLine;

const char *dictate_offline_colour_line (const char *language, DictateColourLine line);

/* a11y-redesign-r7 2.8, 4.3, 7.3: the moment's state in short, calm sentences, as a screen reader says it, for "what's
 * happening" and the hold on the screen; the caller puts together the ones it needs ("Ready. It's 3:40. Battery 52
 * percent. Press the power button twice to talk."). A count is "New messages: 2", so no plural agrees with it */
typedef enum {
  DICTATE_STATUS_READY,
  DICTATE_STATUS_TIME_BATTERY,          /* %s the time, as the caller formats it; %d the battery, in percent */
  DICTATE_STATUS_TIME_BATTERY_CHARGING, /* the same, while it charges */
  DICTATE_STATUS_TIME_ONLY,             /* %s the time: no battery known */
  DICTATE_STATUS_MESSAGES,              /* %d new messages */
  DICTATE_STATUS_MISSED,                /* %d missed calls */
  DICTATE_STATUS_TALK_HINT,             /* nothing happening: how to talk */
  DICTATE_STATUS_CARD,                  /* %s the waiting card's summary ("a message to Anna: I'm late"); its keys */
  DICTATE_STATUS_LISTENING,
  DICTATE_STATUS_WORKING,
  DICTATE_STATUS_SPEAKING,              /* while Vibe speaks: how to stop it */
  DICTATE_STATUS_IN_CALL,               /* and how to hang up */
  DICTATE_STATUS_HOME,                  /* "go home" done: the face */
  DICTATE_STATUS_OFFLINE,               /* and what still works */
  DICTATE_STATUS_QUIET_HOURS,           /* Vibe says nothing on its own (a11y-r8 P1-9: there is no favourites rule) */
  DICTATE_STATUS_TIMER,                 /* %s the time left, as the caller formats it ("9 minutes") */
  DICTATE_STATUS_QUIET_CALLS,           /* after QUIET_HOURS, with quiet-calls on: calls are still announced */
  DICTATE_STATUS_N_LINES,
} DictateStatusLine;
const char *dictate_offline_status_line (const char *language, DictateStatusLine line);

/* a11y-redesign-r7 7.2, a11y-r8: the first-run lesson, about two minutes, one entry per line said. Each key step has
 * its prompt, the prompt once more (_AGAIN: nothing happened for 10 s; after it the lesson moves on) and what the key
 * means (_DONE). The steps are said in this order (not the enum's): INTRO, VOLUME_UP, VOLUME_DOWN, HOLD, PRACTICE
 * (CANCEL, then SEND), COLOURS, POWER_TWICE, and POWER_ONCE last: its press turns the screen off and locks the phone,
 * so POWER_ONCE_DONE and END, in one breath, are said with the screen off. The volume key is one rocker, its top and
 * bottom ends; the small key under it (the S10e's side key) is not it. No line has a printf argument */
typedef enum {
  DICTATE_LESSON_INTRO,                 /* after the mode-on line: five things, and power twice and "skip" to skip */
  DICTATE_LESSON_VOLUME_UP,             /* the volume key's top end */
  DICTATE_LESSON_VOLUME_UP_AGAIN,
  DICTATE_LESSON_VOLUME_UP_DONE,        /* that's yes */
  DICTATE_LESSON_VOLUME_DOWN,           /* its bottom end, not the small key under it */
  DICTATE_LESSON_VOLUME_DOWN_AGAIN,
  DICTATE_LESSON_VOLUME_DOWN_DONE,      /* that's no */
  DICTATE_LESSON_POWER_ONCE,            /* the last: "I'll talk for a while", the screen goes dark too; then TEXT */
  DICTATE_LESSON_POWER_ONCE_TEXT,       /* a long, harmless text (the sea in the morning, about 20 s) to be stopped */
  DICTATE_LESSON_POWER_ONCE_AGAIN,      /* the text read to its end: once more, before the text again */
  DICTATE_LESSON_POWER_ONCE_DONE,       /* that's stop, and the screen off; END follows at once */
  DICTATE_LESSON_POWER_TWICE,           /* and ask the time; after COLOURS */
  DICTATE_LESSON_POWER_TWICE_AGAIN,
  DICTATE_LESSON_POWER_TWICE_DONE,      /* said after the time's own answer */
  DICTATE_LESSON_PRACTICE,              /* a message that goes nowhere */
  DICTATE_LESSON_PRACTICE_NAME,         /* the practice card's recipient ("Practice"), for its summary */
  DICTATE_LESSON_PRACTICE_TEXT,         /* and its text ("hello") */
  DICTATE_LESSON_PRACTICE_CARD,         /* its read-back: "To Practice: hello. Send?" */
  DICTATE_LESSON_PRACTICE_CANCEL,       /* the volume key's bottom end */
  DICTATE_LESSON_PRACTICE_CANCEL_AGAIN,
  DICTATE_LESSON_PRACTICE_CANCEL_DONE,  /* "Cancelled. Nothing was sent." */
  DICTATE_LESSON_PRACTICE_SEND,         /* the card again, and its top end; said before or after the read-back */
  DICTATE_LESSON_PRACTICE_SEND_AGAIN,
  DICTATE_LESSON_PRACTICE_SEND_DONE,    /* "That's how sending works. This one went nowhere." */
  DICTATE_LESSON_HOLD,                  /* hold the screen; after VOLUME_DOWN */
  DICTATE_LESSON_HOLD_AGAIN,
  DICTATE_LESSON_HOLD_DONE,             /* said after the status the hold gave */
  DICTATE_LESSON_COLOURS,               /* can you see colours? the volume key's top or bottom end */
  DICTATE_LESSON_COLOURS_AGAIN,
  DICTATE_LESSON_COLOURS_YES,           /* each colour named the first time it shows */
  DICTATE_LESSON_COLOURS_NO,            /* no colour names */
  DICTATE_LESSON_END,                   /* right after POWER_ONCE_DONE: the five controls once more, and "say lesson" */
  DICTATE_LESSON_SKIPPED,               /* "Lesson skipped. Say lesson to start it again." */
  DICTATE_LESSON_RESUME,                /* "Let's go on.": before a step's line, after a call, a card or a turn */
  DICTATE_LESSON_N_LINES,
} DictateLessonLine;
const char *dictate_offline_lesson_line (const char *language, DictateLessonLine line);

/* the whole of `said` asks for the newest sign-in code to be read ("read me the code"): read by Vibe itself, never
 * by the model (dictate-codes.h) */
gboolean    dictate_offline_code_asked (const char *language, const char *said);
typedef enum {
  DICTATE_CODE_READ,            /* %s the sender, %s when it came (14:05), %s and %s the digits: the warning first */
  DICTATE_CODE_NONE,
  DICTATE_CODE_LOCKED,
  DICTATE_CODE_IN_CALL,
  DICTATE_CODE_ALOUD_ONLY,      /* Speak the replies is off: a code is never written */
  DICTATE_CODE_READ_ANON,       /* Private mode on the speaker (Vision help off): no sender; %s when, %s %s digits */
  DICTATE_CODE_NO_ACCESS,       /* "What Vibe can use: Messages" off (also for a new text's "read it") */
  DICTATE_CODE_N_LINES,
} DictateCodeLine;
const char *dictate_offline_code_line (const char *language, DictateCodeLine line);

/* plan 2.4: the tool ("answer_call", "decline_call", "call_control") when the whole of `said` is a call's own command:
 * "answer", "decline" (maybe "…and text them I'm busy"), "hang up"; not a question ("should I decline?") nor a longer
 * turn (more than 4 words, before decline's text). NULL otherwise: the model's */
char       *dictate_offline_call_command (const char *language, const char *said);

/* for the tests: the tool `said` asks for and its arguments (JSON), or NULL when it is none of the commands. Some
 * commands are a tool name of their own: "read_messages" (get_messages, then each unread conversation's text) */
char       *dictate_offline_parse  (const char *language, const char *said, char **arguments);
/* for the tests: `said` lower case, without punctuation, numbers in words as digits */
char       *dictate_offline_normalize (const char *language, const char *said);

G_END_DECLS
