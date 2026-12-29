"""Builds /Game/Maps/TestStreet, the gray street that the Stage 1 benchmark flies through.

Runs inside the Unreal editor. bench.sh starts it when the map is missing, so to rebuild the
street, delete Content/Maps/TestStreet.umap and run bench.sh. Stage 2 replaces this street.
"""
import random

import unreal

MAP = "/Game/Maps/TestStreet"
FOLDER = "/Game/TestStreet"

# In cm. The street runs along X from 0 to LENGTH, with the middle of the road at Y = 0.
LENGTH = 30000
ROAD = 600  # from the middle to the curb
FACADE = 1000  # from the middle to the buildings
FLOOR = 350

# Linear color, roughness, glow. Low roughness looks wet.
SURFACES = {
    "Asphalt": ((0.02, 0.02, 0.022), 0.12, 0),
    "Sidewalk": ((0.07, 0.07, 0.075), 0.4, 0),
    "Concrete": ((0.12, 0.12, 0.13), 0.8, 0),
    "Brick": ((0.1, 0.05, 0.04), 0.85, 0),
    "WindowWarm": ((1, 0.62, 0.3), 0.5, 0.4),
    "WindowCold": ((0.55, 0.75, 1), 0.5, 0.3),
    "NeonPink": ((1, 0.05, 0.45), 0.5, 2),
    "NeonCyan": ((0.02, 0.8, 1), 0.5, 1.2),
    "NeonAmber": ((1, 0.4, 0.03), 0.5, 2),
}

levels = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
assets = unreal.get_editor_subsystem(unreal.EditorAssetSubsystem)


def require(result, action):
    """Editor functions return False or None when they fail. This makes that an error."""
    if not result:
        raise RuntimeError(f"Unreal couldn't {action}")
    return result


def spawn(actor_class, x, y, z, rotation=unreal.Rotator()):
    return require(actors.spawn_actor_from_class(actor_class, unreal.Vector(x, y, z), rotation), "place an actor")


def make_surfaces():
    """One material, and an instance of it for each surface."""
    if assets.does_directory_exist(FOLDER):
        require(assets.delete_directory(FOLDER), "remove the old materials")
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    edit = unreal.MaterialEditingLibrary

    material = require(tools.create_asset("M_Surface", FOLDER, unreal.Material, unreal.MaterialFactoryNew()), "create a material")
    color = edit.create_material_expression(material, unreal.MaterialExpressionVectorParameter, -600, 0)
    roughness = edit.create_material_expression(material, unreal.MaterialExpressionScalarParameter, -600, 250)
    glow = edit.create_material_expression(material, unreal.MaterialExpressionScalarParameter, -600, 400)
    light = edit.create_material_expression(material, unreal.MaterialExpressionMultiply, -300, 300)
    for expression, name in ((color, "Color"), (roughness, "Roughness"), (glow, "Glow")):
        expression.set_editor_property("parameter_name", name)
    require(edit.connect_material_expressions(color, "", light, "A"), "connect the material")
    require(edit.connect_material_expressions(glow, "", light, "B"), "connect the material")
    require(edit.connect_material_property(color, "", unreal.MaterialProperty.MP_BASE_COLOR), "connect the material")
    require(edit.connect_material_property(roughness, "", unreal.MaterialProperty.MP_ROUGHNESS), "connect the material")
    require(edit.connect_material_property(light, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR), "connect the material")
    edit.recompile_material(material)

    surfaces = {}
    for name, (rgb, rough, strength) in SURFACES.items():
        instance = require(tools.create_asset(f"MI_{name}", FOLDER, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew()), "create a material")
        edit.set_material_instance_parent(instance, material)
        # In 5.8 these three return False even when they work, so read the values back instead.
        edit.set_material_instance_vector_parameter_value(instance, "Color", unreal.LinearColor(*rgb))
        edit.set_material_instance_scalar_parameter_value(instance, "Roughness", rough)
        edit.set_material_instance_scalar_parameter_value(instance, "Glow", strength)
        paint = edit.get_material_instance_vector_parameter_value(instance, "Color")
        got = (paint.r, paint.g, paint.b, edit.get_material_instance_scalar_parameter_value(instance, "Roughness"),
               edit.get_material_instance_scalar_parameter_value(instance, "Glow"))
        require(all(abs(a - b) < 0.001 for a, b in zip(got, (*rgb, rough, strength))), f"set up the surface {name}")
        surfaces[name] = instance
    return surfaces


def build_street(surfaces):
    cube = require(unreal.load_asset("/Engine/BasicShapes/Cube"), "load the cube")  # 100 cm wide
    dice = random.Random(1)  # the same street every time

    def box(surface, x, y, z, length, width, height):
        """Sizes along X, Y and Z. x and y are the middle, z is the bottom."""
        actor = spawn(unreal.StaticMeshActor, x, y, z + height / 2)
        actor.static_mesh_component.set_static_mesh(cube)
        actor.static_mesh_component.set_material(0, surfaces[surface])
        actor.set_actor_scale3d(unreal.Vector(length / 100, width / 100, height / 100))

    box("Asphalt", LENGTH / 2, 0, -100, LENGTH + 2000, 2 * ROAD, 100)
    for x in (-1000, LENGTH + 1000):
        box("Concrete", x, 0, 0, 1000, 2 * FACADE, 20 * FLOOR)

    neon = [name for name in surfaces if name.startswith("Neon")]
    for side in (-1, 1):
        box("Sidewalk", LENGTH / 2, side * (ROAD + FACADE) / 2, -85, LENGTH + 2000, FACADE - ROAD, 100)

        left = -500
        number = 0
        while left < LENGTH + 500:
            width = dice.randrange(1200, 2600, 100)
            floors = dice.randrange(5, 18)
            middle = left + width / 2
            box(dice.choice(("Concrete", "Brick")), middle, side * (FACADE + 750), 0, width, 1500, floors * FLOOR)
            for floor in range(1, floors):
                for window in range(200, width - 100, 400):
                    if dice.random() < 0.3:
                        box(dice.choice(("WindowWarm", "WindowCold")), left + window, side * FACADE, floor * FLOOR + 100, 250, 10, 160)

            # A neon sign on every building. Every other one also lights the street.
            sign = dice.choice(neon)
            box(sign, middle, side * (FACADE - 90), 550, 20, 160, 600)
            if number % 2 == 0:
                lamp = spawn(unreal.PointLight, middle, side * (FACADE - 250), 600).point_light_component
                lamp.set_mobility(unreal.ComponentMobility.MOVABLE)
                lamp.set_intensity_units(unreal.LightUnits.CANDELAS)
                lamp.set_intensity(200)
                lamp.set_attenuation_radius(1500)
                lamp.set_light_color(unreal.LinearColor(*SURFACES[sign][0]))
                lamp.set_cast_shadows(False)
            left += width
            number += 1


def add_night():
    moon = spawn(unreal.DirectionalLight, 0, 0, 5000, unreal.Rotator(pitch=-50, yaw=35)).light_component
    moon.set_mobility(unreal.ComponentMobility.MOVABLE)
    moon.set_intensity(1)  # lux
    moon.set_light_color(unreal.LinearColor(0.6, 0.75, 1))
    fog = spawn(unreal.ExponentialHeightFog, 0, 0, 0).component
    fog.set_fog_density(0.03)
    fog.set_fog_inscattering_color(unreal.LinearColor(0.03, 0.036, 0.09))
    spawn(unreal.PlayerStart, 1500, 0, 200)

    # Unreal's automatic exposure brightens a dark street until the neon burns out to white. So it's fixed.
    look = spawn(unreal.PostProcessVolume, 0, 0, 0)
    look.set_editor_property("unbound", True)
    settings = look.get_editor_property("settings")
    for name, value in (
        ("auto_exposure_method", unreal.AutoExposureMethod.AEM_MANUAL),
        ("auto_exposure_apply_physical_camera_exposure", False),
        ("auto_exposure_bias", 1),
        ("bloom_intensity", 1.5),
    ):
        settings.set_editor_property(f"override_{name}", True)
        settings.set_editor_property(name, value)
    look.set_editor_property("settings", settings)


require(levels.new_level(MAP), "create the map")
build_street(make_surfaces())
add_night()
require(assets.save_directory(FOLDER), "save the materials")
require(levels.save_current_level(), "save the map")
unreal.log("TEST_STREET_DONE")  # the editor's exit code is 0 even after an error, so bench.sh looks for this
