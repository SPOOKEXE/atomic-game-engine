--!strict
-- Everything in the cabin that stays where it is: dash, pillars, roof, cage, doors, floor, seats, switches.

local Builder = require(script.Parent.Builder)
local Letters = require(script.Parent.Letters)
local Shaders = require(script.Parent.Shaders)
local Slots = require(script.Parent.Slots)
local Shape = require(script.Parent.Parent.RallyBody.Shape)

local K = Shaders.Materials
local Interior = {}

local function V(x: number, y: number, z: number): Vector3
	return Vector3.new(x, y, z)
end

-- A point of the windscreen: `across` -1 to 1 between its sides, `up` 0 at its foot to 1, `inward` metres into the
-- cabin.
local function OnGlass(across: number, up: number, inward: number): Vector3
	local at = Shape.Windscreen(across, up)
	local right, above = Shape.Windscreen(across + 0.02, up) - at, Shape.Windscreen(across, up + 0.02) - at
	local normal = vector.normalize(vector.cross(right, above))
	return V(at.x + normal.x * inward, at.y + normal.y * inward, at.z + normal.z * inward)
end

-- The roof's lining, this far under the body's skin, and the inner face of its sides.
local UNDER = 0.025
local function Ceiling(x: number, z: number): Vector3
	return V(x, Shape.Roof(math.clamp(x, -0.63, 0.63), z).y - UNDER, z)
end
local function Side(s: number, z: number, y: number): Vector3
	return V(s * (Shape.CabinSide(z, y).x - 0.022), y, z)
end

-- How far apart two surfaces have to lie, in metres. The engine places every corner in the world's own numbers, which are
-- off by some tenths of a millimetre a kilometre out: anything closer flickers there.
local APART = 0.0022

-- The black band round the glass and the rubber that ends it, with the round corners of the opening.
local function Band(builder: Builder.Builder)
	local lean = vector.magnitude(Shape.ScreenHead - Shape.ScreenFoot) -- metres from its foot to its head
	local low, high, side = 0.045, 0, 0.955
	for _, corner in Shape.WindscreenOpening do
		high = math.max(high, corner.Y)
	end
	local corner = 0.085 -- metres
	-- Round the opening: each corner's arc, then the straight side to the next one in steps, as the glass is curved.
	local outline: { { number } } = {}
	local signs = { { 1, 1 }, { -1, 1 }, { -1, -1 }, { 1, -1 } }
	for turn, sign in signs do
		local from = (turn - 1) * math.pi / 2
		for step = 0, 13 do
			table.insert(outline, { sign[1], sign[2], from + step / 13 * math.pi / 2 })
		end
		local after = signs[turn % 4 + 1]
		local steps = if turn % 2 == 1 then 40 else 20
		for step = 1, steps - 1 do
			local share = step / steps
			table.insert(outline, { sign[1] + (after[1] - sign[1]) * share, sign[2] + (after[2] - sign[2]) * share, from + math.pi / 2 })
		end
	end
	-- A point of the opening's edge, `grow` metres further out.
	local function Around(index: number, grow: number, inward: number): Vector3
		local piece = outline[(index - 1) % #outline + 1]
		local halfX, halfY = side * 0.66, (high - low) / 2 * lean
		local px = piece[1] * (halfX - corner) + math.cos(piece[3]) * (corner + grow)
		local py = piece[2] * (halfY - corner) + math.sin(piece[3]) * (corner + grow)
		local up = (low + high) / 2 + py / lean
		return OnGlass(px / 0.66, up, inward)
	end
	-- One soft rubber lip: from the glass over its round front to the wall, wide enough to stay whole from the camera.
	-- Behind its front it stays 27 mm off the glass: the water pass paints its drops on whatever stands less than 30 mm
	-- before the glass along the look, and from the seat that look is slanted.
	local rings = { { 0.004, 0.001 }, { -0.0055, 0.006 }, { -0.0085, 0.013 }, { -0.006, 0.020 }, { 0.002, 0.0245 }, { 0.012, 0.027 }, { 0.022, 0.0275 }, { 0.030, 0.027 }, { 0.062, 0.028 }, { 0.066, 0.012 } }
	local columns = #outline
	builder.Material = K.Seal
	builder:Grid(#rings - 1, columns, function(u, v)
		local ring = rings[math.round(v * (#rings - 1)) + 1]
		local index = math.round(u * columns) + 1
		-- The skirt runs further down at the foot, behind the dash; at the sides it would show past the pillars.
		local deeper = if ring[1] > 0.05 then 0.04 * math.max(-math.sin(outline[(index - 1) % columns + 1][3]), 0) else 0
		return Around(index, ring[1] + deeper, ring[2])
	end, { Wrap = true, Flip = true })
end

-- How far over its shoulder the body's paint goes beside the last windows, in the numbers of `Shape.Tub`, and a little more.
local LEDGE = 2.2

-- The rubber round a door's window. The body's frame is painted, and its edge would show as a bright bar from the seats.
local function WindowTrim(builder: Builder.Builder, s: number)
	local outline = Shape.Outline(Shape.DoorWindow, 14, 6)
	local count = #outline - 1
	local rings = { { -0.0035, 0.004 }, { -0.0075, 0.012 }, { -0.0080, 0.021 }, { -0.0040, 0.029 }, { 0.004, 0.032 }, { 0.013, 0.031 }, { 0.022, 0.025 }, { 0.030, 0.016 } }
	builder.Material = K.Seal
	builder:Grid(#rings - 1, count, function(u, v)
		local index, ring = math.round(u * count) % count, rings[math.round(v * (#rings - 1)) + 1]
		local at = outline[index + 1]
		local along = vector.normalize(outline[(index + 1) % count + 1] - outline[(index - 1) % count + 1])
		-- The outline runs clockwise seen from the right with z to the right of the picture, so out of it is to its left.
		local z, y = at.x - along.y * ring[1], at.y + along.x * ring[1]
		return V(s * (Shape.CabinSide(z, y).x - ring[2]), y, z)
	end, { Wrap = true, Flip = s < 0 })
end

-- The dash's section in the middle of the car, from the glass over its crest and down to its lower lip.
local SECTION = {
	{ 0.915, -0.850 },
	{ 0.917, -0.780 },
	{ 0.916, -0.710 },
	{ 0.911, -0.630 },
	{ 0.900, -0.560 },
	{ 0.882, -0.503 },
	{ 0.855, -0.462 },
	{ 0.820, -0.438 },
	{ 0.785, -0.432 },
	{ 0.745, -0.440 },
	{ 0.700, -0.462 },
	{ 0.668, -0.500 },
	{ 0.655, -0.560 },
	{ 0.660, -0.640 },
}

-- The dash's skin: `u` 0 to 1 from the left door to the right one, `v` from the glass over the crest to the lower lip.
local SMOOTH: Builder.Path = {}
do
	local path: Builder.Path = {}
	for _, point in SECTION do
		table.insert(path, V(0, point[1], point[2]))
	end
	SMOOTH = Builder.Smooth(path, 5)
end
local function OnDash(u: number, v: number): Vector3
	local smooth, wide = SMOOTH, 0.70
	local x = (u * 2 - 1) * wide
	local at = v * (#smooth - 1)
	local whole = math.min(math.floor(at), #smooth - 2)
	local here = smooth[whole + 1]:Lerp(smooth[whole + 2], at - whole)
	local side = math.abs(x) / wide
	-- It bows towards the middle and falls away at the doors.
	local fall = math.clamp((side - 0.86) / 0.14, 0, 1)
	local lip = math.clamp((here.Z + 0.80) / 0.3, 0, 1)
	-- Its front edge follows the foot of the glass, which stands back at the sides.
	local bow = 0.085 * side * side * (1 - lip)
	return V(x, here.Y - 0.055 * fall * fall * lip - 0.010 * side * side * lip, here.Z - (0.035 * side * side + 0.07 * fall * fall) * lip + bow)
end
-- The same place `off` metres out from the skin, as a frame: +X to the right door, +Y up the skin, +Z out.
local function OverDash(u: number, v: number, off: number): CFrame
	local at = OnDash(u, v)
	local across = (OnDash(u + 0.01, v) - OnDash(u - 0.01, v)).Unit
	local out = across:Cross(OnDash(u, v - 0.01) - OnDash(u, v + 0.01)).Unit
	return CFrame.fromMatrix(at + out * off, across, out:Cross(across), out)
end

local function Dash(builder: Builder.Builder)
	builder.Material = K.Dash
	builder:Grid(#SMOOTH - 1, 72, OnDash, {
		Flip = true,
		Open = function(_u, v)
			return 1 - 0.45 * math.clamp((v - 0.70) / 0.25, 0, 1)
		end,
		Wear = function(u, v)
			-- The crest is rubbed, most of all before the seats.
			return math.exp(-((v - 0.36) / 0.09) ^ 2) * (0.4 + 0.6 * math.noise(u * 9, 3.3, 1.7))
		end,
	})
	-- Trim that ends the dash at each door: a pale worn edge, then the black gap to the pillar.
	for _, side in { -1, 1 } do
		local edge: Builder.Path = {}
		for index = 1, 47 do
			local at = OnDash(if side > 0 then 0.955 else 0.045, (index - 1) / (#SMOOTH - 1))
			table.insert(edge, at + V(0, 0.0025, 0))
		end
		builder.Material = K.Trim
		builder:Tube(edge, 0.0050, 8)
	end
	-- What is behind and under the dash: a black wall that ends every view through a gap, past the pedals.
	builder.Material = K.Gap
	builder.Open = 0.3
	builder:Box(CFrame.new(0, 0.52, -0.83), V(1.42, 0.58, 0.10), 0.01, 1)
	builder.Open = 1
end

-- A round-cornered path about the origin of a plane, closed.
local function Frame(width: number, height: number, corner: number): Builder.Path
	local path: Builder.Path = {}
	for _, at in { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } } do
		for step = 0, 4 do
			local angle = math.atan2(at[2], at[1]) - math.pi / 4 + step / 4 * math.pi / 2
			table.insert(path, V(at[1] * (width / 2 - corner) + math.cos(angle) * corner, at[2] * (height / 2 - corner) + math.sin(angle) * corner, 0))
		end
	end
	table.insert(path, path[1])
	return path
end

local function Grille(builder: Builder.Builder, place: CFrame, width: number, height: number)
	builder.Material = K.Gap
	builder:Box(place * CFrame.new(0, 0, -0.004), V(width, height, 0.014), 0.002, 1)
	builder.Material = K.Plastic
	builder.Place = place * CFrame.new(0, 0, 0.004)
	builder:Tube(Frame(width, height, 0.012), 0.0050, 8, { Side = Vector3.zAxis })
	builder.Place = CFrame.identity
	-- Few and broad: from the camera a slat has to be more than a pixel.
	builder.Material = K.Slat
	for slat = 1, 4 do
		builder:Box(place * CFrame.new(0, (slat / 5 - 0.5) * height, 0.0075) * CFrame.Angles(math.rad(25), 0, 0), V(width - 0.008, 0.0045, 0.007), 0.0014, 1)
	end
end

local function Screw(builder: Builder.Builder, place: CFrame, radius: number)
	builder.Material = K.Metal
	builder:Turn(place * CFrame.Angles(math.rad(90), 0, 0), {
		Vector2.new(radius, 0), Vector2.new(radius * 0.94, APART + 0.0004), Vector2.new(radius * 0.7, APART + 0.0014), Vector2.new(radius * 0.45, APART + 0.0016),
		Vector2.new(radius * 0.45, APART + 0.0016), Vector2.new(radius * 0.38, APART), Vector2.new(0.00001, APART),
	}, 12)
end

-- The switch panel between the seats, tilted at the driver.
Interior.Panel = CFrame.new(0.080, 0.697, -0.335) * CFrame.Angles(0, math.rad(-7), 0) * CFrame.Angles(math.rad(-24), 0, 0) * CFrame.Angles(0, 0, math.rad(-2))
local function Panel(builder: Builder.Builder)
	local wide, tall = 0.176, 0.285
	local place = Interior.Panel
	builder.Material = K.Plate
	builder.Wear = 0.50
	builder:Box(place * CFrame.new(0, 0, -0.012), V(wide, tall, 0.024), 0.0035, 2)
	builder.Wear = 0
	-- Cheeks that hold it to the tunnel.
	for _, side in { -1, 1 } do
		builder.Wear = 0.55
		builder:Box(place * CFrame.new(side * (wide / 2 + 0.004), -0.01, -0.05), V(0.004, tall * 0.8, 0.085), 0.0015, 1)
		builder.Wear = 0
		for _, y in { -0.07, 0.05 } do
			Screw(builder, place * CFrame.new(side * (wide / 2 + 0.006), y, -0.035) * CFrame.Angles(0, side * math.rad(90), 0), 0.0045)
		end
	end
	for _, x in { -1, 1 } do
		for _, y in { -1, 1 } do
			Screw(builder, place * CFrame.new(x * (wide / 2 - 0.010), y * (tall / 2 - 0.010), 0), 0.0038)
		end
	end
	local flat = CFrame.Angles(math.rad(90), 0, 0)
	-- Top row: ignition toggle, start button, the red master.
	local top = 0.102
	local toggle = place * CFrame.new(-0.058, top, 0)
	builder.Material = K.Metal
	builder:Turn(toggle * flat, { Vector2.new(0.0072, 0), Vector2.new(0.0072, 0.0022), Vector2.new(0.0050, 0.0030), Vector2.new(0.0044, 0.0065), Vector2.new(0.0001, 0.0070) }, 6)
	builder.Place = toggle
	builder:Tube({ V(0, 0, 0.004), V(0, 0.005, 0.012), V(0, 0.010, 0.021) }, 0.0028, 10, {
		Caps = true,
		Radius = function(share)
			return 0.7 + 0.5 * share
		end,
	})
	builder.Place = CFrame.identity
	builder.Material = K.Metal
	builder:Turn(place * CFrame.new(-0.002, top, 0) * flat, { Vector2.new(0.0140, 0), Vector2.new(0.0135, 0.0045), Vector2.new(0.0112, 0.0056), Vector2.new(0.0108, 0.0015) }, 24)
	builder.Material = K.Button
	builder.Free = 2
	builder:Turn(place * CFrame.new(-0.002, top, 0) * flat, { Vector2.new(0.0106, 0.0020), Vector2.new(0.0100, 0.0040), Vector2.new(0.0070, 0.0033), Vector2.new(0.0001, 0.0028) }, 24)
	builder.Free = 0
	builder.Material = K.Plastic
	builder:Turn(place * CFrame.new(0.056, top, 0) * flat, { Vector2.new(0.0165, 0), Vector2.new(0.0160, 0.0040), Vector2.new(0.0140, 0.0050) }, 28)
	builder.Material = K.Button
	builder:Turn(place * CFrame.new(0.056, top, 0) * flat, { Vector2.new(0.0125, 0.002), Vector2.new(0.0128, 0.0100), Vector2.new(0.0118, 0.0128), Vector2.new(0.0090, 0.0145), Vector2.new(0.0050, 0.0154), Vector2.new(0.0001, 0.0157) }, 28)
	builder.Material = K.Print
	builder.Free = 0.80
	local ink = place * CFrame.new(0, 0, APART)
	Letters.Write(builder, "IGN", ink * CFrame.new(-0.058, top - 0.027, 0), 0.0080)
	Letters.Write(builder, "START", ink * CFrame.new(-0.002, top - 0.027, 0), 0.0080)
	Letters.Write(builder, "MASTER", ink * CFrame.new(0.056, top - 0.027, 0), 0.0080)
	builder.Free = 0

	-- A raised pad of eight soft buttons with a lamp over each.
	builder.Material = K.Plastic
	builder:Box(place * CFrame.new(0.002, -0.002, 0.0015), V(0.152, 0.104, 0.005), 0.0025, 2)
	local signs = { "STG", "ALS", "WIP", "^", "~", "#", "PIT", "*" }
	local lit = { true, true, false, false, true, false, true, false }
	for index = 0, 7 do
		local x, y = -0.052 + index % 4 * 0.036, 0.018 - index // 4 * 0.047
		builder.Material = K.Key
		builder:Box(place * CFrame.new(x, y, 0.005), V(0.027, 0.025, 0.008), 0.0032, 2)
		builder.Material = K.Print
		builder.Free = 0.75
		Letters.Write(builder, signs[index + 1], place * CFrame.new(x, y, 0.009 + APART), if #signs[index + 1] == 1 then 0.0130 else 0.0088)
		builder.Material = K.Lamp
		builder.Free = if lit[index + 1] then 1 else 0
		builder:Box(place * CFrame.new(x, y + 0.0195, 0.0050), V(0.0085, 0.0046, 0.0044), 0.0012, 1)
		builder.Free = 0
	end
	-- Below: a knob with a scale and the fuses, each its own colour.
	builder.Material = K.Knob
	builder:Turn(place * CFrame.new(-0.052, -0.100, 0) * flat, { Vector2.new(0.0165, 0), Vector2.new(0.0160, 0.003), Vector2.new(0.0118, 0.0045), Vector2.new(0.0112, 0.0165), Vector2.new(0.0095, 0.0180), Vector2.new(0.0001, 0.0182) }, 24)
	builder.Material = K.Print
	builder.Free = 0.5
	Letters.Write(builder, "F", ink * CFrame.new(-0.074, -0.084, 0), 0.007)
	Letters.Write(builder, "R", ink * CFrame.new(-0.031, -0.084, 0), 0.007)
	builder.Free = 0
	builder.Material = K.Plastic
	builder:Box(place * CFrame.new(0.030, -0.103, 0.002), V(0.098, 0.036, 0.006), 0.002, 1)
	for fuse = 0, 6 do
		builder.Material = K.Fuse
		builder.Free = fuse % 4
		builder:Box(place * CFrame.new(-0.009 + fuse * 0.013, -0.101, 0.007), V(0.0072, 0.020, 0.008), 0.001, 1)
	end
	builder.Free = 0
end

-- Where the front tubes of the cage leave the pillar, where they turn to the roof, and where they meet the main hoop.
local FOOT, BEND, HOOP = V(0.655, 0.86, -0.63), V(0.550, Shape.ScreenHead.y - 0.052, Shape.ScreenHead.z + 0.10), V(0.530, 1.300, 0.50)
local GIRTH = 0.0205
-- Tubes of the roll cage. Each is a list of places, bent at its corners.
local function Cage(builder: Builder.Builder)
	local function Tube(points: Builder.Path, scale: number?)
		builder.Material = K.Tube
		builder:Tube(Builder.Bend(points, 0.09, 6), GIRTH * (scale or 1), 14)
	end
	local bend, hoop = BEND, HOOP
	for _, s in { -1, 1 } do
		-- Down the front pillar, along the roof, to the main hoop.
		Tube({ V(0.655 * s, 0.24, -0.62), V(FOOT.X * s, FOOT.Y, FOOT.Z), V(bend.X * s, bend.Y, bend.Z), V(hoop.X * s, hoop.Y, hoop.Z) })
		-- Door cross.
		Tube({ V(0.665 * s, 0.80, -0.60), V(0.690 * s, 0.34, 0.48) })
		Tube({ V(0.665 * s, 0.33, -0.60), V(0.690 * s, 0.60, 0.05), V(0.665 * s, 0.86, 0.48) }, 0.95)
		-- Stays from the hoop to the rear arches.
		Tube({ V(0.535 * s, 1.285, 0.53), V(0.52 * s, 0.62, 1.45) })
		-- Gussets with holes are only a plate here: they are seen from afar.
		builder.Material = K.Tube
		builder:Box(CFrame.new((bend.X - 0.005) * s, bend.Y + 0.004, bend.Z + 0.01) * CFrame.Angles(math.rad(20), 0, 0), V(0.004, 0.06, 0.10), 0.0015, 1)
	end
	Tube({ V(-0.655, 0.24, 0.50), V(-0.635, 0.92, 0.50), V(-0.535, 1.300, 0.50), V(0.535, 1.300, 0.50), V(0.635, 0.92, 0.50), V(0.655, 0.24, 0.50) }, 1.05)
	Tube({ V(-0.63, 0.90, 0.52), V(0.63, 0.90, 0.52) }) -- the harness bar
	Tube({ V(-0.52, 1.28, 0.52), V(0.62, 0.34, 0.52) })
	Tube({ V(-0.50, 0.66, 1.40), V(0.50, 1.24, 0.60) }, 0.9)
	Tube({ V(0.50, 0.66, 1.40), V(-0.50, 1.24, 0.60) }, 0.9)

	-- Foam round the tubes by the helmets, held with tape and ties.
	local function Foam(from: Vector3, to: Vector3)
		builder.Material = K.Foam
		local path: Builder.Path = {}
		for step = 0, 14 do
			table.insert(path, from:Lerp(to, step / 14) :: Vector3)
		end
		builder:Tube(path, 0.036, 16, {
			Caps = true,
			Bumps = function(share, angle)
				-- Pressed in where the ties are, split along its back.
				local tie = math.abs((share * 4) % 1 - 0.5)
				return -0.005 * math.exp(-(tie / 0.035) ^ 2) - 0.0025 * math.exp(-((angle - 4.4) / 0.12) ^ 2)
			end,
		})
		builder.Material = K.Rubber
		for tie = 0, 3 do
			local at = from:Lerp(to, (tie + 0.5) / 4)
			local along = (to - from).Unit * 0.0035
			builder:Tube({ at - along, at + along }, 0.0325, 16)
		end
	end
	for _, s in { -1, 1 } do
		local flip = V(s, 1, 1)
		Foam(bend:Lerp(hoop, 0.15) * flip, bend:Lerp(hoop, 0.84) * flip)
	end
end

local function Shell(builder: Builder.Builder)
	-- Roof: dark felt from the glass to the rear window, sagging a little between its hoops.
	builder.Material = K.Lining
	builder:Grid(30, 28, function(u, v)
		local x = (u * 2 - 1) * 0.625
		local front = OnGlass(x / 0.62, 0.965, 0.004).Z
		local at = Ceiling(x, front + v * (1.43 - front))
		return at - V(0, 0.003 * math.sin(v * 24) * math.min(v * 8, 1), 0)
	end)
	for _, s in { -1, 1 } do
		-- From the lining down to the tops of the doors.
		builder:Grid(3, 24, function(u, v)
			local z = Shape.RoofFront - 0.005 + v * (1.365 - Shape.RoofFront)
			local top = Ceiling(s * 0.625, z)
			return top:Lerp(Side(s, z, 1.272 + 0.012 * math.min(v * 4, 1)), u) - V(0, 0.006 * math.sin(u * math.pi), 0)
		end, { Flip = s < 0 })
		-- Front pillar, between the glass and the front edge of the door's window; the rear one behind the last window.
		builder.Material = K.Pillar
		builder:Grid(12, 6, function(u, v)
			local glass = OnGlass(s * 0.965, 1.02 * v - 0.02, 0.012)
			local height = 0.93 + 0.345 * v
			local door = Side(s, Shape.Pillar(height) + 0.10, height)
			return glass:Lerp(door, u) - V(s * 0.016 * math.sin(u * math.pi), 0, -0.006 * math.sin(u * math.pi))
		end, { Flip = s < 0 })
		builder:Grid(6, 6, function(u, v)
			local quarter = Side(s, 1.36 - 0.24 * v, 0.97 + 0.315 * v)
			local glass = Shape.RearScreen(s * 0.96, v)
			return quarter:Lerp(V(glass.x, glass.y, glass.z - 0.02), u)
		end, { Flip = s < 0 })
		builder.Material = K.Lining
	end

	for _, s in { -1, 1 } do
		WindowTrim(builder, s)
		-- Door card: a flat panel with a pressed frame and a pull. It goes from under the padded cap, which rises to the back
		-- with the door's skin, down past the floor's edge. Where it ended short, the light sill outside showed as a line.
		builder.Material = K.Paint
		builder:Grid(26, 40, function(u, v)
			local z = -0.70 + u * 1.16
			local top = math.max(Shape.Tub(z, 2.1).y - 0.031 + 0.010, 0.880)
			local y = top - v * (top - 0.222)
			local inset = 0
			local pressX = math.min(u - 0.10, 0.90 - u) * 1.16
			local pressY = math.min(v - 0.10, 0.92 - v) * 0.615
			local press = math.clamp(math.min(pressX, pressY) / 0.012 + 0.5, 0, 1)
			inset = press * press * (3 - 2 * press) * 0.014
			return V(s * (0.728 + 0.022 * v + inset), y, z)
		end, { Flip = s > 0 })
		builder.Material = K.Grain
		-- A padded cap along the window. It wraps the door skin, whose top folds in over the card, and runs on behind the post.
		builder:Grid(24, 20, function(u, v)
			local z = -0.70 + u * 1.31
			local skin = Shape.Tub(z, 2.1)
			local inner = math.abs(skin.x) - 0.007
			local top = skin.y + 0.009
			if v < 0.4 then
				local share = v / 0.4
				return V(s * (0.735 + (inner + 0.012 - 0.735) * share), top + 0.016 * (1 - share) * (1 - share), z)
			elseif v < 0.75 then
				local round = (v - 0.4) / 0.35 * math.pi
				return V(s * (inner + 0.012 - 0.012 * math.sin(round)), top - 0.014 + 0.014 * math.cos(round), z)
			end
			local share = (v - 0.75) / 0.25
			return V(s * (inner + 0.012 + (0.740 - inner - 0.012) * share), top - 0.028 - 0.012 * share, z)
		end, { Flip = s > 0 })
		builder:Box(CFrame.new(s * 0.728, 0.70, -0.12), V(0.022, 0.22, 0.62), 0.008, 2)
		-- The door's pull strap. It is black: a red one shows as a loose scrap above the driver's belt.
		builder.Material = K.Rubber
		builder.Place = CFrame.identity
		builder:Tube(Builder.Smooth({ V(s * 0.715, 0.80, -0.16), V(s * 0.690, 0.782, -0.10), V(s * 0.690, 0.782, -0.03), V(s * 0.715, 0.80, 0.03) }, 5), 0.0016, 8, { Flat = 9, Side = Vector3.yAxis })
		for _, z in { -0.165, 0.035 } do
			Screw(builder, CFrame.new(s * 0.716, 0.80, z) * CFrame.Angles(0, -s * math.rad(90), 0), 0.006)
		end
		-- Side wall behind the door and under the dash, down to the sill. It starts behind
		-- the door card's edge, and its top is a ledge out to the last window, over the painted shoulder of the car.
		builder.Material = K.Pillar
		builder:Grid(10, 10, function(u, v)
			local x, z = 0.735 - 0.12 * u, 0.46 + u * 1.2
			if v == 0 then
				return Side(s, z, 0.980)
			elseif u == 0 then
				return V(s * 0.758, 0.96 - v * 0.75, 0.452)
			elseif v < 0.15 then
				local edge = Shape.Tub(math.min(z, 1.6), LEDGE)
				return V(s * math.min(x, edge.x), edge.y + 0.006, z)
			end
			return V(s * x, 0.96 - v * 0.75, z)
		end, { Flip = s > 0 })
		builder:Grid(4, 6, function(u, v)
			return V(s * 0.745, 0.885 - v * 0.685, -0.95 + u * 0.27)
		end, { Flip = s > 0 })
		-- Pillar behind the door, from the sill to the roof.
		builder:Grid(8, 3, function(u, v)
			return Side(s, 0.462 + u * 0.145, 0.93 + v * 0.36)
		end, { Flip = s < 0 })
	end

	-- Floor, tunnel, bulkhead at the back.
	builder.Material = K.Floor
	builder.Open = 0.7
	builder:Grid(10, 24, function(u, v)
		local x = (u * 2 - 1) * 0.76
		local tunnel = math.clamp(1 - (math.abs(x) - 0.075) / 0.05, 0, 1)
		return V(x, 0.235 + 0.14 * tunnel * tunnel * (3 - 2 * tunnel), -1.05 + v * 1.75)
	end, { Flip = true })
	builder:Grid(4, 8, function(u, v)
		return V((u * 2 - 1) * 0.74, 0.24 + 0.40 * v, 0.62 + 0.20 * v)
	end, { Flip = true })
	builder:Grid(4, 8, function(u, v)
		-- Its end turns up under the deck, or daylight shows behind it.
		return if v < 1 then V((u * 2 - 1) * 0.74, 0.64, 0.82 + 0.9 * v) else V((u * 2 - 1) * 0.70, 0.86, 1.74)
	end, { Flip = true })
	builder.Open = 1
end

-- A bucket seat round `x`: one shell with wings for shoulders and thighs.
local function Seat(builder: Builder.Builder, x: number, moved: Vector3)
	builder.Place = CFrame.new(moved)
	local back = Builder.Smooth({
		V(0, 0.40, -0.26), V(0, 0.36, -0.10), V(0, 0.33, 0.10), V(0, 0.37, 0.24), V(0, 0.52, 0.315), V(0, 0.68, 0.350), V(0, 0.81, 0.380), V(0, 0.91, 0.405), V(0, 0.975, 0.420),
	}, 4)
	local count = #back
	-- Half width and how far the wings stand forward, by the share up the back.
	local function Wing(v: number): (number, number)
		local half = 0.235 + 0.025 * math.exp(-((v - 0.76) / 0.10) ^ 2) - 0.075 * math.clamp((v - 0.86) / 0.14, 0, 1) ^ 2
		local out = 0.13 * math.exp(-((v - 0.12) / 0.16) ^ 2) + 0.10 * math.exp(-((v - 0.50) / 0.10) ^ 2) + 0.185 * math.exp(-((v - 0.80) / 0.075) ^ 2) + 0.02
		return half, out
	end
	local function At(u: number, v: number, thick: number): Vector3
		local at = v * (count - 1)
		local whole = math.min(math.floor(at), count - 2)
		local here = back[whole + 1]:Lerp(back[whole + 2], at - whole)
		local along = (back[math.min(whole + 2, count)] - back[whole + 1]).Unit
		local forward = Vector3.xAxis:Cross(along)
		if forward.Y < 0 and v < 0.4 or forward.Z > 0 and v >= 0.4 then
			forward = -forward
		end
		local half, out = Wing(v)
		local side = u * 2 - 1
		local bend = math.clamp((math.abs(side) - 0.62) / 0.38, 0, 1)
		local flat = math.min(math.abs(side) / 0.70, 1)
		local px = math.sign(side) * (half * flat + 0.012 * bend + thick * (0.3 + 0.7 * bend))
		return here + V(x + px, 0, 0) + forward * (out * bend * bend * (3 - 2 * bend) + 0.02 * flat ^ 4 - thick * (1 - bend))
	end
	builder.Material = K.Pad
	builder:Grid(count - 1, 28, function(u, v)
		return At(u, v, 0)
	end, { Flip = true, Scale = Vector2.new(0.6, 1.1) })
	builder.Material = K.Shell
	builder:Grid(count - 1, 28, function(u, v)
		return At(u, v, 0.02)
	end, { Flip = false, Scale = Vector2.new(0.6, 1.1) })
	-- The rolled edge joins the two skins.
	for _, u in { 0, 1 } do
		local edge: Builder.Path = {}
		for step = 0, count - 1 do
			table.insert(edge, (At(u, step / (count - 1), 0) + At(u, step / (count - 1), 0.02)) / 2)
		end
		builder:Tube(edge, 0.0125, 10)
	end
	local top: Builder.Path = {}
	for step = 0, 28 do
		table.insert(top, (At(step / 28, 1, 0) + At(step / 28, 1, 0.02)) / 2)
	end
	builder:Tube(top, 0.0125, 10)
	-- Belts from the bar over the shell.
	builder.Material = K.Webbing
	for _, side in { -1, 1 } do
		builder:Tube(Builder.Smooth({ V(x + side * 0.10, 0.905, 0.545), V(x + side * 0.095, 0.945, 0.47), V(x + side * 0.09, 0.955, 0.42) }, 4), 0.0016, 8, { Flat = 15, Side = Vector3.xAxis })
	end
	builder.Place = CFrame.identity
end

local function Extras(builder: Builder.Builder)
	-- A strip of paper tape with a note on it, a cable loop, blanking plate, screws.
	local front = CFrame.new(0.243, 0.792, -0.4325) * CFrame.Angles(math.rad(2), 0, math.rad(-2))
	builder.Material = K.Tape
	builder:Box(front, V(0.066, 0.024, 0.0040), 0.0008, 1)
	builder.Material = K.Print
	builder.Free = 0.02
	for index, letter in { "P", "", "2", ".", "4" } do
		if letter ~= "" then
			Letters.Note(builder, letter, index, front * CFrame.new(-0.002 + (index - 3) * 0.0105, 0.001, 0.002 + APART), 0.0130)
		end
	end
	builder.Free = 0
	builder.Material = K.Plastic
	builder:Box(CFrame.new(0.368, 0.805, -0.4365), V(0.135, 0.042, 0.004), 0.0015, 1)
	Screw(builder, CFrame.new(0.325, 0.806, -0.4340), 0.0050)
	Screw(builder, CFrame.new(0.411, 0.806, -0.4340), 0.0050)
	builder.Material = K.Cable
	local loop = Builder.Smooth({ V(0.408, 0.802, -0.425), V(0.432, 0.787, -0.405), V(0.449, 0.742, -0.395), V(0.428, 0.696, -0.392), V(0.385, 0.682, -0.394), V(0.347, 0.708, -0.402), V(0.337, 0.750, -0.425), V(0.337, 0.768, -0.445) }, 6)
	builder:Tube(loop, 0.0052, 10)
	builder.Material = K.Metal
	builder:Tube({ loop[1], loop[4] }, 0.0088, 12, { Caps = true })
	builder:Tube({ loop[#loop - 3], loop[#loop] }, 0.0088, 12, { Caps = true })
	for _, at in { V(0.26, 0.735, -0.4425), V(-0.02, 0.76, -0.440), V(0.62, 0.655, -0.500) } do
		Screw(builder, CFrame.new(at), 0.0042)
	end
	Grille(builder, CFrame.new(0.545, 0.762, -0.4565) * CFrame.Angles(math.rad(3), math.rad(7), 0), 0.112, 0.062)
	Grille(builder, CFrame.new(-0.560, 0.770, -0.4575) * CFrame.Angles(math.rad(3), math.rad(-8), 0), 0.105, 0.064)

	-- Looms down to the tunnel, tied together, and red hydraulic lines.
	builder.Material = K.Rubber
	for wire = 0, 4 do
		local off = wire * 0.0065
		builder:Tube(Builder.Smooth({ V(0.23 + off, 0.665, -0.50), V(0.225 + off, 0.60, -0.42), V(0.20 + off * 0.8, 0.50, -0.36), V(0.15 + off * 0.5, 0.41, -0.28 + off) }, 6), 0.0030 + wire % 2 * 0.0012, 7)
	end
	builder.Material = K.Webbing
	builder:Tube(Builder.Smooth({ V(0.27, 0.66, -0.50), V(0.262, 0.58, -0.40), V(0.21, 0.47, -0.33), V(0.12, 0.395, -0.20) }, 6), 0.0032, 7)
	builder.Material = K.Plastic
	for tie = 1, 2 do
		builder:Box(CFrame.new(0.236 - tie * 0.006, 0.655 - tie * 0.06, -0.485 + tie * 0.040), V(0.044, 0.004, 0.018), 0.0015, 1)
	end
	-- Extinguisher behind the seats and the box of the intercom.
	builder.Material = K.Button
	builder:Turn(CFrame.new(-0.20, 0.72, 0.80) * CFrame.Angles(0, 0, math.rad(90)), { Vector2.new(0.0001, -0.20), Vector2.new(0.05, -0.19), Vector2.new(0.066, -0.16), Vector2.new(0.066, 0.13), Vector2.new(0.05, 0.17), Vector2.new(0.02, 0.18), Vector2.new(0.0001, 0.19) }, 20)
end

-- What years of use have left within the driver's sight: tape, a cable, a strap and notes. Nothing of it is thinner than two
-- pixels of the seat's picture, or the lens would swallow it.
local function Clutter(builder: Builder.Builder)
	-- On the tube beside the windscreen. `Along` is a place on it by its share, `out` metres from its middle towards the seat.
	local foot, bend = FOOT * V(-1, 1, 1), BEND * V(-1, 1, 1)
	local way = (bend - foot).Unit
	local seat = V(Slots.DriverX, 1.14, 0.14) - foot:Lerp(bend, 0.35)
	local face = (seat - way * seat:Dot(way)).Unit
	local low = face:Cross(way)
	low = if low.Y > 0 then -low else low
	local function Along(share: number, out: number, down: number): Vector3
		return foot:Lerp(bend, share) + (face * math.cos(down) + low * math.sin(down)) * out
	end
	-- A cable down the tube, slack between its ties.
	builder.Material = K.Cable
	local cable: Builder.Path = {}
	for step = 0, 16 do
		local share = 0.04 + step * 0.047
		local slack = math.sin(share * 21) ^ 2
		-- It lies on the padding where there is some.
		table.insert(cable, Along(share, GIRTH + 0.0035 + 0.0035 * math.clamp((share - 0.54) / 0.06, 0, 1) + 0.007 * slack, 0.75 + 0.25 * math.sin(share * 11)))
	end
	builder:Tube(Builder.Smooth(cable, 3), 0.0036, 8)
	-- From the upper tape round the bend to the foam the tube wears a sleeve of padding, tied and knocked out of round.
	local hoop = HOOP * V(-1, 1, 1)
	local bent = Builder.Bend({ foot:Lerp(bend, 0.602), bend, bend:Lerp(hoop, 0.17) }, 0.09, 6)
	local rows: Builder.Path = { bent[1] }
	for index = 2, #bent do
		local parts = math.max(math.ceil((bent[index] - bent[index - 1]).Magnitude / 0.014), 1)
		for part = 1, parts do
			table.insert(rows, bent[index - 1]:Lerp(bent[index], part / parts) :: Vector3)
		end
	end
	builder.Material = K.Foam
	builder.Free = 1
	builder:Tube(rows, GIRTH, 28, {
		Side = face,
		Bumps = function(share, angle)
			local tie = math.min(math.abs(share - 0.24), math.abs(share - 0.58))
			local knocked = 0.0016 * math.noise(math.cos(angle) * 1.3, math.sin(angle) * 1.3, share * 9)
			return -0.0008 + 0.0046 * math.clamp(share / 0.05, 0, 1) - 0.0026 * math.exp(-(tie / 0.012) ^ 2) + knocked
		end,
	})
	builder.Free = 0
	-- Whatever goes round the tube lies on it, but for where the cable runs under.
	local turn = if way:Cross(face):Dot(low) > 0 then 1 else -1
	local function Over(angle: number): number
		return math.exp(-((1 - math.cos(angle - 0.80 * turn)) / 0.10) ^ 2)
	end
	-- Grey cloth tape wound over it, twice where it once came loose. Its ends dip to the tube, so no edge of it is open.
	builder.Material = K.Strip
	builder.Free = 2
	for index, wrap in { { 0.285, 0.050 }, { 0.330, 0.034 }, { 0.560, 0.046 } } do
		local from = foot:Lerp(bend, wrap[1])
		local rows: Builder.Path = {}
		for step = 0, 8 do
			table.insert(rows, from + way * wrap[2] * step / 8)
		end
		builder:Tube(rows, GIRTH, 24, {
			Side = face,
			Bumps = function(share, angle)
				local slack = 0.0024 + 0.0012 * math.sin(angle * 3 + share * 5 + index) + 0.0050 * Over(angle)
				return if share < 0.001 or share > 0.999 then -0.0006 else slack
			end,
		})
	end
	builder.Free = 0
	-- Ties of black plastic, their cut ends left standing.
	builder.Material = K.Rubber
	for _, share in { 0.15, 0.45 } do
		local at = foot:Lerp(bend, share)
		builder:Tube({ at - way * 0.0034, at - way * 0.0028, at + way * 0.0028, at + way * 0.0034 }, GIRTH, 24, {
			Side = face,
			Bumps = function(part, angle)
				return if part < 0.001 or part > 0.999 then -0.0006 else 0.0016 + 0.0058 * Over(angle)
			end,
		})
		local head = Along(share, GIRTH + 0.009, 0.5)
		builder:Box(CFrame.lookAlong(head, way, face), V(0.009, 0.007, 0.010), 0.0012, 1)
		builder:Tube({ head, head + face * 0.005 + low * 0.007, head + face * 0.003 + low * 0.018 }, 0.0018, 6, { Flat = 1.8, Caps = true })
	end
	-- A strap round the tube, its long end hanging down.
	builder.Material = K.Strip
	builder.Free = 1
	local at = foot:Lerp(bend, 0.205)
	builder:Tube({ at - way * 0.0135, at - way * 0.012, at, at + way * 0.012, at + way * 0.0135 }, GIRTH, 24, {
		Side = face,
		Bumps = function(share, angle)
			return if share < 0.001 or share > 0.999 then -0.0006 else 0.0020 + 0.0056 * Over(angle)
		end,
	})
	local hang = Along(0.205, GIRTH + 0.0085, 0.9)
	builder:Tube(Builder.Smooth({ hang, hang + V(0.014, -0.012, 0.004), hang + V(0.017, -0.045, 0.010), hang + V(0.011, -0.082, 0.004), hang + V(0.016, -0.108, 0.012) }, 5), 0.0014, 8, { Flat = 8.5, Side = way, Caps = true })
	builder.Free = 0

	-- A paper tape across the roll of the dash with the tyres' pressures on it, torn off by hand.
	local function Patch(u: number, v: number, wide: number, tall: number, turn: number, off: number)
		builder:Grid(6, 10, function(a, b)
			local x, y = (a - 0.5) * wide, (b - 0.5) * tall
			-- Torn ends, and corners that no longer stick.
			if a == 0 or a == 1 then
				x += (math.noise(b * 9, u * 31, a * 7) - 0.2) * 0.006
			end
			local loose = math.max(math.abs(a - 0.5) * 2 - 0.86, 0) / 0.14 * math.abs(b - 0.5) * 2
			local edge = if a == 0 or a == 1 or b == 0 or b == 1 then 0.0008 else 0
			-- 1.40 m is all of `u`, and the skin runs 0.72 m for all of `v`.
			return OverDash(u + (x * math.cos(turn) - y * math.sin(turn)) / 1.40, v + (y * math.cos(turn) + x * math.sin(turn)) / 0.72, off - edge + 0.004 * loose).Position
		end, { Flip = true })
	end
	builder.Material = K.Tape
	Patch(0.592, 0.432, 0.176, 0.030, 0.035, 0.0016)
	builder.Material = K.Print
	builder.Free = 0.02
	local text = "FR 1.9 RE 2.0"
	for index = 1, #text do
		local x = (index - (#text + 1) / 2) * 0.0123
		if text:sub(index, index) ~= " " then
			Letters.Note(builder, text:sub(index, index), index, OverDash(0.592 + x / 1.40, 0.432 + x * 0.035 / 0.72, 0.0016 + APART), 0.0142)
		end
	end
	builder.Free = 0
	-- A lead laid over the dash to the co-driver's side and held by scraps of the grey tape.
	builder.Material = K.Cable
	local lead: Builder.Path = {}
	for step = 0, 22 do
		local share = step / 22
		local u = 0.335 + share * 0.52
		local lift = math.sin(share * math.pi * 3) ^ 2
		table.insert(lead, OverDash(u, 0.355 + 0.016 * math.sin(share * 13) + 0.05 * share * share, 0.0036 + 0.0030 * lift).Position)
	end
	builder:Tube(Builder.Smooth(lead, 3), 0.0034, 8)
	builder.Material = K.Strip
	for _, share in { 0.02, 0.333, 0.667, 0.985 } do
		local u, v = 0.335 + share * 0.52, 0.355 + 0.016 * math.sin(share * 13) + 0.05 * share * share
		local turn = 0.35 * math.sin(share * 17 + 1)
		builder:Grid(10, 4, function(a, b)
			local x, y = (a - 0.5) * 0.024, (b - 0.5) * 0.062
			local over = 0.0070 * math.exp(-((y - x * turn * 0.4) / 0.0062) ^ 2)
			return OverDash(u + (x * math.cos(turn) - y * math.sin(turn)) / 1.40, v + (y * math.cos(turn) + x * math.sin(turn)) / 0.72, 0.0012 + over).Position
		end, { Flip = true })
	end

	-- The driver's own list, stuck on the door's cap.
	local z = -0.375
	local before, behind = Shape.Tub(z - 0.05, 2.1), Shape.Tub(z + 0.05, 2.1)
	local along = V(-(math.abs(behind.x) - math.abs(before.x)), behind.y - before.y, 0.10).Unit
	local skin = Shape.Tub(z, 2.1)
	-- It reads from the seat: along the cap to the front, its head to the window.
	local note = CFrame.fromMatrix(V(-0.5 * (0.735 + math.abs(skin.x) + 0.005), skin.y + 0.0180, z), -along, V(0.12, 0.99, 0).Unit:Cross(-along).Unit)
	builder.Material = K.Tape
	-- Pressed down along its edges, in shallow waves between, and one corner has come off the door.
	builder.Place = note
	builder:Grid(10, 24, function(a, b)
		local x, y = (a - 0.5) * 0.112, (b - 0.5) * 0.040
		local edge = math.min(a, 1 - a, 2.8 * math.min(b, 1 - b)) * 9
		local loose = math.max((x + 1.5 * y - 0.058) / 0.028, 0)
		return V(x, y - 0.0015 * loose, 0.0010 + 0.0006 * math.sin(x * 90 + y * 60) * math.min(edge, 1) + 0.0095 * loose * loose - (if edge <= 0 and loose <= 0 then 0.0024 else 0))
	end)
	builder.Place = CFrame.identity
	builder.Material = K.Print
	builder.Free = 0.02
	-- Wide apart and with a thick pen, as the word runs away from the eye.
	builder.Free = 0.05
	local word = "BELTS"
	for index = 1, #word do
		Letters.Note(builder, word:sub(index, index), index, note * CFrame.new((index - 3) * 0.0190 - 0.0025, 0, 0.0015 + APART), 0.0205)
	end
	builder.Free = 0
end

-- The hood behind the wheel and what holds the display.
Interior.Display = CFrame.new(-0.352, 0.9070, -0.466) * CFrame.Angles(0, math.rad(9), 0) * CFrame.Angles(math.rad(-14), 0, 0)
Interior.DisplaySize = Vector2.new(0.100, 0.0625)
local function Column(builder: Builder.Builder)
	local axis = Slots.WheelFrame
	builder.Material = K.Plate
	builder.Place = axis
	builder:Tube({ V(0, 0, -0.07), V(0, 0, -0.30) }, 0.026, 16)
	builder.Material = K.Plastic
	builder:Tube({ V(0, 0, -0.105), V(0, 0, -0.12), V(0, 0, -0.30) }, 0.047, 20, { Caps = true, Flat = 1.25, Side = Vector3.xAxis })
	builder.Place = CFrame.identity
	local place, size = Interior.Display, Interior.DisplaySize
	builder:Box(place * CFrame.new(0, 0, -0.0165), V(size.X + 0.019, size.Y + 0.019, 0.030), 0.0075, 3)
	builder:Box(place * CFrame.new(0.0, -0.062, -0.02), V(0.030, 0.07, 0.010), 0.002, 1)
	-- The glass, well clear of the case, in a rim that hides the gap. Its texture is the whole screen, 0 to 1.
	builder.Place = place * CFrame.new(0, 0, 0.0015)
	builder:Tube(Frame(size.X + 0.007, size.Y + 0.007, 0.008), 0.0044, 8, { Side = Vector3.zAxis })
	builder.Place = CFrame.identity
	builder.Material = K.Screen
	builder:Card(place * CFrame.new(0, 0, 0.0022), size.X, size.Y, Vector2.new(0, 0), Vector2.new(1, 1))
end

-- The pane the figures are on, a millimetre before the display's own lit glass.
function Interior.Figures(builder: Builder.Builder)
	builder.Material = K.Figures
	builder:Card(Interior.Display * CFrame.new(0, 0, 0.0034), Interior.DisplaySize.X, Interior.DisplaySize.Y, Vector2.new(0, 0), Vector2.new(1, 1))
end

-- What shows below the dash through the wheel: the hem of its cloth, wires that hang there, pedals on their arms before a bare
-- tread plate, and a rest for the left foot.
local function Under(builder: Builder.Builder)
	builder.Material = K.Seal
	local hem: Builder.Path = {}
	for step = 0, 40 do
		table.insert(hem, OnDash(0.05 + 0.90 * step / 40, 1))
	end
	builder:Tube(hem, 0.0045, 8)
	for index, wire in { { 0.044, 0.0056, K.Rubber }, { 0.060, 0.0042, K.Cable }, { 0.052, 0.0036, K.Webbing }, { 0.030, 0.0048, K.Rubber } } do
		builder.Material = wire[3]
		local path: Builder.Path = {}
		for step = 0, 24 do
			local share = step / 24
			-- Clipped up at both ends and once between, slack from clip to clip.
			local slack = math.abs(math.sin(share * math.pi * 1.7 + index * 0.13))
			table.insert(path, V(-0.63 + 0.74 * share, 0.660 - wire[1] * slack, -0.535 + index * 0.010 + 0.010 * math.sin(share * 9 + index)))
		end
		builder:Tube(path, wire[2], 8)
	end
	builder.Material = K.Floor
	builder.Free, builder.Open = 1, 0.8
	builder:Grid(8, 8, function(u, v)
		return V(-0.70 + 0.64 * u, 0.243 + 0.42 * v, -0.735 - 0.025 * v)
	end)
	builder:Box(CFrame.new(-0.622, 0.405, -0.712) * CFrame.Angles(math.rad(-28), 0, 0), V(0.080, 0.160, 0.012), 0.003, 1)
	builder.Free = 0
	for index, x in { -0.520, -0.405, -0.292 } do
		local pad = CFrame.new(x, if index == 3 then 0.418 else 0.432, -0.700) * CFrame.Angles(math.rad(-33), 0, 0)
		local tall = if index == 3 then 0.125 else 0.082
		builder.Material = K.Floor
		builder.Free = 2
		builder:Box(pad, V(0.066, tall, 0.007), 0.0025, 1)
		builder:Tube({ pad.Position, V(x, 0.52, -0.722), V(x, 0.70, -0.690) }, 0.0085, 8)
		builder.Free = 0
		-- Strips of grip across the pad.
		builder.Material = K.Rubber
		for strip = 1, 5 do
			builder:Box(pad * CFrame.new(0, (strip - 3) * tall * 0.18, 0.0045), V(0.054, tall * 0.07, 0.005), 0.0015, 1)
		end
	end
	builder.Open = 1
end

function Interior.Build(builder: Builder.Builder)
	Band(builder)
	Dash(builder)
	Shell(builder)
	Cage(builder)
	Panel(builder)
	Extras(builder)
	Clutter(builder)
	Column(builder)
	Seat(builder, Slots.DriverX, V(0, -0.075, 0.03))
	-- The co-driver sits low and far back, for the balance of the car, and out of the camera's way.
	Seat(builder, -Slots.DriverX, V(0, -0.12, 0.24))
	Under(builder)
end

return Interior
