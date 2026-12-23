/* vr-palette: the map styles' colours (vr-palette.h). */
#include "vr-palette.h"

#define H(hex) VR_RGB (hex)

static const VrPalette palettes[VR_N_STYLES] = {
    [VR_STYLE_DAY] = {
        .paper = H (0xf3ead6), .ink = H (0x26324d), .shadow = H (0x171e2e),
        .sea = H (0x8fc5da), .sea_deep = H (0x6aa7cc), .sea_line = H (0x5f93b8), .beach = H (0xecdcaa),
        .sand = H (0xeedd9f), .road = H (0xf8f3e6), .road_line = H (0x26324d), .ramp = H (0xe8d4ab),
        .ramp_side = H (0xc4ab7f), .trunk = H (0x8a6a4a),
        .level = { H (0xecdcaa), H (0xd2e3a8), H (0xbad792), H (0xa2c97f), H (0xd9c37f), H (0xe8d49c) },
        .canopy = { H (0x6fae5b), H (0x5d9d52), H (0x82bd63), H (0x4e8c4b) },
        .roof = { H (0xc8674f), H (0x5b7896), H (0xd29d3e), H (0x8a6b9c) },
        .wall = { H (0xf7f2e5), H (0xefe5cf), H (0xf4e8d8) },
        .sea_shallow = H (0xa9ddd2), .foam = H (0xfbf8ef), .dirt = H (0xcbb68a),
        .flower = { H (0xfbf8f0), H (0xf3cd4f), H (0xd98fb8) }, .tuft = { 0.74f, 0.84f, 0.70f },
        .detail = 1.0f, .flowers = 1.0f,
    },
    [VR_STYLE_SEPIA] = {
        .paper = H (0xefe0bf), .ink = H (0x4a3420), .shadow = H (0x2c1f13),
        .sea = H (0xcdbb93), .sea_deep = H (0xbfa97f), .sea_line = H (0x9c8660), .beach = H (0xeadbb6),
        .sand = H (0xe6d2a2), .road = H (0xf5ead0), .road_line = H (0x4a3420), .ramp = H (0xdcc49a),
        .ramp_side = H (0xb39a70), .trunk = H (0x6e5236),
        .level = { H (0xeadbb6), H (0xe2cf9f), H (0xd6c08b), H (0xc9b079), H (0xbb9e69), H (0xae8e5c) },
        .canopy = { H (0x9a8452), H (0x8a7546), H (0xa8925e), H (0x7a683e) },
        .roof = { H (0xa0573a), H (0x7a6a58), H (0xb38440), H (0x8c6448) },
        .wall = { H (0xf4ead3), H (0xeadcbd), H (0xf0e2c6) },
        .sea_shallow = H (0xd9c9a2), .foam = H (0xf6ecd4), .dirt = H (0xb39a6e),
        .flower = { H (0xf6eedb), H (0xcfa555), H (0xa8735a) }, .tuft = { 0.82f, 0.78f, 0.70f },
        .detail = 0.85f, .flowers = 0.5f,
    },
    [VR_STYLE_WINTER] = {
        .paper = H (0xeef2f6), .ink = H (0x2b3956), .shadow = H (0x1a2234),
        .sea = H (0xb4d3e4), .sea_deep = H (0x98bfd6), .sea_line = H (0x7aa6c2), .beach = H (0xe2e8ee),
        .sand = H (0xd9dde2), .road = H (0xb9ada0), .road_line = H (0x5a4c40), .ramp = H (0xc8b8a2),
        .ramp_side = H (0x9c8a74), .trunk = H (0x6a5442),
        .level = { H (0xe2e8ee), H (0xf6f9fb), H (0xebf1f6), H (0xdfe8f0), H (0xd3dfea), H (0xc8d6e3) },
        .canopy = { H (0x3d6b57), H (0x335f4c), H (0x4a7a63), H (0x2c5444) },
        .roof = { H (0xf2f5f8), H (0xe6edf3), H (0xf7f9fa), H (0xdfe7ee) },
        .wall = { H (0xc98a6a), H (0x9fb2c4), H (0xd8b46a) },
        .sea_shallow = H (0xd3e8ef), .foam = H (0xffffff), .dirt = H (0xbcb2a6),
        .flower = { H (0xffffff), H (0xffffff), H (0xffffff) }, .tuft = { 0.66f, 0.62f, 0.54f },
        .detail = 0.6f, .flowers = 0.0f,
    },
    [VR_STYLE_BLUEPRINT] = {
        .paper = H (0x1f4f8a), .ink = H (0xe9f1ff), .shadow = H (0x0b1f3d),
        .sea = H (0x18406f), .sea_deep = H (0x133761), .sea_line = H (0x8fb3e0), .beach = H (0x2a5c99),
        .sand = H (0x3a6aa6), .road = H (0x5f8fca), .road_line = H (0xe9f1ff), .ramp = H (0x7aa3d6),
        .ramp_side = H (0x4d7cb8), .trunk = H (0x8fb3e0),
        .level = { H (0x2a5c99), H (0x2d609e), H (0x3467a6), H (0x3b6fae), H (0x4377b6), H (0x4b7fbe) },
        .canopy = { H (0x5b8fd0), H (0x4f84c6), H (0x6a9bd8), H (0x4579bb) },
        .roof = { H (0x9dbde6), H (0x86acdc), H (0xb3cdee), H (0x7aa1d4) },
        .wall = { H (0xcfe0f6), H (0xc2d7f2), H (0xdbe8f8) },
        .sea_shallow = H (0x1e4b82), .foam = H (0x8fb3e0), .dirt = H (0x2f63a3),
        .flower = { H (0xe9f1ff), H (0xe9f1ff), H (0xe9f1ff) }, .tuft = { 1.22f, 1.22f, 1.2f },
        .detail = 0.3f, .flowers = 0.0f,
    },
};

const VrPalette *vr_pal = &palettes[VR_STYLE_DAY];

void
vr_palette_use (VrStyle style)
{
    vr_pal = &palettes[(unsigned) style < VR_N_STYLES ? style : VR_STYLE_DAY];
}
