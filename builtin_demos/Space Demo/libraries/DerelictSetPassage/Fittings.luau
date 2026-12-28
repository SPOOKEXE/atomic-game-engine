--!strict
-- What stands and hangs on the left wall: the white hatch of bay 0, rows of lockers, racks of
-- plug-in units, the shelf of gear over them, and red lamps by the doorways.
local Kit = require(script.Parent.Parent.DerelictKit) :: any
local Forms = require(script.Parent.Forms)
local Papers = require(script.Parent.Papers)
local Plan = require(script.Parent.Plan)
local Shell = require(script.Parent.Shell)

local Shape, Greeble, Mark = Kit.Shape, Kit.Greeble, Kit.Mark
type Batch = any
type Patch = any

local v = Vector3.new
local HALF, HIGH = Plan.Half, Plan.High
local FRONT = -HALF + Plan.Locker

-- Lockers and racks end this far before the next bulkhead, so that the red lamp on it is seen.
local GAP = 0.42

local Fittings = {}

-- What a sheet needs to be pinned: where it hangs and the list its making goes to.
type Pins = { Parent: Instance, Origin: CFrame, Jobs: { () -> () } }

-- Pins a sheet flat on a patch, its middle at (u, y) and turned by some degrees. `tone` is how
-- much light it throws back, 1 for fresh paper.
local function pin(pins: Pins, patch: Patch, name: string, u: number, y: number, wide: number, degrees: number, tone: number?)
	table.insert(pins.Jobs, function()
		local sheet = Papers.Sheet(name, wide, 0.006)
		sheet.CFrame = pins.Origin * patch.At(u, y, 0.011) * CFrame.Angles(0, 0, math.rad(degrees))
		sheet.CastShadow = true
		local grey = tone or 1
		sheet.Color = Color3.new(grey, grey, grey)
		sheet.Parent = pins.Parent
	end)
end

-- The latch of a locker: a black tray with a bent steel handle.
local function latch(batch: Batch, patch: Patch, u: number, y: number)
	Kit.Piece(batch)
	Shape.Plate(batch, "Aluminium", patch, u - 0.042, y - 0.125, u + 0.042, y + 0.125, 0.006, 0.004)
	Shape.Plate(batch, "Black", patch, u - 0.034, y - 0.112, u + 0.034, y + 0.112, 0.03, 0.01)
	local from, to = patch.At(u + 0.008, y + 0.055, 0.03), patch.At(u + 0.008, y - 0.055, 0.03)
	Shape.Pipe(batch, "Aluminium", { from.Position, (from * CFrame.new(0, 0, 0.032)).Position, (to * CFrame.new(0, 0, 0.032)).Position, to.Position }, 0.0065, { Bend = 0.014 })
	for _, high in { 0.088, -0.088 } do
		Shape.Cylinder(batch, "Black", patch.At(u, y + high, 0.034) * CFrame.Angles(math.pi / 2, 0, 0), 0.016, 0.014)
		Shape.Screw(batch, "Metal", patch.At(u, y + high, 0.041), 0.009)
	end
end

-- How the leaf of a locker is worn: dirt in its joins, up from the floor and run down from
-- the latch, and paint gone where hands took hold of latch and edge.
local function handled(w: number, h: number, reach: number): Forms.Wear
	return function(u: number, y: number): (number, number)
		local dirt = Forms.Joins(w, h, u, y) + 1.2 * math.exp(-y / 0.25) + 0.5 * math.exp(-(h - y) / 0.1)
		local below = reach - 0.12 - y
		if below > 0 then
			dirt += 1.2 * math.exp(-((u - 0.075) / 0.05) ^ 2 - below / 0.22)
		end
		local by = math.exp(-((u - 0.14) / 0.075) ^ 2 - ((y - reach) / 0.17) ^ 2)
		local edge = math.exp(-(math.min(u, w - u) / 0.03) ^ 2 - ((y - reach) / 0.34) ^ 2)
		-- Boots knock the foot of a door, more in some places than in others.
		local boots = math.exp(-((y - 0.2) / 0.13) ^ 2) * (0.75 + 1.1 * math.noise(u * 9 + w * 40, y * 5, reach))
		return math.max(by, edge, boots) * 1.3, dirt + by * 0.8
	end
end

-- What years of passing left on a door: black rubber of boots low down, scratches of tools and
-- buckles about the height of a hand, longest where bags were dragged by.
local function scuffs(batch: Batch, face: Patch, w: number, reach: number, number: number)
	-- Chance of their own, so that marks never move what is built after them.
	local random = Random.new(number)
	for _ = 1, 9 do
		Forms.Scuff(batch, "InkBlack", face, random:NextNumber(0.07, w - 0.07), 0.05 + 0.42 * random:NextNumber() ^ 1.6, random:NextNumber(0.04, 0.13), random:NextNumber(0.003, 0.008), random:NextNumber(-34, 34))
	end
	for index = 1, 12 do
		local high = if index <= 4 then random:NextNumber(0.08, 0.5) else reach + random:NextNumber(-0.26, 0.24)
		Forms.Scuff(batch, "Aluminium", face, random:NextNumber(0.07, w - 0.07), high, random:NextNumber(0.03, 0.15), random:NextNumber(0.0014, 0.0035), random:NextNumber(-16, 16) + (if index % 5 == 0 then 70 else 0))
	end
end

-- One door of a locker on its patch, `number` over it.
local function door(batch: Batch, patch: Patch, surface: string, number: number, apart: number)
	local w, h = patch.Width, patch.Height
	Kit.Piece(batch)
	Forms.Leaf(batch, surface, Greeble.Part(patch, 0.006, 0.006, w - 0.006, h - 0.006), 0.022, 0.007, apart, handled(w - 0.012, h - 0.012, h * 0.52))
	local face = Greeble.Part(patch, 0, 0, w, h, 0.022)
	if batch.Detail < 0.4 then
		Shape.Plate(batch, "Black", face, w * 0.3, h - 0.34, w * 0.75, h - 0.18, 0.004)
		Shape.Plate(batch, "Black", face, 0.05, h * 0.5 - 0.1, 0.12, h * 0.5 + 0.1, 0.03)
		return
	end
	-- Vents up and down, their blades of bare metal, so that they stand out from the dark behind.
	Greeble.Vent(batch, "Metal", Greeble.Part(face, w * 0.26, h - 0.3, w * 0.82, h - 0.15), 0.01)
	Greeble.Vent(batch, "Metal", Greeble.Part(face, w * 0.26, 0.12, w * 0.82, 0.3), 0.01)
	Mark.Text(batch, face, w * 0.54, h - 0.08, tostring(number), { Height = 0.045, Ink = "InkBlack" })
	latch(batch, face, 0.075, h * 0.52)
	for _, y in { 0.2, h - 0.24 } do
		Kit.Piece(batch)
		Shape.Cylinder(batch, "Metal", patch.At(w - 0.006, y, 0.028), 0.011, 0.12, { Sides = 8 })
	end
	if batch.Detail >= 1 then
		-- A strip of bare metal takes the kicks.
		Kit.Piece(batch)
		Shape.Plate(batch, "Aluminium", face, 0.02, 0.018, w - 0.02, 0.1, 0.004, 0.0015)
		scuffs(batch, face, w, h * 0.52, number)
		-- The plate of the locker, held by two rivets.
		local plate = Greeble.Part(face, w * 0.54 - 0.1, h - 0.425, w * 0.54 + 0.1, h - 0.365)
		Kit.Piece(batch)
		Shape.Plate(batch, "Aluminium", plate, 0, 0, plate.Width, plate.Height, 0.003, 0.001)
		Mark.Text(batch, plate, plate.Width / 2, plate.Height / 2, string.format("C-%d / 209", number), { Height = 0.024, Ink = "InkBlack", Lift = 0.003 })
		for _, u in { 0.012, plate.Width - 0.012 } do
			Shape.Screw(batch, "Metal", plate.At(u, plate.Height / 2, 0.003), 0.005)
		end
		for _, place in { { 0.03, 0.03 }, { w - 0.03, 0.03 }, { 0.03, h - 0.03 }, { w - 0.03, h - 0.03 } } do
			Shape.Screw(batch, "Metal", face.At(place[1], place[2], 0), 0.007)
		end
	end
end

-- The shelf over lockers and racks, full of dark gear.
local function shelf(batch: Batch, near: number, far: number, y: number)
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", CFrame.new((-HALF + FRONT) / 2, y, (near + far) / 2), v(Plan.Locker, 0.035, near - far), 0.006)
	Shape.Box(batch, "Red", CFrame.new(FRONT + 0.008, y, (near + far) / 2), v(0.012, 0.05, near - far), 0.004)
	local random = batch.Random
	local z = near - 0.06
	while z > far + 0.1 do
		local wide = random:NextNumber(0.05, 0.16)
		local tall = random:NextNumber(0.16, 0.34)
		local kind = random:NextNumber()
		Kit.Piece(batch)
		if kind < 0.45 then
			Shape.Box(batch, "Black", CFrame.new(-HALF + 0.2, y + 0.02 + tall / 2, z - wide / 2), v(0.26, tall, wide), 0.012)
		elseif kind < 0.75 then
			Shape.Cylinder(batch, if kind < 0.6 then "Metal" else "Rubber", CFrame.new(FRONT - 0.13, y + 0.02 + tall / 2, z - wide / 2), wide / 2, tall)
		else
			Shape.Box(batch, "Cloth", CFrame.new(-HALF + 0.22, y + 0.02 + tall * 0.4, z - wide / 2), v(0.28, tall * 0.8, wide * 1.2), 0.03)
		end
		z -= wide + random:NextNumber(0.015, 0.07)
	end
	-- A net rail keeps it there without weight.
	for _, high in { 0.1, 0.22 } do
		Shape.Pipe(batch, "Metal", { v(FRONT - 0.02, y + high, near), v(FRONT - 0.02, y + high, far) }, 0.007, { Caps = false })
	end
end

-- Lockers along bay `bay`; `tones` are their surfaces from near to far.
local function lockers(batch: Batch, bay: number, tones: { string }, first: number): (Patch, number)
	local near, far = Shell.Ends(bay)
	near -= 0.1
	far += GAP
	local low, high = 0.13, 1.99
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", CFrame.new((-HALF + FRONT) / 2 - 0.012, (low + high) / 2, (near + far) / 2), v(Plan.Locker - 0.024, high - low + 0.03, near - far + 0.02), 0.006)
	Shape.Box(batch, "Black", CFrame.new((-HALF + FRONT) / 2 - 0.05, low / 2, (near + far) / 2), v(Plan.Locker - 0.1, low, near - far), 0.004)
	local row = Forms.Wall(true, FRONT - 0.022, near, far, low, high)
	local wide = row.Width / #tones
	for index, tone in tones do
		door(batch, Greeble.Part(row, (index - 1) * wide, 0, index * wide, row.Height), tone, first + index - 1, if bay == 1 then 0.1 else 0.2)
	end
	shelf(batch, near, far, high + 0.05)
	return row, wide
end

-- Plug-in units in rows with dark faces and red hoses.
local function rack(batch: Batch, bay: number)
	local near, far = Shell.Ends(bay)
	near -= 0.1
	far += GAP
	local low, high = 0.13, 1.99
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", CFrame.new((-HALF + FRONT) / 2 - 0.03, (low + high) / 2, (near + far) / 2), v(Plan.Locker - 0.06, high - low, near - far), 0.006)
	local ground = Forms.Wall(true, FRONT - 0.06, near, far, low, high)
	local columns, rows = 7, 4
	local w, h = ground.Width / columns, ground.Height / rows
	local random = batch.Random
	for column = 0, columns - 1 do
		for row = 0, rows - 1 do
			local cell = Greeble.Part(ground, column * w + 0.012, row * h + 0.014, (column + 1) * w - 0.012, (row + 1) * h - 0.014)
			Kit.Piece(batch)
			Shape.Plate(batch, if random:NextNumber() < 0.75 then "White" else "Aluminium", cell, 0, 0, cell.Width, cell.Height, 0.05, 0.006)
			local face = Greeble.Part(cell, 0, 0, cell.Width, cell.Height, 0.05)
			Greeble.Vent(batch, "Black", Greeble.Part(face, 0.04, 0.05, cell.Width - 0.04, cell.Height * 0.6), 0.012)
			if batch.Detail < 0.4 then
				continue
			end
			Shape.Plate(batch, "Black", face, 0.05, cell.Height * 0.72, cell.Width - 0.05, cell.Height * 0.82, 0.005)
			Mark.Text(batch, Greeble.Part(face, 0, 0, face.Width, face.Height, 0.006), cell.Width / 2, cell.Height * 0.77, string.format("%d%d", row + 1, column + 1), { Height = 0.022, Ink = "InkWhite" })
			if random:NextNumber() < 0.4 then
				-- A plug, and a hose that has come loose from it.
				local at = face.At(cell.Width * 0.5, cell.Height * 0.32, 0)
				Shape.Cylinder(batch, "Black", at * CFrame.new(0, 0, 0.03) * CFrame.Angles(math.pi / 2, 0, 0), 0.026, 0.06)
				local start = (at * CFrame.new(0, 0, 0.05)).Position
				local reach = v(random:NextNumber(0.1, 0.2), random:NextNumber(-0.16, 0.05), random:NextNumber(-0.22, 0.22))
				Shape.Cable(batch, if random:NextNumber() < 0.7 then "Red" else "Rubber", { start, start + v(0.07, 0, 0), start + reach, start + reach * 1.5 + v(0.02, 0.05, 0) }, 0.013, 0)
			elseif random:NextNumber() < 0.3 then
				Greeble.Lamp(batch, if random:NextNumber() < 0.5 then "LampGreen" else "LampAmber", face, 0.05, 0.02, 0.085, 0.04, 0.008)
			end
		end
	end
	shelf(batch, near, far, high + 0.05)
end

-- The white hatch by the camera: a thick leaf with a wheel in its dish, a rail and plates.
local function hatch(batch: Batch, pins: Pins)
	local near, far = Shell.Ends(0)
	-- The wall round it.
	local wall = Forms.Wall(true, FRONT - 0.09, near, far, 0.1, HIGH)
	Kit.Piece(batch)
	Shape.Plate(batch, "Metal", wall, 0, 0, wall.Width, wall.Height, 0.02, 0.004)
	Shape.Box(batch, "Metal", CFrame.new((-HALF + FRONT) / 2 - 0.05, 0.05, (near + far) / 2), v(Plan.Locker - 0.02, 0.1, near - far), 0.006)
	local z0, z1 = 1.75, 0.3
	local leaf = Forms.Wall(true, FRONT - 0.07, z0, z1, 0.16, 2.28)
	Shape.Doorway(batch, leaf.At(leaf.Width / 2, leaf.Height / 2, 0.01), leaf.Width - 0.02, leaf.Height - 0.02, { Corner = 0.2, Frame = 0.08, Depth = 0.08, Surface = "Black", Bolts = 0.2 })
	Kit.Piece(batch)
	-- Paint is gone round the wheel and behind the rail, where everybody took hold.
	local w, h = leaf.Width - 0.1, leaf.Height - 0.1
	Forms.Leaf(batch, "White", Greeble.Part(leaf, 0.05, 0.05, leaf.Width - 0.05, leaf.Height - 0.05), 0.07, 0.02, 0.13, function(u: number, y: number): (number, number)
		local far = Vector2.new(u + 0.05 - leaf.Width * 0.6, y + 0.05 - leaf.Height * 0.56).Magnitude
		local wheel = math.exp(-((far - 0.24) / 0.07) ^ 2)
		local rail = math.exp(-((u - 0.21) / 0.1) ^ 2 - ((y - leaf.Height * 0.55) / 0.42) ^ 2)
		return math.max(wheel, rail) * 1.25, Forms.Joins(w, h, u, y) + math.max(wheel, rail) * 0.6 + 1.1 * math.exp(-y / 0.3) + 0.7 * math.exp(-(math.max(far - 0.19, 0) / 0.05))
	end)
	local face = Greeble.Part(leaf, 0, 0, leaf.Width, leaf.Height, 0.07)
	-- Dogs along both sides.
	for side = 0, 1 do
		for index = 0, 3 do
			local u = if side == 0 then 0.075 else leaf.Width - 0.075
			Kit.Piece(batch)
			Shape.Plate(batch, "Black", face, u - 0.022, 0.25 + index * 0.48, u + 0.022, 0.41 + index * 0.48, 0.02, 0.008)
		end
	end
	for _, y in { 0.12, leaf.Height - 0.12 } do
		for index = 0, 6 do
			Shape.Screw(batch, "Metal", face.At(0.2 + index * (leaf.Width - 0.4) / 6, y, 0), 0.009)
		end
	end
	-- The dish and the wheel, three arms with black knobs.
	local hub = face.At(leaf.Width * 0.6, leaf.Height * 0.56, 0)
	Kit.Piece(batch)
	local dish = hub * CFrame.Angles(math.pi / 2, 0, 0)
	Shape.Lathe(batch, "Black", dish, Shape.BevelledOutline({
		Vector2.new(0.195, 0), Vector2.new(0.185, 0.03), Vector2.new(0.15, 0.03), Vector2.new(0.14, 0.004), Vector2.new(0, 0.004),
	}, 0.004, false), 40)
	Shape.Lathe(batch, "Aluminium", dish, Shape.BevelledOutline({
		Vector2.new(0.12, 0.004), Vector2.new(0.095, 0.022), Vector2.new(0.052, 0.03), Vector2.new(0.04, 0.05), Vector2.new(0, 0.05),
	}, 0.004, false), 32)
	for arm = 0, 2 do
		local turned = hub * CFrame.Angles(0, 0, math.rad(74 + arm * 120)) * CFrame.new(0, 0, 0.06)
		Kit.Piece(batch)
		Shape.Box(batch, "Orange", turned * CFrame.new(0.085, 0, 0), v(0.17, 0.034, 0.018), 0.006)
		Shape.Cylinder(batch, "Black", turned * CFrame.new(0.17, 0, 0.018) * CFrame.Angles(math.pi / 2, 0, 0), 0.02, 0.06, { Bevel = 0.006 })
	end
	Shape.Cylinder(batch, "Metal", hub * CFrame.new(0, 0, 0.068) * CFrame.Angles(math.pi / 2, 0, 0), 0.036, 0.034, { Bevel = 0.006 })
	Shell.Handle(batch, face.At(0.26, leaf.Height * 0.79, 0), face.At(0.26, leaf.Height * 0.36, 0), 0.095)
	Mark.Label(batch, face, leaf.Width * 0.58, leaf.Height * 0.83, "KR-209", { Height = 0.052, Plate = "Black" })
	Mark.Arrow(batch, "InkRed", face, leaf.Width * 0.84, leaf.Height * 0.42, 0.11, 0)
	-- A kick plate, under the dogs too, where the sun of shot 6 falls: white paint there burns out
	-- below the bag.
	local kick = Greeble.Part(face, 0.075, 0.18, leaf.Width - 0.075, 0.76)
	Kit.Piece(batch)
	Forms.Leaf(batch, "Sage", kick, 0.008, 0.003, 0.09, function(u: number, y: number): (number, number)
		return 1.1 * math.exp(-y / 0.12), Forms.Joins(kick.Width, kick.Height, u, y) + math.exp(-y / 0.2)
	end)
	local front = Greeble.Part(kick, 0, 0, kick.Width, kick.Height, 0.008)
	Mark.Label(batch, front, kick.Width * 0.6, kick.Height - 0.1, "CLOSE SLOWLY", { Height = 0.03, Plate = "Black" })
	Mark.Warning(batch, "InkRed", front, kick.Width * 0.27, kick.Height * 0.42, 0.12)
	-- What the crew left on it, on the half that the camera sees.
	for _, sheet in {
		{ "Tape", 0.86, 1.6, 0.17, -2 }, { "NoteA", 1.17, 1.7, 0.2, 4 }, { "Tag", 1.2, 1.5, 0.13, -1 }, { "Roster", 1.18, 1.22, 0.19, -3 }, { "NoteB", 0.72, 0.86, 0.2, 5 },
	} do
		pin(pins, face, sheet[1] :: string, sheet[2] :: number, sheet[3] :: number, sheet[4] :: number, sheet[5] :: number)
	end
	-- Beside the hatch towards the camera: out of the picture, so it only has to throw light
	-- back and stand in the visor as something.
	local detail = batch.Detail
	batch.Detail = 0.25
	Greeble.Cover(batch, Greeble.Part(wall, 0, 0, near - z0 - 0.12, wall.Height, 0.02), { Scale = 0.9, Density = 0.5, Height = 0.12, Panels = { "White", "Sage", "Metal" } })
	batch.Detail = detail
	-- Between hatch and doorway, a pipe pair and a small box.
	local strip = Greeble.Part(wall, near - z1 + 0.05, 0, wall.Width, wall.Height, 0.02)
	if strip.Width > 0.06 then
		Shape.Pipe(batch, "Copper", { strip.At(strip.Width / 2, 0, 0.03).Position, strip.At(strip.Width / 2, strip.Height, 0.03).Position }, 0.014, { Caps = false, Flanges = 0.6 })
	end
end

-- A red lamp in its cage on the bulkhead left of a doorway, facing the camera. Answers the
-- place of its light.
local function redLamp(batch: Batch, door_: number): Vector3
	local z = -Plan.Bay * door_ + Plan.DoorDeep / 2
	local patch = Forms.Facing(-HALF, -Plan.DoorWide / 2 - 0.17, 0, HIGH, z)
	local at = patch.At(patch.Width - 0.13, Plan.RedLampY, 0)
	Kit.Piece(batch)
	Shape.Plate(batch, "Black", patch, patch.Width - 0.195, Plan.RedLampY - 0.1, patch.Width - 0.065, Plan.RedLampY + 0.1, 0.025, 0.012)
	Shape.Tank(batch, "LampRed", at * CFrame.new(0, 0, 0.055), 0.042, 0.15)
	for index = -2, 2 do
		local high = index * 0.03
		Shape.Pipe(batch, "Black", { (at * CFrame.new(-0.056, high, 0.02)).Position, (at * CFrame.new(-0.056, high, 0.1)).Position, (at * CFrame.new(0.056, high, 0.1)).Position, (at * CFrame.new(0.056, high, 0.02)).Position }, 0.0045, { Bend = 0.025, Sides = 6 })
	end
	Shape.Pipe(batch, "Black", { (at * CFrame.new(0, -0.095, 0.02)).Position, (at * CFrame.new(0, -0.095, 0.108)).Position, (at * CFrame.new(0, 0.095, 0.108)).Position, (at * CFrame.new(0, 0.095, 0.02)).Position }, 0.0045, { Bend = 0.03, Sides = 6 })
	return (at * CFrame.new(0, 0, 0.16)).Position
end

local TONES = {
	-- The last one stands in the sun of shot 7, where white paint burns out.
	{ "Sage", "Sage", "White", "Sage", "Sage" },
	{ "White", "Sage", "Sage", "White", "Sage" },
	{ "Sage", "White", "Sage", "Sage", "Sage" },
}

-- What runs down the wall in the gap: two pipes and a small box.
local function gap(batch: Batch, bay: number)
	local _, far = Shell.Ends(bay)
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", CFrame.new(-HALF + 0.03, HIGH / 2, far + GAP / 2), v(0.05, HIGH, GAP - 0.03), 0.006)
	for index, surface in { "Copper", "Metal" } do
		local z = far + 0.1 + index * 0.09
		Kit.Piece(batch)
		Shape.Pipe(batch, surface, { v(-HALF + 0.11, 0, z), v(-HALF + 0.11, HIGH + 0.1, z) }, 0.02 + index * 0.006, { Caps = false, Flanges = 0.7 })
	end
	Kit.Piece(batch)
	Shape.Box(batch, "White", CFrame.new(-HALF + 0.12, 1.05, far + 0.24), v(0.16, 0.3, 0.2), 0.012)
end

-- Dresses the left side of a bay.
function Fittings.Bay(batch: Batch, pins: Pins, bay: number)
	if bay == 0 then
		hatch(batch, pins)
		return
	end
	gap(batch, bay)
	if bay % 3 == 0 then
		rack(batch, bay)
		return
	end
	local row, wide = lockers(batch, bay, TONES[(bay - 1) % #TONES + 1], 11 + (bay - 1) * 5)
	if batch.Detail < 0.4 then
		return
	end
	local face = Greeble.Part(row, 0, 0, row.Width, row.Height, 0.022)
	local function on(index: number, name: string, share: number, y: number, size: number, degrees: number, tone: number?)
		pin(pins, face, name, (index - 1 + share) * wide, y, size, degrees, tone)
	end
	if bay == 1 then
		on(1, "Tape", 0.6, 1.32, 0.16, 1)
		on(2, "NoteB", 0.56, 1.2, 0.2, 4)
		on(3, "Tag", 0.62, 1.18, 0.13, -1)
		on(3, "PhotoBack", 0.6, 0.66, 0.17, 3)
		on(4, "Tag", 0.62, 1.2, 0.12, 0)
		on(4, "NoteA", 0.62, 0.8, 0.18, -5)
		-- The last one is the wall beside the camera of shot 7. The list hangs in the patch of sun.
		on(5, "Tape", 0.6, 1.31, 0.15, -2)
		on(5, "Tag", 0.63, 1.17, 0.13, 1)
		on(5, "Roster", 0.62, 0.82, 0.22, 2, 0.38)
	else
		on(1, "Tape", 0.6, 1.28, 0.15, -3)
		on(2, "Tag", 0.6, 1.22, 0.13, 0)
		on(3, "NoteB", 0.6, 0.8, 0.2, -4)
		on(3, "Tape", 0.58, 1.3, 0.16, 2)
		on(4, "Roster", 0.6, 0.7, 0.19, 3)
		on(5, "Tag", 0.6, 1.2, 0.12, 1)
	end
end

-- Red lamps by the first doorways, on the camera's side. Answers where their light is.
function Fittings.RedLamps(batch: Batch, doors: { number }): { Vector3 }
	local places = {}
	for _, index in doors do
		table.insert(places, redLamp(batch, index))
	end
	return places
end

return Fittings
