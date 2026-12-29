// Everything here is available in every Graph.code as N, for example N.noise(p).
struct NeonLibrary
{
	float hash1(float n) { return frac(sin(n) * 43758.5453123); }
	float hash(float2 p) { p = frac(p * float2(123.34, 456.21)); p += dot(p, p + 45.32); return frac(p.x * p.y); }
	float2 hash2(float2 p) { float n = hash(p); return float2(n, hash(p + n + 17.17)); }
	float3 hash3(float2 p) { float2 a = hash2(p); return float3(a, hash(p + a.yx * 31.7 + 3.1)); }

	// Smooth, 0 to 1
	float noise(float2 p)
	{
		float2 i = floor(p), f = frac(p);
		f = f * f * (3 - 2 * f);
		return lerp(lerp(hash(i), hash(i + float2(1, 0)), f.x), lerp(hash(i + float2(0, 1)), hash(i + float2(1, 1)), f.x), f.y);
	}

	// Four layers of noise, 0 to 1
	float clouds(float2 p)
	{
		float v = 0, a = 0.5;
		for (int i = 0; i < 4; ++i) { v += a * noise(p); p = p * 2.03 + 11.7; a *= 0.5; }
		return v / 0.9375;
	}

	// Soft step that doesn't flicker: 1 inside, with the width of a pixel w as the edge
	float inside(float d, float w) { return saturate(0.5 - d / max(w, 1e-5)); }

	// Distance to a box around c with half size h, negative inside
	float box(float2 p, float2 c, float2 h) { float2 d = abs(p - c) - h; return length(max(d, 0)) + min(max(d.x, d.y), 0); }
	float roundbox(float2 p, float2 c, float2 h, float r) { return box(p, c, h - r) - r; }

	// Hue 0 to 1 as a color
	float3 hue(float h) { return saturate(abs(frac(h + float3(0, 2.0 / 3, 1.0 / 3)) * 6 - 3) - 1); }

	// Color temperature in thousands of kelvin (2 to 12) as a linear color
	float3 warmth(float k) { return saturate(float3(k < 6.6 ? 1 : 1.6 / (k - 4.8) + 0.12, k < 6.6 ? 0.45 * log(k) + 0.12 : 1.3 / (k - 5.2) + 0.2, k < 6.6 ? (k < 2 ? 0 : 0.62 * log(k - 1.6) + 0.04) : 1)); }

	// Rings of raindrops on water. p in meters, t in seconds. Returns the slope of the surface.
	float2 ripples(float2 p, float t, float amount)
	{
		float2 slope = 0;
		for (int layer = 0; layer < 3; ++layer)
		{
			float2 q = p * (3.1 + layer * 1.3) + layer * 7.7;
			float2 cell = floor(q);
			for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x)
			{
				float2 c = cell + float2(x, y);
				float when = t * (0.9 + 0.35 * hash(c + 3.3)) + hash(c) * 9;
				float2 r = hash2(c + floor(when) * 1.37);
				float age = frac(when);
				float2 d = q - (c + r);
				float dist = length(d);
				float ring = dist - age * 1.1;
				float wave = sin(clamp(ring * 26, -3.1416 * 2, 3.1416)) * smoothstep(-0.26, -0.05, ring) * smoothstep(0.12, 0.0, ring);
				slope += d / max(dist, 0.01) * wave * (1 - age) * (1 - age) * step(1 - amount, hash(c + 9.1 + floor(when)));
			}
		}
		return slope;
	}

	// A room behind a window (interior mapping). uv: 0 to 1 across the window cell, view: direction in tangent space, going into the wall is -z.
	// size: width, height and depth of the room in the same units as the cell. Returns the position in the room 0 to 1, wall in w: 0 back, 1 side, 2 floor, 3 ceiling.
	float4 room(float2 uv, float3 view, float3 size)
	{
		float3 p = float3(uv, 0), d = float3(view.xy / size.xy, max(-view.z, 0.02) / size.z);
		float3 t = float3((d.x > 0 ? 1 - p.x : -p.x) / (abs(d.x) < 1e-4 ? 1e-4 : d.x), (d.y > 0 ? 1 - p.y : -p.y) / (abs(d.y) < 1e-4 ? 1e-4 : d.y), 1 / d.z);
		float m = min(t.x, min(t.y, t.z));
		return float4(p + d * m, m == t.z ? 0 : (m == t.x ? 1 : (d.y > 0 ? 3 : 2)));
	}

	// ---- Rain and wet ground (surfaces.py) ----

	// Reads a picture, as sharp as the upscaler wants it
	float4 look(Texture2D t, SamplerState s, float2 uv) { return Texture2DSampleBias(t, s, uv, View.MaterialTextureMipBias); }

	// Turns a direction by an angle given as (cos, sin), and back
	float2 spin(float2 v, float2 a) { return float2(v.x * a.x - v.y * a.y, v.x * a.y + v.y * a.x); }
	float2 unspin(float2 v, float2 a) { return float2(v.x * a.x + v.y * a.y, v.y * a.x - v.x * a.y); }

	// Places in T_Noise for a point on the ground in meters. Every ground material uses these two, so that puddles continue from one to the next.
	float2 wide(float2 p) { return p / 29.0; }
	float2 fine(float2 p) { return spin(p, float2(0.766, 0.643)) / 7.3 + 0.31; }

	// How wet the ground is. x: 1 in a puddle, y: how much water stands between the grains elsewhere.
	// a, b: T_Noise at wide(p) and fine(p). grain: height of the surface, 0 to 1. curb: meters to the curb, where the water collects.
	float2 water(float4 a, float4 b, float grain, float curb, float wet)
	{
		float low = a.r * 0.72 + b.g * 0.28 + 0.10 * saturate(curb / 3) - 0.40 * exp(-max(curb, 0) * 2.6);
		float depth = lerp(-0.35, 0.34, wet) - low + (0.5 - grain) * 0.07;
		return float2(smoothstep(-0.02, 0.10, depth), saturate(wet * (0.88 + depth * 0.8)));
	}

	// Water reflects more in this city than in the real world, because that is what makes the neon shine. Metal is the only way to tell Unreal:
	// this splits a surface with the color `color` that reflects the share `shine` head-on into base color (rgb) and metallic (a).
	float4 glossy(float3 color, float shine)
	{
		float d = max(dot(color, 0.3333), 0.001), s = d + shine, x = clamp((s - sqrt(max(s * s - 0.32 * d, 0))) / 0.16, 0.08, 1);
		return float4(color / x, 1 - x);
	}

	// Rings of raindrops from the picture T_Ripples: one read for each of the two layers instead of the 27 loops in ripples().
	// p in meters, t in seconds, far: distance to the camera in meters, amount 0 to 1. Returns the slope of the water.
	float2 rings(Texture2D drops, SamplerState s, float2 p, float t, float far, float amount)
	{
		float2 slope = 0;
		float level = max(log2(max(far, 0.5) * 0.5), 0);
		for (int k = 0; k < 2; ++k)
		{
			// Each layer runs in cycles. Between two of them all rings are gone, so it can jump to another place without anybody seeing it.
			float phase = t * 0.7 + k * 0.5, cycle = floor(phase);
			float4 d = Texture2DSampleLevel(drops, s, p * (0.95 + 0.31 * k) + hash2(float2(cycle * 0.371, k + 0.7)), level);
			float age = (phase - cycle - d.a * 0.55) / 0.45, ring = d.b - age;
			float wave = sin(clamp(ring * 25, -9.42, 3.1416)) * smoothstep(-0.38, -0.06, ring) * smoothstep(0.12, 0, ring);
			slope += (d.rg * 2 - 1) * wave * (1 - age) * saturate((1 - d.b) * 6) * (age > 0 && age < 1 && frac(d.a * 61.7 + cycle * 0.37) < amount);
		}
		return slope;
	}

	// The highest surface at a place in the world, in meters: height, and how much it rises per meter to the north and east.
	// roofs is the picture that ANeonWeather keeps of the surroundings of the camera: 40 x 40 cells of half a meter.
	float3 roof(Texture2D roofs, float2 at) { return roofs.Load(int3(floor(frac(at / 20) * 40), 0)).rgb; }
};
NeonLibrary N;
