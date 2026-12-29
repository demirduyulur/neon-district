"""Imports the shops: pictures, materials and meshes. Run it inside Unreal after Tools/city/shop_art.py and Tools/city/shops.py:

    ue_python Tools/unreal/shops.py shops.log                          everything, about 8 minutes
    SHOPS="textures materials" ue_python Tools/unreal/shops.py ...     only some steps: textures materials meshes test

test imports the shops from `shops.py --kinds` (one of each kind) and builds the map /Game/Lab/shops/L_Shops with them.

M_ShopGoods, M_ShopPrints   things and prints from a picture. M_ShopPrints is M_ShopGoods with another picture.
M_ShopWall, M_ShopFloor     plaster, tiles, concrete, bricks, stone, cloth. Which one: vertex alpha.
M_ShopMetal, M_ShopWood     alpha 1: bare metal, rough boards
M_ShopSign                  names from distance fields, see sign_numbers() in Tools/city/shops.py
M_ShopLight                 everything that glows. Color from the tint, strength from UV1.y.
M_ShopGlass                 cheap glass: no light and no reflection rays, a painted reflection of a neon street instead
M_ShopSteam                 steam above the doors of ramen shops
M_ShopBlock                 invisible, only keeps people out of open entrances
All others take the light of the ceiling lamps from UV1.y (0 to 1), worked out by shops.py. So a room needs no real lamps.
"""
import json
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import unreal

import look
import neon

BUILD = os.path.expanduser("~/UnrealProjects/neon-assets/build/shops")
GAME = "/Game/City/Shops"
ROOM = 1.7  # glow of a white wall right below the lamps of a shop
GLOW = 16.0  # glow of UV1.y = 1 on lamps and signs
RAY_TRIANGLES = 700_000  # of all shops together, before close ones get more and distant ones less


def textures():
    neon.import_texture(f"{BUILD}/goods.png", f"{GAME}/T_ShopGoods", "color")
    neon.import_texture(f"{BUILD}/prints.png", f"{GAME}/T_ShopPrints", "color")
    # Two channels that don't disturb each other: the format for normal maps, but without making the numbers fit to each other
    texture = neon.import_texture(f"{BUILD}/names.png", f"{GAME}/T_ShopNames", "normal")
    texture.set_editor_property("normalize_normals", False)
    neon.require(neon.assets.save_loaded_asset(texture, False), "save T_ShopNames")


def inputs(g, **more):
    """What the meshes bring, see shops.py"""
    color = g.node("VertexColor")
    return {"UV": g.node("TextureCoordinate", coordinate_index=0), "ID": g.node("TextureCoordinate", coordinate_index=1), "C": color, "A": (color, "A"), "Pw": g.shared("Power"), **more}


def finish(g, code, pins, metal=None):
    """The code returns the color and sets Rough and Glow."""
    outputs = {"Rough": 1, "Glow": 3}
    if metal:
        outputs["Metal"] = 1
    out = g.code(code, pins, 3, outputs)
    g.set(BASE_COLOR=out, ROUGHNESS=(out, "Rough"), EMISSIVE_COLOR=(out, "Glow"))
    if metal:
        g.set(METALLIC=(out, "Metal"))
    g.save()


def goods():
    g = neon.Graph("/Game/Materials/M_ShopGoods")
    picture = g.picture("Picture", f"{GAME}/T_ShopGoods", g.node("TextureCoordinate", coordinate_index=0))
    finish(g, f"""
	float3 c = T * C;
	Rough = 0.42;
	Glow = c * ID.y * {ROOM} * Pw;
	return c * 0.8;""", inputs(g, T=picture))
    neon.make_instance("/Game/Materials/M_ShopPrints", "/Game/Materials/M_ShopGoods", pictures={"Picture": f"{GAME}/T_ShopPrints"})


def wall():
    g = neon.Graph("/Game/Materials/M_ShopWall")
    finish(g, f"""
	int style = int(A * 5 + 0.5);
	float far = saturate(1.4 - D / 2600);
	float3 c = C;
	Rough = 0.62;
	float grain = N.noise(UV * 3.1 + ID.x * 40);
	[branch] if (style == 5) // cloth, plastic, everything without a pattern
	{{
		Rough = 0.75;
		c *= 0.94 + 0.12 * N.noise(UV * 38);
	}}
	else if (style == 1 || style == 3) // tiles of 10 cm, bricks of 21 x 6.5 cm
	{{
		float2 size = style == 1 ? float2(0.1, 0.1) : float2(0.21, 0.065);
		float2 q = UV / size;
		q.x += style == 3 ? 0.5 * fmod(abs(floor(q.y)), 2) : 0;
		float2 cell = floor(q), f = abs(frac(q) - 0.5);
		float w = max(fwidth(UV.x) + fwidth(UV.y), 0.0005);
		float gap = saturate(max((f.x - 0.5) * size.x, (f.y - 0.5) * size.y) / w + 0.0035 / w + 0.5) * far;
		float h = N.hash(cell);
		c *= style == 1 ? 0.9 + 0.16 * h : 0.65 + 0.7 * h;
		c = lerp(c, style == 1 ? C * 0.35 + 0.03 : float3(0.16, 0.15, 0.14), gap);
		Rough = style == 1 ? lerp(0.24 + 0.1 * h, 0.8, gap) : 0.82;
	}}
	else if (style == 2) // concrete
	{{
		float2 f = abs(frac(UV / float2(0.9, 0.9)) - 0.5) * 0.9;
		c *= 0.72 + 0.4 * grain + 0.2 * (N.noise(UV * 17) - 0.5) * far;
		c *= 1 - 0.35 * saturate(1 - (0.45 - max(f.x, f.y)) / 0.006) * far;
		c *= 1 - 0.5 * saturate(1.6 - length(f - 0.28) / 0.012) * far;
		Rough = 0.8;
	}}
	else if (style == 4) // stone slabs of 60 x 90 cm
	{{
		float2 q = UV / float2(0.6, 0.9);
		float2 cell = floor(q), f = abs(frac(q) - 0.5);
		float vein = abs(N.noise(UV * float2(2.2, 3.4) + N.noise(UV * 5) * 1.3 + cell * 3.7) - 0.5);
		c *= 0.8 + 0.3 * N.hash(cell) + 0.25 * saturate(1 - vein * 14);
		c *= 1 - 0.7 * saturate(1 - min((0.5 - f.x) * 0.6, (0.5 - f.y) * 0.9) / 0.004) * far;
		Rough = 0.22;
	}}
	else c *= 0.9 + 0.14 * grain;
	if (ID.y < 0.01) // outside: dirt near the ground, streaks of rain
	{{
		float low = saturate(1 - abs(UV.y) / 0.55);
		c *= 1 - 0.6 * low * (0.4 + grain) - 0.35 * saturate(N.noise(float2(UV.x * 16, UV.y * 0.9)) * 2 - 1);
		Rough = lerp(Rough, 0.18, saturate(low * 0.8 + 0.35) * Wet);
	}}
	Glow = c * ID.y * {ROOM} * Pw;
	return c;""", inputs(g, D=g.node("PixelDepth"), Wet=g.shared("Wet")))


def floor():
    g = neon.Graph("/Game/Materials/M_ShopFloor")
    finish(g, f"""
	int style = int(A * 4 + 0.5);
	float3 c = C;
	float2 size = style == 0 ? float2(0.6, 0.6) : style == 1 ? float2(0.3, 0.3) : style == 2 ? float2(1.4, 0.14) : style == 3 ? float2(0.9, 0.9) : float2(4, 4);
	float2 q = UV / size;
	q.x += style == 2 ? N.hash1(floor(q.y)) : 0;
	float2 cell = floor(q), f = 0.5 - abs(frac(q) - 0.5);
	float gap = saturate(1.2 - min(f.x * size.x, f.y * size.y) / 0.004) * saturate(1.3 - D / 1500);
	float h = N.hash(cell);
	c *= (style == 2 ? 0.7 + 0.5 * h + 0.25 * N.noise(UV * float2(3, 60)) : 0.93 + 0.1 * h) * (1 - 0.5 * gap);
	c *= style == 3 ? 0.85 + 0.4 * saturate(1 - 12 * abs(N.noise(UV * 3 + N.noise(UV * 7)) - 0.5)) : style == 4 ? 0.7 + 0.5 * N.clouds(UV * 2) : 1;
	Rough = style == 4 ? 0.7 : style == 2 ? 0.45 : 0.2 + 0.5 * gap;
	Glow = c * ID.y * {ROOM} * Pw;
	return c;""", inputs(g, D=g.node("PixelDepth")))


def metal():
    g = neon.Graph("/Game/Materials/M_ShopMetal")
    finish(g, f"""
	float3 c = C;
	float bare = step(0.5, A);
	float smudge = N.noise(UV * 7 + ID.x * 9);
	c *= 0.93 + 0.1 * smudge;
	Metal = bare;
	Rough = lerp(0.42, 0.24, bare) + 0.14 * smudge;
	Glow = c * ID.y * {ROOM} * lerp(1, 0.6, bare) * Pw;
	return c;""", inputs(g), metal=True)


def wood():
    g = neon.Graph("/Game/Materials/M_ShopWood")
    finish(g, f"""
	float3 c = C;
	float2 q = UV.yx;
	float boards = step(0.5, A);
	float across = q.y / 0.13, plank = floor(across) * boards;
	float h = N.hash1(plank * 3.7 + 1.3 + floor(ID.x * 7));
	float grain = N.noise(float2(q.x * 2.4 + h * 30, q.y * 46 + N.noise(q * float2(1.2, 7) + h * 9) * 2.4));
	c *= 0.62 + 0.62 * grain + (h - 0.5) * 0.3 * boards;
	float edge = min(frac(across), 1 - frac(across)) * 0.13;
	c *= 1 - 0.75 * boards * saturate(1.2 - edge / 0.004);
	Rough = 0.5 + 0.2 * grain;
	Glow = c * ID.y * {ROOM} * Pw;
	return c;""", inputs(g))


def light():
    g = neon.Graph("/Game/Materials/M_ShopLight")
    pins = inputs(g, T=g.node("Time"))
    glow = g.code(f"""
	float strong = ID.y * {GLOW};
	if (ID.x > 0.75) // lamps that run around a door
		strong *= 0.35 + 0.65 * smoothstep(0.25, 0.4, abs(frac((UV.x + UV.y) * 1.4 - T * 0.8) - 0.5));
	else if (ID.x > 0.25) // a tube that is about to die
		strong *= 1 - 0.85 * step(0.7, N.noise(float2(T * 0.4 + ID.x * 90, 3))) * step(0.45, N.hash1(floor(T * 21)));
	// A strong tube burns out to white in the middle of its color, like a real one
	return lerp(C, dot(C, float3(0.3, 0.5, 0.2)), saturate(strong / 60)) * strong * Pw;""", pins, 3)
    g.set(BASE_COLOR=g.code("return C * 0.3;", {"C": pins["C"]}, 3), ROUGHNESS=0.5, EMISSIVE_COLOR=glow)
    g.save()


def sign():
    g = neon.Graph("/Game/Materials/M_ShopSign")
    names = g.node("TextureObjectParameter", parameter_name="Names", group="Pictures", texture=neon.require(unreal.load_asset(f"{GAME}/T_ShopNames"), "find T_ShopNames"),
                   sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    finish(g, f"""
	// Ground color: red, green and blue in 5, 6 and 5 bits
	float bits = round(A * 255) * 256 + round(ID.x * 255);
	float3 ground = pow(float3(floor(bits / 2048) / 31, fmod(floor(bits / 32), 64) / 63, fmod(bits, 32) / 31), 2.2);
	int mode = int(ID.y);
	float strong = frac(ID.y) * {GLOW};
	// One of twelve neon signs has a bad contact
	if (mode == 1 && N.hash(C.rg * 37 + C.b * 11 + Where.xy * 0.013) > 0.92)
		strong *= 1 - 0.8 * step(0.66, N.noise(float2(T * 0.5, Where.x * 0.01))) * step(0.4, N.hash1(floor(T * 19)));
	float2 at = UV, dx = ddx(UV) * exp2(View.MaterialTextureMipBias), dy = ddy(UV) * exp2(View.MaterialTextureMipBias);
	float2 led = float2(UV.x + T * 0.035, UV.y) * 2048 / 3;
	if (mode == 4) // running text: always the middle of a lamp, so that whole lamps go on and off
		at = float2(1 + frac((floor(led.x) + 0.5) * 3 / 2048), (floor(led.y) + 0.5) * 3 / 2048);
	float2 both = Tex.SampleGrad(TexSampler, at, dx, dy).rg;
	float d = at.x >= 1 ? both.y : both.x; // 0.5 is the edge of a letter, 0.0625 per pixel of the picture
	float w = max(fwidth(d), 0.004);
	float letter = saturate((d - 0.5) / w + 0.5);
	float3 c = lerp(ground, C, letter);
	Rough = 0.35;
	Glow = c * strong;
	if (mode == 1) // glass tubes along the edges of the letters, with their light on the board
	{{
		float tube = saturate((0.055 - abs(d - 0.57)) / w + 0.5);
		float halo = saturate(1 - abs(d - 0.57) * 2.2);
		c = ground;
		Glow = C * strong * (tube * 1.6 + halo * halo * 0.22) + tube * strong * 0.25;
	}}
	else if (mode == 2) // solid letters in front of the board, lit from behind
	{{
		float halo = saturate(d * 2);
		Glow = C * strong * lerp(halo * halo * halo * 1.1, 0.35, letter);
	}}
	else if (mode == 3) // painted, lit by small lamps from above
		Glow = c * frac(ID.y) * 1.6;
	else if (mode == 4)
	{{
		float fine = fwidth(led.y);
		float lamp = lerp(saturate((0.4 - length(frac(led) - 0.5)) / max(fine, 0.1) + 0.5), 0.5, saturate(fine * 1.5 - 0.4));
		c = 0.01;
		Glow = C * strong * lamp * (smoothstep(0.35, 0.65, d) + 0.004);
	}}
	Glow *= Pw;
	return c * 0.7;""", inputs(g, Tex=names, T=g.node("Time"), Where=g.node("ObjectPositionWS")))


def glass():
    g = neon.Graph("/Game/Materials/M_ShopGlass", blend="translucent", shading="unlit", two_sided=True)
    color = g.node("VertexColor")
    pins = {"V": g.node("CameraVectorWS"), "Nm": g.node("VertexNormalWS"), "P": g.node("WorldPosition"), "D": g.node("PixelDepth"), "UV": g.node("TextureCoordinate", coordinate_index=0),
            "ID": g.node("TextureCoordinate", coordinate_index=1), "C": color, "A": (color, "A"), "Pw": g.shared("Power")}
    out = g.code("""
	// The street in the glass: a dark blue evening with a few soft lights. Stronger at flat angles.
	float3 n = dot(Nm, V) < 0 ? -Nm : Nm;
	float3 r = reflect(-V, n);
	float2 q = float2(r.x / (abs(r.y) + 0.25) - r.y * 1.7, r.z * 1.6) * 3.2 + P.xy * 0.0016;
	float3 h = N.hash3(floor(q));
	float spot = saturate(1 - length((frac(q) - 0.5 - (h.xy - 0.5) * 0.4) * float2(2.2, 1.6)) * 1.6);
	float3 street = lerp(N.hue(h.z), 1, 0.45) * spot * spot * step(0.5, h.y) * lerp(0.1, 0.8, Pw) + float3(0.03, 0.04, 0.06);
	float mirror = 0.04 + 0.75 * pow(1 - saturate(dot(n, V)), 4);
	float clear = mirror * 0.75 + 0.02;
	float3 c = street * mirror;
	// Fog from warm rooms, thick at the bottom, with traces of drops that ran down
	float2 place = UV * float2(1, 1) + ID.x * 19;
	float run = saturate(N.noise(float2(place.x * 22, place.y * 0.7)) * 3.2 - 1.9);
	float fog = A * saturate(0.35 + N.noise(place * 2.1) * 0.9 - 0.35 * r.z) * (1 - 0.75 * run) * 0.55;
	c += C * fog * 0.75 * Pw;
	clear += fog;
	// Drops of rain, only visible from close by
	float close = saturate(1.5 - D / 300);
	[branch] if (close > 0)
	{
		float2 g = (UV + ID.x * 7) * 30;
		float3 k = N.hash3(floor(g));
		float2 o = (frac(g) - 0.5 - (k.xy - 0.5) * 0.5) / (0.07 + 0.15 * k.x * k.x);
		float drop = step(0.72, k.z) * step(dot(o, o), 1) * close;
		c = lerp(c, lerp(C * 0.12 + 0.03, float3(0.8, 0.85, 0.9), saturate(1 - length(o - float2(-0.35, -0.4)) * 2.8)) * lerp(0.3, 1, Pw), drop * 0.4);
		clear = max(clear, drop * 0.3);
	}
	Clear = saturate(clear);
	return c / max(Clear, 0.03);""", pins, 3, {"Clear": 1})
    g.set(EMISSIVE_COLOR=out, OPACITY=(out, "Clear"))
    g.save()
    g = neon.Graph("/Game/Materials/M_ShopSteam", blend="translucent", shading="unlit", two_sided=True)
    color = g.node("VertexColor")
    out = g.code("""
	// Steam from a kitchen, lit by the lamps below it. UV from 0 to 1, y points down.
	float sway = (N.noise(float2(UV.y * 2 + T * 0.4, ID.x * 9)) - 0.5) * 0.4 * (1 - UV.y);
	float n = N.clouds(float2((UV.x + sway) * 2.2 + ID.x * 31, UV.y * 1.7 + T * 0.2 + ID.x * 20));
	float edge = saturate(UV.x * 4) * saturate(4 - UV.x * 4) * saturate(UV.y * 1.6) * saturate(6 - UV.y * 6);
	Clear = saturate((n - 0.36) * 2) * edge * 0.34 * saturate(D / 120 - 0.4);
	return C * (0.12 + 0.5 * UV.y) * lerp(0.15, 1, Pw);""",
                 {"UV": g.node("TextureCoordinate", coordinate_index=0), "ID": g.node("TextureCoordinate", coordinate_index=1), "C": color, "T": g.node("Time"), "D": g.node("PixelDepth"), "Pw": g.shared("Power")}, 3, {"Clear": 1})
    g.set(EMISSIVE_COLOR=out, OPACITY=(out, "Clear"))
    g.save()
    g = neon.Graph("/Game/Materials/M_ShopBlock", blend="masked", shading="unlit")
    g.set(OPACITY_MASK=0.0)
    g.save()


def materials():
    for make in (goods, wall, floor, metal, wood, light, sign, glass):
        make()


def start_import(file, path):
    """Starts to read one .glb. Returns what has to stay alive until it is done."""
    folder, name = path.rsplit("/", 1)
    pipeline = unreal.InterchangeGenericAssetsPipeline()
    common, shapes = pipeline.common_meshes_properties, pipeline.mesh_pipeline
    for target, values in ((pipeline, {"use_source_name_for_asset": False, "asset_name": name, "asset_type_sub_folders": False, "scene_name_sub_folder": False}),
                           (pipeline.material_pipeline, {"import_materials": False}), (pipeline.material_pipeline.texture_pipeline, {"import_textures": False}),
                           (common, {"force_all_mesh_as_type": unreal.InterchangeForceMeshType.IFMT_STATIC_MESH, "recompute_normals": False, "recompute_tangents": True, "use_full_precision_u_vs": True,
                                     "vertex_color_import_option": unreal.InterchangeVertexColorImportOption.IVCIO_REPLACE}),
                           (shapes, {"build_nanite": False, "generate_lightmap_u_vs": False, "collision": False})):
        for key, value in values.items():
            target.set_editor_property(key, value)
    params = unreal.ImportAssetParameters()
    for key, value in {"is_automated": True, "replace_existing": True, "destination_name": name, "override_pipelines": [unreal.SoftObjectPath(pipeline.get_path_name())]}.items():
        params.set_editor_property(key, value)
    source = unreal.InterchangeManager.create_source_data(file)
    neon.require(unreal.InterchangeManager.get_interchange_manager_scripted().scripted_import_asset_async(folder, source, params), f"start to import {file}")
    return pipeline, params, source


def is_newer(asset, file):
    made = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir()) + asset.removeprefix("/Game/") + ".uasset"
    return os.path.exists(made) and os.path.getmtime(made) > os.path.getmtime(file)


def meshes(folder, path):
    """neon.import_mesh for many files at once. One by one it took 25 minutes, because every changed setting builds the mesh
    again. Here 20 files are read side by side, all settings change without a build, and then 20 builds run side by side.
    Skips meshes that are newer than their file, so after an interruption it goes on where it stopped."""
    never, always = unreal.PropertyAccessChangeNotifyMode.NEVER, unreal.PropertyAccessChangeNotifyMode.ALWAYS
    with open(f"{folder}/meshes.json") as f:
        wanted = json.load(f)
    total = sum(m["triangles"] for m in wanted if m["nanite"])
    # Ray tracing may see about a million triangles of all shops. Close ones keep more of theirs.
    share = min(1.0, RAY_TRIANGLES / total)
    old = [m for m in wanted if not is_newer(f"{path}/{m['name']}", f"{folder}/meshes/{m['name']}.glb")]
    for start in range(0, len(old), 20):
        batch = old[start:start + 20]
        alive = [start_import(f"{folder}/meshes/{m['name']}.glb", f"{path}/{m['name']}") for m in batch]
        unreal.InterchangeManager.get_interchange_manager_scripted().wait_until_all_tasks_done(False)
        del alive
        done = [(m, neon.require(unreal.load_asset(f"{path}/{m['name']}"), f"import {m['name']}")) for m in batch]
        for m, mesh in done:
            slots = [slot.copy() for slot in mesh.get_editor_property("static_materials")]
            for slot in slots:
                slot.set_editor_property("material_interface", neon.require(unreal.load_asset(f"/Game/Materials/{slot.material_slot_name}"), f"find {slot.material_slot_name}"))
            mesh.set_editor_property("static_materials", slots, never)
            mesh.get_editor_property("body_setup").set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE, never)
            settings = mesh.get_editor_property("nanite_settings").copy()
            settings.enabled = m["nanite"]
            settings.fallback_target = unreal.NaniteFallbackTarget.PERCENT_TRIANGLES
            settings.fallback_percent_triangles = min(1.0, share * (2.2 if m["near"] < 90 else 1.2 if m["near"] < 180 else 0.7)) if m["nanite"] else 1.0
            mesh.set_editor_property("nanite_settings", settings, always)
        for m, mesh in done:
            neon.require(neon.assets.save_loaded_asset(mesh, False), f"save {m['name']}")
        rays = sum(mesh.get_num_triangles(0) for _, mesh in done)
        print("SHOPS", start + len(batch), "of", len(old), "meshes,", rays, "triangles for ray tracing in these", flush=True)
        del done, mesh, slots, settings
        neon.tidy([f"{path}/{m['name']}" for m in batch])  # without this, 200 shops needed 9 GB of memory and nearly filled the disk
    # Remove what an earlier run made and this one doesn't
    names = {m["name"] for m in wanted}
    for asset in neon.assets.list_assets(path, recursive=False):
        name = asset.rsplit(".", 1)[-1]
        if name.startswith("SM_") and name not in names:
            neon.assets.delete_asset(asset)


def test():
    path = "/Game/Lab/shops"
    meshes(f"{BUILD}/test", path)
    world = neon.new_map(f"{path}/L_Shops")
    look.add_night(world, (600, 0, 120), 180)
    # Wet ground and a dark wall opposite
    neon.place(world, f"{BUILD}/test/place.json")
    for row in range(3):
        ground = neon.spawn(unreal.StaticMeshActor, (row * 1600 + 500, 0, -11), name="Ground")
        ground.static_mesh_component.set_static_mesh(unreal.load_asset("/Engine/BasicShapes/Cube"))
        ground.set_actor_scale3d(unreal.Vector(13, 80, 0.2))
        ground.static_mesh_component.set_material(0, unreal.load_asset("/Game/Materials/M_Sidewalk"))
    neon.save_map(world, f"{path}/L_Shops")


def main():
    steps = os.environ.get("SHOPS", "textures materials meshes").split()
    for step in steps:
        if step == "meshes":
            meshes(f"{BUILD}/all", GAME)
            shutil.copyfile(f"{BUILD}/all/place.json", f"{BUILD}/place.json")
        else:
            {"textures": textures, "materials": materials, "test": test}[step]()
        print("SHOPS", step, "done")


main()
