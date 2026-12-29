"""Puts the vehicles into the project: ten materials, the lettering and the meshes that Tools/city/cars.py has made.

    ~/UnrealProjects/neon-assets/tools/venv/bin/python Tools/city/cars.py      (makes the .glb files)
    then run this file in the Unreal editor (UnrealEditor-Cmd ... -run=pythonscript -script=Tools/unreal/cars.py)
    NEON_CARS="materials" or "Taxi Hako" in the environment limits it to some parts.

What the materials read from each car, either as custom primitive data of the component or as per-instance data of ANeonInstances:
    0 1 2   paint, linear RGB. All zero: the parameter Paint
    3       headlights, 0 or 1. The tail lamps glow with them.
    4       brake lamps
    5       reversing lamps
    6       indicator: -1 left, 1 right, 2 both, 0 off. The blinking happens here.
    7       siren
And from the mesh:
    UV0     meters (v runs down on upright surfaces), for raindrops and flakes
    UV1     paint: a place in the lettering picture, 0 0 is none. Lamps: which side (0 left, 1 right) and what kind (see each lamp)
    color   multiplies the paint. With a fourth number of 1 it's the color itself and the paint doesn't matter.
"""
import json
import os
import sys

import unreal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import neon

BUILD = os.path.expanduser("~/UnrealProjects/neon-assets/build/cars")
ART = "/Game/Vehicles/T_CarArt"

# Raindrops on paint and glass. p: meters. Returns the slope of the water (xy) and how much of the surface is a drop (z).
DROPS = """
struct Droplets
{
	NeonLibrary N;

	// Beads that sit still, tremble a little and are washed away now and then
	float3 beads(float2 p, float t, float amount)
	{
		float3 sum = 0;
		float size = length(fwidth(p));
		for (int k = 0; k < 2; ++k)
		{
			float scale = k ? 58 : 124;
			float2 q = p * scale + k * 3.7, cell = floor(q);
			float when = t * 0.045 + N.hash(cell + 5.1), age = frac(when);
			float3 h = N.hash3(cell + floor(when) * 1.31);
			float r = (0.16 + 0.30 * h.z * h.z) * saturate(age * 6) * (1 - 0.04 * sin(t * 9 + h.x * 40));
			float2 d = (q - cell - 0.5 - (h.xy - 0.5) * (1 - 2 * r)) / max(r, 0.01);
			float there = step(h.z * 0.2 + 0.8 * h.x, amount) * smoothstep(1.1, 0.8, length(d)) * saturate(1.6 - size * scale * 2.2);
			sum += float3(d * there * 0.75, there);
		}
		return sum;
	}

	// Drops that run down and leave a thin trail. v has to run down.
	float3 runs(float2 p, float t, float amount)
	{
		float size = length(fwidth(p));
		float x = p.x * 21, column = floor(x);
		float a = N.hash1(column + 3.1), b = N.hash1(column * 1.7 + 9.2);
		float way = p.y * 1.3 - t * (0.10 + 0.22 * a) + b * 13;
		float y = frac(way), id = floor(way);
		float bend = (N.noise(float2(column * 7.1, p.y * 17)) - 0.5) * 0.55;
		float side = frac(x) - 0.5 - bend;
		float trail = smoothstep(0.25, 0.93, y) * step(y, 0.93);
		float width = 0.055 + 0.05 * trail;
		float head = length(float2(side / 0.13, (y - 0.93) * 16 / 1.3 / 0.9));
		float there = step(N.hash(float2(column, id)), amount) * saturate(1.5 - size * 60);
		float3 drop = float3(side / 0.13, (y - 0.93) * 13, 1) * smoothstep(1, 0.7, head);
		float3 streak = float3(side / width * 0.5, 0, 0.45) * smoothstep(1, 0.6, abs(side) / width) * trail * smoothstep(0.2, 0.7, N.noise(float2(column, p.y * 90)));
		return (drop.z > 0 ? drop : streak) * there;
	}
};
Droplets R;
"""


def car_numbers(g):
    """The eight numbers of a car: paint as a color, the others one by one"""
    first = g.node("VectorParameter", parameter_name="CarData0", group="Car", use_custom_primitive_data=True, primitive_data_index=0, default_value=unreal.LinearColor(0, 0, 0, 0))
    paint = g.node("PerInstanceCustomData3Vector", {"DefaultValue": first}, data_index=0)
    found = {"Paint": paint}
    for index, name in enumerate(("Head", "Brake", "Reverse", "Indicator", "Siren"), 3):
        number = g.node("ScalarParameter", parameter_name="Car" + name, group="Car", use_custom_primitive_data=True, primitive_data_index=index, default_value=0.0)
        found[name] = g.node("PerInstanceCustomData", {"DefaultValue": number}, data_index=index)
    return found


def surface(g):
    return {"UV": g.node("TextureCoordinate", coordinate_index=0), "Up": g.node("VertexNormalWS"), "T": g.node("Time"), "Wet": g.shared("Wet"), "Rain": g.shared("Rain")}


def make_paint():
    g = neon.Graph("/Game/Materials/M_CarPaint", shading="clearcoat", use_material_attributes=True)
    uv1 = g.node("TextureCoordinate", coordinate_index=1)
    art = g.picture("Art", ART, uv1)
    tint = g.node("VertexColor")
    out = g.code(DROPS + """
	float3 paint = dot(Data, 1) > 0.0001 ? Data : Paint;
	float3 color = Tint * lerp(paint, 1, Own);
	bool art = UV1.x + UV1.y > 0.0001;
	float ink = art ? Art.a : 0;
	color = lerp(color, Art.rgb, ink);

	// Metal flakes: each looks another way, so some of them catch the light. Too small to see from a few meters away.
	float size = length(fwidth(UV));
	float3 flake = N.hash3(floor(UV * 1500));
	float close = saturate(1.4 - size * 1300) * (1 - ink);
	color *= 1 + (flake.z * flake.z * 2.2 - 0.72) * 0.5 * close;
	Flakes = float3((flake.xy - 0.5) * 0.35 * close, 1);

	float upright = 1 - smoothstep(0.35, 0.75, abs(Up.z));
	float3 water = R.beads(UV, T, 0.35 + 0.35 * Rain) + R.runs(UV, T, 0.75 * Rain) * upright;
	water *= Wet;
	// Between the drops there's a thin film. From a distance it only makes the reflections a little uneven.
	float2 film = float2(N.noise(UV * 23) - N.noise(UV * 23 + float2(0.35, 0)), N.noise(UV * 23) - N.noise(UV * 23 + float2(0, 0.35)));
	Normal = normalize(float3(water.xy * 0.62 + film * 0.05 * Wet, 1));
	Coat = lerp(0.10, 0.035, Wet) + 0.05 * saturate(size * 160) * Wet * Rain;
	Metal = lerp(0.55, 0.0, max(ink, Own * 0.75));
	Rough = lerp(0.42, 0.5, ink);
	// Spray from the road: thick behind the wheels and along the sills, thin and streaky further up
	float low = saturate(1 - (At.z - 18) / 62);
	float dirt = low * low * smoothstep(0.25, 0.75, N.clouds(UV * float2(5, 2.2)) * 0.7 + 0.45 * low) * (0.55 + 0.45 * N.noise(UV * float2(60, 9)));
	dirt *= 0.75 * (1 - 0.5 * ink);
	color = lerp(color, float3(0.030, 0.026, 0.022), dirt);
	Metal *= 1 - dirt;
	Rough = lerp(Rough, 0.7, dirt);
	Coat = lerp(Coat, 0.38, dirt);
	return color * (1 - 0.25 * saturate(water.z));
	""", {**surface(g), "UV1": uv1, "Art": (art, "RGBA"), "Tint": (tint, ""), "Own": (tint, "A"), "Data": car_numbers(g)["Paint"], "Paint": g.value("Paint", (0.42, 0.005, 0.02, 1), "Car"), "At": g.node("LocalPosition")},
        3, {"Normal": 3, "Flakes": 3, "Coat": 1, "Metal": 1, "Rough": 1})
    # Python can't reach the two pins of the clear coat, but this node has them all.
    all_pins = g.node("MakeMaterialAttributes", {"BaseColor": out, "Metallic": (out, "Metal"), "Roughness": (out, "Rough"), "Normal": (out, "Normal"), "ClearCoat": 1.0, "ClearCoatRoughness": (out, "Coat")})
    g.set(MATERIAL_ATTRIBUTES=all_pins)
    g.save()


def make_glass():
    g = neon.Graph("/Game/Materials/M_CarGlass")
    out = g.code(DROPS + """
	float upright = 1 - smoothstep(0.35, 0.8, abs(Up.z));
	float3 water = R.beads(UV + 0.37, T, 0.25 + 0.4 * Rain) + R.runs(UV + 0.13, T, 0.9 * Rain) * upright;
	water *= Wet;
	Normal = normalize(float3(water.xy * 0.7, 1));
	Rough = 0.03 + 0.05 * Wet * saturate(length(fwidth(UV)) * 120);
	return float3(0.006, 0.008, 0.010) + 0.01 * saturate(water.z);
	""", surface(g), 3, {"Normal": 3, "Rough": 1})
    g.set(BASE_COLOR=out, METALLIC=0.0, SPECULAR=0.85, ROUGHNESS=(out, "Rough"), NORMAL=(out, "Normal"))
    g.save()


def make_solids():
    g = neon.Graph("/Game/Materials/M_CarInterior")
    tint = g.node("VertexColor")
    g.set(BASE_COLOR=tint, ROUGHNESS=0.62, SPECULAR=0.35)
    g.save()

    # Plastic when the color is dark, chrome when it's bright
    g = neon.Graph("/Game/Materials/M_CarTrim")
    out = g.code("""
	float metal = smoothstep(0.18, 0.4, Tint.g);
	Metal = metal;
	Rough = lerp(lerp(0.55, 0.30, Wet * (0.6 + 0.4 * saturate(Up.z))), 0.16, metal);
	return Tint;
	""", {"Tint": g.node("VertexColor"), "Up": g.node("VertexNormalWS"), "Wet": g.shared("Wet")}, 3, {"Metal": 1, "Rough": 1})
    g.set(BASE_COLOR=out, METALLIC=(out, "Metal"), ROUGHNESS=(out, "Rough"))
    g.save()

    g = neon.Graph("/Game/Materials/M_CarRim")
    out = g.code("""
	float metal = smoothstep(0.08, 0.25, Tint.g);
	Metal = metal;
	Rough = lerp(0.35, 0.24, metal);
	return Tint;
	""", {"Tint": g.node("VertexColor")}, 3, {"Metal": 1, "Rough": 1})
    g.set(BASE_COLOR=out, METALLIC=(out, "Metal"), ROUGHNESS=(out, "Rough"))
    g.save()

    # UV0 of a tire: once around it, and meters across it
    g = neon.Graph("/Game/Materials/M_CarRubber")
    out = g.code("""
	float cut = frac(UV.x * 64 + abs(frac(UV.y * 9) - 0.5) * 0.8);
	float block = smoothstep(0.0, 0.12, cut) * smoothstep(1.0, 0.88, cut);
	Rough = lerp(0.82, 0.42, Wet);
	return 0.013 * lerp(0.45, 1, block) * float3(1, 1, 1.03);
	""", {"UV": g.node("TextureCoordinate", coordinate_index=0), "Wet": g.shared("Wet")}, 3, {"Rough": 1})
    g.set(BASE_COLOR=out, ROUGHNESS=(out, "Rough"), SPECULAR=0.4)
    g.save()


def make_lamps():
    def lamp(name, hlsl, color, rough=0.08, metal=0.0, art=False):
        g = neon.Graph("/Game/Materials/" + name)
        numbers = car_numbers(g)
        uv1 = g.node("TextureCoordinate", coordinate_index=1)
        inputs = {"UV": g.node("TextureCoordinate", coordinate_index=0), "UV1": uv1, "T": g.node("Time"), "Eye": g.node("CameraVectorWS"), "Normal": g.node("VertexNormalWS"),
                  "Tint": g.node("VertexColor"), **{key: numbers[key] for key in ("Head", "Brake", "Reverse", "Indicator", "Siren")}}
        if art:
            # The sign on the roof of the taxi: its place in the picture is packed into UV1, so that side and kind still work for lamps
            place = g.code("return float2((UV1.x - 0.25) * 2, UV1.y - 2);", {"UV1": uv1}, 2)
            inputs["Art"] = g.picture("Art", ART, place)
        glow = g.code("float straight = saturate(dot(Eye, Normal));\n" + hlsl, inputs, 3)
        g.set(BASE_COLOR=g.value("Color", color, "Car"), METALLIC=metal, ROUGHNESS=rough, EMISSIVE_COLOR=glow)
        g.save()

    # Kind 0: headlamp, brightest when you look into it. 1: lit sign. From 2 on: lettering on the sign
    lamp("M_CarHead", """
	if (UV1.y > 1.5) return Art.rgb * 2.6;
	if (UV1.y > 0.5) return Tint.rgb * 1.6;
	return float3(0.80, 0.90, 1.0) * Head * (3 + 30 * pow(straight, 4));
	""", (0.55, 0.57, 0.6, 1), 0.12, 0.8, True)
    # Kind 1: reversing lamp
    lamp("M_CarTail", """
	if (UV1.y > 0.5) return float3(1, 0.96, 0.9) * (0.02 + 9 * Reverse);
	return float3(1, 0.012, 0.02) * (0.03 + 1.6 * Head + 9 * Brake) * (0.45 + 0.55 * straight);
	""", (0.16, 0.004, 0.004, 1))
    # Kind 1: small marker lamps on the roof of a truck, lit with the headlights
    lamp("M_CarIndicator", """
	if (UV1.y > 0.5) return float3(1, 0.42, 0.04) * 3 * Head;
	float mine = Indicator > 1.5 || (UV1.x > 0.5 ? Indicator > 0.5 : Indicator < -0.5);
	return float3(1, 0.36, 0.02) * (0.04 + mine * step(frac(T * 1.45), 0.52) * 8);
	""", (0.35, 0.12, 0.01, 1))
    # Right is blue, left is red, in turns. ANeonVehicle flashes its two lights in the same rhythm (FlashSiren).
    lamp("M_CarSiren", """
	float beat = frac(T * 1.6);
	bool right = UV1.x > 0.5;
	float flash = (right ? beat < 0.5 : beat >= 0.5) && frac(beat * 4) < 0.6;
	float lens = 0.65 + 0.35 * step(0.25, frac(UV.x * 22)) * step(0.2, frac(UV.y * 30));
	return (right ? float3(0.02, 0.10, 1) : float3(1, 0.01, 0.03)) * lens * (0.05 + Siren * flash * 24);
	""", (0.05, 0.05, 0.06, 1))


# name: share of the triangles to keep, share that ray tracing sees, and the boxes that physics uses: (x0, x1, half width, z0, z1) in cm
MESHES = {
    "SM_Kitsune": (0.34, 0.12, ((-198, 226, 98, 24, 72), (-120, 110, 74, 72, 112))),
    "SM_KitsuneWheelFront": (0.34, 0.12, None),
    "SM_KitsuneWheelRear": (0.34, 0.12, None),
    "SM_Taxi": (0.42, 0.18, ((-230, 222, 86, 28, 92), (-130, 60, 66, 92, 146))),
    "SM_TaxiWheel": (0.5, 0.2, None),
    "SM_Police": (0.42, 0.18, ((-236, 230, 90, 27, 94), (-140, 70, 66, 94, 146))),
    "SM_PoliceWheel": (0.5, 0.2, None),
    "SM_Hatch": (0.45, 0.2, ((-180, 198, 83, 28, 94), (-160, 70, 64, 94, 144))),
    "SM_HatchWheel": (0.28, 0.12, None),
    "SM_Hako": (0.45, 0.2, ((-166, 170, 74, 28, 104), (-160, 118, 68, 104, 186))),
    "SM_HakoWheel": (0.5, 0.2, None),
    "SM_Truck": (0.7, 0.3, ((124, 290, 97, 50, 226), (-299, 114, 103, 72, 289))),
    "SM_TruckWheel": (0.5, 0.2, None),
    "SM_TruckWheelRear": (0.5, 0.2, None),
}


def import_car(name):
    keep, traced, boxes = MESHES[name]
    path = "/Game/Vehicles/" + name
    mesh = neon.import_mesh(f"{BUILD}/{name}.glb", path, full_uvs=True, ray_triangles=traced)
    settings = mesh.get_editor_property("nanite_settings")
    settings.set_editor_property("keep_percent_triangles", keep)
    mesh.set_editor_property("nanite_settings", settings)
    if boxes:
        body = mesh.get_editor_property("body_setup")
        shapes = body.get_editor_property("agg_geom")
        made = []
        for x0, x1, half, z0, z1 in boxes:
            box = unreal.KBoxElem()
            for key, value in {"center": unreal.Vector((x0 + x1) / 2, 0, (z0 + z1) / 2), "x": x1 - x0, "y": half * 2, "z": z1 - z0}.items():
                box.set_editor_property(key, value)
            made.append(box)
        shapes.set_editor_property("box_elems", made)
        body.set_editor_property("agg_geom", shapes)
        body.set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_SIMPLE_AS_COMPLEX)
    neon.require(neon.assets.save_loaded_asset(mesh, False), f"save {path}")
    size = mesh.get_bounding_box()
    unreal.log(f"{name}: {mesh.get_num_triangles(0)} triangles for ray tracing, from {size.min.x:.0f} {size.min.y:.0f} {size.min.z:.0f} to {size.max.x:.0f} {size.max.y:.0f} {size.max.z:.0f}")


def main():
    wanted = os.environ.get("NEON_CARS", "").split()
    if not wanted or "materials" in wanted:
        neon.import_texture(f"{BUILD}/T_CarArt.png", ART, "color", 2048, False)
        make_paint()
        make_glass()
        make_solids()
        make_lamps()
        unreal.log("materials done")
    for name in MESHES:
        if not wanted or any(name.startswith("SM_" + w) for w in wanted):
            import_car(name)


main()
