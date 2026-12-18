/* The CPU: its cores and their clusters, what each core is (its MIDR on Arm, the model on x86), the clocks cpufreq
 * gives, and the load /proc/stat gives.
 *
 * Read once (info_cpu_read), then refreshed every second while the SoC tab shows (info_cpu_refresh): which cores
 * are online, their clocks and the load since the last refresh. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  int      id;
  gboolean online;
  gboolean has_midr;            /* the four below are known */
  guint    implementer, variant, part, revision;
  gint64   cur_khz, min_khz, max_khz;   /* -1: not known */
  char    *governor;
  char    *policy;              /* the CPUs that share its clock ("0 1 2 3") */
  int      cluster;             /* its cluster's index */
  int      load;                /* percent since the last refresh, -1 before the second one */
} InfoCore;

typedef struct {
  int      first, count;        /* its first core and how many there are */
  gboolean has_midr;
  guint    implementer, variant, part, revision;
  gint64   min_khz, max_khz;
} InfoCluster;

typedef struct {
  GArray  *cores;               /* InfoCore, by id */
  GArray  *clusters;            /* InfoCluster, in the order of their first core */
  gboolean x86;
  char    *model_name;          /* x86's "model name", 32-bit Arm's "Hardware" */
  char    *vendor_id;           /* x86's "GenuineIntel" */
  char    *features;            /* the first core's Features (Arm) or flags (x86) */
  int      family, model, stepping;     /* x86's, -1 when not known */
  int      physical_cores;      /* x86's "cpu cores", 0 when not known */
  int      load;                /* all cores, percent since the last refresh, -1 before the second one */
  /* the last /proc/stat sample: busy and total jiffies, the whole CPU first, then by core */
  GArray  *prev_busy, *prev_total;
} InfoCpu;

InfoCpu *info_cpu_read    (void);
void     info_cpu_refresh (InfoCpu *cpu);
void     info_cpu_free    (InfoCpu *cpu);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (InfoCpu, info_cpu_free)

/* the lowest and highest clock of all cores, -1 when not known */
gint64   info_cpu_min_khz (InfoCpu *cpu);
gint64   info_cpu_max_khz (InfoCpu *cpu);
/* a core's name: "Cortex-A55", "Exynos M4", else its maker and part ("Qualcomm 0x805") */
char    *info_cpu_core_name (guint implementer, guint part);
/* the instruction set all cores run: "ARMv8.2-A", "x86-64-v3"; NULL when not known */
char    *info_cpu_isa     (InfoCpu *cpu);
/* the features worth naming, comma-separated: Arm's as the kernel lists them, x86's best known */
char    *info_cpu_features (InfoCpu *cpu);
/* "0-3,5" -> its numbers; FALSE when it is not such a list */
gboolean info_cpu_parse_list (const char *text, GArray *out);

G_END_DECLS
