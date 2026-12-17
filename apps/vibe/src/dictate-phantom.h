/* dictate-phantom: F2 (U2), a reply that tells the user to tap a card when no card is there. Seen in the owner's
 * conversation: the model, its context full of its own "I've prepared a card, tap Install", writes one more with no
 * tool called. DictateTalk holds such a reply back while it streams, and asks the model once more (dictate-talk.c).
 *
 * The words are in the languages Vibe answers in, whole words; a card word next to a thing of the phone's own ("the
 * power button", "the SIM card", "кнопку питания") is no card of Vibe's (B1-1). */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* `text` speaks of a card to tap: `all`, a card or button and a tap both (a whole reply); else a card or button (the
 * first words worth holding back for: the tap words alone are too common in plain speech, "express", B1-2) */
gboolean dictate_phantom_speaks_of_card (const char *text, gboolean all);

G_END_DECLS
