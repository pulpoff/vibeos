/* The H.264 encoder for the car's screen: pictures in (BGRx, the size the head unit chose), Annex B access units out,
 * Constrained Baseline with I and P frames only, as head units decode.
 *
 * The encoder is the phone's hardware one (V4L2, Samsung's MFC on the S10e) when GStreamer has it, else OpenH264
 * (Debian's openh264 package through GStreamer's openh264enc). Access units come back on the main context the
 * encoder was made on. */
#pragma once

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct _CarVideo CarVideo;

/* an access unit; time_us is the picture's time as pushed */
typedef void (*CarVideoOutput) (void *user, const uint8_t *au, size_t len, int64_t time_us, bool key);

/* encoder: NULL for the first that works, or a GStreamer element name */
CarVideo *car_video_new (int width, int height, int fps, const char *encoder, CarVideoOutput output, void *user,
                         GError **error);
void car_video_free (CarVideo *video);

const char *car_video_encoder_name (CarVideo *video);

/* One picture: width x height BGRx rows of stride bytes; copied. The next access unit out is a key frame if
 * key is set. */
void car_video_push (CarVideo *video, const uint8_t *pixels, int stride, int64_t time_us, bool key);

/* pictures pushed and not yet out */
int car_video_pending (CarVideo *video);
