/* The cameras of a facing on one zoom axis (cam-devices.h): the main camera is 1×, a camera whose sensor is in the
 * lens table is placed by it, one that is not is left out, and the zoom picks the camera. */
#include "cam-devices.h"

#include <gst/gst.h>

static CamCamera *
camera (GPtrArray *cameras, const char *id, const char *model, CamFacing facing, int megapixels)
{
  CamCamera *c = g_new0 (CamCamera, 1);

  c->id = g_strdup (id);
  c->model = g_strdup (model);
  c->facing = facing;
  c->pixels_w = megapixels * 1000;
  c->pixels_h = 1000;
  g_ptr_array_add (cameras, c);
  return c;
}

static void
free_camera (gpointer data)
{
  CamCamera *c = data;

  g_free (c->id);
  g_free (c->model);
  g_free (c);
}

/* a Galaxy S10e: a 12 MP main and a 16 MP ultrawide on the back, one on the front */
static void
test_wide_and_main (void)
{
  g_autoptr(GPtrArray) cameras = g_ptr_array_new_with_free_func (free_camera);
  CamCamera *main = camera (cameras, "main", "s5k2l4", CAM_FACING_BACK, 12);
  CamCamera *wide = camera (cameras, "wide", "s5k3p9", CAM_FACING_BACK, 8);
  CamCamera *front = camera (cameras, "front", "s5k3j1", CAM_FACING_FRONT, 10);
  g_autoptr(GPtrArray) lenses = NULL;

  cam_devices_place (cameras);
  g_assert_cmpfloat (main->zoom_ratio, ==, 1);
  g_assert_cmpfloat (wide->zoom_ratio, ==, 0.5);
  g_assert_cmpfloat (front->zoom_ratio, ==, 1);

  lenses = cam_devices_lenses_for (cameras, CAM_FACING_BACK);
  g_assert_cmpuint (lenses->len, ==, 2);
  g_assert_true (lenses->pdata[0] == wide);        /* the widest first */
  g_assert_true (lenses->pdata[1] == main);

  /* the zoom picks the camera: the widest at 0.5, the main from 1 */
  g_assert_true (cam_devices_lens_at (lenses, 0.5) == wide);
  g_assert_true (cam_devices_lens_at (lenses, 0.99) == wide);
  g_assert_true (cam_devices_lens_at (lenses, 1) == main);
  g_assert_true (cam_devices_lens_at (lenses, 8) == main);
  /* below the widest there is, the widest */
  g_assert_true (cam_devices_lens_at (lenses, 0.1) == wide);
}

/* a camera whose sensor is not in the table is not offered, and does not take the main one's place */
static void
test_unknown_sensor_hidden (void)
{
  g_autoptr(GPtrArray) cameras = g_ptr_array_new_with_free_func (free_camera);
  CamCamera *main = camera (cameras, "main", "imx999", CAM_FACING_BACK, 50);
  CamCamera *other = camera (cameras, "other", "imx998", CAM_FACING_BACK, 8);
  g_autoptr(GPtrArray) lenses = NULL;

  cam_devices_place (cameras);
  g_assert_cmpfloat (main->zoom_ratio, ==, 1);
  g_assert_cmpfloat (other->zoom_ratio, ==, 0);
  lenses = cam_devices_lenses_for (cameras, CAM_FACING_BACK);
  g_assert_cmpuint (lenses->len, ==, 1);
  g_assert_true (lenses->pdata[0] == main);
}

/* a dual front camera is one zoom range too, and the back's cameras are not mixed into it */
static void
test_dual_front (void)
{
  g_autoptr(GPtrArray) cameras = g_ptr_array_new_with_free_func (free_camera);
  CamCamera *back = camera (cameras, "back", "s5k2l4", CAM_FACING_BACK, 12);
  CamCamera *front = camera (cameras, "front", "s5k3j1", CAM_FACING_FRONT, 10);
  CamCamera *front_wide = camera (cameras, "front-wide", "s5k3p9", CAM_FACING_FRONT, 8);
  g_autoptr(GPtrArray) lenses = NULL;
  g_autoptr(GPtrArray) back_lenses = NULL;

  cam_devices_place (cameras);
  lenses = cam_devices_lenses_for (cameras, CAM_FACING_FRONT);
  g_assert_cmpuint (lenses->len, ==, 2);
  g_assert_true (lenses->pdata[0] == front_wide);
  g_assert_true (lenses->pdata[1] == front);
  back_lenses = cam_devices_lenses_for (cameras, CAM_FACING_BACK);
  g_assert_cmpuint (back_lenses->len, ==, 1);
  g_assert_true (back_lenses->pdata[0] == back);
}

static void
test_none (void)
{
  g_autoptr(GPtrArray) cameras = g_ptr_array_new_with_free_func (free_camera);
  g_autoptr(GPtrArray) lenses = NULL;

  cam_devices_place (cameras);
  lenses = cam_devices_lenses_for (cameras, CAM_FACING_BACK);
  g_assert_cmpuint (lenses->len, ==, 0);
  g_assert_null (cam_devices_lens_at (lenses, 1));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  gst_init (NULL, NULL);
  g_test_add_func ("/lenses/wide-and-main", test_wide_and_main);
  g_test_add_func ("/lenses/unknown-sensor-hidden", test_unknown_sensor_hidden);
  g_test_add_func ("/lenses/dual-front", test_dual_front);
  g_test_add_func ("/lenses/none", test_none);
  return g_test_run ();
}
