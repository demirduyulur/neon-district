// Walls and windows of all buildings. Tools/unreal/buildings.py puts the tables RECT, PANE, ROOM and KIND in front of this,
// one entry per style of Tools/city/buildings.py, and WORD (first letter and length of each word), and defines RAY as 1 for the cheap version that rays see.
// Inputs: UV bays and floors, Ids, Tint, P world position in cm, Nw normal, V to the camera, Dist in cm, T seconds, Pw, Wet, Grime
struct NeonFacade : NeonLibrary
{
	// Color of the room where the view ray ends. q: place in the room 0 to 1 and what's there, size in meters, h: random numbers
	float3 furnish(float4 q, float3 size, int kind, float4 h, float3 light)
	{
		float3 paint = kind == 0 ? float3(0.72, 0.72, 0.70) : lerp(float3(0.62, 0.50, 0.36), lerp(float3(0.70, 0.66, 0.58), float3(0.34, 0.20, 0.16), step(0.6, h.z)), h.w);
		float3 at = q.xyz * size;
		float3 c;
		if (q.w > 2.5)
		{
			c = paint * 0.42;
			float2 g = abs(frac(at.xz / float2(1.8, 2.4) + h.xy) - 0.5);
			if (kind == 0) c += 3.0 * step(g.x, 0.34) * step(g.y, 0.11);
			else c += h.w < 0.6 ? 9.0 * exp(-dot(g, g) * 420) : 1.6 * step(g.x, 0.035);
		}
		else if (q.w > 1.5) c = paint * 0.14;
		else
		{
			c = paint * lerp(0.22, 0.85, q.y);
			// Shelves, cupboards and desks along the walls
			float along = q.w < 0.5 ? at.x : at.z + 31;
			float unit = floor(along / 1.1);
			float2 r = hash2(float2(unit, h.x * 57));
			float tall = kind == 0 ? 0.75 + 1.2 * step(0.55, r.x) : 0.8 + 1.4 * r.x * r.x;
			float shelf = step(at.y, tall) * step(0.12, r.y);
			c *= 1 - shelf * (0.55 + 0.3 * r.y);
			// Pictures, screens and bottles
			float2 d = abs(float2(frac(along / 1.1) - 0.5, at.y - 1.75));
			c = lerp(c, hue(r.x * 3 + h.y) * 0.6 + 0.15, step(d.x, 0.32) * step(d.y, 0.26) * step(0.62, r.y) * (1 - shelf));
		}
		return c * light * (1.1 - 0.35 * q.z);
	}

	// People behind the glass, as dark shapes. at: meters along the wall and above the floor, w: size of a pixel
	float people(float2 at, float busy, float n, float w)
	{
		float id = floor(at.x / 1.15);
		float2 r = hash2(float2(id, n));
		if (r.x > busy) return 0;
		float2 p = float2(at.x - (id + 0.5 + 0.35 * (r.y - 0.5)) * 1.15, at.y + 0.42 * step(0.6, frac(r.y * 7)));
		float tall = 1.56 + 0.24 * r.y, turned = 0.65 + 0.35 * frac(r.y * 13);
		float2 side = float2(abs(p.x) / turned, p.y);
		float d = (length((p - float2(0.02, tall - 0.12)) / float2(0.080, 0.115)) - 1) * 0.09;
		d = min(d, roundbox(side, float2(0, tall * 0.66), float2(0.17, tall * 0.18), 0.09));
		d = min(d, roundbox(side - float2(0.05 * (tall * 0.8 - p.y), 0), float2(0.20, tall * 0.62), float2(0.04, tall * 0.19), 0.04));
		d = min(d, roundbox(side, float2(0.085, tall * 0.24), float2(0.065, tall * 0.26), 0.04));
		return inside(d, w);
	}

	// A pattern of tiles in meters: x 1 in the joint, y random number of the tile, z how visible the pattern is at this distance
	float3 tiles(float2 m, float2 size, float joint, float bond, float2 px)
	{
		float2 q = m / size;
		q.x += bond * frac(floor(q.y) * 0.5);
		float2 id = floor(q), d = (0.5 - abs(frac(q) - 0.5)) * size;
		float seen = saturate(1.6 - 2.2 * max(px.x / size.x, px.y / size.y));
		float line_ = max(inside(d.x - joint, px.x) * saturate(2 * joint / px.x), inside(d.y - joint, px.y) * saturate(2 * joint / px.y));
		return float3(line_ * seen, hash(id), seen);
	}
};
NeonFacade F;
// How much of a pixel a letter covers. k: number of the letter, p: 0 to 1 across the letter and up, w: size of a pixel in letters
#define LETTER(k, p, w) (all((p) > 0.02) && all((p) < 0.98) ? saturate(0.5 + (Texture2DSampleLevel(Grime, GrimeSampler, (float2(fmod(k, 16), floor((k) / 16)) + float2((p).x, 1 - (p).y)) / 16, min(log2(max((w).x * 0.35, (w).y) * 64), 3)).a - 0.5) * 0.25 / max((w).x * 0.6, (w).y)) * saturate(2 - 7 * (w).y) : 0)

int style = (int)Ids.x & 15;
bool isFlat = Ids.x >= 16;
float seed = floor(frac(Ids.x) * 256);
float2 size = float2(floor(Ids.y) * 0.08, 2.5 + floor(frac(Ids.y) * 64) / 32);
float3 n = normalize(Nw);
float3 right = normalize(float3(n.y, -n.x, 0) + float3(0, 1e-5, 0));
// The view ray in the coordinates of the wall: right, up, out of the wall
float3 ray = float3(-dot(V, right), -V.z, -abs(dot(V, n)));
float facing = max(-ray.z, 0.06);
float meters = Dist * 0.01;
// Size of a pixel on the wall. Written out, because rays have no neighbors to compare with.
float2 px = meters * 0.0013 * float2(1 / facing, 1 / max(sqrt(1 - ray.y * ray.y), 0.15)) + 1e-4;
float2 m = float2(dot(P.xy, right.xy), P.z) * 0.01;
float skin = ROOM[style].w;

// ---- The wall ----
float3 wall = Tint.rgb;
float rough = 0.75, metal = 0;
float3 bump = 0;
#if !RAY
{
	float lod = log2(max(px.x, px.y) * 1024 / 5.0) + 0.3;
	float4 grain = Texture2DSampleLevel(Grime, GrimeSampler, m / 5.0, lod);
	float4 broad = Texture2DSampleLevel(Grime, GrimeSampler, m / float2(11, 23) + seed * 0.37, log2(max(px.x / 11, px.y / 23) * 1024));
	float3 t = 0;
	if (skin < 0.5) { t = F.tiles(m, float2(1.8, 0.9), 0.006, 0, px); wall *= 0.92 + 0.16 * t.y * t.z; }
	else if (skin < 1.5) { t = F.tiles(m, float2(0.108, 0.053), 0.004, 0, px); wall *= 1 + (t.y - 0.5) * 0.5 * t.z; rough = 0.38; }
	else if (skin < 2.5) { t = F.tiles(m, float2(0.23, 0.075), 0.006, 1, px); wall *= 1 + (t.y - 0.5) * 0.8 * t.z; t.x *= -0.7; }
	else if (skin < 3.5)
	{
		t = F.tiles(m, float2(0.9, size.y), 0.008, 0, px);
		float seen = saturate(1.4 - px.x * 45);
		bump += right * sin(m.x * 6.2832 / 0.15) * 0.16 * seen;
		wall *= 1 + 0.15 * (t.y - 0.5);
		rough = 0.36; metal = 0.55;
	}
	else if (skin < 4.5) { t = F.tiles(m, float2(0.9, 0.6), 0.004, 0, px); wall *= 1 + (t.y - 0.5) * 0.18 * t.z; rough = 0.30; }
	else if (skin < 5.5) { rough = 0.12; metal = 0.3; }
	else { t = F.tiles(m, float2(1.5, 1.05), 0.006, 0, px); wall *= 1 + (t.y - 0.5) * 0.10; rough = 0.28; }
	wall *= 1 - 0.55 * t.x;
	if (meters < 14) grain.r = lerp(grain.r, 0.5 * grain.r + 0.5 * Texture2DSampleLevel(Grime, GrimeSampler, m.yx / 0.83, log2(max(px.x, px.y) * 1024 / 0.83)).r, saturate(2 - meters / 7));
	wall *= 0.72 + 0.56 * grain.r;
	// Rain runs down in dark streaks, more on neglected houses
	wall *= lerp(1, 0.32 + 0.9 * broad.g, Tint.a * 0.85) * lerp(1, 0.65 + 0.6 * broad.b, 0.6);
	rough = saturate(rough + (grain.r - 0.5) * 0.25 + 0.15 * Tint.a * (broad.g - 0.5));
	wall *= 1 - 0.22 * Wet;
	rough *= 1 - 0.30 * Wet;
}
#endif
float3 sky = City.glow(P, n, Pw);
Glow = wall * sky;
Rough = rough;
Metal = metal;
Nrm = normalize(n + bump);
if (UV.y < -1) return wall;

// ---- The window of this cell ----
float4 rect = RECT[style], pane = PANE[style], info = ROOM[style];
float2 at = UV, cell = floor(UV), f = UV - cell;
float w = max(px.x, px.y);
if (style == 5)
{
	// Department store: closed panels with lines of light. The pattern and color belong to the building.
	float4 h = float4(N.hash3(float2(seed, 3.1)), N.hash(float2(seed, 8.7)));
	float2 d = min(f, 1 - f) * size;
	float up = N.inside(d.x - 0.05, px.x) * saturate(0.1 / px.x), across = N.inside(d.y - 0.05, px.y) * saturate(0.1 / px.y);
	float lines = h.x < 0.45 ? up * step(0.35, N.hash(float2(cell.x, seed))) : h.x < 0.75 ? across : max(up * step(frac(cell.x / 4), 0.1) * step(f.x, 0.5), across * step(frac(cell.y / 3), 0.1) * step(f.y, 0.5));
	float3 color = h.y < 0.4 ? float3(1, 0.86, 0.68) : h.y < 0.7 ? float3(0.75, 0.9, 1) : h.y < 0.85 ? float3(0.2, 0.75, 1) : float3(1, 0.25, 0.55);
	float wave = 0.65 + 0.35 * sin(UV.y * 0.9 - T * 0.7 + UV.x * 0.35);
	Glow = lerp(Glow, color * wave * 6 * Pw, lines);
	return lerp(wall, 0.02, lines);
}
if (style == 12 && f.y > 0.70)
{
	// The sign band above a simple shop. Closed shops leave it dark.
	float4 h = float4(N.hash3(float2(cell.x * 1.3, seed)), N.hash(float2(cell.x, seed + 5)));
	float band = N.inside(N.box(f * size, float2(0.5, 0.825) * size, float2(0.46, 0.085) * size), max(px.x, px.y)) * step(h.x, 0.72);
	float3 color = h.y < 0.35 ? float3(0.9, 0.86, 0.78) : h.y < 0.5 ? float3(0.9, 0.10, 0.05) : h.y < 0.62 ? float3(0.05, 0.28, 0.75) : h.y < 0.74 ? float3(1.0, 0.48, 0.06) : h.y < 0.86 ? float3(0.04, 0.45, 0.22) : float3(0.75, 0.08, 0.40);
	float3 ink = h.y < 0.35 ? float3(0.12, 0.03, 0.02) : float3(1, 0.95, 0.88);
	float2 word = WORD[(int)(h.z * 36)];
	float pitch = min(1.1, size.x * 0.8 / word.y), k = (f.x - 0.5) * size.x / pitch + word.y * 0.5;
	float text = 0;
	if (k > 0 && k < word.y) text = LETTER(word.x + floor(k), float2((frac(k) - 0.5) * pitch / 0.62 + 0.5, (f.y - 0.825) * size.y / 0.62 + 0.5), px / 0.62);
	Glow = lerp(Glow, lerp(color * 0.9, ink * 1.6, text) * (0.25 + 0.75 * step(h.w, 0.62)) * 1.3 * Pw, band);
	return lerp(wall, color * 0.1, band);
}
// A ray that runs almost level or straight ahead would divide by zero in the room.
ray.y = abs(ray.y) < 0.004 ? 0.004 : ray.y;
ray.x = abs(ray.x) < 0.00025 * info.x * size.x + 0.002 ? 0.00025 * info.x * size.x + 0.002 : ray.x;
float2 middle = (rect.xy + rect.zw) * 0.5 * size, half_ = (rect.zw - rect.xy) * 0.5 * size;
if (rect.x <= 0) half_.x = 1000;
if (rect.y <= 0 && rect.w >= 1) half_.y = 1000;
float open = 1, depth = 1;
if (isFlat)
{
	// Flat walls far away: follow the view ray to the glass behind the wall, so that the window still looks recessed.
	open = N.inside(N.box(f * size, middle, half_), w);
	at = UV + ray.xy / facing * pane.w / size;
	float2 other = floor(at);
	float same = rect.x <= 0 ? step(abs(other.y - cell.y), 0.5) : step(abs(other.x - cell.x) + abs(other.y - cell.y), 0.5);
	depth = same;
	cell = same > 0.5 ? other : cell;
	f = same > 0.5 ? at - cell : f;
	depth *= N.inside(N.box(f * size, middle, half_), w);
}
// Far away a window is smaller than a pixel. Then only its share of the wall counts.
float2 share = saturate(rect.zw - rect.xy);
float blur = smoothstep(0.35, 1.1, max(px.x / size.x, px.y / size.y));
open = lerp(open, share.x * share.y, isFlat ? blur : 0);
depth = lerp(depth, 1, blur);

// Bars of the frame
float2 q = saturate((f - rect.xy) / max(rect.zw - rect.xy, 0.001));
float2 grid = q * pane.xy, column = floor(min(grid, pane.xy - 0.001));
float2 d = min(frac(grid), 1 - frac(grid)) / pane.xy * (rect.zw - rect.xy) * size;
float bars = max(N.inside(d.x - pane.z, px.x) * saturate(2 * pane.z / px.x), N.inside(d.y - pane.z, px.y) * saturate(2 * pane.z / px.y));
float spandrel = 0;
if (style == 3) spandrel = N.inside((f.y - 0.22) * size.y, px.y);

// ---- The room behind it ----
float offset = info.x > 20 ? 0 : floor(N.hash(float2(cell.y, seed)) * info.x);
float across = (cell.x + f.x + offset) / info.x;
float2 id = float2(floor(across), cell.y);
float3 h1 = N.hash3(id * 1.37 + seed * 0.713 + 0.5);
float3 h2 = N.hash3(id * 2.11 + seed * 0.319 + 7.7);
float chance = info.z * lerp(1.25, 0.65, saturate(cell.y / 14));
float lit = step(h1.x, chance);
int kind = h1.y < KIND[style].x ? 0 : h1.y < KIND[style].y ? 1 : 2;
float3 light = kind == 0 ? N.warmth(3.6 + 2.8 * h1.z) * 1.25 : kind == 1 ? N.warmth(2.5 + 1.2 * h1.z) * 1.75 : N.warmth(2.7 + 1.9 * h1.z) * 1.15;
light = lerp(light, dot(light, 0.333), kind == 0 ? 0.1 : 0.26);
// A few bars glow in the colors of the district: pink, violet, blue.
if (kind == 1 && h2.z > 0.88) light = lerp(light, lerp(float3(1.0, 0.16, 0.42), float3(0.16, 0.42, 1.0), h2.x), 0.8);
light *= 0.30 + 1.0 * h2.y * h2.y;
// Late in the evening some flats only have the television on.
float tv = kind == 2 ? step(0.80, h2.z) * (1 - lit) : 0;
light = lerp(light, float3(0.25, 0.42, 1.0) * (0.7 + 0.8 * N.noise(float2(T * 2.7 + h2.x * 40, h2.y * 9))) , tv);
float on = max(lit, tv);
float3 mean = light * (kind == 0 ? 0.62 : 0.42);
float3 inside = mean;
#if !RAY
float near = saturate((170 - meters) / 60);
if (near > 0 && on > 0)
{
	float3 big = float3(info.x * size.x, size.y, info.y);
	inside = lerp(mean, F.furnish(N.room(float2(frac(across), f.y), ray, big), big, kind, float4(h1.yz, h2.xy), light), near);
	float busy = kind == 1 ? 0.42 : kind == 0 ? 0.13 : 0.07;
	float2 stand = float2(at.x, f.y) * size + ray.xy / facing * (0.6 + 1.2 * h2.x);
	inside *= 1 - 0.88 * near * F.people(stand, busy, cell.y * 7 + seed, px.x * 1.5);
}
// Curtains, blinds and paper on the glass
float2 h3 = N.hash2(cell + column.x * 0.31 + seed * 1.7);
float cover = 0;
float3 cloth = 0;
if (kind == 2)
{
	float gap = h3.x < 0.45 ? 0 : 0.35 + 0.5 * h3.y;
	cover = step(gap, abs(q.x - 0.5) * 2);
	float fold = 0.8 + 0.2 * sin(q.x * size.x * 38 + 3 * sin(q.x * 11)) * saturate(1 - px.x * 12);
	cloth = lerp(float3(0.75, 0.66, 0.50), lerp(float3(0.45, 0.55, 0.60), float3(0.70, 0.45, 0.35), h2.x), h3.y * 0.7) * fold;
}
else if (kind == 0 && h3.x < 0.38)
{
	cover = step(1 - q.y, 0.25 + 0.75 * h3.y);
	cloth = 0.55 * (1 - 0.35 * smoothstep(0.3, 0.5, abs(frac(q.y * size.y * 9) - 0.5)) * saturate(1 - px.y * 20));
}
inside = lerp(inside, light * cloth * 0.75, cover);
#else
float cover = 0;
float3 cloth = 0;
#endif
inside *= on;
inside = lerp(inside, mean * chance, blur);

// Closed shops have their shutter down.
float shutter = style == 12 && lit < 0.5 && h1.z < 0.75 ? 1 : 0;

// ---- Together ----
float glass = open * depth * (1 - bars) * (1 - spandrel);
float side = open * (1 - depth);
float3 frame = style == 3 ? 0.03 : float3(0.045, 0.045, 0.05);
float3 color = lerp(wall, wall * 0.45, side);
color = lerp(color, frame, open * depth * bars);
color = lerp(color, float3(0.02, 0.025, 0.03), open * spandrel);
color = lerp(color, cloth * cover * 0.12 + 0.012, glass);
// Letters that a tenant pasted on the glass
#if !RAY
if (!isFlat && Tint.a > 0.002)
{
	float2 pane_ = (rect.zw - rect.xy) * size;
	float side_ = min(pane_.x * 0.92, pane_.y * 0.6), k = floor(Tint.a * 255 + 0.5) - 1;
	float text = LETTER(k, (q - float2(0.5, 0.40)) * pane_ / side_ + 0.5, px / side_) * glass;
	color = lerp(color, Tint.rgb * 0.7, text);
	inside = lerp(inside, Tint.rgb * light * on * 0.30, text);
	rough = lerp(rough, 0.4, text);
}
#endif
if (shutter > 0.5)
{
	float slat = 0.75 + 0.35 * sin(f.y * size.y * 6.2832 / 0.09) * saturate(1.3 - px.y * 40);
	color = lerp(color, lerp(float3(0.20, 0.21, 0.21), float3(0.13, 0.17, 0.20), h2.x) * slat, open * depth);
	glass = 0;
}
float through = 1 - pow(1 - facing, 5);
Glow = inside * glass * through * 1.25 * Pw + color * sky * (1 - glass);
Rough = lerp(rough, 0.30, open * depth * bars);
Rough = lerp(Rough, 0.05 + 0.05 * h1.z, max(glass, open * spandrel));
Metal = lerp(metal, 0, open);
#if !RAY
if (glass + spandrel > 0.01)
{
	// No pane sits perfectly straight, so every one mirrors a slightly different piece of the street.
	float2 tilt = (N.hash2(cell * 3.7 + column + seed) - 0.5) * 0.020 + (float2(N.noise(m * 1.3), N.noise(m * 1.3 + 40)) - 0.5) * 0.012;
	// Close up, rain runs down the glass.
	float close = saturate(2 - meters / 20) * Wet;
	if (close > 0)
	{
		float2 run = Texture2DSampleLevel(Grime, GrimeSampler, m / float2(1.9, 4.6), log2(max(px.x / 1.9, px.y / 4.6) * 1024)).rg - 0.5;
		Rough += close * 0.22 * saturate(run.y * 3 + run.x) * glass;
		tilt += close * run.yx * float2(0.05, 0.02);
	}
	Nrm = normalize(n + bump * (1 - open) + (right * tilt.x + float3(0, 0, 1) * tilt.y) * open);
}
#endif
return color;
