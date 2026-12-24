--!strict
-- Shot 8, in front: a catwalk before a wall of white equipment panels, and the data module that
-- comes out of its slot.
--
-- The wall's face lies at x = FACE and looks along -X. Everything on it is built on one patch whose
-- u is the set's Z, counted from the wall's far end, and whose v is the height above the catwalk.
local Frost = require(script.Parent.Frost)
local Kit = require(script.Parent.Parent.DerelictKit)
local Mesh = require(script.Parent.Parent.DerelictKit.Mesh)

type Batch = Kit.Batch
type Patch = Kit.Patch
local v = Vector3.new

local Avionics = {}

local FACE = 0.93
local FAR_END, NEAR_END, TOP = -3.95, 2.65, 3.35
-- The slot: its opening, and the middle of the module's front in it.
local SLOT_Z, SLOT_Y = -1.4, 1.27
local WIDE, TALL, LONG = 0.6, 0.3, 0.62
local OPEN_WIDE, OPEN_LOW, OPEN_HIGH = 0.68, 1.08, 1.56
-- Out of the wall, with +X to the right for one who faces it.
local OUT = CFrame.Angles(0, -math.pi / 2, 0)

-- The front of the module, when it is home: +Z out of the wall.
Avionics.Front = CFrame.new(FACE - 0.045, SLOT_Y, SLOT_Z) * OUT
-- The middle of the grip, and the plate for the other hand.
Avionics.Handle = Avionics.Front * CFrame.new(0, -0.005, 0.082)
Avionics.Brace = CFrame.new(FACE - 0.13, 1.42, -1.85) * OUT * CFrame.Angles(math.pi / 2, 0, 0)

-- Where dirt lies on the wall; panels and fittings add theirs as they are built.
local soils: { Frost.Soil } = {}
local function soil(patch: Patch, u: number, w: number, width: number, height: number, round: boolean?)
	table.insert(soils, { At = patch.At(u, w, if round then 0.003 else 0.0018), Width = width, Height = height, Round = round })
end

-- Large type for the station's name: the kit's letters as one band of paint each, mitred where they turn
-- and round where they bend. The kit lays every stroke for itself, and close to the lens the ends of
-- those stand out of the corners.
local function title(batch: Batch, patch: Patch, u: number, w: number, text: string, height: number, weight: number)
	local strokes, width = Kit.Mark.Strokes(text, height)
	local bag, half = Mesh.Bag(batch, "InkBlack"), height * weight / 2
	local start = Vector2.new(u - width / 2, w - height / 2)
	for _, stroke in strokes do
		local count = #stroke
		local closed = count > 3 and (stroke[1] - stroke[count]).Magnitude < 1e-6
		local line: { Vector2 } = {}
		for index = if closed then 2 else 1, count do
			local at = stroke[index]
			local before = stroke[index - 1]
			local after = if index < count then stroke[index + 1] elseif closed then stroke[2] else nil
			local into, out = if before ~= nil then (at - before).Unit else nil, if after ~= nil then (after - at).Unit else nil
			local turn = if into ~= nil and out ~= nil then into:Dot(out) else 0
			if before ~= nil and after ~= nil and turn > 0.5 and turn < 0.99 then
				-- An eighth of a turn stands for a bend: a small arc takes its place.
				local a, b = at:Lerp(before, 0.42), at:Lerp(after, 0.42)
				local most = height * 0.16
				if (a - at).Magnitude > most then a = at + (a - at).Unit * most end
				if (b - at).Magnitude > most then b = at + (b - at).Unit * most end
				for step = 0, 3 do
					local t = step / 3
					table.insert(line, a:Lerp(at, t):Lerp(at:Lerp(b, t), t))
				end
			else
				table.insert(line, at)
			end
		end
		if closed then
			table.insert(line, line[1])
		end
		local last = #line
		local first = bag.VertexCount
		for index, at in line do
			local before = if index > 1 then line[index - 1] elseif closed then line[last - 1] else nil
			local after = if index < last then line[index + 1] elseif closed then line[2] else nil
			local into = if before ~= nil then (at - before).Unit else ((after :: Vector2) - at).Unit
			local out = if after ~= nil then (after - at).Unit else into
			local middle = (into + out).Unit
			local side = Vector2.new(-middle.Y, middle.X) * half / math.max(middle:Dot(out), 0.45)
			for hand = -1, 1, 2 do
				local place = start + at + side * hand
				local on = batch.Frame * patch.At(place.X, place.Y, 0.0012)
				Mesh.Vertex(bag, on.Position, on.ZVector, place.X, place.Y, batch.Seed, 0, 0)
			end
			if index > 1 then
				local a = first + (index - 2) * 2
				Mesh.Quad(bag, a, a + 2, a + 3, a + 1)
			end
		end
	end
end

-- A white panel with screws between two corners given as set Z and height.
local function panel(batch: Batch, wall: Patch, z0: number, y0: number, z1: number, y1: number, surface: string?, depth: number?): Patch
	local gap, deep = 0.006, depth or 0.03
	local w, h = z1 - z0 - gap * 2, y1 - y0 - gap * 2
	local at = wall.At(z0 + gap - FAR_END + w / 2, y0 + gap + h / 2, 0)
	Kit.Shape.Panel(batch, surface or "White", at, w, h, { Depth = deep, Bevel = 0.006, Screws = 0.42, ScrewSize = 0.008 })
	local face = Kit.Greeble.Part(wall, z0 + gap - FAR_END, y0 + gap, z1 - gap - FAR_END, y1 - gap, deep)
	soil(face, w / 2, h / 2, w, h)
	return face
end

-- An amber level of small lamps in a dark housing, with a switch plate beside it.
local function level(batch: Batch, patch: Patch, u: number, w: number, lit: number)
	local Shape, Greeble = Kit.Shape, Kit.Greeble
	soil(patch, u + 0.01, w - 0.05, 0.36, 0.4, true)
	Kit.Piece(batch)
	Shape.Plate(batch, "White", patch, u - 0.1, w - 0.08, u - 0.03, w + 0.09, 0.014, 0.004)
	Shape.Box(batch, "Metal", patch.At(u - 0.065, w + 0.01, 0.022), v(0.026, 0.018, 0.018), 0.004)
	Kit.Mark.Text(batch, patch, u - 0.065, w + 0.055, "PWR", { Height = 0.013, Lift = 0.014 })
	Kit.Mark.Text(batch, patch, u - 0.065, w - 0.045, "16A", { Height = 0.013, Lift = 0.014 })
	Greeble.Vent(batch, "Black", Greeble.Part(patch, u - 0.025, w - 0.08, u + 0.075, w + 0.09), 0.018)
	Shape.Plate(batch, "Black", patch, u + 0.08, w - 0.1, u + 0.125, w + 0.11, 0.045, 0.008)
	local top = Greeble.Part(patch, u + 0.08, w - 0.1, u + 0.125, w + 0.11, 0.045)
	for step = 0, 6 do
		Shape.Plate(batch, if step < lit then "LampAmber" else "LampOff", top, 0.011, 0.018 + step * 0.026, 0.034, 0.038 + step * 0.026, 0.004)
	end
end

-- A round connector with its ring, with a cable from it if `to` is given.
local function socket(batch: Batch, patch: Patch, u: number, w: number, radius: number, surface: string, to: CFrame?)
	local Shape = Kit.Shape
	local at = patch.At(u, w, 0)
	local out = at * CFrame.Angles(math.pi / 2, 0, 0)
	soil(patch, u, w - radius, radius * 5, radius * 8, true)
	Kit.Piece(batch)
	Shape.Cylinder(batch, "Metal", out * CFrame.new(0, 0.008, 0), radius * 1.35, 0.016)
	Shape.Cylinder(batch, surface, out * CFrame.new(0, 0.035, 0), radius, 0.05)
	Shape.Cylinder(batch, "Metal", out * CFrame.new(0, 0.052, 0), radius * 1.12, 0.012)
	if to ~= nil then
		local a, b = at:PointToWorldSpace(v(0, 0, 0.06)), to.Position
		Shape.Cylinder(batch, "Rubber", out * CFrame.new(0, 0.075, 0), radius * 0.62, 0.05)
		local lead = at:PointToWorldSpace(v(0, 0, 0.14))
		Shape.Cable(batch, "Rubber", { a, lead, lead:Lerp(b, 0.5) + v(0, -0.05, 0), b }, radius * 0.34, 0.02)
	end
end

local function dark(batch: Batch, wall: Patch, z0: number, y0: number, z1: number, y1: number, deep: number): Patch
	Kit.Piece(batch)
	Kit.Shape.Plate(batch, "Black", wall, z0 - FAR_END, y0, z1 - FAR_END, y1, deep, 0.008)
	return Kit.Greeble.Part(wall, z0 - FAR_END, y0, z1 - FAR_END, y1, deep)
end

-- The wall itself, round the opening of the slot. `plates` is for brushed steel in the open.
local function wall(batch: Batch, plates: Batch)
	local Shape, Greeble, Mark = Kit.Shape, Kit.Greeble, Kit.Mark
	local face = Shape.FlatPatch(CFrame.new(FACE, TOP / 2, (FAR_END + NEAR_END) / 2) * OUT, NEAR_END - FAR_END, TOP)
	-- What the panels are screwed to: dark, seen in the seams, open where the slot is.
	local a, b = SLOT_Z - OPEN_WIDE / 2, SLOT_Z + OPEN_WIDE / 2
	for _, part in { { FAR_END, a, 0, TOP }, { b, NEAR_END, 0, TOP }, { a, b, 0, OPEN_LOW }, { a, b, OPEN_HIGH, TOP } } do
		Kit.Piece(batch)
		Shape.Box(batch, "Black", CFrame.new(FACE + 0.1, (part[3] + part[4]) / 2, (part[1] + part[2]) / 2), v(0.2, part[4] - part[3], part[2] - part[1]), 0.002)
	end

	-- Far end: a yellow edge and four thick conduits in a recess, clamped to the wall.
	Kit.Piece(batch)
	Shape.Box(batch, "Yellow", CFrame.new(FACE - 0.06, TOP / 2, FAR_END + 0.025), v(0.26, TOP, 0.05), 0.008)
	for index = 0, 3 do
		local z = FAR_END + 0.13 + index * 0.095
		Kit.Piece(batch)
		Shape.Pipe(batch, "Black", { v(FACE - 0.045, 0, z), v(FACE - 0.045, TOP, z) }, 0.036)
		for _, y in { 0.62, 1.62, 2.55 } do
			Shape.Collar(batch, if index % 2 == 0 then "Metal" else "Aluminium", v(FACE - 0.045, y + 0.12, z), Vector3.yAxis, 0.036, 0.05)
		end
	end
	for _, y in { 0.62, 1.62, 2.55 } do
		Kit.Piece(batch)
		Shape.Box(batch, "Metal", CFrame.new(FACE - 0.06, y, FAR_END + 0.27), v(0.13, 0.05, 0.46), 0.006)
	end

	-- The columns of panels, by set Z. The slot is in the third.
	local c = { -3.44, -2.66, -1.99, -0.81, -0.05, 0.78, 1.7, NEAR_END }
	-- Low rows are large and calm.
	for column = 1, 7 do
		local width = c[column + 1] - c[column]
		if column == 3 then
			panel(batch, face, c[3], 0.03, c[3] + width / 2, 0.44)
			panel(batch, face, c[3] + width / 2, 0.03, c[4], 0.44)
			level(batch, panel(batch, face, c[3], 0.44, c[3] + width / 2, 0.86), 0.33, 0.22, 6)
			level(batch, panel(batch, face, c[3] + width / 2, 0.44, c[4], 0.86), 0.33, 0.2, 5)
		elseif column == 4 or column == 6 then
			panel(batch, face, c[column], 0.03, c[column + 1], 0.86)
		else
			panel(batch, face, c[column], 0.03, c[column + 1], 0.44)
			panel(batch, face, c[column], 0.44, c[column + 1], 0.86)
		end
	end

	-- Left of the slot: sockets over a grille, and the smooth plate where a hand can push.
	local left = panel(batch, face, c[1], 0.86, c[2], 1.66)
	Greeble.Vent(batch, "Black", Greeble.Part(left, 0.1, 0.1, 0.42, 0.5), 0.03)
	level(batch, left, 0.6, 0.26, 7)
	Mark.Text(batch, left, 0.26, 0.62, "HEAT EXCH 3", { Height = 0.035 })
	local push = panel(batch, face, c[2], 0.86, c[3], 1.66)
	Mark.Text(batch, push, 0.22, 0.66, "NAV BUS", { Height = 0.038 })
	Mark.Text(batch, push, 0.22, 0.6, "A4 - 02", { Height = 0.026 })
	socket(batch, push, 0.13, 0.42, 0.042, "Copper", face.At(-2.9 - FAR_END, 1.86, 0.06))
	socket(batch, push, 0.29, 0.42, 0.042, "Aluminium")
	socket(batch, push, 0.13, 0.22, 0.03, "Copper")
	socket(batch, push, 0.29, 0.22, 0.03, "Copper")
	Mark.Stripes(batch, "InkBlack", push, 0.04, 0.05, 0.62, 0.09)

	-- The slot's own heavy frame, standing out of the wall.
	local frameHigh = OPEN_HIGH - OPEN_LOW
	for _, part in {
		{ c[3] + 0.01, a - 0.004, 0.87, 1.65 }, { b + 0.004, c[4] - 0.01, 0.87, 1.65 },
		{ a - 0.004, b + 0.004, 0.87, OPEN_LOW - 0.004 }, { a - 0.004, b + 0.004, OPEN_HIGH + 0.004, 1.65 },
	} do
		-- The side towards the lamp is bare steel.
		local bare = part[1] > SLOT_Z
		local into = if bare then plates else batch
		Kit.Piece(into)
		Shape.Box(into, if bare then "Aluminium" else "White", CFrame.new(FACE - 0.02, (part[3] + part[4]) / 2, (part[1] + part[2]) / 2), v(0.045, part[4] - part[3], part[2] - part[1]), 0.004)
	end
	Shape.Doorway(batch, CFrame.new(FACE - 0.02, (OPEN_LOW + OPEN_HIGH) / 2, SLOT_Z) * OUT, OPEN_WIDE - 0.03, frameHigh - 0.03, { Corner = 0.03, Frame = 0.035, Depth = 0.09, Bolts = 0.16, Surface = "Metal" })
	local slot = Greeble.Part(face, 0, 0, NEAR_END - FAR_END, TOP, 0.0425)
	soil(slot, SLOT_Z - FAR_END, (OPEN_HIGH + 1.654) / 2, c[4] - c[3] - 0.02, 1.65 - OPEN_HIGH)
	soil(slot, SLOT_Z - FAR_END, (OPEN_LOW + 0.866) / 2, OPEN_WIDE, OPEN_LOW - 0.874)
	soil(slot, b + 0.12 - FAR_END, 1.26, c[4] - b - 0.014, 0.78)
	soil(slot, b + 0.09 - FAR_END, 1.2, 0.2, 0.5, true)
	-- Steel straps cover the joints of the columns near the lamp, and brackets the frame's upper edge.
	for _, z in { c[4], c[5], c[6] } do
		Kit.Piece(plates)
		Shape.Plate(plates, "Aluminium", face, z - 0.021 - FAR_END, 0.88, z + 0.021 - FAR_END, 1.645, 0.036, 0.004)
		for screw = 0, 4 do
			Shape.Screw(batch, "Metal", face.At(z - FAR_END, 0.92 + screw * 0.17, 0.036), 0.007)
		end
	end
	for _, z in { SLOT_Z - 0.22, SLOT_Z + 0.2 } do
		Kit.Piece(plates)
		Shape.Plate(plates, "Aluminium", slot, z - 0.055 - FAR_END, 1.588, z + 0.055 - FAR_END, 1.634, 0.012, 0.004)
		for hand = -1, 1, 2 do
			Shape.Screw(batch, "Metal", slot.At(z + hand * 0.036 - FAR_END, 1.611, 0.012), 0.008)
		end
	end
	for _, z in { c[3] + 0.08, c[4] - 0.08 } do
		for _, y in { 0.93, 1.59 } do
			Shape.Screw(batch, "Metal", slot.At(z - FAR_END, y, 0), 0.022)
		end
	end
	-- The pad for the other hand, on the frame's far side.
	Kit.Piece(batch)
	Shape.Box(batch, "White", CFrame.new(FACE - 0.075, 1.42, -1.85), v(0.075, 0.27, 0.17), 0.014)
	Shape.Box(batch, "Rubber", CFrame.new(FACE - 0.121, 1.42, -1.85), v(0.018, 0.23, 0.135), 0.008)
	-- An orange latch at its near side, and small print.
	Kit.Piece(batch)
	Shape.Plate(batch, "Orange", slot, b + 0.055 - FAR_END, 1.17, b + 0.125 - FAR_END, 1.4, 0.05, 0.012)
	Shape.Plate(batch, "Black", slot, b + 0.07 - FAR_END, 1.2, b + 0.11 - FAR_END, 1.37, 0.056, 0.004)
	for arrow = 0, 3 do
		Mark.Arrow(batch, "InkYellow", Greeble.Part(slot, 0, 0, 1, 1, 0.056), b + 0.09 - FAR_END, 1.225 + arrow * 0.04, 0.026, 90)
	end
	Mark.Text(batch, slot, SLOT_Z - FAR_END, 0.965, "REC 02  PULL TO RELEASE", { Height = 0.022 })

	-- Under and beside the slot, where hands work: lamp rows, a number plate, and three plugs whose
	-- leads hang down in a bundle.
	local low = Greeble.Part(face, a - FAR_END, 0.88, b - FAR_END, 0.95, 0.0425)
	Shape.Plate(batch, "Black", low, 0.02, 0.012, 0.3, 0.05, 0.01, 0.003)
	for step = 0, 11 do
		Shape.Plate(batch, if step == 4 or step > 9 then "LampOff" else "LampAmber", low, 0.032 + step * 0.0215, 0.021, 0.046 + step * 0.0215, 0.041, 0.013, 0.001)
	end
	Mark.SerialPlate(batch, slot, SLOT_Z + 0.21 - FAR_END, 0.925, 0.15, "KR-209 AVIONICS", "BAY 02 - 458")
	for plug = 0, 2 do
		local z, y = b + 0.18, 1.46 - plug * 0.115
		local at = slot.At(z - FAR_END, y, 0)
		local out = at * CFrame.Angles(math.pi / 2, 0, 0)
		soil(slot, z - FAR_END, y - 0.02, 0.16, 0.2, true)
		Kit.Piece(batch)
		Shape.Cylinder(batch, "Aluminium", out * CFrame.new(0, 0.008, 0), 0.034, 0.016)
		Shape.Cylinder(batch, if plug == 1 then "Orange" else "Black", out * CFrame.new(0, 0.035, 0), 0.024, 0.045)
		local from = at:PointToWorldSpace(v(0, 0, 0.055))
		local knee = v(FACE - 0.13, y - 0.03, z + 0.004 * plug)
		Shape.Pipe(batch, if plug == 1 then "Red" else "Rubber", {
			from, knee, v(FACE - 0.1, 1.05, z + 0.02 - plug * 0.02), v(FACE - 0.075, 0.6 + plug * 0.03, z - 0.03 + plug * 0.02), v(FACE - 0.02, 0.5 + plug * 0.03, z - 0.03 + plug * 0.02),
		}, 0.0095, { Bend = 0.045, Sides = 8 })
	end
	for _, y in { 1.03, 0.72 } do
		Shape.Box(batch, "Metal", CFrame.new(FACE - 0.088, y, b + 0.175), v(0.05, 0.02, 0.085), 0.005)
	end
	for tag = 0, 2 do
		Shape.Plate(batch, "White", slot, b + 0.135 - FAR_END, 1.515 - tag * 0.115, b + 0.225 - FAR_END, 1.535 - tag * 0.115, 0.002)
		Mark.Text(batch, slot, b + 0.18 - FAR_END, 1.525 - tag * 0.115, ({ "DATA A", "PWR 28V", "DATA B" })[tag + 1], { Height = 0.011, Lift = 0.002 })
	end

	-- Right of it: a roll handle, the bay's name and a shelf of connectors.
	local bay = panel(batch, face, c[4], 0.86, c[5], 1.66)
	Kit.Piece(batch)
	Shape.Plate(batch, "Black", bay, 0.08, 0.56, 0.68, 0.72, 0.012, 0.004)
	Shape.Cylinder(batch, "Aluminium", bay.At(0.38, 0.64, 0.055) * CFrame.Angles(0, 0, math.pi / 2), 0.024, 0.42)
	for _, u in { 0.15, 0.61 } do
		Shape.Box(batch, "Metal", bay.At(u, 0.64, 0.035), v(0.05, 0.09, 0.075), 0.008)
	end
	Mark.Text(batch, bay, 0.38, 0.47, "DATA CORE", { Height = 0.04 })
	Mark.Text(batch, bay, 0.38, 0.41, "BAY 02", { Height = 0.04 })
	soil(bay, 0.38, 0.6, 0.76, 0.42, true)
	Mark.Stripes(batch, "InkBlack", bay, 0.09, 0.25, 0.67, 0.3)
	Shape.Box(batch, "Black", bay.At(0.38, 0.09, 0.05), v(0.68, 0.03, 0.12), 0.008)
	for index, kind in { "Metal", "Aluminium", "Orange", "Black" } do
		local foot = bay.At(-0.06 + index * 0.17, 0.105, 0.055)
		Kit.Piece(batch)
		Shape.Cylinder(batch, kind, foot * CFrame.new(0, 0.045, 0), 0.042, 0.09)
		Shape.Cylinder(batch, "Metal", foot * CFrame.new(0, 0.1, 0), 0.028, 0.03)
		Shape.Cylinder(batch, if index % 2 == 0 then "Copper" else kind, foot * CFrame.new(0, 0.13, 0), 0.016, 0.04)
	end
	-- A tool case hangs under the shelf.
	Kit.Piece(batch)
	Shape.Box(batch, "Black", CFrame.new(FACE - 0.12, 0.6, (c[4] + c[5]) / 2), v(0.18, 0.36, 0.56), 0.03)
	local case = Shape.FlatPatch(CFrame.new(FACE - 0.21, 0.6, (c[4] + c[5]) / 2) * OUT, 0.56, 0.36)
	Shape.Plate(batch, "White", case, 0.14, 0.2, 0.42, 0.28, 0.006, 0.002)
	Mark.Text(batch, case, 0.28, 0.24, "SVC 02", { Height = 0.036, Lift = 0.006 })
	for _, u in { 0.06, 0.44 } do
		Shape.Plate(batch, "Metal", case, u, 0.21, u + 0.06, 0.33, 0.02, 0.006)
	end

	-- Nearer than that the camera passes close by: large panels, one grille, one level.
	local near = panel(batch, face, c[5], 0.86, c[6], 1.66)
	level(batch, near, 0.4, 0.4, 5)
	Greeble.Vent(batch, "Black", Greeble.Part(near, 0.1, 0.12, 0.72, 0.24), 0.02)
	panel(batch, face, c[6], 0.86, c[7], 1.66)
	panel(batch, face, c[7], 0.86, c[8], 1.66)

	-- The band row: machines at the left, the orange band with the station's name over the slot.
	local rack = dark(batch, face, c[1] + 0.01, 1.68, c[2] - 0.01, 2.26, 0.03)
	Greeble.Cover(batch, Greeble.Part(rack, 0.03, 0.03, rack.Width - 0.03, rack.Height - 0.03), { Scale = 0.22, Density = 0.8, Height = 0.3, Panels = { "White", "Black", "Metal" }, Blocks = { "White", "Metal", "Black", "Copper" }, Lamps = { "LampAmber" }, LampChance = 0.7 })
	local meter = panel(batch, face, c[2], 1.66, c[3], 2.28)
	Shape.Plate(batch, "Black", meter, 0.05, 0.1, 0.62, 0.54, 0.05, 0.012)
	local grid = Greeble.Part(meter, 0.05, 0.1, 0.62, 0.54, 0.05)
	Greeble.Vent(batch, "Metal", Greeble.Part(grid, 0.16, 0.05, 0.44, 0.39), 0.02)
	Shape.Plate(batch, "White", grid, 0.02, 0.05, 0.14, 0.39, 0.012, 0.004)
	Mark.Text(batch, grid, 0.08, 0.32, "16A", { Height = 0.022, Lift = 0.012 })
	Shape.Box(batch, "Metal", grid.At(0.08, 0.22, 0.02), v(0.04, 0.03, 0.03), 0.005)
	for step = 0, 5 do
		Shape.Plate(batch, "LampAmber", grid, 0.47, 0.06 + step * 0.055, 0.53, 0.1 + step * 0.055, 0.006)
	end
	local name = panel(batch, face, c[3], 1.66, c[5], 2.28)
	-- The station's name sits low on it, for the camera cuts the wall above.
	Mark.Band(batch, "InkOrange", name, 0.012, 0.1, name.Width - 0.012, 0.225)
	title(batch, name, 0.62, 0.062, "AVIONICS - A4", 0.046, 0.15)
	title(batch, name, 1.42, 0.062, "HALCYON", 0.034, 0.15)
	-- The kit's zero has a slash, which a name does not want.
	title(batch, name, 0.66, 0.1625, "KR-2O9", 0.082, 0.18)
	Mark.Warning(batch, "InkBlack", name, 0.36, 0.1625, 0.085)
	panel(batch, face, c[5], 1.66, c[6], 2.28)
	panel(batch, face, c[6], 1.66, c[8], 2.28)
	-- Over it ducts and dark trays that end the picture above.
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", CFrame.new(FACE - 0.16, 2.37, (c[1] + NEAR_END) / 2), v(0.36, 0.14, NEAR_END - c[1]), 0.012)
	for index = 0, 3 do
		Shape.Pipe(batch, ({ "Copper", "Aluminium", "Black", "Red" })[index + 1], { v(FACE - 0.05 - index * 0.09, 2.51, FAR_END - 0.3), v(FACE - 0.05 - index * 0.09, 2.51, NEAR_END) }, 0.034, { Flanges = 1.1 })
	end
	Greeble.Cover(batch, Greeble.Part(face, 0.5, 2.6, NEAR_END - FAR_END, TOP), { Scale = 0.7, Density = 0.5, Height = 0.3, Panels = { "White", "Metal", "Black" }, Blocks = { "Metal", "Black", "White" }, LampChance = 0.2 })
	-- The side of the wall that looks into the hall.
	Shape.Box(batch, "Metal", CFrame.new(FACE + 0.75, TOP / 2, FAR_END - 0.03), v(1.4, TOP, 0.06), 0.01)
	Greeble.Cover(batch, Shape.FlatPatch(CFrame.new(FACE + 0.75, TOP / 2, FAR_END - 0.06) * CFrame.Angles(0, math.pi, 0), 1.4, TOP), { Scale = 0.8, Density = 0.4, Height = 0.2, LampChance = 0 })
end

-- Inside the slot: a dark box with two rails. The lamps are a batch of their own, for they go out.
local function cavity(batch: Batch, lamps: Batch)
	local Shape, Greeble = Kit.Shape, Kit.Greeble
	local middle = (OPEN_LOW + OPEN_HIGH) / 2
	local high = OPEN_HIGH - OPEN_LOW
	local deep = 0.86
	for _, side in { -1, 1 } do
		Shape.Box(batch, "Black", CFrame.new(FACE + deep / 2, middle, SLOT_Z + side * (OPEN_WIDE / 2 + 0.02)), v(deep, high + 0.08, 0.04), 0.002)
		Kit.Piece(batch)
		Shape.Box(batch, "Aluminium", CFrame.new(FACE + deep / 2 - 0.02, SLOT_Y - TALL / 2 - 0.006, SLOT_Z + side * (WIDE / 2 - 0.02)), v(deep, 0.024, 0.045), 0.003)
	end
	Shape.Box(batch, "Black", CFrame.new(FACE + deep / 2, OPEN_LOW - 0.02, SLOT_Z), v(deep, 0.04, OPEN_WIDE), 0.002)
	Shape.Box(batch, "Black", CFrame.new(FACE + deep / 2, OPEN_HIGH + 0.02, SLOT_Z), v(deep, 0.04, OPEN_WIDE), 0.002)
	local back = Shape.FlatPatch(CFrame.new(FACE + deep, middle, SLOT_Z) * OUT, OPEN_WIDE, high)
	Shape.Ground(batch, "Black", back)
	for column = 0, 4 do
		for row = 0, 1 do
			Kit.Piece(batch)
			Shape.Cylinder(batch, "Copper", back.At(0.1 + column * 0.12, 0.12 + row * 0.13, 0.03) * CFrame.Angles(math.pi / 2, 0, 0), 0.022, 0.06, { Sides = 10 })
		end
	end
	-- A lintel of amber lamps over the module, set a hand's width inside.
	local lintel = Shape.FlatPatch(CFrame.new(FACE + 0.06, OPEN_HIGH - 0.045, SLOT_Z) * OUT, OPEN_WIDE, 0.07)
	Shape.Plate(batch, "Black", lintel, 0, 0, OPEN_WIDE, 0.07, 0.012, 0.004)
	local on = Greeble.Part(lintel, 0, 0, OPEN_WIDE, 0.07, 0.012)
	for step = 0, 15 do
		Shape.Plate(lamps, "LampAmber", on, 0.16 + step * 0.0155, 0.022, 0.17 + step * 0.0155, 0.048, 0.003, 0.001)
	end
	for step = 0, 2 do
		Shape.Plate(lamps, "LampAmber", on, 0.05 + step * 0.03, 0.02, 0.072 + step * 0.03, 0.05, 0.003, 0.001)
		Shape.Plate(lamps, "LampAmber", on, 0.52 + step * 0.03, 0.02, 0.542 + step * 0.03, 0.05, 0.003, 0.001)
	end
end

-- The module in its own space: the middle of its front, +Z out of the wall.
local function module(batch: Batch)
	local Shape, Greeble, Mark = Kit.Shape, Kit.Greeble, Kit.Mark
	-- Front plate, 2 cm wider than the box behind it all round.
	Kit.Piece(batch)
	local outline = Shape.RoundedOutline(WIDE + 0.04, TALL + 0.04, 0.028, 5)
	Shape.Sweep(batch, "White", { CFrame.new(0, 0, -0.026), CFrame.new(0, 0, -0.003) }, { 0, 0.023 }, outline, { Caps = true })
	Shape.Sweep(batch, "White", { CFrame.new(0, 0, -0.003), CFrame.new(0, 0, 0) }, { 0, 0.004 }, Shape.RoundedOutline(WIDE + 0.034, TALL + 0.034, 0.025, 5), { Caps = true })
	local face = Shape.FlatPatch(CFrame.new(0, 0, 0), WIDE + 0.04, TALL + 0.04)
	for _, u in { 0.032, WIDE + 0.008 } do
		for _, w in { 0.032, TALL + 0.008 } do
			Shape.Cylinder(batch, "Black", face.At(u, w, 0.004) * CFrame.Angles(math.pi / 2, 0, 0), 0.015, 0.008)
			Shape.Screw(batch, "Metal", face.At(u, w, 0.008), 0.009)
		end
	end
	-- The display over the grip, a warning and a number beside it.
	Kit.Piece(batch)
	Shape.Plate(batch, "Black", face, 0.13, 0.245, 0.42, 0.31, 0.012, 0.004)
	local display = Greeble.Part(face, 0.13, 0.245, 0.42, 0.31, 0.012)
	Mark.Text(batch, display, 0.075, 0.034, "REC 02", { Height = 0.022, Ink = "InkWhite" })
	Shape.Plate(batch, "LampAmber", display, 0.15, 0.014, 0.225, 0.052, 0.004, 0.002)
	Shape.Plate(batch, "Metal", display, 0.24, 0.016, 0.275, 0.05, 0.006, 0.002)
	Mark.Text(batch, face, 0.07, 0.235, "NAV", { Height = 0.02 })
	Mark.Warning(batch, "InkBlack", face, 0.56, 0.21, 0.052)
	Mark.Barcode(batch, "InkBlack", face, 0.53, 0.13, 0.065, 0.028)
	Mark.Text(batch, face, 0.562, 0.118, "209 200 458", { Height = 0.008 })
	Mark.Text(batch, face, 0.32, 0.05, "KR-209 / 02", { Height = 0.02 })
	-- The grip: two yellow blocks with steel ends, and the bar between them.
	for _, side in { -1, 1 } do
		Kit.Piece(batch)
		Shape.Box(batch, "Yellow", CFrame.new(side * 0.125, -0.005, 0.045), v(0.05, 0.075, 0.09), 0.008)
		Shape.Box(batch, "Yellow", CFrame.new(side * 0.125, -0.005, 0.006), v(0.07, 0.11, 0.012), 0.003)
		Shape.Cylinder(batch, "Aluminium", CFrame.new(side * 0.168, -0.005, 0.082) * CFrame.Angles(0, 0, math.pi / 2), 0.024, 0.045)
		Shape.Cylinder(batch, "Metal", CFrame.new(side * 0.192, -0.005, 0.082) * CFrame.Angles(0, 0, math.pi / 2), 0.012, 0.008)
	end
	Shape.Cylinder(batch, "Yellow", CFrame.new(0, -0.005, 0.082) * CFrame.Angles(0, 0, math.pi / 2), 0.021, 0.21)

	-- The box behind: copper ribs on both sides between steel edges, held by straps.
	local back = -0.03 - LONG
	Shape.Box(batch, "Black", CFrame.new(0, -0.012, -0.03 - LONG / 2), v(WIDE - 0.05, TALL - 0.05, LONG), 0.004)
	Shape.Box(batch, "Metal", CFrame.new(0, 0, back), v(WIDE - 0.01, TALL - 0.01, 0.02), 0.006)
	for _, side in { -1, 1 } do
		local x = side * (WIDE / 2 - 0.02)
		for rib = 0, 45 do
			Kit.Piece(batch)
			Shape.Cylinder(batch, "Copper", CFrame.new(x, -0.01, -0.062 - rib * 0.0122), 0.0056, TALL - 0.075, { Sides = 8, Bevel = 0.001 })
		end
		for _, y in { -TALL / 2 + 0.012, TALL / 2 - 0.022 } do
			Kit.Piece(batch)
			Shape.Box(batch, "Aluminium", CFrame.new(x, y, -0.03 - LONG / 2), v(0.03, 0.024, LONG), 0.005)
		end
		Shape.Pipe(batch, "Copper", { v(x + side * 0.006, -TALL / 2 + 0.03, -0.045), v(x + side * 0.006, TALL / 2 - 0.035, -0.045) }, 0.011)
		for _, z in { -0.24, -0.46 } do
			Kit.Piece(batch)
			Shape.Pipe(batch, "Aluminium", { v(x + side * 0.012, -TALL / 2 + 0.01, z), v(x + side * 0.012, TALL / 2 - 0.004, z), v(x - side * 0.05, TALL / 2 + 0.004, z) }, 0.0065, { Bend = 0.02 })
		end
	end
	for _, z in { -0.05, back + 0.03 } do
		Shape.Box(batch, "Metal", CFrame.new(0, TALL / 2 - 0.004, z), v(WIDE - 0.05, 0.022, 0.03), 0.004)
		for clip = -2, 2 do
			Shape.Box(batch, "Black", CFrame.new(clip * 0.115, TALL / 2 + 0.008, z), v(0.03, 0.012, 0.036), 0.003)
		end
	end
end

-- Lamps give the engine's own surfaces no highlight, and glass and copper are nothing without one,
-- so both bring their own `Light`. `place` is the middle of the glass in the world, and in w the
-- wall's face, for behind it no lamp of the room gets at the module.
local GLASS = [[
#include "engine/look"
#pragma parameter vec4 place = 0, 0, 0, 1000
#pragma parameter vec3 tint = 0.05, 0.14, 0.62
#pragma parameter float lamps = 1

// Thick blue glass over windings: the eye looks two centimetres down into it.
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 bent = refract(-i.View, i.Normal, 0.66);
	vec2 on = vec2(i.WorldPosition.z - place.z, place.x - i.WorldPosition.x);
	vec2 deep = on + vec2(bent.z, -bent.x) / max(-bent.y, 0.25) * 0.024;
	float top = smoothstep(0.6, 0.9, i.Normal.y);
	float board = abs(fract(deep.x / 0.126 + 0.5) - 0.5) * 0.126;
	float wound = abs(sin(deep.y * 3.14159 / 0.0085));
	float pixel = clamp(fwidth(deep.y) / 0.0085, 0.0, 1.0);
	wound = mix(wound, 0.64, pixel);
	float round_ = sqrt(max(1.0 - pow(board / 0.052, 2.0), 0.0));
	float coil = smoothstep(0.054, 0.05, board) * (0.25 + 0.75 * wound) * (0.35 + 0.65 * round_);
	float bar = smoothstep(0.0045, 0.0035, abs(deep.x)) + smoothstep(0.006, 0.005, abs(abs(deep.y) - 0.17));
	vec3 inside = vec3(0.75, 0.5, 0.36) * coil + vec3(0.55) * clamp(bar, 0.0, 1.0);
	float way = 1.0 / max(-bent.y, 0.3);
	float dust = LookFbm(vec3(on * 14.0, 1.0));
	float wipe = smoothstep(0.35, 0.7, LookNoise(vec3(on.x * 22.0 + on.y * 9.0, on.y * 5.0, 2.0)));
	o.Albedo = mix(tint * 0.4, inside * pow(tint * 1.5, vec3(way * 0.75)), top);
	o.Custom[0] = vec4(dust * wipe * 0.05 + 0.012 * smoothstep(0.25, 0.262, max(abs(on.x), abs(on.y))), smoothstep(place.w + 0.03, place.w - 0.02, i.WorldPosition.x), 0.0, 0.0);
	o.Roughness = 0.07 + 0.12 * dust * wipe;
	// The row of lamps in the slot stands mirrored in it, 0.17 over it and at the wall.
	vec3 ray = reflect(-i.View, i.Normal);
	float mirror = 0.05 + 0.95 * pow(1.0 - clamp(dot(i.Normal, i.View), 0.0, 1.0), 5.0);
	float run = (place.w + 0.05 - i.WorldPosition.x) / max(ray.x, 0.02);
	vec2 hit = vec2(i.WorldPosition.z - place.z + ray.z * run, i.WorldPosition.y - place.y + ray.y * run);
	float row = step(0.02, ray.x) * smoothstep(0.022, 0.008, abs(hit.y - 0.145)) * step(abs(hit.x), 0.13) * smoothstep(0.2, 0.4, abs(fract(hit.x / 0.0155) - 0.5));
	o.Emissive = vec3(1.0, 0.5, 0.12) * 4.0 * row * mirror * lamps * top;
}

vec3 Light(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float side = max(dot(s.Normal, l.Direction), 0.0);
	float shine = BrdfGgx(s.Normal, view, l.Direction, max(s.Roughness, 0.09)) * 0.05;
	return (s.Albedo * side + s.Custom[0].x * side + shine) * s.Custom[0].y * l.Colour * l.Shadow;
}
]]

local COPPER = [[
#include "engine/look"
#pragma parameter vec4 place = 0, 0, 0, 1000

// Enamelled copper wire: each turn has a bright line, darker where hands and heat were.
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 piece = i.Attributes[0];
	float heat = LookFbm(vec3(i.WorldPosition.z * 9.0, i.WorldPosition.y * 9.0, 3.0));
	float turn = LookHash(vec3(piece.x * 91.0, 3.0, 1.0));
	vec3 bright = mix(vec3(0.80, 0.36, 0.17), vec3(0.90, 0.50, 0.26), turn);
	o.Albedo = mix(bright, vec3(0.24, 0.10, 0.07), smoothstep(0.45, 0.75, heat) * 0.7) * (1.0 - 0.6 * piece.z);
	o.Roughness = 0.26 + 0.2 * heat;
	// The key hangs close above, so the turns shine most in their upper half.
	float down = (place.y - i.WorldPosition.y) / 0.3;
	o.Custom[0] = vec4(smoothstep(place.w + 0.03, place.w - 0.02, i.WorldPosition.x), 0.25 + 1.6 * exp(-pow((down - 0.3) / 0.24, 2.0)), 0.0, 0.0);
}

// Upright turns: a lamp runs up and down them as one long streak, wherever it stands, and what is left
// of it round them is a soft sheen.
vec3 Light(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float side = max(dot(s.Normal, l.Direction), 0.0);
	vec3 halfway = normalize(view + l.Direction);
	vec3 flat_ = normalize(vec3(halfway.x, halfway.y * 0.25, halfway.z));
	float streak = pow(max(dot(s.Normal, flat_), 0.0), 90.0) * exp(-halfway.y * halfway.y * 1.2) * smoothstep(0.0, 0.2, side) * s.Custom[0].y;
	float shine = min(BrdfGgx(s.Normal, view, l.Direction, s.Roughness), 2.0);
	vec3 metal = s.Albedo * (side * 0.3 + shine * 0.6 + streak * 1.6) + vec3(1.0, 0.8, 0.62) * streak * 0.35;
	return metal * s.Custom[0].x * l.Colour * l.Shadow;
}
]]

type Moving = { Part: BasePart, Offset: CFrame }
local moving: { Moving } = {}
local lamps: MeshPart? = nil
local lampPower = 0
local lampLight: (PointLight | SpotLight)? = nil
local home = CFrame.identity
local wallFace = 0

-- Tells the module's own surfaces where they are.
local function tell(out: number, power: number)
	local middle = home:PointToWorldSpace(v(0, TALL / 2 + 0.008, out - 0.03 - LONG / 2))
	local place = Rect.new(middle.X, middle.Y, middle.Z, wallFace)
	local glass, copper = Frost.Look("BaysModuleGlass", GLASS) :: any, Frost.Look("BaysModuleCopper", COPPER) :: any
	glass:SetMaterialParameter("place", place)
	glass:SetMaterialParameter("lamps", power)
	copper:SetMaterialParameter("place", place)
end

function Avionics.Build(parent: Instance, origin: CFrame)
	table.clear(soils)
	local front, plates = Kit.Batch(1, 91), Kit.Batch(1, 94)
	wall(front, plates)
	local glow = Kit.Batch(1, 92)
	cavity(front, glow)
	-- The catwalk under the feet, with its kerb, and the yellow rail to the hall.
	local Shape = Kit.Shape
	Shape.Box(front, "Grating", CFrame.new(-0.05, -0.02, -0.82), v(1.92, 0.04, 6.96), 0.002)
	for beam = 0, 5 do
		Shape.Box(front, "Metal", CFrame.new(-0.05, -0.1, 2.4 - beam * 1.3), v(1.92, 0.12, 0.07), 0.006)
	end
	for _, x in { -1.03, 0.9 } do
		Kit.Piece(front)
		Shape.Box(front, "Metal", CFrame.new(x, -0.05, -0.82), v(0.05, 0.2, 6.96), 0.008)
	end
	Shape.Rail(front, "Yellow", { v(-1.03, 0, 2.6), v(-1.03, 0, FAR_END - 0.35) }, 1.08, { Radius = 0.024, Apart = 1.45 })
	task.wait()

	home = origin * Avionics.Front
	local box = Kit.Batch(1, 93)
	module(box)
	wallFace = origin.X + FACE
	table.clear(moving)
	local parts = Kit.PlaceAll({
		{ Batch = front, Parent = parent, Origin = origin, Options = { Name = "Avionics" } },
		{ Batch = glow, Parent = parent, Origin = origin, Options = { Name = "SlotLamps", Shadow = false } },
		{ Batch = box, Parent = parent, Origin = home, Options = { Name = "Module" } },
		{ Batch = plates, Parent = parent, Origin = origin, Options = { Name = "Plates" } },
	})
	parts[4].Aluminium.MaterialInstance = Frost.Brushed(Kit.Span("Aluminium"))
	-- Old paint, not paper: the lamp makes it warm, and its bright places are where that rakes.
	parts[1].White.Color = Color3.new(0.82, 0.8, 0.77)
	parts[1].InkOrange.Color = Color3.new(0.76, 0.43, 0.06)
	local dirt = Frost.Grime("WallGrime", soils)
	Frost.Settle()
	Frost.Place(dirt, parent, origin)
	parts[1].Grating.MaterialInstance = Frost.Grating(Kit.Span("Grating"))
	parts[1].InkBlack.MaterialInstance = Frost.Print()
	parts[1].InkOrange.MaterialInstance = Frost.Print()
	parts[3].InkBlack.MaterialInstance = Frost.Print()
	lamps = parts[2].LampAmber
	lampPower = parts[2].LampAmber.EmissiveStrength
	for surface, part in parts[3] do
		if surface == "Copper" then
			part.MaterialInstance = Frost.Look("BaysModuleCopper", COPPER)
		end
		table.insert(moving, { Part = part, Offset = home:ToObjectSpace(part.CFrame) })
	end
	local glass = Instance.new("Part")
	glass.Name = "ModuleGlass"
	glass.Anchored = true
	glass.CanCollide = false
	glass.Size = v(WIDE - 0.075, 0.012, LONG - 0.075)
	glass.Color = Color3.fromRGB(14, 32, 130)
	glass.MaterialInstance = Frost.Look("BaysModuleGlass", GLASS)
	glass.CFrame = home * CFrame.new(0, TALL / 2 + 0.002, -0.03 - LONG / 2)
	glass.Parent = parent
	table.insert(moving, { Part = glass, Offset = home:ToObjectSpace(glass.CFrame) })

	-- The lamps in the slot light the glass until they go out.
	lampLight = Kit.Lamp(parent, origin * CFrame.new(FACE, OPEN_HIGH - 0.05, SLOT_Z), Color3.fromRGB(255, 170, 70), 1.4, 1.6, { Name = "SlotLight" })
end

-- `out` is how far the module has come, in metres.
function Avionics.Step(seconds: number, out: number)
	local at = home * CFrame.new(0, 0, out)
	for _, piece in moving do
		piece.Part.CFrame = at * piece.Offset
	end
	-- The contacts part after the first centimetres: the lamps flicker twice and are out.
	local since = out - 0.045
	local power = if since < 0 then 1 elseif since < 0.05 then (if math.floor(seconds * 14) % 2 == 0 then 0.25 else 0.9) else 0
	tell(out, power)
	if lamps ~= nil then
		lamps.EmissiveStrength = lampPower * power
	end
	if lampLight ~= nil then
		lampLight.Brightness = 1.4 * power
	end
end

return Avionics
