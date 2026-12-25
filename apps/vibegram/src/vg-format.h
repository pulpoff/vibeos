/* vg-format: the words and numbers VibeGram shows: a chat row's time and preview, a service message's line, a user's
 * last seen, a file's size, a voice note's duration. */
#pragma once

#include "vg-store.h"

G_BEGIN_DECLS

/* a chat row's time: the clock today, the weekday this week, the date before */
char *vg_format_list_time   (gint64 unix_time);
/* a message's clock time */
char *vg_format_clock       (gint64 unix_time);
/* a day's separator, as Telegram's: "December 23" within a year, "December 23, 2025" past one */
char *vg_format_day         (gint64 unix_time);
/* what a message is, in a few words, for a preview: its text, or "Photo", "Voice message", a sticker's emoji... */
char *vg_format_preview     (VgStore *store, VgMessage *message);
/* a service message's line: "Anna joined the group" */
char *vg_format_service     (VgStore *store, VgMessage *message);
/* the line under a chat's title: "online", "last seen …", "12 members", "typing…" */
char *vg_format_chat_status (VgStore *store, VgChat *chat);
/* a user's line: "online", "last seen …", "bot"; "" for the user's own */
char *vg_format_user_status (VgStore *store, const VgUserData *user);
/* "typing…", "Anna is typing…" for a chat action, or NULL */
char *vg_format_action      (VgStore *store, VgChat *chat);
char *vg_format_size        (gint64 bytes);
/* a user's phone number as TDLib gives it ("442079460000") as Telegram shows it: "+44 20 7946 0000" */
char *vg_format_phone       (const char *digits);
char *vg_format_duration    (int seconds);
/* a badge's number: up to 999, then "999+" */
char *vg_format_count       (int count);
/* the letters of an avatar with no picture: the first of the first two words */
char *vg_format_initials    (const char *title);
/* how many emoji `text` is, when it is emoji alone (with spaces and line breaks between them), as Telegram's
 * Emoji.parseEmojis counts them for its big emoji: 0 when there is any other character */
guint vg_format_emoji_count (const char *text);

G_END_DECLS
