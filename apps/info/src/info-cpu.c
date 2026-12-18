/* The CPU (info-cpu.h) */
#include "info-cpu.h"
#include "info-socdb.h"
#include "info-sysfs.h"

#include <stdlib.h>
#include <string.h>

#define CPU_DIR "/sys/devices/system/cpu"

static void
core_clear (gpointer data)
{
  InfoCore *core = data;

  g_free (core->governor);
  g_free (core->policy);
}

void
info_cpu_free (InfoCpu *cpu)
{
  if (!cpu)
    return;
  g_array_unref (cpu->cores);
  g_array_unref (cpu->clusters);
  g_array_unref (cpu->prev_busy);
  g_array_unref (cpu->prev_total);
  g_free (cpu->model_name);
  g_free (cpu->vendor_id);
  g_free (cpu->features);
  g_free (cpu);
}

gboolean
info_cpu_parse_list (const char *text, GArray *out)
{
  g_auto(GStrv) parts = NULL;

  if (!text || !*text)
    return FALSE;
  parts = g_strsplit (text, ",", -1);
  for (guint i = 0; parts[i]; i++)
    {
      char *end;
      long lo, hi;

      g_strstrip (parts[i]);
      if (!*parts[i])
        continue;
      lo = strtol (parts[i], &end, 10);
      if (end == parts[i] || lo < 0)
        return FALSE;
      hi = lo;
      if (*end == '-')
        {
          const char *from = end + 1;

          hi = strtol (from, &end, 10);
          if (end == from || hi < lo)
            return FALSE;
        }
      if (*end)
        return FALSE;
      for (long n = lo; n <= hi && n < 4096; n++)
        {
          int v = (int) n;

          g_array_append_val (out, v);
        }
    }
  return out->len > 0;
}

/* /proc/cpuinfo's value for `key` in a block of lines */
static char *
field (const char *block, const char *key)
{
  gsize n = strlen (key);

  for (const char *line = block; *line;)
    {
      const char *end = strchrnul (line, '\n');

      if (!strncmp (line, key, n) && (line[n] == ' ' || line[n] == '\t' || line[n] == ':'))
        {
          const char *colon = memchr (line, ':', end - line);

          if (colon)
            {
              char *value = g_strndup (colon + 1, end - colon - 1);

              return g_strstrip (value);
            }
        }
      line = *end ? end + 1 : end;
    }
  return NULL;
}

static int
field_int (const char *block, const char *key, int fallback)
{
  g_autofree char *value = field (block, key);
  char *end;
  long v;

  if (!value)
    return fallback;
  v = strtol (value, &end, 0);
  return end == value ? fallback : (int) v;
}

/* the blocks of /proc/cpuinfo, by processor number (a block with no "processor" line, 32-bit Arm's trailer with its
 * "Hardware", goes in `rest`) */
static GHashTable *
cpuinfo_blocks (const char *text, GString *rest)
{
  GHashTable *blocks = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
  g_auto(GStrv) parts = g_regex_split_simple ("\\n\\s*\\n", text ? text : "", 0, 0);

  for (guint i = 0; parts[i]; i++)
    {
      int id = field_int (parts[i], "processor", -1);

      if (id >= 0)
        g_hash_table_replace (blocks, GINT_TO_POINTER (id), g_strdup (parts[i]));
      else
        g_string_append_printf (rest, "%s\n", parts[i]);
    }
  return blocks;
}

static void
read_core (InfoCore *core, const char *block)
{
  gint64 midr;

  core->cur_khz = core->min_khz = core->max_khz = -1;
  core->load = -1;
  /* the ID register as sysfs has it (where the cpuinfo block is gone: an offline core), else cpuinfo's fields */
  if (info_read_intf (&midr, CPU_DIR "/cpu%d/regs/identification/midr_el1", core->id))
    {
      core->has_midr = TRUE;
      core->implementer = (midr >> 24) & 0xff;
      core->variant = (midr >> 20) & 0xf;
      core->part = (midr >> 4) & 0xfff;
      core->revision = midr & 0xf;
    }
  else if (block && field_int (block, "CPU implementer", -1) >= 0)
    {
      core->has_midr = TRUE;
      core->implementer = field_int (block, "CPU implementer", 0);
      core->variant = field_int (block, "CPU variant", 0);
      core->part = field_int (block, "CPU part", 0);
      core->revision = field_int (block, "CPU revision", 0);
    }
  info_read_intf (&core->min_khz, CPU_DIR "/cpu%d/cpufreq/cpuinfo_min_freq", core->id);
  info_read_intf (&core->max_khz, CPU_DIR "/cpu%d/cpufreq/cpuinfo_max_freq", core->id);
  core->governor = info_readf (CPU_DIR "/cpu%d/cpufreq/scaling_governor", core->id);
  core->policy = info_readf (CPU_DIR "/cpu%d/cpufreq/related_cpus", core->id);
}

static gboolean
same_cluster (const InfoCpu *cpu, const InfoCore *a, const InfoCore *b)
{
  if (a->has_midr != b->has_midr || a->implementer != b->implementer || a->part != b->part
      || a->max_khz != b->max_khz)
    return FALSE;
  /* x86 gives every core a policy of its own: one kind of core at one clock is one cluster there */
  return cpu->x86 || !g_strcmp0 (a->policy, b->policy);
}

static void
make_clusters (InfoCpu *cpu)
{
  for (guint i = 0; i < cpu->cores->len; i++)
    {
      InfoCore *core = &g_array_index (cpu->cores, InfoCore, i);
      guint c;

      for (c = 0; c < cpu->clusters->len; c++)
        {
          InfoCluster *cluster = &g_array_index (cpu->clusters, InfoCluster, c);
          InfoCore *first = &g_array_index (cpu->cores, InfoCore, cluster->first);

          if (same_cluster (cpu, first, core))
            {
              cluster->count++;
              if (core->min_khz > 0 && (cluster->min_khz < 0 || core->min_khz < cluster->min_khz))
                cluster->min_khz = core->min_khz;
              break;
            }
        }
      if (c == cpu->clusters->len)
        {
          InfoCluster cluster = { .first = i, .count = 1, .has_midr = core->has_midr,
                                  .implementer = core->implementer, .variant = core->variant, .part = core->part,
                                  .revision = core->revision, .min_khz = core->min_khz, .max_khz = core->max_khz };

          g_array_append_val (cpu->clusters, cluster);
        }
      core->cluster = c;
    }
}

InfoCpu *
info_cpu_read (void)
{
  InfoCpu *cpu = g_new0 (InfoCpu, 1);
  g_autofree char *text = info_read ("/proc/cpuinfo");
  g_autoptr(GString) rest = g_string_new (NULL);
  g_autoptr(GHashTable) blocks = cpuinfo_blocks (text, rest);
  g_autoptr(GArray) ids = g_array_new (FALSE, FALSE, sizeof (int));
  g_autofree char *present = info_read_line (CPU_DIR "/present");
  g_autofree char *arch = info_read_line ("/proc/sys/kernel/arch");
  const char *first_block;

  cpu->cores = g_array_new (FALSE, TRUE, sizeof (InfoCore));
  g_array_set_clear_func (cpu->cores, core_clear);
  cpu->clusters = g_array_new (FALSE, TRUE, sizeof (InfoCluster));
  cpu->prev_busy = g_array_new (FALSE, TRUE, sizeof (guint64));
  cpu->prev_total = g_array_new (FALSE, TRUE, sizeof (guint64));
  cpu->family = cpu->model = cpu->stepping = -1;
  cpu->load = -1;

  /* every core there is, online or not (an offline one has no cpuinfo block); else those cpuinfo lists */
  if (!info_cpu_parse_list (present, ids))
    {
      g_autoptr(GList) keys = g_hash_table_get_keys (blocks);

      for (GList *k = keys; k; k = k->next)
        {
          int id = GPOINTER_TO_INT (k->data);

          g_array_append_val (ids, id);
        }
    }
  /* in order, however they came */
  for (guint i = 0; i < ids->len; i++)
    for (guint j = i + 1; j < ids->len; j++)
      if (g_array_index (ids, int, j) < g_array_index (ids, int, i))
        {
          int t = g_array_index (ids, int, i);

          g_array_index (ids, int, i) = g_array_index (ids, int, j);
          g_array_index (ids, int, j) = t;
        }

  first_block = g_hash_table_lookup (blocks, GINT_TO_POINTER (ids->len ? g_array_index (ids, int, 0) : 0));
  cpu->x86 = (arch && (g_str_has_prefix (arch, "x86") || !strcmp (arch, "i686") || !strcmp (arch, "i586")))
             || (first_block && field_int (first_block, "cpu family", -1) >= 0);
  if (first_block)
    {
      cpu->model_name = field (first_block, "model name");
      cpu->vendor_id = field (first_block, "vendor_id");
      cpu->features = cpu->x86 ? field (first_block, "flags") : field (first_block, "Features");
      if (cpu->x86)
        {
          cpu->family = field_int (first_block, "cpu family", -1);
          cpu->model = field_int (first_block, "model", -1);
          cpu->stepping = field_int (first_block, "stepping", -1);
          cpu->physical_cores = field_int (first_block, "cpu cores", 0);
        }
    }
  if (!cpu->model_name)
    cpu->model_name = field (rest->str, "Hardware");

  for (guint i = 0; i < ids->len; i++)
    {
      InfoCore core = { .id = g_array_index (ids, int, i) };

      read_core (&core, g_hash_table_lookup (blocks, GINT_TO_POINTER (core.id)));
      g_array_append_val (cpu->cores, core);
    }
  /* an offline core without its ID: the same as the others of its clock's policy */
  for (guint i = 0; i < cpu->cores->len; i++)
    {
      InfoCore *core = &g_array_index (cpu->cores, InfoCore, i);

      for (guint j = 0; !core->has_midr && core->policy && j < cpu->cores->len; j++)
        {
          InfoCore *other = &g_array_index (cpu->cores, InfoCore, j);

          if (other->has_midr && !g_strcmp0 (other->policy, core->policy))
            {
              core->has_midr = TRUE;
              core->implementer = other->implementer;
              core->variant = other->variant;
              core->part = other->part;
              core->revision = other->revision;
            }
        }
    }
  make_clusters (cpu);
  info_cpu_refresh (cpu);
  return cpu;
}

/* the jiffies of each "cpu" line of /proc/stat: busy and total, the whole first */
static void
sample_stat (InfoCpu *cpu, GArray *busy, GArray *total, GArray *which)
{
  g_autofree char *text = info_read ("/proc/stat");
  g_auto(GStrv) lines = g_strsplit (text ? text : "", "\n", -1);

  for (guint i = 0; lines[i]; i++)
    {
      guint64 v[10] = { 0 }, all = 0, idle, used;
      int id = -1;
      const char *p = lines[i] + 3;

      if (!g_str_has_prefix (lines[i], "cpu"))
        continue;
      if (g_ascii_isdigit (*p))
        id = (int) g_ascii_strtoll (p, (char **) &p, 10);
      for (int k = 0; k < 10; k++)
        {
          char *end;

          v[k] = g_ascii_strtoull (p, &end, 10);
          if (end == p)
            break;
          p = end;
        }
      /* guest time is counted in user time already */
      for (int k = 0; k < 8; k++)
        all += v[k];
      idle = v[3] + v[4];
      used = all - idle;
      g_array_append_val (busy, used);
      g_array_append_val (total, all);
      g_array_append_val (which, id);
    }
}

static int
percent (guint64 busy, guint64 total, guint64 prev_busy, guint64 prev_total)
{
  if (total <= prev_total || busy < prev_busy)
    return -1;
  return (int) ((busy - prev_busy) * 100 / (total - prev_total));
}

void
info_cpu_refresh (InfoCpu *cpu)
{
  g_autoptr(GArray) busy = g_array_new (FALSE, FALSE, sizeof (guint64));
  g_autoptr(GArray) total = g_array_new (FALSE, FALSE, sizeof (guint64));
  g_autoptr(GArray) which = g_array_new (FALSE, FALSE, sizeof (int));
  g_autoptr(GArray) online = g_array_new (FALSE, FALSE, sizeof (int));
  g_autofree char *online_list = info_read_line (CPU_DIR "/online");
  gboolean listed = info_cpu_parse_list (online_list, online);

  for (guint i = 0; i < cpu->cores->len; i++)
    {
      InfoCore *core = &g_array_index (cpu->cores, InfoCore, i);
      gint64 v;

      core->online = TRUE;
      if (listed)
        {
          core->online = FALSE;
          for (guint j = 0; j < online->len; j++)
            core->online |= g_array_index (online, int, j) == core->id;
        }
      else if (info_read_intf (&v, CPU_DIR "/cpu%d/online", core->id))
        core->online = v != 0;
      core->cur_khz = -1;
      if (core->online && info_read_intf (&v, CPU_DIR "/cpu%d/cpufreq/scaling_cur_freq", core->id))
        core->cur_khz = v;
      core->load = -1;
    }
  /* no cpufreq (a VM): the clocks x86's cpuinfo has */
  if (cpu->x86 && cpu->cores->len && g_array_index (cpu->cores, InfoCore, 0).cur_khz < 0)
    {
      g_autofree char *text = info_read ("/proc/cpuinfo");
      g_autoptr(GString) rest = g_string_new (NULL);
      g_autoptr(GHashTable) blocks = cpuinfo_blocks (text, rest);

      for (guint i = 0; i < cpu->cores->len; i++)
        {
          InfoCore *core = &g_array_index (cpu->cores, InfoCore, i);
          const char *block = g_hash_table_lookup (blocks, GINT_TO_POINTER (core->id));
          g_autofree char *mhz = block ? field (block, "cpu MHz") : NULL;

          if (mhz)
            core->cur_khz = (gint64) (g_ascii_strtod (mhz, NULL) * 1000);
        }
    }

  sample_stat (cpu, busy, total, which);
  cpu->load = -1;
  if (cpu->prev_total->len == total->len && total->len > 0)
    for (guint i = 0; i < total->len; i++)
      {
        int p = percent (g_array_index (busy, guint64, i), g_array_index (total, guint64, i),
                         g_array_index (cpu->prev_busy, guint64, i), g_array_index (cpu->prev_total, guint64, i));
        int id = g_array_index (which, int, i);

        if (id < 0)
          cpu->load = p;
        for (guint c = 0; id >= 0 && c < cpu->cores->len; c++)
          if (g_array_index (cpu->cores, InfoCore, c).id == id)
            g_array_index (cpu->cores, InfoCore, c).load = p;
      }
  g_array_set_size (cpu->prev_busy, 0);
  g_array_set_size (cpu->prev_total, 0);
  g_array_append_vals (cpu->prev_busy, busy->data, busy->len);
  g_array_append_vals (cpu->prev_total, total->data, total->len);
}

gint64
info_cpu_min_khz (InfoCpu *cpu)
{
  gint64 lo = -1;

  for (guint i = 0; i < cpu->cores->len; i++)
    {
      gint64 v = g_array_index (cpu->cores, InfoCore, i).min_khz;

      if (v > 0 && (lo < 0 || v < lo))
        lo = v;
    }
  return lo;
}

gint64
info_cpu_max_khz (InfoCpu *cpu)
{
  gint64 hi = -1;

  for (guint i = 0; i < cpu->cores->len; i++)
    hi = MAX (hi, g_array_index (cpu->cores, InfoCore, i).max_khz);
  return hi;
}

char *
info_cpu_core_name (guint implementer, guint part)
{
  const char *name = info_socdb_core (implementer, part);
  const char *maker = info_socdb_implementer (implementer);

  if (name)
    return g_strdup (name);
  if (maker)
    return g_strdup_printf ("%s 0x%03x", maker, part);
  return g_strdup_printf ("0x%02x 0x%03x", implementer, part);
}

static gboolean
has_flag (const char *flags, const char *flag)
{
  g_auto(GStrv) words = g_strsplit_set (flags ? flags : "", " \t", -1);

  return g_strv_contains ((const char *const *) words, flag);
}

static char *
arm_arch_name (int arch)
{
  if (arch % 10 == 0)
    return g_strdup_printf ("ARMv%d-A", arch / 10);
  return g_strdup_printf ("ARMv%d.%d-A", arch / 10, arch % 10);
}

char *
info_cpu_isa (InfoCpu *cpu)
{
  int arch = 0;

  if (cpu->x86)
    {
      static const char *const v2[] = { "cx16", "lahf_lm", "popcnt", "sse4_1", "sse4_2", "ssse3", NULL };
      static const char *const v3[] = { "avx", "avx2", "bmi1", "bmi2", "f16c", "fma", "abm", "movbe", "xsave",
                                        NULL };
      static const char *const v4[] = { "avx512f", "avx512bw", "avx512cd", "avx512dq", "avx512vl", NULL };
      const char *const *levels[] = { v2, v3, v4 };
      int level = 1;

      if (!cpu->features)
        return NULL;
      if (!has_flag (cpu->features, "lm"))
        return g_strdup ("x86");
      for (guint l = 0; l < G_N_ELEMENTS (levels); l++)
        {
          gboolean all = TRUE;

          for (guint f = 0; levels[l][f]; f++)
            all &= has_flag (cpu->features, levels[l][f]);
          if (!all)
            break;
          level = l + 2;
        }
      return level > 1 ? g_strdup_printf ("x86-64-v%d", level) : g_strdup ("x86-64");
    }

  /* what every core runs: the oldest of their architectures */
  for (guint i = 0; i < cpu->clusters->len; i++)
    {
      InfoCluster *cluster = &g_array_index (cpu->clusters, InfoCluster, i);
      int a = cluster->has_midr ? info_socdb_core_arch (cluster->implementer, cluster->part) : 0;

      if (a == 0)
        {
          arch = 0;
          break;
        }
      arch = arch ? MIN (arch, a) : a;
    }
  if (arch)
    return arm_arch_name (arch);
  /* cores not in the table: what the features say at least */
  if (!cpu->features)
    return NULL;
  if (has_flag (cpu->features, "sve2"))
    return arm_arch_name (90);
  if (has_flag (cpu->features, "lrcpc"))
    return arm_arch_name (83);
  if (has_flag (cpu->features, "fphp") || has_flag (cpu->features, "dcpop"))
    return arm_arch_name (82);
  if (has_flag (cpu->features, "atomics"))
    return arm_arch_name (81);
  if (has_flag (cpu->features, "asimd") || has_flag (cpu->features, "fp"))
    return arm_arch_name (80);
  return NULL;
}

char *
info_cpu_features (InfoCpu *cpu)
{
  static const struct {
    const char *flag, *name;
  } x86[] = {
    { "mmx", "MMX" }, { "sse", "SSE" }, { "sse2", "SSE2" }, { "pni", "SSE3" }, { "ssse3", "SSSE3" },
    { "sse4_1", "SSE4.1" }, { "sse4_2", "SSE4.2" }, { "sse4a", "SSE4A" }, { "avx", "AVX" }, { "avx2", "AVX2" },
    { "avx512f", "AVX-512" }, { "fma", "FMA3" }, { "f16c", "F16C" }, { "bmi2", "BMI2" }, { "aes", "AES" },
    { "sha_ni", "SHA" }, { "lm", "x86-64" }, { "vmx", "VT-x" }, { "svm", "AMD-V" }, { "hypervisor", "Hypervisor" },
  };
  g_autoptr(GString) out = NULL;

  if (!cpu->features)
    return NULL;
  if (!cpu->x86)
    {
      g_auto(GStrv) words = g_strsplit_set (cpu->features, " \t", -1);
      g_autoptr(GPtrArray) kept = g_ptr_array_new ();

      for (guint i = 0; words[i]; i++)
        if (*words[i])
          g_ptr_array_add (kept, words[i]);
      g_ptr_array_add (kept, NULL);
      return g_strjoinv (", ", (char **) kept->pdata);
    }
  out = g_string_new (NULL);
  for (guint i = 0; i < G_N_ELEMENTS (x86); i++)
    if (has_flag (cpu->features, x86[i].flag))
      g_string_append_printf (out, "%s%s", out->len ? ", " : "", x86[i].name);
  return out->len ? g_string_free (g_steal_pointer (&out), FALSE) : NULL;
}
