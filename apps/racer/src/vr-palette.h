/* vr-palette: the paper map's colours (sRGB, 0..1). The constants are the Day atlas's, the first map style, and the
 * cards' and the cars' in every style; VrPalette is a style's colours for the map itself (its land, water, roads,
 * trees and houses, its ink), which vr-mesh.c and vr-render.c take from vr_pal. */
#pragma once

typedef struct {
    float r, g, b;
} VrRgb;

#define VR_RGB(hex) ((VrRgb) { ((hex) >> 16 & 255) / 255.0f, ((hex) >> 8 & 255) / 255.0f, ((hex) & 255) / 255.0f })

#define VR_PAPER        VR_RGB (0xf3ead6)
#define VR_PAPER_CARD   VR_RGB (0xfbf6ea)
#define VR_INK          VR_RGB (0x26324d)
#define VR_INK_SOFT     VR_RGB (0x5b6680)
#define VR_SEA          VR_RGB (0x9ccbdc)
#define VR_SEA_DEEP     VR_RGB (0x84b9d0)
#define VR_SEA_LINE     VR_RGB (0x6f9fbd)
#define VR_BEACH        VR_RGB (0xecdcaa)
#define VR_SAND         VR_RGB (0xeedd9f)
#define VR_ROAD         VR_RGB (0xf8f3e6)
#define VR_RAMP         VR_RGB (0xe8d4ab)
#define VR_RAMP_SIDE    VR_RGB (0xc4ab7f)
#define VR_TRUNK        VR_RGB (0x8a6a4a)
#define VR_PIN_NEXT     VR_RGB (0xe4413a)
#define VR_PIN_LATER    VR_RGB (0x3d4a6b)
#define VR_PIN_DONE     VR_RGB (0xb9b2a2)
#define VR_PIN_FINISH   VR_RGB (0xf1b62e)

/* the terraces, the shore first: contour greens, then ochre highlands */
static const unsigned vr_level_hex[6] = { 0xecdcaa, 0xd2e3a8, 0xbad792, 0xa2c97f, 0xd9c37f, 0xe8d49c };
/* the trees' greens, the houses' roofs and walls */
static const unsigned vr_canopy_hex[4] = { 0x6fae5b, 0x5d9d52, 0x82bd63, 0x4e8c4b };
static const unsigned vr_roof_hex[4] = { 0xc8674f, 0x5b7896, 0xd29d3e, 0x8a6b9c };
static const unsigned vr_wall_hex[3] = { 0xf7f2e5, 0xefe5cf, 0xf4e8d8 };
/* the cars' markers: each also has a pattern, so that no car is told apart by colour alone */
static const unsigned vr_car_hex[6] = { 0xe4572e, 0x2a7fc1, 0xf0a830, 0x2fa66a, 0x8460b8, 0xe0559b };

/* the map styles, in the order they open (vr-atlas.h) */
typedef enum {
    VR_STYLE_DAY,                       /* Day atlas */
    VR_STYLE_SEPIA,                     /* an old atlas: browns on yellowed paper */
    VR_STYLE_WINTER,                    /* snow on the terraces, ice-blue water, cleared roads */
    VR_STYLE_BLUEPRINT,                 /* the night map: white lines on blueprint blue */
    VR_N_STYLES
} VrStyle;

typedef struct {
    VrRgb paper;                        /* the haze far off, the garage's floor */
    VrRgb ink;                          /* the map's lines and the objects' outlines */
    VrRgb shadow;                       /* the soft shadows under things */
    VrRgb sea, sea_deep, sea_line, beach, sand, road, road_line, ramp, ramp_side, trunk;
    VrRgb level[6];
    VrRgb canopy[4], roof[4], wall[3];
    /* the ground's detail (world.frag): the shallows' colour, the surf, bare earth by the roads and under wheels,
     * the meadows' flowers, the grass tufts' shade (times the land's colour); how much of the texture shows and
     * how many flowers (0 .. 1: the blueprint keeps to its lines, winter has snow, not flowers) */
    VrRgb sea_shallow, foam, dirt, flower[3], tuft;
    float detail, flowers;
} VrPalette;

/* the style the map is drawn in (vr-palette.c); vr_pal is it */
extern const VrPalette *vr_pal;
void vr_palette_use (VrStyle style);
