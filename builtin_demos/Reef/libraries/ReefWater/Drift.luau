--!strict
-- What floats in the sea: motes round the eye that give it depth, strings of bubbles out of the sand, and the
-- bubbles of the diver who holds the camera. One mesh of small squares that turn to the eye, and one draw call:
-- the shader puts each where it is at a second of the film.

local Look = require(script.Parent.Parent.ReefKit.Look)
local Mesh = require(script.Parent.Parent.ReefKit.Mesh)
local Ground = require(script.Parent.Parent.ReefBed.Ground)
local Shots = require(script.Parent.Parent.ReefShow.Shots)

local Drift = {}

-- Row 0 of a point is its place and a number of its own, row 1 which corner it is, its size in metres and its kind:
-- 0 a mote, 1 a bubble of a string, 2 one that is breathed out. Row 2 is for a string how high it goes and how
-- fast, and for a breath the second it is born, how fast it rises and how long it is there.
local SHADER = [[
#pragma parameter vec4 eye = 0, 0, 0, 0
#pragma parameter vec4 right = 1, 0, 0, 0.001
#pragma parameter vec4 up = 0, 1, 0, 0
void Vertex(inout VertexInput v) {
	// Metres of the box round the eye that the motes fill again and again.
	const float BOX = 11.0;
	vec4 own = v.Attribute[0], shape = v.Attribute[1], goes = v.Attribute[2];
	float clock = eye.w, size = shape.z, seed = own.w;
	vec3 at = own.xyz;
	// The swell carries everything to and fro.
	vec3 surge = vec3(0.10, 0.02, 0.24) * sin(clock * 1.05 + at.z * 0.05);
	if (shape.w < 0.5) {
		at = at * BOX + vec3(0.05, -0.012, 0.09) * clock + surge
			+ 0.10 * vec3(sin(clock * 0.31 + seed * 40.0), sin(clock * 0.23 + seed * 71.0), cos(clock * 0.27 + seed * 57.0));
		at = eye.xyz + mod(at - eye.xyz + BOX * 0.5, BOX) - BOX * 0.5;
		float far = distance(at, eye.xyz);
		// Never finer than the pixels, or it would flicker, and none at the edge of the box or on the lens.
		size = max(size, far * right.w * 0.62) * smoothstep(BOX * 0.5, BOX * 0.42, far) * smoothstep(0.25, 0.6, far);
	} else {
		float rises;
		if (shape.w < 1.5) {
			rises = fract(clock * goes.y / goes.x + seed) * goes.x;
			size *= smoothstep(0.0, 0.05, rises) * (0.8 + 0.05 * rises);
			at += surge * min(rises * 0.3, 1.0);
		} else {
			float age = clock - goes.x;
			rises = max(age, 0.0) * goes.y;
			size *= smoothstep(0.0, 0.1, age) * smoothstep(goes.z, goes.z - 0.4, age);
			at.xz += (vec2(fract(seed * 91.7), fract(seed * 37.3)) - 0.5) * min(rises, 2.0) * 0.5;
		}
		// A bubble goes up in a screw.
		at += vec3(sin(rises * 7.0 + seed * 60.0), 0.0, cos(rises * 6.1 + seed * 47.0)) * min(rises * 0.1, 0.045);
		at.y += rises;
		size *= smoothstep(-0.05, -0.35, at.y);
		float far = distance(at, eye.xyz);
		size *= smoothstep(0.10, 0.22, far);
		size = size > 0.0 ? max(size, far * right.w * 0.7) : 0.0;
	}
	v.Position = at + (right.xyz * shape.x + up.xyz * shape.y) * size;
	v.Normal = normalize(eye.xyz - at + 1e-4);
	v.Attribute[2] = vec4(size, seed, 0.0, 0.0);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 at = i.Attributes[1].xy;
	float round_ = dot(at, at), seed = i.Attributes[2].y;
	if (i.Attributes[1].w < 0.5) {
		// A mote is a shred and no ball.
		float turn = atan(at.y, at.x);
		if (round_ > 0.55 + 0.35 * sin(turn * 3.0 + seed * 50.0)) discard;
		o.Albedo = mix(vec3(0.42, 0.44, 0.34), vec3(0.62, 0.64, 0.58), fract(seed * 17.0));
		o.Normal = normalize(vec3(-0.3, 0.86, -0.42) + i.View * 0.4);
		o.Roughness = 1.0;
		o.Specular = 0.0;
		return;
	}
	if (round_ > 1.0) discard;
	vec3 to = normalize(cross(right.xyz, up.xyz));
	vec3 n = right.xyz * at.x + up.xyz * at.y + to * sqrt(1.0 - round_);
	// Air under water is a mirror but for its middle, which is a small window on what is behind.
	float rim = smoothstep(0.60, 0.92, round_);
	vec3 back = reflect(-to, n);
	float window = smoothstep(0.80, 0.97, dot(back, normalize(vec3(-0.3, 0.86, -0.42))));
	float above = smoothstep(0.2, 0.9, back.y) * smoothstep(0.35, 0.75, round_);
	float shine = rim * (0.46 + 0.42 * n.y) + window * 1.6 + above * 0.45 + 0.35 * smoothstep(0.55, 0.9, -n.y) * smoothstep(0.5, 0.7, round_);
	// Only what shines is drawn. The rest is left out and not blended, so the bubble stands in the depth of the
	// picture and the sea lies over it as over anything else.
	if (shine < 0.16) discard;
	o.Albedo = vec3(0.02);
	o.Normal = n;
	o.Specular = 0.0;
	o.Roughness = 0.6;
	o.Emissive = mix(vec3(0.10, 0.34, 0.48), vec3(0.75, 0.95, 1.0), clamp(shine, 0.0, 1.0)) * min(0.35 + shine * 0.7, 2.2);
}
]]

local CORNERS = { Vector3.new(-1, -1, 0), Vector3.new(1, -1, 0), Vector3.new(1, 1, 0), Vector3.new(-1, 1, 0) }

local function square(b: Mesh.Builder, at: Vector3, seed: number, size: number, kind: number, x: number, y: number, z: number)
	local first = b.Count
	for _, corner in CORNERS do
		Mesh.Point(b, at, Vector3.yAxis)
		Mesh.Row(b, 0, at.X, at.Y, at.Z, seed)
		Mesh.Row(b, 1, corner.X, corner.Y, size, kind)
		Mesh.Row(b, 2, x, y, z, 0)
	end
	Mesh.Triangle(b, first, first + 1, first + 2)
	Mesh.Triangle(b, first, first + 2, first + 3)
end

-- Where gas seeps out of the sand, beside what the shots look at.
local SEEPS = {
	{ -1.5, 30 }, { 3.2, 14.5 }, { 8.2, 3.4 }, { -5.8, -9.5 }, { 2.2, -15 }, { -2.8, -40 }, { 7.5, -43 }, { -13.5, 12 }, { 24, 4 },
}

-- When the diver breathes out: the shot, the second in it, for how long and how many bubbles.
local BREATHS: { { any } } = {
	{ "Down", 0, 3.8, 900 },
	{ "Down", 8.6, 1.2, 90 },
	{ "Manta", 9.5, 1.3, 90 },
}

local part: MeshPart

function Drift.Make(root: Instance)
	local random = Random.new(41)
	local b = Mesh.New(9000)
	for _ = 1, 1500 do
		-- Few are large.
		local size = 0.0011 + 0.0034 * random:NextNumber() ^ 5
		square(b, Vector3.new(random:NextNumber(), random:NextNumber(), random:NextNumber()), random:NextNumber(), size, 0, 0, 0, 0)
	end
	for _, seep in SEEPS do
		local foot = Vector3.new(seep[1], Ground.Floor(seep[1], seep[2]), seep[2])
		for _ = 1, 46 do
			local size = 0.0035 + 0.012 * random:NextNumber() ^ 3
			local off = Vector3.new(random:NextNumber() - 0.5, 0, random:NextNumber() - 0.5) * 0.12
			-- Larger ones are faster.
			square(b, foot + off, random:NextNumber(), size, 1, -foot.Y, 0.16 + size * 11, 0)
		end
	end
	for _, breath in BREATHS do
		local start = Shots.Named(breath[1]) + breath[2]
		for index = 1, breath[4] do
			local born = start + breath[3] * (index / breath[4]) ^ 1.5 - (if breath[2] == 0 then 0.9 else 0)
			local eye = Shots.View(math.max(born + 0.25, start)).Frame
			-- They come up from under the lens, to both sides of what is looked at.
			local side = random:NextNumber(-1, 1)
			local at = eye:PointToWorldSpace(Vector3.new(side * 0.75 + math.sign(side) * 0.12, random:NextNumber(-0.75, -0.3), -random:NextNumber(0.35, 1.5)))
			local size = 0.0025 + 0.017 * random:NextNumber() ^ 5
			square(b, at, random:NextNumber(), size, 2, born, 0.30 + size * 14, random:NextNumber(2.2, 4))
		end
	end
	-- It is where the eye is, so its bounds are the whole reef.
	local shape = Mesh.Finish(b, "ReefDrift", false, 90)
	local material = Look.Material("ReefDrift", Look.Shader("ReefDriftLook", SHADER))
	part = Mesh.Part("Drift", shape, material, CFrame.identity, root)
	part.CastShadow = false
end

-- `pixel` is how many metres a pixel covers one metre off.
function Drift.Step(clock: number, eye: CFrame, pixel: number)
	local at, right, up = eye.Position, eye.RightVector, eye.UpVector
	part:SetMaterialParameter("eye", Rect.new(at.X, at.Y, at.Z, clock))
	part:SetMaterialParameter("right", Rect.new(right.X, right.Y, right.Z, pixel))
	part:SetMaterialParameter("up", Rect.new(up.X, up.Y, up.Z, 0))
end

return Drift
