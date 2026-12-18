/* Info's own tables of names (info-socdb.h).
 *
 * Written for VibeOS from public sources only:
 *   - the compatible strings: the Linux kernel's device trees (arch/arm64/boot/dts/{exynos,qcom,mediatek,rockchip,
 *     allwinner,broadcom,freescale,google,apple,amlogic,nvidia}) and their bindings (Documentation/devicetree/
 *     bindings/arm/ (one YAML file per maker), vendor-prefixes.yaml for the makers' prefixes);
 *   - the names, process nodes and GPUs: the makers' own product pages (Samsung Semiconductor's Exynos pages,
 *     Qualcomm's Snapdragon pages, MediaTek's Helio and Kompanio pages, Rockchip's, Allwinner's, Raspberry Pi's
 *     and NXP's product briefs, Google's Tensor announcement, Apple's M1 and M2 press releases);
 *   - the boards sold with one die under a name of its own: the makers' specification pages of those devices
 *     (Xiaomi Pad 5: Snapdragon 860; POCO X3 NFC: Snapdragon 732G; Galaxy S20 FE 5G: Snapdragon 865);
 *   - the CPU cores' MIDR part numbers and their architecture: Arm's Technical Reference Manual of each core (its
 *     Main ID Register section), and the parts of other implementers as the kernel's
 *     arch/arm64/include/asm/cputype.h and util-linux's sys-utils/lscpu-arm.c list them.
 * They are facts (part numbers, names), written out here by hand; nothing comes from the app Info is modelled on or
 * from its databases. */
#include "info-socdb.h"

#include <string.h>

/* by the SoC's own compatible. Where one die is sold under several names, the name lists them ("Snapdragon
 * 855/855+/860"); a board below names the one it has */
static const InfoSoc socs[] = {
  /* Samsung */
  { "samsung,exynos4210",   "Samsung",  "Exynos 4210",                 45, "Mali-400 MP4" },
  { "samsung,exynos4412",   "Samsung",  "Exynos 4412",                 32, "Mali-400 MP4" },
  { "samsung,exynos5250",   "Samsung",  "Exynos 5250",                 32, "Mali-T604 MP4" },
  { "samsung,exynos5420",   "Samsung",  "Exynos 5420",                 28, "Mali-T628 MP6" },
  { "samsung,exynos5800",   "Samsung",  "Exynos 5800",                 28, "Mali-T628 MP6" },
  { "samsung,exynos5433",   "Samsung",  "Exynos 5433",                 20, "Mali-T760 MP6" },
  { "samsung,exynos7",      "Samsung",  "Exynos 7420",                 14, "Mali-T760 MP8" },
  { "samsung,exynos7870",   "Samsung",  "Exynos 7870",                 14, "Mali-T830 MP1" },
  { "samsung,exynos7885",   "Samsung",  "Exynos 7885",                 14, "Mali-G71 MP2" },
  { "samsung,exynos850",    "Samsung",  "Exynos 850",                   8, "Mali-G52 MC1" },
  { "samsung,exynos8895",   "Samsung",  "Exynos 8895",                 10, "Mali-G71 MP20" },
  { "samsung,exynos9810",   "Samsung",  "Exynos 9810",                 10, "Mali-G72 MP18" },
  { "samsung,exynos9820",   "Samsung",  "Exynos 9820",                  8, "Mali-G76 MP12" },
  { "samsung,exynos9825",   "Samsung",  "Exynos 9825",                  7, "Mali-G76 MP12" },
  { "samsung,exynos990",    "Samsung",  "Exynos 990",                   7, "Mali-G77 MP11" },
  { "samsung,exynos2100",   "Samsung",  "Exynos 2100",                  5, "Mali-G78 MP14" },
  { "samsung,exynos2200",   "Samsung",  "Exynos 2200",                  4, "Xclipse 920" },
  { "samsung,exynosautov9", "Samsung",  "Exynos Auto V9",               8, NULL },
  /* Google */
  { "google,gs101",         "Google",   "Tensor",                       5, "Mali-G78 MP20" },
  /* Qualcomm */
  { "qcom,msm8916",         "Qualcomm", "Snapdragon 410",              28, "Adreno 306" },
  { "qcom,apq8016",         "Qualcomm", "Snapdragon 410E",             28, "Adreno 306" },
  { "qcom,msm8939",         "Qualcomm", "Snapdragon 615",              28, "Adreno 405" },
  { "qcom,msm8953",         "Qualcomm", "Snapdragon 625",              14, "Adreno 506" },
  { "qcom,msm8974",         "Qualcomm", "Snapdragon 800/801",          28, "Adreno 330" },
  { "qcom,msm8992",         "Qualcomm", "Snapdragon 808",              20, "Adreno 418" },
  { "qcom,msm8994",         "Qualcomm", "Snapdragon 810",              20, "Adreno 430" },
  { "qcom,msm8996",         "Qualcomm", "Snapdragon 820/821",          14, "Adreno 530" },
  { "qcom,msm8998",         "Qualcomm", "Snapdragon 835",              10, "Adreno 540" },
  { "qcom,sdm630",          "Qualcomm", "Snapdragon 630",              14, "Adreno 508" },
  { "qcom,sdm632",          "Qualcomm", "Snapdragon 632",              14, "Adreno 506" },
  { "qcom,sdm636",          "Qualcomm", "Snapdragon 636",              14, "Adreno 509" },
  { "qcom,sdm660",          "Qualcomm", "Snapdragon 660",              14, "Adreno 512" },
  { "qcom,sdm670",          "Qualcomm", "Snapdragon 670",              10, "Adreno 615" },
  { "qcom,sdm845",          "Qualcomm", "Snapdragon 845",              10, "Adreno 630" },
  { "qcom,sm4250",          "Qualcomm", "Snapdragon 460",              11, "Adreno 610" },
  { "qcom,sm6115",          "Qualcomm", "Snapdragon 662",              11, "Adreno 610" },
  { "qcom,sm6125",          "Qualcomm", "Snapdragon 665",              11, "Adreno 610" },
  { "qcom,sm6150",          "Qualcomm", "Snapdragon 675",              11, "Adreno 612" },
  { "qcom,sm6350",          "Qualcomm", "Snapdragon 690",               8, "Adreno 619L" },
  { "qcom,sm6375",          "Qualcomm", "Snapdragon 695",               6, "Adreno 619" },
  { "qcom,sm7125",          "Qualcomm", "Snapdragon 720G",              8, "Adreno 618" },
  { "qcom,sm7150",          "Qualcomm", "Snapdragon 730/730G/732G",     8, "Adreno 618" },
  { "qcom,sm7225",          "Qualcomm", "Snapdragon 750G",              8, "Adreno 619" },
  { "qcom,sm7325",          "Qualcomm", "Snapdragon 778G",              6, "Adreno 642L" },
  { "qcom,sm8150",          "Qualcomm", "Snapdragon 855/855+/860",      7, "Adreno 640" },
  { "qcom,sm8250",          "Qualcomm", "Snapdragon 865/865+/870",      7, "Adreno 650" },
  { "qcom,sm8350",          "Qualcomm", "Snapdragon 888",               5, "Adreno 660" },
  { "qcom,sm8450",          "Qualcomm", "Snapdragon 8 Gen 1",           4, "Adreno 730" },
  { "qcom,sm8550",          "Qualcomm", "Snapdragon 8 Gen 2",           4, "Adreno 740" },
  { "qcom,sm8650",          "Qualcomm", "Snapdragon 8 Gen 3",           4, "Adreno 750" },
  { "qcom,sm8750",          "Qualcomm", "Snapdragon 8 Elite",           3, "Adreno 830" },
  { "qcom,sc7180",          "Qualcomm", "Snapdragon 7c",                8, "Adreno 618" },
  { "qcom,sc7280",          "Qualcomm", "Snapdragon 7c+ Gen 3",         6, NULL },
  { "qcom,qcm6490",         "Qualcomm", "QCM6490",                      6, NULL },
  { "qcom,sc8180x",         "Qualcomm", "Snapdragon 8cx",               7, "Adreno 680" },
  { "qcom,sc8280xp",        "Qualcomm", "Snapdragon 8cx Gen 3",         5, "Adreno 690" },
  { "qcom,x1e80100",        "Qualcomm", "Snapdragon X Elite",           4, "Adreno X1-85" },
  /* MediaTek */
  { "mediatek,mt6765",      "MediaTek", "Helio P35",                   12, "PowerVR GE8320" },
  { "mediatek,mt6795",      "MediaTek", "Helio X10",                   28, "PowerVR G6200" },
  { "mediatek,mt6797",      "MediaTek", "Helio X20/X25",               20, "Mali-T880 MP4" },
  { "mediatek,mt8173",      "MediaTek", "MT8173",                      28, "PowerVR GX6250" },
  { "mediatek,mt8183",      "MediaTek", "Kompanio 500",                12, "Mali-G72 MP3" },
  { "mediatek,mt8186",      "MediaTek", "Kompanio 520",                 6, "Mali-G52 MC2" },
  { "mediatek,mt8192",      "MediaTek", "Kompanio 820",                 7, "Mali-G57 MC5" },
  { "mediatek,mt8195",      "MediaTek", "Kompanio 1380",                6, "Mali-G57 MC5" },
  /* Rockchip */
  { "rockchip,rk3288",      "Rockchip", "RK3288",                      28, "Mali-T764 MP4" },
  { "rockchip,rk3328",      "Rockchip", "RK3328",                      28, "Mali-450 MP2" },
  { "rockchip,rk3399",      "Rockchip", "RK3399",                      28, "Mali-T860 MP4" },
  { "rockchip,rk3566",      "Rockchip", "RK3566",                      22, "Mali-G52 2EE" },
  { "rockchip,rk3568",      "Rockchip", "RK3568",                      22, "Mali-G52 2EE" },
  { "rockchip,rk3588s",     "Rockchip", "RK3588S",                      8, "Mali-G610 MP4" },
  { "rockchip,rk3588",      "Rockchip", "RK3588",                       8, "Mali-G610 MP4" },
  /* Allwinner */
  { "allwinner,sun50i-a64", "Allwinner", "A64",                        40, "Mali-400 MP2" },
  { "allwinner,sun50i-h5",  "Allwinner", "H5",                         40, "Mali-450 MP4" },
  { "allwinner,sun50i-h6",  "Allwinner", "H6",                         28, "Mali-T720 MP2" },
  { "allwinner,sun50i-h616", "Allwinner", "H616",                      28, "Mali-G31 MP2" },
  /* Broadcom (Raspberry Pi) */
  { "brcm,bcm2837",         "Broadcom", "BCM2837",                     40, "VideoCore IV" },
  { "brcm,bcm2711",         "Broadcom", "BCM2711",                     28, "VideoCore VI" },
  { "brcm,bcm2712",         "Broadcom", "BCM2712",                     16, "VideoCore VII" },
  /* NXP */
  { "fsl,imx8mq",           "NXP",      "i.MX 8M Quad",                28, "Vivante GC7000Lite" },
  { "fsl,imx8mm",           "NXP",      "i.MX 8M Mini",                14, NULL },
  { "fsl,imx8mp",           "NXP",      "i.MX 8M Plus",                14, "Vivante GC7000UL" },
  /* Amlogic */
  { "amlogic,s922x",        "Amlogic",  "S922X",                       12, "Mali-G52 MP6" },
  { "amlogic,sm1",          "Amlogic",  "S905X3",                      12, "Mali-G31 MP2" },
  /* NVIDIA */
  { "nvidia,tegra210",      "NVIDIA",   "Tegra X1",                    20, NULL },
  { "nvidia,tegra194",      "NVIDIA",   "Jetson Xavier",               12, NULL },
  /* Apple */
  { "apple,t8103",          "Apple",    "M1",                           5, NULL },
  { "apple,t8112",          "Apple",    "M2",                           5, NULL },
};

/* boards whose die is sold under a name of its own (see the makers' specification pages above) */
static const struct {
  const char *board;
  InfoSoc     soc;
} boards[] = {
  { "xiaomi,nabu",  { "qcom,sm8150", "Qualcomm", "Snapdragon 860",  7, "Adreno 640" } },
  { "xiaomi,surya", { "qcom,sm7150", "Qualcomm", "Snapdragon 732G", 8, "Adreno 618" } },
  { "xiaomi,karna", { "qcom,sm7150", "Qualcomm", "Snapdragon 732G", 8, "Adreno 618" } },
  { "samsung,r8q",  { "qcom,sm8250", "Qualcomm", "Snapdragon 865",  7, "Adreno 650" } },
};

/* Documentation/devicetree/bindings/vendor-prefixes.yaml: the prefixes of the makers of SoCs and devices */
static const struct {
  const char *prefix, *name;
} vendors[] = {
  { "samsung", "Samsung" }, { "qcom", "Qualcomm" }, { "mediatek", "MediaTek" }, { "rockchip", "Rockchip" },
  { "allwinner", "Allwinner" }, { "brcm", "Broadcom" }, { "fsl", "NXP" }, { "nxp", "NXP" },
  { "google", "Google" }, { "apple", "Apple" }, { "amlogic", "Amlogic" }, { "nvidia", "NVIDIA" },
  { "ti", "Texas Instruments" }, { "hisilicon", "HiSilicon" }, { "starfive", "StarFive" }, { "sophgo", "Sophgo" },
  { "thead", "T-Head" }, { "xiaomi", "Xiaomi" }, { "oneplus", "OnePlus" }, { "lenovo", "Lenovo" },
  { "motorola", "Motorola" }, { "sony", "Sony" }, { "lg", "LG" }, { "huawei", "Huawei" },
  { "fairphone", "Fairphone" }, { "pine64", "PINE64" }, { "purism", "Purism" }, { "raspberrypi", "Raspberry Pi" },
  { "asus", "ASUS" }, { "microsoft", "Microsoft" }, { "shift", "SHIFT" }, { "nothing", "Nothing" },
  { "acer", "Acer" }, { "hp", "HP" }, { "dell", "Dell" }, { "zte", "ZTE" }, { "oppo", "OPPO" },
  { "realme", "realme" }, { "vivo", "vivo" }, { "nokia", "Nokia" }, { "bq", "BQ" }, { "wileyfox", "Wileyfox" },
  { "alcatel", "Alcatel" }, { "htc", "HTC" }, { "lge", "LG" }, { "arm", "Arm" }, { "hardkernel", "Hardkernel" },
  { "radxa", "Radxa" }, { "friendlyarm", "FriendlyElec" }, { "khadas", "Khadas" }, { "librecomputer", "Libre Computer" },
};

const InfoSoc *
info_socdb_lookup (const char *const *compatibles, const char *machine)
{
  for (guint c = 0; compatibles && compatibles[c]; c++)
    for (guint i = 0; i < G_N_ELEMENTS (boards); i++)
      if (!strcmp (compatibles[c], boards[i].board))
        return &boards[i].soc;
  for (guint c = 0; compatibles && compatibles[c]; c++)
    for (guint i = 0; i < G_N_ELEMENTS (socs); i++)
      if (!strcmp (compatibles[c], socs[i].compatible))
        return &socs[i];
  /* the SoC driver's name for the die: "SM8150" is qcom,sm8150 */
  if (machine && *machine)
    {
      g_autofree char *lower = g_ascii_strdown (machine, -1);

      for (guint i = 0; i < G_N_ELEMENTS (socs); i++)
        {
          const char *comma = strchr (socs[i].compatible, ',');

          if (comma && !strcmp (comma + 1, lower))
            return &socs[i];
        }
    }
  return NULL;
}

const char *
info_socdb_vendor (const char *prefix)
{
  for (guint i = 0; prefix && i < G_N_ELEMENTS (vendors); i++)
    if (!strcmp (prefix, vendors[i].prefix))
      return vendors[i].name;
  return NULL;
}

typedef struct {
  guint       implementer, part;
  const char *name;
  int         arch;   /* ARMv8.2-A: 82 */
} Core;

static const Core cores[] = {
  /* Arm (0x41): each core's TRM, Main ID Register */
  { 0x41, 0xc05, "Cortex-A5", 70 },    { 0x41, 0xc07, "Cortex-A7", 70 },    { 0x41, 0xc08, "Cortex-A8", 70 },
  { 0x41, 0xc09, "Cortex-A9", 70 },    { 0x41, 0xc0d, "Cortex-A17", 70 },   { 0x41, 0xc0e, "Cortex-A17", 70 },
  { 0x41, 0xc0f, "Cortex-A15", 70 },   { 0x41, 0xd01, "Cortex-A32", 80 },   { 0x41, 0xd02, "Cortex-A34", 80 },
  { 0x41, 0xd03, "Cortex-A53", 80 },   { 0x41, 0xd04, "Cortex-A35", 80 },   { 0x41, 0xd05, "Cortex-A55", 82 },
  { 0x41, 0xd06, "Cortex-A65", 82 },   { 0x41, 0xd07, "Cortex-A57", 80 },   { 0x41, 0xd08, "Cortex-A72", 80 },
  { 0x41, 0xd09, "Cortex-A73", 80 },   { 0x41, 0xd0a, "Cortex-A75", 82 },   { 0x41, 0xd0b, "Cortex-A76", 82 },
  { 0x41, 0xd0c, "Neoverse N1", 82 },  { 0x41, 0xd0d, "Cortex-A77", 82 },   { 0x41, 0xd0e, "Cortex-A76AE", 82 },
  { 0x41, 0xd40, "Neoverse V1", 84 },  { 0x41, 0xd41, "Cortex-A78", 82 },   { 0x41, 0xd42, "Cortex-A78AE", 82 },
  { 0x41, 0xd43, "Cortex-A65AE", 82 }, { 0x41, 0xd44, "Cortex-X1", 82 },    { 0x41, 0xd46, "Cortex-A510", 90 },
  { 0x41, 0xd47, "Cortex-A710", 90 },  { 0x41, 0xd48, "Cortex-X2", 90 },    { 0x41, 0xd49, "Neoverse N2", 90 },
  { 0x41, 0xd4a, "Neoverse E1", 82 },  { 0x41, 0xd4b, "Cortex-A78C", 82 },  { 0x41, 0xd4c, "Cortex-X1C", 82 },
  { 0x41, 0xd4d, "Cortex-A715", 90 },  { 0x41, 0xd4e, "Cortex-X3", 90 },    { 0x41, 0xd4f, "Neoverse V2", 90 },
  { 0x41, 0xd80, "Cortex-A520", 92 },  { 0x41, 0xd81, "Cortex-A720", 92 },  { 0x41, 0xd82, "Cortex-X4", 92 },
  { 0x41, 0xd84, "Neoverse V3", 92 },  { 0x41, 0xd85, "Cortex-X925", 92 },  { 0x41, 0xd87, "Cortex-A725", 92 },
  { 0x41, 0xd8e, "Neoverse N3", 92 },
  /* NVIDIA (0x4e) */
  { 0x4e, 0x003, "Denver 2", 80 },     { 0x4e, 0x004, "Carmel", 82 },
  /* Qualcomm (0x51): Kryo's Gold cores are big, its Silver ones little */
  { 0x51, 0x04d, "Krait", 70 },        { 0x51, 0x06f, "Krait", 70 },        { 0x51, 0x201, "Kryo", 80 },
  { 0x51, 0x205, "Kryo", 80 },         { 0x51, 0x211, "Kryo", 80 },         { 0x51, 0x800, "Kryo 2xx Gold", 80 },
  { 0x51, 0x801, "Kryo 2xx Silver", 80 }, { 0x51, 0x802, "Kryo 3xx Gold", 82 }, { 0x51, 0x803, "Kryo 3xx Silver", 82 },
  { 0x51, 0x804, "Kryo 4xx Gold", 82 }, { 0x51, 0x805, "Kryo 4xx Silver", 82 }, { 0x51, 0xc00, "Falkor", 80 },
  { 0x51, 0xc01, "Saphira", 84 },      { 0x51, 0x001, "Oryon", 87 },
  /* Samsung (0x53): the Exynos M cores */
  { 0x53, 0x001, "Exynos M1", 80 },    { 0x53, 0x002, "Exynos M3", 80 },    { 0x53, 0x003, "Exynos M4", 82 },
  { 0x53, 0x004, "Exynos M5", 82 },
  /* Apple (0x61) */
  { 0x61, 0x022, "Icestorm", 0 },      { 0x61, 0x023, "Firestorm", 0 },     { 0x61, 0x032, "Blizzard", 0 },
  { 0x61, 0x033, "Avalanche", 0 },
  /* HiSilicon (0x48) */
  { 0x48, 0xd01, "TaiShan v110", 82 },
};

static const Core *
find_core (guint implementer, guint part)
{
  for (guint i = 0; i < G_N_ELEMENTS (cores); i++)
    if (cores[i].implementer == implementer && cores[i].part == part)
      return &cores[i];
  return NULL;
}

const char *
info_socdb_core (guint implementer, guint part)
{
  const Core *core = find_core (implementer, part);

  return core ? core->name : NULL;
}

int
info_socdb_core_arch (guint implementer, guint part)
{
  const Core *core = find_core (implementer, part);

  return core ? core->arch : 0;
}

const char *
info_socdb_implementer (guint implementer)
{
  switch (implementer)
    {
    case 0x41: return "ARM";
    case 0x42: return "Broadcom";
    case 0x43: return "Cavium";
    case 0x46: return "Fujitsu";
    case 0x48: return "HiSilicon";
    case 0x4e: return "NVIDIA";
    case 0x51: return "Qualcomm";
    case 0x53: return "Samsung";
    case 0x61: return "Apple";
    case 0x69: return "Intel";
    case 0x6d: return "Microsoft";
    case 0xc0: return "Ampere";
    default:   return NULL;
    }
}

const char *
info_socdb_gpu_vendor (const char *driver)
{
  static const struct {
    const char *driver, *vendor;
  } drivers[] = {
    { "panfrost", "ARM" }, { "panthor", "ARM" }, { "lima", "ARM" }, { "mali", "ARM" }, { "mali_kbase", "ARM" },
    { "msm", "Qualcomm" }, { "msm_drm", "Qualcomm" }, { "msm_dpu", "Qualcomm" }, { "msm_mdp5", "Qualcomm" },
    { "msm_mdp4", "Qualcomm" }, { "msm_mdss", "Qualcomm" }, { "adreno", "Qualcomm" }, { "kgsl-3d", "Qualcomm" },
    { "i915", "Intel" },
    { "xe", "Intel" }, { "amdgpu", "AMD" }, { "radeon", "AMD" }, { "nouveau", "NVIDIA" }, { "nvidia", "NVIDIA" },
    { "tegra", "NVIDIA" }, { "v3d", "Broadcom" }, { "vc4", "Broadcom" }, { "etnaviv", "Vivante" },
    { "asahi", "Apple" }, { "powervr", "Imagination" }, { "pvrsrvkm", "Imagination" }, { "virtio_gpu", "Virtio" },
    { "virtio-pci", "Virtio" }, { "vmwgfx", "VMware" },
  };

  for (guint i = 0; driver && i < G_N_ELEMENTS (drivers); i++)
    if (!strcmp (driver, drivers[i].driver))
      return drivers[i].vendor;
  return NULL;
}
