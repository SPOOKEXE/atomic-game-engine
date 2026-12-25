--!strict
-- The water that Tuft kicks up as it wades, throws up out of the stream and shakes off its coat: single drops, each on its own arc, all in one mesh
-- whose shader moves them by the shot's clock. Every drop starts where the leg, the hand or the coat is at that moment.

local Acts = require(script.Parent.Acts)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Spray = {}

local Chance = Shapes.Chance

-- The first free row of a point is the speed of its drop, in metres a second, and the second of the shot at which it
-- starts. The second row is the size of the drop and how high over the water it starts.
local SHADER = "TuftWoodsSpray"
local SOURCE = [[
#pragma parameter float clock = 0 // seconds
#pragma parameter vec3 colour = 1, 0.9, 0.74
void Vertex(inout VertexInput v) {
	vec3 speed = v.Attribute[0].xyz;
	float age = clock - v.Attribute[0].w;
	float size = v.Attribute[1].x;
	vec3 way = speed * age - vec3(0.0, 4.9 * age * age, 0.0);
	vec3 now = speed - vec3(0.0, 9.8 * age, 0.0);
	// Before it starts and once it is back in the water a drop is a point.
	float there = age > 0.0 && v.Attribute[1].y + way.y > 0.0 ? smoothstep(0.0, 0.03, age) : 0.0;
	vec3 reach = v.Normal * size;
	vec3 middle = v.Position - reach;
	// Drawn out along its way, as the eye sees what is fast.
	float fast = length(now);
	vec3 along = now / max(fast, 0.001);
	reach += along * dot(v.Normal, along) * fast * 0.008;
	v.Position = middle + (age > 0.0 ? way : vec3(0.0)) + reach * there;
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	// Against the sun a drop is bright at its rim and in one small image of the sun.
	float face = clamp(dot(normalize(i.Normal), i.View), 0.0, 1.0);
	float rim = pow(1.0 - face, 1.5);
	o.Albedo = vec3(0.0);
	o.Specular = 0.0;
	o.Roughness = 0.3;
	o.Emissive = colour * (0.14 + 0.45 * rim + 1.2 * smoothstep(0.9, 1.0, face));
	// The sky and the wood are seen through it.
	o.Alpha = 0.24 + 0.42 * rim;
}
]]

local RINGS, SIDES = 4, 6

local function drop(b: Shapes.Builder, at: Vector3, speed: Vector3, born: number, size: number, over: number)
	local first = b.Count
	for ring = 0, RINGS do
		local up = math.pi * ring / RINGS
		for side = 0, SIDES do
			local round = 2 * math.pi * side / SIDES
			local way = Vector3.new(math.sin(up) * math.cos(round), math.cos(up), math.sin(up) * math.sin(round))
			Shapes.Point(b, at + way * size, way, 0, 0)
			Shapes.Row(b, 0, speed.X, speed.Y, speed.Z, born)
			Shapes.Row(b, 1, size, over, 0, 0)
		end
	end
	for ring = 0, RINGS - 1 do
		for side = 0, SIDES - 1 do
			local a = first + ring * (SIDES + 1) + side
			local c = a + SIDES + 1
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
		end
	end
end

export type Spray = { Step: (seconds: number) -> () }

-- `feet` is where Tuft stands, looking along -Z, `water` how high the water is there, and `start` the second of the shot
-- at which it begins to scoop. `wades` says where Tuft is at a moment, for the `long` seconds of the shot.
function Spray.Build(feet: Vector3, water: number, start: number, wades: (seconds: number) -> Vector3, long: number, frame: CFrame, parent: Instance): Spray
	local scoop = Acts.Scoop
	local b = Shapes.New(990 * (RINGS + 1) * (SIDES + 1))
	local function throw(at: Vector3, speed: Vector3, seconds: number, size: number)
		local place = feet + at
		-- A hand that is still in the water throws nothing yet: the drop leaves at the surface.
		place = Vector3.new(place.X, math.max(place.Y, water + 0.02), place.Z)
		drop(b, place, speed, start + seconds, size, place.Y - water)
	end
	-- Out of the hands, along the way they swing and a little to the left, where the sun is.
	for index = 1, 300 do
		local side = if index % 2 == 0 then "L" else "R"
		local late = Chance(7, index, 1)
		local seconds = scoop.Throws + (scoop.Thrown - scoop.Throws) * late
		local at = Acts.Hand("WoodsScoop", seconds, side)
		local swing = (Acts.Hand("WoodsScoop", seconds + 0.01, side) - Acts.Hand("WoodsScoop", seconds - 0.01, side)) / 0.02
		local loose = Vector3.new(Chance(7, index, 2) - 0.5, Chance(7, index, 3) - 0.5, Chance(7, index, 4) - 0.5)
		local up = 2.6 + 2.5 * Chance(7, index, 5)
		throw(
			at + loose * 0.1,
			Vector3.new(swing.X * 0.3 + loose.X * 2.2 - 0.45, up, math.clamp(swing.Z * 0.2, -0.9, 0.3) + loose.Z * 1.1),
			seconds,
			0.0022 + 0.0034 * Chance(7, index, 6) ^ 2
		)
	end
	-- Off the edge of the crown, which is thrown up all round.
	for index = 1, 180 do
		local angle = Chance(15, index, 1) * 2 * math.pi
		local out = Vector3.new(math.cos(angle), 0, math.sin(angle))
		throw(
			out * (0.33 + 0.08 * Chance(15, index, 2)),
			out * (0.5 + 1.1 * Chance(15, index, 3)) + Vector3.yAxis * (1.3 + 1.7 * Chance(15, index, 4)),
			scoop.Throws + 0.12 * Chance(15, index, 5),
			0.0022 + 0.0034 * Chance(15, index, 6) ^ 2
		)
	end
	-- Off the coat, to all sides, first one way round and then the other as the body turns.
	for index = 1, 170 do
		local seconds = scoop.Shakes + (scoop.Shaken - scoop.Shakes) * (index - Chance(9, index, 1)) / 170
		local angle = Chance(9, index, 2) * 2 * math.pi
		local out = Vector3.new(math.cos(angle), 0, math.sin(angle))
		local round = Vector3.new(-out.Z, 0, out.X) * math.sin((seconds - scoop.Shakes) * scoop.Rate)
		local tall = Chance(9, index, 3)
		throw(
			out * (0.27 - 0.06 * tall) + Vector3.yAxis * (0.4 + 0.42 * tall),
			out * (0.8 + 1.2 * Chance(9, index, 4)) + round * 1.5 + Vector3.yAxis * (0.4 + 2 * Chance(9, index, 5)),
			seconds,
			0.0016 + 0.002 * Chance(9, index, 6) ^ 2
		)
	end
	-- Round the legs as they step about.
	for index = 1, 80 do
		local late = Chance(13, index, 1)
		local angle = math.rad(scoop.Turn) * late + (Chance(13, index, 2) - 0.5) * 2
		local out = Vector3.new(-math.sin(angle), 0, -math.cos(angle)) * (if index % 2 == 0 then 1 else -1)
		throw(
			out * 0.24,
			out * (0.4 + 0.9 * Chance(13, index, 3)) + Vector3.yAxis * (0.7 + 1.5 * Chance(13, index, 4)),
			scoop.Turns + (scoop.Turned - scoop.Turns) * late,
			0.002 + 0.0028 * Chance(13, index, 5) ^ 2
		)
	end
	-- Up from the legs, while they move. The first are in the air already when the shot begins.
	for index = 1, 260 do
		local seconds = -0.4 + (long + 0.4) * (index - Chance(11, index, 1)) / 260
		local here = wades(seconds)
		-- Tuft is on its way already before the shot begins, though `wades` knows nothing of it.
		local from = math.max(seconds, 0)
		local pace = (wades(from + 0.1) - wades(from)).Magnitude / 0.1
		if pace > 0.35 then
			local side = if index % 2 == 0 then 1 else -1
			local at = Vector3.new(here.X + side * (0.08 + 0.16 * Chance(11, index, 2)), water + 0.01, here.Z + 0.4 * (Chance(11, index, 3) - 0.5))
			local up = (0.7 + 1.3 * Chance(11, index, 4)) * math.min(pace, 1)
			-- They fall within half a metre, well before the lens.
			local speed = Vector3.new(side * (0.2 + 0.7 * Chance(11, index, 5)), up, 0.9 * (Chance(11, index, 6) - 0.7))
			drop(b, at, speed, seconds, 0.002 + 0.003 * Chance(11, index, 7) ^ 2, 0.01)
		end
	end
	-- Two still points hold the room that the drops need, or the mesh is left out while they can be seen.
	for _, corner in { wades(long) + Vector3.new(-1.6, 0.1, -1.6), wades(0) + Vector3.new(1.6, 2.4, 1.6) } do
		drop(b, corner, Vector3.zero, 1e6, 0.001, 0)
	end
	local shader = Instance.new("ShaderScript")
	shader.Name = SHADER
	shader.Source = SOURCE
	shader.Parent = game:GetService("ReplicatedStorage")
	local material = Instance.new("Material")
	material.Name = SHADER
	material.Shader = SHADER
	material.Parent = game:GetService("ReplicatedStorage")
	local part = Shapes.Part("Spray", Shapes.Finish(b, "Spray"), material, frame, parent)
	part.CastShadow = false
	-- The engine knows no motion for points that a shader moves, and evens a solid thing out over many pictures: drops
	-- this fast would vanish. What is translucent it leaves as it is in each picture.
	part.Transparency = 0.02
	return {
		Step = function(seconds: number)
			part:SetMaterialParameter("clock", seconds)
		end,
	}
end

return Spray
