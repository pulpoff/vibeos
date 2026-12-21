#version 300 es
// The map's ground. Its colour comes with each vertex, its material in the alpha (world.vert); here the detail:
// the water by its depth, moving, with surf at its edge and rings round the cars in it; the meadows in light and dark
// patches, mown near the roads, long and stirred by the wind further off, flowers in them, bare earth along the roads
// and under the woods; the sand in ripples, wet by the water; wheel marks where the cars slid. A paper map still:
// flat colours, a light hand.
precision highp float;
in vec4 v_color;
in vec3 v_world;
uniform sampler2D u_grain;
uniform sampler2D u_detail;     // the map's: r the field from the water's line (128 there, more is deeper), g near a
                                // road (1 on it, 0 from 24 units off), b the woods, a light and dark patches
uniform sampler2D u_wear;       // the wheels' marks
uniform vec3 u_paper;           // the haze far off is the paper's colour
uniform vec3 u_eye;
uniform vec2 u_haze;            // from, to (units)
uniform float u_ink;            // 1: the ink pass, alpha is alpha
uniform float u_time;
uniform vec3 u_sea_shallow, u_sea, u_sea_deep, u_foam, u_dirt;
uniform vec3 u_flower[3];
uniform vec2 u_amount;          // the texture's amount, the flowers'
uniform vec4 u_ripple[12];      // where a car in the water stirred it: x, z, when, how hard
uniform int u_ripples;          // how many of them
out vec4 o_color;

const float MAP = 384.0;

float
hash (vec2 p)
{
    p = fract (p * vec2 (123.34, 456.21));
    p += dot (p, p + 45.32);
    return fract (p.x * p.y);
}

vec3
water (vec4 d, vec2 p, float px, float pdepth)
{
    float depth = (d.r * 255.0 - 128.0) / 244.0;
    float n1 = texture (u_grain, p * 0.021 + vec2 (u_time * 0.011, u_time * 0.006)).r;
    float n2 = texture (u_grain, p.yx * 0.034 - vec2 (u_time * 0.009, -u_time * 0.013)).r;
    float shallow = 1.0 - smoothstep (0.0, 0.17, depth);
    float deep = smoothstep (0.24, 0.46, depth);
    vec3 c = mix (u_sea, u_sea_shallow, shallow);
    c = mix (c, u_sea_deep, deep);
    float lod = 1.0 - smoothstep (0.25, 0.7, px);
    // the swell: soft lighter crests that drift, where the hatching was
    float wave = sin (dot (p, vec2 (0.31, 0.24)) + (n1 - 0.5) * 7.0 + u_time * 1.25);
    float crest = smoothstep (0.78, 0.98, wave) * (0.35 + 0.65 * deep) * (1.0 - 0.6 * shallow);
    c = mix (c, c * 1.1 + 0.035, crest * 0.55 * u_amount.x);
    // the sun's light on the shallows' bed, slowly dancing
    float caus = abs (sin ((p.x + n1 * 10.0) * 0.9 + u_time * 0.8) + sin ((p.y + n2 * 10.0) * 0.8 - u_time * 0.7));
    c *= 1.0 + shallow * 0.07 * (1.0 - smoothstep (0.0, 0.5, caus)) * u_amount.x * lod;
    // the woods' and banks' reflections, dark and soft
    c = mix (c, c * vec3 (0.8, 0.9, 0.84), d.b * 0.45 * (1.0 - deep * 0.6));
    // glints: here and there a short bright dash, each a moment
    vec2 cell = floor (p * 0.7);
    float tick = floor (u_time * 1.6 + hash (cell) * 7.0);
    float h = hash (cell + tick * 0.173);
    if (h > 0.955) {
        vec2 at = (cell + 0.2 + 0.6 * vec2 (hash (cell + 3.7 + tick), hash (cell + 9.1 + tick))) / 0.7;
        vec2 q = p - at;
        float dash = 1.0 - smoothstep (0.0, 0.07 + px * 0.6, abs (q.y * 0.9 + q.x * 0.2));
        dash *= 1.0 - smoothstep (0.25, 0.42, abs (q.x));
        float life = fract (u_time * 1.6 + hash (cell) * 7.0);
        dash *= sin (life * 3.14159);
        c = mix (c, vec3 (1.0), dash * 0.85 * lod * (1.0 - 0.7 * shallow) * u_amount.x);
    }
    // the surf: a band along the edge that comes and goes, and a thin line further out
    float band = 1.0 - smoothstep (0.0, 0.022 + 0.012 * sin (u_time * 1.5 + n1 * 9.0), depth);
    float line_at = 0.07 + 0.025 * sin (u_time * 0.75 + n2 * 6.0);
    float line = 1.0 - smoothstep (pdepth * 0.5, pdepth * 1.5 + 0.004, abs (depth - line_at));
    float foam = max (band * (0.75 + 0.25 * n2), line * 0.45 * (0.6 + 0.8 * n1));
    // rings where the cars went through
    for (int i = 0; i < 12; i++) {
        if (i >= u_ripples)
            break;
        vec4 r = u_ripple[i];
        float age = u_time - r.z;
        if (age < 0.0 || age > 1.8)
            continue;
        float dist = distance (p, r.xy);
        float radius = 0.6 + age * 2.4;
        float ring = 1.0 - smoothstep (0.06, 0.2 + px, abs (dist - radius));
        foam = max (foam, ring * r.w * (1.0 - age / 1.8) * 0.8);
    }
    return mix (c, u_foam, clamp (foam, 0.0, 1.0));
}

vec3
grass (vec3 c, vec4 d, vec2 p, float px, float n)
{
    float amount = u_amount.x;
    float patches = d.a, road = d.g, woods = d.b;
    float lod = 1.0 - smoothstep (0.12, 0.3, px);
    // light and dark patches: the lighter drier, a touch yellower
    c *= mix (0.94, 1.035, patches * amount + (1.0 - amount) * 0.5);
    c = mix (c, c * vec3 (1.03, 1.01, 0.9), smoothstep (0.7, 1.0, patches) * 0.35 * amount);
    // near the roads, fields mown in stripes; further off long grass, a lighter sheen where the wind runs over it
    vec2 field = floor ((p + vec2 (11.0, 5.0)) / 26.0);
    float fh = hash (field);
    float mown = step (fh, 0.45) * smoothstep (0.45, 0.7, road) * (1.0 - woods);
    float along = fract (fh * 13.7) > 0.5 ? p.x : p.y;
    float stripe = smoothstep (-0.25, 0.25, sin (along * 1.96)) - 0.5;
    c *= 1.0 + mown * stripe * 0.035 * amount * (1.0 - smoothstep (0.3, 0.9, px));
    float gust = sin (dot (p, vec2 (0.105, 0.07)) - u_time * 1.15 + n * 4.0 + patches * 3.0);
    c *= 1.0 + smoothstep (0.35, 1.0, gust) * 0.05 * (1.0 - mown) * amount;
    float streak = texture (u_grain, vec2 (p.x * 0.22 + p.y * 0.12, p.y * 0.05 - p.x * 0.03)).r;
    c *= 1.0 + (streak - 0.5) * 0.07 * (1.0 - mown) * amount * lod;
    // clover: rounder darker patches
    vec2 cc = floor (p * 0.42);
    if (lod > 0.0 && hash (cc + 41.0) < 0.1 * amount) {
        vec2 at = (cc + 0.3 + 0.4 * vec2 (hash (cc + 2.3), hash (cc + 5.9))) / 0.42;
        float r = 0.55 + 0.4 * hash (cc + 8.1);
        float spot = 1.0 - smoothstep (r - 0.35, r + 0.2, distance (p, at) + (n - 0.5) * 0.8);
        c = mix (c, c * vec3 (0.93, 0.99, 0.9), spot * 0.7);
    }
    // flowers: a dot here and there, more in the lighter patches, few by the roads and in mown fields
    float dens = u_amount.y * (0.012 + 0.1 * smoothstep (0.55, 0.92, patches)) * (1.0 - mown * 0.9)
                 * (1.0 - road * 0.95) * (1.0 - woods);
    vec2 fc = floor (p * 1.5);
    float fhash = hash (fc);
    if (lod > 0.0 && fhash < dens) {
        vec2 at = (fc + 0.25 + 0.5 * vec2 (hash (fc + 1.7), hash (fc + 4.3))) / 1.5;
        float r = 0.085 + 0.04 * hash (fc + 6.6);
        float dot_ = 1.0 - smoothstep (r - px * 0.5, r + px * 0.5, distance (p, at));
        // mostly buttercups and clover, now and then a daisy
        float k = hash (fc + 9.2);
        vec3 fl = k < 0.18 ? u_flower[0] : k < 0.62 ? u_flower[1] : u_flower[2];
        c = mix (c, fl, dot_ * lod * 0.9);
    }
    // far off, the flowers a faint tint
    c = mix (c, (u_flower[0] + u_flower[1] + u_flower[2]) / 3.0, dens * 0.12 * (1.0 - lod));
    // the woods' floor: darker, cooler, leaf-littered
    c = mix (c, c * vec3 (0.8, 0.86, 0.79), woods * 0.75 * amount);
    c *= 1.0 - woods * 0.06 * step (0.72, hash (floor (p * 2.5))) * amount;
    // bare earth along the roads' edges, in patches
    float off_road = (1.0 - road) * 24.0;
    float verge = 1.0 - smoothstep (0.4, 1.8, off_road + (n - 0.5) * 3.0);
    c = mix (c, u_dirt, verge * 0.38 * amount);
    return c;
}

vec3
sand (vec3 c, vec4 d, vec2 p, float px, float n)
{
    float depth = (d.r * 255.0 - 128.0) / 244.0;
    float lod = 1.0 - smoothstep (0.2, 0.5, px);
    // the wind's ripples
    float n2 = texture (u_grain, p.yx * 0.031).r;
    float rip = sin (dot (p, vec2 (0.83, 0.37)) * 2.2 + n * 7.0 + n2 * 5.0) * smoothstep (0.35, 0.7, n2);
    c *= 1.0 + rip * 0.018 * u_amount.x * lod;
    c *= 0.97 + 0.06 * n * u_amount.x;
    // wet where the water reaches: darker, a lighter line at the top of the wash
    float wet = 1.0 - smoothstep (0.0, 0.05 + 0.01 * sin (u_time * 1.5 + n * 9.0), -depth);
    c = mix (c, c * vec3 (0.8, 0.82, 0.84), wet * (depth < 0.06 ? 1.0 : 0.0) * u_amount.x);
    return c;
}

void
main ()
{
    vec3 c = v_color.rgb;
    float a = 1.0;
    float material = floor (v_color.a * 255.0 + 0.5);
    vec2 p = v_world.xz;
    vec2 fw = fwidth (p);
    float px = max (fw.x, fw.y);
    vec2 uv = p / MAP;
    // (sampled and differentiated before any branch: the derivatives are the whole quad's)
    vec4 d = texture (u_detail, uv);
    float pdepth = max (fwidth (d.r) * (255.0 / 244.0), 1e-4);
    float w = texture (u_wear, uv).r;
    float fibre = texture (u_grain, p * 0.043).r;
    if (u_ink > 0.5) {
        a = v_color.a;
    } else if (material == 1.0) {
        c = water (d, p, px, pdepth);
    } else if (material == 4.0) {
        c = grass (c, d, p, px, fibre);
    } else if (material == 5.0) {
        c = sand (c, d, p, px, fibre);
    } else if (material == 3.0) {
        // a ramp's boards: lines across the slope
        float h = fract (v_world.y * 3.2);
        c *= 1.0 - 0.08 * step (0.82, h);
    }
    // the wheels' marks: on grass a flattened, earthier track; on sand and roads, darker
    if (u_ink < 0.5 && (material == 4.0 || material == 5.0 || material == 6.0)) {
        c = material == 4.0 ? mix (c, c * 0.74 + u_dirt * 0.18, w * 0.85) : c * (1.0 - w * 0.25);
    }
    if (material != 2.0 || u_ink > 0.5) {
        float speck = texture (u_grain, gl_FragCoord.xy * (1.0 / 197.0)).g;
        c *= 0.955 + 0.07 * fibre + 0.035 * (speck - 0.5);
    }
    float dist = distance (u_eye, v_world);
    c = mix (c, u_paper, smoothstep (u_haze.x, u_haze.y, dist) * 0.55);
    o_color = vec4 (c * a, a);
}
