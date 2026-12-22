/* vg-frames: the speed test (vg-frames.c). A list scrolled at a steady speed on the frame clock, and the frames
 * it took: how far apart they were shown, how many were late, and the longest the main thread was busy. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef void (*VgFramesDone) (gpointer data);

/* scrolls `scroller` (a SpongyScrollView) for `seconds` at `speed` dp a second, down (`speed` > 0) or up, turning
 * at the ends; prints the statistics as `label` and calls `done` */
void vg_frames_scroll (GtkWidget *scroller, const char *label, double speed, double seconds, VgFramesDone done,
                       gpointer data);

/* what a frame did, counted for the test's report while one runs: a bubble bound to a message; a picture drawn (the
 * first time it is, the renderer uploads it to the GPU) */
void vg_frames_note_bind    (gpointer message);
void vg_frames_note_picture (GdkTexture *texture);

/* the time a part of the rows' work took, from `since` (g_get_monotonic_time) to now, counted while a test runs */
typedef enum {
  VG_FRAMES_BIND,      /* bubbles bound */
  VG_FRAMES_MEASURE,   /* bubbles measured (their text laid out) */
  VG_FRAMES_SNAPSHOT,  /* bubbles drawn into render nodes */
  VG_FRAMES_INSERT,    /* rows put in the list's model (and what the list does then) */
  VG_FRAMES_N_COSTS
} VgFramesCost;

void vg_frames_cost (VgFramesCost cost, gint64 since);

/* the GPU's time for `window`'s frame as it is now: its render nodes drawn by the window's renderer into a texture
 * `runs` times one after the other (three times so), less the same for an empty frame, over the frames: the GPU's own
 * time as the kernel counts it, else the clock's (with the reading back, which varies); and so again without each part
 * of the bubbles (VgDrawFlags), and with pictures as texture-scale nodes, each drawn on screen first, each twice (in
 * order, then back, as the GPU's clock drifts); printed as a "vibegram-gpu:" line, then `done` called */
void vg_frames_bench (GtkWidget *window, int runs, VgFramesDone done, gpointer data);

G_END_DECLS
