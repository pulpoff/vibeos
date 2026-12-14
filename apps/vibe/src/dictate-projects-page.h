/* dictate-projects-page: "Projects", from Vibe's ⋮ menu while Vibe Dev mode is on: the apps being made, each with the
 * step it is at, and one page for each with the steps of making an app and what can be done next.
 *
 * The apps are devd's (vibeos.Devd1.Projects); how far each has come is read from its jobs and its coding-agent
 * sessions (Builds.ListJobs, Sessions.ListSessions), nothing is kept here. The steps are always the same five:
 * Create, Write (a coding agent writes the code), Build, Try (it runs) and Publish (the store). A project page is
 * the same strip, with the next thing to do under it. What is to be asked of Vibe (a new app, a change, a coding
 * agent) is handed back to the conversation as a sentence the user could have typed. */
#pragma once

#include <gtk/gtk.h>
#include <vibeos.h>

G_BEGIN_DECLS

typedef struct {
  /* back to the conversation with `text` typed into it, as the user's own words */
  void (*say) (const char *text, gpointer data);
  /* back to the conversation with the card that asks the coding agent to do `task` on `project` (an app id), made
   * without the chat model: what the user wrote is the task, word for word */
  void (*ask) (const char *project, const char *task, gpointer data);
  gpointer data;
} DictateProjectsHooks;

/* the list of projects, for a VibeosPageStack; `hooks` is copied */
GtkWidget *dictate_projects_page_new (GtkWidget *window, VibeosPageStack *pages, const DictateProjectsHooks *hooks);

/* the steps' words, for the strip over the conversation (dictate-steps.h) and tests: the state of step `step` (0-4)
 * from what is known of a project; the order is Create, Write, Build, Try, Publish */
typedef enum {
  DICTATE_STEP_TODO,
  DICTATE_STEP_ACTIVE,
  DICTATE_STEP_DONE,
  DICTATE_STEP_FAILED,
} DictateStepState;

#define DICTATE_N_STEPS 5

typedef struct {
  gboolean session_known;               /* a coding agent was asked for this project */
  const char *session_state;            /* its state: running, succeeded, failed, cancelled; NULL for none */
  const char *build_state;              /* the newest build job's: running, succeeded, failed, cancelled; NULL for none */
  const char *run_state;                /* the newest run job's */
  gboolean built;                       /* devd says there is a build */
  gboolean published;                   /* a submission was made (not known to devd yet: FALSE) */
} DictateProjectFacts;

void        dictate_project_steps  (const DictateProjectFacts *facts, DictateStepState steps[DICTATE_N_STEPS]);
const char *dictate_step_name      (guint step);
/* the icon of a state */
const char *dictate_step_glyph     (DictateStepState state);
/* one line for the whole: "Writing the code", "Ready to build", ... */
char       *dictate_project_status (const DictateProjectFacts *facts);

G_END_DECLS
