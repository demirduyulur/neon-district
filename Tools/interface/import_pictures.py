"""Brings the pictures of make_pictures.py into the game as /Game/Interface/T_Icons and T_Logo. Run it inside Unreal."""
import os
import sys

import unreal

sys.path.insert(0, os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), "Tools/unreal"))
import neon

SOURCE = os.path.expanduser("~/UnrealProjects/neon-assets/build/interface/")

for name in ("T_Icons", "T_Logo"):
    texture = neon.import_texture(SOURCE + name + ".png", "/Game/Interface/" + name, kind="ui", tile=False)
    # Icons are often drawn much smaller than they are stored.
    texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_SIMPLE_AVERAGE)
    texture.set_editor_property("filter", unreal.TextureFilter.TF_TRILINEAR)
    texture.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_UI)
    neon.require(neon.assets.save_loaded_asset(texture, False), "save " + name)
    print(name, texture.blueprint_get_size_x(), "x", texture.blueprint_get_size_y())
