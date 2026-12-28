--!strict
--!native
-- The three rings: a white shell that is open towards the middle, and in it a street of
-- machinery. A ring is 12 sectors of 30 degrees out of a few that are built once.
--
-- Places on a ring are given as an angle in degrees and metres along the station. 0 is the side
-- that looks to +Z, where the camera flies, and 90 is up.
local Kit = require(script.Parent.Parent.DerelictKit)
local Mesh = require(script.Parent.Parent.DerelictKit.Mesh)
local Stock = require(script.Parent.Stock)
local Plating = require(script.Parent.Plating)

type Batch = Kit.Batch
local S, G = Kit.Shape, Kit.Greeble
local v2 = Vector2.new

local RADIUS = Plating.Radius
-- Metres along the station, from outer to inner side, and of the white rim beside the street.
local WIDTH, DEPTH, LIP = 27, 11, 2.2
local OUTER_CORNER, INNER_CORNER = 4.6, 0.9
-- The street lies this far below the rim.
local SUNK = 2.6
local STREET = RADIUS - DEPTH + SUNK
local SECTOR = 30

local Ring = { Width = WIDTH, Depth = DEPTH, Radius = RADIUS, Street = STREET }

-- The kit turns its rings round Z from +X. This stands such a ring round X, so that an angle of
-- the kit is 180 degrees less the angle used here.
local STAND = CFrame.fromMatrix(Vector3.zero, -Vector3.zAxis, Vector3.yAxis, Vector3.xAxis)
Ring.Stand = STAND

-- Out from the axis at an angle, in set space.
function Ring.Out(degrees: number): Vector3
	return Vector3.new(0, math.sin(math.rad(degrees)), math.cos(math.rad(degrees)))
end

-- A frame on the ring: +Y out from the axis, +X along the station, at a radius.
function Ring.Frame(x: number, degrees: number, radius: number, along: number): CFrame
	local out = Ring.Out(degrees)
	return CFrame.fromMatrix(Vector3.new(x + along, 0, 0) + out * radius, Vector3.xAxis, out, Vector3.xAxis:Cross(out))
end

-- The section of the shell, from the foot of one rim round the outside to the other. X points
-- out from the axis and Y against the station's X.
local function section(): { any }
	local outline = {}
	local inner, outer, half = -DEPTH / 2, DEPTH / 2, WIDTH / 2
	local function flat(x: number, y: number, nx: number, ny: number)
		table.insert(outline, { X = x, Y = y, NX = nx, NY = ny, Edge = 0 })
	end
	local function bend(x: number, y: number, radius: number, from: number, steps: number)
		for step = 0, steps do
			local angle = math.rad(from + 90 * step / steps)
			local nx, ny = math.cos(angle), math.sin(angle)
			flat(x + nx * radius, y + ny * radius, nx, ny)
		end
	end
	flat(inner + SUNK, -half + LIP, 0, 1)
	flat(inner + 0.1, -half + LIP, 0, 1)
	flat(inner, -half + LIP - 0.1, -1, 0)
	bend(inner + INNER_CORNER, -half + INNER_CORNER, INNER_CORNER, 180, 3)
	bend(outer - OUTER_CORNER, -half + OUTER_CORNER, OUTER_CORNER, 270, 7)
	bend(outer - OUTER_CORNER, half - OUTER_CORNER, OUTER_CORNER, 0, 7)
	bend(inner + INNER_CORNER, half - INNER_CORNER, INNER_CORNER, 90, 3)
	flat(inner, half - LIP + 0.1, -1, 0)
	flat(inner + 0.1, half - LIP, 0, -1)
	flat(inner + SUNK, half - LIP, 0, -1)
	return outline
end
local SECTION = section()

-- The shell between two angles of the kit.
local function shell(batch: Batch, from: number, degrees: number)
	local steps = math.max(2, math.ceil(degrees / 1.5))
	local frames: { CFrame }, along: { number } = {}, {}
	for step = 0, steps do
		local angle = math.rad(from + degrees * step / steps)
		local out = Vector3.new(math.cos(angle), math.sin(angle), 0)
		local forward = Vector3.new(-math.sin(angle), math.cos(angle), 0)
		frames[step + 1] = CFrame.fromMatrix(out * (RADIUS - DEPTH / 2), out, forward:Cross(out), forward)
		along[step + 1] = angle * RADIUS
	end
	Kit.Piece(batch)
	S.Sweep(batch, "Hull", frames, along, SECTION, { Closed = false })
end

-- What stands proud of the white: a joint band at each end of a sector, a service track along
-- the middle, hatches, boxes and rails at the corners.
local function dress(batch: Batch, from: number, degrees: number, track: boolean)
	local random = batch.Random
	local tread = S.ArcPatch(CFrame.identity, RADIUS, from, degrees, WIDTH - OUTER_CORNER * 2)
	local wide, high = tread.Width, tread.Height
	-- The joint: two low ribs with clamps between them.
	for _, u in { 0.35, 1.25 } do
		S.Plate(batch, "White", tread, u, 0, u + 0.28, high, 0.22, 0.05)
	end
	for clamp = 0, 11 do
		if random:NextNumber() < 0.8 then
			local v = high * (clamp + 0.3) / 12
			S.Plate(batch, if random:NextNumber() < 0.7 then "White" else "Metal", tread, 0.2, v, 1.7, v + random:NextNumber(0.4, 0.8), 0.42, 0.06)
		end
	end
	if track then
		local v = high / 2
		S.Plate(batch, "Black", tread, 2.2, v - 0.9, wide - 0.3, v + 0.9, 0.06, 0.02)
		for _, side in { -0.95, 0.75 } do
			S.Plate(batch, "Metal", tread, 2.2, v + side, wide - 0.3, v + side + 0.2, 0.36, 0.04)
		end
		for u = 2.6, wide - 1, 1.25 do
			S.Plate(batch, "Metal", tread, u, v - 0.75, u + 0.22, v + 0.75, 0.2, 0.03)
		end
	end
	for _ = 1, 7 do
		local long, tall = random:NextNumber(0.6, 2.6), random:NextNumber(0.5, 1.4)
		local u = random:NextNumber(2.5, wide - long - 0.5)
		local v = if random:NextNumber() < 0.5 then random:NextNumber(0.2, high * 0.38) else random:NextNumber(high * 0.62, high - tall - 0.2)
		local rise = random:NextNumber(0.08, 0.4)
		Kit.Piece(batch)
		local surface = if random:NextNumber() < 0.55 then "White" elseif random:NextNumber() < 0.6 then "Metal" else "Aluminium"
		S.Plate(batch, surface, tread, u, v, u + long, v + tall, rise)
		if rise > 0.2 and long > 1.2 then
			G.Vent(batch, "Metal", G.Part(tread, u + 0.15, v + 0.12, u + long - 0.15, v + tall - 0.12, rise), 0.08)
		end
	end
	-- Handrails where the tread turns into the sides.
	for _, side in { -1, 1 } do
		if random:NextNumber() < 0.7 then
			local start = random:NextNumber(2, wide * 0.4)
			G.Pipes(batch, "Metal", G.Part(tread, 0, 0, wide, high, 0.22), start, start + random:NextNumber(8, wide * 0.55), high / 2 + side * (high / 2 - 0.1), 0.05, 1)
		end
	end
	-- Boxes and vents on the sides, along the inner rim. They are broad and flat: the low sun of
	-- shot 14 draws a long black shadow behind anything that stands out from the lit rim.
	for _, side in { -1, 1 } do
		for _ = 1, 4 do
			local angle = 180 - (from + random:NextNumber(3, degrees - 3))
			local place = Ring.Frame(0, angle, RADIUS - random:NextNumber(6.4, 9), side * (WIDTH / 2 - 0.05))
			local size = Vector3.new(random:NextNumber(0.2, 0.34), random:NextNumber(1.2, 2.6), random:NextNumber(1.6, 4.4))
			Kit.Piece(batch)
			S.Box(batch, "White", STAND:Inverse() * place, size, 0.06)
		end
	end
end

-- The machinery inside the wreck, where nothing large is whole.
local function street(batch: Batch, from: number, degrees: number, scale: number)
	local wide = WIDTH - LIP * 2
	local floor = S.ArcPatch(CFrame.identity, STREET, from, degrees, wide, true)
	floor.Step = 1
	G.Cover(batch, floor, {
		Scale = scale,
		Density = 0.72,
		Height = 0.5,
		Panels = Stock.Dark,
		Blocks = { "Metal", "Metal", "Black", "Sage", "Metal", "Aluminium", "Metal", "Metal" },
		Pipes = { "Metal", "Aluminium", "Rubber" },
		Lamps = { "LampWhite", "LampAmber", "LampCold" },
		-- A lamp is a pixel from 400 m, so few of them, or the ring glitters.
		LampChance = 0.28,
	})
end

-- What stands in a half street: from and to in shares of its length and width, metres high, and what
-- is on its roof. Large houses with lanes between them give the small machinery a size.
type House = { number | string }
-- None is higher than the orange feet of the arms, which would be buried.
local PLANS: { { House } } = {
	{ { 0.03, 0.05, 0.6, 0.4, 1.15, "ribs" }, { 0.66, 0.04, 0.97, 0.52, 0.8, "fan" }, { 0.03, 0.72, 0.97, 0.94, 0.7, "tanks" } },
	{ { 0.04, 0.34, 0.97, 0.66, 1.2, "ribs" }, { 0.03, 0.05, 0.42, 0.27, 0.9, "fan" }, { 0.5, 0.73, 0.97, 0.96, 0.7, "" } },
	{ { 0.03, 0.05, 0.97, 0.24, 0.6, "tanks" }, { 0.4, 0.31, 0.97, 0.68, 0.9, "fan" }, { 0.03, 0.75, 0.58, 0.95, 1.1, "ribs" } },
}
-- And where the small machinery is, in the same shares.
local YARDS: { { { number } } } = {
	{ { 0.02, 0.45, 0.6, 0.69 }, { 0.66, 0.55, 0.98, 0.7 } },
	{ { 0.46, 0.03, 0.98, 0.31 }, { 0.02, 0.7, 0.46, 0.97 } },
	{ { 0.02, 0.29, 0.36, 0.71 }, { 0.62, 0.72, 0.98, 0.97 } },
}

-- Half a sector of the machinery inside, seen from the middle of the station and across the gap.
local function quarter(batch: Batch, kind: number)
	local floor = S.ArcPatch(CFrame.identity, STREET, 0, SECTOR / 2, WIDTH - LIP * 2, true)
	floor.Step = 1
	local long, wide = floor.Width, floor.Height
	Kit.Piece(batch)
	S.Ground(batch, "Black", floor, 0.4)
	for index, house in PLANS[kind] do
		local u0, v0, u1, v1, high = house[1] :: number * long, house[2] :: number * wide, house[3] :: number * long, house[4] :: number * wide, house[5] :: number
		Kit.Piece(batch)
		S.Plate(batch, if index == 2 then "Aluminium" else "Metal", floor, u0, v0, u1, v1, high)
		local roof = G.Part(floor, u0 + 0.5, v0 + 0.5, u1 - 0.5, v1 - 0.5, high)
		if house[6] == "ribs" then
			for rib = 0, 3 do
				local at = roof.Width * (rib + 0.3) / 4
				S.Plate(batch, "Metal", roof, at, 0, at + 0.45, roof.Height, 0.4)
			end
		elseif house[6] == "fan" then
			local size = math.min(roof.Width, roof.Height) * 0.36
			Kit.Piece(batch)
			S.Cylinder(batch, "Black", roof.At(roof.Width / 2, roof.Height / 2, 0.3) * CFrame.Angles(math.pi / 2, 0, 0), size, 0.7, { Sides = 14 })
		elseif house[6] == "tanks" then
			for tank = 0, 1 do
				local line: { Vector3 } = {}
				for step = 0, 4 do
					table.insert(line, roof.At(roof.Width * step / 4, roof.Height * (0.25 + tank * 0.5), 0.5).Position)
				end
				Kit.Piece(batch)
				S.Pipe(batch, if tank == 0 then "Aluminium" else "Metal", line, roof.Height * 0.2, { Sides = 10 })
			end
		end
	end
	for _, yard in YARDS[kind] do
		G.Cover(batch, G.Part(floor, yard[1] * long, yard[2] * wide, yard[3] * long, yard[4] * wide), {
			Scale = 3.7, Density = 0.72, Height = 0.4, Ground = "",
			Panels = Stock.Dark,
			Blocks = { "Metal", "Metal", "Black", "Sage", "Metal", "Aluminium", "Metal", "Metal" },
			Pipes = { "Metal", "Aluminium", "Rubber" },
			Lamps = { "LampWhite", "LampAmber", "LampCold" },
			-- A lamp is a pixel from 400 m, so few of them, or the ring glitters.
			LampChance = 0.4,
		})
	end
end

-- The streets lie in the hollow of a white ring: the darker they are, the bigger it looks.
local INNER = { Metal = Stock.Shade(66, 66, 68), Aluminium = Stock.Shade(94, 92, 88), Sage = Stock.Shade(50, 60, 47) }

export type Wear = { [string]: any }
-- Sectors of 30 degrees, their first ends at 0 of the kit. Three skins and three half streets
-- make six, so a ring does not show where it repeats. The half streets come along for the tear.
function Ring.Sectors(wear: Wear): ({ Stock.Item }, { Stock.Item })
	local streets: { Stock.Item }, skins: { Stock.Item } = {}, {}
	for kind = 1, 3 do
		streets[kind] = Stock.Make("Street" .. kind, function(batch)
			quarter(batch, kind)
		end, { Detail = 0.25, Seed = kind, Paint = INNER })
		task.wait()
		skins[kind] = Stock.Make("Skin" .. kind, function(batch)
			shell(batch, 0, SECTOR)
			dress(batch, 0, SECTOR, kind == 1)
		end, { Detail = 0.5, Seed = 10 + kind, Wear = wear })
	end
	local sectors: { Stock.Item } = {}
	for index, mix in { { 1, 1, 2 }, { 2, 3, 1 }, { 3, 2, 3 }, { 1, 2, 1 }, { 2, 1, 3 }, { 3, 3, 2 } } do
		sectors[index] = Stock.Group({
			{ Item = skins[mix[1]], At = CFrame.identity },
			{ Item = streets[mix[2]], At = CFrame.identity },
			{ Item = streets[mix[3]], At = CFrame.Angles(0, 0, math.rad(SECTOR / 2)) },
		})
	end
	return sectors, streets
end

-- Metres round the section, and the place and the way out of the shell there.
local ROUND: { number } = { 0 }
for index = 2, #SECTION do
	local a, b = SECTION[index - 1], SECTION[index]
	ROUND[index] = ROUND[index - 1] + math.sqrt((a.X - b.X) ^ 2 + (a.Y - b.Y) ^ 2)
end
local PERIMETER = ROUND[#ROUND]
local function sectionAt(metres: number): (Vector2, Vector2, Vector2)
	local index = 2
	while index < #SECTION and ROUND[index] < metres do
		index += 1
	end
	local a, b = SECTION[index - 1], SECTION[index]
	local share = math.clamp((metres - ROUND[index - 1]) / math.max(ROUND[index] - ROUND[index - 1], 1e-6), 0, 1)
	local along = (v2(b.X, b.Y) - v2(a.X, a.Y)).Unit
	local normal = v2(a.NX, a.NY):Lerp(v2(b.NX, b.NY), share).Unit
	return v2(a.X, a.Y):Lerp(v2(b.X, b.Y), share), along, normal
end

-- Ground that runs round the section and on past the end of the shell at `edge`, `way` 1 or -1
-- for the side of growing angles. `deep` is how far under the skin it lies.
local function rim(edge: number, way: number, deep: number): any
	return {
		Width = PERIMETER,
		Height = 0.4,
		Step = math.huge,
		At = function(u: number, v: number, h: number): CFrame
			local place, along, normal = sectionAt(if way > 0 then u else PERIMETER - u)
			local radius = RADIUS - DEPTH / 2 + place.X + normal.X * (h - deep)
			local angle = math.rad(edge) + way * (v - 0.4) / RADIUS
			local out, forward = Vector3.new(math.cos(angle), math.sin(angle), 0), Vector3.new(-math.sin(angle), math.cos(angle), 0)
			local across = -Vector3.zAxis
			local at = out * radius + across * (place.Y + normal.Y * (h - deep))
			local x = (out * along.X + across * along.Y) * way
			local z = (out * normal.X + across * normal.Y).Unit
			return CFrame.fromMatrix(at, x, forward * way, z)
		end,
	}
end

-- How far the hull reaches at places across the ring, in metres past its broken end: pairs of
-- metres along the station and that reach, in order.
export type Bite = { Vector2 }
local function reachOf(bite: Bite, z: number): number
	for index = 2, #bite do
		local a, b = bite[index - 1], bite[index]
		if z <= b.X then
			return a.Y + (b.Y - a.Y) * math.clamp((z - a.X) / (b.X - a.X), 0, 1)
		end
	end
	return bite[#bite].Y
end

-- The last metres of the skin, torn into flaps. Each is a strip of the shell as far as it held, and
-- its end curls out or in by itself, or it was ripped off early and shows what is under it. `base`
-- is where the whole shell ends. The shelter of a vertex tells the plating how scorched it is.
local function flaps(batch: Batch, edge: number, way: number, base: number, bite: Bite)
	local random = batch.Random
	local ground = rim(edge, way, 0)
	local front, back = Mesh.Bag(batch, "Hull"), Mesh.Bag(batch, "Burnt")
	local u = 0
	while u < PERIMETER - 0.05 do
		local wide = math.min(random:NextNumber(1, 3.8), PERIMETER - u)
		if PERIMETER - u - wide < 0.6 then
			wide = PERIMETER - u
		end
		local function across(metres: number): number
			return -(sectionAt(if way > 0 then metres else PERIMETER - metres)).Y
		end
		local reach = reachOf(bite, across(u + wide / 2)) + random:NextNumber(-1.4, 1.4)
		if random:NextNumber() < 0.16 then
			reach -= random:NextNumber(1.6, 3.6)
		end
		reach = math.max(reach, base + 1.5)
		local curl = math.min(random:NextNumber(1.2, 3.8), reach - base - 0.4)
		local lift = curl * (if random:NextNumber() < 0.72 then random:NextNumber(0.15, 1.05) else random:NextNumber(-0.6, 0.1))
		-- One in three rolled right over to the outside, and shows its back and how thick it is.
		if math.noise(u * 0.37, batch.Seed * 9.1, 0.5) > 0.08 and lift > 0 then
			curl = math.min(curl * 1.5, reach - base - 0.4)
			lift = curl * 1.15
			reach -= curl * 0.35
		end
		local lean = random:NextNumber(-0.25, 0.25) * wide
		local columns = math.max(2, math.ceil(wide / 0.55))
		-- The part that held needs a step only so often that it follows the ring.
		local flat = math.max(1, math.ceil((reach - curl - base) / 5))
		local rows = flat + 4
		local teeth: { number } = {}
		for column = 0, columns do
			-- One in four is a deep notch, the others are shallow: teeth of one size are a saw.
			local bitten = random:NextNumber(-1, 0.55)
			teeth[column + 1] = bitten * (if bitten < -0.6 then 1.7 else 0.3) * math.min(1.1, curl * 0.45)
		end
		local places: { Vector3 }, share: { number } = {}, {}
		for row = 0, rows do
			local bent = math.max(0, (row - flat) / 4)
			share[row + 1] = bent
			for column = 0, columns do
				local t = column / columns
				local past = if row <= flat then base + (reach - curl - base) * row / flat else reach - curl + (curl + teeth[column + 1]) * bent * (1 - 0.22 * bent)
				local crease = math.noise(u + t * 2.6, bent * 1.7, batch.Seed * 50) * 0.5 * bent
				local aside = u + wide * (0.5 + (t - 0.5) * (1 - 0.16 * bent)) + lean * bent * bent
				local at = ground.At(math.clamp(aside, 0, PERIMETER), past + ground.Height, lift * bent ^ 1.7 + crease)
				table.insert(places, (batch.Frame * at).Position)
			end
		end
		local function place(column: number, row: number): Vector3
			return places[row * (columns + 1) + column + 1]
		end
		Mesh.Piece(batch)
		-- The skin is two sheets with felt between them, which gape where they tore: `ends` are the
		-- last rows of both, and what closes the gap is the dark edge that makes it a plate.
		local ends: { { Vector3 } } = { {}, {} }
		for _, side in { 1, -1 } do
			local bag = if side == 1 then front else back
			local first = bag.VertexCount
			for row = 0, rows do
				for column = 0, columns do
					local along = place(math.min(column + 1, columns), row) - place(math.max(column - 1, 0), row)
					local on = place(column, math.min(row + 1, rows)) - place(column, math.max(row - 1, 0))
					local normal = along:Cross(on).Unit * side
					local metres = u + wide * column / columns
					local scorch = if side == 1 then math.clamp(0.15 + 0.85 * share[row + 1], 0, 1) * (if row < flat then 0 else 1) else 0.3
					if row == rows then
						table.insert(ends[if side == 1 then 1 else 2], place(column, row) + normal * (if side == 1 then 0.05 else 0.6))
					end
					Mesh.Vertex(bag, place(column, row) + normal * (if side == 1 then 0.05 else 0.05 + 0.55 * share[row + 1]), normal, base + row, if way > 0 then metres else PERIMETER - metres, batch.Seed, share[row + 1], scorch)
				end
			end
			for row = 0, rows - 1 do
				for column = 0, columns - 1 do
					local a = first + row * (columns + 1) + column
					local b = a + columns + 1
					if side == 1 then
						Mesh.Quad(bag, a, a + 1, b + 1, b)
					else
						Mesh.Quad(bag, a, b, b + 1, a + 1)
					end
				end
			end
		end
		-- Bare metal where it tore: against the scorched skin that is what says how thick it is.
		local raw = Mesh.Bag(batch, "Aluminium")
		local lip = raw.VertexCount
		for column = 0, columns do
			local facing = (place(column, rows) - place(column, rows - 1)).Unit
			for _, row in ends do
				Mesh.Vertex(raw, row[column + 1], facing, u + wide * column / columns, 0, batch.Seed, 0, 0.6)
			end
		end
		for column = 0, columns - 1 do
			local a = lip + column * 2
			Mesh.Quad(raw, a, a + 1, a + 3, a + 2)
		end
		u += wide
	end
end

-- What is left of the ring where it broke off: the shell, its last metres in flaps, and the decks
-- behind them with all that was in them. `bite` says how much of the skin is gone where. `streets`
-- is whether the street has to be built here, or comes from elsewhere.
function Ring.Broken(name: string, seed: number, from: number, degrees: number, way: number, bite: Bite, streets: boolean, wear: Wear): Stock.Item
	return Stock.Make(name, function(batch)
		local random = batch.Random
		local edge = if way > 0 then from + degrees else from
		-- Metres from the end back to where the skin is whole, a little less than the piece is long.
		local base = -math.min(math.rad(degrees) * RADIUS, 12.5)
		local whole = degrees + math.deg(base / RADIUS)
		if whole > 1 then
			shell(batch, if way > 0 then from else from + degrees - whole, whole)
		end
		batch.Detail = 0.25
		if whole > 1 then
			dress(batch, from, whole, true)
		end
		if streets then
			street(batch, from + 1, degrees - 1, 3)
		end
		batch.Detail = 0.3
		flaps(batch, edge, way, base, bite)
		S.Torn(batch, "Metal", rim(edge, way, 0.5), { Reach = 2.4, Curl = 0.5, Thickness = 0.08, BackSurface = "Burnt" })
		-- Metres past the skin (or behind it) to a place in the hollow of the ring. All that stands at
		-- one place across the ring goes back with the bite there.
		local shift = 0
		local function inside(past: number, radius: number, z: number): Vector3
			local angle = math.rad(edge) + way * (past + shift) / RADIUS
			return Vector3.new(math.cos(angle) * radius, math.sin(angle) * radius, z)
		end
		local function at(past: number, radius: number, z: number): CFrame
			local angle = math.rad(edge) + way * (past + shift) / RADIUS
			local out, forward = Vector3.new(math.cos(angle), math.sin(angle), 0), Vector3.new(-math.sin(angle), math.cos(angle), 0) * way
			return CFrame.fromMatrix(inside(past, radius, z), out:Cross(forward), out, forward)
		end
		-- The dark behind it all.
		Kit.Piece(batch)
		for slice = -2, 2 do
			local wide = (WIDTH - 1.4) / 5
			shift = reachOf(bite, slice * wide)
			S.Box(batch, "Black", at(-7, RADIUS - 4.4, slice * wide), Vector3.new(wide, 7.6, 0.3))
			S.Box(batch, "Black", at(-4, RADIUS - 4.4, (slice + 0.5) * wide), Vector3.new(0.2, 7.6, 7))
		end
		local decks = { STREET - 0.1, STREET + 2.7, STREET + 5.4, RADIUS - 0.9 }
		for index, radius in decks do
			-- Each deck broke off in strips of its own length.
			local z = -WIDTH / 2 + 1.2
			while z < WIDTH / 2 - 1.4 do
				local wide = math.min(random:NextNumber(1.2, 3.4), WIDTH / 2 - 1.2 - z)
				local past = random:NextNumber(-2.2, 2.6) - (index - 1) * 0.3
				shift = reachOf(bite, z + wide / 2)
				Kit.Piece(batch)
				S.Box(batch, if random:NextNumber() < 0.6 then "Burnt" else "Metal", at((past - 7) / 2, radius, z + wide / 2) * CFrame.Angles(random:NextNumber(-0.03, 0.05), 0, random:NextNumber(-0.03, 0.03)), Vector3.new(wide - 0.08, 0.22, past + 7), 0.02)
				-- Beams stick out from under it.
				if random:NextNumber() < 0.75 then
					local long = past + random:NextNumber(-0.5, 2.4)
					local bent = random:NextNumber(-0.9, 0.5)
					S.Pipe(batch, "Metal", { inside(-6, radius - 0.4, z + 0.3), inside(long * 0.6, radius - 0.4, z + 0.3), inside(long + 0.6, radius - 0.4 + bent, z + 0.3 + bent * 0.6) }, random:NextNumber(0.06, 0.16), { Bend = 0.3 })
				end
				z += wide
			end
			if index == #decks then
				continue
			end
			-- Rooms: walls across, lockers, ducts and a few lamps that still burn.
			for wall = 0, 7 do
				local zed = -WIDTH / 2 + 2 + wall * (WIDTH - 4) / 7 + random:NextNumber(-0.7, 0.7)
				local past = random:NextNumber(-3, 1)
				shift = reachOf(bite, zed)
				Kit.Piece(batch)
				S.Box(batch, if random:NextNumber() < 0.5 then "White" else "Burnt", at((past - 7) / 2, radius + 1.4, zed), Vector3.new(0.14, 2.5, past + 7), 0.02)
			end
			for _ = 1, 16 do
				local size = Vector3.new(random:NextNumber(0.4, 1.8), random:NextNumber(0.4, 2), random:NextNumber(0.4, 1.4))
				local surface = ({ "Metal", "White", "Black", "Sage", "Aluminium", "Orange" })[random:NextInteger(1, 6)]
				local z = random:NextNumber(-WIDTH / 2 + 2, WIDTH / 2 - 2)
				shift = reachOf(bite, z)
				Kit.Piece(batch)
				S.Box(batch, surface, at(random:NextNumber(-4.5, 0.2), radius + size.Y / 2 + 0.2, z) * CFrame.Angles(0, random:NextNumber(-0.4, 0.4), random:NextNumber(-0.15, 0.15)), size, 0.03)
			end
			for _ = 1, 3 do
				local z = random:NextNumber(-10, 10)
				shift = reachOf(bite, z)
				S.Box(batch, "LampAmber", at(random:NextNumber(-4, -1), radius + 2.3, z), Vector3.new(0.8, 0.12, 0.2), 0.02)
			end
		end
		-- Ribs of the hull, bare where the skin is gone.
		for rib = 0, 3 do
			local past = -1.4 + rib * 1.1
			for _, side in { -1, 1 } do
				if random:NextNumber() < 0.75 then
					local z = side * (WIDTH / 2 - 0.6)
					shift = reachOf(bite, z)
					S.Pipe(batch, "Metal", { inside(past, RADIUS - DEPTH + 1, z), inside(past, RADIUS - 5 + random:NextNumber(-2, 2), z), inside(past + random:NextNumber(-0.4, 0.9), RADIUS - 2.4, z - side * 0.8) }, 0.14, { Bend = 0.8 })
				end
			end
			-- Bare ribs where the skin over them is ripped off, three pieces across the ring.
			for piece = -1, 1 do
				shift = reachOf(bite, piece * 8)
				local bent = random:NextNumber(-1.2, 1.4)
				S.Pipe(batch, "Metal", { inside(past, RADIUS - 0.7, piece * 8 - 3.8), inside(past + bent * 0.3, RADIUS - 0.7, piece * 8 + 1), inside(past + bent, RADIUS - 0.7 - bent * 0.4, piece * 8 + random:NextNumber(2, 4.6)) }, 0.16, { Bend = 0.8 })
			end
		end
		-- Long hoops that held the skin reach far past the edge, each bent its own way.
		for hoop = 0, 5 do
			local z = -WIDTH / 2 + 2.5 + hoop * (WIDTH - 5) / 5
			local radius = if hoop % 2 == 0 then RADIUS - 0.8 else RADIUS - 5.5
			shift = reachOf(bite, z)
			local long = random:NextNumber(4, 11)
			local bend, side = random:NextNumber(-3.4, 2.2), random:NextNumber(-2.2, 2.2)
			Kit.Piece(batch)
			S.Pipe(batch, if hoop % 3 == 0 then "Burnt" else "Metal", {
				inside(-3, radius, z), inside(long * 0.45, radius + bend * 0.1, z + side * 0.1), inside(long * 0.8, radius + bend * 0.5, z + side * 0.5), inside(long, radius + bend * 1.2, z + side),
			}, random:NextNumber(0.13, 0.24), { Bend = 1.4, Sides = 8 })
		end
		-- Lines that trail out of the wound in slow bows.
		for _ = 1, 9 do
			local radius, z = random:NextNumber(STREET, RADIUS - 1), random:NextNumber(-WIDTH / 2 + 2, WIDTH / 2 - 2)
			shift = reachOf(bite, z)
			local long, bow, side = random:NextNumber(8, 19), random:NextNumber(-4, 4), random:NextNumber(-5, 5)
			S.Cable(batch, if random:NextNumber() < 0.75 then "Rubber" else "Copper", {
				inside(-2, radius, z), inside(long * 0.3, radius + bow * 0.5, z + side * 0.1), inside(long * 0.62, radius + bow, z + side * 0.6), inside(long * 0.85, radius + bow * 0.4, z + side * 1.1), inside(long, radius - bow * 0.5, z + side),
			}, random:NextNumber(0.05, 0.12))
		end
		-- Pipes, ducts and cables that ran round the ring and hang out now.
		for _ = 1, 26 do
			local radius, z = random:NextNumber(STREET, RADIUS - 1), random:NextNumber(-WIDTH / 2 + 1.2, WIDTH / 2 - 1.2)
			shift = reachOf(bite, z)
			local long = random:NextNumber(0.5, 5)
			local fall, side = random:NextNumber(-1.6, 1.6), random:NextNumber(-1.4, 1.4)
			local surface = ({ "Rubber", "Copper", "Metal", "Rubber", "Aluminium" })[random:NextInteger(1, 5)]
			S.Cable(batch, surface, { inside(-5, radius, z), inside(0, radius, z), inside(long * 0.6, radius + fall * 0.3, z + side * 0.3), inside(long, radius + fall, z + side) }, random:NextNumber(0.03, 0.13))
		end
		-- The wire mesh of the walls hangs out in rags.
		for rag = 0, 2 do
			local z = -10 + rag * 8.6 + random:NextNumber(-1, 1)
			shift = reachOf(bite, z)
			local radius = RADIUS - random:NextNumber(0.6, 3)
			local bow, turn = random:NextNumber(-2.4, 1.6), random:NextNumber(-0.25, 0.25)
			local columns, rows = random:NextInteger(5, 7), random:NextInteger(6, 9)
			local function knot(column: number, row: number): Vector3
				local t = row / rows
				return inside(-1.2 + row * 0.75, radius + bow * t * t + math.sin(column * 0.9) * 0.3 * t, z + column * 0.62 + turn * row)
			end
			Kit.Piece(batch)
			for column = 0, columns do
				local last = rows - random:NextInteger(0, 3)
				S.Pipe(batch, "Burnt", { knot(column, 0), knot(column, last * 0.5), knot(column, last) }, 0.05, { Sides = 3, Caps = false })
			end
			for row = 1, rows - 1 do
				S.Pipe(batch, "Burnt", { knot(random:NextInteger(0, 1), row), knot(columns * 0.5, row), knot(columns - random:NextInteger(0, 1), row) }, 0.05, { Sides = 3, Caps = false })
			end
		end
	end, { Detail = 0.3, Seed = seed, Wear = wear })
end

-- Lattice and cables that still hold the two torn ends together. Places are angles of the kit
-- and metres from the middle of the ring's width.
function Ring.Strands(name: string, from: number, to: number): Stock.Item
	return Stock.Make(name, function(batch)
		local random = batch.Random
		local function at(share: number, radius: number, z: number): Vector3
			local angle = math.rad(from + (to - from) * share)
			return Vector3.new(math.cos(angle) * radius, math.sin(angle) * radius, z)
		end
		-- A ladder that was a walkway, bent like a chain.
		for strand = 0, 1 do
			local z, radius = -7 + strand * 11, 60 + strand * 2
			local last: Vector3? = nil
			for step = 0, 9 do
				local share = if strand == 0 then -0.13 + step / 9 * 1.13 else step / 9 * 0.55
				local point = at(share, radius + math.sin(share * 5 + strand) * 2.6 - share * 2, z + math.sin(share * 7 + strand * 2) * 2.2)
				if last ~= nil then
					S.Truss(batch, "Metal", last, point, 1.3, { Radius = 0.15, Bays = 2, Joints = false })
				end
				last = point
			end
		end
		for _ = 1, 7 do
			local z, radius = random:NextNumber(-11, 11), random:NextNumber(57, 65)
			local far = if random:NextNumber() < 0.5 then 1 else random:NextNumber(0.3, 0.7)
			local bow = random:NextNumber(-5, 3)
			S.Cable(batch, "Rubber", {
				at(-0.14, radius, z),
				at(far * 0.35, radius + bow * 0.7, z + random:NextNumber(-2, 2)),
				at(far * 0.7, radius + bow, z + random:NextNumber(-3, 3)),
				at(far * 1.04, random:NextNumber(57, 64), z + random:NextNumber(-3, 3)),
			}, random:NextNumber(0.05, 0.1))
		end
	end, { Detail = 0.5, Seed = 21 })
end

-- A slab of the ring that tore off and still hangs on its lines: nine degrees of outer skin
-- with a deck and ribs behind it. Its middle is the origin, X points out of the ring and Y the
-- way the angles of the kit grow.
function Ring.Slab(wear: Wear): Stock.Item
	return Stock.Make("Slab", function(batch)
		local random = batch.Random
		local degrees, width, deep = 9, 13, 2.6
		local half = math.rad(degrees) * RADIUS / 2
		local turn = CFrame.new(-RADIUS + deep / 2, 0, 0) * CFrame.Angles(0, 0, -math.rad(degrees / 2))
		Kit.Piece(batch)
		S.Ring(batch, "Hull", turn, RADIUS, width, deep, { From = 0, Degrees = degrees, Corner = 0.5, Caps = true })
		-- Its four torn edges.
		for side = 0, 3 do
			local along = side % 2 == 0
			local reach = if along then half else width / 2
			local wide = if along then width else half * 2
			local frame = CFrame.fromMatrix(Vector3.new(deep / 2 - 0.15, 0, 0), Vector3.zAxis, Vector3.yAxis, -Vector3.xAxis) * CFrame.Angles(0, 0, side * math.pi / 2)
			S.Torn(batch, "Hull", S.FlatPatch(frame * CFrame.new(0, reach - 0.35, 0) * CFrame.Angles(0, math.pi, 0), wide, 0.3), { Reach = 2.2, Curl = 0.8, Thickness = 0.1, BackSurface = "Burnt" })
			S.Torn(batch, "Metal", S.FlatPatch(frame * CFrame.new(0, reach - 0.5, 0.9), wide, 0.3), { Reach = 1.7, Curl = 0.7, Thickness = 0.08, BackSurface = "Burnt" })
		end
		-- What was bolted to it on the inside.
		for _ = 1, 26 do
			local size = Vector3.new(random:NextNumber(0.4, 1.8), random:NextNumber(0.5, 2.4), random:NextNumber(0.5, 2.2))
			Kit.Piece(batch)
			S.Box(batch, Stock.Blocks[random:NextInteger(1, #Stock.Blocks)], CFrame.new(-deep / 2 - size.X / 2 + 0.2, random:NextNumber(-half + 1, half - 1), random:NextNumber(-width / 2 + 1, width / 2 - 1)), size, 0.05)
		end
		for rib = -2, 2 do
			local bent = random:NextNumber(-1.6, 1.2)
			S.Pipe(batch, "Metal", { Vector3.new(-deep / 2, -half + 0.5, rib * 2.6), Vector3.new(-deep / 2, half * 0.8, rib * 2.6), Vector3.new(-deep / 2 + bent, half + random:NextNumber(1, 4), rib * 2.6 + bent * 0.5) }, 0.2, { Bend = 1, Sides = 8 })
		end
		for _ = 1, 8 do
			local z, long = random:NextNumber(-5, 5), random:NextNumber(5, 13)
			local bow = random:NextNumber(-3, 3)
			S.Cable(batch, "Rubber", { Vector3.new(-1, half - 1, z), Vector3.new(-1.5, half + long * 0.4, z + bow * 0.4), Vector3.new(-1 + bow * 0.6, half + long * 0.75, z + bow), Vector3.new(bow, half + long, z + bow * 0.4) }, random:NextNumber(0.05, 0.11))
		end
	end, { Detail = 0.5, Seed = 24, Wear = wear })
end

-- One piece of torn hull that drifts by itself, about `size` metres across.
function Ring.Scrap(name: string, seed: number, size: number, wear: Wear): Stock.Item
	return Stock.Make(name, function(batch)
		local random = batch.Random
		local across = S.FlatPatch(CFrame.identity, size, size * 0.7)
		Kit.Piece(batch)
		S.Plate(batch, "Hull", across, 0, 0, size, size * 0.7, 0.12, 0.03)
		S.Ground(batch, "Burnt", S.FlatPatch(CFrame.Angles(0, math.pi, 0), size, size * 0.7))
		for side = 0, 3 do
			local wide = if side % 2 == 0 then size else size * 0.7
			local reach = if side % 2 == 0 then size * 0.35 else size * 0.5
			S.Torn(batch, "Hull", S.FlatPatch(CFrame.Angles(0, 0, side * math.pi / 2) * CFrame.new(0, reach - 0.15, 0.05), wide, 0.3), { Reach = size * 0.3, Curl = 1.3, Thickness = 0.1 })
		end
		for _ = 1, 4 do
			local x, y = random:NextNumber(-0.4, 0.4) * size, random:NextNumber(-0.3, 0.3) * size
			S.Pipe(batch, "Metal", { Vector3.new(x, y, -0.1), Vector3.new(x + size * 0.3, y * 0.4, -0.3), Vector3.new(x + size * 0.6, y, -random:NextNumber(0.2, 1)) }, 0.06)
		end
	end, { Detail = 0.5, Seed = seed, Wear = wear })
end

return Ring
