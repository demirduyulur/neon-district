"""The materials of the ground and of all plain structures. Run it inside Unreal, after Tools/city/weather_meshes.py:

    ue_python Tools/unreal/surfaces.py surfaces.log        (names behind it build only these, for example SURFACES="M_Asphalt M_Paint")

What the meshes have to bring:
    UV0           meters. On walls v runs down from the top edge, because dirt and water start there.
    UV1.x         a random number per piece, 0 to 1
    UV1.y         ground only: distance to the curb, 0 at the curb to 1 at 3 m. Water collects there.
    vertex color  a tint that multiplies the material. White keeps the material's own color.
    vertex alpha  wear and dirt, 0 to 1

M_Asphalt         road. Works in world coordinates, so that pieces fit together without seams.
M_Paint           markings on the road, a few millimeters above it. The tint is the color of the paint, alpha wears it off.
M_Lot             concrete slabs of 3 x 3 m for yards and parking lots
M_Sidewalk        pavers of 40 x 20 cm, the long side along u
M_Tactile         yellow guide tiles of 30 x 30 cm. UV1.x below 0.5: dots, from 0.5: bars along u.
M_Curb            curb stones, 60 cm along u
M_Concrete        cast concrete with streaks of rain and dirt from above
M_Brick           bricks. The tint is their color, so white gives a neutral gray: use for example (0.30, 0.10, 0.06).
M_Steel           corrugated sheet metal with 15 cm waves along u, painted in the tint
M_PaintedMetal    smooth painted metal with scratches and drops of water
M_Metal           bare metal with drops of water

All of them read Wet and Rain from MPC_Neon.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import unreal

import neon

BUILD = os.path.expanduser("~/UnrealProjects/neon-assets/build/weather/textures")
TEXTURES = "/Game/Textures"
# Picture -> compressed? Noise and rings are small, and compression would show in thresholds and slopes.
PICTURES = {"T_Noise": False, "T_Ripples": False, "T_Asphalt": True, "T_AsphaltOld": True, "T_Pavers": True, "T_Concrete": True, "T_ConcreteGround": True,
            "T_Brick": True, "T_Steel": True, "T_PaintedMetal": True, "T_Leaks": True, "T_Drops": True}


def import_pictures():
    for name, compressed in PICTURES.items():
        texture = neon.import_texture(f"{BUILD}/{name}.png", f"{TEXTURES}/{name}", "data")
        # The usual format for masks is too coarse for normals. BC7 needs the same memory and keeps them smooth.
        kind = unreal.TextureCompressionSettings.TC_BC7 if compressed else unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP
        texture.set_editor_property("compression_settings", kind)
        texture.set_editor_property("srgb", False)
        neon.require(neon.assets.save_loaded_asset(texture, False), f"save {name}")


def read_inputs(g, pictures, ground=True):
    """Everything the code below can use. Walls don't need the place in the world and the time."""
    inputs = {
        "D": g.node("PixelDepth"), "UV": g.node("TextureCoordinate", coordinate_index=0), "ID": g.node("TextureCoordinate", coordinate_index=1),
        "C": g.node("VertexColor"), "A": (g.node("VertexColor"), "A"), "Wet": g.shared("Wet"),
    }
    if ground:
        inputs.update({"P": g.node("WorldPosition"), "T": g.node("Time"), "Rain": g.shared("Rain"), "Up": g.node("VertexNormalWS")})
    for pin, name in pictures.items():
        inputs[pin] = picture_object(g, name)
    return inputs


def picture_object(g, name, parameter=None):
    return g.node("TextureObjectParameter", parameter_name=parameter or name, group="Pictures", texture=neon.require(unreal.load_asset(f"{TEXTURES}/{name}"), f"find {name}"),
                  sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)


def finish(g, code, inputs):
    out = g.code(code, inputs, 3, {"Rough": 1, "Nrm": 3, "Spec": 1, "Metal": 1})
    g.set(BASE_COLOR=out, ROUGHNESS=(out, "Rough"), NORMAL=(out, "Nrm"), SPECULAR=(out, "Spec"), METALLIC=(out, "Metal"))
    g.save()


# ---- The road and everything painted on it ----

# Asphalt in world coordinates: p is in meters, q the place in the pictures (right is east, down is south).
ASPHALT = """
float2 p = P.xy / 100, q = float2(p.y, -p.x);
float meters = D / 100, pixel = max(meters * 0.0016, 0.0005), curb = ID.y * 3;
float4 wide = N.look(Noise, NoiseSampler, N.wide(p)), fine = N.look(Noise, NoiseSampler, N.fine(p));
float2 turn = float2(0.819, 0.574);
float4 fresh = N.look(Fresh, FreshSampler, q / 2.3), old = N.look(Old, OldSampler, N.spin(q, turn) / 3.9);
// Old, cracked asphalt and newer asphalt in large irregular areas
float age = smoothstep(0.40, 0.58, wide.g + (fresh.a - 0.5) * 0.25);
float grain = lerp(fresh.a, old.a, age), shade = lerp(fresh.b, old.b, age);
float2 rise = lerp(fresh.rg * 2 - 1, N.unspin(old.rg * 2 - 1, turn), age);
float3 color = lerp(float3(0.040, 0.041, 0.045), float3(0.074, 0.073, 0.071), age) * (0.35 + 1.3 * shade) * (0.75 + 0.5 * fine.r);
// A trench that was closed again runs along some pieces of the street, with a seam of tar on both sides.
float trench = 1.7 + frac(ID.x * 13.7) * 2.0, side = abs(curb - trench) - (0.35 + 0.35 * frac(ID.x * 5.3));
float cut = N.inside(side, pixel) * step(0.45, frac(ID.x * 7.31)), seam = N.inside(abs(side + (fine.a - 0.5) * 0.02) - 0.022, pixel) * step(0.45, frac(ID.x * 7.31));
color = lerp(color, float3(0.020, 0.021, 0.024) * (0.5 + shade), cut * 0.8);
"""

WATER = """
// Tires keep two tracks per lane of 3.2 m a little drier.
float lane = frac(max(curb - 0.3, 0) / 3.2), track = (smoothstep(0.13, 0.05, abs(lane - 0.27)) + smoothstep(0.13, 0.05, abs(lane - 0.73))) * step(0.9, curb) * saturate(1.5 - curb / 12) * (0.4 + 0.6 * fine.r);
float2 water = N.water(wide, fine, grain, curb + track * 0.6, Wet);
float puddle = water.x, film = water.y * (1 - 0.45 * track);
"""

SURFACE = """
// Water between the grains is smooth, the tips of the grains stay rough. Far away both melt into one long, blurred reflection.
float valley = smoothstep(0.80, 0.20, grain), far = saturate(meters / 45);
float rough = lerp(dry, lerp(0.27, 0.10, lerp(valley, 0.5, far)) + 0.07 * track, film);
rough = lerp(rough, 0.025 + 0.10 * far * Rain, puddle);
color *= lerp(1, 0.55, film) * lerp(1, 0.75, puddle);
float2 slope = rise * lerp(0.9, 0.55, film) * (1 - puddle) * (1 - 0.7 * far);
float close = saturate(2 - meters / 9) * Rain * (0.15 + 0.85 * puddle);
if (close > 0.01) slope += N.rings(Rings, RingsSampler, q, T, meters, Rain) * 0.55 * close;
Rough = rough;
Spec = 1;
float shine = lerp(0.04, 0.105, max(film, puddle));
"""


def make_asphalt():
    g = neon.Graph("/Game/Materials/M_Asphalt", tangent_space_normal=False, has_pixel_animation=True)
    inputs = read_inputs(g, {"Noise": "T_Noise", "Fresh": "T_Asphalt", "Old": "T_AsphaltOld", "Rings": "T_Ripples"})
    code = ASPHALT + "color *= C.rgb * (1 - 0.5 * A * fine.g);\nfloat dry = 0.82;\ncolor = lerp(color, 0.008, seam); grain = lerp(grain, 0.9, seam); rise *= 1 - seam;\n" + WATER + SURFACE + """
Rough = lerp(Rough, 0.16, seam * (1 - puddle));
// A film of oil in a few puddles shimmers in all colors.
float oil = smoothstep(0.86, 0.95, fine.r) * smoothstep(0.35, 0.7, wide.g) * max(puddle, film * 0.5) * saturate(1.5 - meters / 20) * Wet;
Nrm = normalize(Up + float3(-slope.y, slope.x, 0));
float4 done = N.glossy(color, shine);
Metal = lerp(done.a, 0.7, oil * 0.6);
return lerp(done.rgb, N.hue(frac(fine.r * 16 + wide.r * 5 + fine.g * 4)) * 0.17 + 0.05, oil * 0.6);
"""
    finish(g, code, inputs)


def make_paint():
    g = neon.Graph("/Game/Materials/M_Paint", tangent_space_normal=False, has_pixel_animation=True)
    inputs = read_inputs(g, {"Noise": "T_Noise", "Fresh": "T_Asphalt", "Old": "T_AsphaltOld", "Rings": "T_Ripples"})
    code = ASPHALT + "float dry = 0.6;\n" + WATER + """
// Tires and time scrape the paint off the grains that stick out, most of all in the tracks.
float worn = A * 0.55 + 0.30 * wide.g + 0.28 * fine.g + 0.16 * fine.a + track * 0.16 - 0.52;
float paint = smoothstep(0.10, -0.06, worn + (grain - 0.55) * 0.5);
color = lerp(color, C.rgb * 0.80 * (0.76 + 0.24 * fine.r) * (0.75 + 0.4 * shade), paint);
rise *= 1 - 0.55 * paint;
grain = lerp(grain, 0.62, paint);
""" + SURFACE + """
// White paint stays white under a thin film of water.
color *= lerp(1, 1.45, paint * film);
Rough = lerp(Rough, Rough + 0.05, paint * (1 - puddle));
Nrm = normalize(Up + float3(-slope.y, slope.x, 0));
float4 done = N.glossy(color, shine);
Metal = done.a;
return done.rgb;
"""
    finish(g, code, inputs)


# ---- Sidewalks and yards, laid out along UV0 ----

PAVED = """
float2 p = P.xy / 100;
float meters = D / 100, pixel = max(meters * 0.0016, 0.0005), curb = ID.y * 3, track = 0;
float4 wide = N.look(Noise, NoiseSampler, N.wide(p)), fine = N.look(Noise, NoiseSampler, N.fine(p));
"""

PAVED_END = """
float2 water = N.water(wide, fine, grain * 0.6 + 0.2, 1.2 + curb * 0.3, Wet);
float puddle = water.x * 0.9, film = water.y;
"""


def make_sidewalk():
    g = neon.Graph("/Game/Materials/M_Sidewalk", has_pixel_animation=True)
    inputs = read_inputs(g, {"Noise": "T_Noise", "Pavers": "T_Pavers", "Rings": "T_Ripples"})
    code = PAVED + """
float2 q = UV;
float4 stone = N.look(Pavers, PaversSampler, q / 2.4);
// The picture repeats every 2.4 m, so every stone also gets its own shade from its place.
float row = floor(q.y / 0.2);
float2 id = float2(floor(q.x / 0.4 + fmod(abs(row), 2) * 0.5), row);
float3 own = N.hash3(id + 0.5);
float top = smoothstep(0.1, 0.55, stone.a), grain = stone.a, shade = stone.b;
float2 rise = stone.rg * 2 - 1 + (own.yz - 0.5) * 0.05 * top * saturate(1.5 - meters / 20);
float3 color = lerp(float3(0.135, 0.130, 0.128), float3(0.088, 0.092, 0.102), step(0.80, own.x)) * (0.30 + 1.25 * shade) * lerp(1, 0.78 + 0.44 * own.y, top);
// Chewing gum and dark stains
float spots = smoothstep(0.93, 0.965, fine.a) * smoothstep(0.35, 0.8, wide.g);
color *= (0.72 + 0.4 * fine.r) * (1 - 0.45 * spots) * C.rgb * (1 - 0.5 * A * fine.g);
float dry = 0.78;
""" + PAVED_END + """
// Joints fill first.
puddle = max(puddle, (1 - top) * 0.85 * Wet * saturate(1.6 - meters / 14));
""" + SURFACE + """
Rough = lerp(Rough, Rough + 0.10 * (own.z - 0.4), 1 - puddle);
Nrm = normalize(float3(slope, 1));
float4 done = N.glossy(color, shine);
Metal = done.a;
return done.rgb;
"""
    finish(g, code, inputs)


def make_lot():
    g = neon.Graph("/Game/Materials/M_Lot", has_pixel_animation=True)
    inputs = read_inputs(g, {"Noise": "T_Noise", "Ground": "T_ConcreteGround", "Rings": "T_Ripples"})
    code = PAVED + """
float2 q = UV, turn = float2(0.819, 0.574);
float4 one = N.look(Ground, GroundSampler, q / 2.4), two = N.look(Ground, GroundSampler, N.spin(q, turn) / 6.1);
float grain = one.a * 0.65 + two.a * 0.35, shade = one.b * 0.6 + two.b * 0.4;
float2 rise = (one.rg * 2 - 1) * 0.8 + N.unspin(two.rg * 2 - 1, turn) * 0.5;
// Slabs of 3 x 3 m with a filled joint
float2 cell = abs(frac(q / 3) - 0.5) * 3;
float joint = N.inside(1.5 - max(cell.x, cell.y) - 0.009, pixel);
float own = N.hash(floor(q / 3) + 0.5);
float3 color = float3(0.120, 0.117, 0.110) * (0.45 + 1.0 * shade) * (0.85 + 0.3 * own) * (0.70 + 0.45 * fine.r) * C.rgb * (1 - 0.6 * A * fine.g);
color = lerp(color, 0.012, joint);
// Oil from parked cars
color *= 1 - 0.55 * smoothstep(0.68, 0.9, fine.g) * smoothstep(0.4, 0.7, wide.r);
grain *= 1 - joint;
float dry = 0.8;
""" + PAVED_END + SURFACE + """
Nrm = normalize(float3(slope, 1));
float4 done = N.glossy(color, shine);
Metal = done.a;
return done.rgb;
"""
    finish(g, code, inputs)


def make_curb():
    g = neon.Graph("/Game/Materials/M_Curb")
    inputs = read_inputs(g, {"Noise": "T_Noise", "Ground": "T_ConcreteGround"})
    code = PAVED + """
float2 q = UV;
float4 one = N.look(Ground, GroundSampler, q / 1.7 + ID.x);
float grain = one.a, shade = one.b, joint = N.inside(0.3 - abs(frac(q.x / 0.6) - 0.5) * 0.6 - 0.004, pixel), own = N.hash(float2(floor(q.x / 0.6), 3.7));
float side = 1 - saturate(Up.z * 1.4 - 0.3);
float3 color = float3(0.185, 0.182, 0.172) * (0.40 + 1.05 * shade) * (0.80 + 0.35 * own) * (0.75 + 0.4 * fine.r) * C.rgb;
// Black rubber from tires and dirt on the side, where the gutter splashes
color *= lerp(1, 0.42 + 0.35 * fine.g, side) * (1 - 0.6 * A * fine.g);
color = lerp(color, 0.010, joint);
float film = Wet * (0.75 + 0.25 * fine.g);
float2 slope = (one.rg * 2 - 1) * lerp(1, 0.5, film);
Rough = lerp(0.8, lerp(0.40, 0.17, smoothstep(0.7, 0.2, grain)), film);
Spec = 1;
Nrm = normalize(float3(slope, 1));
float4 done = N.glossy(color * lerp(1, 0.55, film), lerp(0.04, 0.08, film));
Metal = done.a;
return done.rgb;
"""
    finish(g, code, inputs)


def make_tactile():
    g = neon.Graph("/Game/Materials/M_Tactile", has_pixel_animation=True)
    inputs = read_inputs(g, {"Noise": "T_Noise", "Ground": "T_ConcreteGround", "Rings": "T_Ripples"})
    code = PAVED + """
float2 q = UV, tile = floor(q / 0.3), f = (frac(q / 0.3) - 0.5) * 0.3;
float4 one = N.look(Ground, GroundSampler, q / 1.9);
// Dots: 5 x 5, 24 mm wide. Bars: 4 along u, 24 mm wide and 27 cm long. Both 5 mm high with a round edge.
float bars = step(0.5, ID.x);
float2 c = float2(lerp(f.x - round(clamp(f.x / 0.06, -2, 2)) * 0.06, sign(f.x) * max(abs(f.x) - 0.123, 0), bars), f.y - (bars > 0.5 ? (floor(clamp(f.y / 0.075, -2, 1)) + 0.5) * 0.075 : round(clamp(f.y / 0.06, -2, 2)) * 0.06));
float r = length(c), rim = smoothstep(0.0085, 0.0105, r) * (1 - smoothstep(0.0135, 0.0165, r)), bump = 1 - smoothstep(0.011, 0.015, r);
float sharp = saturate(1.4 - meters / 11);
float joint = N.inside(0.15 - max(abs(f.x), abs(f.y)) - 0.0022, pixel);
float grain = one.a * 0.4 + bump * 0.6, shade = one.b;
float2 rise = (one.rg * 2 - 1) * 0.5 + c / max(r, 0.001) * rim * 0.75 * sharp;
float own = N.hash(tile + 0.5);
// Feet wear the color off the bumps first.
float worn = saturate((A * 0.6 + 0.5 * fine.g + 0.25 * wide.g + bump * 0.22 + one.b * 0.2 - 0.62) * 2.4);
float3 color = lerp(float3(0.62, 0.36, 0.030), float3(0.17, 0.155, 0.12), worn * 0.75) * (0.62 + 0.55 * shade) * (0.85 + 0.3 * own) * (0.72 + 0.4 * fine.r) * C.rgb;
color = lerp(color, 0.015, joint);
grain *= 1 - joint;
float dry = 0.7;
""" + PAVED_END + """
puddle *= 1 - bump;
""" + SURFACE + """
Nrm = normalize(float3(slope, 1));
float4 done = N.glossy(color, shine);
Metal = done.a;
return done.rgb;
"""
    finish(g, code, inputs)


# ---- Walls ----

WALL = """
float meters = D / 100, pixel = max(meters * 0.0016, 0.0005);
float2 q = UV;
float4 cloud = N.look(Noise, NoiseSampler, q / 11.0 + ID.x * 7), spots = N.look(Noise, NoiseSampler, N.spin(q, float2(0.6, 0.8)) / 2.9 + ID.x);
"""

# Stains start at the top of the wall and at every floor of 3.6 m, water runs over all of it.
LEAKS = """
float4 leak = N.look(Leaks, LeaksSampler, float2(q.x / 4.3 + ID.x * 3, q.y / 3.6));
float below = exp(-q.y / 5) * 0.65 + 0.35 * cloud.g, stain = leak.r * below * (0.55 + 0.9 * A), run = leak.g * (0.35 + 0.65 * cloud.r);
float damp = Wet * saturate(0.25 + 0.55 * cloud.g + run * 0.7 + stain * 0.4);
"""


def wall(name, pictures, code, tint=(1, 1, 1)):
    g = neon.Graph(f"/Game/Materials/{name}")
    inputs = read_inputs(g, {"Noise": "T_Noise", **pictures}, ground=False)
    inputs["Tint"] = g.value("Tint", tint)
    finish(g, WALL + code, inputs)


def make_concrete():
    wall("M_Concrete", {"Cast": "T_Concrete", "Leaks": "T_Leaks"}, LEAKS + """
float4 one = N.look(Cast, CastSampler, q / float2(4, 2) + ID.x * float2(5, 3)), two = N.look(Cast, CastSampler, q.yx / float2(9.4, 4.7) + 0.3);
float shade = one.b * 0.62 + two.b * 0.38;
float3 color = float3(0.235, 0.230, 0.222) * (0.62 + 0.62 * shade) * (0.80 + 0.35 * cloud.r) * C.rgb * Tint.rgb;
color *= (1 - 0.72 * stain) * (1 - 0.30 * run * spots.r);
color = lerp(color, color * float3(0.85, 0.62, 0.42), leak.b * 0.35 * cloud.g);
Rough = lerp(0.80 - 0.15 * one.a, 0.24, damp * (0.35 + 0.65 * run));
Spec = 0.45;
Metal = 0;
Nrm = normalize(float3((one.rg * 2 - 1) * (1 - 0.4 * damp), 1));
return color * (1 - 0.42 * damp);
""")


def make_brick():
    wall("M_Brick", {"Bricks": "T_Brick", "Leaks": "T_Leaks"}, LEAKS + """
float4 one = N.look(Bricks, BricksSampler, q / 1.05);
// The picture repeats every meter. The noise gives groups of bricks their own shade.
float brick = smoothstep(0.25, 0.6, one.a);
float3 color = lerp(float3(0.20, 0.195, 0.185), C.rgb * Tint.rgb, brick) * one.b * 2 * lerp(1, 0.55 + 0.9 * spots.g, brick * 0.7) * (0.75 + 0.45 * cloud.r);
color *= (1 - 0.65 * stain) * (1 - 0.25 * run);
Rough = lerp(lerp(0.88, 0.62, brick), 0.22, damp * (0.35 + 0.5 * run + 0.15 * brick));
Spec = 0.45;
Metal = 0;
Nrm = normalize(float3((one.rg * 2 - 1) * (1 - 0.3 * damp), 1));
return color * (1 - 0.42 * damp);
""")


# Drops of water on smooth metal. Only close to the camera, elsewhere they just make the reflection a little rougher.
DROPS = """
float close = saturate(1.6 - meters / 3.5) * Wet;
float4 drop = N.look(Drops, DropsSampler, q / 0.27);
float beads = drop.b * step(0.35, drop.a) * close;
"""


def make_steel():
    wall("M_Steel", {"Sheet": "T_Steel", "Leaks": "T_Leaks"}, LEAKS + """
float4 one = N.look(Sheet, SheetSampler, q / 1.2);
float rust = saturate(leak.b * 1.3 * (0.35 + A) + smoothstep(0.80, 0.97, spots.g) * (0.25 + A) - 0.15);
float3 color = C.rgb * Tint.rgb * (0.45 + 0.75 * one.b) * (0.75 + 0.4 * cloud.r) * (1 - 0.6 * stain);
color = lerp(color, float3(0.105, 0.045, 0.020) * (0.6 + 0.8 * spots.r), rust);
Rough = lerp(lerp(0.36 + 0.22 * one.a, 0.8, rust), 0.20, damp * (0.5 + 0.5 * run));
Metal = 0.15 * (1 - rust);
Spec = 0.5;
Nrm = normalize(float3((one.rg * 2 - 1) * 0.9, 1));
return color * (1 - 0.25 * damp);
""")


def make_painted_metal():
    wall("M_PaintedMetal", {"Sheet": "T_PaintedMetal", "Drops": "T_Drops"}, DROPS + """
float4 one = N.look(Sheet, SheetSampler, q / 1.6 + ID.x * 3);
float bare = smoothstep(0.62, 0.9, one.a * (0.35 + 0.65 * A + 0.35 * spots.g)), dirt = A * smoothstep(0.35, 0.85, spots.g * 0.6 + cloud.g * 0.4);
float3 color = C.rgb * Tint.rgb * (0.72 + 0.5 * one.b) * (0.85 + 0.25 * cloud.r);
color = lerp(lerp(color, float3(0.030, 0.026, 0.022), dirt * 0.7), float3(0.33, 0.33, 0.34), bare);
Rough = lerp(lerp(0.30 + 0.20 * spots.r, 0.62, dirt), 0.38, bare);
Rough = lerp(Rough, 0.06, beads) * (1 - 0.2 * Wet);
Metal = bare * 0.9;
Spec = 0.5;
Nrm = normalize(float3((one.rg * 2 - 1) * 0.8 + (drop.rg * 2 - 1) * beads * 0.8, 1));
return color;
""")


def make_metal():
    wall("M_Metal", {"Drops": "T_Drops"}, DROPS + """
float dirt = saturate(A * 1.2) * smoothstep(0.30, 0.8, spots.g * 0.6 + cloud.g * 0.4);
float3 color = float3(0.44, 0.45, 0.47) * C.rgb * Tint.rgb * (0.78 + 0.3 * spots.r);
color = lerp(color, float3(0.055, 0.045, 0.038), dirt * 0.7);
Rough = lerp(0.24 + 0.20 * spots.g + 0.10 * cloud.r, 0.7, dirt * 0.8);
Rough = lerp(Rough, 0.05, beads) * (1 - 0.15 * Wet);
Metal = 1 - 0.75 * dirt;
Spec = 0.5;
Nrm = normalize(float3((drop.rg * 2 - 1) * beads * 0.8, 1));
return color;
""")


BUILDERS = {"M_Asphalt": make_asphalt, "M_Paint": make_paint, "M_Lot": make_lot, "M_Sidewalk": make_sidewalk, "M_Tactile": make_tactile, "M_Curb": make_curb, "M_Concrete": make_concrete,
            "M_Brick": make_brick, "M_Steel": make_steel, "M_PaintedMetal": make_painted_metal, "M_Metal": make_metal}


def main():
    wanted = os.environ.get("SURFACES", "").split()
    neon.make_switches()
    if not wanted or "pictures" in wanted or not neon.assets.does_asset_exist(f"{TEXTURES}/T_Drops"):
        import_pictures()
    for name, build in BUILDERS.items():
        if not wanted or name in wanted:
            build()
            print("made", name)


if __name__ == "__main__":
    main()
