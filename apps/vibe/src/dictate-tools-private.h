/* dictate-tools-private.h: between dictate-tools.c (the table, the running of a call, the proposed actions) and
 * dictate-tools-phone.c (what each tool reads or does on the phone). */
#pragma once

#include "dictate-actions.h"
#include "dictate-tools.h"

#include <json-glib/json-glib.h>

G_BEGIN_DECLS

typedef struct _ToolRun ToolRun;

/* the switch of the tools that use Android apps (dictate-android.h) */
#define ANDROID_AREA "access-android"

/* a tool: its result for the model, a JSON object (NULL with `error`, whose message the model is given) */
typedef JsonNode *(*ToolFunc) (JsonObject *args, ToolRun *run, GError **error);

typedef struct {
  const char *name;
  const char *area;             /* its "What Agent can use" switch (an access-* key); NULL: always there */
  const char *status;           /* the line while it runs, untranslated (N_) */
  const char *description;      /* for the model */
  const char *parameters;       /* a JSON schema, for the model */
  ToolFunc func;
  DictateTier tier;             /* its risk tier (dictate-actions.h) */
  const char *did;              /* what it did, for the action log's reader: "set an alarm" */
  gboolean others;              /* its result can hold what others wrote (a message, a note, an event's title) */
} DictateTool;

const DictateTool *dictate_tools_table (guint *n);

/* a run's: */
gboolean      tool_run_area_on   (ToolRun *run, const char *area);
/* DICTATE_TEST_DRY_RUN: what reaches outside (an app opened, a message, a call) is only logged */
gboolean      tool_run_dry       (ToolRun *run);
/* the model looks at pictures: one of what the tool saw may go with its result (taken) */
gboolean      tool_run_wants_picture (ToolRun *run);
void          tool_run_set_picture   (ToolRun *run, char *picture);
/* private mode with the answer on the speaker: no message or notification texts (DictateToolContext) */
gboolean      tool_run_private   (ToolRun *run);
GCancellable *tool_run_cancellable (ToolRun *run);
/* the user's language ("en"), as the turn's (DictateToolContext) */
const char   *tool_run_language  (ToolRun *run);
/* hands a proposal to the window (once the model's turn may still use it) */
void          tool_run_propose   (ToolRun *run, DictateAction *action);
/* hands the window what it shows besides the reply (DictateToolContext.show): "facts" (a label and its value),
 * "person" (a contact's name), "suggestions" (labels to tap), "choices" (label and detail, pairs), "written" (lines
 * shown, not spoken). The user's own data: on the screen only, never to the model through these */
void          tool_run_show      (ToolRun *run, const char *kind, const char *const *rows);
void          tool_run_fact      (ToolRun *run, const char *label, const char *value);
/* for the action log: what undoing this needs (a JSON object, taken), somewhere else something went besides the
 * model's server ("the town's rough position, to Open-Meteo"), and the entry it undid */
void          tool_run_set_undo  (ToolRun *run, JsonNode *undo);
void          tool_run_add_sent  (ToolRun *run, const char *where);
void          tool_run_set_undid (ToolRun *run, gint64 id);
/* it ran, and nothing changed (a switch already as asked): nothing for undo */
void          tool_run_set_unchanged (ToolRun *run);

/* what a proposal does when the user taps its button, on a thread of its own */
typedef gboolean (*DictateActionFunc) (const char *destination, const char *text, GError **error);

/* kind: for the log, with nothing personal ("send a message"); title, lines, button: the card's; done: the card's
 * word once it ran ("Sent"); about: for the model ("the message to Anna"); destination and text: what func gets */
DictateAction *dictate_action_new (const char *kind, const char *title, const char *const *lines,
                                   const char *button, const char *done, const char *about,
                                   DictateActionFunc func, const char *destination, const char *text);
/* what a step does when the user taps its button (dictate_action_can_stop ()), on a thread of its own: it may wait,
 * until `cancellable` is cancelled (its card's Cancel: then it fails with G_IO_ERROR_CANCELLED and leaves nothing
 * running). *next: the card that comes after it, NULL for none */
typedef gboolean (*DictateActionStep) (gpointer data, GCancellable *cancellable, DictateAction **next,
                                       GError **error);
/* what the user typed on a step's card while it runs, for the step (on the main thread, while the step's thread
 * runs: the step's data takes it under a lock of its own); FALSE with why when it is not what the step takes */
typedef gboolean (*DictateActionInput) (gpointer data, const char *text, GError **error);

/* a step's card: as dictate_action_new (), with `data` for the step (freed with `destroy` when the card is) and no
 * lines: its fields say what it does */
DictateAction *dictate_action_new_step (const char *kind, const char *title, const char *button, const char *done,
                                        const char *about, DictateActionStep step, gpointer data,
                                        GDestroyNotify destroy);
/* its line while it runs ("Installing…") */
void           dictate_action_set_running (DictateAction *self, const char *running);
/* a field to type in on the card while it runs: `label` over it, `hint` in it, `button` to send it with, and `input`
 * given what is sent */
void           dictate_action_set_input   (DictateAction *self, const char *label, const char *hint,
                                           const char *button, DictateActionInput input);

/* for the action log, once the user has decided: the tool that proposed it, and where its doing sends something
 * ("the message, by SMS to its recipient"; NULL: it stays on the phone) */
void           dictate_action_set_log (DictateAction *action, const char *tool, const char *sent);

/* a card's row, as the window lays it out (dictate_action_get_fields ()): its label translated */
void      dictate_action_add_field       (DictateAction *self, const char *label, const char *value);
/* the card deletes, or what it does cannot be undone */
void      dictate_action_set_destructive (DictateAction *self);
/* only its button runs it (dictate_action_get_tap_only ()) */
void      dictate_action_set_tap_only    (DictateAction *self);
/* once it has run, the conversation carries on (dictate_action_carry_on ()): `then`, for the model, is what to do
 * when it was done ("Then propose its build"); NULL or "" for nothing more than saying so */
void      dictate_action_set_carry_on    (DictateAction *self, const char *then);
/* its kind, for the logs: "create an app project" */
const char *dictate_action_kind          (DictateAction *self);

/* an app started by its desktop id, through the shell as the launcher does; `run` NULL outside a tool's call */
gboolean  tool_launch_app         (const char *id, ToolRun *run, GError **error);

/* the phone's own tools (dictate-tools-device.c): the flashlight, the quick settings' switches, the volumes, the
 * brightness, the text size, a page of Settings, what plays, where the phone is, the user's files */
JsonNode *tool_set_flashlight     (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_set_vision_help    (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_set_phone_switch   (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_get_phone_switches (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_set_volume         (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_set_brightness     (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_set_text_size      (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_open_settings_page (JsonObject *args, ToolRun *run, GError **error);
/* the pages open_settings_page opens, by the names the model gives (its allow-list), NULL-terminated */
const char *const *tool_settings_pages (void);
JsonNode *tool_media_control      (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_get_location       (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_find_files         (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_open_file          (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_read_file          (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_propose_write_file (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_web_search         (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_get_place_hours    (JsonObject *args, ToolRun *run, GError **error);
/* Navi's place search (our own Photon): the features found for `query`, at most `limit`, owned by `parser`, none in
 * Russia (Navi covers none there); NULL for none, and `reached` FALSE when the search could not be asked */
JsonArray *tool_place_search      (JsonParser *parser, const char *query, const char *language, guint limit,
                                   ToolRun *run, gboolean *reached);
/* the undo of one of them ("device" in `undo`): FALSE when it is not theirs; else `done` says what is so again, or
 * `error` why not */
gboolean  tool_device_undo        (JsonObject *undo, ToolRun *run, char **done, GError **error);

/* Vibe Dev mode's tools (dictate-tools-dev.c), through vibeos-devd on the session bus: the user's app projects, their
 * jobs and logs read at once; a new project, a build, a run, a package and an install proposed on cards, and a coding
 * agent's task, install and sign-in */
JsonNode *tool_dev_list_projects  (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_project_info   (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_job_status     (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_job_log        (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_propose_create (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_propose_build  (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_propose_run    (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_propose_package (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_propose_install (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_propose_session (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_session_status (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_propose_agent_install (JsonObject *args, ToolRun *run, GError **error);
JsonNode *tool_dev_propose_agent_sign_in (JsonObject *args, ToolRun *run, GError **error);

/* `name` has its own risk class (dictate_tools_risk ()), for the tests */
gboolean       dictate_tools_risk_known (const char *name);

/* the tools' table entry called `name`, or NULL */
const DictateTool *dictate_tools_find (const char *name);
/* 112, 911…: the Phone app's emergency numbers (dictate-tools-phone.c) */
gboolean dictate_tools_is_emergency (const char *number);

/* arguments */
const char *tool_arg_string  (JsonObject *args, const char *name);
gint64      tool_arg_int     (JsonObject *args, const char *name, gint64 fallback);
double      tool_arg_double  (JsonObject *args, const char *name, double fallback);
gboolean    tool_arg_bool    (JsonObject *args, const char *name, gboolean fallback);

/* the model's error for a tool: a GError in G_IO_ERROR with `message` */
void        tool_error       (GError **error, const char *format, ...) G_GNUC_PRINTF (2, 3);
/* the same for a request that did not fit, so nothing was tried: the action log says "refused: `why`" (a fixed
 * reason, never the request's words), not "failed", which stays for what was tried and did not work */
void        tool_refuse      (ToolRun *run, const char *why, GError **error, const char *format, ...)
                             G_GNUC_PRINTF (4, 5);

/* "today at 14:32", "yesterday at 9:05", "on Monday at 8:10", "on 12 November at 8:10", and within 12 hours of now
 * how far off: "today at 09:50 (25 minutes ago)", "today at 15:30 (in 5 hours)" (English: the model says it in the
 * user's language); `ms` Unix ms */
char       *tool_when        (gint64 ms, gboolean with_time);

G_END_DECLS
