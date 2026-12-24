--!strict
-- The white plating of the rings and the head module, worked out in a shader and not painted.
--
-- The same plates are seen from 5 m and from 600 m. A painted picture is too coarse at one end
-- and crawls at the other, so each seam, port and stain here is told how wide a pixel is and
-- covers its true share of it. It also reads where in the world it is, so the sectors of a ring
-- share one mesh and no two of them have the same tiles or the same rust. That is why the
-- station has to stand at the origin of the world, along X.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local Paint = require(script.Parent.Parent.DerelictKit.Paint)

-- Metres of the outer side of a ring. The tiles are an 88th part of the way round.
local RADIUS = 66
-- Metres one unit of the mesh's texture coordinate stands for: the kit's `Hull` picture.
local SPAN = 16

local COMMON = [[
#pragma texture grime
// Metres of a row of tiles, and of a tile along it.
#pragma parameter float tall = 3.4
#pragma parameter float span = 4.71239
// Whether there are rows of ports, and how bright a lit one is.
#pragma parameter float ports = 1
#pragma parameter float glow = 3
// The way to a sun behind the hull, as long as the edge it draws is bright.
#pragma parameter vec3 dawn = 0, 0, 0

float Dice(vec3 cell) {
	uvec3 q = uvec3(ivec3(floor(cell)) + 65536) * uvec3(1597334677u, 3812015801u, 2798796415u);
	uint n = (q.x ^ q.y ^ q.z) * 1597334677u;
	n = (n ^ (n >> 15)) * 2246822519u;
	return float((n ^ (n >> 13)) & 0xffffffu) / 16777215.0;
}
// Smooth noise with one cell to a unit, -1 to 1. Its slope has no steps, which a height needs: read
// from a picture, the slope jumps at every texel and the light on it breaks into blocks.
float Swell(vec2 at, float part) {
	vec2 cell = floor(at), t = at - cell;
	t = t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
	return mix(mix(Dice(vec3(cell, part)), Dice(vec3(cell + vec2(1.0, 0.0), part)), t.x),
			   mix(Dice(vec3(cell + vec2(0.0, 1.0), part)), Dice(vec3(cell + 1.0, part)), t.x), t.y) * 2.0 - 1.0;
}
// How much of a pixel `wide` across lies within `reach` of a line that is `off` away.
float Cover(float off, float reach, float wide) {
	return max(min(off + wide * 0.5, reach) - max(off - wide * 0.5, -reach), 0.0) / wide;
}
// The normal that a height in metres bends the surface to. Any height will do, as only its
// difference to the next pixel is asked for.
vec3 Bent(vec3 normal, vec3 at, float height) {
	vec3 px = dFdx(at), py = dFdy(at);
	vec3 r1 = cross(py, normal), r2 = cross(normal, px);
	float area = dot(px, r1);
	vec3 slope = sign(area) * (dFdx(height) * r1 + dFdy(height) * r2);
	return normalize(max(abs(area), 1e-9) * normal - slope);
}

// The thin warm line on what turns away from the eye in front of a low sun. The plating has it
// from dust and scratches, which the lit side alone does not show.
vec3 Edge(vec3 normal, vec3 view) {
	float power = length(dawn);
	if (power <= 0.0) return vec3(0.0);
	vec3 to = dawn / power;
	float turned = pow(1.0 - clamp(dot(normal, view), 0.0, 1.0), 2.5);
	float before = smoothstep(0.3, 0.95, dot(-view, to));
	// Where the hull turns away wholly it would burn a white bow into the picture.
	turned *= 1.15 / (1.0 + turned);
	return vec3(1.0, 0.52, 0.22) * power * turned * before * smoothstep(-0.45, 0.1, dot(normal, to));
}

struct Plates { vec3 Albedo; vec3 Emissive; vec3 Normal; float Roughness; float Metalness; float Occlusion; };

// `p` is metres along and across, `part` a number of the hull it is on, `burnt` 0 to 1.
Plates Plating(vec2 p, float part, float burnt, vec3 normal, vec3 at) {
	Plates o;
	// The steps of `p` jump where the angle round the axis starts over.
	vec2 wide = min(fwidth(p), vec2(4.0)) + 1e-4;
	float pixel = max(wide.x, wide.y);

	float row = floor(p.y / tall);
	float inRow = p.y - row * tall;
	// The rows stand in line, as rows set half a tile further on would be a wall of bricks. A few
	// stand off, and some tiles are joined or cut in two, or it would be a grid.
	float along = p.x + (Dice(vec3(row, part, 3.0)) < 0.12 ? 0.5 * span : 0.0);
	float column = floor(along / span);
	float pair = floor(column * 0.5);
	float inTile = along - column * span, width = span;
	if (Dice(vec3(pair, row, part + 11.0)) < 0.34) {
		column = pair * 2.0;
		inTile = along - column * span;
		width = 2.0 * span;
	}
	float high = tall, inHigh = inRow, half_ = 0.0;
	if (Dice(vec3(column, row, part + 23.0)) < 0.12) {
		half_ = step(tall * 0.5, inRow);
		high = tall * 0.5;
		inHigh = inRow - half_ * high;
	}
	vec3 tile = vec3(column, row + half_ * 0.5 * 512.0, part);
	float offX = min(inTile, width - inTile), offY = min(inHigh, high - inHigh);
	float off = min(offX, offY);
	float tone = Dice(tile), kind = Dice(tile + 57.0);

	// The picture has one level, so each reading of it goes to its mean before its spots are
	// smaller than a pixel. Read on, they would be another dot in every pixel and every frame.
	vec3 broad = mix(texture(grime, p / 71.0 + part * 0.37).rgb, vec3(0.5), smoothstep(1.0, 5.0, pixel));
	vec3 mid = mix(texture(grime, p.yx / 19.0 + part * 0.13).rgb, vec3(0.5), smoothstep(0.5, 1.6, pixel));
	float near = 1.0 - smoothstep(0.02, 0.09, pixel);
	vec3 fine = mix(vec3(0.5), texture(grime, p / 3.7).rgb, near);

	// Seams of three strengths, so that the grid is not a grid.
	float strong = 0.026 + 0.05 * pow(Dice(vec3(column, row, part + 5.0)), 3.0);
	float seam = max(Cover(offX, strong, wide.x), Cover(offY, 0.03, wide.y));
	float wear = mid.g * 0.62 + fine.g * 0.38;
	// Dirt creeps out of a seam where the hull is dirty.
	float dirty = smoothstep(0.42, 0.72, broad.r);
	// Thinner than a pixel it is as much paler as the pixel is wider.
	float creep = 0.012 + 0.09 * wear * dirty, spread = creep + 0.25 * pixel * pixel;
	float halo = exp(-off * off / spread) * sqrt(creep / spread) * (0.25 + 0.75 * dirty);

	// Neighbours are all but one white: what tells plates apart is the seam. Dirt lies in wide soft
	// fields that know nothing of the plates and go on over their seams.
	vec3 colour = mix(vec3(0.456, 0.437, 0.403), vec3(0.496, 0.477, 0.443), tone);
	// One in ten came from another yard or another year.
	if (kind > 0.94) colour *= vec3(0.74, 0.77, 0.81);
	else if (kind > 0.89) colour *= vec3(0.96, 0.88, 0.74);
	colour *= mix(vec3(1.06), vec3(0.76, 0.735, 0.69), smoothstep(0.15, 0.95, broad.g * 0.7 + broad.r * 0.3));
	colour *= mix(vec3(1.0), vec3(0.90, 0.87, 0.81), smoothstep(0.40, 1.0, mid.r));
	colour *= 0.94 + 0.12 * fine.r;
	colour = mix(colour, vec3(0.10, 0.082, 0.062), halo * 0.7);

	// Rust eats outwards from the seams, in a few places only.
	float place = smoothstep(0.55, 0.72, broad.b);
	// How far it got, in patches of a metre or two: up to a hand here and nothing beside it.
	float eaten = 0.44 + (wear - 0.5) * 2.4 + place * 0.14;
	// Far off it is a line along the seam that covers its share of the pixel.
	float bite = mix(smoothstep(0.38, 0.62, eaten - off * 2.2), Cover(off, clamp(eaten - 0.50, 0.0, 0.5) / 2.2, pixel), smoothstep(0.08, 0.3, pixel));
	float rust = place * bite;
	vec3 rusty = mix(vec3(0.030, 0.011, 0.007), vec3(0.135, 0.034, 0.014), fine.b * 0.6 + mid.b * 0.4);
	colour = mix(colour, rusty, rust * 0.85);
	// What ran off it and dried.
	float run = smoothstep(0.52, 0.8, texture(grime, vec2(p.y / 2.6, p.x / 41.0)).r) * smoothstep(0.40, 0.60, broad.b);
	run = mix(run, 0.25 * smoothstep(0.40, 0.60, broad.b), smoothstep(0.15, 0.7, pixel));
	colour = mix(colour, vec3(0.20, 0.145, 0.10), run * 0.34);
	// Broad streaks of old dirt across the tread, for the eye that is too far off for the thin ones.
	float streak = smoothstep(0.52, 0.78, texture(grime, vec2(p.y / 11.0, p.x / 71.0) + part * 0.21).r);
	streak = mix(streak, 0.3, smoothstep(0.6, 2.2, pixel)) * (0.35 + 0.65 * dirty);
	colour = mix(colour, colour * mix(vec3(0.60, 0.56, 0.49), vec3(0.62, 0.40, 0.25), place), streak * (0.5 + 0.35 * place));

	float rough = 0.46 + 0.16 * tone + 0.14 * dirty + 0.3 * rust + (fine.g - 0.5) * 0.2;
	float metal = 0.0;
	vec3 light = vec3(0.0);

	// A tile that is gone shows what is under it.
	float gone = step(0.996, kind) * Cover(max(0.0, 0.12 - off), 0.06, pixel);
	colour = mix(colour, vec3(0.018, 0.017, 0.016), gone);

	// Rows of ports, a hand high, in runs of a dozen metres, and few of them still lit.
	float band = floor(p.x / (span * 4.0));
	float runs = step(Dice(vec3(row, part, 31.0)), 0.17) * step(Dice(vec3(band, row, part + 37.0)), 0.62) * ports;
	if (runs > 0.0) {
		float pitch = span / 4.0;
		float port = floor(p.x / pitch);
		float shape = Cover(abs(p.x - (port + 0.5) * pitch), 0.2, wide.x);
		shape = mix(shape, 0.4 / pitch, smoothstep(0.5, 1.2, wide.x / pitch));
		shape *= Cover(abs(inRow - tall * 0.5), 0.15, wide.y);
		colour = mix(colour, vec3(0.012), shape);
		float on = step(Dice(vec3(band, row, part + 41.0)), 0.5) * step(Dice(vec3(port, row, part + 43.0)), 0.72);
		light = mix(vec3(1.0, 0.72, 0.42), vec3(0.9, 0.95, 1.0), step(0.6, Dice(vec3(band, row, part + 47.0)))) * shape * on * glow;
	}
	colour = mix(colour, vec3(0.022, 0.019, 0.016), seam * 0.92);

	// By a tear the heat turned the paint to straw, in fields with no straight edge, and smoke licked
	// back along the hull from some places of the edge and not from others.
	float soot = 0.0;
	if (burnt > 0.0) {
		float lick = texture(grime, vec2(p.x / 61.0, p.y / 13.0) + 0.31).g, patch_ = texture(grime, p / 23.0 + 0.57).r;
		float straw = smoothstep(0.12, 0.5, burnt * 0.9 + (broad.g - 0.5) * 0.5 + (patch_ - 0.5) * 0.5);
		colour = mix(colour, colour * mix(vec3(0.94, 0.80, 0.60), vec3(0.66, 0.52, 0.35), wear), straw * 0.85);
		soot = smoothstep(0.5, 0.86, burnt * 0.5 + (lick - 0.5) * 1.1 + (patch_ - 0.5) * 0.7 + (fine.r - 0.5) * 0.15);
		colour = mix(colour, vec3(0.028, 0.023, 0.019), soot * 0.88);
		rough = mix(rough, 0.85, max(soot, straw * 0.6));
	}

	// Near by the sheet shows what was dragged along it: hairs a finger wide, brighter and smoother
	// than the rest. They are gone before a pixel is as wide as they are.
	float close = 1.0 - smoothstep(0.015, 0.05, pixel);
	if (close > 0.0) {
		float hair = smoothstep(0.62, 0.82, texture(grime, vec2(p.x / 60.0, p.y / 5.0) + tone).g) * smoothstep(0.35, 0.7, mid.r) * close;
		colour = mix(colour, colour * 1.2, hair * (1.0 - rust) * (1.0 - soot));
		rough = mix(rough, 0.34, hair * 0.6);
	}

	// Sheet metal: a plate leans a little and sags between its frames, and here and there it has a dent
	// as wide as a man and a finger deep. The seam is a groove as long as a pixel can show it.
	float lean = (tone - 0.5) * inTile * 0.006 + (kind - 0.5) * inHigh * 0.008;
	float sag = sin(3.14159 * inTile / width) * sin(3.14159 * inHigh / high) * (0.006 + 0.016 * tone);
	float dent = smoothstep(0.35, 1.0, Swell(p / 1.7, part + 61.0)) * 0.03 + Swell(p / 3.1, part + 67.0) * 0.01;
	float groove = 0.028 * exp(-off * off / 0.0016) * close;
	float relief = lean - sag - dent - groove - gone * 0.05;
	o.Normal = mix(normal, Bent(normal, at, relief), 1.0 - smoothstep(0.12, 0.5, pixel));
	o.Albedo = colour;
	o.Emissive = light;
	o.Roughness = clamp(rough, 0.2, 1.0);
	o.Metalness = metal;
	o.Occlusion = 1.0 - 0.45 * halo * near;
	return o;
}
]]

local RING = COMMON .. [[
#pragma parameter vec3 tear = 0, 0, -10 // degrees of the two torn ends, and which ring
void Surface(SurfaceInput i, inout SurfaceOutput s) {
	vec3 at = i.WorldPosition;
	float angle = atan(at.y, at.z);
	float ring = floor((at.x + 500.0) / 150.0);
	float burnt = 0.0;
	if (abs(ring - tear.z) < 0.5) {
		float degrees_ = degrees(angle);
		float away = min(abs(degrees_ - tear.x), abs(degrees_ - tear.y));
		burnt = 1.0 - smoothstep(0.0, 11.0, away);
		// What hangs or drifts in the gap came out of the fire.
		if (degrees_ < tear.x && degrees_ > tear.y) burnt = max(burnt, 0.7);
		// The flaps say themselves how near their end is, which is not where the ring ends.
		burnt = max(burnt, i.Attributes[0].z);
	}
	Plates o = Plating(vec2(angle * 66.0, i.MeshUV.y * 16.0), ring, burnt, i.Normal, at);
	// The last hand of a torn flap is raw: a dark line that says the skin ends here.
	o.Albedo *= 1.0 - 0.85 * smoothstep(0.76, 0.86, i.Attributes[0].y) * step(0.6, i.Attributes[0].z);
	// The low sun lies flat on the flank of the torn ring, and its sheen towards the lens burnt the
	// lower end out. There the hull is dull and gives back a sixteenth, and more the higher it stands.
	float held = 1.0;
	if (dot(dawn, dawn) > 0.0 && abs(ring - tear.z) < 0.5)
		held = 1.0 - 0.94 * (1.0 - smoothstep(-60.0, 20.0, at.y)) * smoothstep(0.0, 0.1, dot(i.Normal, normalize(dawn)));
	s.Albedo = o.Albedo * inColour.rgb * held;
	s.Emissive = o.Emissive + Edge(i.Normal, i.View) * held;
	s.Specular *= smoothstep(0.4, 1.0, held);
	s.Normal = o.Normal;
	s.Roughness = o.Roughness;
	s.Metalness = o.Metalness;
	s.Occlusion = o.Occlusion;
}
]]

-- The head is a cylinder of 21 m, greyer and with smaller tiles.
local HEAD = COMMON .. [[
void Surface(SurfaceInput i, inout SurfaceOutput s) {
	vec3 at = i.WorldPosition;
	Plates o = Plating(vec2(at.x, atan(at.y, at.z) * 21.0 + 400.0), 9.0, 0.0, i.Normal, at);
	s.Albedo = o.Albedo * inColour.rgb;
	s.Emissive = o.Emissive + Edge(i.Normal, i.View);
	s.Normal = o.Normal;
	s.Roughness = o.Roughness;
	s.Metalness = o.Metalness;
	s.Occlusion = o.Occlusion;
}
]]

local Plating = { Radius = RADIUS, Span = SPAN }

-- Three noises that share no size: red and green clouds, blue spots.
local function grime(): string
	local s = Paint.New(1024)
	local graph = Instance.new("ImageGraph")
	graph.Name = "DerelictPlatingGrime"
	graph.InstanceKey = graph.Name
	graph.Parent = ReplicatedStorage
	s.Graph:SetOutput(
		"grime",
		Paint.Pick(
			s,
			"0.r 1.r 2.r one",
			Paint.Levels(s, Paint.Noise(s, 5, 7, 171, 0.56), 0.28, 0.72),
			Paint.Levels(s, Paint.Noise(s, 13, 6, 172, 0.62), 0.28, 0.72),
			Paint.Levels(s, Paint.Noise(s, 7, 6, 173, 0.6), 0.28, 0.72)
		),
		{ Space = "linear" }
	)
	s.Graph:CommitTo(graph)
	return graph:GetImage("grime")
end

local picture = ""
local made: { [string]: Material } = {}

local function material(name: string, source: string): Material
	local ready = made[name]
	if ready ~= nil then
		return ready
	end
	if picture == "" then
		picture = grime()
	end
	local shader = Instance.new("ShaderScript")
	shader.Name = name
	shader.Source = source
	shader.Parent = ReplicatedStorage
	local new = Instance.new("Material")
	new.Name = name
	new.Shader = name
	new:SetMaterialTexture("grime", picture)
	new.Parent = ReplicatedStorage
	made[name] = new
	return new
end

-- The plating of the rings. `from` and `to` are the torn ends in degrees above the side that
-- looks to +Z, on ring number `ring`, counted from x = -500 in steps of 150 m.
function Plating.Ring(from: number, to: number, ring: number): Material
	local new = material("DerelictRingPlating", RING)
	new:SetMaterialParameter("tear", Vector3.new(from, to, ring))
	return new
end

-- The plating of the head module, whose tiles run along the station.
function Plating.Head(): Material
	local new = material("DerelictHeadPlating", HEAD)
	new:SetMaterialParameter("tall", 1.9)
	new:SetMaterialParameter("span", 2.75)
	new:SetMaterialParameter("ports", 0)
	return new
end

-- Sets the edge that a sun behind the station draws on its white hull; zero for none.
function Plating.Dawn(way: Vector3)
	for _, new in made do
		new:SetMaterialParameter("dawn", way)
	end
end

return Plating
