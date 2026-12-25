/* vg-probe: a file's size, length, frame and tags before it is sent (vg-probe.h). */
#include "vg-probe.h"

#include <cairo.h>
#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <gst/pbutils/pbutils.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include <jpeglib.h>
#include <webp/decode.h>

/* ---- a picture's size ---- */

struct probe_error {
  struct jpeg_error_mgr mgr;
  jmp_buf jump;
};

static void
probe_failed (j_common_ptr info)
{
  longjmp (((struct probe_error *) info->err)->jump, 1);
}

static void
probe_quiet (j_common_ptr info, int level)
{
}

static gboolean
jpeg_size (const guint8 *data, gsize len, int *width, int *height)
{
  struct jpeg_decompress_struct info;
  struct probe_error jerr;
  volatile gboolean ok = FALSE;   /* set after the setjmp */

  info.err = jpeg_std_error (&jerr.mgr);
  jerr.mgr.error_exit = probe_failed;
  jerr.mgr.emit_message = probe_quiet;
  if (setjmp (jerr.jump))
    {
      jpeg_destroy_decompress (&info);
      return FALSE;
    }
  jpeg_create_decompress (&info);
  jpeg_mem_src (&info, data, len);
  if (jpeg_read_header (&info, TRUE) == JPEG_HEADER_OK)
    {
      *width = info.image_width;
      *height = info.image_height;
      ok = *width > 0 && *height > 0;
    }
  jpeg_destroy_decompress (&info);
  return ok;
}

gboolean
vg_probe_picture (const char *path, int *width, int *height)
{
  g_autoptr (GMappedFile) file = g_mapped_file_new (path, FALSE, NULL);
  const guint8 *p;
  gsize len;
  WebPBitstreamFeatures features;

  *width = *height = 0;
  if (!file)
    return FALSE;
  p = (const guint8 *) g_mapped_file_get_contents (file);
  len = g_mapped_file_get_length (file);
  if (len >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF)
    return jpeg_size (p, len, width, height);
  if (len >= 24 && !memcmp (p, "\x89PNG\r\n\x1a\n", 8) && !memcmp (p + 12, "IHDR", 4))
    {
      *width = (int) ((guint32) p[16] << 24 | (guint32) p[17] << 16 | (guint32) p[18] << 8 | p[19]);
      *height = (int) ((guint32) p[20] << 24 | (guint32) p[21] << 16 | (guint32) p[22] << 8 | p[23]);
      return *width > 0 && *height > 0;
    }
  if (len >= 12 && !memcmp (p, "RIFF", 4) && !memcmp (p + 8, "WEBP", 4) &&
      WebPGetFeatures (p, len, &features) == VP8_STATUS_OK)
    {
      *width = features.width;
      *height = features.height;
      return *width > 0 && *height > 0;
    }
  return FALSE;
}

/* ---- a video's frame ---- */

static gboolean
gst_ready (void)
{
  static gsize once;

  if (g_once_init_enter (&once))
    {
      gst_init (NULL, NULL);
      g_once_init_leave (&once, 1);
    }
  return TRUE;
}

/* a single frame in software (see the top) */
static int
on_autoplug_select (GstElement *bin, GstPad *pad, GstCaps *caps, GstElementFactory *factory, gpointer data)
{
  const char *klass = gst_element_factory_get_metadata (factory, GST_ELEMENT_METADATA_KLASS);

  return klass && strstr (klass, "Hardware") ? 2 /* GST_AUTOPLUG_SELECT_SKIP */ : 0 /* TRY */;
}

/* the sample's picture (cairo's RGB24) at most `size` on its longer side */
static GdkTexture *
sample_texture (GstSample *sample, int size, int *width, int *height)
{
  GstStructure *s = gst_caps_get_structure (gst_sample_get_caps (sample), 0);
  GstBuffer *buffer = gst_sample_get_buffer (sample);
  GstMapInfo map;
  int w = 0, h = 0, stride, sw, sh;
  cairo_surface_t *frame, *small;
  cairo_t *cr;
  double scale;
  GBytes *bytes;
  GdkTexture *texture;

  if (!gst_structure_get_int (s, "width", &w) || !gst_structure_get_int (s, "height", &h) || w <= 0 || h <= 0 ||
      !gst_buffer_map (buffer, &map, GST_MAP_READ))
    return NULL;
  /* GStreamer's rows are 4-byte aligned, as cairo's RGB24 are for any width */
  stride = cairo_format_stride_for_width (CAIRO_FORMAT_RGB24, w);
  if (map.size < (gsize) stride * h)
    {
      gst_buffer_unmap (buffer, &map);
      return NULL;
    }
  *width = w;
  *height = h;
  scale = size > 0 && MAX (w, h) > size ? (double) size / MAX (w, h) : 1;
  sw = MAX (1, (int) (w * scale + 0.5));
  sh = MAX (1, (int) (h * scale + 0.5));
  frame = cairo_image_surface_create_for_data (map.data, CAIRO_FORMAT_RGB24, w, h, stride);
  small = cairo_image_surface_create (CAIRO_FORMAT_RGB24, sw, sh);
  cr = cairo_create (small);
  cairo_scale (cr, scale, scale);
  cairo_set_source_surface (cr, frame, 0, 0);
  cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_GOOD);
  cairo_paint (cr);
  cairo_destroy (cr);
  cairo_surface_destroy (frame);
  gst_buffer_unmap (buffer, &map);
  cairo_surface_flush (small);
  bytes = g_bytes_new (cairo_image_surface_get_data (small), (gsize) cairo_image_surface_get_stride (small) * sh);
  texture = gdk_memory_texture_new (sw, sh, G_BYTE_ORDER == G_LITTLE_ENDIAN ? GDK_MEMORY_B8G8R8X8 : GDK_MEMORY_X8R8G8B8,
                                    bytes, cairo_image_surface_get_stride (small));
  g_bytes_unref (bytes);
  cairo_surface_destroy (small);
  return texture;
}

GdkTexture *
vg_probe_video (const char *path, int size, int *width, int *height, int *duration, GError **error)
{
  g_autofree char *quoted = g_strescape (path, NULL);
  /* cairo's RGB24 in memory order: BGRx on a little-endian CPU */
  g_autofree char *launch = g_strdup_printf ("filesrc location=\"%s\" ! decodebin name=decode ! videoconvert "
                                             "! videoflip video-direction=auto ! videoconvertscale "
                                             "! video/x-raw,format=%s,pixel-aspect-ratio=1/1 "
                                             "! appsink name=sink sync=false max-buffers=1", quoted,
                                             G_BYTE_ORDER == G_LITTLE_ENDIAN ? "BGRx" : "xRGB");
  g_autoptr (GstElement) pipeline = NULL;
  g_autoptr (GstElement) decode = NULL;
  g_autoptr (GstElement) sink = NULL;
  g_autoptr (GstSample) sample = NULL;
  GstStateChangeReturn state;
  GdkTexture *texture = NULL;
  gint64 length = 0;

  *width = *height = *duration = 0;
  gst_ready ();
  pipeline = gst_parse_launch (launch, error);
  if (!pipeline)
    return NULL;
  decode = gst_bin_get_by_name (GST_BIN (pipeline), "decode");
  sink = gst_bin_get_by_name (GST_BIN (pipeline), "sink");
  g_signal_connect (decode, "autoplug-select", G_CALLBACK (on_autoplug_select), NULL);
  gst_element_set_state (pipeline, GST_STATE_PAUSED);
  state = gst_element_get_state (pipeline, NULL, NULL, 10 * GST_SECOND);
  if (state == GST_STATE_CHANGE_SUCCESS || state == GST_STATE_CHANGE_NO_PREROLL)
    {
      if (gst_element_query_duration (pipeline, GST_FORMAT_TIME, &length) && length > 0)
        *duration = (int) ((length + GST_SECOND / 2) / GST_SECOND);
      /* a second in, past a black first frame, in a video long enough */
      if (length > 2 * GST_SECOND &&
          gst_element_seek_simple (pipeline, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT, GST_SECOND))
        gst_element_get_state (pipeline, NULL, NULL, 10 * GST_SECOND);
      sample = gst_app_sink_try_pull_preroll (GST_APP_SINK (sink), 5 * GST_SECOND);
      if (sample)
        texture = sample_texture (sample, size, width, height);
    }
  gst_element_set_state (pipeline, GST_STATE_NULL);
  if (!texture)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "No picture in the video");
  return texture;
}

/* ---- a sound ---- */

gboolean
vg_probe_audio (const char *path, int *duration, char **title, char **performer)
{
  g_autofree char *uri = g_filename_to_uri (path, NULL, NULL);
  GstDiscoverer *discoverer;
  GstDiscovererInfo *info = NULL;
  gboolean ok = FALSE;

  *duration = 0;
  *title = g_strdup ("");
  *performer = g_strdup ("");
  gst_ready ();
  discoverer = uri ? gst_discoverer_new (10 * GST_SECOND, NULL) : NULL;
  if (discoverer)
    info = gst_discoverer_discover_uri (discoverer, uri, NULL);
  if (info && gst_discoverer_info_get_result (info) == GST_DISCOVERER_OK)
    {
      GList *audio = gst_discoverer_info_get_audio_streams (info);
      const GstTagList *tags = gst_discoverer_info_get_tags (info);
      gchar *value = NULL;

      ok = audio != NULL;
      gst_discoverer_stream_info_list_free (audio);
      *duration = (int) ((gst_discoverer_info_get_duration (info) + GST_SECOND / 2) / GST_SECOND);
      if (tags && gst_tag_list_get_string (tags, GST_TAG_TITLE, &value))
        {
          g_free (*title);
          *title = g_strstrip (value);
        }
      if (tags && gst_tag_list_get_string (tags, GST_TAG_ARTIST, &value))
        {
          g_free (*performer);
          *performer = g_strstrip (value);
        }
    }
  if (info)
    g_object_unref (info);
  if (discoverer)
    g_object_unref (discoverer);
  return ok;
}

/* ---- a thumbnail's file ---- */

gboolean
vg_probe_write_jpeg (GdkTexture *texture, const char *path, int quality, GError **error)
{
  int w = gdk_texture_get_width (texture), h = gdk_texture_get_height (texture);
  gsize stride = (gsize) w * 4;
  g_autofree guint8 *pixels = g_malloc (stride * h);
  struct jpeg_compress_struct info;
  struct probe_error jerr;
  FILE *out = fopen (path, "wb");

  if (!out)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot write the thumbnail");
      return FALSE;
    }
  /* GDK's default: premultiplied B8G8R8A8 in memory on a little-endian CPU, A8R8G8B8 otherwise; a frame is opaque */
  gdk_texture_download (texture, pixels, stride);
  info.err = jpeg_std_error (&jerr.mgr);
  jerr.mgr.error_exit = probe_failed;
  jerr.mgr.emit_message = probe_quiet;
  if (setjmp (jerr.jump))
    {
      jpeg_destroy_compress (&info);
      fclose (out);
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot encode the thumbnail");
      return FALSE;
    }
  jpeg_create_compress (&info);
  jpeg_stdio_dest (&info, out);
  info.image_width = w;
  info.image_height = h;
  info.input_components = 4;
  info.in_color_space = G_BYTE_ORDER == G_LITTLE_ENDIAN ? JCS_EXT_BGRX : JCS_EXT_XRGB;
  jpeg_set_defaults (&info);
  jpeg_set_quality (&info, quality, TRUE);
  jpeg_start_compress (&info, TRUE);
  while (info.next_scanline < info.image_height)
    {
      JSAMPROW row = pixels + stride * info.next_scanline;

      jpeg_write_scanlines (&info, &row, 1);
    }
  jpeg_finish_compress (&info);
  jpeg_destroy_compress (&info);
  if (fclose (out) != 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot write the thumbnail");
      return FALSE;
    }
  return TRUE;
}
