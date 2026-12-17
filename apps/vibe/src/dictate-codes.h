/* dictate-codes: sign-in codes in a message (an SMS, a notification) hidden from the model, for every user
 * (arch-a11y-r2 §B.1, a11y-r3 item 9): a code that reaches the model can be read aloud on request, put into a message
 * by a prompt-injected reply, or kept in the conversation on the server. A text with a code word in any of Vibe's
 * languages (code, código, код, PIN, OTP, verification…) has each group of 4 to 8 digits, or two of 3 ("123-456"),
 * replaced by "[a hidden 6-digit code: say read me the code to hear it]", which tells the model,
 * and the user when it is read out, how to hear it. More is hidden than must be (a phone number in such a text): never less. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* `text` with its codes hidden; a copy of it when it has none. NULL for NULL. A phone number's shape (after "+",
 * or more than 8 digits in groups) is never a code */
char *dictate_codes_hide (const char *text);
/* the same, with the code word in `text` or in `near` (the text just before it on a screen: "Your code", "123456") */
char *dictate_codes_hide_near (const char *text, const char *near);
/* the first code in `text`, its digits only ("123456" of "123-456"); NULL when it has none */
char *dictate_codes_find (const char *text);

G_END_DECLS
