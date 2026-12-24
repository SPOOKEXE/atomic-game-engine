--!strict
--!native
-- The long body of the station: modules in a row along X, the hubs that hold the rings, and
-- what hangs on them: tanks, solar panels, radiators and masts. A module is built round its own
-- Z axis, as the kit turns its patches, and `Ring.Stand` lays that axis along the station.
local Kit = require(script.Parent.Parent.DerelictKit)
local Ring = require(script.Parent.Ring)
local Stock = require(script.Parent.Stock)

type Batch = Kit.Batch
type Patch = Kit.Patch
local S, G = Kit.Shape, Kit.Greeble
local v3, C = Vector3.new, CFrame.new
local ID = CFrame.identity

local Spine = {}

-- Metres of one module along the station.
local LONG = 15
Spine.Long = LONG

local MIXED = Stock.Blocks

-- Out from the module's axis at `degrees` of the kit.
local function out(degrees: number, radius: number, z: number): Vector3
	return v3(math.cos(math.rad(degrees)) * radius, math.sin(math.rad(degrees)) * radius, z)
end

-- A band of black glass with a row of windows in it, some of them lit. `v` is its middle.
function Spine.Windows(batch: Batch, patch: Patch, u0: number, u1: number, v: number, high: number, lit: number)
	local random = batch.Random
	Kit.Piece(batch)
	S.Plate(batch, "Black", patch, u0, v - high, u1, v + high, 0.12, 0.03)
	local face = G.Part(patch, 0, 0, patch.Width, patch.Height, 0.12)
	local u = u0 + high * 0.6
	local lamp = if random:NextNumber() < 0.8 then "LampAmber" else "LampWhite"
	-- Rooms are lit, and not windows: two to five side by side share it.
	local room, on = 0, false
	while u < u1 - high * 1.6 do
		if room == 0 then
			room, on = random:NextInteger(2, 5), random:NextNumber() < lit
		end
		room -= 1
		if on and random:NextNumber() < 0.85 then
			S.Plate(batch, lamp, face, u, v - high * 0.45, u + high * 1.1, v + high * 0.45, 0.03, 0.005)
		end
		u += high * 1.65
	end
end

-- A run of pipes along the module at an angle, on stands.
local function mains(batch: Batch, degrees: number, radius: number, pipe: number, surface: string)
	Kit.Piece(batch)
	S.Pipe(batch, surface, { out(degrees, radius, -LONG / 2), out(degrees, radius, LONG / 2) }, pipe, { Caps = false, Flanges = 5 })
	for _, z in { -5, 0, 5 } do
		S.Pipe(batch, "Metal", { out(degrees, radius - pipe * 3, z), out(degrees, radius, z) }, pipe * 0.45, { Caps = false })
	end
end

-- Half of a round module under plates and boxes.
local function drum(batch: Batch, radius: number, scale: number)
	local wall = S.ArcPatch(ID, radius, 0, 180, LONG - 1.6)
	wall.Step = 1
	G.Cover(batch, wall, {
		Scale = scale * 1.15, Density = 0.5, Height = 0.4,
		Panels = Stock.Dark, Blocks = MIXED,
		Lamps = { "LampAmber", "LampWhite", "LampWhite" }, LampChance = 0.35,
	})
	-- Two blankets of foil, crooked, over what must not freeze.
	for blanket = 0, 1 do
		local u, v = wall.Width * (0.1 + blanket * 0.5 + batch.Random:NextNumber(0, 0.2)), batch.Random:NextNumber(1, LONG - 6)
		Kit.Piece(batch)
		S.Plate(batch, "FoilSun", wall, u, v, u + batch.Random:NextNumber(2.2, 4), v + batch.Random:NextNumber(1.8, 3.4), 0.5, 0.14)
	end
	for band = 0, 1 do
		Spine.Windows(batch, wall, wall.Width * (band + 0.1) / 2, wall.Width * (band + 0.55) / 2, batch.Random:NextNumber(2, LONG - 4), 0.42, 0.6)
	end
end

-- Half of an open frame: machines on two of its sides and tanks in two corners.
local function frame(batch: Batch, half: number, scale: number)
	for side = 0, 1 do
		local face = CFrame.Angles(0, 0, side * math.pi / 2) * CFrame.fromMatrix(v3(half, 0, 0), Vector3.zAxis, -Vector3.yAxis, Vector3.xAxis)
		local wide = half * batch.Random:NextNumber(1.1, 1.7)
		local patch = S.FlatPatch(face, LONG - batch.Random:NextNumber(0.5, 3), wide)
		G.Cover(batch, patch, {
			Scale = scale * 1.06, Density = 0.68, Height = 0.55,
			Panels = Stock.Dark, Blocks = MIXED,
			Lamps = { "LampAmber", "LampWhite" }, LampChance = 0.3,
		})
	end
	for corner = 0, 1 do
		local degrees = 45 + corner * 90
		local radius = batch.Random:NextNumber(1.1, 1.9)
		Kit.Piece(batch)
		if batch.Random:NextNumber() < 0.6 then
			S.Tank(batch, if batch.Random:NextNumber() < 0.2 then "White" else "Metal", C(out(degrees, half * 1.3, 0)) * CFrame.Angles(math.pi / 2, 0, 0), radius, LONG - 2.5, 20)
			for _, z in { -4, 0, 4 } do
				S.Collar(batch, "Metal", out(degrees, half * 1.3, z), Vector3.zAxis, radius * 0.86, 0.4)
			end
		else
			mains(batch, degrees, half * 1.35, radius * 0.45, "Metal")
			mains(batch, degrees + 14, half * 1.35, radius * 0.3, "Aluminium")
		end
	end
end

-- Half of a module under long bent shields, with dark gaps full of windows between them.
local function shielded(batch: Batch, radius: number, scale: number)
	local core = S.ArcPatch(ID, radius - 1.6, 0, 180, LONG - 0.4)
	core.Step = 1
	G.Cover(batch, core, {
		Scale = scale * 1.2, Density = 0.5, Height = 0.3, Panels = { "Black", "Metal", "Black" }, Blocks = { "Metal", "Black", "Aluminium" },
		LampChance = 0.25, Lamps = { "LampAmber", "LampWhite" },
	})
	local degrees = batch.Random:NextNumber(0, 14)
	while degrees < 164 do
		local wide = math.min(batch.Random:NextNumber(26, 54), 176 - degrees)
		local surface = ({ "Metal", "Black", "Metal", "White", "Black", "Metal" })[batch.Random:NextInteger(1, 6)]
		local shield = S.ArcPatch(ID, radius, degrees, wide, LONG - 1.4)
		Kit.Piece(batch)
		local halves = batch.Random:NextInteger(1, 3)
		for piece = 0, halves - 1 do
			local v0, v1 = shield.Height * piece / halves, shield.Height * (piece + 1) / halves
			Kit.Piece(batch)
			S.Plate(batch, surface, shield, 0, v0 + 0.06, shield.Width, v1 - 0.06, 0.3, 0.08)
			if batch.Random:NextNumber() < 0.6 then
				local top = G.Part(shield, 0, v0, shield.Width, v1, 0.3)
				G.Vent(batch, "Metal", G.Part(top, shield.Width * 0.1, 0.6, shield.Width * 0.1 + 1.8, 1.9), 0.1)
			end
		end
		if batch.Random:NextNumber() < 0.55 then
			Spine.Windows(batch, G.Part(shield, 0, 0, shield.Width, shield.Height, 0.3), 0.4, shield.Width - 0.4, batch.Random:NextNumber(2, LONG - 4), 0.36, 0.6)
		end
		degrees += wide + batch.Random:NextNumber(5, 16)
	end
	mains(batch, batch.Random:NextNumber(0, 180), radius + 0.7, 0.35, "Aluminium")
end

export type Modules = { Stock.Item }
-- The kinds of module. Each is a half that stands twice, back to back, round one core.
function Spine.Modules(prefix: string, scale: number): Modules
	local kinds: { (Batch) -> () } = {
		function(b) drum(b, 8.2, scale) end,
		function(b) frame(b, 6.6, scale) end,
		function(b) shielded(b, 9.6, scale) end,
		function(b) drum(b, 9.2, scale * 1.25) end,
		function(b) shielded(b, 8.6, scale) end,
	}
	local core = Stock.Make(prefix .. "Core", function(batch)
		S.Truss(batch, "Metal", v3(0, 0, -LONG / 2), v3(0, 0, LONG / 2), 12.6, { Radius = 0.32, Bays = 3, Joints = false })
		for _, z in { -LONG / 2 + 0.4, LONG / 2 - 0.4 } do
			Kit.Piece(batch)
			S.Cylinder(batch, "Metal", C(0, 0, z) * CFrame.Angles(math.pi / 2, 0, 0), 8.9, 0.8, { Bevel = 0.12, Sides = 40 })
		end
	end, { Detail = 0.25, Seed = 40 })
	local items: Modules = {}
	for index, build in kinds do
		local half = Stock.Make(prefix .. index, build, { Detail = 0.25, Seed = 40 + index })
		task.wait()
		items[index] = Stock.Group({
			{ Item = core, At = ID },
			{ Item = half, At = ID },
			{ Item = half, At = CFrame.Angles(math.pi, 0, 0) },
		})
	end
	return items
end

-- A hub stands in the shade of its ring in every shot, so its paint is paler than the spine's.
local HUB = { Metal = Stock.Shade(98, 97, 96), Aluminium = Stock.Shade(124, 121, 116), White = Stock.Shade(168, 165, 158) }
-- Its arms stand out into the sun, and shot 5 sees their feet from thirty metres.
local ARM = { Metal = Stock.Shade(74, 74, 75), Aluminium = Stock.Shade(96, 94, 90) }

-- What holds a ring: a thick drum with black and white fields, and lattice arms. The drum is
-- one quarter four times and the arms are one.
function Spine.Hub(): Stock.Item
	local long, radius = 25, 12.5
	local quarter = Stock.Make("HubWall", function(batch)
		-- Its near end is under a ribbed shell: there the camera of shot 5 passes, and blocks alone are a
		-- heap to it and no ship.
		local open = 17.5
		local wall = S.ArcPatch(C(0, 0, (open - long) / 2), radius, 0, 90, open)
		wall.Step = 1
		G.Cover(batch, wall, {
			Scale = 4.1, Density = 0.48, Height = 0.32, Panels = Stock.Dark, Blocks = MIXED,
			Lamps = { "LampAmber", "LampWhite" }, LampChance = 0.35,
		})
		for band = 0, 1 do
			Spine.Windows(batch, G.Part(wall, 0, 0, wall.Width, wall.Height, 0.5), wall.Width * (band + 0.1) / 2, wall.Width * (band + 0.8) / 2, batch.Random:NextNumber(4, open - 4), 0.55, 0.75)
		end
		local outline = { { X = 12.95, Y = open - long / 2, NX = 1, NY = 0, Edge = 0 } }
		for rib = 0, 3 do
			local y = open - long / 2 + 0.9 + rib * 1.75
			for _, corner in { { 12.95, 0, 1, 0, 0 }, { 13.55, 0.15, 0.6, -0.8, 0.8 }, { 13.55, 0.6, 0.6, 0.8, 0.8 }, { 12.95, 0.75, 1, 0, 0 } } do
				table.insert(outline, { X = corner[1], Y = y + corner[2], NX = corner[3], NY = corner[4], Edge = corner[5] })
			end
		end
		table.insert(outline, { X = 12.95, Y = long / 2, NX = 1, NY = 0, Edge = 0 })
		Kit.Piece(batch)
		-- One tone out of the plain ones: the shader reads rust and straw out of other numbers.
		batch.Seed = 0.85
		S.Lathe(batch, "White", CFrame.Angles(math.pi / 2, 0, 0), outline, 10, 0.25)
		for _, degrees in { 8, 52 } do
			S.Box(batch, "Metal", CFrame.Angles(0, 0, math.rad(degrees)) * C(13.4, 0, open - long / 2 + 3.5), v3(0.5, 0.7, 6.6), 0.08)
		end
	end, { Detail = 0.25, Seed = 77, Paint = HUB })
	local hoops = Stock.Make("HubHoops", function(batch)
		for _, z in { -long / 2, -long * 0.18, long * 0.2, long / 2 } do
			Kit.Piece(batch)
			batch.Seed = 0.85
			S.Cylinder(batch, "Metal", C(0, 0, z) * CFrame.Angles(math.pi / 2, 0, 0), radius + 1.1, 1, { Bevel = 0.2, Sides = 40 })
		end
	end, { Detail = 0.25, Seed = 78, Paint = HUB })
	local arm = Stock.Make("HubArm", function(batch)
		-- A foot like the root of a crane: a thick plate, a cone with struts round it, and what feeds
		-- the arm all over the plate. Then a lattice, and a cap at the street.
		local random = batch.Random
		local foot = CFrame.fromMatrix(out(0, radius, 0), Vector3.zAxis, out(0, 1, 0):Cross(Vector3.zAxis), out(0, 1, 0))
		local upright = CFrame.Angles(math.pi / 2, 0, 0)
		Kit.Piece(batch)
		S.Box(batch, "Metal", foot * C(0, 0, 0.3), v3(11, 11, 1), 0.12)
		Kit.Piece(batch)
		S.Cylinder(batch, "Metal", foot * C(0, 0, 3) * upright, 4.3, 4.6, { Sides = 12, Top = 2.9, Bevel = 0.1 })
		for _, collar in { { 1.1, 4.7 }, { 3.2, 3.8 }, { 5.2, 3.2 } } do
			Kit.Piece(batch)
			S.Cylinder(batch, "Aluminium", foot * C(0, 0, collar[1]) * upright, collar[2], 0.3, { Sides = 12, Bevel = 0.06 })
		end
		for strut = 0, 7 do
			local angle = (strut + 0.5) / 8 * math.pi * 2
			local way = v3(math.cos(angle), math.sin(angle), 0)
			S.Pipe(batch, "Metal", { foot:PointToWorldSpace(way * 5.3 + v3(0, 0, 0.8)), foot:PointToWorldSpace(way * 3.1 + v3(0, 0, 5)) }, 0.17, { Sides = 6, Caps = false })
		end
		for _ = 1, 22 do
			local size = v3(random:NextNumber(0.35, 1.3), random:NextNumber(0.35, 1.5), random:NextNumber(0.25, 1.1))
			local x, y = random:NextNumber(-4.9, 4.9), random:NextNumber(-4.9, 4.9)
			-- Those that would stand in the cone go out to the rim of the plate.
			if x * x + y * y < 23 then
				x = if x < 0 then -4.8 else 4.8
			end
			Kit.Piece(batch)
			S.Box(batch, if random:NextNumber() < 0.75 then "Metal" else "Aluminium", foot * C(x, y, 0.8 + size.Z / 2), size, 0.05)
		end
		for line = -1, 1 do
			S.Pipe(batch, "Aluminium", {
				foot:PointToWorldSpace(v3(line * 1.1, -5.3, 1)), foot:PointToWorldSpace(v3(line * 0.9, -4.1, 1.5)), foot:PointToWorldSpace(v3(line * 0.7, -2.9, 5.4)),
			}, 0.16, { Bend = 0.5, Sides = 6 })
		end
		local from, to = radius + 5, Ring.Street - 1
		S.Truss(batch, "Metal", out(0, from, 0), out(0, to, 0), 4.2, { Radius = 0.42, Bays = 6, Joints = false })
		for _, z in { -0.7, 0.7 } do
			S.Pipe(batch, "Aluminium", { out(0, from, z), out(0, to, z) }, 0.3, { Caps = false })
		end
		Kit.Piece(batch)
		S.Box(batch, "Orange", foot * C(0, 0, to - radius - 0.4), v3(6, 6, 0.9), 0.1)
		S.Box(batch, "Metal", foot * C(0, 0, to - radius + 0.7), v3(8, 7, 1.6), 0.15)
	end, { Detail = 0.5, Seed = 79, Paint = ARM })
	local members = { { Item = hoops, At = ID } }
	for turn = 0, 3 do
		table.insert(members, { Item = quarter, At = CFrame.Angles(0, 0, turn * math.pi / 2) })
	end
	for turn = 0, 4 do
		table.insert(members, { Item = arm, At = CFrame.Angles(0, 0, math.pi / 2 + turn * math.pi * 0.4) })
	end
	return Stock.Group(members)
end

-- A tank in gold foil: ribs along all of it, dark bands and white end caps. It lies along Z on two
-- saddles, whose struts go down -Y as far as the hull it is put on.
function Spine.Tank(radius: number, long: number): Stock.Item
	return Stock.Make("Tank", function(batch)
		local lying = CFrame.Angles(math.pi / 2, 0, 0)
		local outline = {}
		local ribs = math.floor(long / (radius * 0.34))
		for step = 0, ribs * 4 do
			local t = step / (ribs * 4)
			local wave = math.abs(math.sin(t * ribs * math.pi)) ^ 0.6
			local slope = math.cos(t * ribs * math.pi) * (if math.sin(t * ribs * math.pi) < 0 then -1 else 1)
			local ny = -slope * 0.6
			table.insert(outline, { X = radius * (0.93 + 0.07 * wave), Y = (t - 0.5) * long, NX = math.sqrt(1 - ny * ny), NY = ny, Edge = 0 })
		end
		Kit.Piece(batch)
		S.Lathe(batch, "FoilSun", lying, outline, 22)
		for _, side in { -1, 1 } do
			Kit.Piece(batch)
			S.Tank(batch, "White", C(0, 0, side * long / 2) * lying, radius * 0.94, radius * 1.5, 24)
			S.Cylinder(batch, "White", C(0, 0, side * (long / 2 - 0.3)) * lying, radius * 1.05, 0.7, { Bevel = 0.1, Sides = 28, Open = false })
		end
		for _, share in { -0.2, 0.16 } do
			S.Cylinder(batch, "Metal", C(0, 0, share * long) * lying, radius * 1.04, 0.8, { Bevel = 0.1, Sides = 28 })
		end
		for _, share in { -0.2, 0.16 } do
			Kit.Piece(batch)
			local z = share * long
			for _, side in { -1, 1 } do
				S.Pipe(batch, "Metal", { v3(side * radius * 1.04, radius * 0.1, z), v3(side * radius * 0.98, -radius * 0.75, z), v3(side * radius * 0.5, -radius * 1.8, z) }, 0.34, { Bend = 0.8 })
				S.Pipe(batch, "Metal", { v3(side * radius * 0.7, -radius * 0.85, z), v3(-side * radius * 0.5, -radius * 1.8, z) }, 0.22, { Caps = false })
				S.Pipe(batch, "Metal", { v3(side * radius * 0.5, -radius * 1.6, z), v3(side * radius * 0.5, -radius * 0.9, z * 0.35) }, 0.2, { Caps = false })
			end
			S.Box(batch, "Aluminium", C(0, -radius * 1.42, z), v3(radius * 1.5, 0.5, 1.6), 0.08)
		end
		-- The line that feeds it.
		S.Pipe(batch, "Aluminium", { v3(0, 0, long / 2 + radius * 0.6), v3(0, -radius * 0.2, long / 2 + radius * 1.05), v3(0, -radius * 1.8, long / 2 + radius * 0.9) }, 0.26, { Bend = 0.9 })
		-- The cradle.
		for _, degrees in { 60, 180, 300 } do
			S.Pipe(batch, "Metal", { out(degrees, radius * 1.12, -long / 2), out(degrees, radius * 1.12, long / 2) }, 0.24, { Caps = true })
		end
	end, { Detail = 0.5, Seed = 5 })
end

-- A wing of solar cells, its middle at the origin, facing +Z, on an arm down -Y.
function Spine.Wing(width: number, height: number): Stock.Item
	return Stock.Make("Wing", function(batch)
		local columns, rows = math.round(width / 4), math.round(height / 4)
		for _, side in { 0, 1 } do
			local face = S.FlatPatch(CFrame.Angles(0, side * math.pi, 0) * C(0, 0, 0.1), width, height)
			for column = 0, columns - 1 do
				for row = 0, rows - 1 do
					Kit.Piece(batch)
					S.Plate(batch, if side == 0 then "Solar" else "Metal", face, width * column / columns + 0.1, height * row / rows + 0.1, width * (column + 1) / columns - 0.1, height * (row + 1) / rows - 0.1, 0.06, 0.02)
				end
			end
		end
		S.Box(batch, "Aluminium", ID, v3(width, height, 0.2), 0.03)
		for _, side in { -1, 1 } do
			S.Box(batch, "Aluminium", C(side * width / 2, 0, 0), v3(0.3, height + 0.4, 0.5), 0.05)
			S.Box(batch, "Aluminium", C(0, side * height / 2, 0), v3(width + 0.4, 0.3, 0.5), 0.05)
			S.Box(batch, "Orange", C(side * width * 0.28, -height / 2 - 0.5, 0), v3(2.2, 0.9, 0.9), 0.08)
			S.Truss(batch, "Metal", v3(side * width * 0.28, -height / 2 - 0.8, 0), v3(side * width * 0.2, -height / 2 - 6.5, 0), 1, { Radius = 0.12, Joints = false })
			S.Box(batch, "LampWhite", C(side * width / 2, height / 2, 0), v3(0.35, 0.35, 0.35), 0.05)
		end
	end, { Detail = 0.25, Seed = 9 })
end

-- A mast on three legs with a lamp on its tip, along +Y. Shot 14 sees it from 400 m, where a
-- pixel is a quarter of a metre, so nothing on it is thinner than that, nor on the aerials.
function Spine.Mast(high: number): Stock.Item
	return Stock.Make("Mast", function(batch)
		local waist = high * 0.62
		for leg = 0, 2 do
			local angle = leg * math.pi * 2 / 3
			local foot = v3(math.cos(angle) * high * 0.2, 0, math.sin(angle) * high * 0.2)
			S.Pipe(batch, "Metal", { foot, v3(0, waist, 0) + foot * 0.1 }, 0.3, { Caps = false })
		end
		S.Truss(batch, "Metal", Vector3.zero, v3(0, high * 0.8, 0), 1.8, { Radius = 0.3, Sides = 3, Bays = 14, Joints = false })
		for step, share in { 0.34, 0.62, 0.8 } do
			S.Box(batch, "Aluminium", C(0, high * share, 0), v3(3.1 - step * 0.6, 0.45, 3.1 - step * 0.6), 0.06)
		end
		S.Pipe(batch, "Metal", { v3(0, high * 0.8, 0), v3(0, high, 0) }, 0.2)
		S.Box(batch, "LampAmber", C(0, high, 0), v3(0.7, 0.7, 0.7), 0.1)
	end, { Detail = 0.5, Seed = 3 })
end

-- A stack of small aerials, along +Y.
function Spine.Aerial(high: number, seed: number): Stock.Item
	return Stock.Make("Aerial", function(batch)
		local random = batch.Random
		S.Pipe(batch, "Metal", { Vector3.zero, v3(0, high, 0) }, math.max(high * 0.012, 0.2), { Caps = true })
		local y, size = high * 0.04, high * 0.26
		while y < high * 0.86 do
			Kit.Piece(batch)
			S.Box(batch, if random:NextNumber() < 0.5 then "Metal" else "Aluminium", C(0, y, 0) * CFrame.Angles(0, random:NextNumber(0, 1), 0), v3(size, math.max(high * random:NextNumber(0.015, 0.05), 0.4), size * random:NextNumber(0.6, 1)), 0.04)
			y += high * random:NextNumber(0.05, 0.11)
			size *= 0.84
		end
		for _ = 1, 4 do
			local at = high * random:NextNumber(0.2, 0.7)
			local reach = high * random:NextNumber(0.06, 0.16)
			S.Pipe(batch, "Metal", { v3(-reach, at, 0), v3(reach, at, 0) }, 0.18)
		end
	end, { Detail = 0.5, Seed = seed })
end

return Spine
