/* dictate-tools: what Agent can do on the phone, as tools for the model (dictate-talk.c): their definitions for a
 * request, and the running of a call.
 *
 * Each tool belongs to one of the areas of "What Agent can use" (dictate-access.h), or to none (the time and the
 * battery): a tool whose area is off is not offered, and refused if it is called anyway. Tools return only the few
 * fields an answer needs. Their results go to the model on VibeOS's own server and nowhere else.
 *
 * Three kinds:
 *  - reading: contacts, the calendar, alarms, calls, messages, apps, file names, the location, the phone's state;
 *  - doing what can be undone at once on the phone: an alarm or a timer, an app opened, a setting changed;
 *  - doing what reaches other people or cannot be undone (a message, a call, an event, a deletion): the tool only
 *    proposes it, as a DictateAction the user sees on the screen with what exactly will happen, and it runs only
 *    when the user taps its button (dictate_action_run ()). The model's word alone never does it.
 *
 * Vibe Dev mode's tools (dictate-tools-dev.c) are a gate of the areas' kind (DICTATE_DEV_MODE, dictate-access.h): they
 * read the user's app projects through vibeos-devd at once, and propose creating, building, running, packaging and
 * installing one, and asking a coding agent to work on one, each run by its button alone
 * (dictate_action_get_tap_only ()). Installing a coding agent and signing in to it are cards that hand on to the next
 * (the sign-in page to open, then the code it gives typed in while Vibe waits): a step's tap may wait, take what the
 * user types while it does, and give the card that comes after it (dictate_action_take_next ()). Those cards carry
 * the conversation on (dictate_action_carry_on ()): once one has run and no card comes after it, the model is told
 * how it went at once, and says so and proposes the next, without waiting for the user to speak.
 *
 * Calls run on the brain's thread (dictate-talk.c); a proposal is handed to `propose`, which takes it to the main
 * thread. With DICTATE_TEST_DRY_RUN set, an action says in the log that it would run, without its content, and does
 * nothing. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

typedef struct _DictateAction DictateAction;

/* the card for what the coding agent `profile` (one of devd's ListProfiles, a{sv}) still needs: its install, with its
 * sign-in after it, or its sign-in; NULL with error when it needs nothing or cannot be set up from Vibe. The same
 * cards the model's proposals make (dictate-tools-dev.c) */
DictateAction *dictate_dev_agent_card (GVariant *profile, GError **error);

typedef struct {
  guint32 areas;                /* bit i: dictate_access_list ()[i] is on */
  const char *language;         /* the user's, for names of days and the like */
  void (*propose) (DictateAction *action, gpointer data);       /* takes a reference */
  gpointer data;
  gboolean private_speaker;     /* private mode, the answer on the speaker: no texts of messages or notifications */
  gboolean locked;              /* the phone is locked (Agent asked by holding the power key): reading tools only */
  guint countdown;              /* the seconds an outward action proposed counts down (dictate_action_set_countdown ()),
                                 * 0: it waits for the user */
  /* what the window shows besides the reply, from the tool's thread: "facts", "person", "suggestions", "choices",
   * "written" (DictateTalk's signals of those names); NULL: nothing is shown */
  void (*show) (const char *kind, const char *const *rows, gpointer data);
  /* where a tool puts a picture of what it saw (a JPEG in base64, to be freed), for a model that looks at pictures;
   * NULL: this one takes none */
  char **picture;
  /* the turn's: cancelled, the run is stopped and dictate_tools_run () returns at once, not at its deadline (a
   * window's going joins the thread that waits for it: S10e 12-23); NULL: only the deadline ends the wait */
  GCancellable *cancellable;
} DictateToolContext;

/* how far a tool reaches (dictate-actions.h): DICTATE_TIER_READ for one there is not */
int          dictate_tools_tier        (const char *name);

/* the areas that are on, as DictateToolContext.areas, from Agent's settings */
guint32      dictate_tools_areas       (GSettings *settings);
/* whether `area` (an access-* key) has tools */
gboolean     dictate_tools_area_has_tools (const char *area);
/* Vision help's colour code (a11y-r3 item 13): what a tool is about, calls, messages, or time (alarms, timers, the
 * calendar); NONE for the rest */
typedef enum {
  DICTATE_SUBJECT_NONE,
  DICTATE_SUBJECT_CALLS,
  DICTATE_SUBJECT_MESSAGES,
  DICTATE_SUBJECT_TIME,
} DictateSubject;
DictateSubject dictate_tools_subject (const char *name);
/* Vision help: the media volume (Vibe's voice) back to 20 % if it is lower or muted (a11y-r5 #2); blocks a moment */
void         dictate_tools_volume_floor (void);
/* the tools of the areas in `areas`, as an OpenAI "tools" JSON array; NULL when there are none. `locked`: only the
 * ones that read (tier 0), for a locked phone */
char        *dictate_tools_definitions (guint32 areas, gboolean locked);
/* the line shown while `name` runs, such as "Checking your calendar…" (translated); NULL for no such tool */
const char  *dictate_tools_status      (const char *name);
/* runs `name` with `arguments` (JSON), at most `timeout_ms`: its result for the model, as JSON (an error is
 * {"error": "…"}), never NULL */
char        *dictate_tools_run         (const char *name, const char *arguments, const DictateToolContext *ctx,
                                        guint timeout_ms);

/* a11y-r3 item 11: the Phone app logged the call that began at `created_ms` (Unix ms; its log row's date) as missed:
 * it rang out, neither answered nor declined. With `created_ms` 0, the newest incoming call since `since_ms` */
gboolean     dictate_tools_call_missed (gint64 created_ms, gint64 since_ms);

/* "read me the code" (dictate-codes.h): the newest sign-in code in an SMS received since `since_ms` (Unix ms), its
 * digits only, its sender's name or number in `from` and when it came in `received_ms`; NULL when there is none.
 * Never for the model */
char        *dictate_tools_newest_code (gint64 since_ms, char **from, gint64 *received_ms);
/* a11y-r3 item 10: the newest received, unread text after the message `after_id` (bugle_db's _id), its sender's name
 * or number in `from` and its whole text in `text` (codes not hidden: never for the model); 0 when there is none.
 * With `after_id` 0: the newest message's id, read or not, where counting starts */
gint64       dictate_tools_newest_incoming (gint64 after_id, char **from, char **text);
/* the contact's name for `number`, NULL when it is no one's (the address books, synchronously: not on the main
 * thread; the caller checks "Vibe can use: Contacts") */
char        *dictate_tools_contact_name (const char *number);
/* the message `id`'s text, its sender in `from`; NULL when it is gone */
char        *dictate_tools_message_text (gint64 id, char **from);

/* the risk class of a tool, for Voice Match (the voice-match-everyday, -personal and -actions settings) */
typedef enum {
  DICTATE_RISK_EVERYDAY,        /* the time, the weather, alarms, timers, the phone's state */
  DICTATE_RISK_PERSONAL,        /* reading messages, calls, the calendar, contacts, files, where the phone is */
  DICTATE_RISK_ACTIONS,         /* calling, sending, adding, deleting, changing settings */
} DictateRisk;

/* `name`'s class; a tool not known is an action */
DictateRisk  dictate_tools_risk        (const char *name);

/* --- a proposed action */

DictateAction       *dictate_action_ref         (DictateAction *self);
void                 dictate_action_unref       (DictateAction *self);
/* "Send a message"; then what exactly will happen, a line each ("To Anna, mobile", the text…); the button's word */
const char          *dictate_action_get_title   (DictateAction *self);
const char *const   *dictate_action_get_lines   (DictateAction *self);
const char          *dictate_action_get_button  (DictateAction *self);
/* the card's fields, label and value ("Message to", "Kim Novak"; "Text", "“…”"), translated, ended by a NULL label;
 * NULL when it has none (its title and lines then) */
typedef struct {
  const char *label;
  const char *value;
} DictateActionField;
const DictateActionField *dictate_action_get_fields (DictateAction *self);
/* it deletes, or cannot be undone: its button says so */
gboolean             dictate_action_get_destructive (DictateAction *self);
/* only its button runs it (Vibe Dev mode's build, run, install…: they run code): no countdown, and "send" said to it
 * or a run other than by its button is refused, the card still waiting */
gboolean             dictate_action_get_tap_only (DictateAction *self);
/* it goes to someone, a message or a call; certain: to whom was not guessed (a number given, or the contact's own
 * name), only then may it count down */
gboolean             dictate_action_get_outward  (DictateAction *self);
gboolean             dictate_action_get_certain  (DictateAction *self);
void                 dictate_action_set_outward  (DictateAction *self, gboolean certain);
/* the seconds it counts down once Vibe has read it back, then runs by itself (outward-confirm 'countdown'); 0: it
 * waits for the user's tap or "send". Set by DictateTalk to DICTATE_ACTION_COUNTDOWN when outward-confirm is
 * 'countdown', the turn's voice passed its check and the phone is unlocked; it takes only on an outward action whose
 * recipient is certain and that is not destructive. The window shows the countdown and, at 0, runs it with
 * dictate_action_run_by (DICTATE_ACTION_BY_COUNTDOWN); any new speech or touch, the screen going off or the window
 * leaving the foreground stops it, and the card then waits */
#define DICTATE_ACTION_COUNTDOWN 3
guint                dictate_action_get_countdown (DictateAction *self);
void                 dictate_action_set_countdown (DictateAction *self, guint seconds);
/* nothing was decided about it yet */
gboolean             dictate_action_is_waiting   (DictateAction *self);
/* plan 2.1: what it does may be done on a locked phone (Vision help off); a card of no known tool may not */
gboolean             dictate_action_locked_ok    (DictateAction *self);
/* a11y-r3 item 6, Vision help's read-back, translated: what it does as said ("Text message to Kim Novak, mobile,
 * ending in 4 5 6 7. It says: I'm late."), and its keys ("Press volume up to send, or volume down to cancel."); NULL
 * where the card has none (its fields are read then) */
void                 dictate_action_set_spoken   (DictateAction *self, const char *spoken, const char *keys);
const char          *dictate_action_get_spoken   (DictateAction *self);
/* the tool that proposed it (its log's), NULL when not said */
const char          *dictate_action_get_tool     (DictateAction *self);
const char          *dictate_action_get_keys     (DictateAction *self);

/* how an action was run, for the action log and for what the model is told */
typedef enum {
  DICTATE_ACTION_BY_TAP,        /* its button */
  DICTATE_ACTION_BY_COUNTDOWN,  /* its countdown ended */
  DICTATE_ACTION_BY_VOICE,      /* the user said "send" */
} DictateActionBy;
/* the user tapped its button: it runs (once) */
void                 dictate_action_run         (DictateAction *self, GCancellable *cancellable,
                                                 GAsyncReadyCallback callback, gpointer data);
/* the same, run otherwise than by its button */
void                 dictate_action_run_by      (DictateAction *self, DictateActionBy by, GCancellable *cancellable,
                                                 GAsyncReadyCallback callback, gpointer data);
/* what was done, for the card ("Sent"), or FALSE with the error */
char                *dictate_action_run_finish  (DictateAction *self, GAsyncResult *result, GError **error);
/* a line for the model, at the next question, about what became of it ("The user confirmed: the message to Anna
 * was sent"); NULL while the user has not decided */
char                *dictate_action_outcome     (DictateAction *self);
/* the user cancelled it */
void                 dictate_action_cancel      (DictateAction *self);
/* it went from the screen without the user's tap or Cancel (`why`, for the model and the action log: "a newer card
 * replaced it", "the conversation was cleared"); only while nothing was decided about it */
void                 dictate_action_drop        (DictateAction *self, const char *why);
/* a line for the model about a card still on the screen, not tapped yet or running; NULL once it is decided */
char                *dictate_action_pending     (DictateAction *self);

/* a step (Vibe Dev mode's install and sign-in): its run may wait a long while (for a download, for the user to sign
 * in on a page), and the card's Cancel stops it then, through the cancellable given to dictate_action_run (); its
 * line while it runs ("Installing…"), NULL for none */
gboolean             dictate_action_can_stop    (DictateAction *self);
const char          *dictate_action_get_running (DictateAction *self);
/* from the step's own thread, as it goes: its line while it runs, changed ("Waiting for you to sign in…"). The one
 * watching it (the card, dictate_action_watch ()) is told on the main thread, while it still runs; NULL func stops
 * that */
typedef void (*DictateActionWatch) (DictateAction *action, gpointer data);
void                 dictate_action_set_progress (DictateAction *self, const char *running);
void                 dictate_action_watch        (DictateAction *self, DictateActionWatch func, gpointer data);
/* while it runs, the card takes what the user types (a sign-in code the page shows): the field's label, the hint in
 * it and its button's, NULL for none. dictate_action_send_input () hands it to the step, which may take more than
 * one (a code mistyped); FALSE with why when it is not one, or the card does not run. What is typed goes to the step
 * alone: it is not kept, logged, shown again or told to the model */
const char          *dictate_action_get_input_label  (DictateAction *self);
const char          *dictate_action_get_input_hint   (DictateAction *self);
const char          *dictate_action_get_input_button (DictateAction *self);
gboolean             dictate_action_is_running       (DictateAction *self);
gboolean             dictate_action_send_input       (DictateAction *self, const char *text, GError **error);
/* once it ran: the card that comes after it (the sign-in page after the sign-in started), to show as a proposal of
 * the same turn's (dictate_talk_propose_next ()); NULL for none. Given once */
DictateAction       *dictate_action_take_next   (DictateAction *self);
/* a card that carries the conversation on (a step of making an app), once it has run (done, or failed): whether the
 * model is to be asked at once, without the user's words; then what it is asked, how it went and what to do next
 * (dictate_talk_carry_on ()). Given once; FALSE and NULL for a card that waits for the user to speak, one not run
 * yet or cancelled, and once given */
gboolean             dictate_action_get_carries_on (DictateAction *self);
char                *dictate_action_carry_on    (DictateAction *self);

/* a11y-redesign-r7 F2, Vision help's spoken status: the calls missed since "what did I miss?" last looked (the last
 * day, the first time) and the texts come since then and not read, without moving what_did_i_miss's start; -1
 * for one that `calls` or `messages` (Vibe's access switches) keeps off, or that cannot be read. It blocks: run it
 * from a thread */
void                 dictate_tools_count_missed (gboolean calls, gboolean messages, int *missed_calls,
                                                 int *unread_messages);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (DictateAction, dictate_action_unref)

G_END_DECLS
