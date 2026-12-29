"""Imports the signs: pictures, materials and one mesh per front. Run it inside Unreal, after Tools/city/sign_art.py and Tools/city/signs.py:

    ue_python Tools/unreal/signs.py signs.log          only what has changed since the last time
    SIGNS="materials" ue_python ...                    only the named parts: pictures, materials, meshes, map

M_Sign with one instance per page (M_SignA ...) are the light boxes, M_Neon the glass tubes, M_Screen the giant LED screens,
M_SignTicker the running text. All of them glow times Power. Broadcast = 1 shows T_Broadcast on every screen.
The map /Game/Lab/signs/L_Signs shows them with everything that the other packages have finished.
"""
import glob
import hashlib
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import unreal

import look
import neon

BUILD = os.path.expanduser("~/UnrealProjects/neon-assets/build/signs")
PLACE = "/Game/City/Signs"
MATERIALS = "/Game/Materials"

# A broken sign burns for a while and then stutters. s: random number of the sign, below 0.9 it's fine.
FLICKER = """
float k = frac(ID.x * 97.31), bad = step(0.9, ID.x);
float calm = smoothstep(0.42, 0.46, N.noise(float2(T * (0.35 + 0.5 * k), k * 61)));
float stutter = step(0.45, N.hash(float2(floor(T * 17) * 0.137, k * 31))) * 0.85 + 0.06;
float alive = lerp(1, lerp(stutter, 1, calm), bad);
"""


def base_inputs(g):
    return {"ID": g.node("TextureCoordinate", coordinate_index=1), "C": g.node("VertexColor"), "T": g.node("Time"), "Pw": g.shared("Power")}


def picture_object(g, pin, name):
    return g.node("TextureObjectParameter", parameter_name=pin, group="Pictures", texture=neon.require(unreal.load_asset(f"{PLACE}/{name}"), f"find {name}"), sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)


def make_sign(pages):
    g = neon.Graph(f"{MATERIALS}/M_Sign")
    art = g.picture("Art", f"{PLACE}/T_SignA", g.node("TextureCoordinate", coordinate_index=0))
    out = g.code(FLICKER + """
float3 art = Art.rgb * C.rgb;
Glow = art * ID.y * 10 * alive * Pw;
return art * 0.32 + 0.012;
""", {**base_inputs(g), "Art": (art, "RGB")}, 3, {"Glow": 3})
    g.set(BASE_COLOR=out, EMISSIVE_COLOR=(out, "Glow"), ROUGHNESS=0.16, SPECULAR=0.5)
    g.save()
    for page in pages:
        neon.make_instance(f"{MATERIALS}/M_Sign{page}", f"{MATERIALS}/M_Sign", pictures={"Art": f"{PLACE}/T_Sign{page}"})


def make_neon():
    g = neon.Graph(f"{MATERIALS}/M_Neon")
    out = g.code(FLICKER + """
// The middle of a tube looks whiter, because you look through more gas. Far away only the color is left.
float core = pow(saturate(dot(Nr, V)), 2.5), on = ID.y * 25 * alive * Pw;
float3 color = lerp(C.rgb, saturate(C.rgb * 0.8 + 0.25), core * 0.5 * saturate(1.3 - D / 1800));
Glow = color * on * (0.55 + 0.6 * core);
return 0.22;
""", {**base_inputs(g), "Nr": g.node("VertexNormalWS"), "V": g.node("CameraVectorWS"), "D": g.node("PixelDepth")}, 3, {"Glow": 3})
    g.set(BASE_COLOR=out, EMISSIVE_COLOR=(out, "Glow"), ROUGHNESS=0.12)
    g.save()


def make_ticker():
    g = neon.Graph(f"{MATERIALS}/M_SignTicker", has_pixel_animation=True)
    out = g.code("""
float row = floor(ID.x * 16), speed = 26 + 16 * frac(row * 0.37), seed = row * 173;
// The text jumps from lamp to lamp, like the real ones.
float2 lamp = float2(UV.x + floor(T * speed) + seed, UV.y);
float pixel = D / 100 * 0.0011 * Lamps / max(abs(dot(Nr, V)), 0.04);  // lamps per pixel of the player's screen
float2 texel = float2(frac(lamp.x / 2048) * 2048, row * 16 + clamp(lamp.y, 0, 15.99));
float sharp = Text.Load(int3(texel, 0)).r;
float soft = Texture2DSampleLevel(Text, TextSampler, texel / float2(2048, 256), clamp(log2(max(pixel, 1)), 0, 3)).r;
float dots = smoothstep(0.50, 0.30, length(frac(lamp) - 0.5));
float close = saturate(1.6 - pixel * 2.4);
float on = lerp(soft * 0.55, sharp * dots, close);
Glow = C.rgb * on * ID.y * 10 * Pw;
return lerp(0.02, 0.008 + 0.05 * dots, close);
""", {**base_inputs(g), "Nr": g.node("VertexNormalWS"), "V": g.node("CameraVectorWS"), "UV": g.node("TextureCoordinate", coordinate_index=0), "D": g.node("PixelDepth"), "Lamps": g.value("LampsPerMeter", 20), "Text": g.node("TextureObjectParameter", parameter_name="Text", group="Pictures", texture=neon.require(unreal.load_asset(f"{PLACE}/T_Ticker"), "find T_Ticker"), sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_GRAYSCALE)}, 3, {"Glow": 3})
    g.set(BASE_COLOR=out, EMISSIVE_COLOR=(out, "Glow"), ROUGHNESS=0.35)
    g.save()


SCREEN = """
struct Ads
{
	// The picture number n of this screen. Every screen runs through all eight in its own order.
	float number(float n, float seed) { return fmod(floor(seed * 97) + n * (1 + 2 * floor(frac(seed * 13.7) * 3.99)), 8); }

	// Place in the picture sheet. p: 0 to 1 on the screen, aspect: width / height of the screen
	float2 place(float2 p, float n, float tall, float aspect)
	{
		float own = tall > 0.5 ? 0.5 : 2;
		p = (p - 0.5) * (aspect > own ? float2(1, own / aspect) : float2(aspect / own, 1)) + 0.5;
		p = clamp(p, 0.003, 0.997);
		return tall > 0.5 ? (float2(fmod(n, 4), floor(n / 4)) + p) / float2(4, 2) : (float2(fmod(n, 2), floor(n / 2)) + p) / float2(2, 4);
	}

	// The evidence is a square picture. Its parts are laid out again so that they fill wide and high screens. z: 1 where there's a picture
	float3 evidence(float2 p, float aspect, float t)
	{
		float band = aspect > 1 ? 0.13 : 0.075;
		if (p.y > 1 - band) { float2 q = float2(aspect > 1 ? p.x : frac(p.x * 0.42 + t * 0.09), (p.y - 1 + band) / band); return float3(q.x, lerp(0.926, 0.998, q.y), 1); }
		p.y /= 1 - band;
		float a = aspect / (1 - band);
		float2 from, to, q;
		if (a > 1)
		{
			bool left = p.x < 0.46;
			from = left ? float2(0.06, 0.09) : float2(0.0, 0.365); to = left ? float2(0.95, 0.33) : float2(1.0, 0.92);
			q = float2(left ? p.x / 0.46 : (p.x - 0.46) / 0.54, p.y); a *= left ? 0.46 : 0.54;
		}
		else
		{
			bool top = p.y < 0.22;
			from = top ? float2(0.06, 0.09) : float2(0.27, 0.36); to = top ? float2(0.95, 0.33) : float2(0.77, 0.92);
			q = float2(p.x, top ? p.y / 0.22 : (p.y - 0.22) / 0.78); a /= top ? 0.22 : 0.78;
		}
		float own = (to.x - from.x) / (to.y - from.y);
		q = (q - 0.5) * (a > own ? float2(a / own, 1) : float2(1, own / a)) + 0.5;
		return float3(lerp(from, to, saturate(q)), all(abs(q - 0.5) < 0.5));
	}
};
Ads A;
float seed = ID.x, tall = step(0.5, ID.y), aspect = max(C.r, 0.01) / max(C.g, 0.01);
float2 size = C.rg * 64, p = UV;
// How much of the wall a pixel of the player's screen covers. Seen from the side it's more.
float slant = max(abs(dot(Nr, V)), 0.04), pixel = D / 100 * 0.0011, wide = pixel / slant;
// Lamps: 4 cm apart. Close up you see each one, far away they melt together.
float2 lamps = floor(size / 0.04), cell = p * lamps;
float near = saturate(1.5 - wide / 0.04 * 2.6);
if (near > 0) p = (floor(cell) + 0.5) / lamps;

float time = T + seed * 311;
float stay = 5.5 + 3.5 * frac(seed * 7.7), when = time / stay, slot = floor(when), second = frac(when) * stay;
float change = saturate((second - stay + 0.7) / 0.7), ease = change * change * (3 - 2 * change), way = floor(N.hash(float2(slot * 0.173, seed * 9)) * 5);

// Interference: lines of the picture jump sideways for a moment.
float tick = floor(T * 13), shock = step(0.988, N.hash(float2(tick * 0.071, seed * 3.3))) + change * step(3.5, way);
shock = max(shock, Bc > 0.001 && Bc < 0.999 ? 1 : 0);
float lines = floor(p.y * 24 + N.hash(float2(tick * 0.31, 2)) * 9), jump = (N.hash(float2(lines * 0.37, tick * 0.19)) - 0.5) * 0.35 * step(0.55, N.hash(float2(lines, tick * 0.7))) * shock;
p.x = frac(p.x + jump);

// Which of the two pictures, and where in it
float2 q = p; float next = 0;
if (way < 0.5) { q.x += ease; next = step(1, q.x); q.x = frac(q.x); }
else if (way < 1.5) next = step(frac(p.x * 7), ease * 1.02);
else if (way < 2.5) { next = step(0.5, change); q = (p - 0.5) * (next > 0.5 ? lerp(0.5, 1, ease) : lerp(1, 0.35, ease)) + 0.5; }
else if (way < 3.5) next = step(N.hash(floor(p * float2(16, 16 / aspect)) + slot * 0.7), ease * 1.02);
else next = step(0.5, change);
float age = next > 0.5 ? 0 : second / stay;
q = (q - 0.5) * (1 - 0.07 * age) + 0.5;
float n = A.number(slot + next, seed);
float level = clamp(log2(max(pixel / sqrt(slant) * (tall > 0.5 ? 512 : 1024) / max(size.x, 1), 1)) - 0.3, 0, 6);
float2 at = A.place(q, n, tall, aspect), split = float2(shock * 0.006 / (tall > 0.5 ? 4 : 2), 0);
float3 c;
[branch] if (tall > 0.5) { c = Texture2DSampleLevel(High, HighSampler, at, level).rgb; if (shock > 0) c.r = Texture2DSampleLevel(High, HighSampler, at + split, level).r; }
else { c = Texture2DSampleLevel(Wide, WideSampler, at, level).rgb; if (shock > 0) c.r = Texture2DSampleLevel(Wide, WideSampler, at + split, level).r; }
// A wave of light runs over some pictures.
c *= 1 + 0.35 * smoothstep(0.12, 0, abs(frac(time * 0.23) * 2.4 - 0.7 - q.x - q.y * 0.35)) * step(0.4, frac(seed * 5.1 + n * 0.37));

// Broadcast: block by block the evidence takes over.
[branch] if (Bc > 0.001)
{
	float taken = step(N.hash(floor(p * float2(20, 20 / aspect)) + 0.3) * 0.96, Bc);
	float3 e = A.evidence(p, aspect, T);
	float3 proof = lerp(float3(0.010, 0.014, 0.020), Texture2DSampleLevel(Proof, ProofSampler, e.xy, clamp(level - 1, 0, 5)).rgb, e.z);
	proof *= 1 + 0.25 * step(0.97, N.hash(float2(tick, 4))) - 0.12 * step(0.5, frac(p.y * 90 + T * 3));
	c = lerp(c, proof * 1.25, taken);
}
// Very bright pictures are dimmed, so that white doesn't burn out.
float bright = dot(c, float3(0.3, 0.59, 0.11));
c *= Strength / (1 + 0.9 * bright);
float dots = smoothstep(0.52, 0.30, length(frac(cell) - 0.5));
// Really close: each lamp has a red, a green and a blue part.
float3 part = saturate(1.5 - abs(frac(cell.x) * 3 - float3(0.5, 1.5, 2.5)) * 1.1) * 2.1;
c *= lerp(1, dots * 1.9, near) * lerp(1, part, saturate(1.4 - wide / 0.04 * 9));
Glow = c * Pw;
return 0.012 + 0.02 * dots * near;
"""


def make_screen():
    g = neon.Graph(f"{MATERIALS}/M_Screen", has_pixel_animation=True)
    out = g.code(SCREEN, {**base_inputs(g), "Nr": g.node("VertexNormalWS"), "V": g.node("CameraVectorWS"), "UV": g.node("TextureCoordinate", coordinate_index=0), "D": g.node("PixelDepth"), "Bc": g.shared("Broadcast"), "Strength": g.value("Strength", 3.6),
                          "Wide": picture_object(g, "Wide", "T_ScreenWide"), "High": picture_object(g, "High", "T_ScreenTall"), "Proof": picture_object(g, "Proof", "T_Broadcast")}, 3, {"Glow": 3})
    g.set(BASE_COLOR=out, EMISSIVE_COLOR=(out, "Glow"), ROUGHNESS=0.3)
    g.save()


def import_pictures(pages):
    for page in pages:
        neon.import_texture(f"{BUILD}/T_Sign{page}.png", f"{PLACE}/T_Sign{page}", "color", tile=False)
    for name in ("T_ScreenWide", "T_ScreenTall", "T_Broadcast"):
        picture = neon.import_texture(f"{BUILD}/{name}.png", f"{PLACE}/{name}", "color", tile=False)
        # Custom shader code doesn't tell the streaming how large a picture is on the player's screen.
        picture.set_editor_property("never_stream", True)
        neon.require(neon.assets.save_loaded_asset(picture, False), f"save {name}")
    ticker = neon.import_texture(f"{BUILD}/T_Ticker.png", f"{PLACE}/T_Ticker", "data")
    ticker.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_GRAYSCALE)
    ticker.set_editor_property("srgb", False)
    ticker.set_editor_property("never_stream", True)
    neon.require(neon.assets.save_loaded_asset(ticker, False), "save T_Ticker")


def import_meshes():
    """Only new and changed ones. Meshes that no longer exist are deleted."""
    listing = f"{BUILD}/imported.json"
    done = json.load(open(listing)) if os.path.exists(listing) else {}
    now, count, start = {}, 0, time.time()
    for path in sorted(glob.glob(f"{BUILD}/meshes/*.glb")):
        name = os.path.basename(path)[:-4]
        with open(path, "rb") as f:
            data = f.read()
        now[name] = hashlib.md5(data).hexdigest()
        if done.get(name) == now[name] and neon.assets.does_asset_exist(f"{PLACE}/{name}"):
            continue
        # Neon tubes have thousands of tiny triangles that no ray needs.
        parts = json.loads(data[20:20 + int.from_bytes(data[12:16], "little")])
        triangles = sum(a["count"] for a in parts["accessors"] if a["componentType"] == 5125) / 3
        neon.import_mesh(path, f"{PLACE}/{name}", ray_triangles=min(1.0, max(0.12, 900 / triangles)))
        count += 1
        if count % 50 == 0:
            print(f"SIGNS {count} meshes, {time.time() - start:.0f} s")
            json.dump({**done, **now}, open(listing, "w"))
            unreal.SystemLibrary.collect_garbage()
    for name in set(done) - set(now):
        if neon.assets.does_asset_exist(f"{PLACE}/{name}"):
            neon.assets.delete_asset(f"{PLACE}/{name}")
    json.dump(now, open(listing, "w"))
    print(f"SIGNS {count} of {len(now)} meshes imported in {time.time() - start:.0f} s")


def make_map():
    world = neon.new_map("/Game/Lab/signs/L_Signs")
    look.add_night(world, (-1200, 900, 200), 0)
    for package in ("streets", "buildings", "shops", "props", "signs"):
        own = f"{os.path.dirname(BUILD)}/{package}/place.json"
        ready = os.path.exists(own) and all(neon.assets.does_asset_exist(item["mesh"]) for item in json.load(open(own))["meshes"])
        spare = f"{os.path.dirname(BUILD)}/grey/{package}.json"
        if ready or os.path.exists(spare):
            print("SIGNS placed", package, neon.place(world, own if ready else spare), "" if ready else "gray")
    neon.save_map(world, "/Game/Lab/signs/L_Signs")


def main():
    wanted = os.environ.get("SIGNS", "pictures materials meshes map").split()
    pages = [os.path.basename(p)[6] for p in sorted(glob.glob(f"{BUILD}/T_Sign?.png"))]
    neon.make_switches()
    if "pictures" in wanted:
        import_pictures(pages)
        print("SIGNS pictures", len(pages) + 4)
    if "materials" in wanted:
        make_sign(pages)
        make_neon()
        make_ticker()
        make_screen()
        print("SIGNS materials")
    if "meshes" in wanted:
        import_meshes()
    if "map" in wanted:
        make_map()
    print("SIGNS done")


if __name__ == "__main__":
    main()
