/* vg-text-size: the steps of Settings > Text size (vg-text-size.h). */
#include "vg-text-size.h"

#include <glib/gi18n.h>
#include <math.h>

static const double scales[VG_TEXT_SIZE_STEPS] = { 0.85, 1.0, 1.15, 1.3, 1.5 };
static const char *const names[VG_TEXT_SIZE_STEPS] = { N_("Small"), N_("Default"), N_("Large"), N_("Larger"),
                                                       N_("Largest") };

double
vg_text_size_scale (guint step)
{
  return scales[MIN (step, VG_TEXT_SIZE_STEPS - 1)];
}

guint
vg_text_size_step (double scale)
{
  guint best = VG_TEXT_SIZE_DEFAULT;

  for (guint i = 0; i < VG_TEXT_SIZE_STEPS; i++)
    if (fabs (scales[i] - scale) < fabs (scales[best] - scale))
      best = i;
  return best;
}

const char *
vg_text_size_name (guint step)
{
  return _(names[MIN (step, VG_TEXT_SIZE_STEPS - 1)]);
}

double
vg_text_size_px (double px, double scale)
{
  return px * CLAMP (scale, scales[0], scales[VG_TEXT_SIZE_STEPS - 1]);
}
