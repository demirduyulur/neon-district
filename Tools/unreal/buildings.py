"""Materials and meshes of all buildings, from the files that Tools/city/buildings.py writes. See there how to run both.

Only meshes that changed are imported again. -NeonOnly=materials or -NeonOnly=SM_Building_0573 limits what's done.
"""
import hashlib
import json
import os
import re
import sys
import time

import unreal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import neon

BUILD = os.path.expanduser("~/UnrealProjects/neon-assets/build/buildings")
FOLDER = "/Game/City/Buildings"
GRIME = "/Game/City/Buildings/T_Grime"


def tables():
    """The window layout of each style and the words in the texture as HLSL constants"""
    with open(f"{BUILD}/styles.json") as f:
        data = json.load(f)
    styles = data["styles"]
    kind = [(s["kinds"][0], s["kinds"][0] + s["kinds"][1]) for s in styles]
    rows = {"RECT": [s["rect"] for s in styles], "PANE": [(*s["panes"], s["frame"], s["recess"]) for s in styles], "ROOM": [(s["rooms"], s["depth"], s["lit"], s["skin"]) for s in styles], "KIND": kind, "WORD": data["words"]}
    return "\n".join(f"static const float{len(v[0])} {name}[{len(v)}] = {{" + ", ".join(f"float{len(r)}({', '.join(f'{x:.4g}' for x in r)})" for r in v) + "};" for name, v in rows.items())


# Rain and clouds glow above a city: pink on the side of the crossing, a cold rest from everywhere. Without it, everything above
# the signs would be black. Both materials put this in front of their code.
CITY = """
struct CityLight
{
	float3 glow(float3 P, float3 n, float power)
	{
		float away = length(P.xy) * 0.01;
		float side = saturate(0.45 - 0.55 * dot(n.xy, P.xy) * 0.01 / max(away, 1));
		return (float3(0.030, 0.034, 0.052) * (0.8 + 0.4 * n.z) + float3(0.150, 0.062, 0.110) * side * exp(-away / 260)) * (0.12 + 0.88 * power);
	}
};
CityLight City;
"""


def facade(path, glass):
    g = neon.Graph(path, tangent_space_normal=False)
    with open(os.path.join(neon.HERE, "facade.hlsl")) as f:
        source = f.read()
    color = g.node("VertexColor")
    tint = g.node("AppendVector", {"A": color, "B": (color, "A")})
    grime = g.node("TextureObjectParameter", parameter_name="Grime", texture=neon.require(unreal.load_asset(GRIME), "find T_Grime"), sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    inputs = {"UV": g.node("TextureCoordinate", coordinate_index=0), "Ids": g.node("TextureCoordinate", coordinate_index=1), "Tint": tint, "P": g.node("WorldPosition"), "Nw": g.node("VertexNormalWS"),
              "V": g.node("CameraVectorWS"), "Dist": g.node("PixelDepth"), "T": g.node("Time"), "Pw": g.shared("Power"), "Wet": g.shared("Wet"), "Grime": grime}
    outputs = {"Glow": 3, "Rough": 1, "Metal": 1, "Nrm": 3}
    full = g.code(f"#define RAY 0\n{CITY}{tables()}\n{source}\n#undef RAY", inputs, 3, outputs, "Facade")
    # Rays that hit a facade only need its colors.
    cheap = g.code(f"#define RAY 1\n{CITY}{tables()}\n{source}\n#undef RAY", inputs, 3, outputs, "Facade for rays")
    pins = {}
    for pin, out in (("BASE_COLOR", ""), ("EMISSIVE_COLOR", "Glow"), ("ROUGHNESS", "Rough"), ("METALLIC", "Metal"), ("NORMAL", "Nrm")):
        pins[pin] = g.node("RayTracingQualitySwitch", {"Normal": (full, out), "RayTraced": (cheap, out)})
    g.set(SPECULAR=0.9 if glass else 0.55, **pins)
    g.save()


def parts(path):
    """Roofs and everything small: UV1.x roughness (metal below 0.5), UV1.y glow, above 0.9 it blinks like a warning light"""
    g = neon.Graph(path, tangent_space_normal=False)
    grime = g.node("TextureObjectParameter", parameter_name="Grime", texture=neon.require(unreal.load_asset(GRIME), "find T_Grime"), sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    color = g.node("VertexColor")
    inputs = {"Ids": g.node("TextureCoordinate", coordinate_index=1), "Tint": g.node("AppendVector", {"A": color, "B": (color, "A")}), "P": g.node("WorldPosition"), "Nw": g.node("VertexNormalWS"),
              "Dist": g.node("PixelDepth"), "T": g.node("Time"), "Pw": g.shared("Power"), "Wet": g.shared("Wet"), "Grime": grime}
    code = g.code(CITY + """
float3 n = normalize(Nw);
float level = saturate(n.z * 4 - 3);
float2 m = P.xy * 0.01 + P.z * 0.0037;
float lod = log2(Dist * 0.01 * 0.0014 * 1024 / 6);
float4 fine = Texture2DSampleLevel(Grime, GrimeSampler, (level > 0.5 ? m : float2(m.x + m.y, P.z * 0.01)) / 6, lod);
float4 broad = Texture2DSampleLevel(Grime, GrimeSampler, m / 31, max(lod - 2.4, 0));
float3 c = Tint.rgb * (0.7 + 0.6 * fine.r) * lerp(1, 0.55 + 0.7 * broad.b, Tint.a);
float dull = step(0.5, Ids.x);
// Water stands on flat roofs.
float puddle = level * smoothstep(0.80, 0.95, Ids.x) * smoothstep(0.47, 0.60, broad.b) * Wet;
Rough = lerp(Ids.x * lerp(1, 0.75, Wet) + (fine.r - 0.5) * 0.2, 0.03, puddle);
Metal = (1 - dull) * 0.7;
Nrm = n;
float warn = step(0.9, Ids.y);
float beat = warn > 0.5 ? 0.15 + 0.85 * smoothstep(0.2, 0.7, sin(T * 2.1 + dot(P.xy, 0.0007))) : 1;
c = lerp(c * (1 - 0.25 * Wet), c * 0.25, puddle);
Glow = Ids.y > 0.001 ? Tint.rgb * Ids.y * 20 * beat * lerp(Pw, 1, warn * 0.5) : c * City.glow(P, n, Pw);
return Ids.y > 0.001 ? 0.02 : c;
""", inputs, 3, {"Glow": 3, "Rough": 1, "Metal": 1, "Nrm": 3}, "Roof")
    g.set(BASE_COLOR=code, EMISSIVE_COLOR=(code, "Glow"), ROUGHNESS=(code, "Rough"), METALLIC=(code, "Metal"), NORMAL=(code, "Nrm"))
    g.save()


def main():
    t = time.time()
    only = re.search(r"-NeonOnly=(\S+)", unreal.SystemLibrary.get_command_line())
    only = only.group(1) if only else ""
    neon.make_switches()
    if only in ("", "materials"):
        neon.import_texture(f"{BUILD}/grime.png", GRIME, "mask")
        facade("/Game/Materials/M_Facade", False)
        facade("/Game/Materials/M_GlassTower", True)
        parts("/Game/Materials/M_Roof")
        print("materials %.0f s" % (time.time() - t))
    if only == "materials":
        return
    with open(f"{BUILD}/meshes.json") as f:
        wanted = json.load(f)
    memory = f"{BUILD}/imported.json"
    known = json.load(open(memory)) if os.path.exists(memory) else {}
    fresh = 0
    for m in wanted:
        if only and m["name"] != only:
            continue
        path = f"{FOLDER}/{m['name']}"
        # Rails and pipes would only cost ray tracing time, so rays don't see them and the copy for rays stays tiny.
        settings = {"collision": "exact" if m["solid"] else False, "full_uvs": m["rays"], "ray_triangles": 1.0 if m["rays"] else 0.02}
        with open(f"{BUILD}/{m['file']}", "rb") as f:
            stamp = hashlib.md5(f.read()).hexdigest() + json.dumps(settings)
        if known.get(m["name"]) == stamp and neon.assets.does_asset_exist(path):
            continue
        mesh = neon.import_mesh(f"{BUILD}/{m['file']}", path, **settings)
        mesh.set_editor_property("support_ray_tracing", m["rays"])
        # Without this, Unreal prepares collision for every triangle, even if nothing ever touches it.
        mesh.get_editor_property("body_setup").set_editor_property("never_needs_cooked_collision_data", not m["solid"])
        neon.require(neon.assets.save_loaded_asset(mesh, False), f"save {path}")
        known[m["name"]] = stamp
        fresh += 1
        if fresh % 40 == 0:
            with open(memory, "w") as f:
                json.dump(known, f)
            unreal.SystemLibrary.collect_garbage()
            print("meshes", fresh, "%.0f s" % (time.time() - t))
    with open(memory, "w") as f:
        json.dump(known, f)
    if not only:
        os.replace(f"{BUILD}/placement.json", f"{BUILD}/place.json")
        names = {m["name"] for m in wanted}
        for path in neon.assets.list_assets(FOLDER, False):
            name = path.rsplit("/", 1)[1].split(".")[0]
            if name.startswith("SM_") and name not in names:
                neon.assets.delete_asset(path)
    print("done: imported", fresh, "of", len(wanted), "meshes, %.0f s" % (time.time() - t))


main()
