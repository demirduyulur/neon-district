"""Sky, rain and splashes: imports their meshes and makes their materials. Run it inside Unreal, after Tools/city/weather_meshes.py and surfaces.py:

    ue_python Tools/unreal/weather.py weather.log

/Game/FX/SM_Sky, M_Sky         the dome that look.py places. Flash and FlashFrom are for lightning.
/Game/FX/SM_Rain, M_Rain       streaks around the camera. ANeonWeather moves the mesh with the camera. M_RainFar: whole sheets of rain farther away.
/Game/FX/SM_Splash, M_Splash   small crowns of water where the drops land

Rain and splashes read Roofs, a picture that ANeonWeather keeps up to date: the highest surface at every place around the
camera. No drop falls below it, so it stays dry under bridges, awnings and in tunnels.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import unreal

import neon
from surfaces import picture_object

BUILD = os.path.expanduser("~/UnrealProjects/neon-assets/build/weather")
RAIN_BOX = (18.0, 18.0, 10.0)  # both the same as in weather_meshes.py
SHEET_BOX = (56.0, 56.0, 16.0)


def make_sky():
    g = neon.Graph("/Game/FX/M_Sky", shading="unlit", is_sky=True)
    out = g.code("""
float3 d = normalize(P - Cam);
float up = max(d.z, 0);
// Two layers of clouds on a flat ceiling, drifting apart
float2 at = d.xy / (up + 0.16);
float4 a = N.look(Noise, NoiseSampler, at * 0.085 + T * float2(0.00050, 0.00022)), b = N.look(Noise, NoiseSampler, at.yx * 0.29 - T * float2(0.00090, 0.00035));
float cloud = smoothstep(0.18, 0.92, a.r * 0.66 + b.g * 0.34), low = exp(-up * 4.5);
// The city below colors them: violet and teal above the signs, warm where the street lamps are
float3 city = lerp(lerp(float3(0.026, 0.017, 0.046), float3(0.012, 0.030, 0.044), smoothstep(0.35, 0.7, a.g)), float3(0.055, 0.031, 0.022), low * 0.6);
float3 color = city * (0.22 + 1.05 * cloud) * (0.55 + 1.5 * low) * lerp(0.22, 1, Power);
// Lightning lights the clouds from inside, strongest around the place where it strikes
float near = pow(saturate(dot(d, normalize(From.xyz))), 6);
return color + Flash * float3(0.55, 0.68, 1.0) * (0.05 + 1.4 * near) * (0.25 + cloud * cloud);
""", {"P": g.node("WorldPosition"), "Cam": g.node("CameraPositionWS"), "T": g.node("Time"), "Power": g.shared("Power"), "Flash": g.value("Flash", 0),
      "From": g.value("FlashFrom", (1, 0, 0.2)), "Noise": picture_object(g, "T_Noise")}, 3)
    g.set(EMISSIVE_COLOR=out)
    g.save()


def translucent(path):
    return neon.Graph(path, blend="translucent", two_sided=True, translucency_lighting_mode=unreal.TranslucencyLightingMode.TLM_VOLUMETRIC_PER_VERTEX_NON_DIRECTIONAL,
                      cast_ray_traced_shadows=False, max_world_position_offset_displacement=3000.0)


def corner_inputs(g, roofs=True):
    """What the vertex code of a card needs. L is the place in the mesh, so it stays the same when the mesh follows the camera."""
    inputs = {
        "P": g.node("WorldPosition", world_position_shader_offset=unreal.WorldPositionIncludedOffsets.WPT_EXCLUDE_ALL_SHADER_OFFSETS),
        "L": g.node("LocalPosition", included_offsets=unreal.PositionIncludedOffsets.EXCLUDE_OFFSETS, local_origin=unreal.LocalPositionOrigin.PRIMITIVE),
        "Cam": g.node("CameraPositionWS"), "UV": g.node("TextureCoordinate", coordinate_index=0), "ID": g.node("TextureCoordinate", coordinate_index=1),
        "C": g.node("VertexColor"), "T": g.node("Time"), "Rain": g.shared("Rain"),
    }
    if roofs:
        inputs["Roofs"] = picture_object(g, "T_Roofs", "Roofs")
    return inputs


def faint_light(g):
    """The sky's share, so that rain doesn't vanish where no lamp reaches"""
    return g.code("return float3(0.010, 0.012, 0.017) * lerp(0.4, 1, Power);", {"Power": g.shared("Power")}, 3)


def make_rain():
    g = translucent("/Game/FX/M_Rain")
    move = g.code("""
float3 cam = Cam / 100, box = float3(%.1f, %.1f, %.1f);
// Every corner knows where the middle of its card is.
float3 middle = L / 100 - float3(0, (UV.x - 0.5) * 0.004, (0.5 - UV.y) * 0.3);
float3 fall = float3(Wind.xy * (0.85 + 0.3 * C.r), -(7.0 + 2.2 * ID.y));
// The rain fills a box around the camera. What leaves it on one side comes back on the other.
float3 at = middle + fall * T;
at = cam + (frac((at - cam) / box + 0.5) - 0.5) * box;
float3 along = normalize(fall), view = cam - at;
float far = length(view);
float3 side = normalize(cross(along, view / max(far, 0.01)));
// Thinner than a pixel would flicker, so far streaks get wider and fainter instead.
float width = 0.0022 + 0.0034 * C.g * C.g, wide = max(width, far * 0.00125);
float show = step(ID.x, Rain) * (at.z > N.roof(Roofs, at.xy).x) * saturate((far - 0.7) / 1.3) * saturate((box.x * 0.5 - far) / 1.5);
Fade = show * width / wide * (0.45 + 0.55 * C.b);
at += (side * (UV.x - 0.5) * wide + along * (0.5 - UV.y) * (0.22 + 0.30 * ID.y)) * (show > 0);
return at * 100 - P;
""" % RAIN_BOX, {**corner_inputs(g), "Wind": g.value("Wind", (0.9, 0.5, 0))}, 3, {"Fade": 1})
    g.set(WORLD_POSITION_OFFSET=move)
    out = g.code("""
float x = UV.x * 2 - 1, body = (1 - x * x) * (1 - x * x), ends = smoothstep(0, 0.35, UV.y) * smoothstep(1, 0.6, UV.y);
return saturate(body * ends * Fade * 0.85);
""", {"UV": g.node("TextureCoordinate", coordinate_index=0), "Fade": g.node("VertexInterpolator", {"": (move, "Fade")})}, 1)
    g.set(BASE_COLOR=1.0, OPACITY=out, EMISSIVE_COLOR=faint_light(g))
    g.save()


def make_far_rain():
    g = translucent("/Game/FX/M_RainFar")
    move = g.code("""
float3 cam = Cam / 100, box = float3(%.1f, %.1f, %.1f);
float3 middle = L / 100 - float3(0, (UV.x - 0.5) * 0.004, (0.5 - UV.y) * 0.3);
float3 fall = float3(Wind.xy, -(7.5 + 1.5 * ID.y));
float3 at = middle + fall * T;
at = cam + (frac((at - cam) / box + 0.5) - 0.5) * box;
float3 along = normalize(fall), view = cam - at;
float far = length(view.xy);
float3 side = normalize(cross(along, view / max(length(view), 0.01)));
float show = step(ID.x, Rain) * saturate((far - 7) / 3) * saturate((box.x * 0.5 - far) / 7);
Fade = show; Seed = C.r;
at += (side * (UV.x - 0.5) * 3.2 + along * (0.5 - UV.y) * 4.5) * (show > 0);
return at * 100 - P;
""" % SHEET_BOX, {**corner_inputs(g, roofs=False), "Wind": g.value("Wind", (0.9, 0.5, 0))}, 3, {"Fade": 1, "Seed": 1})
    g.set(WORLD_POSITION_OFFSET=move)
    out = g.code("""
// 22 streaks side by side, each at its own height. Their edges are as soft as a pixel is wide.
float lane = UV.x * 22, i = floor(lane), x = abs(frac(lane) - 0.5) * 2;
float2 dice = N.hash2(float2(i + 0.5, Seed * 97));
float y = (UV.y - dice.x * 0.75) / 0.25, soft = saturate(D * 0.000022);
float body = saturate(1 - x / max(0.16, soft * 6.0)) * min(1, 0.16 / max(soft * 6.0, 0.01));
return body * smoothstep(0, 0.4, y) * smoothstep(1, 0.6, y) * (0.3 + 0.7 * dice.y) * Fade * 0.32;
""", {"UV": g.node("TextureCoordinate", coordinate_index=0), "D": g.node("PixelDepth"), "Fade": g.node("VertexInterpolator", {"": (move, "Fade")}), "Seed": g.node("VertexInterpolator", {"": (move, "Seed")})}, 1)
    g.set(BASE_COLOR=1.0, OPACITY=out, EMISSIVE_COLOR=faint_light(g))
    g.save()


def make_splash():
    g = translucent("/Game/FX/M_Splash")
    # Every card shows one drop after another. The count of drops so far picks the next place in its cell.
    move = g.code("""
float3 cam = Cam / 100;
float2 cell = L.xy / 100 - float2(0, (UV.x - 0.5) * 0.05);
cell += 20 * round((cam.xy - cell) / 20);
float turn = T * (2.6 + ID.y) + ID.x * 17, drop = floor(turn);
float3 dice = N.hash3(float2(drop * 0.173 + C.r * 7.1, dot(cell, float2(0.71, 1.37)) + C.g * 3.3)), ground = N.roof(Roofs, cell);
float2 off = (dice.xy - 0.5) * 0.48;
float3 at = float3(cell + off, ground.x + dot(off, ground.yz));
float far = length(cam - at), size = 0.030 + 0.045 * dice.z;
float show = step(frac(dice.z * 7.7), Rain) * saturate((9.5 - far) / 3) * saturate((far - 0.5) / 0.5) * step(0.01, Rain);
Fade = show; Age = turn - drop; Seed = dice.x;
float3 side = normalize(cross(float3(0, 0, 1), cam - at));
at += (side * (UV.x - 0.5) + float3(0, 0, 1 - UV.y)) * size * (show > 0);
return at * 100 - P;
""", corner_inputs(g), 3, {"Fade": 1, "Age": 1, "Seed": 1})
    g.set(WORLD_POSITION_OFFSET=move)
    out = g.code("""
// A few droplets fly up and out from the middle, above a low ring.
float2 p = float2(UV.x - 0.5, 1 - UV.y);
float mask = 0;
for (int i = 0; i < 5; ++i)
{
	float2 go = float2((i - 2) * 0.22 + (N.hash1(Seed * 91 + i) - 0.5) * 0.2, 1.5 + 0.8 * N.hash1(Seed * 57 + i * 3));
	float2 at = go * Age - float2(0, 1.9 * Age * Age);
	mask = max(mask, saturate(1.6 - length(p - at) / (0.045 + 0.03 * (1 - Age))));
}
float ring = saturate(1 - abs(length(p * float2(1, 3.2)) - Age * 0.48) / 0.05) * step(p.y, 0.16);
return saturate(max(mask, ring * 0.6) * (1 - Age) * Fade * 0.8);
""", {"UV": g.node("TextureCoordinate", coordinate_index=0), **{name: g.node("VertexInterpolator", {"": (move, name)}) for name in ("Fade", "Age", "Seed")}}, 1)
    g.set(BASE_COLOR=1.0, OPACITY=out, EMISSIVE_COLOR=faint_light(g))
    g.save()


def make_roofs():
    """What the game shows until ANeonWeather has looked around: open sky everywhere. A black picture means the highest surface is at 0."""
    path = "/Game/Textures/T_Roofs"
    if not neon.assets.does_asset_exist(path):
        neon.require(neon.assets.duplicate_asset("/Engine/EngineResources/Black", path), "make T_Roofs")
        texture = unreal.load_asset(path)
        texture.set_editor_property("srgb", False)
        neon.require(neon.assets.save_loaded_asset(texture, False), "save T_Roofs")


def main():
    neon.make_switches()
    make_roofs()
    make_sky()
    make_rain()
    make_far_rain()
    make_splash()
    print("made the materials")
    for name in ("Sky", "Rain", "Splash"):
        mesh = neon.import_mesh(f"{BUILD}/SM_{name}.glb", f"/Game/FX/SM_{name}", {f"M_{m}": f"/Game/FX/M_{m}" for m in (name, "RainFar")}, nanite=False)
        print(name, mesh.get_num_triangles(0), "triangles", mesh.get_bounding_box().max)


if __name__ == "__main__":
    main()
