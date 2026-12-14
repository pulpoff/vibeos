/* cam-devices: the phone's cameras, as libcamera reports them, and the flash LED.
 *
 * The cameras come from libcamera's own GStreamer device provider ("libcameraprovider"), which gives each camera's
 * id (libcamerasrc's camera-name), its properties (Location, Rotation, PixelArraySize, Model) and its stream formats.
 * Nothing here knows a phone: front and back are properties::Location, the rotation is properties::Rotation, the
 * sizes are what libcamera lists. A wrong value there is the kernel's (the sensor's devicetree "orientation" and
 * "rotation") to fix, not the app's.
 *
 * A facing with more than one camera (a wide and an ultrawide back, a dual front) is one zoom range, as on Android:
 * the camera with the most pixels is the main one, at 1×, and another is placed on the zoom axis by its ratio
 * against it (0.5× an ultrawide, 2× a telephoto). libcamera reports no focal length, so a ratio comes from a table
 * by sensor model (cam-devices.c), which every phone with that sensor shares; a camera whose sensor is not in it is
 * not offered, rather than given a ratio that may be wrong, and its model is logged so that it can be added. */
#pragma once

#include <gst/gst.h>

G_BEGIN_DECLS

typedef enum {
  CAM_FACING_BACK,
  CAM_FACING_FRONT,
  CAM_FACING_EXTERNAL,
} CamFacing;

typedef struct {
  char      *id;                /* libcamera's camera id: libcamerasrc's camera-name */
  char      *model;             /* properties::Model, or NULL */
  CamFacing  facing;            /* properties::Location */
  int        orientation;       /* clockwise degrees that turn a frame upright on the phone held upright,
                                 * from properties::Rotation (anticlockwise) */
  int        pixels_w, pixels_h;/* properties::PixelArraySize, 0 if not reported */
  GstCaps   *caps;              /* the stream formats */
  gboolean   flash;             /* a flash LED to light for it (back-facing, and the phone has one) */
  double     zoom_ratio;        /* its place on the facing's zoom axis, the main camera being 1; 0: not placed, so
                                 * not offered (cam_devices_place) */
} CamCamera;

/* All cameras libcamera reports, in its order (CamCamera *, owned by the array). Never NULL; empty if none. It
 * waits on libcamera, which opens the camera devices: never on the main loop (cam-startup.h). */
GPtrArray *cam_devices_enumerate   (void);
/* The main camera for the facing: the one with the largest pixel array; NULL if none faces so */
CamCamera *cam_devices_main_for    (GPtrArray *cameras, CamFacing facing);
/* Gives each camera its zoom_ratio: the facing's main one 1, the others by their sensor (the table), else 0.
 * cam_devices_enumerate does it; tests that build their own cameras call it too. */
void       cam_devices_place       (GPtrArray *cameras);
/* The cameras of the facing that are placed on its zoom axis, the widest first (CamCamera *, borrowed from
 * @cameras); empty if the facing has none. One entry when the facing has only its main camera. */
GPtrArray *cam_devices_lenses_for  (GPtrArray *cameras, CamFacing facing);
/* The lens that takes a zoom ratio: the one with the largest ratio not above it, the widest if all are above. NULL
 * for no lenses. */
CamCamera *cam_devices_lens_at     (GPtrArray *lenses, double zoom);

/* A stream size of aspect aw:ah (4:3, 16:9) near `pixels` pixels among the sizes the camera lists (exact sizes
 * first, then its ranges), never larger than it can give. FALSE if it lists none of that aspect. */
gboolean   cam_camera_pick_size    (CamCamera *camera, int aw, int ah, int pixels, int *width, int *height);
/* TRUE if the camera lists exactly width × height */
gboolean   cam_camera_has_size     (CamCamera *camera, int width, int height);

typedef enum {
  CAM_LED_OFF,
  CAM_LED_TORCH,                /* a quarter of its range, never below gmobile's GM_TORCH_MIN_BRIGHTNESS */
  CAM_LED_FLASH,                /* all of it, for a photo's second */
} CamLed;

/* The kernel's flash LED: the LED class device whose function (the last ':' field of its name) is "torch" or
 * "flash"; NULL for a phone without one */
const char *cam_flash_led          (void);
/* Sets it through logind (org.freedesktop.login1.Session.SetBrightness: the active session may set its seat's LEDs)
 * and warns when sysfs then disagrees. The _sync one waits for logind: the last OFF before the app goes. */
void        cam_flash_led_set      (CamLed led);
void        cam_flash_led_set_sync (CamLed led);
/* sends what is asked for and not yet sent, before the app goes */
void        cam_flash_led_flush    (void);
/* what sysfs reads: TRUE while it is lit */
gboolean    cam_flash_led_is_lit   (void);

/* the phone's maker and model for the photos' EXIF (DMI, else the devicetree's model), never NULL */
const char *cam_device_make        (void);
const char *cam_device_model       (void);

G_END_DECLS
