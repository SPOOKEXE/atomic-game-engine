--!strict
--!native
-- The cabin of the tug MOTH 6, as seen by a camera beside its pilot in shots 4 and 5. All of it
-- is built round the pilot's hips, who looks to -Z, so the cabin rides on the frame of the
-- astronaut's cue and the hands stay on the sticks. Nothing is behind the seat but a wall.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local Kit = require(script.Parent.Parent.DerelictKit)
local Mesh = require(script.Parent.Parent.DerelictKit.Mesh)
local Astronaut = require(script.Parent.Parent.DerelictAstronaut) :: any
local Stock = require(script.Parent.Stock)

type Batch = Kit.Batch
local S, G, M = Kit.Shape, Kit.Greeble, Kit.Mark
local v3, C = Vector3.new, CFrame.new
local rad = math.rad

local Tug = {}

-- Pixels of the radar picture, and where the glass of it is.
local WIDE, HIGH = 576, 336
local SCREEN = C(0, 0.235, -0.86) * CFrame.Angles(rad(-24), 0, 0)
-- The foot of the two sticks is this far under the fist, as the astronaut's clips have it.
local FISTS = { Left = v3(-0.37, 0.25, -0.53), Right = v3(0.37, 0.25, -0.53) }

-- The corners of the windscreen: sill and brow.
local SILL, BROW = v3(1.02, 0.4, -1.32), v3(0.6, 1.3, -0.86)
local REAR_SILL, REAR_BROW = v3(1.16, 0.4, 0.1), v3(0.86, 1.34, 0.16)

-- A flat patch from its middle, the way it faces and which way is up on it.
local function face(at: Vector3, towards: Vector3, up: Vector3, width: number, height: number): Kit.Patch
	local z = towards.Unit
	local x = up:Cross(z).Unit
	return S.FlatPatch(CFrame.fromMatrix(at, x, z:Cross(x), z), width, height)
end

-- A bar with a square section between two points, with bolts along the side that looks inwards.
local function beam(batch: Batch, surface: string, from: Vector3, to: Vector3, wide: number, deep: number, inwards: Vector3)
	local way = (to - from).Unit
	local z = (inwards - way * inwards:Dot(way)).Unit
	local at = CFrame.fromMatrix((from + to) / 2, way:Cross(z), way, z)
	local long = (to - from).Magnitude
	Kit.Piece(batch)
	S.Box(batch, surface, at, v3(wide, long, deep), 0.008)
	-- A thinner strip on it, a clip now and then, and bolts that are not evenly set.
	S.Box(batch, surface, at * C(0, 0, deep / 2 + 0.004), v3(wide * 0.62, long - 0.04, 0.01), 0.003)
	local count = math.floor(long / 0.085)
	for bolt = 1, count do
		local y = (bolt - 0.5) / count * long - long / 2
		local x = if bolt % 2 == 0 then wide * 0.24 else -wide * 0.24
		S.Screw(batch, "Aluminium", at * C(x, y, deep / 2 + 0.009), if bolt % 5 == 0 then 0.0095 else 0.0065)
		if bolt % 4 == 1 then
			S.Box(batch, "Aluminium", at * C(-x, y + 0.02, deep / 2 + 0.012), v3(0.022, 0.03, 0.012), 0.003)
		end
	end
end

-- A row of square keys, some lit from behind, each with its own mark.
local function keys(batch: Batch, patch: Kit.Patch, u: number, v: number, count: number, size: number, lit: { boolean }, light: string)
	for key = 0, count - 1 do
		local x = u + key * size * 1.32
		Kit.Piece(batch)
		S.Plate(batch, "Black", patch, x - 0.004, v - 0.004, x + size + 0.004, v + size + 0.004, 0.006, 0.002)
		if lit[key + 1] then
			S.Plate(batch, light, patch, x, v, x + size, v + size, 0.013, 0.003)
			S.Plate(batch, "Black", G.Part(patch, 0, 0, patch.Width, patch.Height, 0.0131), x + size * 0.47, v + size * 0.1, x + size * 0.53, v + size * 0.9, 0.0012, 0.0004)
		else
			S.Plate(batch, "Metal", patch, x, v, x + size, v + size, 0.012, 0.003)
			if key % 2 == 0 then
				S.Plate(batch, light, G.Part(patch, 0, 0, patch.Width, patch.Height, 0.0121), x + size * 0.25, v + size * 0.68, x + size * 0.75, v + size * 0.84, 0.0012, 0.0004)
			end
		end
	end
end

local function toggles(batch: Batch, patch: Kit.Patch, u: number, v: number, count: number)
	for index = 0, count - 1 do
		local foot = patch.At(u + index * 0.042, v, 0)
		S.Cylinder(batch, "Aluminium", foot * CFrame.Angles(rad(90), 0, 0), 0.011, 0.01, { Sides = 10 })
		local tilt = if batch.Random:NextNumber() < 0.6 then 24 else -24
		S.Pipe(batch, "Aluminium", { foot.Position, (foot * CFrame.Angles(rad(tilt), 0, 0) * C(0, 0, 0.032)).Position }, 0.0045, { Sides = 8 })
	end
end

local function dial(batch: Batch, patch: Kit.Patch, u: number, v: number, radius: number)
	local at = patch.At(u, v, 0) * CFrame.Angles(rad(90), 0, 0)
	Kit.Piece(batch)
	S.Cylinder(batch, "Aluminium", at * C(0, 0.004, 0), radius * 1.25, 0.008, { Sides = 28 })
	S.Cylinder(batch, "Black", at * C(0, 0.016, 0), radius, 0.03, { Sides = 20, Bevel = 0.004 })
	S.Cylinder(batch, "Metal", at * C(0, 0.032, 0), radius * 0.6, 0.006, { Sides = 20 })
	for tick = 0, 11 do
		local angle = tick / 12 * math.pi * 2
		S.Box(batch, "Aluminium", patch.At(u + math.cos(angle) * radius, v + math.sin(angle) * radius, 0.02) * CFrame.Angles(0, 0, angle), v3(0.006, 0.004, 0.022), 0.001)
	end
end

local function cabin(batch: Batch)
	local random = batch.Random
	local middle = v3(0, 0.6, -0.2)
	-- The window frames.
	for _, side in { -1, 1 } do
		local function at(p: Vector3): Vector3
			return v3(p.X * side, p.Y, p.Z)
		end
		beam(batch, "Black", at(SILL), at(BROW), 0.085, 0.07, middle - at(SILL))
		beam(batch, "Black", at(REAR_SILL), at(REAR_BROW), 0.1, 0.08, v3(-side, 0, 0))
		beam(batch, "Black", at(BROW), at(REAR_BROW), 0.09, 0.08, v3(-side, -0.6, 0))
		beam(batch, "Black", at(SILL), at(REAR_SILL), 0.08, 0.09, v3(-side * 0.5, 1, 0))
		-- Corner plates where the bars meet.
		for _, corner in { SILL, BROW } do
			local z = (middle - at(corner)).Unit
			local plate = CFrame.fromMatrix(at(corner) + z * 0.045, Vector3.yAxis:Cross(z).Unit, z:Cross(Vector3.yAxis:Cross(z).Unit), z)
			Kit.Piece(batch)
			S.Box(batch, "Metal", plate, v3(0.14, 0.12, 0.02), 0.006)
			for _, x in { -0.05, 0.05 } do
				for _, y in { -0.04, 0.04 } do
					S.Screw(batch, "Aluminium", plate * C(x, y, 0.01), 0.008)
				end
			end
		end
		-- The wall under the side window, with a hose along it and a pocket of boxes.
		Kit.Piece(batch)
		S.Box(batch, "Black", C(side * 1.24, -0.1, -0.5), v3(0.08, 1, 2.2), 0.02)
		S.Cable(batch, "Hose", { v3(side * 1.12, 0.32, 0.4), v3(side * 1.14, 0.3, -0.2), v3(side * 1.1, 0.26, -0.7), v3(side * 1.02, 0.05, -1.05) }, 0.02, 0.03)
		-- The side console, tilted to the pilot.
		local slope = face(v3(side * 0.74, 0.08, -0.72), v3(-side * 0.42, 0.72, 0.62), v3(0, 1, -0.6), 0.5, 0.3)
		Kit.Piece(batch)
		S.Box(batch, "Metal", slope.At(0.25, 0.15, -0.09), v3(0.54, 0.34, 0.18), 0.015)
		S.Panel(batch, "Metal", slope.At(0.25, 0.15, 0), 0.5, 0.3, { Depth = 0.012, Screws = 0.24, ScrewSize = 0.008, Rim = 0.016, RimSurface = "Aluminium" })
		local top = G.Part(slope, 0, 0, 0.5, 0.3, 0.012)
		keys(batch, top, 0.075, 0.2, 7, 0.036, { true, true, false, true, side > 0, false, true }, "LampAmber")
		keys(batch, top, 0.075, 0.12, 5, 0.044, { false, false, random:NextNumber() < 0.5, false, true }, "LampAmber")
		toggles(batch, top, 0.08, 0.055, 7)
		M.Text(batch, top, 0.4, 0.055, if side < 0 then "PUMPS" else "VALVES", { Height = 0.02, Ink = "InkYellow" })
		-- The armrest shelf beside the seat.
		Kit.Piece(batch)
		S.Box(batch, "Metal", C(side * 0.62, -0.08, 0.1), v3(0.3, 0.1, 0.9), 0.02)
		local rest = face(v3(side * 0.62, -0.03, -0.12), Vector3.yAxis, v3(0, 0, -1), 0.26, 0.42)
		keys(batch, rest, 0.03, 0.3, 4, 0.036, { side < 0, true, false, true }, "LampAmber")
		dial(batch, rest, 0.075, 0.2, 0.03)
		dial(batch, rest, 0.18, 0.2, 0.024)
		toggles(batch, rest, 0.04, 0.1, 5)
		-- The boot of the stick.
		local foot = FISTS[if side < 0 then "Left" else "Right"] - v3(0, 0.12, 0)
		for ring = 0, 5 do
			Kit.Piece(batch)
			S.Cylinder(batch, "Rubber", C(foot - v3(0, 0.012 + ring * 0.018, 0)), 0.036 + ring * 0.008, 0.017, { Sides = 24, Bevel = 0.006 })
		end
		S.Cylinder(batch, "Aluminium", C(foot - v3(0, 0.125, 0)), 0.1, 0.02, { Sides = 28, Bevel = 0.004 })
		S.Box(batch, "Black", C(foot - v3(0, 0.29, 0)), v3(0.22, 0.32, 0.26), 0.02)
	end
	beam(batch, "Black", v3(-SILL.X, SILL.Y, SILL.Z), SILL, 0.09, 0.08, v3(0, 1, 0.6))
	beam(batch, "Black", v3(-BROW.X, BROW.Y, BROW.Z), BROW, 0.13, 0.09, v3(0, -0.7, 0.7))
	-- The lamp box in the middle of the brow.
	local brow = face(v3(0, BROW.Y - 0.05, BROW.Z + 0.09), v3(0, -0.5, 0.85), Vector3.yAxis, 0.36, 0.1)
	Kit.Piece(batch)
	S.Panel(batch, "Black", brow.At(0.18, 0.05, -0.02), 0.36, 0.1, { Depth = 0.03, Screws = 0.3, ScrewSize = 0.007 })
	for lamp = 0, 1 do
		S.Plate(batch, "LampAmber", G.Part(brow, 0, 0, 0.36, 0.1, 0.01), 0.07 + lamp * 0.13, 0.04, 0.16 + lamp * 0.13, 0.062, 0.008, 0.002)
	end
	-- The roof: a dark skin, then two rows of breakers that hang in the light of the windows.
	Kit.Piece(batch)
	S.Box(batch, "Black", C(0, 1.42, -0.3), v3(1.75, 0.1, 1.2), 0.03)

	-- The dash: a deep shelf up to the glass and the block that holds the radar.
	Kit.Piece(batch)
	S.Box(batch, "Black", C(0, 0.34, -1.2) * CFrame.Angles(rad(3), 0, 0), v3(2.1, 0.05, 0.42), 0.012)
	S.Box(batch, "Black", C(0, 0.31, -1.0), v3(2, 0.045, 0.1), 0.01)
	for tag = 0, 6 do
		S.Box(batch, "Aluminium", C(-0.84 + tag * 0.28, 0.31, -0.945), v3(0.03, 0.05, 0.012), 0.003)
	end
	S.Box(batch, "Black", SCREEN * C(0, 0, -0.11), v3(0.66, 0.42, 0.2), 0.02)
	S.Box(batch, "Metal", SCREEN * C(0, 0.225, -0.05), v3(0.64, 0.05, 0.16), 0.01)
	local bezel = S.FlatPatch(SCREEN * C(0, 0, -0.012), 0.6, 0.37)
	for _, strip in { { 0, 0, 0.6, 0.035 }, { 0, 0.335, 0.6, 0.37 }, { 0, 0.035, 0.035, 0.335 }, { 0.565, 0.035, 0.6, 0.335 } } do
		Kit.Piece(batch)
		S.Plate(batch, "Black", bezel, strip[1], strip[2], strip[3], strip[4], 0.03, 0.006)
	end
	for _, x in { 0.018, 0.582 } do
		for _, y in { 0.018, 0.185, 0.352 } do
			S.Screw(batch, "Aluminium", bezel.At(x, y, 0.03), 0.007)
		end
	end
	local head = S.FlatPatch(SCREEN * C(0, 0.226, 0.031), 0.6, 0.044)
	M.Label(batch, head, 0.3, 0.022, "MOTH 6", { Height = 0.02, Plate = "Black", Ink = "InkYellow" })
	keys(batch, head, 0.47, 0.011, 3, 0.021, { true, true, false }, "LampAmber")
	S.Cylinder(batch, "Red", head.At(0.05, 0.022, 0.004) * CFrame.Angles(rad(90), 0, 0), 0.011, 0.012, { Sides = 14 })
	-- Small panels on both sides of it.
	for _, side in { -1, 1 } do
		local panel = face(v3(side * 0.44, 0.235, -0.87), v3(-side * 0.3, 0.42, 1), Vector3.yAxis, 0.2, 0.36)
		Kit.Piece(batch)
		S.Panel(batch, "Metal", panel.At(0.1, 0.18, -0.01), 0.2, 0.36, { Depth = 0.014, Screws = 0.17, ScrewSize = 0.006 })
		keys(batch, panel, 0.025, 0.29, 2, 0.042, { side < 0, true }, "LampAmber")
		keys(batch, panel, 0.025, 0.235, 2, 0.042, { false, side > 0 }, "LampAmber")
		dial(batch, panel, 0.1, 0.15, 0.036)
		toggles(batch, panel, 0.04, 0.075, 4)
		M.Text(batch, panel, 0.1, 0.03, if side < 0 then "TRIM" else "RCS", { Height = 0.018, Ink = "InkWhite" })
		-- The hood wing over it, as wide as the sill.
		S.Box(batch, "Black", C(side * 0.72, 0.37, -1.02) * CFrame.Angles(0, side * rad(-24), side * rad(-7)), v3(0.72, 0.03, 0.2), 0.008)
	end
	-- Under the radar: the row of lettered keys and the trim wheel, then the knee wall.
	local low = face(v3(0, -0.04, -0.79), v3(0, 0.36, 1), Vector3.yAxis, 0.64, 0.14)
	Kit.Piece(batch)
	S.Panel(batch, "Metal", low.At(0.32, 0.07, -0.012), 0.64, 0.14, { Depth = 0.016, Rim = 0.012, RimSurface = "Aluminium", Screws = 0.3, ScrewSize = 0.007 })
	keys(batch, G.Part(low, 0, 0, 0.64, 0.14, 0.004), 0.035, 0.045, 7, 0.05, { true, false, false, true, false, false, true }, "LampAmber")
	dial(batch, low, 0.565, 0.07, 0.04)
	Kit.Piece(batch)
	S.Box(batch, "Black", C(0, -0.32, -0.95), v3(1.5, 0.5, 0.2), 0.02)
	-- The nose behind it all, up to the sill.
	S.Box(batch, "Metal", C(0, -0.13, -1.4), v3(2.5, 1, 0.08), 0.02)
	S.Box(batch, "Black", C(0, -0.62, -0.4), v3(2.5, 0.08, 2.2), 0.02)
	-- The seat: a frame, a cushion back and two straps.
	Kit.Piece(batch)
	S.Box(batch, "Cloth", C(0, -0.13, 0.02), v3(0.5, 0.1, 0.5), 0.035)
	S.Box(batch, "Black", C(0, 0.26, 0.42) * CFrame.Angles(rad(8), 0, 0), v3(0.46, 0.86, 0.09), 0.03)
	for _, x in { -0.24, 0.24 } do
		S.Pipe(batch, "Aluminium", { v3(x, -0.4, 0.34), v3(x, 0.2, 0.38), v3(x, 0.72, 0.48) }, 0.018, { Bend = 0.1 })
	end
	S.Box(batch, "Black", C(0, 0.4, 1.15), v3(2.6, 2.2, 0.1), 0.03)
	-- Notes the crew left: tape and a tag on the frame.
	S.Box(batch, "White", C(-0.8, 0.372, -1.05) * CFrame.Angles(rad(-86), 0, rad(9)), v3(0.075, 0.075, 0.002), 0.0005)
	S.Box(batch, "Yellow", C(0.36, 0.45, -0.985) * CFrame.Angles(rad(-15), 0, rad(4)), v3(0.06, 0.045, 0.002), 0.0005)
end

-- One stick about its foot: a ribbed grip, a head with a trigger and a lit cap.
local function stick(batch: Batch, cap: string)
	S.Pipe(batch, "Aluminium", { Vector3.zero, v3(0, 0.08, 0) }, 0.013)
	Kit.Piece(batch)
	S.Cylinder(batch, "Rubber", C(0, 0.12, 0), 0.019, 0.13, { Sides = 20, Bevel = 0.004 })
	for ring = 0, 6 do
		S.Cylinder(batch, "Rubber", C(0, 0.066 + ring * 0.017, 0), 0.0205, 0.008, { Sides = 20, Bevel = 0.003 })
	end
	Kit.Piece(batch)
	S.Box(batch, "Black", C(0, 0.215, -0.006) * CFrame.Angles(rad(-10), 0, 0), v3(0.066, 0.06, 0.07), 0.01)
	S.Box(batch, cap, C(0, 0.247, -0.004) * CFrame.Angles(rad(-10), 0, 0), v3(0.042, 0.01, 0.042), 0.003)
	S.Box(batch, "Red", C(0.035, 0.215, -0.01), v3(0.012, 0.022, 0.026), 0.003)
end

-- The panes. What lies on the glass is what makes it seen.
local function glass(batch: Batch)
	local function pane(a: Vector3, b: Vector3, c: Vector3, d: Vector3, inwards: Vector3)
		local x, y = (b - a).Unit, (d - a)
		local z = x:Cross(y).Unit
		if z:Dot(inwards) < 0 then
			z = -z
		end
		local wide, high = math.max((b - a).Magnitude, (c - d).Magnitude), y.Magnitude
		local up = z:Cross(x)
		local middle = (a + b + c + d) / 4
		S.Ground(batch, "Glass", S.FlatPatch(CFrame.fromMatrix(middle, up:Cross(z), up, z), wide, high))
	end
	pane(v3(-SILL.X, SILL.Y, SILL.Z), SILL, BROW, v3(-BROW.X, BROW.Y, BROW.Z), v3(0, 0, 1))
end

export type Cabin = {
	Parts: { [BasePart]: CFrame },
	Sticks: { [string]: { [BasePart]: CFrame } },
	Picture: EditableImage,
	Last: number,
	Shown: boolean,
}

-- The screen's light is read as it is stored, without a curve, so the dark tones are far down.
local GREEN, PALE, DIM = Color3.fromRGB(8, 190, 74), Color3.fromRGB(120, 255, 170), Color3.fromRGB(2, 40, 17)
local GROUND = Color3.fromRGB(0, 2, 1)

-- Letters as strokes, for the picture and in its pixels.
local function write(image: EditableImage, text: string, x: number, y: number, height: number, colour: Color3, centred: boolean)
	local strokes, width = M.Strokes(text, height)
	local left = if centred then x - width / 2 else x
	for _, line in strokes do
		for index = 1, #line - 1 do
			local a, b = line[index], line[index + 1]
			local from, to = Vector2.new(left + a.X, y - a.Y), Vector2.new(left + b.X, y - b.Y)
			for _, shift in { Vector2.zero, Vector2.new(1, 0), Vector2.new(0, 1) } do
				image:DrawLine(from + shift, to + shift, colour)
			end
		end
	end
end

-- What the radar shows: how far the port is, how fast the tug goes, and where it sits in the
-- approach cone. `off` is metres right of and above the middle of the way in.
local function draw(image: EditableImage, title: string, metres: number, pace: number, off: Vector2, seconds: number)
	image:DrawRectangle(Vector2.zero, Vector2.new(WIDE, HIGH), GROUND)
	for line = 0, HIGH, 4 do
		image:DrawLine(Vector2.new(0, line), Vector2.new(WIDE, line), Color3.fromRGB(0, 1, 0))
	end
	local function line(x0: number, y0: number, x1: number, y1: number, colour: Color3)
		image:DrawLine(Vector2.new(x0, y0), Vector2.new(x1, y1), colour)
		image:DrawLine(Vector2.new(x0, y0 + 1), Vector2.new(x1, y1 + 1), colour)
	end
	for _, corner in { { 14, 14, 1, 1 }, { WIDE - 14, 14, -1, 1 }, { 14, HIGH - 14, 1, -1 }, { WIDE - 14, HIGH - 14, -1, -1 } } do
		line(corner[1], corner[2], corner[1] + corner[3] * 60, corner[2], GREEN)
		line(corner[1], corner[2], corner[1], corner[2] + corner[4] * 40, GREEN)
	end
	write(image, title, WIDE / 2, 52, 24, PALE, true)
	local cx, cy = WIDE / 2, 172
	for index, radius in { 84, 62, 40 } do
		local last: Vector2? = nil
		for step = 0, 40 do
			local angle = rad(-20 + 220 * step / 40)
			local point = Vector2.new(cx + math.cos(angle) * radius, cy - math.sin(angle) * radius)
			-- Rings are broken into dashes, the outer one turns with the sweep.
			if last ~= nil and (step + (if index == 1 then math.floor(seconds * 6) else index)) % 5 ~= 0 then
				line(last.X, last.Y, point.X, point.Y, if index == 2 then GREEN else DIM)
			end
			last = point
		end
	end
	-- The floor of the approach cone, its bars running towards the eye.
	for lane = -3, 3 do
		line(cx + lane * 7, cy + 26, cx + lane * 34, cy + 92, if math.abs(lane) == 3 then GREEN else DIM)
	end
	for bar = 0, 4 do
		local t = ((bar + (metres * 0.4) % 1 * -1 + 1) / 5) ^ 2
		local wide = 21 + 81 * t
		line(cx - wide, cy + 26 + 66 * t, cx + wide, cy + 26 + 66 * t, DIM)
	end
	local sweep = rad(170 - (seconds * 74) % 170)
	line(cx, cy, cx + math.cos(sweep) * 82, cy - math.sin(sweep) * 82, GREEN)
	-- Where the way in lies, as an angle, so the cross comes to the middle on the way.
	local wide = 420 / math.max(metres, 30)
	local px, py = cx + math.clamp(off.X * wide, -60, 60), cy - math.clamp(off.Y * wide, -60, 60)
	image:DrawRectangle(Vector2.new(px - 11, py - 3), Vector2.new(22, 6), PALE)
	image:DrawRectangle(Vector2.new(px - 3, py - 11), Vector2.new(6, 22), PALE)
	write(image, string.format("%.1f M", metres), 34, 152, 22, PALE, false)
	write(image, string.format("%.2f M/S", pace), 34, 214, 22, PALE, false)
	write(image, string.format("X %+.1f", off.X), WIDE - 146, 152, 22, PALE, false)
	write(image, string.format("Y %+.1f", off.Y), WIDE - 146, 214, 22, PALE, false)
	write(image, string.format("KR-209  LOCK %d", if metres < 45 then 1 else 0), cx, HIGH - 28, 20, GREEN, true)
end

-- A light without a body. It throws no shadow: a light that does draws everything that stands
-- in the film six times over, twice.
local function lamp(parent: Instance, name: string, colour: Color3, brightness: number, range: number, angle: number?): BasePart
	local bulb = Instance.new("Part")
	bulb.Name = name
	bulb.Anchored, bulb.CanCollide, bulb.CanQuery, bulb.CanTouch = true, false, false, false
	bulb.CastShadow = false
	bulb.Visible = false
	bulb.Size = Vector3.one * 0.02
	if angle ~= nil then
		local spot = Instance.new("SpotLight")
		spot.Face = Enum.NormalId.Front
		spot.Color, spot.Brightness, spot.Range, spot.Angle, spot.Shadows = colour, brightness, range, angle, false
		spot.Parent = bulb
	else
		local light = Instance.new("PointLight")
		light.Color, light.Brightness, light.Range, light.Shadows = colour, brightness, range, false
		light.Parent = bulb
	end
	bulb.Parent = parent
	return bulb
end

export type Goods = { Cabin: Stock.Item, Glass: Stock.Item, Left: Stock.Item, Right: Stock.Item, Radar: Stock.Item }

-- The plates of the desk are painted: bare ones show the black windows and no lamp on them.
local DESK = { Metal = Color3.fromRGB(112, 108, 100) }

-- What every cabin is made of, built once.
function Tug.Stock(): Goods
	-- The small machinery on the walls and the roof lies in the dark, so half the detail does.
	local wall = Stock.Make("TugWall", function(batch)
		G.Cover(batch, S.FlatPatch(CFrame.identity, 1.9, 0.72), {
			Scale = 0.36, Density = 0.55, Height = 0.18, Ground = "", Panels = { "Black", "Metal", "Black" }, Blocks = { "Black", "Metal", "Aluminium" },
			Pipes = { "Rubber", "Hose" }, LampChance = 0.1,
		})
	end, { Detail = 0.5, Seed = 65, Paint = DESK })
	local roof = Stock.Make("TugRoof", function(batch)
		G.Cover(batch, S.FlatPatch(CFrame.identity, 1.2, 0.8), {
			Scale = 0.3, Density = 0.6, Height = 0.16, Ground = "", Panels = { "Black", "Metal" }, Blocks = { "Black", "Metal", "Aluminium" },
			Pipes = { "Rubber", "Hose" }, LampChance = 0.5, Lamps = { "LampAmber" },
		})
	end, { Detail = 0.5, Seed = 66, Paint = DESK })
	return {
		Cabin = Stock.Group({
			{ Item = Stock.Make("Tug", cabin, { Detail = 1, Seed = 61, Paint = DESK }), At = CFrame.identity },
			{ Item = wall, At = C(1.195, -0.02, -0.5) * CFrame.Angles(0, -math.pi / 2, 0) },
			{ Item = wall, At = C(-1.195, -0.02, -0.5) * CFrame.Angles(0, math.pi / 2, 0) },
			{ Item = roof, At = C(0, 1.365, -0.28) * CFrame.Angles(rad(90), 0, 0) },
		}),
		Glass = Stock.Make("TugGlass", glass, { Detail = 1, Seed = 62 }),
		Left = Stock.Make("StickLeft", function(batch) stick(batch, "LampAmber") end, { Detail = 1, Seed = 63 }),
		Right = Stock.Make("StickRight", function(batch) stick(batch, "LampGreen") end, { Detail = 1, Seed = 64 }),
		Radar = Stock.Make("Radar", function(batch)
			-- Coordinates of the picture and not metres: it fills the glass once, its first row on top.
			local bag = Mesh.Bag(batch, "LampGreen")
			local first = bag.VertexCount
			for _, corner in { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } } do
				local place = SCREEN * C((corner[1] - 0.5) * 0.53, (0.5 - corner[2]) * 0.3, 0.004)
				Mesh.Vertex(bag, place.Position, place.ZVector, corner[1], corner[2], 0, 0, 0)
			end
			Mesh.Quad(bag, first, first + 1, first + 2, first + 3)
		end),
	}
end

-- Puts one cabin together, once Stock.Finish has made its parts.
function Tug.Build(parent: Instance, goods: Goods): Cabin
	local parts = Stock.Put(goods.Cabin, parent, CFrame.identity)
	for part, frame in Stock.Put(goods.Glass, parent, CFrame.identity) do
		part.CastShadow = false
		parts[part] = frame
	end
	-- Lamps an arm's length from the lens are dim ones, or they burn holes in the picture.
	for part in parts do
		if string.find(part.Name, "LampAmber", 1, true) ~= nil then
			part.EmissiveStrength = 2.2
		end
	end
	local sticks = {
		Left = Stock.Put(goods.Left, parent, CFrame.identity),
		Right = Stock.Put(goods.Right, parent, CFrame.identity),
	}

	local picture = Instance.new("EditableImage")
	picture.Name = "DerelictRadar"
	picture.Parent = ReplicatedStorage
	assert(picture:Resize(WIDE, HIGH), "the radar picture was refused")
	draw(picture, "KR-209 / MOTH 6", 100, 0, Vector2.zero, 0)
	local material = Instance.new("Material")
	material.Name = "DerelictRadar"
	material.EmissiveMap = picture.ContentId
	material.Parent = ReplicatedStorage
	for part, frame in Stock.Put(goods.Radar, parent, CFrame.identity) do
		part.MaterialInstance = material
		part.Color = Color3.fromRGB(4, 8, 6)
		part.EmissiveTint = Color3.new(1, 1, 1)
		part.EmissiveStrength = 1.6
		parts[part] = frame
	end

	-- What lights the sleeves and the desk: the amber box over the glass from above, the radar from
	-- ahead, and over each console the glow of its keys, high enough to spread on the plates.
	local amber = Color3.fromRGB(255, 212, 164)
	parts[lamp(parent, "BrowLamp", Color3.fromRGB(255, 206, 150), 5, 2.6, 80)] = CFrame.lookAt(v3(0, 1.2, -0.66), v3(0, 0.1, -0.36))
	parts[lamp(parent, "RadarGlow", Color3.fromRGB(70, 255, 150), 1.1, 1.5)] = SCREEN * C(0, 0, 0.2)
	for _, side in { -1, 1 } do
		parts[lamp(parent, "KeyGlow", amber, 1.9, 1.7)] = C(side * 0.56, 0.62, -0.4)
	end
	return { Parts = parts, Sticks = sticks, Picture = picture, Last = -1, Shown = true }
end

-- Puts the cabin round the pilot's hips and draws the radar for a moment of a flight.
-- `off` is the port against the way in: x right, y up, z metres still to go.
function Tug.Step(self: Cabin, hips: CFrame, clip: string, seconds: number, title: string, pace: number, off: Vector3)
	for part, frame in self.Parts do
		part.CFrame = hips * frame
	end
	for side, parts in self.Sticks do
		local foot = hips * C(FISTS[side] - v3(0, 0.12, 0)) * Astronaut.Stick(clip, side, seconds)
		for part, frame in parts do
			part.CFrame = foot * frame
		end
	end
	-- A dozen pictures a second is what such a screen gives, and all it costs.
	local tick = math.floor(seconds * 12)
	if tick ~= self.Last then
		self.Last = tick
		draw(self.Picture, title, off.Z, pace, Vector2.new(off.X, off.Y), tick / 12)
	end
end

-- Shows the cabin or hides it where it stands. Its lamps have no body and are only switched.
function Tug.Show(self: Cabin, on: boolean)
	if self.Shown == on then
		return
	end
	self.Shown = on
	Stock.Show(self.Parts, on)
	for _, parts in self.Sticks do
		Stock.Show(parts, on)
	end
end

return Tug
