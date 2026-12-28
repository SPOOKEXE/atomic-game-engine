--!strict
-- The flight over the lake: its line, the rings on it, and what a ring does when Tuft goes through.

local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Types = require(script.Parent.Parent.TuftShow.Types)

local Flight = {}

Flight.SECONDS = 6
-- The line goes on past the cut: so long would all of it take. The film leaves while the glider is still over the
-- lake, with the fall beside it and a ring ahead.
local WHOLE = 8.6

-- Where the glider goes, in the set: down over the trees, low past the waterfall, up and out.
local LINE = {
	Vector3.new(88, 133, -150),
	Vector3.new(93, 125, -167),
	Vector3.new(101, 115, -187),
	Vector3.new(109, 109, -208),
	Vector3.new(110, 107, -229),
	Vector3.new(102, 109, -249),
	Vector3.new(90, 116, -265),
	Vector3.new(77, 127, -279),
}

-- The line at even steps of its length.
local EVEN = 60
local even: { Vector3 } = {}
do
	local fine, lengths = { LINE[1] }, { 0 }
	for index = 1, #LINE - 1 do
		local a, b, c, d = LINE[math.max(index - 1, 1)], LINE[index], LINE[index + 1], LINE[math.min(index + 2, #LINE)]
		for step = 1, 20 do
			local t = step / 20
			local place = (b * 2 + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * t * t + (b * 3 - a - c * 3 + d) * t * t * t) * 0.5
			table.insert(lengths, lengths[#lengths] + (place - fine[#fine]).Magnitude)
			table.insert(fine, place)
		end
	end
	local at = 1
	for step = 0, EVEN do
		local wanted = lengths[#lengths] * step / EVEN
		while at < #fine - 1 and lengths[at + 1] < wanted do
			at += 1
		end
		even[step + 1] = fine[at]:Lerp(fine[at + 1], (wanted - lengths[at]) / (lengths[at + 1] - lengths[at]))
	end
end

-- Where the glider is after so many seconds.
function Flight.At(seconds: number): Vector3
	local place = math.clamp(seconds / WHOLE, 0, 1) * EVEN
	local index = math.min(math.floor(place), EVEN - 1)
	return even[index + 1]:Lerp(even[index + 2], place - index)
end

-- The way it goes there.
function Flight.Way(seconds: number): Vector3
	local now = math.clamp(seconds, 0.3, WHOLE - 0.3)
	return (Flight.At(now + 0.3) - Flight.At(now - 0.3)).Unit
end

-- How far it leans into its bend, in radians, right wing down positive.
local function bank(seconds: number): number
	local before, after = Flight.Way(seconds - 0.45), Flight.Way(seconds + 0.45)
	return math.clamp((before.X * after.Z - before.Z * after.X) * 1.15, -0.72, 0.72)
end

-- The frames of the flight, turned as the glider turns.
function Flight.Path(): { CFrame }
	local frames = {}
	for step = 0, 24 do
		local seconds = Flight.SECONDS * step / 24
		local at, way = Flight.At(seconds), Flight.Way(seconds)
		local nose = Vector3.new(way.X, way.Y * 0.55, way.Z).Unit
		table.insert(frames, CFrame.lookAlong(at, nose) * CFrame.Angles(0, 0, -bank(seconds)))
	end
	return frames
end

-- The camera flies behind on the same line a moment later, looks where the glider goes, and leans with it a little.
function Flight.Keys(): { Types.CameraKey }
	local keys: { Types.CameraKey } = {}
	for step = 0, 12 do
		local seconds = Flight.SECONDS * step / 12
		local at = Flight.At(seconds)
		local way = Flight.Way(seconds - 0.35)
		local flat = Vector3.new(way.X, 0, way.Z).Unit
		local back = 5.3 + 0.7 * math.sin(step / 12 * math.pi)
		-- A little to the left of the line, most of all at first: a ring straight ahead would stand round Tuft's head.
		local aside = 0.9 + 1.9 * math.clamp(1 - seconds / 1.1, 0, 1)
		local eye = at - flat * back + Vector3.new(flat.Z, 0, -flat.X) * aside + Vector3.new(0, 2.1 - way.Y * 1.4, 0)
		-- It looks down on the lake first, and then out over it.
		local early = math.clamp(1 - seconds / 1.4, 0, 1)
		local down = math.rad(7 + 14 * early * early)
		local lead = Flight.Way(seconds + 0.4)
		local sight = (flat + Vector3.new(lead.X, 0, lead.Z)).Unit
		table.insert(keys, {
			At = step / 12,
			Eye = eye,
			Aim = eye + (sight - Vector3.yAxis * math.tan(down)) * 12,
			Fov = 56 + 4 * math.sin(step / 12 * math.pi),
			Roll = math.deg(bank(seconds - 0.2)) * 0.28,
			Focus = 7.5,
		})
	end
	return keys
end

-- --- the rings ----------------------------------------------------------------------------------------------

-- Tuft goes through three, and the fourth is ahead when the film cuts.
Flight.RINGS = { 1.35, 2.95, 4.5, 6.45 }
Flight.RADIUS = 3.3
local RADIUS = Flight.RADIUS

-- Where the hoops stand. Tuft's middle is a little over its feet, and the wing over that.
function Flight.Hoops(): { CFrame }
	local hoops = {}
	for index, seconds in Flight.RINGS do
		hoops[index] = CFrame.lookAlong(Flight.At(seconds) + Vector3.yAxis * 0.9, Flight.Way(seconds))
	end
	return hoops
end

local SHADER = [[
#pragma parameter float clock = 0
#pragma parameter float since = -9
#pragma parameter float hue = 0
void Vertex(inout VertexInput v) {
	vec4 own = v.Attribute[0];
	// The camera is close to a ring just before Tuft goes through: it grows thin then, or it would be a hose.
	if (abs(own.w) < 0.5) v.Position -= v.Normal * (own.x > 0.5 ? 0.075 : 0.021) * smoothstep(-0.9, -0.1, since);
	// `Position` is a place in the world: what moves in the ring's own space goes through `MoveLocal`.
	if (own.w > 1.5) MoveLocal(v, -v.Local * exp(-max(since, 0.0) * 9.0));
	else if (own.w > 0.5) {
		// A spark: it flies from the ring once Tuft is through, and falls.
		float t = max(since, 0.0), life = 0.55 + own.z * 0.9;
		vec3 out_ = normalize(vec3(v.Attribute[1].xy, 0.0));
		vec3 throw_ = out_ * (own.x * 2.6 - 0.9) + vec3(0.0, 0.0, -own.y * 7.0 - 1.0) + vec3(0.0, own.z * 1.6, 0.0);
		// Those round Tuft fly on with it and stay behind slowly.
		if (v.Attribute[1].w < 0.0) throw_ = out_ * (0.9 + own.x * 2.4) + vec3(0.0, 0.5, 1.2 + own.y * 3.6);
		float size = since < 0.0 || t > life ? 0.0 : (1.0 - t / life);
		// Its corners stand as far from its middle as the free row says, each along its normal.
		v.Position += v.Normal * abs(v.Attribute[1].w) * (size - 1.0);
		MoveLocal(v, throw_ * (1.0 - exp(-t * 2.2)) / 2.2 - vec3(0.0, 1.5 * t * t, 0.0));
	}
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 own = i.Attributes[0];
	float t = max(since, 0.0);
	float flash = since < 0.0 ? 0.0 : exp(-t * 12.0);
	float close = smoothstep(-0.9, -0.1, since);
	// The camera passes the ring a quarter of a second after Tuft, and by then it is nearly out.
	float left = since < 0.0 ? 1.0 : exp(-t * 9.0);
	float run = 0.75 + 0.25 * sin(i.MeshUV.x * 6.2831853 * 3.0 - clock * 5.0);
	vec3 gold = vec3(1.0, 0.72, 0.2), hot = vec3(1.0, 0.9, 0.55);
	o.Albedo = gold * 0.2;
	o.Roughness = 0.6;
	// The soft light round Tuft at the moment it goes through.
	if (own.w > 1.5) {
		float edge = max(1.0 - abs(i.MeshUV.x), 0.0);
		float shown = since < 0.0 ? 0.0 : 0.3 * exp(-t * 4.0) * smoothstep(0.6, 0.15, t);
		// It has to come to nothing before it is cut off: gold this strong shows a rim at the smallest share.
		o.Alpha = max(edge * edge * edge * shown - 0.002, 0.0);
		if (o.Alpha <= 0.0) discard;
		o.Albedo = vec3(0.0);
		o.Emissive = gold * 4.5;
		return;
	}
	float bright = own.w > 0.5 ? 6.0 : (own.x > 0.5 ? 11.0 : 5.5 * run) * left * (1.0 - 0.55 * close) + flash * 1.6;
	if (own.w < 0.5 && left < 0.04) discard;
	o.Emissive = mix(gold, hot, clamp(0.45 + flash * 0.5 + own.x * 0.5, 0.0, 1.0)) * bright;
	o.Alpha = 1.0;
}
]]

local rings: { MeshPart } = {}

-- Sparks from places `out` metres round the middle. With `own` they belong to Tuft and not to a ring, which the
-- shader reads from the sign of their size.
local function sparks(b: Shapes.Builder, seed: number, count: number, out: number, own: boolean)
	for spark = 1, count do
		local angle = Shapes.Chance(seed, spark, 1) * 2 * math.pi
		local middle = Vector3.new(math.cos(angle), math.sin(angle), 0) * out
		if own then
			middle = middle * (0.4 + 0.6 * Shapes.Chance(seed, spark, 6)) + Vector3.zAxis * (Shapes.Chance(seed, spark, 7) - 0.4) * 1.4
		end
		local size = 0.022 + 0.04 * Shapes.Chance(seed, spark, 2) ^ 2
		local first = b.Count
		for _, corner in { Vector3.xAxis, Vector3.yAxis, -Vector3.xAxis, -Vector3.yAxis, Vector3.zAxis, -Vector3.zAxis } do
			Shapes.Point(b, middle + corner * size, corner, 0, 0)
			Shapes.Row(b, 0, Shapes.Chance(seed, spark, 3), Shapes.Chance(seed, spark, 4), Shapes.Chance(seed, spark, 5), 1)
			Shapes.Row(b, 1, middle.X, middle.Y, middle.Z, if own then -size else size)
		end
		for side = 0, 3 do
			Shapes.Triangle(b, first + side, first + (side + 1) % 4, first + 4)
			Shapes.Triangle(b, first + (side + 1) % 4, first + side, first + 5)
		end
	end
end

-- A flat band from one radius to another whose coordinate runs from `from` to `to` across it, seen from both sides.
local function band(b: Shapes.Builder, inner: number, outer: number, from: number, to: number, kind: number)
	local AROUND = 48
	local first = b.Count
	for step = 0, AROUND do
		local angle = step / AROUND * 2 * math.pi
		local out = Vector3.new(math.cos(angle), math.sin(angle), 0)
		for side = 0, 2 do
			Shapes.Point(b, out * (inner + (outer - inner) * side / 2), Vector3.zAxis, from + (to - from) * side / 2, 0)
			Shapes.Row(b, 0, 0, 0, 0, kind)
			Shapes.Row(b, 1, 0, 0, 0, 0)
		end
	end
	for step = 0, AROUND - 1 do
		for side = 0, 1 do
			local a = first + step * 3 + side
			local c = a + 3
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
			Shapes.Triangle(b, a, c, a + 1)
			Shapes.Triangle(b, a + 1, c, c + 1)
		end
	end
end

-- What flies with Tuft for a moment behind a ring: a ball of light and sparks.
local burst: { { Part: MeshPart, Middle: CFrame } } = {}
local home = CFrame.identity

-- Two thin hoops that cross, five beads on them, and the sparks they burst into. The light round them is laid on by
-- `Air`, after the sky.
local function hoop(seed: number): Shapes.Shape
	local b = Shapes.New(6000)
	local function row(first: number, x: number, y: number, z: number, w: number)
		for index = first, b.Count - 1 do
			Shapes.Row(b, 0, x, y, z, w, index)
			local place = Shapes.Place(b, index)
			Shapes.Row(b, 1, place.X, place.Y, place.Z, 0, index)
		end
	end
	for strand = 0, 1 do
		local first = b.Count
		local SIDES, AROUND = 8, 96
		for step = 0, AROUND do
			local angle = step / AROUND * 2 * math.pi
			local wave = 0.06 * math.sin(angle * 5 + strand * math.pi)
			local out = Vector3.new(math.cos(angle), math.sin(angle), 0)
			local middle = out * (RADIUS + wave) + Vector3.zAxis * (0.05 * math.cos(angle * 5 + strand * math.pi))
			for side = 0, SIDES do
				local turn = side / SIDES * 2 * math.pi
				local normal = out * math.cos(turn) + Vector3.zAxis * math.sin(turn)
				Shapes.Point(b, middle + normal * 0.035, normal, step / AROUND, side / SIDES)
			end
		end
		row(first, 0, 0, 0, 0)
		for step = 0, AROUND - 1 do
			for side = 0, SIDES - 1 do
				local a = first + step * (SIDES + 1) + side
				local c = a + SIDES + 1
				Shapes.Triangle(b, a, c, a + 1)
				Shapes.Triangle(b, a + 1, c, c + 1)
			end
		end
	end
	for bead = 0, 4 do
		local angle = (bead / 5 + 0.05 * seed) * 2 * math.pi
		local middle = Vector3.new(math.cos(angle), math.sin(angle), 0) * RADIUS
		local first = b.Count
		for up = 0, 8 do
			for round = 0, 12 do
				local tilt, turn = (up / 8 - 0.5) * math.pi, round / 12 * 2 * math.pi
				local normal = Vector3.new(math.cos(tilt) * math.cos(turn), math.sin(tilt), math.cos(tilt) * math.sin(turn))
				Shapes.Point(b, middle + normal * 0.15, normal, 0, 0)
			end
		end
		row(first, 1, 0, 0, 0)
		for up = 0, 7 do
			for round = 0, 11 do
				local a = first + up * 13 + round
				Shapes.Triangle(b, a, a + 13, a + 1)
				Shapes.Triangle(b, a + 1, a + 13, a + 14)
			end
		end
	end
	sparks(b, seed, 45, RADIUS, false)
	return Shapes.Finish(b, `ValleyRing{seed}`)
end

function Flight.Build(origin: CFrame, parent: Instance)
	local shader = Instance.new("ShaderScript")
	shader.Name = "TuftValleyRing"
	shader.Source = SHADER
	shader.Parent = game:GetService("ReplicatedStorage")
	local material = Instance.new("Material")
	material.Name = "TuftValleyRing"
	material.Shader = "TuftValleyRing"
	material.Parent = shader
	for index, at in Flight.Hoops() do
		local part = Shapes.Part("Ring", hoop(index), material, origin * at, parent)
		part.CastShadow = false
		-- Drawn with the see-through things, after the water: the water's mirror looks for what it shows in coarse
		-- steps over the picture, and would catch such thin hoops only here and there, as loose strokes.
		part.Transparency = 0.02
		rings[index] = part
	end
	home = origin
	local function follower(name: string, transparency: number, make: (Shapes.Builder) -> ())
		local b = Shapes.New(1200)
		make(b)
		local shape = Shapes.Finish(b, `Valley{name}`)
		local part = Shapes.Part(name, shape, material, origin * CFrame.new(Flight.At(0)), parent)
		part.CastShadow = false
		part.Transparency = transparency
		table.insert(burst, { Part = part, Middle = CFrame.new((shape.High + shape.Low) * 0.5) })
	end
	-- The sparks are solid: only what has a depth of its own stays sharp when the film blurs the land that rushes by.
	follower("BurstSparks", 0, function(b)
		sparks(b, 9, 60, 1.05, true)
	end)
	follower("BurstLight", 0.02, function(b)
		band(b, 0, 2.1, 0, 1, 2)
	end)
end

-- The rings are only there while Tuft flies: long after a ring's burst nothing of it is drawn.
function Flight.Hide()
	for _, part in rings do
		part:SetMaterialParameter("since", 100)
	end
	for _, one in burst do
		one.Part:SetMaterialParameter("since", 100)
	end
end

function Flight.Step(seconds: number)
	for index, at in Flight.RINGS do
		local part = rings[index]
		part:SetMaterialParameter("clock", seconds)
		part:SetMaterialParameter("since", seconds - at)
	end
	local since = 100
	for _, at in Flight.RINGS do
		if seconds >= at and seconds - at < since then
			since = seconds - at
		end
	end
	local tuft = home * CFrame.lookAlong(Flight.At(seconds) + Vector3.yAxis * 0.7, Flight.Way(seconds))
	for _, one in burst do
		one.Part.CFrame = tuft * one.Middle
		one.Part:SetMaterialParameter("clock", seconds)
		one.Part:SetMaterialParameter("since", since)
	end
end

return Flight
