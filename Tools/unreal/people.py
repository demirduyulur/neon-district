"""Imports the people of the city: meshes, moves, pictures, materials, the things in their hands and the list of looks.

First Tools/city/people_meshes.py has to write the .glb files, and the game's C++ has to be compiled (NeonLooks). Then:
    $S/bin/ue_python Tools/unreal/people.py LOG              everything
    NEON_PEOPLE="materials looks lab" $S/bin/ue_python ...   only some steps: meshes moves pictures masters materials things looks lab, or names of people
"""
import json
import os
import sys

import unreal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import neon  # noqa: E402

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../neon-assets"))
BUILD, SOURCE = f"{ROOT}/build/people", f"{ROOT}/people/avatars"
GAME = "/Game/People"
SKELETON = f"{GAME}/SK_People_Skeleton"
HERO = "Male_Adult_11"
# Share of the triangles and size on screen (1 = as tall as the picture) of the four levels of detail
LEVELS = ((1.0, 1.0), (0.5, 0.42), (0.2, 0.2), (0.07, 0.09))
FINGERS = [f"{side}_Finger{finger}{joint}" for side in "LR" for finger in range(5) for joint in ("", "1", "2")]
FACE = ["MJaw", "LEye", "REye", "LEyeBlinkTop", "REyeBlinkTop"]
editor = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)


def people():
    return sorted(f[3:-4] for f in os.listdir(f"{BUILD}/meshes") if f.endswith(".glb"))


def import_file(file, path, skeleton=None, moves=False):
    """A skeletal mesh or an animation from a .glb"""
    folder, name = path.rsplit("/", 1)
    pipeline = unreal.InterchangeGenericAssetsPipeline()
    pipeline.set_editor_property("use_source_name_for_asset", False)
    pipeline.set_editor_property("asset_name", name)
    pipeline.set_editor_property("asset_type_sub_folders", False)
    pipeline.set_editor_property("scene_name_sub_folder", False)
    pipeline.material_pipeline.set_editor_property("import_materials", False)
    pipeline.material_pipeline.texture_pipeline.set_editor_property("import_textures", False)
    common = pipeline.common_meshes_properties
    common.set_editor_property("force_all_mesh_as_type", unreal.InterchangeForceMeshType.IFMT_SKELETAL_MESH)
    common.set_editor_property("recompute_normals", False)
    common.set_editor_property("recompute_tangents", True)
    bones = pipeline.common_skeletal_meshes_and_animations_properties
    bones.set_editor_property("import_only_animations", moves)
    if skeleton:
        bones.set_editor_property("skeleton", skeleton)
    pipeline.mesh_pipeline.set_editor_property("import_skeletal_meshes", not moves)
    pipeline.mesh_pipeline.set_editor_property("create_physics_asset", False)
    pipeline.animation_pipeline.set_editor_property("import_animations", moves)
    pipeline.animation_pipeline.set_editor_property("use30_hz_to_bake_bone_animation", True)
    params = unreal.ImportAssetParameters()
    params.set_editor_property("is_automated", True)
    params.set_editor_property("replace_existing", True)
    params.set_editor_property("destination_name", name)
    params.set_editor_property("override_pipelines", [unreal.SoftObjectPath(pipeline.get_path_name())])
    unreal.InterchangeManager.get_interchange_manager_scripted().import_asset(folder, unreal.InterchangeManager.create_source_data(file), params)
    return neon.require(unreal.load_asset(path), f"import {file} as {path}")


def make_meshes(names):
    skeleton = unreal.load_asset(SKELETON) if neon.assets.does_asset_exist(SKELETON) else None
    for name in sorted(names, key=lambda n: n != HERO):
        path = f"{GAME}/Meshes/SK_{name}"
        mesh = import_file(f"{BUILD}/meshes/SK_{name}.glb", path, skeleton)
        if not skeleton:
            neon.require(neon.assets.rename_asset(mesh.skeleton.get_path_name().split(".")[0], SKELETON), "move the skeleton")
            skeleton = neon.require(unreal.load_asset(SKELETON), "find the skeleton")
        neon.require(editor.regenerate_lod(mesh, len(LEVELS), True, False), f"make levels of detail for {name}")
        models = mesh.get_editor_property("source_models")
        for level, (share, size) in enumerate(LEVELS):
            model = models[level]
            screen = model.get_editor_property("screen_size")
            screen.set_editor_property("default", size)
            model.set_editor_property("screen_size", screen)
            if level:
                reduce = model.get_editor_property("reduction_settings")
                reduce.set_editor_property("termination_criterion", unreal.SkeletalMeshTerminationCriterion.SMTC_NUM_OF_TRIANGLES)
                reduce.set_editor_property("num_of_triangles_percentage", share)
                reduce.set_editor_property("max_bones_per_vertex", 4 if level < 2 else 2)
                model.set_editor_property("reduction_settings", reduce)
            if level > 1:
                gone = []
                for bone in FINGERS + FACE:
                    reference = unreal.BoneReference()
                    reference.set_editor_property("bone_name", bone)
                    gone.append(reference)
                model.set_editor_property("bones_to_remove", gone)
            models[level] = model
        mesh.set_editor_property("source_models", models)
        neon.require(editor.regenerate_lod(mesh, len(LEVELS), True, False), f"make levels of detail for {name}")
        mesh.set_editor_property("support_ray_tracing", True)
        mesh.set_editor_property("ray_tracing_min_lod", 0 if name == HERO else 1)
        neon.require(neon.assets.save_loaded_asset(mesh, False), f"save {path}")
        print(name, [editor.get_num_verts(mesh, i) for i in range(editor.get_lod_count(mesh))], [str(m.material_slot_name) for m in mesh.materials])
    neon.assets.save_loaded_asset(skeleton, False)


def make_moves():
    with open(f"{BUILD}/moves.json") as f:
        moves = json.load(f)
    skeleton = neon.require(unreal.load_asset(SKELETON), "find the skeleton")
    for name, info in moves.items():
        move = import_file(f"{BUILD}/moves/{name}.glb", f"{GAME}/Moves/A_{name}", skeleton, True)
        assert abs(move.sequence_length - info["seconds"]) < 0.02, f"{name} is {move.sequence_length} s long instead of {info['seconds']}"
        neon.require(neon.assets.save_loaded_asset(move, False), f"save {name}")
    print("moves", len(moves))


# ---- Pictures and materials ----

def picture_path(name, kind):
    return f"{GAME}/Pictures/T_{name}_{kind}"


def make_pictures(names, cast):
    content = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir())
    for name in names:
        for kind, file in cast[name]["pictures"].items():
            asset = picture_path(name, kind).replace("/Game/", content) + ".uasset"
            if os.path.exists(asset) and os.path.getmtime(asset) > os.path.getmtime(file):
                continue  # nothing new
            normal = "normal" in kind
            size = 2048 if name == HERO else 512 if normal else 1024
            texture = neon.import_texture(file, picture_path(name, kind), "normal" if normal else "color", size, tile=False)
            if normal:
                texture.set_editor_property("flip_green_channel", True)  # 3ds Max paints them the other way around
            if "opacity" in kind:
                texture.set_editor_property("do_scale_mips_for_alpha_coverage", True)  # hair doesn't get thinner with distance
                texture.set_editor_property("alpha_coverage_thresholds", unreal.Vector4(0, 0, 0, 0.4))
            texture.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER)
            neon.require(neon.assets.save_loaded_asset(texture, False), f"save {name} {kind}")
        print("pictures", name)


PERSON = """
	// What is skin, by its hue: this person's face tells which one
	float3 c = Color;
	float light = dot(c, float3(0.3, 0.6, 0.1)), lightSkin = dot(Skin, float3(0.3, 0.6, 0.1));
	float2 hue = c.rg / max(c.r + c.g + c.b, 0.003), hueSkin = Skin.rg / max(Skin.r + Skin.g + Skin.b, 0.003);
	float skin = smoothstep(0.13, 0.06, distance(hue, hueSkin)) * smoothstep(0.22, 0.42, light / max(lightSkin, 0.01));
	float hair = Head * (1 - skin);

	// Clothes of some people in the crowd have another color. The lightness stays, so folds and seams do too.
	c = lerp(c * max(1 + Tint * Recolor, 0.05), c, skin) * Paint;

	// Rain soaks what faces the sky: shoulders, hair, shoes. Cloth gets darker and only a little smoother.
	float wetness = Rain * (1 - saturate(Dry));
	float up = Normal.z * 0.5 + 0.5;
	float damp = wetness * saturate(up * up * 1.25 + (N.noise(UV * 26) - 0.5) * 0.55 + (N.noise(UV * 90) - 0.5) * 0.25);
	c *= lerp(1, lerp(0.55, 0.88, skin), damp);
	float cloth = lerp(Roughness, Roughness * 0.72, damp);
	Rough = lerp(cloth, lerp(0.5, 0.36, damp), skin);
	Shine = lerp(0.3, 0.42, saturate(skin + damp * 0.5));

	// Only the bright strands of hair shine, so that it doesn't look like plastic
	float strand = saturate(light / max(dot(Soft, float3(0.3, 0.6, 0.1)), 0.002) * 1.1 - 0.7);
	Rough = lerp(Rough, lerp(0.62, 0.44, damp), hair);
	Shine = lerp(Shine, 0.08 + strand * lerp(0.35, 0.6, damp), hair);

	// Every head picture has the eyeball in the same place. Eyes shine.
	float eye = Head * smoothstep(0.043, 0.036, distance(UV, float2(0.262, 0.931)));
	Rough = lerp(Rough, 0.09, eye);
	Shine = lerp(Shine, 0.6, eye);

	// A thin edge of light from the city, so that people stand out from dark streets
	float edge = pow(1 - saturate(dot(Normal, View)), 3.5);
	Glow = edge * (c + 0.025) * float3(0.5, 0.7, 1.05) * Rim * (0.35 + 0.65 * up);

	// The screen of a phone in the hand lights the face
	if (Screen > 0)
	{
		float3 way = TransformLocalVectorToWorld(Parameters, float3(34, 8, 40)) - Relative;
		float d = dot(way, way);
		Glow += c * Screen * saturate(dot(Normal, way) / sqrt(d) * 0.8 + 0.2) * 700 / (d + 150) * float3(0.55, 0.8, 1.2);
	}
	return c;
"""

HAIR = """
	float wetness = Rain * (1 - saturate(Dry));
	float3 c = Color * lerp(0.95, 0.65, wetness);
	float strand = saturate(dot(Color, float3(0.3, 0.6, 0.1)) / max(dot(Soft, float3(0.3, 0.6, 0.1)), 0.002) * 1.1 - 0.7);
	Rough = lerp(0.62, 0.45, wetness);
	Shine = 0.08 + strand * lerp(0.35, 0.6, wetness);
	float edge = pow(1 - saturate(abs(dot(Normal, View))), 3);
	Glow = edge * (c + 0.015) * float3(0.5, 0.7, 1.05) * Rim * 0.7;
	return c;
"""


def soft_picture(g, uv):
    """The same picture a few sizes smaller: the average color around a point"""
    picture = g.picture("Color", "/Engine/EngineResources/WhiteSquareTexture", uv)
    picture.set_editor_property("mip_value_mode", unreal.TextureMipValueMode.TMVM_MIP_BIAS)
    picture.set_editor_property("const_mip_value", 4)
    return picture


def make_masters():
    white, flat = "/Engine/EngineResources/WhiteSquareTexture", "/Engine/EngineMaterials/DefaultNormal"
    g = neon.Graph("/Game/Materials/M_Person", used_with_skeletal_mesh=True)
    uv = g.node("TextureCoordinate", coordinate_index=0)

    def free(name, index):
        """A number that every person has for itself"""
        return g.node("ScalarParameter", parameter_name=name, default_value=0.0, use_custom_primitive_data=True, primitive_data_index=index)

    tint = g.node("AppendVector", {"A": g.node("AppendVector", {"A": free("TintRed", 1), "B": free("TintGreen", 2)}), "B": free("TintBlue", 3)})
    relative = g.node("Subtract", {"A": g.node("WorldPosition"), "B": g.node("ObjectPositionWS")})
    out = g.code(PERSON, {
        "Color": g.picture("Color", white, uv), "Soft": soft_picture(g, uv), "UV": uv, "Normal": g.node("VertexNormalWS"), "View": g.node("CameraVectorWS"), "Relative": relative,
        "Skin": g.value("Skin", (0.55, 0.28, 0.16, 1)), "Paint": g.value("Paint", (1, 1, 1, 1)), "Roughness": g.value("Roughness", 0.8), "Head": g.value("Head", 0), "Recolor": g.value("Recolor", 0),
        "Rim": g.value("Rim", 0.5), "Rain": g.shared("Wet"), "Dry": free("Dry", 0), "Tint": tint, "Screen": free("Screen", 4)}, 3, {"Rough": 1, "Shine": 1, "Glow": 3}, "Person")
    g.set(BASE_COLOR=out, ROUGHNESS=(out, "Rough"), SPECULAR=(out, "Shine"), EMISSIVE_COLOR=(out, "Glow"), NORMAL=g.picture("Bumps", flat, uv, "normal"))
    g.save()

    g = neon.Graph("/Game/Materials/M_PersonHair", blend="masked", two_sided=True, used_with_skeletal_mesh=True, opacity_mask_clip_value=0.38)
    uv = g.node("TextureCoordinate", coordinate_index=0)
    picture = g.picture("Color", white, uv)
    out = g.code(HAIR, {"Color": picture, "Soft": soft_picture(g, uv), "Normal": g.node("VertexNormalWS"), "View": g.node("CameraVectorWS"), "Rim": g.value("Rim", 0.5), "Rain": g.shared("Wet"),
                        "Dry": g.node("ScalarParameter", parameter_name="Dry", default_value=0.0, use_custom_primitive_data=True, primitive_data_index=0)}, 3, {"Rough": 1, "Shine": 1, "Glow": 3}, "Hair")
    g.set(BASE_COLOR=out, ROUGHNESS=(out, "Rough"), SPECULAR=(out, "Shine"), EMISSIVE_COLOR=(out, "Glow"), OPACITY_MASK=(picture, "A"))
    g.save()


# Parts without a picture of their own: color and roughness
PLAIN = {"helmet": ((0.85, 0.62, 0.05, 1), 0.35), "equipment": ((0.018, 0.019, 0.022, 1), 0.5), "pistol": ((0.02, 0.02, 0.022, 1), 0.35), "visor": ((0.006, 0.007, 0.01, 1), 0.07)}
# Leather, plastic and uniforms reflect more than wool and cotton
SMOOTH = {"Police_Male_03": 0.62, "Police_Female_01": 0.6, "Security_Male_01": 0.62, "Male_Adult_04": 0.6, "Male_Adult_10": 0.6, "Male_Adult_17": 0.55, "Male_Adult_12": 0.74}


def make_materials(names, cast):
    for kind, (color, rough) in PLAIN.items():
        neon.make_instance(f"{GAME}/Materials/MI_Plain_{kind}", "/Game/Materials/M_Person", {"Paint": color, "Roughness": rough})
    for name in names:
        skin = (*cast[name]["skin"], 1)
        made = {}
        for part in ("body", "head"):
            made[part] = neon.make_instance(f"{GAME}/Materials/MI_{name}_{part}", "/Game/Materials/M_Person", {
                "Skin": skin, "Roughness": SMOOTH.get(name, 0.82) if part == "body" else 0.6, "Head": 1 if part == "head" else 0, "Recolor": 1 if part == "body" else 0,
            }, {"Color": picture_path(name, part + "_color"), "Bumps": picture_path(name, part + "_normal")})
        for part, kind in (("opacity", "opacity_color"), ("glasses", "glasses_opacity_color")):
            # What is see-through on the riot helmet is its visor. A dark one that mirrors the city is cheaper and looks better.
            if kind in cast[name]["pictures"] and name != "Police_Female_01":
                made[part] = neon.make_instance(f"{GAME}/Materials/MI_{name}_{part}", "/Game/Materials/M_PersonHair", None, {"Color": picture_path(name, kind)})
        mesh = neon.require(unreal.load_asset(f"{GAME}/Meshes/SK_{name}"), f"find {name}")
        slots = mesh.get_editor_property("materials")
        for index, slot in enumerate(slots):
            part = str(slot.material_slot_name)
            plain = "helmet" if part == "helmet" and name.startswith("Construction") else "equipment" if part in ("helmet", "equipment", "equpiment") else "visor" if part == "opacity" else "pistol"
            slot.set_editor_property("material_interface", made.get(part) or unreal.load_asset(f"{GAME}/Materials/MI_Plain_{plain}"))
            slots[index] = slot
        mesh.set_editor_property("materials", slots)
        neon.require(neon.assets.save_loaded_asset(mesh, False), f"save {name}")
        print("materials", name, [str(m.material_interface.get_name()) for m in mesh.get_editor_property("materials")])


# ---- Things ----

CLOTH = """
	// Water drops on the wet cloth
	float2 q = float2(UV.x * UV.y, UV.y) * 60;
	float drops = Wet * smoothstep(0.72, 0.85, N.noise(q * float2(1, 1.7)));
	Rough = lerp(0.62, 0.16, max(drops, Wet * 0.35));
	float seam = smoothstep(0.03, 0.0, abs(frac(UV.x + 0.5) - 0.5) * UV.y);
	float3 c = Color * lerp(1, 0.6, seam) * lerp(1.0, 0.72, Wet);
	return lerp(c, c * 1.8 + 0.01, drops);
"""

VINYL = """
	float edge = pow(1 - saturate(abs(dot(Normal, View))), 3);
	float2 q = float2(UV.x * UV.y, UV.y) * 75;
	float drops = Wet * smoothstep(0.72, 0.88, N.noise(q * float2(1, 1.6)));
	float rim = smoothstep(0.955, 0.965, UV.y);
	Opacity = saturate(0.035 + edge * 0.26 + drops * 0.2 + rim * 0.7);
	Rough = lerp(0.1, 0.3, rim);
	return lerp(float3(0.6, 0.68, 0.75), 0.95, rim);
"""

SCREEN = """
	// Messages on a phone: a bar on top, bubbles on both sides that slowly move up
	float2 p = float2(UV.x, UV.y * 2.05);
	float row = p.y * 7 + floor(Time * 0.25 + N.hash1(floor(Time * 0.25))) ;
	float n = floor(row), mine = step(0.5, N.hash1(n + 3.7)), wide = 0.3 + 0.4 * N.hash1(n * 1.7);
	float x = mine > 0.5 ? 1 - p.x : p.x;
	float bubble = step(0.06, x) * step(x, 0.06 + wide) * step(0.18, frac(row)) * step(frac(row), 0.82);
	float bar = step(p.y, 0.16);
	float3 c = lerp(float3(0.05, 0.07, 0.11), mine > 0.5 ? float3(0.1, 0.45, 0.85) : float3(0.5, 0.55, 0.62), bubble);
	return lerp(c, float3(0.2, 0.75, 0.8), bar) * 2.2;
"""


def make_things():
    vertex = lambda g: g.node("VertexColor")
    g = neon.Graph("/Game/Materials/M_PersonThing", used_with_skeletal_mesh=False)
    out = g.code("Rough = lerp(0.6, 0.35, Wet * saturate(Normal.z * 0.5 + 0.5)); return Tint * lerp(1, 0.8, Wet);", {"Tint": vertex(g), "Wet": g.shared("Wet"), "Normal": g.node("VertexNormalWS")}, 3, {"Rough": 1})
    g.set(BASE_COLOR=out, ROUGHNESS=(out, "Rough"))
    g.save()
    g = neon.Graph("/Game/Materials/M_UmbrellaRib")
    g.set(BASE_COLOR=vertex(g), ROUGHNESS=0.32)
    g.save()
    g = neon.Graph("/Game/Materials/M_UmbrellaShaft")
    g.set(BASE_COLOR=vertex(g), ROUGHNESS=0.3, EMISSIVE_COLOR=g.value("Glow", (0, 0, 0, 1)))
    g.save()
    for name, color in (("Cyan", (0.5, 5.5, 8.5, 1)), ("Pink", (9, 0.9, 3.6, 1))):
        neon.make_instance(f"/Game/Materials/M_UmbrellaShaft{name}", "/Game/Materials/M_UmbrellaShaft", {"Glow": color})
    g = neon.Graph("/Game/Materials/M_PersonGlow", shading="unlit")
    g.set(EMISSIVE_COLOR=g.value("Glow", (0.35, 6.5, 8.0, 1)))
    g.save()
    g = neon.Graph("/Game/Materials/M_PersonScreen", shading="unlit")
    g.set(EMISSIVE_COLOR=g.code(SCREEN, {"UV": g.node("TextureCoordinate"), "Time": g.node("Time")}, 3))
    g.save()

    g = neon.Graph("/Game/Materials/M_Umbrella", two_sided=True)
    out = g.code(CLOTH, {"UV": g.node("TextureCoordinate"), "Color": g.value("Color", (0.012, 0.012, 0.014, 1)), "Wet": g.shared("Wet")}, 3, {"Rough": 1})
    g.set(BASE_COLOR=out, ROUGHNESS=(out, "Rough"))
    g.save()
    colors = {"Black": (0.012, 0.012, 0.014, 1), "Navy": (0.012, 0.022, 0.07, 1), "Wine": (0.12, 0.008, 0.018, 1), "Grey": (0.1, 0.105, 0.115, 1), "Moss": (0.03, 0.055, 0.03, 1),
              "Mustard": (0.5, 0.27, 0.025, 1), "Red": (0.42, 0.012, 0.012, 1), "Ivory": (0.55, 0.5, 0.42, 1), "Teal": (0.01, 0.13, 0.15, 1)}
    for name, color in colors.items():
        neon.make_instance(f"/Game/Materials/M_Umbrella{name}", "/Game/Materials/M_Umbrella", {"Color": color})

    g = neon.Graph("/Game/Materials/M_UmbrellaClear", blend="translucent", two_sided=True, translucency_lighting_mode=unreal.TranslucencyLightingMode.TLM_SURFACE)
    out = g.code(VINYL, {"UV": g.node("TextureCoordinate"), "Normal": g.node("VertexNormalWS"), "View": g.node("CameraVectorWS"), "Wet": g.shared("Wet")}, 3, {"Opacity": 1, "Rough": 1})
    g.set(BASE_COLOR=out, OPACITY=(out, "Opacity"), ROUGHNESS=(out, "Rough"), SPECULAR=0.5)
    g.save()

    for file in sorted(os.listdir(f"{BUILD}/things")):
        name = file[:-4]
        clear = name == "SM_UmbrellaClear"
        neon.import_mesh(f"{BUILD}/things/{file}", f"{GAME}/Things/{name}", nanite=not clear, ray_triangles=1.0)
        print("thing", name)


# ---- The cast ----

# name: role, usual walk, share in the crowd, height compared to the model, clothes may change color
CAST = {
    "Male_Adult_11": ("HERO", "m_walk_neutral", 0, 0.975, False),
    "Male_Adult_18": ("CONTACT", "m_walk_cool_01", 0.3, 0.985, True),
    "Business_Female_02": ("CONTACT", "f_walk_self_assured", 0.3, 0.955, False),
    "Male_Adult_04": ("CONTACT", "m_walk_cool_01", 0.6, 0.955, True),
    "Police_Male_03": ("POLICE", "m_walk_neutral_02", 0, 0.99, False),
    "Police_Female_01": ("POLICE", "m_walk_neutral_02", 0, 0.98, False),
    "Security_Male_01": ("GUARD", "m_walk_neutral_01", 0, 1.0, False),
    "Construction_Male_07": ("WORKER", "m_walk_neutral_01", 0.12, 0.96, False),
    "Delivery_Male_01": ("WORKER", "m_walk_neutral_02", 0.7, 0.965, True),
    "Male_Adult_02": ("CROWD", "m_walk_neutral_02", 1, 0.955, True),
    "Male_Adult_03": ("CROWD", "m_walk_neutral", 1, 0.97, True),
    "Male_Adult_06": ("CROWD", "m_walk_neutral_01", 0.8, 0.945, True),
    "Male_Adult_07": ("CROWD", "m_walk_cool_01", 1, 0.965, True),
    "Male_Adult_08": ("CROWD", "m_walk_neutral", 1, 0.95, True),
    "Male_Adult_09": ("CROWD", "m_walk_neutral_02", 1.9, 0.96, True),
    "Male_Adult_10": ("CROWD", "m_walk_cool_01", 1.9, 0.955, True),
    "Male_Adult_12": ("CROWD", "m_walk_neutral_01", 1, 0.97, True),
    "Male_Adult_13": ("CROWD", "m_walk_neutral", 0.9, 0.955, True),
    "Male_Adult_14": ("CROWD", "m_walk_neutral_01", 0.9, 0.965, True),
    "Male_Adult_17": ("CROWD", "m_walk_cool_01", 1, 0.98, True),
    "Male_Adult_20": ("CROWD", "m_walk_neutral_02", 1, 0.95, True),
    "Business_Male_01": ("CROWD", "m_walk_neutral", 0.9, 0.96, True),
    "Business_Male_02": ("CROWD", "m_walk_neutral_02", 1.9, 0.945, True),
    "Business_Male_03": ("CROWD", "m_walk_neutral", 0.9, 0.955, True),
    "Business_Male_05": ("CROWD", "m_walk_neutral_01", 0.8, 0.965, True),
    "Business_Male_07": ("CROWD", "m_walk_neutral_02", 0.8, 0.96, True),
    "Business_Female_01": ("CROWD", "f_walk_self_assured", 0.9, 0.95, True),
    "Business_Female_03": ("CROWD", "f_walk_neutral_02", 0.8, 0.945, True),
    "Female_Adult_01": ("CROWD", "f_walk_neutral", 0.9, 0.94, True),
    "Female_Adult_02": ("CROWD", "f_walk_neutral_02", 1, 0.945, True),
    "Female_Adult_03": ("CROWD", "f_walk_cool_01", 1.9, 0.955, True),
    "Female_Adult_04": ("CROWD", "f_walk_neutral_01", 1, 0.93, True),
    "Female_Adult_05": ("CROWD", "f_walk_neutral", 0.9, 0.95, True),
    "Female_Adult_07": ("CROWD", "f_walk_neutral_02", 1, 0.94, True),
    "Female_Adult_08": ("CROWD", "f_walk_neutral_01", 0.8, 0.95, True),
    "Female_Adult_09": ("CROWD", "f_walk_self_assured", 1, 0.955, True),
    "Female_Adult_11": ("CROWD", "f_walk_neutral_01", 1.9, 0.94, True),
    "Female_Adult_12": ("CROWD", "f_walk_neutral", 1, 0.93, True),
    "Female_Adult_13": ("CROWD", "f_walk_neutral_02", 0.7, 0.945, True),
    "Female_Adult_14": ("CROWD", "f_walk_neutral", 1, 0.95, True),
    "Female_Adult_15": ("CROWD", "f_walk_self_assured", 1, 0.96, True),
    "Female_Adult_17": ("CROWD", "f_walk_neutral_01", 0.7, 0.935, True),
}


def make_looks():
    """The data asset that the game reads, see NeonLooks.h"""
    path = f"{GAME}/DA_Looks"
    factory = unreal.DataAssetFactory()
    factory.set_editor_property("data_asset_class", unreal.NeonLooks)
    asset = neon.fresh(path, unreal.NeonLooks, factory)
    looks = []
    for name, (role, walk, weight, scale, recolor) in CAST.items():
        look = unreal.NeonLook()
        for key, value in {"name": name, "mesh": neon.require(unreal.load_asset(f"{GAME}/Meshes/SK_{name}"), f"find {name}"), "role": getattr(unreal.NeonRole, role), "female": walk[0] == "f",
                           "walk": walk, "weight": weight, "scale": scale, "recolor": recolor}.items():
            look.set_editor_property(key, value)
        looks.append(look)
    asset.set_editor_property("looks", looks)
    with open(f"{BUILD}/moves.json") as f:
        numbers = json.load(f)
    moves = []
    for name, info in numbers.items():
        move = unreal.NeonMove()
        for key, value in {"name": name, "sequence": neon.require(unreal.load_asset(f"{GAME}/Moves/A_{name}"), f"find {name}"), "speed": info["speed"], "cycles": info.get("cycles", 1)}.items():
            move.set_editor_property(key, value)
        moves.append(move)
    asset.set_editor_property("moves", moves)

    def load(path):
        return neon.require(unreal.load_asset(path), f"find {path}")

    # Black and dark ones are more common
    asset.set_editor_property("umbrella_colors", [load(f"/Game/Materials/M_Umbrella{c}") for c in ("Black", "Navy", "Black", "Wine", "Grey", "Black", "Mustard", "Navy", "Moss", "Red", "Black", "Ivory", "Teal")])
    asset.set_editor_property("clear_umbrella_shafts", [load(f"/Game/Materials/M_UmbrellaShaft{c}") for c in ("", "", "Cyan", "", "Pink")])
    asset.set_editor_property("umbrella", load(f"{GAME}/Things/SM_Umbrella"))
    asset.set_editor_property("clear_umbrella", load(f"{GAME}/Things/SM_UmbrellaClear"))
    asset.set_editor_property("phone", load(f"{GAME}/Things/SM_Phone"))
    asset.set_editor_property("shopping_bags", [load(f"{GAME}/Things/SM_ShoppingBag_{c}") for c in "ABC"])
    asset.set_editor_property("courier_bag", load(f"{GAME}/Things/SM_CourierBag"))
    neon.require(neon.assets.save_loaded_asset(asset, False), "save the looks")
    print("looks", len(looks), "moves", len(moves))


# ---- The lab ----

def figure(at, yaw=0, **properties):
    actor = neon.spawn(unreal.NeonFigure, at, (0, yaw, 0))
    for key, value in properties.items():
        actor.set_editor_property(key, value)
    return actor


def make_lab():
    """L_People: everybody in rows (x 0, 200 and 400), then moves and poses from x = -1000 on. People look along x."""
    import look
    world = neon.new_map("/Game/Lab/people/L_People")
    look.add_night(world, (900, 0, 170), 180)
    floor = neon.spawn(unreal.StaticMeshActor, (-1500, 0, -10), name="Floor")
    floor.static_mesh_component.set_static_mesh(unreal.load_asset("/Engine/BasicShapes/Cube"))
    floor.set_actor_scale3d(unreal.Vector(80, 60, 0.2))
    g = neon.Graph("/Game/Lab/people/M_LabFloor")
    g.set(BASE_COLOR=g.node("Constant3Vector", constant=unreal.LinearColor(0.05, 0.05, 0.055)), ROUGHNESS=0.35)
    g.save()
    floor.static_mesh_component.set_material(0, unreal.load_asset("/Game/Lab/people/M_LabFloor"))
    names = list(CAST)
    for index, name in enumerate(names):
        figure((-200 * (index // 14), (index % 14 - 6.5) * 110, 0), look=name, pose=unreal.NeonPose.STAND, seed=0)
    poses = ("STAND", "WAIT", "PHONE", "UMBRELLA", "TALK", "LISTEN", "SIT", "CROUCH", "WORK", "PICTURE", "DANCE", "LAUGH", "ANGRY")
    for index, pose in enumerate(poses):
        things = {"PHONE": unreal.NeonThing.PHONE, "UMBRELLA": unreal.NeonThing.UMBRELLA, "PICTURE": unreal.NeonThing.PHONE}
        for row, name in enumerate(("Male_Adult_08", "Female_Adult_15")):
            figure((-1000 - 250 * row, (index - 6) * 130, 0), look=name, pose=getattr(unreal.NeonPose, pose), thing=things.get(pose, unreal.NeonThing.NONE), seed=index)
    for index, speed in enumerate((40, 80, 110, 140, 165, 200, 250, 320, 450, 580)):
        for row, name in enumerate(("Male_Adult_12", "Female_Adult_09")):
            figure((-2000 - 250 * row, (index - 4.5) * 150, 0), look=name, speed=speed, seed=index)
    for index, (thing, pose) in enumerate(((unreal.NeonThing.UMBRELLA, unreal.NeonPose.UMBRELLA), (unreal.NeonThing.CLEAR_UMBRELLA, unreal.NeonPose.UMBRELLA), (unreal.NeonThing.PHONE, unreal.NeonPose.PHONE), (unreal.NeonThing.SHOPPING_BAG, unreal.NeonPose.STAND), (unreal.NeonThing.COURIER_BAG, unreal.NeonPose.STAND))):
        for row, name in enumerate(("Male_Adult_03", "Female_Adult_11", "Male_Adult_12")):
            figure((-3000 - 250 * row, (index - 2) * 200, 0), look=name, speed=130, pose=pose, thing=thing, seed=index + 2 + row)
    for index, gesture in enumerate(("KnockDoor", "Take", "Wave", "Work", "Shrug", "TryDoor", "Stumble")):
        figure((-4000, (index - 3) * 150, 0), look="Male_Adult_12", gesture=gesture, seed=index)
    neon.place(world, f"{BUILD}/lab_lights.json")
    neon.save_map(world, "/Game/Lab/people/L_People")


if __name__ == "__main__":
    wanted = os.environ.get("NEON_PEOPLE", "").split()
    steps = [s for s in ("meshes", "moves", "pictures", "masters", "materials", "things", "looks", "lab") if s in wanted or not wanted]
    chosen = [p for p in people() if p in wanted] or people()
    with open(f"{BUILD}/people.json") as f:
        everybody = json.load(f)
    if "meshes" in steps:
        make_meshes(chosen)
    if "moves" in steps:
        make_moves()
    if "pictures" in steps:
        make_pictures(chosen, everybody)
    if "masters" in steps:
        make_masters()
    if "materials" in steps:
        make_materials(chosen, everybody)
    if "things" in steps:
        make_things()
    if "looks" in steps:
        make_looks()
    if "lab" in steps:
        make_lab()
