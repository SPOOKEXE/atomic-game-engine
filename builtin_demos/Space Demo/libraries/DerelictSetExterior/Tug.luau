--!strict
--!native
-- The cabin of the tug MOTH 6, as seen from behind its pilot in shot 4 and by the pilot in shot 5. All of it
-- is built round the pilot's hips, who looks to -Z, so the cabin rides on the frame of the
-- astronaut's cue and the hands stay on the sticks. Nothing is behind the seat but a wall.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local Kit = require(script.Parent.Parent.DerelictKit)
local Mesh = require(script.Parent.Parent.DerelictKit.Mesh)
local Machine = require(script.Parent.Machine)
local Stock = require(script.Parent.Stock)

type Batch = Kit.Batch
local S, G, M = Kit.Shape, Kit.Greeble, Kit.Mark
local v3, C = Vector3.new, CFrame.new
local rad = math.rad

type Tip = (clip: string, side: string, seconds: number) -> CFrame

-- How far the pilot tips a stick, as the astronaut's clips say. Where that library is missing or
-- broken a grey figure sits here, and the sticks stand still.
local function tips(): Tip
	local module = script.Parent.Parent:FindFirstChild("DerelictAstronaut")
	if module ~= nil then
		local loaded, astronaut = pcall(require, module :: any)
		if loaded then
			return astronaut.Stick
		end
		warn(`DerelictSetExterior: the sticks of the tug stand still: {astronaut}`)
	end
	return function()
		return CFrame.identity
	end
end
local tip = tips()

local Tug = {}

-- The distance on the screen, in metres, from which the radar holds on to the port.
Tug.LockAt = 50

-- What bolts, clips and corner plates are of: nothing else in the cabin is copper, so that kit
-- surface is painted gunmetal for them. Bright ones look like snow on the black frame.
local BOLT = "Copper"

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
-- Answers the middle of that side, +Y along the bar.
local function beam(batch: Batch, surface: string, from: Vector3, to: Vector3, wide: number, deep: number, inwards: Vector3): CFrame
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
		S.Screw(batch, BOLT, at * C(x, y, deep / 2 + 0.009), if bolt % 5 == 0 then 0.0095 else 0.0065)
		if bolt % 8 == 1 then
			S.Box(batch, BOLT, at * C(-x, y + 0.02, deep / 2 + 0.012), v3(0.022, 0.03, 0.012), 0.003)
		end
	end
	return at * C(0, 0, deep / 2 + 0.009)
end

-- A slip of paper taped on, with a line or two of a hand on it.
local function note(batch: Batch, paper: string, at: CFrame, width: number, height: number, lines: { string })
	S.Box(batch, paper, at, v3(width, height, 0.0014), 0.0004)
	S.Box(batch, "Aluminium", at * C(0, height / 2 - 0.004, 0.001) * CFrame.Angles(0, 0, rad(3)), v3(width * 0.5, 0.013, 0.0008), 0.0003)
	local patch = S.FlatPatch(at * C(0, 0, 0.0009), width, height)
	for index, line in lines do
		-- A letter is about as wide as it is high.
		local tall = math.min((height - 0.02) / #lines * 0.62, width * 0.9 / #line)
		M.Text(batch, patch, width / 2, height - 0.012 - index * (height - 0.016) / (#lines + 0.5), line, { Height = tall, Ink = "InkBlack" })
	end
end

-- A console: a deep body with a raised rim all round and a dark floor in it, so what stands on the
-- floor lies in the metal and not on it. Answers the floor, which begins `RIM` inside the patch.
local RIM = 0.026
local function console(batch: Batch, patch: Kit.Patch, deep: number): Kit.Patch
	local w, h = patch.Width, patch.Height
	Kit.Piece(batch)
	S.Box(batch, "Metal", patch.At(w / 2, h / 2, -deep / 2), v3(w, h, deep), 0.02)
	for _, bar in { { 0, 0, w, RIM }, { 0, h - RIM, w, h }, { 0, RIM, RIM, h - RIM }, { w - RIM, RIM, w, h - RIM } } do
		Kit.Piece(batch)
		S.Plate(batch, "Metal", patch, bar[1], bar[2], bar[3], bar[4], 0.024, 0.007)
	end
	S.Plate(batch, "Rubber", patch, RIM, RIM, w - RIM, h - RIM, 0.004, 0.001)
	for _, x in { RIM / 2, w - RIM / 2 } do
		for _, y in { RIM / 2, h - RIM / 2 } do
			S.Screw(batch, BOLT, patch.At(x, y, 0.024), 0.0075)
		end
	end
	return G.Part(patch, RIM, RIM, w - RIM, h - RIM, 0.004)
end

-- Large lit keys side by side in a frame of their own: what the eye finds first on a console.
local function bank(batch: Batch, patch: Kit.Patch, u: number, v: number, lit: { boolean }, light: string)
	local wide, high, gap = 0.05, 0.044, 0.008
	local w = #lit * (wide + gap) + gap
	Kit.Piece(batch)
	S.Plate(batch, "Metal", patch, u, v, u + w, v + high + gap * 2, 0.012, 0.004)
	local top = G.Part(patch, u, v, u + w, v + high + gap * 2, 0.012)
	for key, on in lit do
		local x = gap + (key - 1) * (wide + gap)
		S.Plate(batch, "Black", top, x, gap, x + wide, gap + high, 0.003, 0.001)
		S.Plate(batch, if on then light else "Metal", top, x + 0.005, gap + 0.005, x + wide - 0.005, gap + high - 0.005, 0.009, 0.003)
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
		local post = beam(batch, "Black", at(SILL), at(BROW), 0.085, 0.07, middle - at(SILL))
		M.Label(batch, S.FlatPatch(post * C(0, -0.24, 0.004), 0.06, 0.05), 0.03, 0.025, if side < 0 then "A1" else "A2", { Height = 0.022, Plate = "White" })
		for bar = -1, 1 do
			S.Box(batch, if bar == 0 then "Black" else "Yellow", post * C(bar * 0.011, 0.1, 0.004) * CFrame.Angles(0, 0, rad(-28)), v3(0.008, 0.036, 0.003), 0.0008)
		end
		beam(batch, "Black", at(REAR_SILL), at(REAR_BROW), 0.1, 0.08, v3(-side, 0, 0))
		beam(batch, "Black", at(BROW), at(REAR_BROW), 0.09, 0.08, v3(-side, -0.6, 0))
		beam(batch, "Black", at(SILL), at(REAR_SILL), 0.08, 0.09, v3(-side * 0.5, 1, 0))
		-- Corner plates where the bars meet.
		for _, corner in { SILL, BROW } do
			local z = (middle - at(corner)).Unit
			local plate = CFrame.fromMatrix(at(corner) + z * 0.045, Vector3.yAxis:Cross(z).Unit, z:Cross(Vector3.yAxis:Cross(z).Unit), z)
			Kit.Piece(batch)
			S.Box(batch, BOLT, plate, v3(0.14, 0.12, 0.02), 0.006)
			for _, x in { -0.05, 0.05 } do
				for _, y in { -0.04, 0.04 } do
					S.Screw(batch, BOLT, plate * C(x, y, 0.01), 0.008)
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
		local top = console(batch, slope, 0.2)
		bank(batch, top, 0.02, 0.155, { true, true, side > 0 }, "LampAmber")
		dial(batch, top, 0.265, 0.19, 0.028)
		G.Vent(batch, "Metal", G.Part(top, 0.32, 0.145, 0.43, 0.235), 0.01)
		keys(batch, top, 0.03, 0.085, 6, 0.034, { false, true, false, false, side < 0, false }, "LampAmber")
		toggles(batch, top, 0.33, 0.1, 3)
		M.Text(batch, top, 0.1, 0.035, if side < 0 then "PUMPS" else "VALVES", { Height = 0.03, Ink = "InkYellow" })
		M.Text(batch, top, 0.35, 0.035, if side < 0 then "BUS A" else "BUS B", { Height = 0.022, Ink = "InkWhite" })
		-- The block it stands on, down to the floor, and the thick sill that ties it to the frame.
		Kit.Piece(batch)
		S.Box(batch, "Metal", C(side * 0.88, -0.33, -0.76), v3(0.6, 0.58, 0.5), 0.03)
		S.Box(batch, "Black", C(side * 0.575, -0.33, -0.76), v3(0.02, 0.4, 0.38), 0.008)
		local ledge = CFrame.lookAt(v3(side * 1.1, 0.29, -0.5), v3(side * 1.0, 0.29, -1.5))
		Kit.Piece(batch)
		S.Box(batch, "Metal", ledge, v3(0.24, 0.17, 1.6), 0.028)
		for piece = 0, 3 do
			-- Covers with gaps between them, and a clamp over every other gap.
			local at = ledge * C(0, 0.085, 0.58 - piece * 0.385)
			Kit.Piece(batch)
			S.Box(batch, "Metal", at, v3(0.2, 0.024, 0.36), 0.009)
			S.Box(batch, "Metal", at * C(-side * 0.123, -0.08, 0), v3(0.018, 0.11, 0.33), 0.007)
			if piece % 2 == 0 then
				S.Box(batch, BOLT, at * C(-side * 0.08, 0.004, -0.19), v3(0.075, 0.04, 0.045), 0.008)
				S.Screw(batch, "Aluminium", at * C(-side * 0.08, 0.024, -0.19) * CFrame.Angles(rad(-90), 0, 0), 0.008)
			end
		end
		-- A bed roll under the window, held by two straps, and a pad on the shelf.
		Kit.Piece(batch)
		local roll = C(side * 1.06, 0.06, -0.3) * CFrame.Angles(rad(90), 0, 0)
		S.Cylinder(batch, "Cloth", roll, 0.081, 0.56, { Sides = 14, Bevel = 0.03 })
		for _, strap in { -0.17, 0.17 } do
			S.Cylinder(batch, "Orange", roll * C(0, strap, 0), 0.085, 0.032, { Sides = 14 })
			S.Box(batch, "Aluminium", roll * C(-side * 0.086, strap, 0), v3(0.008, 0.042, 0.04), 0.002)
		end
		S.Box(batch, "Cloth", C(side * 0.62, -0.012, 0.33), v3(0.25, 0.05, 0.4), 0.02)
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
		S.Box(batch, "Metal", C(foot - v3(0, 0.29, 0)), v3(0.24, 0.32, 0.28), 0.028)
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
		S.Box(batch, BOLT, C(-0.84 + tag * 0.28, 0.31, -0.945), v3(0.03, 0.05, 0.012), 0.003)
	end
	S.Box(batch, "Metal", SCREEN * C(0, 0, -0.11), v3(0.66, 0.42, 0.2), 0.026)
	S.Box(batch, "Metal", SCREEN * C(0, 0.225, -0.05), v3(0.64, 0.05, 0.16), 0.01)
	local bezel = S.FlatPatch(SCREEN * C(0, 0, -0.012), 0.6, 0.37)
	for _, strip in { { 0, 0, 0.6, 0.035 }, { 0, 0.335, 0.6, 0.37 }, { 0, 0.035, 0.035, 0.335 }, { 0.565, 0.035, 0.6, 0.335 } } do
		Kit.Piece(batch)
		S.Plate(batch, "Black", bezel, strip[1], strip[2], strip[3], strip[4], 0.03, 0.006)
	end
	for _, x in { 0.018, 0.582 } do
		for _, y in { 0.018, 0.185, 0.352 } do
			S.Screw(batch, BOLT, bezel.At(x, y, 0.03), 0.007)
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
		local plate = console(batch, panel, 0.14)
		bank(batch, plate, 0.012, 0.232, { side < 0, true }, "LampAmber")
		keys(batch, plate, 0.02, 0.182, 2, 0.036, { false, side > 0 }, "LampAmber")
		dial(batch, plate, 0.074, 0.128, 0.03)
		toggles(batch, plate, 0.032, 0.066, 3)
		M.Text(batch, plate, 0.074, 0.02, if side < 0 then "TRIM" else "RCS", { Height = 0.022, Ink = "InkWhite" })
		-- Between it and the console a junction box shows, and all that is plugged into it.
		Kit.Piece(batch)
		S.Box(batch, "Metal", C(side * 0.69, 0.2, -1.03), v3(0.3, 0.17, 0.06), 0.012)
		M.Label(batch, S.FlatPatch(C(side * 0.735, 0.255, -0.999), 0.24, 0.05), 0.12, 0.025, if side < 0 then "SEAL VISOR" else "VENT FIRST", { Height = 0.02, Plate = "Red", Ink = "InkWhite" })
		for plug = 0, 4 do
			local from = v3(side * (0.585 + plug * 0.052), 0.155 + plug % 2 * 0.045, -1)
			S.Cylinder(batch, "Aluminium", C(from) * CFrame.Angles(rad(90), 0, 0), 0.017, 0.03, { Sides = 10 })
			local low = v3(from.X + side * random:NextNumber(-0.06, 0.05), 0.11 - plug % 3 * 0.03, -0.9 + random:NextNumber(-0.02, 0.03))
			S.Cable(batch, ({ "Rubber", "Orange", "Rubber", "Copper", "Red" })[plug + 1], { from, from + v3(0, 0, 0.05), low, v3(side * (0.47 + plug * 0.1), -0.1, -0.9) }, 0.0065 + plug % 3 * 0.002)
		end
		-- The hood wing over it, as wide as the sill.
		local wing = C(side * 0.72, 0.37, -1.02) * CFrame.Angles(0, side * rad(-24), side * rad(-7))
		S.Box(batch, "Metal", wing, v3(0.72, 0.042, 0.2), 0.012)
		for _, x in { -0.27, 0.06, 0.29 } do
			S.Box(batch, BOLT, wing * C(x, 0.006, 0.098), v3(0.036, 0.062, 0.024), 0.006)
		end
	end
	-- Under the radar: the row of lettered keys and the trim wheel, then the knee wall.
	local low = face(v3(0, -0.04, -0.79), v3(0, 0.36, 1), Vector3.yAxis, 0.64, 0.14)
	Kit.Piece(batch)
	local strip = console(batch, low, 0.12)
	keys(batch, strip, 0.02, 0.022, 7, 0.046, { true, false, false, true, false, false, true }, "LampAmber")
	dial(batch, strip, 0.53, 0.044, 0.034)
	Kit.Piece(batch)
	S.Box(batch, "Black", C(0, -0.32, -0.95), v3(1.5, 0.5, 0.2), 0.02)
	-- A fire bottle in two clamps under the keys.
	Kit.Piece(batch)
	S.Cylinder(batch, "Red", C(0.02, -0.19, -0.8) * CFrame.Angles(0, 0, rad(90)), 0.042, 0.3, { Sides = 18, Bevel = 0.018 })
	S.Cylinder(batch, "Aluminium", C(-0.15, -0.19, -0.8) * CFrame.Angles(0, 0, rad(90)), 0.016, 0.05, { Sides = 10 })
	for _, x in { -0.06, 0.1 } do
		S.Cylinder(batch, "Metal", C(x, -0.19, -0.8) * CFrame.Angles(0, 0, rad(90)), 0.046, 0.022, { Sides = 18 })
	end
	S.Cable(batch, "Hose", { v3(-0.62, -0.12, -0.84), v3(-0.36, -0.27, -0.8), v3(-0.17, -0.2, -0.8) }, 0.014)
	-- The nose behind it all, up to the sill.
	S.Box(batch, "Black", C(0, -0.13, -1.4), v3(2.5, 1, 0.08), 0.02)
	S.Box(batch, "Black", C(0, -0.62, -0.4), v3(2.5, 0.08, 2.2), 0.02)
	-- The seat: a frame, a cushion back and two straps.
	Kit.Piece(batch)
	S.Box(batch, "Cloth", C(0, -0.13, 0.02), v3(0.5, 0.1, 0.5), 0.035)
	S.Box(batch, "Black", C(0, 0.26, 0.42) * CFrame.Angles(rad(8), 0, 0), v3(0.46, 0.86, 0.09), 0.03)
	for _, x in { -0.24, 0.24 } do
		S.Pipe(batch, "Aluminium", { v3(x, -0.4, 0.34), v3(x, 0.2, 0.38), v3(x, 0.72, 0.48) }, 0.018, { Bend = 0.1 })
	end
	S.Box(batch, "Black", C(0, 0.4, 1.15), v3(2.6, 2.2, 0.1), 0.03)
	-- Notes the crew left on the hood and the frame.
	Kit.Piece(batch)
	note(batch, "White", C(-0.62, 0.393, -1.03) * CFrame.Angles(rad(-72), 0, rad(24)) * CFrame.Angles(0, 0, rad(-9)), 0.15, 0.085, { "PORT IS OPEN", "GO SLOW" })
	note(batch, "Yellow", C(0.38, 0.468, -0.985) * CFrame.Angles(rad(-15), 0, rad(4)), 0.085, 0.06, { "10 LEFT" })
	note(batch, "White", C(0.8, 0.385, -0.985) * CFrame.Angles(rad(-72), 0, rad(-24)) * CFrame.Angles(0, 0, rad(6)), 0.13, 0.07, { "CHECK SEAL", "TWICE" })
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
	Radar: Radar,
	Last: number,
	Shown: boolean,
}

-- A pixel is four bytes of linear light, red first, so what looks half as bright is a fifth.
local function ink(red: number, green: number, blue: number): number
	return red + green * 0x100 + blue * 0x10000 + 0xFF000000
end
local GREEN, PALE, DIM = ink(6, 205, 84), ink(150, 255, 190), ink(1, 58, 24)
local GROUND = ink(0, 1, 0)

type Canvas = { Pixels: buffer, Wide: number, High: number }

local function canvas(wide: number, high: number): Canvas
	local pixels = buffer.create(wide * high * 4)
	for at = 0, wide - 1 do
		buffer.writeu32(pixels, at * 4, GROUND)
	end
	-- The other rows are the first one again, as a copy costs next to nothing.
	for row = 1, high - 1 do
		buffer.copy(pixels, row * wide * 4, pixels, 0, wide * 4)
	end
	return { Pixels = pixels, Wide = wide, High = high }
end

-- A line with round ends, `half` pixels to either side. The brighter of two lines wins where
-- they cross, by the green of them, as nothing here is without it.
local function line(on: Canvas, x0: number, y0: number, x1: number, y1: number, half: number, colour: number)
	local red, green, blue = colour % 0x100, colour // 0x100 % 0x100, colour // 0x10000 % 0x100
	local pixels, wide = on.Pixels, on.Wide
	local dx, dy = x1 - x0, y1 - y0
	local long = math.max(dx * dx + dy * dy, 1e-6)
	local reach = half + 0.5
	for y = math.max(math.floor(math.min(y0, y1) - reach), 0), math.min(math.ceil(math.max(y0, y1) + reach), on.High - 1) do
		-- Only the stretch of the row that the line can touch, or a slanted one costs its whole box.
		local from, to = math.min(x0, x1), math.max(x0, x1)
		if math.abs(dy) > 1e-3 then
			local a = x0 + dx * math.clamp((y - reach - y0) / dy, 0, 1)
			local b = x0 + dx * math.clamp((y + reach - y0) / dy, 0, 1)
			from = math.min(a, b)
			to = math.max(a, b)
		end
		for x = math.max(math.floor(from - reach), 0), math.min(math.ceil(to + reach), wide - 1) do
			local t = math.clamp(((x - x0) * dx + (y - y0) * dy) / long, 0, 1)
			local ox, oy = x - x0 - dx * t, y - y0 - dy * t
			local cover = math.min(reach - math.sqrt(ox * ox + oy * oy), 1)
			if cover > 0 then
				local at = (y * wide + x) * 4
				if green * cover > buffer.readu8(pixels, at + 1) then
					buffer.writeu32(pixels, at, ink(red * cover // 1, green * cover // 1, blue * cover // 1))
				end
			end
		end
	end
end

-- Letters that were written once, each on a small canvas of its own. The numbers change with
-- every picture, and to copy a digit costs a tenth of drawing it.
local tiles: { [string]: Canvas & { Step: number } } = {}

local function tile(letter: string, height: number, half: number, colour: number)
	local key = `{letter} {height} {colour}`
	local known = tiles[key]
	if known == nil then
		local strokes, width = M.Strokes(letter, height)
		local rim = math.ceil(half) + 1
		local on = canvas(math.ceil(width) + rim * 2, height + rim * 2)
		for _, stroke in strokes do
			for index = 1, #stroke - 1 do
				local a, b = stroke[index], stroke[index + 1]
				line(on, rim + a.X, rim + height - a.Y, rim + b.X, rim + height - b.Y, half, colour)
			end
		end
		-- Two letters are as wide as both and the gap between them.
		local _, pair = M.Strokes(letter .. letter, height)
		known = { Pixels = on.Pixels, Wide = on.Wide, High = on.High, Step = pair - width }
		tiles[key] = known
	end
	return known
end

-- Letters round a middle, with their feet at `y`.
local function write(on: Canvas, text: string, x: number, y: number, height: number, half: number, colour: number)
	local _, width = M.Strokes(text, height)
	local rim = math.ceil(half) + 1
	local left, top = x - width / 2 - rim, y - height - rim
	for index = 1, #text do
		local letter = tile(string.sub(text, index, index), height, half, colour)
		for row = 0, letter.High - 1 do
			buffer.copy(on.Pixels, ((top + row) * WIDE + left // 1) * 4, letter.Pixels, row * letter.Wide * 4, letter.Wide * 4)
		end
		left += letter.Step
	end
end

-- The middle of the scope and of the columns beside it.
local CX, CY, SIDE = WIDE / 2, 168, 102

-- What stays on the screen for a whole flight, so it is drawn once: frame, title, rings, units.
local function ground(title: string): Canvas
	local on = canvas(WIDE, HIGH)
	for _, corner in { { 14, 14, 1, 1 }, { WIDE - 14, 14, -1, 1 }, { 14, HIGH - 14, 1, -1 }, { WIDE - 14, HIGH - 14, -1, -1 } } do
		line(on, corner[1], corner[2], corner[1] + corner[3] * 34, corner[2], 1.6, GREEN)
		line(on, corner[1], corner[2], corner[1], corner[2] + corner[4] * 30, 1.6, GREEN)
	end
	write(on, title, CX, 56, 32, 1.8, PALE)
	for index, radius in { 86, 62, 38 } :: { number } do
		for step = 0, 39 do
			-- Rings are broken into dashes.
			if (step + index) % 5 ~= 0 then
				local a, b = rad(-20 + 5.5 * step), rad(-14.5 + 5.5 * step)
				line(on, CX + math.cos(a) * radius, CY - math.sin(a) * radius, CX + math.cos(b) * radius, CY - math.sin(b) * radius, 1.7, GREEN)
			end
		end
	end
	-- The floor of the approach cone.
	for lane = -3, 3 do
		line(on, CX + lane * 7, CY + 26, CX + lane * 32, CY + 92, 1.4, if math.abs(lane) == 3 then GREEN else DIM)
	end
	write(on, "M", SIDE, 200, 28, 1.6, GREEN)
	write(on, "M/S", WIDE - SIDE, 200, 28, 1.6, GREEN)
	return on
end

local BAR = buffer.create(96 * 8)
for at = 0, 96 * 2 - 1 do
	buffer.writeu32(BAR, at * 4, DIM)
end

type Radar = { Image: EditableImage, Ground: Canvas, Shown: Canvas }

-- What the radar shows: how far the port is, how fast the tug goes, and where it sits in the
-- approach cone. `off` is metres right of and above the middle of the way in. All of it goes
-- to the image in one piece, as each call to draw into one costs as much as hundreds of pixels.
local function draw(radar: Radar, metres: number, pace: number, off: Vector2, seconds: number)
	local on = radar.Shown
	buffer.copy(on.Pixels, 0, radar.Ground.Pixels)
	-- The bars of the floor run towards the eye.
	for bar = 0, 4 do
		local t = ((bar + (metres * 0.4) % 1 * -1 + 1) / 5) ^ 2
		local wide = (21 + 75 * t) // 1
		for row = 0, 2 do
			buffer.copy(on.Pixels, (((CY + 25 + 66 * t) // 1 + row) * WIDE + CX - wide) * 4, BAR, 0, wide * 8)
		end
	end
	local sweep = rad(170 - (seconds * 74) % 170)
	line(on, CX, CY, CX + math.cos(sweep) * 84, CY - math.sin(sweep) * 84, 1.7, GREEN)
	-- Where the way in lies, as an angle, so the cross comes to the middle on the way.
	local tilt = 420 / math.max(metres, 30)
	local px, py = CX + math.clamp(off.X * tilt, -60, 60), CY - math.clamp(off.Y * tilt, -60, 60)
	line(on, px - 11, py, px + 11, py, 3, PALE)
	line(on, px, py - 11, px, py + 11, 3, PALE)
	-- The two numbers that are read from across the cabin.
	write(on, string.format("%.0f", metres), SIDE, 156, 62, 4.2, PALE)
	write(on, string.format("%.1f", pace), WIDE - SIDE, 156, 62, 4.2, PALE)
	write(on, string.format("X %+.1f", off.X), SIDE, 256, 29, 1.7, PALE)
	write(on, string.format("Y %+.1f", off.Y), WIDE - SIDE, 256, 29, 1.7, PALE)
	-- The port takes hold of the tug two seconds into shot 5, and the line lights up.
	local locked = metres < Tug.LockAt
	write(on, string.format("KR-209  LOCK %d", if locked then 1 else 0), CX, HIGH - 24, 32, 1.8, if locked then PALE else GREEN)
	radar.Image:FromBuffer(on.Pixels)
end

-- A lamp of the cabin's own, as the part that carries it. It throws no shadow: one with a
-- shadow makes the card draw all that stands in the film twice for each side it has.
local function lamp(parent: Instance, name: string, colour: Color3, brightness: number, range: number, angle: number?): BasePart
	return Kit.Lamp(parent, CFrame.identity, colour, brightness, range, { Angle = angle, Name = name }).Parent :: BasePart
end

export type Goods = { Cabin: Stock.Item, Sides: Stock.Item, Glass: Stock.Item, Left: Stock.Item, Right: Stock.Item, Radar: Stock.Item }

-- The plates of the desk are painted: bare ones show the black windows and no lamp on them.
local DESK = { Metal = Stock.Shade(88, 86, 82), Aluminium = Stock.Shade(126, 122, 114), Black = Stock.Shade(58, 56, 54), [BOLT] = Stock.Shade(122, 119, 113), White = Stock.Shade(196, 191, 180), Yellow = Stock.Shade(214, 158, 44) }
-- The walls have one dark grey: pale plates between black ones are a chequer beside the pilot.
local WALL = { Metal = Stock.Shade(76, 74, 71), Aluminium = Stock.Shade(98, 95, 90), Black = Stock.Shade(66, 64, 61), White = Stock.Shade(186, 181, 170), Yellow = Stock.Shade(206, 152, 44) }

-- What is screwed to both side walls. Only the lens behind the pilot sees them so near that bare
-- covers are flat sheets: on the left they stand upright under the sill, on the right it looks down.
local function sides(batch: Batch)
	-- The covers of the left ledge, from the seat forward: their middle, 33 by 11 cm.
	local function upright(piece: number): Kit.Patch
		local ledge = CFrame.lookAt(v3(-1.1, 0.29, -0.5), v3(-1.0, 0.29, -1.5))
		local at = ledge * C(0.132, 0.005, 0.58 - piece * 0.385)
		return face(at.Position, at.XVector, Vector3.yAxis, 0.33, 0.11)
	end
	local near, far = upright(0), upright(1)
	S.Panel(batch, "Aluminium", near.At(0.225, 0.055, 0), 0.17, 0.088, { Depth = 0.007, Screws = 0.07, ScrewSize = 0.0045 })
	G.Vent(batch, "Metal", G.Part(near, 0.165, 0.024, 0.225, 0.086, 0.007), 0.007)
	M.Label(batch, G.Part(near, 0, 0, near.Width, near.Height, 0.007), 0.268, 0.066, "AIR 2", { Height = 0.012, Plate = "White" })
	S.Plate(batch, "LampAmber", near, 0.25, 0.028, 0.285, 0.038, 0.01, 0.002)
	S.Panel(batch, "Metal", near.At(0.07, 0.055, 0), 0.1, 0.088, { Depth = 0.012, Screws = 0.08, ScrewSize = 0.0045 })
	toggles(batch, G.Part(near, 0, 0, near.Width, near.Height, 0.012), 0.05, 0.055, 2)
	-- A grab rail on two feet.
	Kit.Piece(batch)
	S.Pipe(batch, "Aluminium", { far.At(0.05, 0.055, 0).Position, far.At(0.05, 0.055, 0.04).Position, far.At(0.28, 0.055, 0.04).Position, far.At(0.28, 0.055, 0).Position }, 0.009, { Bend = 0.018, Sides = 10 })
	for _, u in { 0.05, 0.28 } do
		S.Plate(batch, "Metal", far, u - 0.022, 0.03, u + 0.022, 0.08, 0.006, 0.002)
		S.Screw(batch, BOLT, far.At(u, 0.038, 0.006), 0.004)
		S.Screw(batch, BOLT, far.At(u, 0.072, 0.006), 0.004)
	end
	-- Under the ledge: two lines on clamps, and a box they end in.
	for index, line in { { 0.17, 0.011, "Aluminium" }, { 0.135, 0.008, "Hose" } } :: { { any } } do
		Kit.Piece(batch)
		S.Pipe(batch, line[3], { v3(-1.125, line[1], 0.36), v3(-1.125, line[1], -0.5) }, line[2], { Sides = 10 })
		for clamp = 0, 3 do
			S.Box(batch, "Metal", C(-1.13, line[1], 0.28 - clamp * 0.17 - index * 0.02), v3(0.035, line[2] * 2 + 0.012, 0.018), 0.003)
		end
	end
	local box = face(v3(-1.115, 0.02, 0.16), Vector3.xAxis, Vector3.yAxis, 0.26, 0.17)
	Kit.Piece(batch)
	S.Box(batch, "Metal", box.At(0.13, 0.085, -0.03), v3(0.26, 0.17, 0.06), 0.008)
	S.Panel(batch, "Aluminium", box.At(0.13, 0.085, 0), 0.22, 0.13, { Depth = 0.006, Screws = 0.1, ScrewSize = 0.005 })
	M.Label(batch, G.Part(box, 0, 0, box.Width, box.Height, 0.006), 0.13, 0.12, "HEATER", { Height = 0.014, Plate = "White" })
	G.Vent(batch, "Metal", G.Part(box, 0.07, 0.03, 0.19, 0.09, 0.006), 0.006)

	-- The covers on top of the right ledge, seen from above with the nose of the tug up.
	local function flat(piece: number): Kit.Patch
		local ledge = CFrame.lookAt(v3(1.1, 0.29, -0.5), v3(1.0, 0.29, -1.5))
		return face((ledge * C(0, 0.097, 0.58 - piece * 0.385)).Position, Vector3.yAxis, ledge.LookVector, 0.2, 0.36)
	end
	local mid, front = flat(1), flat(2)
	-- The bar of the window hides the outer half of them.
	S.Panel(batch, "Aluminium", mid.At(0.05, 0.19, 0), 0.084, 0.27, { Depth = 0.007, Screws = 0.12, ScrewSize = 0.0045 })
	local lid = G.Part(mid, 0.008, 0.055, 0.092, 0.325, 0.007)
	M.Label(batch, lid, 0.03, 0.225, "F 3", { Height = 0.011, Plate = "White" })
	for fuse = 0, 2 do
		Kit.Piece(batch)
		S.Plate(batch, "Black", lid, 0.016, 0.175 - fuse * 0.03, 0.068, 0.198 - fuse * 0.03, 0.013, 0.003)
		S.Plate(batch, if fuse == 1 then "LampAmber" else "White", lid, 0.054, 0.18 - fuse * 0.03, 0.061, 0.193 - fuse * 0.03, 0.0145, 0.0006)
	end
	G.Vent(batch, "Metal", G.Part(lid, 0.012, 0.03, 0.072, 0.1), 0.007)
	S.Panel(batch, "Metal", front.At(0.05, 0.16, 0), 0.084, 0.2, { Depth = 0.01, Screws = 0.09, ScrewSize = 0.0045 })
	S.Plate(batch, "Yellow", front, 0.012, 0.2, 0.088, 0.21, 0.0115, 0.001)
	S.Pipe(batch, "Aluminium", { front.At(0.05, 0.09, 0.01).Position, front.At(0.05, 0.09, 0.035).Position, front.At(0.05, 0.18, 0.035).Position, front.At(0.05, 0.18, 0.01).Position }, 0.006, { Bend = 0.012, Sides = 8 })
	-- A plate on the bar itself, between its bolts.
	local bar = face(v3(1.083, 0.45, -0.4), v3(-0.44, 0.9, 0.04), -Vector3.zAxis, 0.056, 0.2)
	S.Panel(batch, "Aluminium", bar.At(0.028, 0.1, 0), 0.056, 0.2, { Depth = 0.008, Screws = 0.16, ScrewSize = 0.004 })
	local cover = G.Part(bar, 0, 0, 0.056, 0.2, 0.008)
	M.Label(batch, cover, 0.028, 0.14, "W 2", { Height = 0.012, Plate = "White" })
	for slot = 0, 3 do
		S.Plate(batch, "Black", cover, 0.012, 0.04 + slot * 0.016, 0.044, 0.048 + slot * 0.016, 0.003, 0.001)
	end
end

-- What every cabin is made of, built once.
function Tug.Stock(): Goods
	-- The small machinery on the walls and the roof lies in the dark, so half the detail does.
	local wall = Stock.Make("TugWall", function(batch)
		G.Cover(batch, S.FlatPatch(CFrame.identity, 1.9, 0.72), {
			Scale = 0.5, Density = 0.3, Height = 0.14, Ground = "", Panels = { "Metal" }, Blocks = { "Metal", "Metal", "Aluminium" },
			Pipes = { "Rubber", "Hose" }, LampChance = 0.1, Lamps = { "LampAmber" },
		})
	end, { Detail = 0.5, Seed = 65, Near = true, Paint = WALL })
	local roof = Stock.Make("TugRoof", function(batch)
		-- Two flat boxes strapped to it, and the lines that feed them. All of it is
		-- flat, for shot 4 looks out under it: X is right, Y back to the seat, Z down.
		for _, box in { { -0.34, -0.1, 0.38, 0.2, "CABIN AIR" }, { 0.13, -0.14, 0.32, 0.17, "BREAKERS 3A" } } :: { { any } } do
			local at, wide, deep = C(box[1], box[2], 0.026), box[3], box[4]
			Kit.Piece(batch)
			S.Box(batch, "Metal", at, v3(wide, deep, 0.052), 0.008)
			S.Panel(batch, "Black", at * C(0, 0, 0.026), wide - 0.05, deep - 0.05, { Depth = 0.006, Screws = 0.09, ScrewSize = 0.005 })
			-- On the side that the lens sees.
			local back = CFrame.fromMatrix(at:PointToWorldSpace(v3(0, deep / 2, 0)), Vector3.xAxis, -Vector3.zAxis, Vector3.yAxis)
			M.Label(batch, S.FlatPatch(back, wide, 0.05), wide * 0.5, 0.025, box[5], { Height = 0.015, Plate = "White" })
			for _, side in { -1, 1 } do
				Kit.Piece(batch)
				S.Box(batch, "Rubber", at * C(side * wide * 0.38, 0, 0.002), v3(0.024, deep + 0.014, 0.062), 0.003)
				S.Box(batch, "Aluminium", at * C(side * wide * 0.38, deep * 0.2, 0.035), v3(0.034, 0.026, 0.008), 0.002)
			end
		end
		for _, x in { 0.08, 0.15 } do
			S.Box(batch, "LampAmber", C(x, -0.19, 0.06), v3(0.05, 0.018, 0.006), 0.002)
		end
		for index, line in { { -0.25, 0.013, "Hose" }, { -0.285, 0.008, "Rubber" }, { -0.31, 0.008, "Copper" }, { -0.345, 0.014, "Metal" } } :: { { any } } do
			Kit.Piece(batch)
			S.Pipe(batch, line[3], { v3(-0.58, line[1], 0.02), v3(0.2, line[1], 0.02), v3(0.3, line[1] - 0.05, 0.02), v3(0.58, line[1] - 0.05, 0.02) }, line[2], { Bend = 0.04 })
		end
		for _, x in { -0.5, -0.2, 0.1, 0.48 } do
			Kit.Piece(batch)
			S.Box(batch, "Metal", C(x, if x < 0.2 then -0.298 else -0.348, 0.022), v3(0.022, 0.14, 0.04), 0.004)
		end
	end, { Detail = 0.5, Seed = 66, Near = true, Paint = WALL })
	return {
		Cabin = Stock.Group({
			{ Item = Stock.Make("Tug", cabin, { Detail = 1, Seed = 61, Near = true, Paint = DESK }), At = CFrame.identity },
			{ Item = wall, At = C(1.195, -0.02, -0.5) * CFrame.Angles(0, -math.pi / 2, 0) },
			{ Item = wall, At = C(-1.195, -0.02, -0.5) * CFrame.Angles(0, math.pi / 2, 0) },
			{ Item = roof, At = C(0, 1.365, -0.28) * CFrame.Angles(rad(90), 0, 0) },
		}),
		Sides = Stock.Make("TugSides", sides, { Detail = 1, Seed = 67, Near = true, Paint = DESK }),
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

-- The kit's glass with the dust of years on it: a copy, so that no other pane gets it.
local dust: Material? = nil
local function dusty(clean: Material): Material
	if dust == nil then
		local copy = clean:Clone() :: Material
		copy.Name = "DerelictGlassTug"
		copy:SetMaterialParameter("dirt", 0.3)
		copy.Parent = ReplicatedStorage
		dust = copy
	end
	return dust :: Material
end

-- Puts one cabin together, once Stock.Finish has made its parts. `title` heads its radar, and
-- `outside` says that the lens is not in the pilot's helmet but sees it.
function Tug.Build(parent: Instance, goods: Goods, title: string, outside: boolean): Cabin
	local parts = Stock.Put(goods.Cabin, parent, CFrame.identity)
	for part, frame in Stock.Put(goods.Glass, parent, CFrame.identity) do
		part.CastShadow = false
		part.MaterialInstance = dusty(part.MaterialInstance :: Material)
		parts[part] = frame
	end
	if outside then
		for part, frame in Stock.Put(goods.Sides, parent, CFrame.identity) do
			parts[part] = frame
		end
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
	local radar = { Image = picture, Ground = ground(title), Shown = canvas(WIDE, HIGH) }
	draw(radar, 100, 0, Vector2.zero, 0)
	local material = Instance.new("Material")
	material.Name = "DerelictRadar"
	material.EmissiveMap = picture.ContentId
	material.Parent = ReplicatedStorage
	for part, frame in Stock.Put(goods.Radar, parent, CFrame.identity) do
		part.MaterialInstance = material
		part.Color = Color3.new()
		part.EmissiveTint = Color3.new(1, 1, 1)
		part.EmissiveStrength = 3
		parts[part] = frame
	end

	-- What lights the sleeves and the desk: the amber box over the glass from above, the radar from
	-- ahead, and over each console the glow of its keys, high enough to spread on the plates. The
	-- radar's is a cone out of the glass: one that hangs before it would light the black of it,
	-- and a wider one ends in a green patch on the beam over the window.
	local amber = Color3.fromRGB(255, 212, 164)
	parts[lamp(parent, "BrowLamp", Color3.fromRGB(255, 206, 150), 3, 2.6, 80)] = CFrame.lookAt(v3(0, 1.2, -0.66), v3(0, 0.1, -0.36))
	parts[lamp(parent, "RadarGlow", Color3.fromRGB(70, 255, 150), 2.4, 1.7, 108)] = SCREEN * C(0, 0, 0.03) * CFrame.Angles(0, math.pi, 0)
	-- These are cones that look down: the pane leans over the desk, and a pilot saw two lamps that
	-- shine all round as white dots in it, out in front of the port.
	for _, side in { -1, 1 } do
		parts[lamp(parent, "KeyGlow", amber, 1.2, 1.7, 150)] = C(side * 0.56, 0.62, -0.4) * CFrame.Angles(rad(-90), 0, 0)
	end
	if outside then
		-- What the right console throws up at the helmet, whose near half is a black hole without it.
		local at = v3(0.74, 0.66, -0.1)
		parts[lamp(parent, "DeskGlow", amber, 0.26, 1.6, 100)] = CFrame.lookAt(at, v3(0, 0.8, 0.06))
	end
	return { Parts = parts, Sticks = sticks, Radar = radar, Last = -1, Shown = true }
end

-- Puts the cabin round the pilot's hips and draws the radar for a moment of a flight.
-- `off` is the port against the way in: x right, y up, z metres still to go.
function Tug.Step(self: Cabin, hips: CFrame, clip: string, seconds: number, pace: number, off: Vector3)
	for part, frame in self.Parts do
		part.CFrame = hips * frame
	end
	if self.Shown then
		Machine.Screen(hips * SCREEN, 0.15)
	end
	for side, parts in self.Sticks do
		local foot = hips * C(FISTS[side] - v3(0, 0.12, 0)) * tip(clip, side, seconds)
		for part, frame in parts do
			part.CFrame = foot * frame
		end
	end
	-- Eight pictures a second is what such a screen gives, and nearly all this step costs.
	local tick = math.floor(seconds * 8)
	if tick ~= self.Last then
		self.Last = tick
		draw(self.Radar, off.Z, pace, Vector2.new(off.X, off.Y), tick / 8)
	end
end

-- Shows the cabin or hides it where it stands. Its lamps go with it.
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
