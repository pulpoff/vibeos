/* Info's own tables of names: systems on a chip by their device tree compatible, CPU cores by their MIDR, the
 * makers by their device tree vendor prefix. The sources are in info-socdb.c. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  const char *compatible;   /* "samsung,exynos9820" */
  const char *vendor;       /* "Samsung" */
  const char *name;         /* "Exynos 9820" */
  int         nm;           /* the process node in nanometres, 0 when not known */
  const char *gpu;          /* "Mali-G76 MP12", or NULL */
} InfoSoc;

/* the SoC of a device: by its board first (a compatible naming the board, where one die is sold under several
 * names: the Pad 5's Snapdragon 860 is an SM8150), then by its own compatible, then by the SoC driver's machine
 * name (/sys/devices/soc0/machine, "SM8150"); NULL when none is known */
const InfoSoc *info_socdb_lookup        (const char *const *compatibles, const char *machine);
/* the maker behind a device tree vendor prefix ("qcom" -> "Qualcomm"); NULL when not known */
const char    *info_socdb_vendor        (const char *prefix);

/* a CPU core by its MIDR's implementer and part number ("Cortex-A55"); NULL when not known */
const char    *info_socdb_core          (guint implementer, guint part);
/* the implementer's name ("ARM", "Qualcomm"); NULL when not known */
const char    *info_socdb_implementer   (guint implementer);
/* the Arm architecture the core implements, as a version times ten: 80 for ARMv8-A, 82 for ARMv8.2-A, 90 for
 * ARMv9-A; 0 when not known */
int            info_socdb_core_arch     (guint implementer, guint part);

/* the GPU's maker by its kernel driver ("panfrost" -> "ARM"); NULL when not known */
const char    *info_socdb_gpu_vendor    (const char *driver);

G_END_DECLS
