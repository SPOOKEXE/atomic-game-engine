--!strict
-- What the corridor is made of: floor, ceiling, bulkheads with their doorways, the padded
-- wall with the windows, and the bright room at its end. `Fittings.luau` has what hangs on it.
local Kit = require(script.Parent.Parent.DerelictKit) :: any
local Forms = require(script.Parent.Forms)
local Plan = require(script.Parent.Plan)

local Shape, Greeble, Mark = Kit.Shape, Kit.Greeble, Kit.Mark
type Batch = any

local v = Vector3.new
local HALF, HIGH = Plan.Half, Plan.High
local DOOR = Plan.DoorDeep / 2
-- Where the ceiling panels hang; above them is the dark with the pipes.
local PANELS = HIGH - 0.09

local Shell = {}

-- Where bay `n` begins and ends, between the faces of its bulkheads.
function Shell.Ends(bay: number): (number, number)
	local middle = Plan.Middle(bay)
	return if bay == 0 then Plan.Back else middle + Plan.Bay / 2 - DOOR, middle - Plan.Bay / 2 + DOOR
end

local function floor(batch: Batch, bay: number)
	local near, far = Shell.Ends(bay)
	local ground = Forms.Floor(-HALF, HALF, near, far, -0.03)
	Shape.Ground(batch, "Black", ground, 0.8)
	local long = ground.Height
	local gap = 0.006
	-- A walkway down the middle in two plates, and a darker strip at either side.
	local cut = long * batch.Random:NextNumber(0.42, 0.62)
	for _, piece in { { 0, cut }, { cut, long } } do
		Kit.Piece(batch)
		local plate = Greeble.Part(ground, 0.72 + gap, piece[1] + gap, HALF * 2 - 0.72 - gap, piece[2] - gap)
		-- Feet wore two lanes to bare metal when there was weight, one for each way, and they
		-- wander a little. The dirt lies between them and beside them.
		Forms.Leaf(batch, "Metal", plate, 0.03, 0.004, 0.34, function(u: number, y: number): (number, number)
			local away = near - piece[1] - y
			local aside = u - plate.Width / 2 - 0.14 * math.noise(away * 0.6, 3.7)
			local lane = math.exp(-((math.abs(aside) - 0.27) / 0.17) ^ 2)
			return lane * (1.25 + 0.5 * math.noise(away * 1.7, aside * 2, 8.1)), Forms.Joins(plate.Width, plate.Height, u, y) + 1.05 * (1 - lane)
		end, 0.17)
		if batch.Detail >= 1 then
			local top = Greeble.Part(plate, 0, 0, plate.Width, plate.Height, 0.03)
			local random = Random.new(100 + bay * 2 + (if piece[1] == 0 then 0 else 1))
			-- Soles leave rubber along the way, and what was dragged leaves long scratches.
			for index = 1, 34 do
				local rubber = index <= 20
				Forms.Scuff(
					batch, if rubber then "InkBlack" else "Aluminium", top, plate.Width / 2 + random:NextNumber(-0.62, 0.62), random:NextNumber(0.1, plate.Height - 0.1),
					if rubber then random:NextNumber(0.05, 0.16) else random:NextNumber(0.1, 0.42), if rubber then random:NextNumber(0.006, 0.014) else random:NextNumber(0.002, 0.005), 90 + random:NextNumber(-1, 1) * (if rubber then 26 else 13)
				)
			end
		end
	end
	for side = 0, 1 do
		local u0 = if side == 0 then 0 else HALF * 2 - 0.72
		local v0 = 0
		while v0 < long - 0.2 do
			local v1 = math.min(v0 + batch.Random:NextNumber(0.8, 1.5), long)
			if long - v1 < 0.35 then
				v1 = long
			end
			Kit.Piece(batch)
			local grate = batch.Random:NextNumber() < 0.35
			local plate = Greeble.Part(ground, u0 + gap, v0 + gap, u0 + 0.72 - gap, v1 - gap)
			if grate then
				Shape.Plate(batch, "Grating", plate, 0, 0, plate.Width, plate.Height, 0.02, 0.004)
			else
				-- Dirt gathers towards the wall, where nobody sweeps.
				Forms.Leaf(batch, "Metal", plate, 0.028, 0.004, 0.24, function(u: number, y: number): (number, number)
					local fromWall = if side == 0 then u else plate.Width - u
					return 0, Forms.Joins(plate.Width, plate.Height, u, y) + 1.1 * math.exp(-math.max(fromWall - 0.12, 0) / 0.2)
				end)
			end
			v0 = v1
		end
	end
	local top = Greeble.Part(ground, 0, 0, ground.Width, long, 0.03)
	-- Sunk vents and the short stripes beside them, in pairs along the walkway.
	local pairs_ = math.max(2, math.floor(long / 0.95))
	for index = 0, pairs_ - 1 do
		local at = (index + 0.5) / pairs_ * long
		for side = -1, 1, 2 do
			local u = HALF + side * 0.55
			Kit.Piece(batch)
			Shape.Plate(batch, "Black", top, u - 0.12, at - 0.17, u + 0.12, at + 0.17, 0.003, 0.002)
			if batch.Detail >= 0.4 then
				for slot = 0, 5 do
					Mark.Band(batch, "InkBlack", Greeble.Part(top, 0, 0, top.Width, long, 0.0035), u - 0.09, at - 0.13 + slot * 0.05, u + 0.09, at - 0.11 + slot * 0.05)
				end
			end
			if (index + bay) % 2 == 0 then
				for stripe = 0, 3 do
					local v0 = at - 0.15 + stripe * 0.08
					Mark.Band(batch, "InkYellow", Greeble.Part(top, 0, 0, top.Width, long, 0.001), u - side * 0.2 - 0.05, v0, u - side * 0.2 + 0.05, v0 + 0.042)
				end
			end
		end
	end
	if batch.Detail >= 1 then
		for _, u in { 0.76, HALF, HALF * 2 - 0.76 } do
			for step = 0, math.floor(long / 0.5) do
				Shape.Screw(batch, "Metal", top.At(u, math.min(0.05 + step * 0.5, long - 0.05), 0), 0.009)
			end
		end
	end
end

local function ceiling(batch: Batch, bay: number)
	local near, far = Shell.Ends(bay)
	Shape.Ground(batch, "Black", Forms.Ceiling(-HALF, HALF, near, far, HIGH + 0.28), 0.9)
	local long = near - far
	local low = Forms.Ceiling(-HALF, HALF, near, far, PANELS + 0.03)
	-- Two rows of light panels in the middle; one here and there is gone.
	local count = math.max(2, math.round(long / 1.35))
	for index = 0, count - 1 do
		local v0, v1 = long * index / count, long * (index + 1) / count
		for side = 0, 1 do
			if batch.Random:NextNumber() < 0.09 and bay > 0 then
				continue
			end
			local u0 = HALF - 0.62 + side * 0.62
			Kit.Piece(batch)
			local panel = Greeble.Part(low, u0 + 0.008, v0 + 0.03, u0 + 0.612, v1 - 0.03)
			Forms.Leaf(batch, "White", panel, 0.03, 0.006, 0.3, function(u: number, y: number): (number, number)
				return 0, Forms.Joins(panel.Width, panel.Height, u, y)
			end)
			local face = Greeble.Part(low, u0, v0, u0 + 0.62, v1, 0.03)
			Shape.Plate(batch, "Black", face, 0.14, 0.12, 0.48, 0.19, 0.006, 0.003)
			if batch.Detail >= 0.4 then
				Shape.Plate(batch, "Black", face, 0.22, 0.26, 0.4, 0.275, 0.004, 0.002)
				Shape.Plate(batch, "White", face, 0.05, 0.05, 0.57, face.Height - 0.09, 0.004, 0.003)
			end
		end
		-- The beam that carries them.
		Kit.Piece(batch)
		Shape.Box(batch, "Metal", CFrame.new(0, PANELS + 0.05, near - v1), v(HALF * 2, 0.07, 0.05), 0.006)
	end
	-- Pipes and ducts run through every bay along both sides.
	local runs = if batch.Detail >= 1 then 6 elseif batch.Detail >= 0.4 then 4 else 2
	for side = -1, 1, 2 do
		for index = 0, runs - 1 do
			local x = side * (0.74 + index * 0.13)
			local radius = ({ 0.034, 0.022, 0.045, 0.026, 0.038, 0.018 })[index + 1]
			local y = HIGH + 0.05 + 0.06 * ((index * 7 + bay * 3) % 3)
			Kit.Piece(batch)
			Shape.Pipe(batch, ({ "Metal", "Copper", "Metal", "Red", "Rubber", "Copper" })[index + 1], { v(x, y, near + 0.1), v(x, y, far - 0.1) }, radius, { Caps = false, Flanges = if index % 2 == 0 then 1.4 else nil })
		end
		Kit.Piece(batch)
		Shape.Box(batch, "Metal", CFrame.new(side * 0.655, PANELS + 0.03, (near + far) / 2), v(0.04, 0.08, long), 0.006)
	end
	if batch.Detail >= 0.4 then
		-- A red cable that came off its clips.
		local random = batch.Random
		local line = {}
		for index = 0, 4 do
			table.insert(line, v(-0.78 - random:NextNumber(0, 0.3), HIGH - random:NextNumber(0.02, 0.16), near - long * index / 4))
		end
		Shape.Cable(batch, "Red", line, 0.011, 0.03)
	end
end

-- The bulkhead of a doorway at z = 0, seen from the camera's side, and the lamp over it. All
-- doorways are this one, so what tells them apart is in `Numbers`.
function Shell.Door(batch: Batch)
	local z = 0
	local middle = v(0, Plan.DoorLow + Plan.DoorHigh / 2, z)
	local wide, tall = Plan.DoorWide / 2, Plan.DoorHigh / 2
	Forms.Bulkhead(batch, "White", CFrame.new(middle), wide * 2 + 0.2, tall * 2 + 0.2, Plan.DoorCorner + 0.1, Vector2.new(-HALF - 0.05, -middle.Y - 0.03), Vector2.new(HALF + 0.05, HIGH + 0.3 - middle.Y), Plan.DoorDeep)
	-- Worn metal inside too, held by bolts: in rubber the frame of shot 7 is one flat black band.
	Shape.Doorway(batch, CFrame.new(middle), wide * 2, tall * 2, {
		Corner = Plan.DoorCorner, Frame = 0.17, Depth = Plan.DoorDeep + 0.06, Surface = "Metal", SealSurface = "Metal", Bolts = 0.17,
	})
	-- A black collar round it, which draws the opening as a dark line.
	Shape.Doorway(batch, CFrame.new(middle), wide * 2 + 0.06, tall * 2 + 0.06, {
		Corner = Plan.DoorCorner + 0.03, Frame = 0.09, Depth = Plan.DoorDeep + 0.13, Surface = "Black", SealSurface = "Black", Bolts = 0,
	})
	if batch.Detail >= 1 then
		for side = -1, 1, 2 do
			for index = 0, 5 do
				-- The frame of a screw looks into what it is driven in.
				local at = v(side * (wide - 0.004), 0.62 + index * 0.23, 0.085)
				Shape.Screw(batch, "Metal", CFrame.lookAlong(at, v(side, 0, 0)), 0.013)
			end
		end
	end
	-- The step: a plate of stripes between two bright edges, before and behind.
	local low = Plan.DoorLow
	for side = -1, 1, 2 do
		local at = z + side * (DOOR + 0.13)
		Kit.Piece(batch)
		Shape.Box(batch, "Metal", CFrame.new(0, 0.02, at), v(1.36, 0.045, 0.2), 0.008)
		local plate = Forms.Floor(-0.64, 0.64, at + 0.07, at - 0.07, 0.043)
		Mark.Band(batch, "InkBlack", plate, 0, 0, plate.Width, plate.Height)
		Mark.Stripes(batch, "InkOrange", Greeble.Part(plate, 0, 0, plate.Width, plate.Height, 0.0006), 0.01, 0.012, plate.Width - 0.01, plate.Height - 0.012)
	end
	Kit.Piece(batch)
	Shape.Box(batch, "DiamondPlate", CFrame.new(0, low - 0.012, z), v(1.3, 0.03, Plan.DoorDeep), 0.006)

	-- The strip lamp hangs from the frame, white between two amber ends.
	local lamp = Forms.Facing(-0.3, 0.3, low + Plan.DoorHigh + 0.0, low + Plan.DoorHigh + 0.13, z + DOOR + 0.03)
	Kit.Piece(batch)
	Shape.Plate(batch, "Metal", lamp, 0, 0, lamp.Width, lamp.Height, 0.1, 0.012)
	local face = Greeble.Part(lamp, 0, 0, lamp.Width, lamp.Height, 0.1)
	Greeble.Lamp(batch, "LampWhite", face, 0.13, 0.025, 0.47, 0.105, 0.016)
	Greeble.Lamp(batch, "LampAmber", face, 0.03, 0.035, 0.115, 0.095, 0.014)
	Greeble.Lamp(batch, "LampAmber", face, 0.485, 0.035, 0.57, 0.095, 0.014)

	-- Right of the opening: the number of the deck, and a green plate with a rail.
	local right = Forms.Facing(wide + 0.17, HALF, 0, HIGH, z + DOOR)
	local wideRight = right.Width
	Kit.Piece(batch)
	Shape.Plate(batch, "Sage", right, wideRight - 0.3, 0.42, wideRight - 0.02, 1.78, 0.012, 0.006)
	if batch.Detail >= 0.4 then
		local plate = Greeble.Part(right, wideRight - 0.3, 0.42, wideRight - 0.02, 1.78, 0.012)
		Greeble.Vent(batch, "White", Greeble.Part(plate, 0.06, 1.02, 0.22, 1.12), 0.012)
		Greeble.Vent(batch, "Metal", Greeble.Part(plate, 0.04, 0.04, 0.24, 0.2), 0.012)
	end
	Shell.Handle(batch, right.At(wideRight - 0.16, 1.36, 0.012), right.At(wideRight - 0.16, 0.68, 0.012), 0.085)
end

-- The lettering of doorway `door`, and left of all but the first a rail near the opening.
function Shell.Numbers(batch: Batch, door: number)
	local z = -Plan.Bay * door + DOOR
	local wide = Plan.DoorWide / 2 + 0.17
	local right, left = Forms.Facing(wide, HALF, 0, HIGH, z), Forms.Facing(-HALF, -wide, 0, HIGH, z)
	local along = right.Width
	Mark.Text(batch, right, along - 0.25, 2.06, "209", { Height = 0.1, Ink = "InkBlack" })
	Mark.Arrow(batch, "InkBlack", right, along - 0.25, 1.91, 0.13, 90)
	local plate = Greeble.Part(right, along - 0.3, 0.42, along - 0.02, 1.78, 0.012)
	Mark.Label(batch, plate, 0.14, 1.24, string.format("LOCK %02d", door + 2), { Height = 0.032, Plate = "Black" })
	Mark.Text(batch, left, left.Width - 0.16, 2.2, string.format("C%02d", door + 3), { Height = 0.07, Ink = "InkBlack" })
	if door > 0 then
		-- A cover over what runs in the bulkhead, scuffed where hands reach for the rail.
		local cover = Greeble.Part(left, 0.1, 0.34, left.Width - 0.012, 1.7)
		local wide_, tall = cover.Width, cover.Height
		local rail = wide_ - 0.058
		Kit.Piece(batch)
		Forms.Leaf(batch, "White", cover, 0.006, 0.002, 0.09, function(u: number, y: number): (number, number)
			local hands = math.exp(-((u - rail) / 0.09) ^ 2 - ((y - 0.72) / 0.3) ^ 2)
			local feet = 0.8 * math.exp(-((u - rail) / 0.06) ^ 2) * (math.exp(-((y - 0.3) / 0.12) ^ 2) + math.exp(-((y - 1.08) / 0.07) ^ 2))
			return hands * 1.25, Forms.Joins(wide_, tall, u, y) + feet + hands * 0.6 + math.exp(-y / 0.25)
		end)
		local face = Greeble.Part(cover, 0, 0, wide_, tall, 0.006)
		for row = 0, 5 do
			Shape.Screw(batch, "Metal", face.At(wide_ - 0.013, 0.03 + row * (tall - 0.06) / 5, 0), 0.007)
		end
		-- What the camera sees of it past the lockers is the half beside the rail.
		Mark.Label(batch, face, 0.17, 1.24, string.format("ISOLATE %d", door + 2), { Height = 0.021, Plate = "Black" })
		Greeble.Vent(batch, "Metal", Greeble.Part(face, 0.08, 0.98, 0.225, 1.12), 0.008)
		Mark.Barcode(batch, "InkBlack", face, 0.1, 0.8, 0.1, 0.05)
		Mark.Text(batch, face, 0.15, 0.765, string.format("209-B%d", door), { Height = 0.018, Ink = "InkBlack" })
		Mark.Warning(batch, "InkBlack", face, 0.15, 0.56, 0.08)
		Shell.Handle(batch, face.At(rail, 1.16, 0), face.At(rail, 0.38, 0), 0.08)
	end
end

-- A yellow handrail between two feet; the frames' +Z is the way out of the wall.
function Shell.Handle(batch: Batch, from: CFrame, to: CFrame, out: number)
	Kit.Piece(batch)
	Shape.Pipe(batch, "Yellow", { from.Position, (from * CFrame.new(0, 0, out)).Position, (to * CFrame.new(0, 0, out)).Position, to.Position }, 0.019, { Bend = 0.05, Sides = if batch.Detail >= 1 then 14 else 7 })
	for _, foot in { from, to } do
		Kit.Piece(batch)
		Shape.Box(batch, "Black", foot * CFrame.new(0, 0, 0.012), v(0.075, 0.095, 0.03), 0.008)
	end
	local way = (to.Position - from.Position).Unit
	for _, share in { 0.3, 0.72 } do
		Shape.Collar(batch, "Metal", (from * CFrame.new(0, 0, out)).Position:Lerp((to * CFrame.new(0, 0, out)).Position, share), way, 0.019, 0.022)
	end
end

-- The padded wall on the right with its window.
local function rightWall(batch: Batch, straps: Batch, bay: number)
	local near, far = Shell.Ends(bay)
	local middle = Plan.Middle(bay)
	local x = HALF
	local low, high = Plan.WindowY - Plan.WindowHigh / 2, Plan.WindowY + Plan.WindowHigh / 2
	local before, after = middle + Plan.WindowWide / 2, middle - Plan.WindowWide / 2
	local deep = Plan.WindowDeep
	-- The frame of the glass: black rubber with round corners, set back at the end of the slot.
	local detail = batch.Detail
	batch.Detail = math.min(detail, 0.5)
	Shape.Doorway(batch, Forms.Wall(false, x + deep - 0.03, before, after, low, high).At(Plan.WindowWide / 2, Plan.WindowHigh / 2, 0), Plan.WindowWide, Plan.WindowHigh, {
		Corner = 0.055, Frame = 0.05, Depth = 0.05, Surface = "Black", SealSurface = "Black", Bolts = 0,
	})
	batch.Detail = detail
	-- The slot round it is wider than the glass.
	low, high = low - Plan.Reveal, high + Plan.Reveal
	before, after = before + Plan.Reveal, after - Plan.Reveal
	-- The wall itself, in the thickness the sun has to come through.
	local function solid(surface: string, z0: number, z1: number, y0: number, y1: number)
		Kit.Piece(batch)
		Shape.Box(batch, surface, CFrame.new(x + deep / 2 + 0.002, (y0 + y1) / 2, (z0 + z1) / 2), v(deep, y1 - y0, z0 - z1), 0.004)
	end
	solid("Metal", near, far, 0, low)
	solid("Metal", near, far, high, HIGH + 0.3)
	solid("White", near, before, low, high)
	solid("White", after, far, low, high)
	-- The slot: a bright rim, bars at its outer side.
	local rim = 0.035
	for _, y in { low - rim / 2, high + rim / 2 } do
		Kit.Piece(batch)
		Shape.Box(batch, "Aluminium", CFrame.new(x - 0.012, y, middle), v(0.05, rim, before - after + rim * 2), 0.007)
	end
	for _, z in { before + rim / 2, after - rim / 2 } do
		Kit.Piece(batch)
		Shape.Box(batch, "Aluminium", CFrame.new(x - 0.012, Plan.WindowY, z), v(0.05, high - low, rim), 0.007)
	end
	for bar = 1, Plan.Panes - 1 do
		local z = middle + Plan.WindowWide * (0.5 - bar / Plan.Panes)
		Kit.Piece(batch)
		Shape.Box(batch, "Metal", CFrame.new(x + deep - 0.02, Plan.WindowY, z), v(0.04, Plan.WindowHigh, Plan.Bar), 0.005)
	end
	if bay == 1 then
		-- A blind pulled over the last pane. The sun from there would pass the end of the lockers
		-- and lie as two thin bars on the bulkhead of shot 7.
		local edge = middle - Plan.WindowWide * (0.5 - 1 / Plan.Panes)
		Kit.Piece(batch)
		Shape.Box(batch, "White", CFrame.new(x + 0.045, (low + high) / 2, (edge + after) / 2), v(0.02, high - low, edge - after), 0.004)
		Shape.Box(batch, "Black", CFrame.new(x + 0.03, (low + high) / 2, edge), v(0.03, high - low, 0.03), 0.004)
	end
	Kit.Piece(batch)
	Shape.Pipe(batch, "Metal", { v(x + 0.03, low + 0.09, before), v(x + 0.03, low + 0.09, after) }, 0.007, { Caps = false })
	-- Its feet, without which it seems to end in the air before the bright side of the slot.
	for _, z in { before - 0.007, after + 0.007 } do
		Shape.Box(batch, "Black", CFrame.new(x + 0.03, low + 0.09, z), v(0.036, 0.044, 0.016), 0.004)
	end

	-- Padding in fields between black rails, over and under the window.
	local fine = if bay == 0 then 0.037 elseif bay == 1 then 0.042 elseif bay < 4 then 0.06 else 0.2
	local long = near - far
	local fields = if bay == 0 then { near, near - 1.3, before + 0.5, middle - 0.1, far } else { near, middle, far }
	for index = 1, #fields - 1 do
		local z0, z1 = fields[index] - 0.045, fields[index + 1] + 0.045
		local split = 0.72 + 0.05 * ((index + bay) % 3)
		for _, span in { { 0.1, split }, { split + 0.015, low - 0.045 }, { high + 0.045, HIGH - 0.02 } } do
			Forms.Pad(batch, "Quilt", Forms.Wall(false, x, z0, z1, span[1], span[2]), 0.045, 0.014, fine)
		end
		-- A strap across each field, pulled into the padding.
		for _, y in { 0.36 + 0.06 * ((index + bay) % 2), 2.24 } do
			Kit.Piece(straps)
			Shape.Box(straps, "Cloth", CFrame.new(x - 0.071, y, (z0 + z1) / 2) * CFrame.Angles(math.rad(if index % 2 == 0 then 1.2 else -0.8), 0, 0), v(0.007, 0.085, z0 - z1 + 0.06), 0.002)
		end
	end
	for index = 1, #fields do
		local z = if index == 1 then fields[index] - 0.02 elseif index == #fields then fields[index] + 0.02 else fields[index]
		for _, span in { { 0.05, low - 0.04 }, { high + 0.04, HIGH } } do
			Kit.Piece(batch)
			Shape.Box(batch, "Black", CFrame.new(x - 0.045, (span[1] + span[2]) / 2, z), v(0.05, span[2] - span[1], 0.028), 0.006)
			Shape.Box(batch, "Black", CFrame.new(x - 0.03, (span[1] + span[2]) / 2, z), v(0.05, span[2] - span[1], 0.066), 0.006)
			if batch.Detail >= 0.4 then
				for step = 1, math.floor((span[2] - span[1]) / 0.3) do
					Kit.Piece(batch)
					local clip = CFrame.new(x - 0.075, span[1] + step * 0.3, z)
					Shape.Box(batch, "Metal", clip, v(0.022, 0.05, 0.075), 0.005)
				end
			end
		end
	end
	-- A dark skirting with a lip.
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", CFrame.new(x - 0.03, 0.045, (near + far) / 2), v(0.08, 0.1, long), 0.01)
	Kit.Piece(batch)
	Shape.Box(batch, "White", CFrame.new(x - 0.02, low - 0.045, (near + far) / 2), v(0.06, 0.034, long), 0.006)
	Shape.Box(batch, "White", CFrame.new(x - 0.02, high + 0.045, (near + far) / 2), v(0.06, 0.034, long), 0.006)
end

function Shell.Bay(batch: Batch, straps: Batch, bay: number)
	floor(batch, bay)
	ceiling(batch, bay)
	rightWall(batch, straps, bay)
	-- Behind what stands on the left.
	local near, far = Shell.Ends(bay)
	Shape.Ground(batch, "Black", Forms.Wall(true, -HALF, near, far, 0, HIGH + 0.3), 0.8)
end

-- The wall behind the camera, which only throws light back.
function Shell.Back(batch: Batch)
	Kit.Piece(batch)
	Shape.Box(batch, "White", CFrame.new(0, HIGH / 2, Plan.Back + 0.05), v(HALF * 2 + 0.4, HIGH + 0.6, 0.1), 0.004)
end

-- The room at the end: a wall of panels and dark units under cold light, brighter than the
-- corridor so that it draws the eye. Its light panels shine by themselves, whatever lamps reach it.
function Shell.Room(batch: Batch)
	local near = -Plan.Bay * (Plan.Doors - 1) - DOOR
	local far = near - 3
	local wide, tall = 1.9, 2.75
	Shape.Ground(batch, "Metal", Forms.Floor(-wide, wide, near, far, 0), 0.3)
	Shape.Ground(batch, "White", Forms.Ceiling(-wide, wide, near, far, tall), 0.2)
	local options = { Scale = 0.8, Density = 0.62, Height = 0.16, Panels = { "White", "White", "Sage", "Metal" }, Blocks = { "Black", "Black", "Metal", "Yellow" }, Lamps = { "LampAmber", "LampCold" }, LampChance = 0.4 }
	local back = Forms.Facing(-wide, wide, 0, tall, far)
	Greeble.Cover(batch, back, options)
	-- Two upright light panels and one across the top, parted by dark ribs.
	for _, place in { { 0.98, 0.5, 1.2, 2.0 }, { wide * 2 - 1.2, 0.5, wide * 2 - 0.98, 2.0 }, { 1.3, 2.1, wide * 2 - 1.3, 2.24 } } do
		Kit.Piece(batch)
		Shape.Plate(batch, "Black", back, place[1] - 0.05, place[2] - 0.05, place[3] + 0.05, place[4] + 0.05, 0.19, 0.01)
		Greeble.Lamp(batch, "LampCold", Greeble.Part(back, 0, 0, back.Width, back.Height, 0.19), place[1], place[2], place[3], place[4], 0.012)
	end
	-- The sides are seen almost edge on.
	options.Scale, options.Density = 1.4, 0.4
	Greeble.Cover(batch, Forms.Wall(true, -wide, near, far, 0, tall), options)
	Greeble.Cover(batch, Forms.Wall(false, wide, near, far, 0, tall), options)
end

return Shell
