"""Helpers for the scripts that run inside the Unreal editor: import meshes and pictures, make materials, build maps."""
import json
import os

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
assets = unreal.EditorAssetLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()
edit = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty
SWITCHES = "/Game/Materials/MPC_Neon"  # numbers that all materials share, see make_switches


def require(result, action):
    """Editor functions return False or None when they fail. This makes that an error."""
    if not result:
        raise RuntimeError(f"Unreal couldn't {action}")
    return result


def fresh(path, asset_class, factory):
    """A new, empty asset, or the existing one to fill again, so that everything that uses it stays connected."""
    if assets.does_asset_exist(path):
        return require(unreal.load_asset(path), f"load {path}")
    folder, name = path.rsplit("/", 1)
    return require(tools.create_asset(name, folder, asset_class, factory), f"create {path}")


# ---- Meshes ----

_imported = []  # paths of the meshes that are still in memory


def tidy(paths=None):
    """Frees the memory of these saved assets, or of everything that import_mesh brought in since the last time.
    unreal.SystemLibrary.collect_garbage only works in the next frame, and a script has no frames: 200 shops needed 9 GB."""
    packages = [p for p in map(unreal.find_package, paths or _imported) if p]
    if not paths:
        _imported.clear()
    unreal.EditorLoadingAndSavingUtils.unload_packages(packages)


def import_mesh(file, path, materials=None, nanite=True, collision=False, full_uvs=True, ray_triangles=1.0):
    """Imports a .glb as the static mesh `path`, for example /Game/City/Props/SM_Lamp.

    materials: {slot name in the file: material path}. Slots without an entry look for /Game/Materials/<slot name>.
    collision: False, "exact" (every triangle, for ground and buildings) or "box".
    ray_triangles: share of the triangles that ray tracing and physics see, 1.0 keeps all.
    """
    if len(_imported) >= 24:
        tidy()
    _imported.append(path)
    folder, name = path.rsplit("/", 1)
    pipeline = unreal.InterchangeGenericAssetsPipeline()
    pipeline.set_editor_property("use_source_name_for_asset", False)
    pipeline.set_editor_property("asset_name", name)
    pipeline.set_editor_property("asset_type_sub_folders", False)
    pipeline.set_editor_property("scene_name_sub_folder", False)
    pipeline.material_pipeline.set_editor_property("import_materials", False)
    pipeline.material_pipeline.texture_pipeline.set_editor_property("import_textures", False)
    common = pipeline.common_meshes_properties
    common.set_editor_property("force_all_mesh_as_type", unreal.InterchangeForceMeshType.IFMT_STATIC_MESH)
    common.set_editor_property("recompute_normals", False)
    common.set_editor_property("recompute_tangents", True)
    common.set_editor_property("use_full_precision_u_vs", full_uvs)
    common.set_editor_property("vertex_color_import_option", unreal.InterchangeVertexColorImportOption.IVCIO_REPLACE)
    shapes = pipeline.mesh_pipeline
    shapes.set_editor_property("build_nanite", nanite)
    shapes.set_editor_property("generate_lightmap_u_vs", False)
    shapes.set_editor_property("collision", collision == "box")
    params = unreal.ImportAssetParameters()
    params.set_editor_property("is_automated", True)
    params.set_editor_property("replace_existing", True)
    params.set_editor_property("destination_name", name)
    params.set_editor_property("override_pipelines", [unreal.SoftObjectPath(pipeline.get_path_name())])
    source = unreal.InterchangeManager.create_source_data(file)
    unreal.InterchangeManager.get_interchange_manager_scripted().import_asset(folder, source, params)
    mesh = require(unreal.load_asset(path), f"import {file} as {path}")
    for index, slot in enumerate(mesh.get_editor_property("static_materials")):
        key = str(slot.material_slot_name)
        wanted = (materials or {}).get(key, f"/Game/Materials/{key}")
        mesh.set_material(index, require(unreal.load_asset(wanted), f"find the material {wanted} for {path}"))
        require(mesh.get_material(index).get_path_name().split(".")[0] == wanted, f"give {path} the material {wanted}")
    settings = mesh.get_editor_property("nanite_settings")
    settings.enabled = nanite
    settings.fallback_target = unreal.NaniteFallbackTarget.PERCENT_TRIANGLES
    settings.fallback_percent_triangles = ray_triangles
    mesh.set_editor_property("nanite_settings", settings)
    if collision == "exact":
        body = mesh.get_editor_property("body_setup")
        body.set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
    require(assets.save_loaded_asset(mesh, False), f"save {path}")
    return mesh


# ---- Pictures ----

def import_texture(file, path, kind="color", size=None, tile=True):
    """kind: color, normal (OpenGL style is turned around by make_normal in the generators, not here), mask or data (linear), ui (not compressed)."""
    folder, name = path.rsplit("/", 1)
    task = unreal.AssetImportTask()
    for key, value in {"filename": file, "destination_path": folder, "destination_name": name, "automated": True, "replace_existing": True, "save": False}.items():
        task.set_editor_property(key, value)
    tools.import_asset_tasks([task])
    texture = require(unreal.load_asset(path), f"import {file}")
    compression = {"color": "TC_DEFAULT", "normal": "TC_NORMALMAP", "mask": "TC_MASKS", "data": "TC_MASKS", "ui": "TC_EDITOR_ICON"}[kind]
    texture.set_editor_property("compression_settings", getattr(unreal.TextureCompressionSettings, compression))
    texture.set_editor_property("srgb", kind in ("color", "ui"))
    if kind == "ui":
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        texture.set_editor_property("never_stream", True)
    if size:
        texture.set_editor_property("max_texture_size", size)
    address = unreal.TextureAddress.TA_WRAP if tile else unreal.TextureAddress.TA_CLAMP
    texture.set_editor_property("address_x", address)
    texture.set_editor_property("address_y", address)
    require(assets.save_loaded_asset(texture, False), f"save {path}")
    return texture


# ---- Materials ----

OUTPUTS = {1: unreal.CustomMaterialOutputType.CMOT_FLOAT1, 2: unreal.CustomMaterialOutputType.CMOT_FLOAT2, 3: unreal.CustomMaterialOutputType.CMOT_FLOAT3, 4: unreal.CustomMaterialOutputType.CMOT_FLOAT4}


class Graph:
    """Builds one material. Nodes are Unreal's expression classes without the MaterialExpression in front.

    g = Graph("/Game/Materials/M_Wall")
    uv = g.node("TextureCoordinate", coordinate_index=0)
    out = g.code('''return N.noise(UV * 4);''', {"UV": uv}, 1)
    g.set(BASE_COLOR=color, ROUGHNESS=out, EMISSIVE_COLOR=(node, "Glow"))
    g.save()
    """

    def __init__(self, path, blend="opaque", shading="lit", two_sided=False, **properties):
        self.path = path
        self.material = fresh(path, unreal.Material, unreal.MaterialFactoryNew())
        edit.delete_all_material_expressions(self.material)
        blends = {"opaque": "BLEND_OPAQUE", "masked": "BLEND_MASKED", "translucent": "BLEND_TRANSLUCENT", "additive": "BLEND_ADDITIVE", "modulate": "BLEND_MODULATE"}
        shadings = {"lit": "MSM_DEFAULT_LIT", "unlit": "MSM_UNLIT", "clearcoat": "MSM_CLEAR_COAT", "thin": "MSM_THIN_TRANSLUCENT", "skin": "MSM_SUBSURFACE_PROFILE", "cloth": "MSM_CLOTH", "leaf": "MSM_TWO_SIDED_FOLIAGE"}
        self.material.set_editor_property("blend_mode", getattr(unreal.BlendMode, blends[blend]))
        self.material.set_editor_property("shading_model", getattr(unreal.MaterialShadingModel, shadings[shading]))
        self.material.set_editor_property("two_sided", two_sided)
        if blend in ("opaque", "masked"):
            self.material.set_editor_property("used_with_nanite", True)
        self.material.set_editor_property("used_with_instanced_static_meshes", True)
        for key, value in properties.items():
            self.material.set_editor_property(key, value)
        self.count = 0
        with open(os.path.join(HERE, "neon.hlsl")) as f:
            self.library = f.read()

    def node(self, kind, inputs=None, **properties):
        self.count += 1
        made = require(edit.create_material_expression(self.material, getattr(unreal, "MaterialExpression" + kind), -400 - 300 * (self.count % 8), 200 * (self.count // 8)), f"make the node {kind}")
        for key, value in properties.items():
            made.set_editor_property(key, value)
        for pin, source in (inputs or {}).items():
            self.link(source, made, pin)
        return made

    def link(self, source, target, pin=""):
        source, out = source if isinstance(source, tuple) else (source, "")
        if isinstance(source, (int, float)):
            source = self.node("Constant", r=float(source))
        require(source.get_outer() == self.material, f"use {source.get_name()} in {self.path}: it belongs to another material")
        require(edit.connect_material_expressions(source, out, target, pin), f"connect {source.get_name()}.{out} to {target.get_name()}.{pin} in {self.path}")

    def value(self, name, default, group="Neon"):
        """A number or color (r, g, b[, a]) that instances can change."""
        if isinstance(default, (tuple, list)):
            return self.node("VectorParameter", parameter_name=name, group=group, default_value=unreal.LinearColor(*default))
        return self.node("ScalarParameter", parameter_name=name, group=group, default_value=float(default))

    def picture(self, name, texture, uv=None, kind="color", **inputs):
        """A texture that instances can change. kind as in import_texture."""
        sampler = {"color": "SAMPLERTYPE_COLOR", "normal": "SAMPLERTYPE_NORMAL", "mask": "SAMPLERTYPE_MASKS", "data": "SAMPLERTYPE_MASKS"}[kind]
        texture = require(unreal.load_asset(texture), f"find the texture {texture}") if isinstance(texture, str) else texture
        # Shared samplers, because a material can only have 16 of its own
        made = self.node("TextureSampleParameter2D", parameter_name=name, texture=texture, sampler_type=getattr(unreal.MaterialSamplerType, sampler), sampler_source=unreal.SamplerSourceMode.SSM_WRAP_WORLD_GROUP_SETTINGS)
        if uv is not None:
            self.link(uv, made, "UVs" if uv is not None else "")
        for pin, source in inputs.items():
            self.link(source, made, pin)
        return made

    def shared(self, name):
        """A number from MPC_Neon: Power, Wet, Rain, Broadcast."""
        return self.node("CollectionParameter", collection=require(unreal.load_asset(SWITCHES), "find MPC_Neon"), parameter_name=name)

    def code(self, hlsl, inputs, size=1, outputs=None, name="Neon"):
        """HLSL with everything from neon.hlsl as N. inputs: {name: node or (node, pin)}. outputs: {name: size} besides the returned value.
        A texture input takes a TextureObjectParameter node and shows up as Tex with TexSampler."""
        made = self.node("Custom", code=self.library + "\n" + hlsl, output_type=OUTPUTS[size], description=name)
        pins = []
        for key in inputs:
            pin = unreal.CustomInput()
            pin.set_editor_property("input_name", key)
            pins.append(pin)
        made.set_editor_property("inputs", pins)
        extra = []
        for key, width in (outputs or {}).items():
            out = unreal.CustomOutput()
            out.set_editor_property("output_name", key)
            out.set_editor_property("output_type", OUTPUTS[width])
            extra.append(out)
        made.set_editor_property("additional_outputs", extra)
        for key, source in inputs.items():
            self.link(source, made, key)
        return made

    def set(self, **pins):
        """BASE_COLOR, METALLIC, SPECULAR, ROUGHNESS, EMISSIVE_COLOR, OPACITY, OPACITY_MASK, NORMAL, WORLD_POSITION_OFFSET, REFRACTION ..."""
        for pin, source in pins.items():
            source, out = source if isinstance(source, tuple) else (source, "")
            if isinstance(source, (int, float)):
                source = self.node("Constant", r=float(source))
            require(edit.connect_material_property(source, out, getattr(MP, "MP_" + pin)), f"connect {pin} in {self.path}")

    def save(self):
        edit.recompile_material(self.material)
        require(assets.save_loaded_asset(self.material, False), f"save {self.path}")
        return self.material


def make_instance(path, parent, values=None, pictures=None):
    """A material instance. values: {name: number or (r, g, b[, a])}, pictures: {name: texture path}."""
    instance = fresh(path, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    edit.set_material_instance_parent(instance, require(unreal.load_asset(parent), f"find {parent}") if isinstance(parent, str) else parent)
    # In 5.8 these return False even when they work, so read the values back instead.
    for name, value in (values or {}).items():
        if isinstance(value, (tuple, list)):
            edit.set_material_instance_vector_parameter_value(instance, name, unreal.LinearColor(*value))
            got = edit.get_material_instance_vector_parameter_value(instance, name)
            good = all(abs(a - b) < 0.001 + abs(b) * 0.001 for a, b in zip((got.r, got.g, got.b, got.a), value))
        else:
            edit.set_material_instance_scalar_parameter_value(instance, name, value)
            good = abs(edit.get_material_instance_scalar_parameter_value(instance, name) - value) < 0.001 + abs(value) * 0.001
        require(good, f"set {name} in {path}")
    for name, texture in (pictures or {}).items():
        texture = require(unreal.load_asset(texture), f"find the texture {texture}") if isinstance(texture, str) else texture
        edit.set_material_instance_texture_parameter_value(instance, name, texture)
        require(edit.get_material_instance_texture_parameter_value(instance, name) == texture, f"set {name} in {path}")
    edit.update_material_instance(instance)
    require(assets.save_loaded_asset(instance, False), f"save {path}")
    return instance


def make_switches():
    """MPC_Neon. Power: 1 normal, 0 blackout, every glowing city material multiplies by it. Wet: 1 rain-soaked, 0 dry.
    Rain: 1 raining. Broadcast: 1 when the big screens show the evidence at the end of the last mission."""
    collection = fresh(SWITCHES, unreal.MaterialParameterCollection, unreal.MaterialParameterCollectionFactoryNew())
    numbers = []
    for name, value in (("Power", 1), ("Wet", 1), ("Rain", 1), ("Broadcast", 0)):
        number = unreal.CollectionScalarParameter()
        number.set_editor_property("parameter_name", name)
        number.set_editor_property("default_value", value)
        numbers.append(number)
    if [str(n.get_editor_property("parameter_name")) for n in collection.get_editor_property("scalar_parameters")] != ["Power", "Wet", "Rain", "Broadcast"]:
        collection.set_editor_property("scalar_parameters", numbers)
        require(assets.save_loaded_asset(collection, False), "save MPC_Neon")
    return collection


# ---- Maps ----

def new_map(path):
    return require(unreal.EditorLoadingAndSavingUtils.new_blank_map(False), f"create {path}")


def save_map(world, path):
    require(unreal.EditorLoadingAndSavingUtils.save_map(world, path), f"save {path}")


def spawn(actor_class, location=(0, 0, 0), rotation=(0, 0, 0), name=None):
    """rotation: pitch, yaw, roll in degrees"""
    subsystem = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    actor = require(subsystem.spawn_actor_from_class(actor_class, unreal.Vector(*location), unreal.Rotator(pitch=rotation[0], yaw=rotation[1], roll=rotation[2])), "place an actor")
    if name:
        actor.set_actor_label(name)
    return actor


def place(world, file):
    """Puts everything from a placement file into the map. Positions are in cm.

    {"meshes": [{"mesh": "/Game/City/Props/SM_Lamp", "at": [[x, y, z, yaw, scale], ...], "data": [[r, g, b, glow], ...] or null,
                 "collision": true, "shadow": true, "cull": 30000}],
     "lights": [{"kind": "point" | "rect" | "spot", "at": [x, y, z], "turn": [pitch, yaw, roll], "color": [r, g, b], "candela": 50,
                 "reach": 1500, "size": [width, height], "angle": 60, "shadow": true, "fog": 1.0}]}
    A mesh with one copy and no data becomes a normal static mesh actor.
    """
    with open(file) as f:
        plan = json.load(f)
    count = 0
    for item in plan.get("meshes", []):
        mesh = require(unreal.load_asset(item["mesh"]), f"find {item['mesh']}")
        at, data = item["at"], item.get("data")
        count += len(at)
        if len(at) == 1 and not data:
            x, y, z, yaw, scale = at[0]
            actor = spawn(unreal.StaticMeshActor, (x, y, z), (0, yaw, 0), item["mesh"].rsplit("/", 1)[1])
            part = actor.static_mesh_component
            part.set_static_mesh(mesh)
            actor.set_actor_scale3d(unreal.Vector(scale, scale, scale))
            part.set_collision_profile_name("BlockAll" if item.get("collision", True) else "NoCollision")
            part.set_cast_shadow(item.get("shadow", True))
            if item.get("cull"):
                part.set_editor_property("ld_max_draw_distance", item["cull"])
            continue
        copies = [unreal.Transform(unreal.Vector(x, y, z), unreal.Rotator(yaw=yaw), unreal.Vector(s, s, s)) for x, y, z, yaw, s in at]
        width = len(data[0]) if data else 0
        actor = spawn(unreal.NeonInstances, name=item["mesh"].rsplit("/", 1)[1])
        actor.setup(mesh, copies, [n for row in data or [] for n in row], width, item.get("collision", False), item.get("shadow", True), item.get("cull", 0))
    for light in plan.get("lights", []):
        count += 1
        kind = {"point": unreal.PointLight, "rect": unreal.RectLight, "spot": unreal.SpotLight}[light["kind"]]
        actor = spawn(kind, light["at"], light.get("turn", (0, 0, 0)))
        part = actor.get_component_by_class(unreal.LocalLightComponent)
        part.set_mobility(unreal.ComponentMobility.MOVABLE)
        part.set_intensity_units(unreal.LightUnits.CANDELAS)
        part.set_intensity(light["candela"])
        part.set_attenuation_radius(light["reach"])
        part.set_light_color(unreal.LinearColor(*light["color"]))
        part.set_cast_shadows(light.get("shadow", True))
        part.set_volumetric_scattering_intensity(light.get("fog", 1.0))
        if light["kind"] == "rect":
            part.set_source_width(light["size"][0])
            part.set_source_height(light["size"][1])
            part.set_barn_door_angle(88)
        elif light["kind"] == "spot":
            part.set_outer_cone_angle(light.get("angle", 60))
            part.set_inner_cone_angle(light.get("angle", 60) * 0.5)
            part.set_source_radius(light.get("size", (10, 0))[0])
        else:
            part.set_source_radius(light.get("size", (10, 0))[0])
    return count
