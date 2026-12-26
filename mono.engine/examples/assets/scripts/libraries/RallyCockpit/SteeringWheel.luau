--!strict
-- The steering wheel with its quick release, paddles and buttons: suede on a round rim, a black plate with three
-- spokes and rubbed edges.

local Builder = require(script.Parent.Builder)
local Letters = require(script.Parent.Letters)
local Shaders = require(script.Parent.Shaders)
local Slots = require(script.Parent.Slots)

local K = Shaders.Materials
local SteeringWheel = {}

-- How far the plate reaches at this angle: a round middle with an arm to each side and one down.
local function Reach(angle: number): number
	local reach = 0.050
	for _, spoke in { { math.rad(8), 0.030 }, { math.rad(172), 0.030 }, { math.rad(-90), 0.034 } } do
		local off = (angle - spoke[1] + math.pi) % (2 * math.pi) - math.pi
		if math.abs(off) < 1.2 then
			-- The arm is as wide as `spoke[2]`, and flares into the middle.
			local side = spoke[2] / 2 / math.max(math.abs(math.sin(off)), 1e-3)
			local arm = math.min(side * (1 + 0.35 * math.exp(-((side - 0.05) / 0.02) ^ 2)), 0.156)
			local soft = 0.016
			local gap = math.max(soft - math.abs(arm - reach), 0)
			reach = math.max(arm, reach) + gap * gap / (4 * soft)
		end
	end
	return math.min(reach, 0.156)
end

-- The outline of a shift paddle: a rectangle with well rounded corners.
local function Paddle(angle: number): number
	return ((math.abs(math.cos(angle)) / 0.040) ^ 5 + (math.abs(math.sin(angle)) / 0.025) ^ 5) ^ (-1 / 5)
end

type Outline = (angle: number) -> number

-- A flat plate from `hole` to its outline, front, back and cut edge. The front rolls over into the edge by `round`,
-- measured square to the outline: wide enough to stay more than a pixel, and it catches light softly. `wear` is how
-- bare that edge is.
local function Plate(builder: Builder.Builder, outline: Outline, hole: number, front: number, back: number, round: number, wear: number, steps: number)
	local function Out(angle: number): Vector3
		local a, b = outline(angle - 0.01), outline(angle + 0.01)
		local from = Vector3.new(math.cos(angle - 0.01) * a, math.sin(angle - 0.01) * a, 0)
		local to = Vector3.new(math.cos(angle + 0.01) * b, math.sin(angle + 0.01) * b, 0)
		local along = (to - from).Unit
		return Vector3.new(along.Y, -along.X, 0)
	end
	-- A ring of vertices; `shape` gives the place and the normal at an angle.
	local function Ring(bare: number, shape: (angle: number) -> (Vector3, Vector3)): number
		local first = builder.Count
		for step = 0, steps do
			local at, normal = shape(step / steps * 2 * math.pi)
			builder:Vertex(at, normal, at.X, at.Y, nil, bare)
		end
		return first
	end
	local function Join(a: number, b: number)
		for step = 0, steps - 1 do
			builder:Quad(a + step, b + step, b + step + 1, a + step + 1)
		end
	end
	local function Along(angle: number): Vector3
		return Vector3.new(math.cos(angle), math.sin(angle), 0)
	end
	local function Edge(angle: number): Vector3
		return Along(angle) * outline(angle)
	end
	local up = Vector3.zAxis
	local function Hole(z: number, normal: Vector3?): number
		return Ring(0, function(angle)
			return Along(angle) * hole + up * z, normal or -Along(angle)
		end)
	end

	local last = Hole(front, up)
	local function Next(ring: number)
		Join(last, ring)
		last = ring
	end
	Next(Ring(0, function(angle)
		local ends = Edge(angle) - Out(angle) * round
		return (ends + Along(angle) * hole) * 0.5 + up * front, up
	end))
	for part = 0, 4 do
		local turn = part / 4 * math.pi / 2
		Next(Ring(wear * math.sin(turn), function(angle)
			local out = Out(angle)
			return Edge(angle) - out * (round * (1 - math.sin(turn))) + up * (front - round * (1 - math.cos(turn))), out * math.sin(turn) + up * math.cos(turn)
		end))
	end
	Next(Ring(wear, function(angle)
		return Edge(angle) + up * back, Out(angle)
	end))
	Join(Ring(0, function(angle)
		return Edge(angle) + up * back, -up
	end), Hole(back, -up))
	Join(Hole(back), Hole(front))
end

function SteeringWheel.Build(builder: Builder.Builder)
	builder.Place = Slots.WheelFrame
	builder.Joint = Slots.Wheel
	builder.Open, builder.Wear = 1, 0

	-- It starts at the top, where the yellow mark is.
	builder.Material = K.Rim
	local ring: Builder.Path = {}
	for step = 0, 120 do
		local angle = step / 120 * 2 * math.pi
		table.insert(ring, Vector3.new(math.sin(angle), math.cos(angle), 0) * Slots.RimRadius)
	end
	-- The path is closed, so the frame that comes round has to meet the first.
	builder:Tube(ring, Slots.RimGirth, 20, { Side = Vector3.zAxis })

	builder.Material = K.Plate
	builder.Free = 1
	Plate(builder, Reach, 0.024, -0.004, -0.010, 0.0036, 0.9, 240)
	builder.Free = 0
	local turned = CFrame.Angles(math.rad(90), 0, 0) -- a turned shape's Y becomes the wheel's Z
	builder.Material = K.Metal
	for bolt = 0, 5 do
		local angle = bolt / 6 * 2 * math.pi + math.rad(30)
		local at = CFrame.new(math.cos(angle) * 0.036, math.sin(angle) * 0.036, -0.004) * turned
		builder:Turn(at, { Vector2.new(0.0044, 0), Vector2.new(0.0042, 0.0026), Vector2.new(0.0032, 0.0036), Vector2.new(0.0019, 0.0036), Vector2.new(0.0019, 0.0036), Vector2.new(0.0016, 0.0021), Vector2.new(0.0001, 0.0021) }, 12)
	end
	-- The hub behind: black ring, brass quick release, the column.
	builder.Material = K.Rubber
	builder:Turn(CFrame.new(0, 0, -0.012) * turned, { Vector2.new(0.026, 0), Vector2.new(0.024, 0.006), Vector2.new(0.020, 0.007), Vector2.new(0.018, 0.003), Vector2.new(0.0001, 0.002) }, 28)
	builder.Material = K.Plate
	builder:Turn(CFrame.new(0, 0, -0.034) * turned, { Vector2.new(0.044, 0), Vector2.new(0.045, 0.002), Vector2.new(0.045, 0.020), Vector2.new(0.044, 0.024), Vector2.new(0.03, 0.024) }, 32)
	builder.Material = K.Brass
	builder:Turn(CFrame.new(0, 0, -0.074) * turned, {
		Vector2.new(0.030, 0), Vector2.new(0.036, 0.001), Vector2.new(0.036, 0.001), Vector2.new(0.036, 0.013), Vector2.new(0.034, 0.015), Vector2.new(0.034, 0.015),
		Vector2.new(0.030, 0.017), Vector2.new(0.030, 0.021), Vector2.new(0.034, 0.023), Vector2.new(0.037, 0.024), Vector2.new(0.037, 0.037), Vector2.new(0.034, 0.040),
	}, 32)

	-- Buttons in the two side arms, with collars.
	for _, button in { { -0.112, -0.006, 0 }, { 0.112, 0.010, 1 }, { -0.088, 0.020, 2 }, { 0.090, -0.020, 2 } } do
		local at = CFrame.new(button[1], button[2], -0.004) * turned
		builder.Material = K.Metal
		builder:Turn(at, { Vector2.new(0.0078, 0), Vector2.new(0.0074, 0.0026), Vector2.new(0.0062, 0.0034) }, 18)
		builder.Material = K.Button
		builder.Free = button[3]
		builder:Turn(at, { Vector2.new(0.0058, 0.001), Vector2.new(0.0056, 0.0064), Vector2.new(0.0046, 0.0078), Vector2.new(0.0001, 0.0082) }, 18)
		builder.Free = 0
	end

	-- Shift paddles: plates that stand out behind the arms.
	builder.Material = K.Plate
	for _, side in { -1, 1 } do
		builder.Place = Slots.WheelFrame * CFrame.new(side * 0.086, 0.030, -0.034) * CFrame.Angles(0, side * math.rad(-10), side * math.rad(12))
		Plate(builder, Paddle, 0.0001, 0, -0.0050, 0.0024, 0, 72)
		builder.Place = Slots.WheelFrame
		builder:Box(CFrame.new(side * 0.044, 0.014, -0.031), Vector3.new(0.022, 0.016, 0.010), 0.002, 1)
	end
	builder.Material = K.Print
	builder.Free = 0.55
	Letters.Write(builder, "KESTREL", CFrame.new(0.0, -0.081, -0.0018) * CFrame.Angles(0, 0, math.rad(90)), 0.0098)
	Letters.Write(builder, "R4", CFrame.new(-0.066, 0.009, -0.0018) * CFrame.Angles(0, 0, math.rad(-8)), 0.0115)
	Letters.Write(builder, "RADIO", CFrame.new(0.0765, 0.0108, -0.0018) * CFrame.Angles(0, 0, math.rad(8)), 0.0108)
	builder.Free = 0
	builder.Place = CFrame.identity
	builder.Joint = Slots.Root
end

return SteeringWheel
