"""The night: sky, fog, exposure, color. Every map uses it, so that all pictures show the same light as the game.

add_night(world, start, yaw) places
    Sky      a dome with low clouds that the city lights from below. It needs Tools/unreal/weather.py to have run once.
    Glow     a weak sky light that looks at the dome, so that puddles and open places show the sky
    Flash    the light of far lightning, switched off until ANeonWeather needs it. There is no moon behind these clouds.
    Fog      thin haze that lamps and signs light up
    Look     exposure, bloom and grading for the whole map
"""
import unreal

import neon

SKY = "/Game/FX/SM_Sky"

# Exposure is fixed, because Unreal's automatic one brightens a dark street until the neon burns out to white.
# At 0, a surface that glows with 1 is as bright as a white wall in daylight.
EXPOSURE = 0.3

LOOK = {
    "auto_exposure_method": unreal.AutoExposureMethod.AEM_MANUAL,
    "auto_exposure_apply_physical_camera_exposure": False,
    "auto_exposure_bias": EXPOSURE,
    # Dark walls and wet asphalt pass on more light than they really would. It fills the corners between the signs.
    "lumen_diffuse_color_boost": 2.0,
    # A narrow glow around everything bright and a very wide, faint one like wet air
    "bloom_method": unreal.BloomMethod.BM_SOG,
    "bloom_intensity": 0.8,
    "bloom_threshold": 0.6,
    "bloom4_size": 12.0,
    "bloom5_size": 34.0,
    "bloom6_size": 70.0,
    "bloom4_tint": unreal.LinearColor(0.085, 0.080, 0.085, 1),
    "bloom5_tint": unreal.LinearColor(0.070, 0.064, 0.072, 1),
    "bloom6_tint": unreal.LinearColor(0.050, 0.045, 0.055, 1),
    "lens_flare_intensity": 0.0,
    # Film curve: a soft toe keeps detail in dark corners, a long shoulder keeps color in the signs.
    "film_slope": 0.84,
    "film_toe": 0.50,
    "film_shoulder": 0.30,
    "film_black_clip": 0.0,
    "film_white_clip": 0.04,
    # Teal shadows, warm highlights
    "white_temp": 6350.0,
    "color_saturation": unreal.Vector4(1, 1, 1, 1.08),
    "color_contrast": unreal.Vector4(1, 1, 1, 1.04),
    "color_gain_shadows": unreal.Vector4(0.90, 1.02, 1.10, 1),
    "color_offset_shadows": unreal.Vector4(0.0, 0.0010, 0.0022, 0),
    "color_gain_highlights": unreal.Vector4(1.05, 1.0, 0.95, 1),
    "vignette_intensity": 0.42,
    "film_grain_intensity": 0.18,
    "scene_fringe_intensity": 0.22,
    "sharpen": 0.35,
}

FOG = {
    "fog_density": 0.045,
    "fog_height_falloff": 0.12,
    "fog_inscattering_luminance": unreal.LinearColor(0.012, 0.014, 0.026),
    "fog_max_opacity": 0.96,
    "start_distance": 0.0,
    # The dome has its own haze at the horizon.
    "fog_cutoff_distance": 95000.0,
    "enable_volumetric_fog": True,
    "volumetric_fog_scattering_distribution": 0.35,
    "volumetric_fog_albedo": unreal.Color(r=235, g=240, b=255, a=255),
    "volumetric_fog_extinction_scale": 1.0,
    "volumetric_fog_distance": 9000.0,
}


MIST = (0.16, 1.1, 0.0)  # density, how fast it thins out upwards, height in cm


def add_night(world, start=(0, 0, 200), yaw=0):
    if neon.assets.does_asset_exist(SKY):
        dome = neon.spawn(unreal.StaticMeshActor, name="Sky")
        dome.tags = ["NeonSky"]
        part = dome.static_mesh_component
        part.set_mobility(unreal.ComponentMobility.MOVABLE)
        part.set_static_mesh(neon.require(unreal.load_asset(SKY), f"find {SKY}"))
        part.set_collision_profile_name("NoCollision")
        part.set_cast_shadow(False)
        part.set_editor_property("affect_dynamic_indirect_lighting", False)
        part.set_editor_property("affect_distance_field_lighting", False)
        part.set_editor_property("visible_in_ray_tracing", False)

    glow = neon.spawn(unreal.SkyLight, (0, 0, 20000), name="Glow")
    light = glow.light_component
    light.set_mobility(unreal.ComponentMobility.MOVABLE)
    light.set_editor_property("real_time_capture", False)
    light.set_editor_property("source_type", unreal.SkyLightSourceType.SLS_CAPTURED_SCENE)
    light.set_editor_property("sky_distance_threshold", 80000.0)
    light.set_editor_property("lower_hemisphere_is_black", True)
    light.set_editor_property("cast_shadows", False)
    light.set_intensity(1.6)

    flash = neon.spawn(unreal.DirectionalLight, (0, 0, 20000), (-38, 35, 0), "Flash")
    flash.tags = ["NeonFlash", "KeepPower"]
    light = flash.light_component
    light.set_mobility(unreal.ComponentMobility.MOVABLE)
    light.set_intensity(0.0)
    light.set_light_color(unreal.LinearColor(0.72, 0.82, 1))
    light.set_cast_shadows(False)
    light.set_visibility(False)

    fog = neon.spawn(unreal.ExponentialHeightFog, (0, 0, 0), name="Fog").component
    for name, value in FOG.items():
        fog.set_editor_property(name, value)
    # Mist over the wet ground. ANeonWeather keeps it at the height of the street, which goes up and down by 20 m in this city.
    density, falloff, height = MIST
    fog.set_second_fog_density(density)
    fog.set_second_fog_height_falloff(falloff)
    fog.set_second_fog_height_offset(height)

    neon.spawn(unreal.PlayerStart, start, (0, yaw, 0), "Start")

    look = neon.spawn(unreal.PostProcessVolume, name="Look")
    look.set_editor_property("unbound", True)
    settings = look.get_editor_property("settings")
    for name, value in LOOK.items():
        settings.set_editor_property(f"override_{name}", True)
        settings.set_editor_property(name, value)
    look.set_editor_property("settings", settings)
