/* dictate-settings: Vibe's Settings, from "Settings" in the conversation's menu, over the conversation.
 *
 * The first page is short, with no group headers: Vision help (dictate-vision.h), where libvibeos has it; the
 * language (a page of its own, dictate-language-page.h); speaking the replies; announcing calls; a double press of the
 * power button opening Vibe (the shell's vibeos.Shell power-double-press-app, where it is installed); then a row for
 * each sub-page, with a line saying how it is set now:
 * - Voice and sounds (dictate-speech-page.h): speech rate, voice, answers, listening again, sounds and vibration;
 * - Privacy: private mode, quiet hours and calls in them, sending after 3 seconds (outward-confirm), where what Vibe
 *   reads goes, and Voice match (dictate-voicematch-page.h) where it can be had;
 * - What Vibe can use: a switch each for the areas it has tools for (dictate-access.h);
 * - Memory and conversation: the notes about the user, and clearing the conversation;
 * - Making apps (dictate-dev-page.h): Vibe Dev mode, the coding agent and the projects;
 * - About Vibe: About, and the debug log (dictate-debuglog-page.h).
 * Every page follows its keys while it is open; the first page's lines are made again each time it shows. */
#pragma once

#include "dictate-talk.h"
#include "dictate-tools.h"

#include <gtk/gtk.h>
#include <vibeos.h>

G_BEGIN_DECLS

typedef struct {
  GSettings *settings;          /* vibeos.Dictate */
  DictateTalk *talk;
  /* the window's: the language listened in now; Vibe to use `language` from now on (the window downloads what it
   * lacks first, if the user wants it); Back */
  const char *(*language) (gpointer data);
  void (*set_language) (const char *language, gpointer data);
  void (*back) (gpointer data);
  /* what was downloaded for `language` has been removed (NULL: nothing to do) */
  void (*removed) (const char *language, gpointer data);
  /* the window's pages, for the pages this one opens */
  VibeosPageStack *pages;
  /* the conversation: whether there is one, and clearing it (asked first) */
  gboolean (*has_conversation) (gpointer data);
  void (*clear_conversation) (gpointer data);
  /* About Vibe */
  void (*about) (gpointer data);
  /* back to the conversation with a card on it: a coding agent's install or sign-in, from its page */
  void (*show_card) (DictateAction *action, gpointer data);
  /* the Projects pages (NULL: none) */
  void (*open_projects) (gpointer data);
  /* Vibe says `text` once, aloud, in `language` (a code: "de"), even where its replies are only written: what a
   * change made in Settings means for a user of Vision help, who may not see it (normal-r1 P1-6, P1-7). NULL: nothing
   * is said */
  void (*say) (const char *language, const char *text, gpointer data);
  /* Vibe's first-run introduction again, from Settings › About Vibe › Introduction (normal-r1 P2-27). NULL: the row
   * does nothing */
  void (*introduction) (gpointer data);
  gpointer data;
} DictateSettingsHooks;

/* the page, for a VibeosPageStack; `hooks` is copied */
GtkWidget *dictate_settings_page_new     (GtkWidget *window, const DictateSettingsHooks *hooks);
/* its rows again, and the Language page's if it is open, after the language or what is on the phone changed */
void       dictate_settings_page_refresh (GtkWidget *page);

G_END_DECLS
