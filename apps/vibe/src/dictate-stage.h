/* DictateStage: Vibe's conversation, one surface for every task.
 *
 * The exchange going on fills the screen: what the user said in a bubble at the top right, the orb (dictate-orb.h)
 * or a card in the middle, then who speaks ("Vibe says"), the reply's first sentence large and the rest under it,
 * the replies' buttons, and at the bottom a line of what can be done now ("Tap anywhere and speak"). Earlier
 * exchanges are above it, in the same style: scrolled up, they come back, the newest at the bottom. Above all of it
 * is the app's own bar: "Vibe" and Settings.
 *
 * Under it all, in Vibe's conversation (dictate_stage_set_typing ()), a field to type to Vibe in ("Type to Vibe"), and
 * a send button while it has text.
 *
 * The window says what is shown; the stage only lays it out. A tap anywhere on it but its buttons and fields is
 * "tapped" (a long press is not: normal-r1 P2-10), the ⋮ in the header "menu" (the window shows what it holds:
 * Settings, About); what is sent from the field (its button, or Enter) is "typed", and a touch on the field
 * "field-pressed".
 *
 * The buttons under the text sit side by side while each label fits its share of the row whole; else they are one
 * over the other, the row's whole width, and a label still too long wraps to a second line (normal-r1 P2-9). */
#pragma once

#include "dictate-engine.h"
#include "dictate-orb.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef enum {
  DICTATE_STAGE_BUTTON,          /* on the surface's raised tone */
  DICTATE_STAGE_BUTTON_PRIMARY,  /* the one that does it: Send, Answer, That's good */
  DICTATE_STAGE_BUTTON_TONAL,    /* the secondary container's: Turn on */
  DICTATE_STAGE_BUTTON_DANGER,   /* the error container's: Decline */
} DictateStageButtonKind;

#define DICTATE_TYPE_STAGE (dictate_stage_get_type ())
G_DECLARE_FINAL_TYPE (DictateStage, dictate_stage, DICTATE, STAGE, GtkWidget)

GtkWidget  *dictate_stage_new            (DictateEngine *engine);

/* the bar: "Vibe" and Settings, or a widget in either place instead (NULL: the usual one again); a call's label
 * ("Incoming call") in place of both, while the call rings (the orb, a caller's initials, is named "AK calling") */
void        dictate_stage_set_title      (DictateStage *self, const char *title);
void        dictate_stage_set_header_start (DictateStage *self, GtkWidget *widget);
void        dictate_stage_set_header_end (DictateStage *self, GtkWidget *widget);
void        dictate_stage_set_call_label (DictateStage *self, const char *label);
/* a widget under the bar that does not scroll with the exchange (the call going on); NULL for none */
void        dictate_stage_set_banner     (DictateStage *self, GtkWidget *widget);
/* a line of what is missing ("No microphone") at the top of the banner, over the call's if there is one; NULL for none */
void        dictate_stage_set_notice     (DictateStage *self, const char *notice);

/* the exchange going on */
void        dictate_stage_set_said       (DictateStage *self, const char *said);
DictateOrb *dictate_stage_get_orb        (DictateStage *self);
/* a card in the middle in place of the orb; NULL for the orb again */
void        dictate_stage_set_middle     (DictateStage *self, GtkWidget *widget);
/* the text over the middle instead of under it (a question with its choices under it) */
void        dictate_stage_set_text_first (DictateStage *self, gboolean first);
void        dictate_stage_set_who        (DictateStage *self, const char *who, gboolean error);
void        dictate_stage_set_text       (DictateStage *self, const char *headline, const char *sub);
/* what is being heard: the finished words, and the ones still being made out, fainter */
void        dictate_stage_set_heard      (DictateStage *self, const char *finished, const char *partial);
/* a reply: its first sentence large, the rest under it */
void        dictate_stage_set_reply      (DictateStage *self, const char *reply);
/* the reply shown, whole, said once by a screen reader ("Vibe: …"): for the window to call as a reply that is only
 * written ends, not for each piece as it streams in (normal-r1 P2-13) */
void        dictate_stage_announce_reply (DictateStage *self);
/* lines written and not spoken, under the text (private mode's names and messages); NULL for none */
void        dictate_stage_set_written    (DictateStage *self, const char *const *lines);
void        dictate_stage_clear_buttons  (DictateStage *self);
/* a button in the row under the text: emits "clicked" (VibeosPressable's) */
GtkWidget  *dictate_stage_add_button     (DictateStage *self, const char *label, DictateStageButtonKind kind);
/* a button as the stage's are, for a place of its own (a card's field's row), not added to the stage */
GtkWidget  *dictate_stage_button_new     (DictateStage *self, const char *label, DictateStageButtonKind kind);
/* the buttons taken off the stage as they are (their signals, state and weak pointers kept), to be put back with
 * dictate_stage_put_buttons () after a reset: a card carried on into the next exchange */
GPtrArray  *dictate_stage_steal_buttons  (DictateStage *self);
void        dictate_stage_put_buttons    (DictateStage *self, GPtrArray *buttons);
/* the call's two: taller, a size larger */
void        dictate_stage_set_large_buttons (DictateStage *self, gboolean large);
/* Vision help: the buttons stacked as the volume rocker (the first added on top), until the next clear */
void        dictate_stage_set_buttons_stacked (DictateStage *self, gboolean stacked);
/* Vision help: `button` shows its word with its key, and what to do under it */
void        dictate_stage_button_set_key (DictateStage *self, GtkWidget *button, const char *word, const char *line2);
/* a bar under the text, filled to `fraction` (a countdown, a download); below 0 for none */
void        dictate_stage_set_progress   (DictateStage *self, double fraction);
void        dictate_stage_set_hint       (DictateStage *self, const char *hint);
/* all of the above as on a new screen: no bubble, the orb at rest, no text, buttons or hint */
void        dictate_stage_reset          (DictateStage *self);

/* the field to type in, under the conversation: Vibe's conversation has it, the introduction's stage and the voice
 * sample's do not (none, the default) */
void        dictate_stage_set_typing     (DictateStage *self, gboolean typing);
/* the widest the conversation and its field are, in px: on a wider window they keep to a column in the middle, while
 * the header runs the whole width; 0 for the whole width */
void        dictate_stage_set_column     (DictateStage *self, int maximum);
/* the keyboard down: the field to type in loses the focus, when it has it */
void        dictate_stage_release_field  (DictateStage *self);

/* split as dictate_stage_set_reply does: the first sentence, and the rest ("" for none) */
void        dictate_stage_split_reply    (const char *reply, char **headline, char **rest);

/* the earlier exchanges, above: `note` is what became of it ("Not carried out", "Sent"), or NULL */
void        dictate_stage_add_past       (DictateStage *self, const char *said, const char *reply, const char *note);
void        dictate_stage_clear_past     (DictateStage *self);
gboolean    dictate_stage_has_past       (DictateStage *self);

/* the dots of a series of steps, for the bar (the introduction, a recording): the step now wide, the ones done in the
 * primary colour */
GtkWidget  *dictate_dots_new             (guint n);
void        dictate_dots_set             (GtkWidget *dots, guint current);

/* the header slides up out of the way (full screen) or back down */
void        dictate_stage_set_header_shown (DictateStage *self, gboolean shown);

/* Signals: "tapped" (), "menu" (GtkWidget *anchor), "fullscreen" () (the button beside the ⋮), "typed" (const char
 * *text, stripped and not empty), "field-pressed" () */

/* Vision help's colour band under the bar and its frame round the conversation (vibe-band.h: `colour` a
 * VibeBandColour); hidden with `shown` FALSE */
void dictate_stage_set_band (DictateStage *self, gboolean shown, int colour, const char *icon, const char *word,
                             const char *line2, gboolean dashed);

G_END_DECLS
