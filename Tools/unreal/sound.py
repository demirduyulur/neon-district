"""Imports the sounds of Tools/sound into /Game/Audio and decides how loud, how far and how often each one plays.

  $S/bin/ue_python Tools/unreal/sound.py LOG          everything that changed
  NEON_SOUNDS="Rain Step" ... sound.py LOG            only these, with all their variants
  NEON_SOUND_LAB=1 ... sound.py LOG                   makes the empty map for Tools/sound/listen.py, nothing else

Every asset carries its own volume, reach and voice limit, so the game only needs the name. See Source/NeonDistrict/NeonAudio.h.
Other scripts can call place_spots(world) to put the sounds of the city into a map.
"""
import json
import os
import re
import sys

import unreal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import neon

ROOT = "/Game/Audio"
FILES = os.path.join(os.environ.get("NEON_ASSETS", os.path.expanduser("~/UnrealProjects/neon-assets")), "build/sound")

# How far sounds carry: full volume within the first number (cm), silent after the second, what is left of the high notes far away (Hz), and whether walls dampen them
REACH = {"Near": (150, 2400, 5000, True), "Street": (450, 7000, 2600, True), "Far": (900, 30000, 1300, True), "Sky": (6000, 150000, 900, False)}

# How many of a kind may play at once. The farthest one stops first.
LIMIT = {"Steps": 8, "Engines": 14, "Tires": 8, "Horns": 4, "Sirens": 3, "Crashes": 5, "Places": 9, "Tools": 5, "Screams": 5, "Interface": 6}

# Loudness in LUFS that arrives at the ears from close by, with the sliders at their defaults. Then reach, limit and priority.
MIX = {
    "Rain": (-27, None, None, 3), "RainRoof": (-26, None, None, 3), "RainUmbrella": (-28, None, None, 3), "City": (-33, None, None, 2), "Crowd": (-30, None, None, 2),
    "Thunder": (-21, "Sky", None, 3), "Helicopter": (-26, "Sky", "Places", 2),
    "Drips": (-32, "Near", "Places", 0.6), "Crossing": (-30, "Street", "Places", 1), "Jingle": (-31, "Near", "Places", 0.8), "Arcade": (-28, "Street", "Places", 1),
    "NeonBuzz": (-37, "Near", "Places", 0.5), "Hum": (-34, "Near", "Places", 0.5),
    "Step": (-31, "Near", "Steps", 1), "Run": (-28, "Near", "Steps", 1), "StepMetal": (-29, "Near", "Steps", 1),
    "Sport": (-21, "Street", "Engines", 2), "Taxi": (-23, "Street", "Engines", 1.2), "Van": (-23, "Street", "Engines", 1.2),
    "TireSpray": (-25, "Street", "Tires", 1), "TireSqueal": (-22, "Street", "Tires", 1.5), "GearChange": (-31, "Near", "Tools", 1.5), "Brake": (-30, "Street", "Tires", 0.8), "Pop": (-24, "Street", "Tools", 1.2),
    "DoorOpen": (-29, "Near", "Tools", 1.5), "DoorClose": (-27, "Near", "Tools", 1.5), "Horn": (-22, "Far", "Horns", 1.5), "Siren": (-22, "Far", "Sirens", 2),
    "CrashSmall": (-23, "Street", "Crashes", 1.5), "CrashMedium": (-19, "Far", "Crashes", 2), "CrashHeavy": (-15, "Far", "Crashes", 3),
    "PowerDown": (-17, "Sky", None, 4), "PowerUp": (-19, "Sky", None, 4), "Glitch": (-28, "Street", "Tools", 1.2), "Fuse": (-27, "Near", "Tools", 2), "Wrench": (-27, "Near", "Tools", 2),
    "Move": (-38, "Near", "Interface", 3), "Accept": (-32, "Near", "Interface", 4), "Back": (-34, "Near", "Interface", 4), "Message": (-29, "Near", "Interface", 4), "Warning": (-29, "Near", "Interface", 5), "Money": (-30, "Near", "Interface", 4), "Scream": (-24, "Street", "Screams", 1.5),
    "Heartbeat": (-27, "Near", "Interface", 3), "Objective": (-24, "Near", None, 5), "MissionDone": (-19, "Near", None, 6), "MissionFailed": (-20, "Near", None, 6), "MusicHit": (-18, None, None, 6),
    "MusicMenu": (-20, None, None, 8), "MusicCalm": (-27, None, None, 8), "MusicTension": (-24, None, None, 8), "MusicChase": (-19.5, None, None, 8), "MusicFinale": (-18, None, None, 8), "MusicCredits": (-19, None, None, 8),
}
# What the default sliders in NeonAudio.h take away: both the master and the group slider are squared.
DEFAULTS = {"Music": (0.8 * 0.7) ** 2, "Effects": (0.8 * 0.85) ** 2}


def put(thing, **values):
    for name, value in values.items():
        thing.set_editor_property(name, value)


def make_reach(name):
    full, end, dull, walls = REACH[name]
    asset = neon.fresh(f"{ROOT}/Mix/Reach{name}", unreal.SoundAttenuation, unreal.SoundAttenuationFactory())
    rules = asset.get_editor_property("attenuation")
    put(rules, attenuate=True, spatialize=True, distance_algorithm=unreal.AttenuationDistanceModel.NATURAL_SOUND, attenuation_shape=unreal.AttenuationShape.SPHERE, attenuation_shape_extents=unreal.Vector(full, 0, 0),
        falloff_distance=end - full, d_b_attenuation_at_max=-54, attenuate_with_lpf=True, lpf_radius_min=full, lpf_radius_max=end, lpf_frequency_at_min=20000, lpf_frequency_at_max=dull,
        enable_log_frequency_scaling=True, non_spatialized_radius_start=min(full, 300), non_spatialized_radius_end=min(full, 300) * 0.4,
        enable_occlusion=walls, occlusion_trace_channel=unreal.CollisionChannel.ECC_VISIBILITY, occlusion_low_pass_filter_frequency=1500, occlusion_volume_attenuation=0.6, occlusion_interpolation_time=0.4,
        # The farther away, the more of a sound comes from the walls.
        enable_reverb_send=True, reverb_send_method=unreal.ReverbSendMethod.LINEAR, reverb_distance_min=full, reverb_distance_max=min(end, 12000), reverb_wet_level_min=0.12, reverb_wet_level_max=0.6,
        enable_priority_attenuation=True, priority_attenuation_method=unreal.PriorityAttenuationMethod.LINEAR, priority_attenuation_distance_min=full, priority_attenuation_distance_max=end, priority_attenuation_min=1.0, priority_attenuation_max=0.3)
    asset.set_editor_property("attenuation", rules)
    neon.require(neon.assets.save_loaded_asset(asset, False), f"save {name}")
    return asset


def make_limit(name):
    asset = neon.fresh(f"{ROOT}/Mix/Limit{name}", unreal.SoundConcurrency, unreal.SoundConcurrencyFactory())
    rules = asset.get_editor_property("concurrency")
    put(rules, max_count=LIMIT[name], limit_to_owner=False, resolution_rule=unreal.MaxConcurrentResolutionRule.STOP_FARTHEST_THEN_OLDEST, voice_steal_release_time=0.08)
    asset.set_editor_property("concurrency", rules)
    neon.require(neon.assets.save_loaded_asset(asset, False), f"save {name}")
    return asset


def make_group(name):
    asset = neon.fresh(f"{ROOT}/Mix/{name}", unreal.SoundSubmix, unreal.SoundSubmixFactory())
    neon.require(neon.assets.save_loaded_asset(asset, False), f"save {name}")
    return asset


def import_sound(name, facts, reaches, limits, groups):
    path = f"{ROOT}/{name}"
    task = unreal.AssetImportTask()
    factory = unreal.SoundFactory()
    factory.set_editor_property("auto_create_cue", False)
    put(task, filename=os.path.join(FILES, f"{name}.wav"), destination_path=ROOT, destination_name=name, automated=True, replace_existing=True, save=False, factory=factory)
    neon.tools.import_asset_tasks([task])
    wave = neon.require(unreal.load_asset(path), f"import {name}")
    music = name.startswith("Music") and name != "MusicHit"
    kind = re.sub(r"\d+$", "", name)
    kind = kind.removesuffix("High") if music else kind
    target, reach, limit, priority = MIX[kind]
    group = "Music" if name.startswith("Music") else "Effects"
    # Both layers of a piece were mixed together, so the second one gets the volume of the first.
    volume = 10 ** ((target - facts["lufs"]) / 20) / DEFAULTS[group]
    put(wave, looping=facts["loop"], volume=volume, priority=priority, sound_submix_object=groups[group], attenuation_settings=reaches[reach] if reach else None, concurrency_set=unreal.Set(unreal.SoundConcurrency), override_concurrency=False,
        # Loops out of earshot rest and come back by themselves. Music keeps its place even when a layer is silent.
        virtualization_mode=unreal.VirtualizationMode.PLAY_WHEN_SILENT if music else unreal.VirtualizationMode.RESTART if facts["loop"] else unreal.VirtualizationMode.DISABLED)
    if limit:
        wave.set_editor_property("concurrency_set", {limits[limit]})
    short = facts["loop"] and facts["seconds"] < 4.5
    if short:
        # Short loops repeat all the time and many play at once: exact to the sample and cheap.
        wave.set_sound_asset_compression_type(unreal.SoundAssetCompressionType.PCM)
    else:
        wave.set_sound_asset_compression_type(unreal.SoundAssetCompressionType.BINK_AUDIO)
        wave.set_editor_property("compression_quality", 70 if music else 50)
    wave.set_editor_property("loading_behavior", unreal.SoundWaveLoadingBehavior.PRIME_ON_LOAD if facts["seconds"] > 20 else unreal.SoundWaveLoadingBehavior.RETAIN_ON_LOAD)
    neon.require(neon.assets.save_loaded_asset(wave, False), f"save {path}")
    return wave


def make_lab():
    """A floor and a wall. Whatever happens there comes from Tools/sound/listen.py."""
    path = "/Game/Lab/sound/L_Sound"
    world = neon.new_map(path)
    cube = unreal.load_asset("/Engine/BasicShapes/Cube")
    for at, size in (((0, 0, -50), (400, 400, 1)), ((0, -1500, 300), (40, 0.4, 6))):
        block = neon.spawn(unreal.StaticMeshActor, at)
        block.static_mesh_component.set_static_mesh(cube)
        block.set_actor_scale3d(unreal.Vector(*size))
    neon.spawn(unreal.PlayerStart, (0, 0, 100))
    # No player of the game and no weather, so nobody else touches the sound.
    world.get_world_settings().set_editor_property("default_game_mode", unreal.GameModeBase)
    neon.save_map(world, path)


def main():
    with open(os.path.join(FILES, "sounds.json")) as f:
        listed = json.load(f)
    wanted = set(os.environ.get("NEON_SOUNDS", "").split())
    unknown = {re.sub(r"\d+$", "", n).removesuffix("High") for n in listed} - set(MIX)
    if unknown:
        raise RuntimeError(f"no loudness for {sorted(unknown)}")
    reaches = {name: make_reach(name) for name in REACH}
    limits = {name: make_limit(name) for name in LIMIT}
    groups = {name: make_group(name) for name in DEFAULTS}
    # The assets remember nothing about their files, so a list next to the files does.
    done_file = os.path.join(FILES, "imported.json")
    done = json.load(open(done_file)) if os.path.exists(done_file) else {}
    rules = os.path.getmtime(os.path.abspath(__file__))
    count = 0
    for name, facts in listed.items():
        file = os.path.join(FILES, f"{name}.wav")
        stamp = [os.path.getmtime(file), rules]
        chosen = name in wanted or re.sub(r"\d+$", "", name) in wanted
        if chosen or (not wanted and (done.get(name) != stamp or not neon.assets.does_asset_exist(f"{ROOT}/{name}"))):
            wave = import_sound(name, facts, reaches, limits, groups)
            done[name] = stamp
            count += 1
            print(f"{name}: {wave.get_editor_property('duration'):.2f} s, {wave.get_editor_property('num_channels')} channels, volume {wave.get_editor_property('volume'):.2f}, loop {wave.get_editor_property('looping')}")
    # What no longer exists in the list is gone from the game, too.
    for path in neon.assets.list_assets(ROOT, recursive=False):
        name = path.split(".")[0].rsplit("/", 1)[1]
        if name not in listed:
            neon.assets.delete_asset(path)
            print("deleted", name)
    with open(done_file, "w") as f:
        json.dump(done, f)
    print(f"SOUNDS {count} imported, {len(listed)} in total")


if __name__ == "__main__":
    make_lab() if os.environ.get("NEON_SOUND_LAB") else main()
