--!strict
-- Shot 9: the cryo bay. Two rows of tilted pods, iced over, with a warm door at the end.
--
-- The room is 40 m along X from the avionics wall and runs along -Z. A pod's own space has its
-- foot in the middle of the floor line under its front, +Z out of its glass and Y up, before it
-- leans back.
local Frost = require(script.Parent.Frost)
local lamp = require(script.Parent.Lamp)
local Kit = require(script.Parent.Parent.DerelictKit)
local Mesh = require(script.Parent.Parent.DerelictKit.Mesh)

type Batch = Kit.Batch
local v = Vector3.new
local rad = math.rad

local Cryo = {}

-- The middle of the aisle, in set space.
local X = 40
Cryo.X = X
local FIRST, LAST = 3.2, -8.8
Cryo.Door = Vector3.new(X, 1.2, LAST)
local HALF, CEILING = 2.75, 2.95
-- Where the front of a pod's foot stands from the middle of the aisle, and how it stands there.
local FOOT, LEAN, YAW = 1.28, 17, 20
local APART, PODS = 1.42, 6
local FIRST_POD = 0.9
-- The pod: its box, and the opening in its front.
local WIDE, TALL, DEEP = 1.06, 2.14, 0.62
local OPEN_WIDE, OPEN_TALL, OPEN_MIDDLE, CORNER = 0.76, 1.7, 1.17, 0.2
-- On the left, second from the camera, stands the empty one.
local EMPTY = 2

local DOOR_WIDE, DOOR_TALL = 1.42, 2.12

-- The frame of pod `index`, 1 the nearest, on a side: -1 left, 1 right.
function Cryo.Pod(side: number, index: number): CFrame
	local z = FIRST_POD - (index - 1) * APART + (if side > 0 then 0.35 else 0)
	return CFrame.new(X + side * FOOT, 0, z) * CFrame.Angles(0, -side * (math.pi / 2 - rad(YAW)), 0) * CFrame.Angles(-rad(LEAN), 0, 0)
end

-- Copies of parts already placed share their meshes, so a row of pods is drawn as one.
local function again(parts: { [string]: MeshPart }, from: CFrame, parent: Instance, to: CFrame): { [string]: MeshPart }
	local copies: { [string]: MeshPart } = {}
	for surface, part in parts do
		local copy = Instance.new("MeshPart")
		copy.Name = part.Name
		copy.Anchored = true
		copy.CanCollide = false
		copy.CanQuery = false
		copy.CanTouch = false
		copy.CastShadow = part.CastShadow
		copy.MeshId = part.MeshId
		copy.Size = part.Size
		copy.Color = part.Color
		copy.Transparency = part.Transparency
		copy.EmissiveStrength = part.EmissiveStrength
		copy.EmissiveTint = part.EmissiveTint
		copy.MaterialInstance = part.MaterialInstance
		copy.CFrame = to * from:ToObjectSpace(part.CFrame)
		copy.Parent = parent
		copies[surface] = copy
	end
	return copies
end

-- The quilted bed in a pod, as one bent sheet: fat rolls round the rim, small diamonds in the
-- middle and a pillow at the head.
local function padding(batch: Batch)
	local COLUMNS, ROWS = 44, 96
	local bag = Mesh.Bag(batch, "Quilt")
	local w, h = OPEN_WIDE + 0.02, OPEN_TALL + 0.02
	local function high(x: number, y: number): number
		local side = w / 2 - math.abs(x)
		local ends = h / 2 - math.abs(y)
		local rim = math.min(side, ends)
		local along = if side < ends then y else x
		local roll = 0.13
		if rim < roll then
			local across = (rim / roll) * 2 - 1
			local part = math.abs(math.sin(along * math.pi / 0.17))
			return 0.025 + 0.085 * math.sqrt(math.max(1 - across * across, 0)) * (0.55 + 0.45 * part ^ 0.35)
		end
		local a, b = math.abs(math.sin((x + y) * math.pi / 0.13)), math.abs(math.sin((x - y) * math.pi / 0.13))
		local quilt = 0.028 * (a * b) ^ 0.4 + 0.006 * math.noise(x * 9, y * 9, 3.3)
		local px, py = x / 0.23, (y - h / 2 + 0.3) / 0.13
		local pillow = 0.1 * math.max(1 - px ^ 4 - py ^ 4, 0) ^ 0.5
		return math.max(quilt, pillow)
	end
	local first = bag.VertexCount
	local floor = -0.3
	for row = 0, ROWS do
		for column = 0, COLUMNS do
			local x, y = (column / COLUMNS - 0.5) * w, (row / ROWS - 0.5) * h
			local here = high(x, y)
			local e = 0.006
			local normal = v(high(x - e, y) - high(x + e, y), high(x, y - e) - high(x, y + e), 2 * e).Unit
			local at = batch.Frame:PointToWorldSpace(v(x, OPEN_MIDDLE + y, floor + here))
			-- Seams lie deep and stay dark.
			Mesh.Vertex(bag, at, batch.Frame:VectorToWorldSpace(normal), x, y, batch.Seed, 0, math.clamp(1 - here / 0.03, 0, 1))
		end
	end
	for row = 0, ROWS - 1 do
		for column = 0, COLUMNS - 1 do
			local a = first + row * (COLUMNS + 1) + column
			local d = a + COLUMNS + 1
			Mesh.Quad(bag, a, a + 1, d + 1, d)
		end
	end
end

-- Body, frame, foot and console of a pod, round its own origin.
local function body(batch: Batch)
	local Shape = Kit.Shape
	Kit.Piece(batch)
	-- Behind the opening the shell is a tub, so the bed lies in the pod and not on it.
	local side = (WIDE - OPEN_WIDE) / 2
	for hand = -1, 1, 2 do
		Shape.Box(batch, "White", CFrame.new(hand * (WIDE - side) / 2, TALL / 2 + 0.1, -DEEP / 2), v(side, TALL, DEEP), 0.03)
	end
	local top = TALL + 0.1 - (OPEN_MIDDLE + OPEN_TALL / 2)
	Shape.Box(batch, "White", CFrame.new(0, TALL + 0.1 - top / 2, -DEEP / 2), v(OPEN_WIDE + 0.02, top, DEEP - 0.01), 0.025)
	local low = OPEN_MIDDLE - OPEN_TALL / 2 - 0.1
	Shape.Box(batch, "White", CFrame.new(0, 0.1 + low / 2, -DEEP / 2), v(OPEN_WIDE + 0.02, low, DEEP - 0.01), 0.025)
	Shape.Box(batch, "Black", CFrame.new(0, OPEN_MIDDLE, -0.45), v(OPEN_WIDE + 0.1, OPEN_TALL + 0.1, 0.24), 0.02)
	-- Corners between the round opening and the square tub.
	Shape.Doorway(batch, CFrame.new(0, OPEN_MIDDLE, 0.005), OPEN_WIDE, OPEN_TALL, { Corner = CORNER, Frame = 0.075, Depth = 0.07, Surface = "Aluminium", Bolts = 0.21 })
	Shape.Doorway(batch, CFrame.new(0, OPEN_MIDDLE, -0.12), OPEN_WIDE + 0.03, OPEN_TALL + 0.03, { Corner = CORNER, Frame = 0.1, Depth = 0.2, Surface = "Black", Bolts = 0 })
	padding(batch)
	-- Two leads with plugs lie on the bed, as they were left or as they still go to someone.
	for hand = -1, 1, 2 do
		Kit.Piece(batch)
		local x = hand * 0.13
		Shape.Pipe(batch, "Rubber", {
			v(x, OPEN_MIDDLE + 0.5, -0.25), v(x + hand * 0.05, OPEN_MIDDLE + 0.3, -0.235), v(x - hand * 0.05, OPEN_MIDDLE + 0.05, -0.235),
			v(x + hand * 0.07, OPEN_MIDDLE - 0.18, -0.235), v(x + hand * 0.02, OPEN_MIDDLE - 0.36, -0.23),
		}, 0.0085, { Bend = 0.06, Sides = 8 })
		Shape.Cylinder(batch, "Metal", CFrame.new(x + hand * 0.012, OPEN_MIDDLE - 0.4, -0.23) * CFrame.Angles(0, 0, -hand * 0.16), 0.016, 0.07)
		Shape.Cylinder(batch, "Metal", CFrame.new(x, OPEN_MIDDLE + 0.52, -0.25), 0.02, 0.05)
	end

	-- Seams and small plates on the shell's face.
	local face = Shape.FlatPatch(CFrame.new(0, TALL / 2 + 0.1, 0), WIDE, TALL)
	local strip = Kit.Greeble.Part(face, WIDE - 0.13, 0.12, WIDE - 0.012, TALL - 0.06)
	for index, tall in { 0.34, 0.2, 0.5, 0.16, 0.42 } do
		local from = ({ 0, 0.36, 0.58, 1.1, 1.28 })[index]
		Kit.Piece(batch)
		Shape.Plate(batch, if index == 2 then "Metal" else "White", strip, 0.006, from, strip.Width - 0.004, from + tall, 0.008)
		Shape.Screw(batch, "Metal", strip.At(0.022, from + 0.02, 0.008), 0.006)
		Shape.Screw(batch, "Metal", strip.At(strip.Width - 0.022, from + tall - 0.02, 0.008), 0.006)
	end
	-- The pod's own small readout, at eye height on its frame.
	Shape.Plate(batch, "Black", strip, 0.012, 1.34, strip.Width - 0.012, 1.56, 0.02, 0.006)
	local readout = Kit.Greeble.Part(strip, 0.012, 1.34, strip.Width - 0.012, 1.56, 0.0205)
	local across = readout.Width / 2
	Kit.Mark.Text(batch, readout, across, 0.18, "CRYO", { Height = 0.014, Ink = "LampGreen" })
	Kit.Mark.Text(batch, readout, across, 0.142, "02.8", { Height = 0.024, Ink = "LampGreen", Weight = 0.17 })
	for bar = 0, 5 do
		Kit.Mark.Band(batch, "LampGreen", readout, 0.013 + bar * 0.012, 0.075, 0.02 + bar * 0.012, 0.09 + 0.018 * math.abs(math.sin(bar * 2.1)))
	end
	Kit.Mark.Band(batch, "LampGreen", readout, 0.013, 0.045, 0.06, 0.049)
	Kit.Greeble.Vent(batch, "Black", Kit.Greeble.Part(strip, 0.02, 1.13, strip.Width - 0.02, 1.23), 0.012)

	-- Foot: a wider block with a cold light under its lip.
	Shape.Box(batch, "White", CFrame.new(0, 0.12, -0.16) * CFrame.Angles(rad(LEAN), 0, 0), v(WIDE + 0.06, 0.3, 0.72), 0.05)
	local toe = Shape.FlatPatch(CFrame.new(0, 0.13, 0.2) * CFrame.Angles(rad(LEAN), 0, 0), WIDE, 0.24)
	Shape.Plate(batch, "Black", toe, 0.1, 0.05, WIDE - 0.1, 0.19, 0.012)
	Kit.Greeble.Lamp(batch, "LampCold", toe, 0.3, 0.075, WIDE - 0.3, 0.125, 0.02)
	for dot = 0, 2 do
		Kit.Greeble.Lamp(batch, "LampAmber", toe, 0.13 + dot * 0.045, 0.085, 0.16 + dot * 0.045, 0.108, 0.018)
	end
	-- A head piece with its strip of light.
	Shape.Box(batch, "Metal", CFrame.new(0, TALL + 0.13, -0.18), v(WIDE * 0.7, 0.09, 0.34), 0.02)
	local brow = Shape.FlatPatch(CFrame.new(0, TALL + 0.125, 0), WIDE * 0.7, 0.08)
	Kit.Greeble.Lamp(batch, "LampCold", brow, 0.16, 0.022, WIDE * 0.7 - 0.16, 0.056, 0.016)
	-- Hoses out of the head into the ceiling.
	for hose = -1, 1 do
		Kit.Piece(batch)
		local x = hose * 0.17
		Shape.Pipe(batch, if hose == 0 then "Aluminium" else "Rubber", { v(x, TALL + 0.05, -0.36), v(x, TALL + 0.42, -0.4), v(x * 1.6, TALL + 0.6, -0.05), v(x * 1.6, TALL + 1.1, 0.12) }, if hose == 0 then 0.045 else 0.028, { Bend = 0.14, Flanges = 0.16 })
	end
end

-- Someone who still sleeps, of whom the ice shows only a dark shape: head, shoulders and folded
-- hands under a blanket with a strap.
local function sleeper(batch: Batch)
	local Shape = Kit.Shape
	local bed = CFrame.new(0, OPEN_MIDDLE, -0.17)
	Kit.Piece(batch)
	Shape.Tank(batch, "Rubber", bed * CFrame.new(0, 0.52, 0), 0.105, 0.27)
	Shape.Tank(batch, "Cloth", bed * CFrame.new(0, 0.33, -0.02) * CFrame.Angles(0, 0, math.pi / 2), 0.1, 0.5)
	Shape.Tank(batch, "Cloth", bed * CFrame.new(0, 0.08, -0.02), 0.17, 0.62)
	for hand = -1, 1, 2 do
		Shape.Tank(batch, "Cloth", bed * CFrame.new(hand * 0.215, 0.14, 0) * CFrame.Angles(0, 0, hand * 0.1), 0.055, 0.42)
		Shape.Tank(batch, "Cloth", bed * CFrame.new(hand * 0.12, -0.06, 0.1) * CFrame.Angles(0, 0, hand * 1.15), 0.045, 0.3)
		Shape.Tank(batch, "Cloth", bed * CFrame.new(hand * 0.09, -0.45, -0.02), 0.085, 0.72)
	end
	Shape.Box(batch, "Yellow", bed * CFrame.new(0, 0.2, 0.15), v(0.44, 0.05, 0.012), 0.004)
	Shape.Box(batch, "Black", bed * CFrame.new(0, -0.32, 0.08), v(0.44, 0.05, 0.012), 0.004)
end

-- The console between two pods: a leaning cabinet with a small green display and a tag.
local function console(batch: Batch, number: string)
	local Shape = Kit.Shape
	Kit.Piece(batch)
	Shape.Box(batch, "White", CFrame.new(0, 0.98, -0.25), v(0.3, 1.9, 0.34), 0.03)
	local face = Shape.FlatPatch(CFrame.new(0, 0.98, -0.08), 0.3, 1.9)
	Shape.Plate(batch, "Black", face, 0.055, 0.98, 0.245, 1.38, 0.025, 0.012)
	local glass = Kit.Greeble.Part(face, 0.055, 0.98, 0.245, 1.38, 0.0255)
	Kit.Mark.Text(batch, glass, 0.095, 0.33, number, { Height = 0.02, Ink = "LampGreen" })
	Kit.Mark.Text(batch, glass, 0.095, 0.27, "82.1 K", { Height = 0.034, Ink = "LampGreen", Weight = 0.17 })
	for bar = 0, 11 do
		local h = 0.012 + 0.03 * math.abs(math.sin(bar * 1.9 + #number))
		Kit.Mark.Band(batch, "LampGreen", glass, 0.03 + bar * 0.011, 0.14, 0.036 + bar * 0.011, 0.14 + h)
	end
	Kit.Mark.Band(batch, "LampGreen", glass, 0.03, 0.075, 0.16, 0.079)
	Kit.Mark.Text(batch, glass, 0.075, 0.045, "HOLD", { Height = 0.014, Ink = "LampGreen" })
	Kit.Mark.Band(batch, "LampAmber", glass, 0.13, 0.036, 0.155, 0.052)
	for _, low in { 0.1, 0.62 } do
		Kit.Piece(batch)
		Shape.Plate(batch, "White", face, 0.03, low, 0.27, low + 0.24, 0.012)
		Kit.Greeble.Vent(batch, "Metal", Kit.Greeble.Part(face, 0.07, low + 0.07, 0.23, low + 0.17, 0.012), 0.012)
		for _, corner in { Vector2.new(0.045, 0.015), Vector2.new(0.255, 0.015), Vector2.new(0.045, 0.225), Vector2.new(0.255, 0.225) } do
			Shape.Screw(batch, "Metal", face.At(corner.X, low + corner.Y, 0.012), 0.006)
		end
	end
	Kit.Piece(batch)
	Shape.Plate(batch, "Yellow", face, 0.05, 1.5, 0.25, 1.72, 0.006)
	Kit.Mark.Text(batch, face, 0.15, 1.665, number, { Height = 0.03, Lift = 0.006 })
	Kit.Mark.Warning(batch, "InkBlack", Kit.Greeble.Part(face, 0, 0, 0.3, 1.9, 0.006), 0.15, 1.565, 0.075)
end

local COLD, ICY, AMBER = Color3.fromRGB(150, 205, 255), Color3.fromRGB(72, 178, 255), Color3.fromRGB(255, 124, 38)

local function mist(parent: Instance, at: CFrame, half: Vector3, density: number, noise: number, scale: number, falloff: number, steps: number): Volume
	local cloud = Instance.new("Volume")
	cloud.Name = "Mist"
	cloud.CFrame = at
	cloud.Bounds = half
	cloud.Shape = Enum.VolumeShape.Box
	cloud.Color = Color3.fromRGB(196, 216, 230)
	cloud.Density = density
	cloud.Extinction = 0.6
	cloud.Falloff = falloff
	cloud.NoiseScale = scale
	cloud.NoiseStrength = noise
	cloud.Steps = steps
	cloud.ShadowSteps = 1
	cloud.Seed = 5
	cloud.Parent = parent
	return cloud
end

local floorMist: Volume? = nil
local floorMistAt = CFrame.identity
local base = CFrame.identity
local rimLight: BasePart? = nil
local bounce: PointLight? = nil

function Cryo.Build(parent: Instance, origin: CFrame)
	local Shape = Kit.Shape
	-- Pods.
	local pod = Kit.Batch(1, 11)
	body(pod)
	local nearest = origin * Cryo.Pod(-1, 1)
	local someone = Kit.Batch(0.5, 12)
	sleeper(someone)
	task.wait()
	local rim = Frost.Rim(OPEN_WIDE + 0.06, OPEN_TALL + 0.06, CORNER + 0.03, 0.012)
	local ice = Frost.Grow("RimIce", rim, { Seed = 3, Many = 2300, Long = 0.021, Crust = 0.0085 })
	task.wait()
	local panes = {
		Frost.Pane("Pane", OPEN_WIDE + 0.03, OPEN_TALL + 0.03, CORNER, 0.07, 0.31),
		Frost.Pane("PaneB", OPEN_WIDE + 0.03, OPEN_TALL + 0.03, CORNER, 0.07, 0.77),
	}
	-- The lid of the empty pod stands open, up and out over the aisle.
	local lid = origin * Cryo.Pod(-1, EMPTY) * CFrame.new(0, OPEN_MIDDLE + OPEN_TALL / 2 + 0.06, 0.05) * CFrame.Angles(-rad(72), 0, 0) * CFrame.new(0, -OPEN_TALL / 2 - 0.06, 0.03)
	local frame = Kit.Batch(1, 21)
	Shape.Doorway(frame, CFrame.identity, OPEN_WIDE, OPEN_TALL, { Corner = CORNER, Frame = 0.08, Depth = 0.07, Bolts = 0.2 })
	task.wait()

	-- Room: floor, walls, ceiling with its pipes, and the wall with the door.
	local room = Kit.Batch(1, 31)
	-- The walls stand in the dark behind the pods.
	local shell = Kit.Batch(0.5, 32)
	local ground = Kit.Batch(1, 41)
	local long, middle = FIRST - LAST, (FIRST + LAST) / 2
	for tile = 0, math.ceil(long / 1.2) - 1 do
		for lane = -1, 1 do
			Kit.Piece(ground)
			Shape.Box(ground, "Metal", CFrame.new(X + lane * 1.2, -0.05, FIRST - 0.6 - tile * 1.2), v(1.192, 0.1, 1.192), 0.004)
		end
	end
	for side = -1, 1, 2 do
		local wall = Shape.FlatPatch(CFrame.new(X + side * HALF, CEILING / 2, middle) * CFrame.Angles(0, -side * math.pi / 2, 0), long, CEILING)
		Kit.Greeble.Cover(shell, wall, { Scale = 1.3, Density = 0.4, Height = 0.16, Panels = { "Black", "Metal", "Black" }, Blocks = { "Black", "Metal" }, Pipes = { "Metal", "Rubber" }, LampChance = 0.05 })
		for index = 1, PODS - 1 do
			local a, b = Cryo.Pod(side, index), Cryo.Pod(side, index + 1)
			local at = a:Lerp(b, 0.5) * CFrame.new(0, 0, -0.1)
			room.Frame = at
			console(room, string.format("KR-%d", 200 + index * 7 + (if side > 0 then 50 else 0)))
			room.Frame = CFrame.identity
		end
		-- Yellow lines that part the aisle from the machines.
		local lineX = X + side * 0.98
		Kit.Mark.Band(room, "InkYellow", Shape.FlatPatch(CFrame.new(lineX, 0, middle) * CFrame.Angles(-math.pi / 2, 0, 0), 0.05, long), 0, 0, 0.05, long)
		Shape.Pipe(room, "Metal", { v(X + side * 1.5, 0.05, FIRST), v(X + side * 1.5, 0.05, LAST) }, 0.05, { Flanges = 0.9 })
	end
	Shape.Box(room, "Black", CFrame.new(X, CEILING + 0.05, middle), v(HALF * 2, 0.1, long), 0.01)
	for pipe = 0, 8 do
		Kit.Piece(room)
		local x = X - 1.0 + pipe * 0.25
		local radius = 0.035 + 0.02 * (pipe * 7 % 3)
		Shape.Pipe(room, ({ "Metal", "Copper", "Rubber", "Metal", "Red" })[pipe * 3 % 5 + 1], { v(x, CEILING - 0.12 - 0.05 * (pipe % 2), FIRST), v(x, CEILING - 0.12 - 0.05 * (pipe % 2), LAST) }, radius, { Flanges = 1.7 + pipe % 3 * 0.4 })
	end
	for beam = 0, 4 do
		Kit.Piece(room)
		Shape.Box(room, "Metal", CFrame.new(X, CEILING - 0.12, FIRST - 1.4 - beam * 2.2), v(HALF * 2, 0.24, 0.12), 0.01)
		for side = -1, 1, 2 do
			local under = Shape.FlatPatch(CFrame.new(X + side * 1.15, CEILING - 0.26, FIRST - 2.4 - beam * 2.2) * CFrame.Angles(math.pi / 2, 0, 0), 0.12, 0.9)
			-- Most of them died long ago. The panes and the floor mirror the same pattern.
			Kit.Greeble.Lamp(room, if beam % 3 == (if side < 0 then 0 else 1) then "LampCold" else "LampOff", under, 0, 0, 0.12, 0.9, 0.03)
		end
	end
	-- The end wall leaves room for the door.
	local beside = HALF - DOOR_WIDE / 2 - 0.1
	for side = -1, 1, 2 do
		local wall = Shape.FlatPatch(CFrame.new(X + side * (DOOR_WIDE / 2 + 0.1 + beside / 2), CEILING / 2, LAST), beside, CEILING)
		Kit.Greeble.Cover(room, wall, { Scale = 0.7, Density = 0.35, Height = 0.12, Panels = { "Black", "Metal" }, Blocks = { "Black", "Metal" }, LampChance = 0 })
		Kit.Piece(room)
		Shape.Pipe(room, "Red", { v(X + side * (DOOR_WIDE / 2 + 0.33), 0.55, LAST + 0.02), v(X + side * (DOOR_WIDE / 2 + 0.33), 0.55, LAST + 0.13), v(X + side * (DOOR_WIDE / 2 + 0.33), 1.15, LAST + 0.13), v(X + side * (DOOR_WIDE / 2 + 0.33), 1.15, LAST + 0.02) }, 0.016, { Bend = 0.05 })
		local plate = Shape.FlatPatch(CFrame.new(X + side * (DOOR_WIDE / 2 + 0.33), 1.42, LAST + 0.05), 0.12, 0.16)
		Shape.Plate(room, "Black", plate, 0, 0, 0.12, 0.16, 0.05)
		for row = 0, 1 do
			Kit.Greeble.Lamp(room, "LampGreen", Kit.Greeble.Part(plate, 0, 0, 0.12, 0.16, 0.05), 0.025, 0.03 + row * 0.055, 0.095, 0.07 + row * 0.055, 0.004)
		end
	end
	Shape.Box(room, "Black", CFrame.new(X, (CEILING + DOOR_TALL + 0.1) / 2, LAST - 0.1), v(DOOR_WIDE + 0.2, CEILING - DOOR_TALL - 0.1, 0.2), 0.01)
	Shape.Doorway(room, CFrame.new(X, DOOR_TALL / 2 + 0.03, LAST), DOOR_WIDE, DOOR_TALL, { Corner = 0.24, Frame = 0.17, Depth = 0.24 })
	local over = Shape.FlatPatch(CFrame.new(X, DOOR_TALL + 0.17, LAST + 0.12), 0.36, 0.11)
	Kit.Greeble.Lamp(room, "LampWhite", over, 0, 0, 0.17, 0.11, 0.05)
	Kit.Greeble.Lamp(room, "LampWhite", over, 0.19, 0, 0.36, 0.11, 0.05)

	-- Behind it a lit lock with a second door.
	local lock = CFrame.new(X, 1.2, LAST - 1.7)
	Shape.Corridor(room, lock, 1.6, 2.0, 2.36, { Corner = 0.3, Bay = 0.8 })
	Shape.Box(room, "White", lock * CFrame.new(0, 0, -0.08), v(2.3, 2.6, 0.1), 0.01)
	for hand = -1, 1, 2 do
		local leaf = Shape.FlatPatch(lock * CFrame.new(hand * 0.4, -0.08, -0.03), 0.78, 2.02)
		Kit.Piece(room)
		Shape.Plate(room, "White", leaf, 0, 0, 0.78, 2.02, 0.05, 0.02)
		local on = Kit.Greeble.Part(leaf, 0, 0, 0.78, 2.02, 0.05)
		Shape.Plate(room, "Black", on, 0.14, 1.42, 0.64, 1.62, 0.01)
		Kit.Greeble.Vent(room, "Metal", Kit.Greeble.Part(on, 0.14, 0.3, 0.64, 0.58), 0.014)
		Kit.Mark.Text(room, on, 0.39, 1.36, "KR-209", { Height = 0.05 })
		Shape.Pipe(room, "Metal", { on.At(if hand < 0 then 0.7 else 0.08, 0.85, 0.05).Position, on.At(if hand < 0 then 0.7 else 0.08, 1.15, 0.05).Position }, 0.014)
	end
	local glow = Shape.FlatPatch(lock * CFrame.new(0, 1.1, 0.7) * CFrame.Angles(math.pi / 2, 0, 0), 0.9, 0.12)
	Kit.Greeble.Lamp(room, "LampAmber", glow, 0, 0, 0.9, 0.12, 0.03)
	-- The sliding leaf stands half open.
	local leaf = Shape.FlatPatch(CFrame.new(X + DOOR_WIDE / 2 - 0.2, DOOR_TALL / 2 + 0.03, LAST - 0.14), 0.62, DOOR_TALL)
	Kit.Piece(room)
	Shape.Plate(room, "White", leaf, 0, 0, 0.62, DOOR_TALL, 0.05, 0.025)
	Kit.Mark.Band(room, "InkYellow", Kit.Greeble.Part(leaf, 0, 0, 0.62, DOOR_TALL, 0.05), 0.08, 0.84, 0.58, 1.02)
	Kit.Mark.Stripes(room, "InkBlack", Kit.Greeble.Part(leaf, 0, 0, 0.62, DOOR_TALL, 0.051), 0.08, 0.84, 0.58, 1.02)
	local placed = Kit.PlaceAll({
		{ Batch = pod, Parent = parent, Origin = nearest, Options = { Name = "Pod" } },
		{ Batch = someone, Parent = parent, Origin = nearest, Options = { Name = "Sleeper", Shadow = false } },
		{ Batch = frame, Parent = parent, Origin = lid, Options = { Name = "Lid" } },
		{ Batch = shell, Parent = parent, Origin = origin, Options = { Name = "CryoShell" } },
		{ Batch = room, Parent = parent, Origin = origin, Options = { Name = "Cryo" } },
		{ Batch = ground, Parent = parent, Origin = origin, Options = { Name = "Floor" } },
	})
	Frost.Settle()
	placed[6].Metal.MaterialInstance = Frost.WetFloor()
	-- The kit's lamps are made for bright rooms. In this one the strips would burn holes.
	for _, parts in placed do
		for surface, part in parts do
			if part.EmissiveStrength > 1 then
				part.EmissiveStrength *= if surface == "LampCold" or surface == "LampWhite" then 0.3 else 0.55
			end
		end
	end
	-- A lamp's light goes through a pane as if no ice were there. So what lies behind one is darker
	-- cloth, or the torch would burn a white hole into the pod.
	local quilt = placed[1].Quilt
	local bright = quilt.Color
	quilt.Color = bright:Lerp(Color3.new(), 0.72)
	for _, part in placed[2] do
		part.Color = part.Color:Lerp(Color3.new(), 0.72)
	end
	-- The other pods wear the meshes of the first.
	for side = -1, 1, 2 do
		for index = 1, PODS do
			local at = origin * Cryo.Pod(side, index)
			local empty = side < 0 and index == EMPTY
			if at ~= nearest then
				local copies = again(placed[1], nearest, parent, at)
				if empty then
					copies.Quilt.Color = bright
				end
				if not empty then
					again(placed[2], nearest, parent, at)
				end
			end
			local pane = panes[(index + (if side > 0 then 1 else 0)) % 2 + 1]
			local middle = at * CFrame.new(0, OPEN_MIDDLE, 0.045)
			Frost.Place(ice, parent, middle)
			Frost.Place(pane, parent, if empty then lid else middle)
		end
	end
	Frost.Place(ice, parent, lid * CFrame.new(0, 0, -0.03) * CFrame.Angles(0, math.pi, 0))

	-- Light: cold strips from above, the glow at the pods' feet, and the warm lock.
	local down = CFrame.Angles(-math.pi / 2, 0, 0)
	-- The room is dark: one strip shines into the empty pod, one far on, and the rest is what glows
	-- at the pods' feet.
	lamp(parent, origin * CFrame.lookAt(v(X + 0.1, CEILING - 0.3, -0.1), v(X - 1.55, 0.95, -0.75)), "SpotLight", COLD, 6, 5, { Angle = 62, Shadows = true })
	lamp(parent, origin * CFrame.new(X - 0.7, CEILING - 0.35, -5.6) * down, "SpotLight", COLD, 1.6, 5, { Angle = 100, Shadows = true })
	for step = 0, 2 do
		lamp(parent, origin * CFrame.new(X - 0.9, 0.2, 0.7 - step * 2.7), "PointLight", ICY, 0.55, 1.9)
		lamp(parent, origin * CFrame.new(X + 0.9, 0.2, -0.6 - step * 2.7), "PointLight", ICY, 0.55, 1.9)
	end
	lamp(parent, origin * CFrame.new(X, 1.95, LAST - 0.9), "PointLight", AMBER, 2.6, 5)
	lamp(parent, origin * CFrame.lookAt(v(X, 1.8, LAST - 0.6), v(X, 0.2, LAST + 5)), "SpotLight", AMBER, 11, 11, { Angle = 70, Shadows = true })

	-- Two that go with the walker, or the suit is a black hole in the picture: a narrow cold one from
	-- the ceiling at the left, too short to draw a moving disc on the pods behind, and what the frost
	-- throws back of the torch.
	base = origin
	rimLight = lamp(parent, origin, "SpotLight", COLD, 5.5, 2.3, { Angle = 56 })
	bounce = lamp(parent, origin, "PointLight", Color3.fromRGB(226, 236, 255), 0.5, 1.7):FindFirstChildOfClass("PointLight") :: PointLight
	Cryo.Step(0)

	mist(parent, origin * CFrame.new(X, 1.4, middle), v(HALF, 1.8, long / 2), 0.004, 0.6, 1.1, 0, 24)
	floorMistAt = origin * CFrame.new(X, 0.05, middle)
	floorMist = mist(parent, floorMistAt, v(HALF + 0.6, 0.42, long / 2 + 0.6), 0.055, 0.95, 2.1, 0.9, 24)
	local door = origin:PointToWorldSpace(v(X, DOOR_TALL / 2, LAST))
	Frost.Mirrors(door, DOOR_WIDE / 2, 1.15, origin.Y + CEILING - 0.3, origin.Z + FIRST - 1.9, FIRST - LAST)
end

-- Where the walker's hips are: TorchWalk's own pace, down the aisle.
function Cryo.Walker(seconds: number): Vector3
	return v(X + 0.2, 0.97, -0.6 - 0.54 * seconds)
end

function Cryo.Step(seconds: number)
	local cloud = floorMist
	if cloud ~= nil then
		cloud.CFrame = floorMistAt * CFrame.new(0.1 * math.sin(seconds * 0.3), 0, 0.09 * seconds - 0.3)
	end
	local at = Cryo.Walker(seconds)
	if rimLight ~= nil then
		rimLight.CFrame = base * CFrame.lookAt(at + v(-1.0, 1.4, -0.3), at + v(0, 0.35, 0))
	end
	if bounce ~= nil then
		(bounce.Parent :: BasePart).CFrame = base * CFrame.new(at + v(0.5, 0.3, -0.75))
		-- The torch leaves the pods for the door at the end.
		bounce.Brightness = 0.5 - 0.35 * math.clamp((seconds - 3.6) / 1.2, 0, 1)
	end
end

return Cryo
