/* dictate-release: a speech model's memory given back to the system once the model is unloaded.
 *
 * The phone has room for about one speech model at a time beside everything else (Android's apps among it), so a
 * model swapped for another (another language's recogniser, another voice) must leave nothing behind. Freed, its
 * memory used to stay in the process: glibc raises its mmap threshold each time it unmaps a large block, so the next
 * model's large blocks came from the heap, which is only given back from its top. Measured on the Galaxy S10e, one
 * engine hearing Hebrew, English, Ukrainian, then English again: 565 MB at the end where English alone takes
 * 275 MB. With the threshold held at its default (128 KiB: every large block mmapped, and unmapped when freed) and
 * the heap trimmed after each unload: 288 MB. Inside the library only (dictate-engine.c, dictate-voice.c). */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* before a model is loaded: large blocks mmapped from now on, in the whole process (set once) */
void dictate_release_prepare (void);
/* after a model was freed: the free memory the heap holds given back to the system; `what` is for the log */
void dictate_release_memory  (const char *what);

G_END_DECLS
