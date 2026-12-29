"""Street furniture inside Unreal: pictures, materials and meshes. Run it headless after Tools/city/prop_meshes.py.

    ue_python Tools/unreal/props.py props.log         everything
    PROPS="materials SM_Bench SM_Cone" ue_python ...  only the materials and these meshes. "pictures" are the textures.

Materials, all in /Game/Materials:
M_PropPaint    painted metal, plastic, stone, rubber. Everything comes from the points, see prop_meshes.py. A copy's custom data (r, g, b) colors the parts that allow it.
M_PropGlow     lamps and light strips            M_PropArt     signs, posters, drinks: one picture for all, T_PropArt
M_PropLeaf     leaves of trees and hedges     M_PropSteam   warm air above a manhole cover
M_PropStairs   the view down the stairs of the subway entrance
M_ShopGlass    comes from shops.py, so run that one first
M_Prop         master for the Poly Haven models, one instance each: M_Prop_<name>
M_LampRed, M_LampYellow, M_LampGreen, M_PowerLamp: lights that the game switches. Each of these turns one on (1) or off (0):
    a dynamic material instance: scalar parameter On
    custom primitive data 0 (red), 1 (yellow), 2 (green), 3 (power box)
    custom data per instance 0 (red), 1 (yellow), 2 (green)
"""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import unreal

import neon

BUILD = os.path.expanduser("~/UnrealProjects/neon-assets/build/props")
MATERIALS, PROPS = "/Game/Materials", "/Game/City/Props"

# What every material here starts with. UV is in meters.
START = """
float meters = D / 100;
float4 spots = N.look(Noise, NoiseSampler, N.spin(UV, float2(0.6, 0.8)) / 2.3 + Any * 7), runs = N.look(Noise, NoiseSampler, UV * float2(1.9, 0.17) + Any * 3);
"""

# Rain: level surfaces carry a film of water, upright ones are only damp. Close to the camera there are drops.
RAIN = """
float film = Wet * saturate(0.45 + 0.6 * Up.z + 0.25 * runs.r);
color *= lerp(1, 0.62, film * (1 - metal) * saturate(rough * 1.5));
rough = lerp(rough, rough * 0.34 + 0.05, film);
float close = saturate(1.6 - meters / 3.5) * Wet;
float4 drop = N.look(Drops, DropsSampler, UV / 0.27 + Any * 5);
float beads = drop.b * step(0.35, drop.a) * close;
rough = lerp(rough, 0.05, beads);
Rough = rough; Metal = metal;
"""


def picture_object(g, name, path, color=False):
    return g.node("TextureObjectParameter", parameter_name=name, group="Pictures", texture=neon.require(unreal.load_asset(path), f"find {path}"),
                  sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_COLOR if color else unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)


def read_inputs(g):
    return {"UV": g.node("TextureCoordinate", coordinate_index=0), "M": g.node("TextureCoordinate", coordinate_index=1), "C": g.node("VertexColor"), "A": (g.node("VertexColor"), "A"),
            "D": g.node("PixelDepth"), "Up": g.node("VertexNormalWS"), "Any": g.node("PerInstanceRandom"), "Wet": g.shared("Wet"),
            "Noise": picture_object(g, "Noise", "/Game/Textures/T_Noise"), "Drops": picture_object(g, "Drops", "/Game/Textures/T_Drops")}


def make_paint():
    g = neon.Graph(f"{MATERIALS}/M_PropPaint")
    inputs = read_inputs(g)
    inputs["Own"] = g.node("PerInstanceCustomData3Vector", data_index=0, const_default_value=unreal.LinearColor(1, 1, 1, 1))
    c = g.code(START + """
bool own = M.y > 1.5;
float3 color = C.rgb * C.rgb * (own ? Own : 1);
float rough = M.x, metal = own ? M.y - 2 : M.y;
// Dirt runs down in streaks and collects in spots.
float dirt = saturate((spots.g * 0.55 + runs.g * 0.6 - 0.47) * 2.4) * A;
color = lerp(color * (0.86 + 0.28 * spots.r), float3(0.030, 0.026, 0.021), dirt * 0.8);
rough = lerp(saturate(rough + (spots.b - 0.5) * 0.12), 0.8, dirt * 0.6);
metal *= 1 - 0.7 * dirt;
""" + RAIN + """
Nrm = normalize(float3((drop.rg * 2 - 1) * beads * 0.8, 1));
return color;
""", inputs, 3, {"Rough": 1, "Metal": 1, "Nrm": 3})
    g.set(BASE_COLOR=c, ROUGHNESS=(c, "Rough"), METALLIC=(c, "Metal"), NORMAL=(c, "Nrm"))
    g.save()


def make_glow():
    g = neon.Graph(f"{MATERIALS}/M_PropGlow")
    c = g.code("""
float3 color = C.rgb * C.rgb;
// 1: blinks once a second, 2: a tube that is about to die
float slow = step(0.5, frac(T * 0.9 + Any)), tick = N.hash1(floor(T * 14) + Any * 91), broken = tick > 0.93 ? 0.15 : (N.noise(float2(T * 0.7, Any * 50)) > 0.72 && tick > 0.4 ? 0.3 : 1);
float on = M.y < 0.5 ? 1 : (M.y < 1.5 ? slow : broken);
Glow = color * M.x * on * Power;
return color * 0.25;
""", {"C": g.node("VertexColor"), "M": g.node("TextureCoordinate", coordinate_index=1), "T": g.node("Time"), "Any": g.node("PerInstanceRandom"), "Power": g.shared("Power")}, 3, {"Glow": 3})
    g.set(BASE_COLOR=c, EMISSIVE_COLOR=(c, "Glow"), ROUGHNESS=0.25)
    g.save()


def make_art():
    g = neon.Graph(f"{MATERIALS}/M_PropArt")
    c = g.code("""
float4 p = N.look(Art, ArtSampler, UV);
float3 color = p.rgb * C.rgb;
float glow = saturate(p.a - 0.012) * M.x;
Glow = color * glow * Power;
Rough = lerp(M.y, M.y * 0.4 + 0.05, Wet * saturate(0.5 + 0.5 * Up.z));
return color * (glow > 0 ? 0.35 : 0.8);
""", {"UV": g.node("TextureCoordinate", coordinate_index=0), "M": g.node("TextureCoordinate", coordinate_index=1), "C": g.node("VertexColor"), "Up": g.node("VertexNormalWS"),
             "Wet": g.shared("Wet"), "Power": g.shared("Power"), "Art": picture_object(g, "Art", f"{PROPS}/T_PropArt", color=True)}, 3, {"Glow": 3, "Rough": 1})
    g.set(BASE_COLOR=c, EMISSIVE_COLOR=(c, "Glow"), ROUGHNESS=(c, "Rough"))
    g.save()


def make_leaf():
    """Leaves are real shapes, so the material stays opaque. Light from behind shines through them."""
    g = neon.Graph(f"{MATERIALS}/M_PropLeaf", shading="leaf", two_sided=True)
    c = g.code("""
float3 color = C.rgb * C.rgb;
// Veins and a brown edge
float vein = 0.85 + 0.15 * sin(UV.x * 60) * saturate(1.5 - D / 400);
color *= vein;
Through = color * float3(0.75, 0.7, 0.35);
Rough = lerp(0.6, 0.27, Wet);
return color * 0.85;
""", {"C": g.node("VertexColor"), "UV": g.node("TextureCoordinate", coordinate_index=0), "D": g.node("PixelDepth"), "Wet": g.shared("Wet")}, 3, {"Through": 3, "Rough": 1})
    g.set(BASE_COLOR=c, SUBSURFACE_COLOR=(c, "Through"), ROUGHNESS=(c, "Rough"))
    g.save()


def make_stairs():
    """Stairs that lead down, although the ground has no hole: every point of this flat sheet follows the ray from the camera to the
    steps and walls behind it. UV = place in the mesh in meters (x, y), M = where the stairs begin (x), half their width"""
    g = neon.Graph(f"{MATERIALS}/M_PropStairs", shading="unlit")
    view = g.node("Transform", {"": g.node("CameraVectorWS")}, transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD, transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_INSTANCE)
    c = g.code("""
const float run = 0.3, rise = 0.165, deep = 4.4;
float slope = rise / run;
float3 d = -normalize(V), p = float3(UV, 0);
d.z = min(d.z, -0.03);
float wall = ((d.y > 0 ? M.y : -M.y) - p.y) / (abs(d.y) < 1e-4 ? 1e-4 : d.y);
float down = slope * d.x - d.z;
float t = down > 1e-3 ? slope * (M.x - p.x) / down : 1e3;
float ground = -deep / d.z;
float3 color = 0;
float light = 1;
if (min(t, ground) < wall)
{
	if (t < ground)
	{
		// Walk down step by step until the ray lands on one.
		float i = floor((M.x - p.x - t * d.x) / run), along = 0.5;
		[loop] for (int k = 0; k < 8; k++)
		{
			t = -(i + 1) * rise / d.z;
			along = (M.x - p.x - t * d.x) / run - i;
			if (along <= 1) break;
			i++;
		}
		bool riser = along < 0;
		float side = p.y + t * d.y;
		color = riser ? 0.16 : lerp(0.30, 0.38, N.hash(float2(i, floor(side / 0.6))));
		if (!riser && along > 0.80) color = float3(0.75, 0.52, 0.05) * (frac(side * 12) < 0.12 ? 0.3 : 1);
		light = (0.45 + 0.55 * saturate(along * 1.6)) * saturate(0.35 + (M.y - abs(side)) * 1.6);
	}
	else
	{
		t = ground;
		float2 q = p.xy + t * d.xy;
		float2 tile = abs(frac(q / 0.4) - 0.5);
		color = 0.42 * (max(tile.x, tile.y) > 0.485 ? 0.6 : 1);
		light = 1.25;
	}
}
else
{
	t = wall;
	float3 q = p + t * d;
	float high = q.z + slope * (M.x - q.x);  // above the line of the steps
	float2 tile = abs(frac(float2(q.x / 0.2, q.z / 0.1)) - 0.5);
	color = float3(0.62, 0.64, 0.60) * (tile.x > 0.485 || tile.y > 0.47 ? 0.62 : 1);
	if (abs(high - 0.95) < 0.028) color = 0.85;          // rail
	else if (abs(high - 0.87) < 0.05) color *= 0.45;      // and its shadow
	if (abs(high - 1.45) < 0.07) color = float3(0.85, 0.60, 0.03);
	light = 0.62 + 0.5 * saturate(high * 0.5);
}
// Lamps hang above the stairs every 3 m, the passage at the end is bright.
float3 q = p + t * d;
light *= 0.62 + 0.38 * cos(q.x * 2.1) + 0.25 * saturate(-q.z / deep);
return color * light * float3(1.0, 0.95, 0.84) * 1.5 * Power;
""", {"UV": g.node("TextureCoordinate", coordinate_index=0), "M": g.node("TextureCoordinate", coordinate_index=1), "V": view, "Power": g.shared("Power")}, 3)
    g.set(EMISSIVE_COLOR=c)
    g.save()


def make_steam():
    """Warm air from the sewers. UV runs from the top left, M.x tells the sheets apart."""
    g = neon.Graph(f"{MATERIALS}/M_PropSteam", blend="translucent", shading="unlit", two_sided=True)
    c = g.code("""
float up = 1 - UV.y;
float x = UV.x - 0.5 + (N.noise(float2(up * 2.2 - T * 0.5, Any * 40 + M.x * 9)) - 0.5) * 0.7 * up;
float body = saturate(1 - abs(x) / lerp(0.12, 0.46, up));
float puffs = N.clouds(float2(x * 3.1 + M.x * 5 + Any * 30, up * 2.7 - T * 0.55)) * 0.65 + N.clouds(float2(x * 6 + 3, up * 5 - T * 0.9 + M.x * 7)) * 0.35;
float flat_on = saturate(abs(dot(Nm, V)) * 1.8 - 0.25);
Thick = body * saturate(puffs * 1.9 - 0.45 - up * 0.35) * saturate(up * 9) * saturate((1 - up) * 1.7) * flat_on * 0.42 * saturate(D / 220 - 0.3);
return float3(0.17, 0.175, 0.19) * (0.35 + 0.65 * Power);
""", {"UV": g.node("TextureCoordinate", coordinate_index=0), "M": g.node("TextureCoordinate", coordinate_index=1), "T": g.node("Time"), "Any": g.node("PerInstanceRandom"), "Nm": g.node("VertexNormalWS"),
             "V": g.node("CameraVectorWS"), "D": g.node("PixelDepth"), "Power": g.shared("Power")}, 3, {"Thick": 1})
    soft = g.node("DepthFade", {"Opacity": (c, "Thick")}, fade_distance_default=40.0)
    g.set(EMISSIVE_COLOR=c, OPACITY=soft)
    g.save()


def make_lamps():
    """Traffic lights and the light of the power box"""
    g = neon.Graph(f"{MATERIALS}/M_PropLamp")
    data = g.node("VectorParameter", parameter_name="Lit", use_custom_primitive_data=True, primitive_data_index=0, default_value=unreal.LinearColor(0, 0, 0, 0))
    copy = g.node("PerInstanceCustomData3Vector", data_index=0, const_default_value=unreal.LinearColor(0, 0, 0, 0))
    which = g.value("Which", (1, 0, 0, 0))
    c = g.code("""
float on = saturate(On + dot(float4(Lit.rgb, LitA), float4(Which.rgb, WhichA)) + dot(Copy, Which.rgb)) * Power;
// Close up you see the single LEDs.
float close = saturate(1.5 - D / 900);
float dots = lerp(1, smoothstep(0.5, 0.25, length(frac(UV * 17) - 0.5)) * 2.2, close);
Glow = Color * Strength * on * dots;
return lerp(0.03, Color * 0.12, 0.5);
""", {"On": g.value("On", 0), "Lit": data, "LitA": (data, "A"), "Which": which, "WhichA": (which, "A"), "Copy": copy, "Color": g.value("Color", (1, 0, 0)), "Strength": g.value("Strength", 14),
             "Power": g.shared("Power"), "UV": g.node("TextureCoordinate", coordinate_index=0), "D": g.node("PixelDepth")}, 3, {"Glow": 3})
    g.set(BASE_COLOR=c, EMISSIVE_COLOR=(c, "Glow"), ROUGHNESS=0.12)
    g.save()
    for name, color, which in (("M_LampRed", (1.0, 0.035, 0.02), (1, 0, 0, 0)), ("M_LampYellow", (1.0, 0.42, 0.02), (0, 1, 0, 0)), ("M_LampGreen", (0.03, 0.95, 0.55), (0, 0, 1, 0)), ("M_PowerLamp", (0.05, 1.0, 0.25), (0, 0, 0, 1))):
        neon.make_instance(f"{MATERIALS}/{name}", f"{MATERIALS}/M_PropLamp", {"Color": (*color, 1), "Which": which, "On": 0, "Strength": 14})


def make_model_materials(pictures):
    g = neon.Graph(f"{MATERIALS}/M_Prop")
    inputs = read_inputs(g)
    first = sorted(pictures)[0]
    uv = inputs["UV"]
    inputs["Base"] = g.picture("Color", f"{PROPS}/T_{first}_c", uv)
    inputs["Masks"] = g.picture("Masks", f"{PROPS}/T_{first}_m", uv, "mask")
    inputs["Bump"] = g.picture("Normal", f"{PROPS}/T_{first}_n", uv, "normal")
    inputs["Tint"] = g.value("Tint", (1, 1, 1))
    c = g.code(START + """
float3 color = Base * Tint.rgb;
float rough = Masks.g, metal = Masks.b;
""" + RAIN + """
Shade = Masks.r;
Nrm = normalize(float3(Bump.xy * (1 - 0.3 * film) + (drop.rg * 2 - 1) * beads * 0.6, Bump.z));
return color;
""", inputs, 3, {"Rough": 1, "Metal": 1, "Nrm": 3, "Shade": 1})
    g.set(BASE_COLOR=c, ROUGHNESS=(c, "Rough"), METALLIC=(c, "Metal"), NORMAL=(c, "Nrm"), AMBIENT_OCCLUSION=(c, "Shade"))
    g.save()
    for name in pictures:
        neon.make_instance(f"{MATERIALS}/M_Prop_{name}", f"{MATERIALS}/M_Prop", pictures={"Color": f"{PROPS}/T_{name}_c", "Masks": f"{PROPS}/T_{name}_m", "Normal": f"{PROPS}/T_{name}_n"})


def import_pictures(pictures):
    neon.import_texture(f"{BUILD}/props_art.png", f"{PROPS}/T_PropArt", "color", tile=False)
    for name, files in pictures.items():
        for key, kind in (("color", "color"), ("normal", "normal"), ("masks", "mask")):
            # Small things never fill the screen, so half the size is enough.
            neon.import_texture(files[key], f"{PROPS}/T_{name}_{'m' if key == 'masks' else key[0]}", kind, files["size"])


def import_props(meshes, wanted):
    for name, about in meshes.items():
        if wanted and name not in wanted:
            continue
        mesh = neon.import_mesh(f"{BUILD}/meshes/{name}.glb", f"{PROPS}/{name}", nanite=about.get("nanite", True), ray_triangles=about["ray"])
        boxes = []
        for x, y, z, sx, sy, sz in about["solid"]:
            box = unreal.KBoxElem()
            box.set_editor_property("center", unreal.Vector(x * 100, y * 100, (z + sz / 2) * 100))
            for key, size in (("x", sx), ("y", sy), ("z", sz)):
                box.set_editor_property(key, size * 100)
            boxes.append(box)
        shapes = unreal.KAggregateGeom()
        shapes.set_editor_property("box_elems", boxes)
        body = mesh.get_editor_property("body_setup")
        body.set_editor_property("agg_geom", shapes)
        mesh.set_editor_property("customized_collision", True)
        mesh.set_editor_property("support_ray_tracing", about["ray"] > 0)
        neon.require(neon.assets.save_loaded_asset(mesh, False), f"save {name}")
        got = mesh.get_bounding_box()
        size = [round(v, 2) for v in ((got.max.x - got.min.x) / 100, (got.max.y - got.min.y) / 100, (got.max.z - got.min.z) / 100)]
        good = all(abs(a - (h - l)) < 0.02 for a, h, l in zip(size, about["high"], about["low"]))
        print(f"{name}: {size} m, {mesh.get_num_triangles(0)} triangles for rays, {len(boxes)} boxes" + ("" if good else "  WRONG SIZE"))


def main():
    with open(f"{BUILD}/meshes.json") as f:
        plan = json.load(f)
    wanted = os.environ.get("PROPS", "").split()
    if not wanted or "pictures" in wanted:
        import_pictures(plan["pictures"])
    if not wanted or "materials" in wanted:
        make_paint()
        make_glow()
        make_art()
        make_leaf()
        make_stairs()
        make_steam()
        make_lamps()
        make_model_materials(plan["pictures"])
        print("made the materials")
    if not wanted or set(wanted) - {"pictures", "materials"}:
        import_props(plan["meshes"], wanted)
    print("PROPS_DONE")


main()
