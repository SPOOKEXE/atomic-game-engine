--!strict
-- A runner that is only told where to go, and a head that talks.
--
--   runner     a character on a course of points, some run to, some walked to,
--              some reached sideways or backwards. A MotionMatcher picks every
--              clip and moment from a MotionDatabase of the built-in walking,
--              and joins them with inertial transitions. A FootLockController
--              holds planted feet still and fits the stride to the body's real
--              speed. A ponytail of five spring bones swings behind, kept to an
--              angle and out of the back by a capsule
--   head       the same face, eight times the size: a FaceController blends
--              expressions in and out while a line of mouth shapes is said and
--              the eyes blink. Its shapes are morph targets made here
--
-- The body, the face and its targets are built by this script. So is the
-- walking: the engine writes those clips in code, and ships no captured motion.
--
-- Run with `client --script examples/MotionMatching/MotionMatching.luau`. `VIEW` picks
-- the camera: "overview", "face" or "feet".

local VIEW = "overview"

local CharacterService = game:GetService("CharacterService")
local Lighting = game:GetService("Lighting")
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local StarterGui = game:GetService("StarterGui")

-- Before anything here waits for a mesh, because the camera script reads this as
-- the player joins.
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local eye = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if eye then
	local VIEWS = {
		overview = CFrame.lookAt(Vector3.new(3, 7, 13), Vector3.new(3, 2.4, -7)),
		face = CFrame.lookAt(Vector3.new(-5.6, 6.4, 4.5), Vector3.new(-9, 5.6, -7)),
		feet = CFrame.lookAt(Vector3.new(8, 2.2, 5), Vector3.new(8, 1.6, -6)),
	}
	eye:SetAttribute("Name", "MotionCamera")
	eye:SetAttribute("FieldOfView", 55)
	eye:SetAttribute("CFrame", VIEWS[VIEW] or VIEWS.overview)
end

Lighting.ClockTime = 10
Lighting.GeographicLatitude = 40
Lighting.Brightness = 1
Lighting.OutdoorAmbient = Color3.fromRGB(70, 76, 90)
local sky = Instance.new("SkyboxCompute")
sky.Name = "Sky"
sky.ZenithColor = Color3.fromRGB(38, 62, 104)
sky.HorizonColor = Color3.fromRGB(120, 138, 164)
sky.GroundColor = Color3.fromRGB(44, 46, 52)
sky.Parent = Lighting

local FLOOR = Color3.fromRGB(58, 62, 70)
local LINE = Color3.fromRGB(96, 102, 112)
local SKIN = Color3.fromRGB(214, 164, 132)
local LIP = Color3.fromRGB(168, 84, 78)
local HAIR = Color3.fromRGB(62, 40, 30)
local SHIRT = Color3.fromRGB(52, 104, 158)
local TROUSERS = Color3.fromRGB(52, 56, 66)
local SHOE = Color3.fromRGB(214, 214, 208)
local WHITE = Color3.fromRGB(240, 240, 236)
local DARK = Color3.fromRGB(26, 20, 22)

local function Block(name: string, position: Vector3, size: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = position
	part.Color = colour
	part.Parent = workspace
	return part
end

-- A floor with a line every two metres: a foot that slides crosses one.
Block("Floor", Vector3.new(0, -0.5, 0), Vector3.new(80, 1, 60), FLOOR)
for x = -40, 40, 2 do
	Block("Line", Vector3.new(x, 0.005, 0), Vector3.new(0.05, 0.01, 60), LINE).CanCollide = false
end
for z = -30, 30, 2 do
	Block("Line", Vector3.new(0, 0.005, z), Vector3.new(80, 0.01, 0.05), LINE).CanCollide = false
end

-- --- building meshes -----------------------------------------------------------

type Vertex = {
	Position: Vector3,
	Normal: Vector3?,
	Color: Color3?,
	UV: Vector2?,
	Alpha: number?,
	Joints: { number }?,
	Weights: { number }?,
}
type Builder = {
	Vertices: { Vertex },
	Indices: { number },
	-- By target: the vertices it moves, and how far.
	Targets: { [string]: { Vertices: { number }, Moves: { Vector3 } } },
}

local function NewBuilder(): Builder
	return { Vertices = {}, Indices = {}, Targets = {} }
end

local function AddVertex(build: Builder, position: Vector3, normal: Vector3, colour: Color3, joint: number): number
	table.insert(build.Vertices, {
		Position = position,
		Normal = normal,
		Color = colour,
		Joints = { joint, 0, 0, 0 },
		Weights = { 1, 0, 0, 0 },
	})
	return #build.Vertices - 1
end

local function Move(build: Builder, target: string, vertex: number, move: Vector3)
	if move.Magnitude < 1e-5 then
		return
	end
	local held = build.Targets[target]
	if held == nil then
		held = { Vertices = {}, Moves = {} }
		build.Targets[target] = held
	end
	table.insert(held.Vertices, vertex)
	table.insert(held.Moves, move)
end

-- Joins a grid of vertices, `columns` round and closed when `closed`.
local function Join(build: Builder, first: number, rows: number, columns: number, closed: boolean)
	for row = 0, rows - 2 do
		for column = 0, (if closed then columns - 1 else columns - 2) do
			local next = (column + 1) % columns
			local a, b = first + row * columns + column, first + row * columns + next
			local c, d = a + columns, b + columns
			for _, index in { a, b, c, b, d, c } do
				table.insert(build.Indices, index)
			end
		end
	end
end

-- An ellipsoid from its top, polar angle 0, to `reach` radians down it, turned
-- by `tilt`. Returns the first vertex; rows of `columns` follow.
local function Ellipsoid(
	build: Builder,
	centre: Vector3,
	radii: Vector3,
	colour: Color3,
	joint: number,
	rows: number,
	columns: number,
	reach: number?,
	tilt: CFrame?
): number
	local first = #build.Vertices
	for row = 0, rows - 1 do
		local polar = row / (rows - 1) * (reach or math.pi)
		for column = 0, columns - 1 do
			local around = column / columns * math.pi * 2
			local out = Vector3.new(math.sin(polar) * math.cos(around), math.cos(polar), math.sin(polar) * math.sin(around))
			if tilt then
				out = tilt:VectorToWorldSpace(out)
			end
			AddVertex(build, centre + out * radii, (out / radii).Unit, colour, joint)
		end
	end
	Join(build, first, rows, columns, true)
	return first
end

-- A rounded limb from `a` to `b`.
local function Limb(build: Builder, a: Vector3, b: Vector3, ra: number, rb: number, colour: Color3, joint: number)
	local SIDES, CAP = 14, 4
	local axis = (b - a).Unit
	local side = axis:Cross(if math.abs(axis.X) > 0.9 then Vector3.yAxis else Vector3.xAxis).Unit
	local other = axis:Cross(side)
	local rings: { { Centre: Vector3, Radius: number, Lean: number } } = {}
	for step = 0, CAP do
		local angle = step / CAP * math.pi / 2
		table.insert(rings, { Centre = a - axis * ra * math.cos(angle), Radius = ra * math.sin(angle), Lean = -math.cos(angle) })
	end
	for step = 0, CAP do
		local angle = step / CAP * math.pi / 2
		table.insert(rings, { Centre = b + axis * rb * math.sin(angle), Radius = rb * math.cos(angle), Lean = math.sin(angle) })
	end
	local first = #build.Vertices
	for _, ring in rings do
		for column = 0, SIDES - 1 do
			local around = column / SIDES * math.pi * 2
			local out = side * math.cos(around) + other * math.sin(around)
			local flat = math.sqrt(math.max(1 - ring.Lean * ring.Lean, 0))
			AddVertex(build, ring.Centre + out * ring.Radius, (out * flat + axis * ring.Lean).Unit, colour, joint)
		end
	end
	Join(build, first, #rings, SIDES, true)
end

-- --- the face ------------------------------------------------------------------

-- The skull's size and where things sit on it, facing -Z, about its centre.
local SKULL = Vector3.new(0.4, 0.52, 0.45)
local MOUTH = Vector3.new(0, -0.24, 0)
local MOUTH_WIDTH = 0.15

-- The front of the skull over a point of the face.
local function FaceDepth(x: number, y: number): number
	local left = 1 - (x / SKULL.X) ^ 2 - (y / SKULL.Y) ^ 2
	return -SKULL.Z * math.sqrt(math.max(left, 0))
end

local function Smooth(value: number): number
	local t = math.clamp(value, 0, 1)
	return t * t * (3 - 2 * t)
end

-- How far the jaw takes the skin at a height of the front of the face, 0 to 1.
local function JawAt(y: number): number
	return Smooth((MOUTH.Y + 0.03 - y) / 0.14)
end
local JAW_DROP = Vector3.new(0, -0.15, 0.02)

-- The front of the face at a point once the jaw has dropped. The skin found
-- there came from higher up, so it stands further out than the resting face,
-- and anything laid on the resting face would be buried in the chin.
local function DroppedDepth(x: number, y: number): number
	local low, high = y, y - JAW_DROP.Y
	for _ = 1, 20 do
		local middle = (low + high) / 2
		if middle + JAW_DROP.Y * JawAt(middle) < y then
			low = middle
		else
			high = middle
		end
	end
	return FaceDepth(x, low) + JAW_DROP.Z * JawAt(low)
end

-- How each target moves a point of the mouth's rim, `u` from -1 at the left
-- corner to 1 at the right, `lower` for the bottom lip. X and Y slide over the
-- face, and Z comes off it.
local function MouthMove(target: string, u: number, lower: boolean): Vector3
	local side = if u < 0 then -1 else 1
	local corner = u * u
	local middle = 1 - corner
	local down = if lower then -1 else 1
	local own = if target:sub(-4) == "Left" then Smooth(0.5 - u) else Smooth(0.5 + u)
	if target == "jawOpen" then
		return if lower then Vector3.new(-0.025 * u, -0.05 - 0.17 * math.sqrt(middle), 0) else Vector3.new(-0.02 * u, -0.03 * corner, 0)
	elseif target == "mouthFunnel" then
		return Vector3.new(-0.075 * u, 0.045 * down * middle, -0.045)
	elseif target == "mouthPucker" then
		return Vector3.new(-0.095 * u, 0.018 * down * middle, -0.06)
	elseif target == "mouthClose" then
		return Vector3.new(0, -0.02 * down * middle, 0)
	elseif target == "mouthRollLower" then
		return if lower then Vector3.new(0, 0.02 * middle, 0.03 * middle) else Vector3.zero
	elseif target == "mouthSmileLeft" or target == "mouthSmileRight" then
		return Vector3.new(0.06 * side * corner, 0.085 * corner - 0.012 * middle, 0) * own
	elseif target == "mouthFrownLeft" or target == "mouthFrownRight" then
		return Vector3.new(0.01 * side * corner, -0.075 * corner + 0.01 * middle, 0) * own
	elseif target == "mouthStretchLeft" or target == "mouthStretchRight" then
		return Vector3.new(0.055 * side * math.abs(u), -0.01 * corner, 0) * own
	elseif target == "mouthPressLeft" or target == "mouthPressRight" then
		return Vector3.new(0, -0.012 * down * middle, 0.012) * own
	elseif target == "mouthLowerDownLeft" or target == "mouthLowerDownRight" then
		return if lower then Vector3.new(0, -0.05 * middle, 0) * own else Vector3.zero
	elseif target == "mouthUpperUpLeft" or target == "mouthUpperUpRight" then
		return if lower then Vector3.zero else Vector3.new(0, 0.045 * middle, 0) * own
	end
	return Vector3.zero
end
local MOUTH_TARGETS = { "jawOpen", "mouthFunnel", "mouthPucker", "mouthClose", "mouthRollLower" }
for _, name in { "mouthSmile", "mouthFrown", "mouthStretch", "mouthPress", "mouthLowerDown", "mouthUpperUp" } do
	table.insert(MOUTH_TARGETS, name .. "Left")
	table.insert(MOUTH_TARGETS, name .. "Right")
end

-- A head about `centre`, `size` times life, with every target the built-in
-- expressions and mouth shapes name that this face has something to move for.
local function AddHead(build: Builder, centre: Vector3, size: number, joint: number)
	local function At(point: Vector3): Vector3
		return centre + point * size
	end
	local function Slide(target: string, vertex: number, move: Vector3)
		Move(build, target, vertex, move * size)
	end

	-- The skull. Its jaw drops with the mouth and its cheeks rise.
	local ROWS, COLUMNS = 26, 36
	local skull = Ellipsoid(build, centre, SKULL * size, SKIN, joint, ROWS, COLUMNS)
	for index = skull, skull + ROWS * COLUMNS - 1 do
		local p = (build.Vertices[index + 1].Position - centre) / size
		local front = Smooth(-p.Z / 0.25)
		Slide("jawOpen", index, JAW_DROP * JawAt(p.Y) * front)
		for _, side in { -1, 1 } do
			local name = if side < 0 then "Left" else "Right"
			local cheek = math.exp(-((p.X - side * 0.23) ^ 2 + (p.Y + 0.08) ^ 2) / 0.008) * front
			Slide("cheekSquint" .. name, index, Vector3.new(0, 0.02, -0.035) * cheek)
			Slide("mouthSmile" .. name, index, Vector3.new(0.01 * side, 0.012, -0.02) * cheek)
		end
	end

	-- Lips: a tube round the mouth's rim. Behind them the dark of the mouth,
	-- and teeth that a shut mouth hides.
	local AROUND, TUBE = 28, 8
	local function Rim(angle: number): (Vector3, number, boolean)
		local u = math.cos(angle)
		local lower = math.sin(angle) < 0
		return Vector3.new(u * MOUTH_WIDTH, MOUTH.Y + math.sin(angle) * 0.008, 0), u, lower
	end
	-- Puts a point on the face after a target's move, `off` in front of it.
	local function OnFace(point: Vector3, move: Vector3, off: number, target: string?): Vector3
		local x, y = point.X + move.X, point.Y + move.Y
		local depth = if target == "jawOpen" then DroppedDepth(x, y) else FaceDepth(x, y)
		return Vector3.new(x, y, depth - off + move.Z)
	end
	local lips = #build.Vertices
	for step = 0, AROUND - 1 do
		local angle = step / AROUND * math.pi * 2
		local rim, u, lower = Rim(angle)
		local thick = 0.012 + 0.02 * math.sqrt(1 - u * u)
		local out = Vector3.new(math.cos(angle) * 0.4, math.sin(angle), 0).Unit
		for ring = 0, TUBE - 1 do
			local turn = ring / TUBE * math.pi * 2
			local round = out * math.cos(turn) * thick + Vector3.new(0, 0, -1) * math.sin(turn) * thick * 0.8
			local vertex = AddVertex(build, At(OnFace(rim, Vector3.zero, 0.004) + round), round.Unit, LIP, joint)
			for _, target in MOUTH_TARGETS do
				Slide(target, vertex, OnFace(rim, MouthMove(target, u, lower), 0.004, target) - OnFace(rim, Vector3.zero, 0.004))
			end
		end
	end
	for step = 0, AROUND - 1 do
		for ring = 0, TUBE - 1 do
			local a, b = lips + step * TUBE + ring, lips + step * TUBE + (ring + 1) % TUBE
			local c, d = lips + ((step + 1) % AROUND) * TUBE + ring, lips + ((step + 1) % AROUND) * TUBE + (ring + 1) % TUBE
			for _, index in { a, b, c, b, d, c } do
				table.insert(build.Indices, index)
			end
		end
	end
	-- The dark lies on the face in columns from the top lip to the bottom one: a
	-- flat sheet across the opening would pass behind the curve of the skin.
	local ACROSS, DOWN = 15, 6
	local hollow = #build.Vertices
	for row = 0, DOWN - 1 do
		local low = row / (DOWN - 1)
		for column = 0, ACROSS - 1 do
			local angle = math.pi * (1 - column / (ACROSS - 1))
			local top, u = Rim(angle)
			local bottom = Rim(-angle)
			local point = top:Lerp(bottom, low)
			local rest = OnFace(point, Vector3.zero, 0.007)
			local vertex = AddVertex(build, At(rest), Vector3.new(0, 0, -1), DARK, joint)
			for _, target in MOUTH_TARGETS do
				local move = MouthMove(target, u, false):Lerp(MouthMove(target, u, true), low)
				Slide(target, vertex, OnFace(point, move, 0.007, target) - rest)
			end
		end
	end
	for row = 0, DOWN - 2 do
		for column = 0, ACROSS - 2 do
			local corner = hollow + row * ACROSS + column
			for _, index in { corner, corner + 1, corner + ACROSS, corner + 1, corner + ACROSS + 1, corner + ACROSS } do
				table.insert(build.Indices, index)
			end
		end
	end
	local teeth = #build.Vertices
	for column = 0, 8 do
		local u = (column / 8 * 2 - 1) * 0.72
		for row = 0, 1 do
			local point = Vector3.new(u * MOUTH_WIDTH, MOUTH.Y + 0.014 - row * (0.03 - 0.012 * u * u), 0)
			local vertex = AddVertex(build, At(OnFace(point, Vector3.zero, 0.012)), Vector3.new(0, 0, -1), WHITE, joint)
			for _, target in { "mouthFunnel", "mouthPucker" } do
				local move = Vector3.new(MouthMove(target, u, false).X, 0, -0.03)
				Slide(target, vertex, OnFace(point, move, 0.012) - OnFace(point, Vector3.zero, 0.012))
			end
		end
	end
	for column = 0, 7 do
		local a = teeth + column * 2
		for _, index in { a, a + 2, a + 1, a + 1, a + 2, a + 3 } do
			table.insert(build.Indices, index)
		end
	end

	-- Eyes, each under two lids that are bands of a slightly larger ball.
	for _, side in { -1, 1 } do
		local name = if side < 0 then "Left" else "Right"
		local EYE, LID = 0.078, 0.092
		local eye = Vector3.new(side * 0.155, 0.06, FaceDepth(0.155, 0.06) + 0.035)
		Ellipsoid(build, At(eye), Vector3.one * EYE * size, WHITE, joint, 12, 18)
		local look = CFrame.Angles(-math.pi / 2, 0, 0)
		Ellipsoid(build, At(eye), Vector3.one * (EYE + 0.0015) * size, Color3.fromRGB(70, 110, 130), joint, 5, 18, 0.55, look)
		Ellipsoid(build, At(eye), Vector3.one * (EYE + 0.003) * size, DARK, joint, 4, 14, 0.27, look)
		-- `edge` is the lid's free edge in degrees above level, `back` its root.
		local function Lid(edge: number, back: number, moved: { [string]: number })
			local first = #build.Vertices
			for row = 0, 5 do
				for column = 0, 12 do
					local across = math.rad(-95 + column / 12 * 190)
					local function Shell(free: number): Vector3
						-- The edge flattens toward the corners, as a lid does.
						local rise = math.rad(back + (free * math.cos(across) - back) * row / 5)
						return Vector3.new(math.sin(across) * math.cos(rise), math.sin(rise), -math.cos(across) * math.cos(rise))
					end
					local rest = Shell(edge)
					local vertex = AddVertex(build, At(eye + rest * LID), rest, SKIN, joint)
					for target, free in moved do
						Slide(target .. name, vertex, (Shell(free) - rest) * LID)
					end
				end
			end
			for row = 0, 4 do
				for column = 0, 11 do
					local a = first + row * 13 + column
					local order = if back > 0 then { a, a + 1, a + 13, a + 1, a + 14, a + 13 } else { a, a + 13, a + 1, a + 1, a + 13, a + 14 }
					for _, index in order do
						table.insert(build.Indices, index)
					end
				end
			end
		end
		Lid(34, 95, { eyeBlink = -28, eyeWide = 56, eyeSquint = 20 })
		Lid(-36, -95, { eyeBlink = -26, eyeSquint = -14, eyeWide = -44, cheekSquint = -26 })

		-- A brow lying on the skull over the eye.
		local BROW, ROUND = 11, 6
		local brow = #build.Vertices
		for step = 0, BROW do
			-- The first and last rings are points that close the ends.
			local along = math.clamp((step - 0.7) / (BROW - 1.4), 0, 1)
			local x, y = side * (0.065 + 0.19 * along), 0.2 + 0.035 * math.sin(along * math.pi * 0.8)
			local thick = if step == 0 or step == BROW then 0 else 0.021 * (1 - 0.55 * along)
			local function OnBrow(up: number, inward: number): Vector3
				return Vector3.new(x - side * inward, y + up, FaceDepth(x - side * inward, y + up) - 0.016)
			end
			local rest = OnBrow(0, 0)
			local inner = 1 - along
			for ring = 0, ROUND - 1 do
				local turn = ring / ROUND * math.pi * 2
				local out = Vector3.new(0, math.cos(turn), -math.sin(turn))
				local vertex = AddVertex(build, At(rest + out * thick), out, HAIR, joint)
				Slide("browInnerUp", vertex, OnBrow(0.075 * inner * inner, 0) - rest)
				Slide("browOuterUp" .. name, vertex, OnBrow(0.07 * Smooth(along * 1.4), 0) - rest)
				Slide("browDown" .. name, vertex, OnBrow(-0.07 * inner - 0.01, 0.025 * inner) - rest)
			end
		end
		for step = 0, BROW - 1 do
			for ring = 0, ROUND - 1 do
				local a, b = brow + step * ROUND + ring, brow + step * ROUND + (ring + 1) % ROUND
				local c, d = a + ROUND, b + ROUND
				-- One brow is the other in a mirror, which turns its faces over.
				for _, index in if side < 0 then { a, b, c, b, d, c } else { a, c, b, b, c, d } do
					table.insert(build.Indices, index)
				end
			end
		end

		Ellipsoid(build, At(Vector3.new(side * (SKULL.X + 0.005), -0.02, 0.03)), Vector3.new(0.045, 0.11, 0.075) * size, SKIN, joint, 8, 12)
	end

	local nose = Ellipsoid(build, At(Vector3.new(0, -0.07, FaceDepth(0, -0.07) - 0.015)), Vector3.new(0.055, 0.105, 0.07) * size, SKIN, joint, 10, 14)
	for index = nose, nose + 139 do
		local p = (build.Vertices[index + 1].Position - centre) / size
		for _, side in { -1, 1 } do
			Slide(if side < 0 then "noseSneerLeft" else "noseSneerRight", index, Vector3.new(0, 0.022, 0) * Smooth(0.5 + side * p.X * 12))
		end
	end
	-- Hair: a cap over the crown and the back.
	Ellipsoid(
		build,
		At(Vector3.new(0, 0.03, 0.03)),
		(SKULL + Vector3.new(0.025, 0.03, 0.03)) * size,
		HAIR,
		joint,
		16,
		36,
		math.rad(88),
		CFrame.Angles(math.rad(38), 0, 0)
	)
end

-- The mesh of a builder, with its targets. Two unused corner vertices make its
-- box a cube about the origin, so a part of that size draws it as it was built.
local function Finish(build: Builder, name: string, half: number): EditableMesh
	AddVertex(build, Vector3.one * half, Vector3.yAxis, WHITE, 0)
	AddVertex(build, Vector3.one * -half, Vector3.yAxis, WHITE, 0)
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = ReplicatedStorage
	assert(mesh:SetGeometry(build.Vertices, build.Indices), `the {name} mesh was refused`)
	local names = {}
	for target in build.Targets do
		table.insert(names, target)
	end
	table.sort(names)
	for _, target in names do
		mesh:SetMorphTarget(target, build.Targets[target].Vertices, build.Targets[target].Moves)
	end
	return mesh
end

-- --- the runner ------------------------------------------------------------------

local database = Instance.new("MotionDatabase")
database.Name = "Walking"
database.Parent = ReplicatedStorage
database:BuildLocomotion()

-- The rig's joints, then five more for the ponytail.
local HAIR_BONES = 5
local HAIR_STEP = 0.26
type Joint = { Name: string, Parent: number, Rest: CFrame }
local joints: { Joint } = database:GetLocomotionRig()
local places: { CFrame } = {}
local indexOf: { [string]: number } = {}
local function Place(index: number)
	local joint = joints[index]
	places[index] = if joint.Parent == 0 then joint.Rest else places[joint.Parent] * joint.Rest
	indexOf[joint.Name] = index
end
for index in joints do
	Place(index)
end
local HEAD_CENTRE = Vector3.new(0, 0.42, 0)
for bone = 1, HAIR_BONES do
	table.insert(joints, {
		Name = `Hair{bone}`,
		Parent = if bone == 1 then indexOf.Head else #joints,
		Rest = if bone == 1 then CFrame.new(HEAD_CENTRE + Vector3.new(0, 0.3, 0.4)) else CFrame.new(0, -HAIR_STEP, 0.02),
	})
	Place(#joints)
end

local BODY_HALF = 3.4
local bodyMesh: EditableMesh
do
	local build = NewBuilder()
	local function Spot(name: string): Vector3
		return places[indexOf[name]].Position
	end
	local function Bone(name: string): number
		return indexOf[name] - 1
	end
	local hips, chest = Spot("Hips"), Spot("Chest")
	Ellipsoid(build, hips + Vector3.new(0, 0.05, 0), Vector3.new(0.52, 0.36, 0.34), TROUSERS, Bone("Hips"), 12, 20)
	Ellipsoid(build, Spot("Spine") + Vector3.new(0, 0.12, 0), Vector3.new(0.47, 0.48, 0.31), SHIRT, Bone("Spine"), 12, 20)
	Ellipsoid(build, chest + Vector3.new(0, 0.22, 0), Vector3.new(0.6, 0.56, 0.36), SHIRT, Bone("Chest"), 14, 22)
	Limb(build, Spot("Neck") - Vector3.new(0, 0.12, 0), Spot("Head") + Vector3.new(0, 0.05, 0), 0.17, 0.16, SKIN, Bone("Neck"))
	for _, side in { "Left", "Right" } do
		Limb(build, Spot(side .. "UpperArm"), Spot(side .. "LowerArm"), 0.2, 0.15, SHIRT, Bone(side .. "UpperArm"))
		Limb(build, Spot(side .. "LowerArm"), Spot(side .. "Hand"), 0.145, 0.105, SKIN, Bone(side .. "LowerArm"))
		Ellipsoid(build, Spot(side .. "Hand") - Vector3.new(0, 0.14, 0), Vector3.new(0.09, 0.19, 0.13), SKIN, Bone(side .. "Hand"), 9, 12)
		Limb(build, Spot(side .. "UpperLeg"), Spot(side .. "LowerLeg"), 0.27, 0.2, TROUSERS, Bone(side .. "UpperLeg"))
		Limb(build, Spot(side .. "LowerLeg"), Spot(side .. "Foot"), 0.195, 0.12, TROUSERS, Bone(side .. "LowerLeg"))
		local foot = Spot(side .. "Foot")
		Limb(build, foot + Vector3.new(0, -0.14, 0.08), foot + Vector3.new(0, -0.19, -0.42), 0.15, 0.11, SHOE, Bone(side .. "Foot"))
	end
	AddHead(build, Spot("Head") + HEAD_CENTRE, 1, Bone("Head"))
	for bone = 1, HAIR_BONES do
		local top = places[indexOf[`Hair{bone}`]].Position
		local thick = 0.13 - bone * 0.012
		Limb(build, top, top + Vector3.new(0, -HAIR_STEP, 0.02), thick, thick - 0.012, HAIR, Bone(`Hair{bone}`))
	end
	bodyMesh = Finish(build, "Runner Body", BODY_HALF)
end

local runner = CharacterService:CreateCharacter({ Name = "Runner", CFrame = CFrame.new(6, 0, -4) })
local root = runner:FindFirstChild("HumanoidRootPart") :: BasePart
local humanoid = runner:FindFirstChildWhichIsA("Humanoid") :: Humanoid
-- He steps every tick wherever the camera is: he is what there is to see.
CharacterService:SetImportant(runner, true)
for _, child in runner:GetChildren() do
	if child:IsA("BasePart") then
		(child :: BasePart).Transparency = 1
	end
end

local body = Instance.new("SkinnedMeshPart")
body.Name = "Handle"
body.MeshId = bodyMesh.ContentId
body.RigId = "Humanoid"
body.JointCount = #joints
body.Size = Vector3.one * BODY_HALF * 2
body.Anchored = true
body.CanCollide = false
body.CanQuery = false
body.CanTouch = false
body.CFrame = root.CFrame
local bones: { Instance } = {}
for index, joint in joints do
	local bone = Instance.new("Bone")
	bone.Name = joint.Name
	bone.RestCFrame = joint.Rest
	bone.InverseBindCFrame = places[index]:Inverse()
	bone.Parent = if joint.Parent == 0 then body else bones[joint.Parent]
	bones[index] = bone
end
local worn = Instance.new("Accessory")
worn.Name = "Runner Body"
body.Parent = worn
for _, part in { body :: BasePart, root } do
	local point = Instance.new("Attachment")
	point.Name = "BodyAttachment"
	point.Parent = part
end
body:SetBones(bones)
assert(humanoid:AddAccessory(worn), "the runner's body did not fit")

local animator = Instance.new("Animator")
animator.Name = "BodyAnimator"
animator.Rig = body
animator.Parent = body
local matcher = animator:LoadMotionMatcher(database) :: MotionMatcher
-- Steer asks the matcher, and the body follows the path the matcher plans: a
-- body that is at full speed in one tick leaves any clip's feet behind.
matcher.FollowCharacter = false
matcher:Play(0)

local feet = Instance.new("FootLockController")
feet.Name = "Feet"
feet.Parent = body

-- The back, as the hair feels it.
local back = Instance.new("DeformCollider")
back.Name = "Back"
back.Shape = Enum.DeformColliderShape.Capsule
back.Radius = 0.42
back.Length = 1.3
back.Offset = CFrame.new(places[indexOf.Chest].Position)
back.Group = "Hair"
back.Parent = body
local ponytail = Instance.new("SpringBoneController")
ponytail.Name = "Ponytail"
ponytail.RootBone = bones[indexOf.Hair1] :: Bone
ponytail.Stiffness = 0.04
ponytail.Damping = 0.08
ponytail.AngleLimit = 55
ponytail.Radius = 0.09
ponytail.ColliderGroup = "Hair"
ponytail.Parent = runner

local runnerFace = Instance.new("FaceController")
runnerFace.Name = "Face"
runnerFace.BlinkRate = 16
runnerFace.BlinkSeed = 2
runnerFace.Expression = "Smile"
runnerFace.ExpressionWeight = 0.5
runnerFace.Parent = body

-- Where to go, how fast, and which way to look on the way when not ahead.
type Leg = { Target: Vector3, Pace: number, Facing: Vector3?, Rest: number? }
local AHEAD = Vector3.new(0, 0, 1)
local COURSE: { Leg } = {
	{ Target = Vector3.new(18, 0, -14), Pace = 1 },
	{ Target = Vector3.new(-2, 0, -14), Pace = 1 },
	{ Target = Vector3.new(4, 0, -3), Pace = 0.62, Rest = 1.6 },
	{ Target = Vector3.new(16, 0, -3), Pace = 1, Facing = AHEAD },
	{ Target = Vector3.new(16, 0, -12), Pace = 0.62, Facing = AHEAD },
	{ Target = Vector3.new(6, 0, -12), Pace = 0.3 },
	{ Target = Vector3.new(6, 0, -4), Pace = 0.3, Rest = 2 },
}
local lease = assert(CharacterService:AcquireDriver(runner, "Bot"), "a fresh character takes a bot lease")
local leg, resting = 1, 0
local facing: Vector3? = nil
local function Steer(delta: number)
	local planned = matcher:GetMatchInfo().Velocity / humanoid.WalkSpeed
	CharacterService:SetIntent(runner, lease, planned, false, facing)
	if resting > 0 then
		resting -= delta
		matcher.DesiredVelocity = Vector3.zero
		return
	end
	local now = COURSE[leg]
	local left = (now.Target - root.Position) * Vector3.new(1, 0, 1)
	if left.Magnitude < 0.5 + 1.5 * now.Pace then
		resting = now.Rest or 0
		leg = leg % #COURSE + 1
		return
	end
	facing = now.Facing
	matcher.DesiredVelocity = left.Unit * now.Pace * humanoid.WalkSpeed
	matcher.DesiredFacing = now.Facing or left.Unit
end

-- --- the head --------------------------------------------------------------------

local HEAD_HALF = 5.2
local bust = Instance.new("MeshPart")
bust.Name = "TalkingHead"
do
	local build = NewBuilder()
	AddHead(build, Vector3.zero, 8, 0)
	Limb(build, Vector3.new(0, -4.8, 0.7), Vector3.new(0, -2.5, 0.5), 1.7, 1.5, SKIN, 0)
	for _, vertex in build.Vertices do
		vertex.Weights = { 0, 0, 0, 0 }
	end
	bust.MeshId = Finish(build, "Talking Head", HEAD_HALF).ContentId
end
bust.Size = Vector3.one * HEAD_HALF * 2
bust.Anchored = true
bust.CanCollide = false
bust.CFrame = CFrame.new(-9, 5.9, -7) * CFrame.Angles(0, math.rad(180 + 20), 0)
bust.Parent = workspace
Block("Plinth", Vector3.new(-9, 0.3, -7), Vector3.new(4.4, 0.6, 4.4), LINE)

local face = Instance.new("FaceController")
face.Name = "Face"
face.BlinkRate = 14
face.BlinkSeed = 7
face.Parent = bust

-- "Hello, I pick my own steps", as mouth shapes. Times are seconds.
local LINE_SAID: { { Time: number, Viseme: string, Weight: number? } } = {
	{ Time = 0.0, Viseme = "kk", Weight = 0.5 },
	{ Time = 0.08, Viseme = "E" },
	{ Time = 0.2, Viseme = "nn" },
	{ Time = 0.3, Viseme = "oh" },
	{ Time = 0.55, Viseme = "sil" },
	{ Time = 0.75, Viseme = "aa" },
	{ Time = 0.92, Viseme = "ih" },
	{ Time = 1.05, Viseme = "PP" },
	{ Time = 1.13, Viseme = "ih" },
	{ Time = 1.25, Viseme = "kk" },
	{ Time = 1.34, Viseme = "PP" },
	{ Time = 1.42, Viseme = "aa" },
	{ Time = 1.55, Viseme = "ih" },
	{ Time = 1.66, Viseme = "oh" },
	{ Time = 1.86, Viseme = "nn" },
	{ Time = 1.98, Viseme = "SS" },
	{ Time = 2.1, Viseme = "DD" },
	{ Time = 2.18, Viseme = "E" },
	{ Time = 2.34, Viseme = "PP" },
	{ Time = 2.42, Viseme = "SS" },
}
local FEELINGS = { "Smile", "Surprised", "Angry", "Sad", "Laugh" }
local EVERY = 4

-- --- what it is doing --------------------------------------------------------------

local screen = Instance.new("ScreenGui")
screen.Name = "Matcher"
local localPlayer = Players.LocalPlayer
local playerGui = if localPlayer then localPlayer:FindFirstChild("PlayerGui") else nil
screen.Parent = if playerGui then playerGui else StarterGui
local label = Instance.new("TextLabel")
label.Name = "Playing"
label.BackgroundColor3 = Color3.new(0, 0, 0)
label.BackgroundTransparency = 0
label.Position = UDim2.new(0, 12, 0, 12)
label.Size = UDim2.new(0, 430, 0, 24)
label.TextColor3 = Color3.new(1, 1, 1)
label.TextSize = 14
label.Parent = screen

local elapsed, spoken = 0, -1
RunService.Heartbeat:Connect(function(delta: number)
	elapsed += delta
	Steer(delta)
	local turn = math.floor(elapsed / EVERY)
	if turn ~= spoken then
		spoken = turn
		face.Expression = FEELINGS[turn % #FEELINGS + 1]
		face:SayLine(LINE_SAID, 2.6)
	end
	local info = matcher:GetMatchInfo()
	label.Text = `{info.Clip}  {string.format("%.2f", info.Time)} s  cost {string.format("%.2f", info.Cost)}  changes {info.Changes}`
end)
