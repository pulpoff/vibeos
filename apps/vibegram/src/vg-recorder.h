/* VgRecorder: a voice message or a round video recorded, as Telegram Android sends them (owner decision D9).
 *
 * A voice message is Opus in Ogg, mono at 48 kHz (TDLib's inputMessageVoiceNote, with its length in seconds and a
 * waveform of 100 five-bit samples, as MediaController.getWaveform2 makes it). A round video is H.264 at 384 x 384
 * with AAC sound in MP4 (inputMessageVideoNote, length 384), the square cut from the middle of the camera's picture,
 * the front camera's mirrored as its preview is.
 *
 * The microphone is taken as the calls take it (src/call/vg-call-media.c): PipeWire's own source in the sandbox, the
 * sound server's elsewhere, both channels on the S10e. The camera is the front one GStreamer's device monitor lists,
 * else the first. VIBEGRAM_RECORD_TEST=1 (the tests) records a tone and a test picture instead.
 *
 * "level" (double 0..1, the sound's peak) about 20 times a second while it records; "finished" () once the file is
 * complete after vg_recorder_stop (self, TRUE); "failed" (const char *why, translated) when it could not record. Its
 * log has the steps and GStreamer's errors, never a file's name. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef enum {
  VG_RECORD_VOICE,
  VG_RECORD_ROUND,
} VgRecordKind;

#define VG_RECORD_ROUND_SIZE 384
#define VG_RECORD_MAX_ROUND  60     /* a round video's longest, in seconds (Telegram's) */
#define VG_WAVEFORM_SAMPLES  100

#define VG_TYPE_RECORDER (vg_recorder_get_type ())
G_DECLARE_FINAL_TYPE (VgRecorder, vg_recorder, VG, RECORDER, GObject)

/* whether `kind` can be recorded here: a microphone and its encoder; for ROUND also a camera and an H.264 and an AAC
 * encoder */
gboolean      vg_recorder_can          (VgRecordKind kind);
/* a recorder writing into `dir` (made if it is not there) */
VgRecorder   *vg_recorder_new          (VgRecordKind kind, const char *dir);
gboolean      vg_recorder_start        (VgRecorder *self, GError **error);
/* stops it: kept, "finished" follows once the file is complete; not kept, the file goes and nothing follows */
void          vg_recorder_stop         (VgRecorder *self, gboolean keep);
VgRecordKind  vg_recorder_get_kind     (VgRecorder *self);
/* seconds recorded so far, or in all once stopped */
double        vg_recorder_get_seconds  (VgRecorder *self);
/* ROUND: the camera's picture, square, as it records (NULL before it starts) */
GdkPaintable *vg_recorder_get_preview  (VgRecorder *self);
/* once finished: the file, and a voice message's waveform (TDLib's bytes, 100 samples of 5 bits) */
const char   *vg_recorder_get_path     (VgRecorder *self);
GBytes       *vg_recorder_get_waveform (VgRecorder *self);

/* the 5-bit packing of `n` samples of 0..31 (TDLib's waveform, as vg-model.c reads it) */
GBytes       *vg_waveform_pack         (const guint8 *samples, guint n);
/* `n` levels (0..1, any number) as VG_WAVEFORM_SAMPLES samples of 0..31, the loudest 31 (getWaveform2) */
void          vg_waveform_from_levels  (const double *levels, guint n, guint8 out[VG_WAVEFORM_SAMPLES]);

G_END_DECLS
