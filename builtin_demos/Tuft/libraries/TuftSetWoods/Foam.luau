--!strict
-- White water that the engine's rivers do not make by themselves: the streaks behind a stone that stands in a
-- current, and the rings and the wake round somebody who wades. The drops are in `Spray`.
--
-- All of it lies a finger over the water as see-through sheets with one shader. Along a sheet the first
-- coordinate is metres down the current and the second metres across it.

local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Foam = {}

local SHADER = "TuftWoodsFoam"
local SOURCE = [[
#pragma parameter float clock = 0 // seconds
#pragma parameter float pace = 1 // metres a second that the streaks run
#pragma parameter float cover = 1 // how much foam there is, 0 to 1
// How wide the large and the small bubbles are, in metres.
const float LARGE = 0.13, SMALL = 0.045;
float Dot(vec2 p) {
	vec3 q = fract(vec3(p.x, p.y, p.x) * 0.1031);
	q += dot(q, vec3(q.y, q.z, q.x) + 33.33);
	return fract((q.x + q.y) * q.z);
}
float Grain(vec2 p) {
	vec2 cell = floor(p), at = fract(p);
	at = at * at * (3.0 - 2.0 * at);
	return mix(mix(Dot(cell), Dot(cell + vec2(1, 0)), at.x), mix(Dot(cell + vec2(0, 1)), Dot(cell + vec2(1, 1)), at.x), at.y);
}
// How far a place is from the strings between bubbles one wide: 0 on a string, about 1 in the middle of a hole.
float Hole(vec2 p, float salt) {
	vec2 cell = floor(p), part = p - cell;
	float near = 8.0, next = 8.0;
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) {
			vec2 beside = vec2(x, y);
			float turn = 6.283 * Dot(cell + beside + salt) + clock * 0.7;
			float away = length(beside + 0.5 + 0.38 * vec2(sin(turn), cos(turn * 0.83 + salt)) - part);
			next = min(next, max(near, away));
			near = min(near, away);
		}
	return next - near;
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	// What runs draws the bubbles out along the current.
	float long_ = 1.0 + 1.8 * clamp(pace, 0.0, 1.0);
	vec2 at = vec2((i.MeshUV.x - clock * pace) / long_, i.MeshUV.y);
	float there = clamp(i.Attributes[0].x * cover, 0.0, 1.0);
	float broad = Grain(at * vec2(3.1, 5.3) + 7.0), uneven = Grain(at * 14.0 + 3.0);
	// It is torn into shreds that are fewer and thinner the less foam there is.
	float much = there * smoothstep(0.72 - 0.6 * there, 1.0 - 0.45 * there, broad * 0.65 + uneven * 0.35);
	if (much < 0.01) discard;
	vec2 bent = at + 0.05 * (vec2(Grain(at * 9.0 + 5.0), Grain(at * 9.0 + 31.0)) - 0.5);
	float pixel = max(length(dFdx(at)), length(dFdy(at)));
	// Strings round large holes everywhere, and round small ones where there is much foam.
	float softly = 0.06 + pixel / LARGE, softer = 0.1 + 2.0 * pixel / SMALL;
	float wide = much * 0.6 * (0.3 + 1.2 * uneven), thin = max(much - 0.25, 0.0) * 0.9;
	float net = 1.0 - smoothstep(wide * 0.35 - softly, wide + softly, Hole(bent / LARGE, 0.0));
	net = max(net * smoothstep(0.02, 0.35, much), (1.0 - smoothstep(thin * 0.3 - softer, thin + softer, Hole(bent / SMALL + 7.0, 13.0))) * smoothstep(0.25, 0.85, much));
	// Too far off for strings it is as white as it is on the whole.
	net = mix(net, much * 0.55, smoothstep(0.15, 0.5, pixel / LARGE));
	o.Albedo = vec3(0.6, 0.63, 0.62);
	o.Normal = vec3(0.0, 1.0, 0.0);
	// Bubbles throw no image of the sun back.
	o.Roughness = 0.9;
	o.Specular = 0.1;
	o.Alpha = clamp(net * 0.54 + much * 0.12, 0.0, 0.62);
}
]]

local material: Material? = nil
local function Sheet(name: string, shape: Shapes.Shape, at: CFrame, parent: Instance?): MeshPart
	local wear = material
	if wear == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = SHADER
		shader.Source = SOURCE
		shader.Parent = game:GetService("ReplicatedStorage")
		wear = Instance.new("Material")
		wear.Name = SHADER
		wear.Shader = SHADER
		wear.Parent = game:GetService("ReplicatedStorage")
		material = wear
	end
	local part = Shapes.Part(name, shape, wear :: Material, at, parent)
	-- With any transparency the sheet blends with the water under it.
	part.Transparency = 0.02
	part.CastShadow = false
	return part
end

export type Stone = {
	-- Where it stands, on the water, and how wide it is across the current.
	At: Vector3,
	Width: number,
	-- The way the water runs there, how far the white water reaches and how much there is, 0 to 1.
	Way: Vector3,
	Reach: number,
	Strength: number,
}

local ALONG, ACROSS = 14, 8

-- One sheet with the white water behind every stone.
function Foam.Behind(name: string, stones: { Stone }, frame: CFrame, parent: Instance?): MeshPart
	local b = Shapes.New(#stones * (ALONG + 1) * (ACROSS + 1))
	for index, stone in stones do
		local way = stone.Way.Unit
		local side = Vector3.new(-way.Z, 0, way.X)
		local first = b.Count
		for row = 0, ALONG do
			local t = row / ALONG
			local reach = (t ^ 1.3) * stone.Reach - stone.Width * 0.18
			local half = stone.Width * (0.52 + 0.55 * t)
			for column = 0, ACROSS do
				local s = column / ACROSS * 2 - 1
				local wander = 0.12 * stone.Width * math.sin(t * 7 + index * 2.1) * t
				local place = stone.At + way * reach + side * (s * half + wander)
				Shapes.Point(b, place, Vector3.yAxis, reach + index * 3.7, s * half + index * 1.9)
				-- White all across close behind the stone, then two arms that open and thin out.
				local arms = math.exp(-((math.abs(s) - 0.62) / 0.24) ^ 2)
				local close = math.exp(-t * 6)
				local rim = 1 - math.abs(s) ^ 6
				local start = math.min(t * 9, 1)
				Shapes.Row(b, 0, stone.Strength * rim * start * math.max(close, arms * (1 - t) ^ 0.8 * 0.95, 0.35 * (1 - t) ^ 2) * (1 - t ^ 4), 0, 0, 0)
			end
		end
		for row = 0, ALONG - 1 do
			for column = 0, ACROSS - 1 do
				local a = first + row * (ACROSS + 1) + column
				local c = a + ACROSS + 1
				Shapes.Triangle(b, a, a + 1, c)
				Shapes.Triangle(b, a + 1, c + 1, c)
			end
		end
	end
	return Sheet(name, Shapes.Finish(b, name), frame, parent)
end

local SIDES = 40
-- A flat ring whose foam is thickest at one metre from its middle.
local function RingShape(): Shapes.Shape
	local b = Shapes.New((SIDES + 1) * 4)
	for step = 0, SIDES do
		local angle = step / SIDES * 2 * math.pi
		local out = Vector3.new(math.cos(angle), 0, math.sin(angle))
		for ring = 0, 3 do
			local away = ({ 0.72, 0.95, 1.02, 1.12 })[ring + 1]
			Shapes.Point(b, out * away, Vector3.yAxis, away * 0.7, step / SIDES * 3)
			Shapes.Row(b, 0, ({ 0, 0.62, 0.8, 0 })[ring + 1], 0, 0, 0)
		end
	end
	for step = 0, SIDES - 1 do
		for ring = 0, 2 do
			local a = step * 4 + ring
			Shapes.Triangle(b, a, a + 4, a + 1)
			Shapes.Triangle(b, a + 1, a + 4, a + 5)
		end
	end
	return Shapes.Finish(b, "WadeRing")
end

export type Wade = { Step: (seconds: number) -> () }

local RINGS = 7
local EVERY, LASTS = 0.43, 1.5

-- What the water does round somebody who wades. `where` says where on the water they are at a moment.
function Foam.Wade(where: (seconds: number) -> CFrame, frame: CFrame, parent: Instance): Wade
	local ring = RingShape()
	local rings: { MeshPart } = {}
	for index = 1, RINGS do
		rings[index] = Sheet(`Ring {index}`, ring, frame, parent)
	end
	local wake = Foam.Behind("Wake", {
		{ At = Vector3.new(0, 0, 0), Width = 0.62, Way = Vector3.zAxis, Reach = 1.9, Strength = 0.95 },
	}, frame, parent)
	-- The sheet is moved by its middle, and the wader stands at its zero.
	local offset = frame:ToObjectSpace(wake.CFrame)
	-- All of it jumps back to the bank when the shot begins.
	for _, part in { wake, table.unpack(rings) } :: { BasePart } do
		part:SetAttribute("OnCut", true)
	end

	-- Metres a second at a moment, as a share of a wader's usual pace: who stands makes little foam.
	-- Before the shot begins it is what it is at its beginning.
	local function pace(seconds: number): number
		local at = math.max(seconds, 0.05)
		return math.clamp((where(at + 0.05).Position - where(at - 0.05).Position).Magnitude / 0.1 / 1.2, 0, 1)
	end

	local function step(seconds: number)
		local now = frame * where(seconds)
		local moving = pace(seconds)
		wake:SetMaterialParameter("cover", moving)
		wake.CFrame = now * offset
		wake:SetMaterialParameter("clock", seconds)
		for index, part in rings do
			-- Every step makes a ring that stays where it was made and opens.
			local age = (seconds + index / RINGS * EVERY * RINGS) % (EVERY * RINGS)
			local open = math.clamp(age / LASTS, 0, 1)
			local size = 0.3 + 0.75 * open ^ 0.8
			local made = where(seconds - age)
			part.Size = Vector3.new(2.24 * size, 0.01, 2.24 * size)
			part.CFrame = frame * CFrame.new(made.Position + Vector3.new(0, 0.002 * index, 0))
			part:SetMaterialParameter("cover", (1 - open) ^ 1.3 * math.min(age * 6, 1) * (0.4 + 0.6 * pace(seconds - age)))
			part:SetMaterialParameter("clock", index * 1.7)
			part:SetMaterialParameter("pace", 0)
		end
	end
	step(0)
	return { Step = step }
end

-- Runs the streaks of a sheet to a moment of the shot.
function Foam.Run(sheet: MeshPart, seconds: number, pace: number)
	sheet:SetMaterialParameter("clock", seconds)
	sheet:SetMaterialParameter("pace", pace)
end

return Foam
