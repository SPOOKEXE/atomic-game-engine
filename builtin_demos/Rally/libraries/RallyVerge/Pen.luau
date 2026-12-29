--!strict
--!optimize 2
-- Draws plants as painted triangles: blades, leaves, fronds and stems.
--
-- A plant is a list of such strokes in a shuffled order. Each coarser mesh takes a shorter piece of the list and
-- makes the strokes wider, so the plant keeps its outline and its colour. Nothing here has a texture: a mesh made
-- by a script can not give a foliage plant one, and real edges do not shimmer as cut-outs without mip levels do.

local Dice = require(script.Parent.Parent.RallyShared.Dice)
local Pace = require(script.Parent.Parent.RallyShared.Pace)

local Pen = {}

-- Position, normal, colour with the open sky as fourth number, and sway: metres of lean, of shake, phase, tissue.
local STRIDE = 56
local LEAF, WOOD = 1, 0.5
Pen.Leaf, Pen.Wood = LEAF, WOOD
-- What the plants around leave of the sky's light. Rays do not see them (`Plants.Make`), so it is painted in here.
local AMONG_OTHERS = 0.6

type Blade = {
	Root: Vector3,
	Knee: Vector3,
	Tip: Vector3,
	Wide: number,
	Low: Vector3,
	High: Vector3,
	OpenLow: number,
	OpenHigh: number,
	Sway: number,
}
type Leaf = {
	At: Vector3,
	Along: Vector3,
	Side: Vector3,
	Normal: Vector3,
	Colour: Vector3,
	Open: number,
	Lean: number,
	Shake: number,
}
type Pinna = {
	At: Vector3,
	Along: Vector3,
	Side: Vector3,
	Normal: Vector3,
	Colour: Vector3,
	Open: number,
	Lean: number,
}
type Stem = { Knots: { Vector3 }, Thick: number, Thin: number, Low: Vector3, High: Vector3, Open: number, Sway: number }

-- A closed low body under sprigs, so a cushion hides the ground it grows on. `Rise` is its height at a place, and `Long`
-- stretches it along X. `Paint` is a tint for a place, 1 being the colour as it is: from above a body of one tone is a blot.
type Mound = {
	Radius: number,
	Long: number?,
	Rise: (x: number, z: number) -> number,
	Low: Vector3,
	High: Vector3,
	Paint: ((x: number, z: number) -> Vector3)?,
}

-- A closed round body with dents: the dark inside of a clump of leaves, or a small stone. `Tissue` is `Pen.Leaf` or `Pen.Wood`.
export type Lump = { At: Vector3, Size: Vector3, Low: Vector3, High: Vector3, Open: number, Lean: number, Tissue: number }

export type Plant = {
	Random: Dice.Dice,
	Lumps: { Lump }, -- the ones that matter most first
	Mound: Mound?,
	Blades: { Blade },
	Leaves: { Leaf },
	Pinnae: { Pinna },
	Stems: { Stem },
}

-- How one mesh of a plant is drawn: the share of the strokes, how much wider they are, and how fine each one is.
export type Level = {
	Blades: number,
	BladeWide: number,
	Segments: number,
	Leaves: number,
	LeafWide: number,
	Pinnae: number,
	PinnaWide: number,
	Teeth: number,
	Stems: number,
	StemWide: number?, -- as they are without it
	Sides: number,
	Rings: number, -- of the mound
	Lumps: number?, -- all without it
	Outline: boolean?, -- leaves with a round outline and a point, for twice the triangles
	Single: boolean?, -- leaves of one triangle: as much green as a folded one, for half of them
}

-- A colour as painters give it, in linear light.
function Pen.Colour(red: number, green: number, blue: number): Vector3
	return Vector3.new((red / 255) ^ 2.2, (green / 255) ^ 2.2, (blue / 255) ^ 2.2)
end

function Pen.New(seed: number): Plant
	return { Random = Dice.new(seed), Lumps = {}, Blades = {}, Leaves = {}, Pinnae = {}, Stems = {} }
end

local function Shuffle(random: Dice.Dice, list: { any })
	for index = #list, 2, -1 do
		local other = random:NextInteger(1, index)
		list[index], list[other] = list[other], list[index]
	end
end

type Sheet = { Points: buffer, Order: buffer, Count: number, Corners: number }

local function Point(s: Sheet, at: Vector3, normal: Vector3, colour: Vector3, open: number, lean: number, shake: number, tissue: number): number
	local index = s.Count
	local offset = index * STRIDE
	local bytes = s.Points
	if offset + STRIDE > buffer.len(bytes) then
		bytes = buffer.create(buffer.len(bytes) * 2)
		buffer.copy(bytes, 0, s.Points)
		s.Points = bytes
	end
	buffer.writef32(bytes, offset, at.X)
	buffer.writef32(bytes, offset + 4, at.Y)
	buffer.writef32(bytes, offset + 8, at.Z)
	buffer.writef32(bytes, offset + 12, normal.X)
	buffer.writef32(bytes, offset + 16, normal.Y)
	buffer.writef32(bytes, offset + 20, normal.Z)
	buffer.writef32(bytes, offset + 24, colour.X)
	buffer.writef32(bytes, offset + 28, colour.Y)
	buffer.writef32(bytes, offset + 32, colour.Z)
	buffer.writef32(bytes, offset + 36, open * AMONG_OTHERS)
	buffer.writef32(bytes, offset + 40, lean)
	buffer.writef32(bytes, offset + 44, shake)
	buffer.writef32(bytes, offset + 48, 0)
	buffer.writef32(bytes, offset + 52, tissue)
	s.Count = index + 1
	return index
end

local function Triangle(s: Sheet, a: number, b: number, c: number)
	local offset = s.Corners * 4
	local bytes = s.Order
	if offset + 12 > buffer.len(bytes) then
		bytes = buffer.create(buffer.len(bytes) * 2)
		buffer.copy(bytes, 0, s.Order)
		s.Order = bytes
	end
	buffer.writeu32(bytes, offset, a)
	buffer.writeu32(bytes, offset + 4, b)
	buffer.writeu32(bytes, offset + 8, c)
	s.Corners += 3
end

-- A ribbon from the root over the knee to the tip, widest a third of the way up. Its normal leans to the sky, as
-- light finds its way into a sward from above whichever way a blade lies.
local function DrawBlade(s: Sheet, blade: Blade, wide: number, segments: number)
	local root, knee, tip = blade.Root, blade.Knee, blade.Tip
	local reach = tip - root
	local side = Vector3.new(-reach.Z, 0, reach.X)
	side = if side.Magnitude < 0.001 then Vector3.xAxis else side.Unit
	local half = blade.Wide * wide * 0.5
	local left, right = 0, 0
	for step = 0, segments do
		local t = step / segments
		local at = root:Lerp(knee, t):Lerp(knee:Lerp(tip, t), t)
		local way = (knee - root):Lerp(tip - knee, t)
		local normal = side:Cross(way)
		normal = (normal.Unit * (if normal.Y < 0 then -1 else 1) + Vector3.new(0, 1.4, 0)).Unit
		local colour = blade.Low:Lerp(blade.High, t)
		local open = blade.OpenLow + (blade.OpenHigh - blade.OpenLow) * t
		local lean = blade.Sway * t * t
		if step == segments then
			local last = Point(s, at, normal, colour, open, lean, lean * 0.06, LEAF)
			Triangle(s, left, right, last)
		else
			local span = side * (half * (if t < 0.3 then 0.7 + t else 1.0 - (t - 0.3) * 0.75))
			-- A blade is folded: one edge lies in shade and melts into what is behind it.
			local nextLeft = Point(s, at - span, normal, colour * 0.62, open * 0.85, lean, lean * 0.06, LEAF)
			local nextRight = Point(s, at + span, normal, colour, open, lean, lean * 0.06, LEAF)
			if step > 0 then
				Triangle(s, left, right, nextRight)
				Triangle(s, left, nextRight, nextLeft)
			end
			left, right = nextLeft, nextRight
		end
	end
end

-- A leaf folded along its middle, widest near its stalk and drawn out to a point.
local function DrawLeaf(s: Sheet, leaf: Leaf, wide: number, outline: boolean?, single: boolean?)
	local along, side = leaf.Along * wide, leaf.Side * wide
	if single then
		-- Askew, so that a crown of them shows no rows of one shape.
		local a = Point(s, leaf.At - side * 0.8, leaf.Normal, leaf.Colour * 0.85, leaf.Open, leaf.Lean, leaf.Shake, LEAF)
		local b = Point(s, leaf.At + side * 1.2 + along * 0.3, leaf.Normal, leaf.Colour, leaf.Open, leaf.Lean, leaf.Shake, LEAF)
		local c = Point(s, leaf.At + along, leaf.Normal, leaf.Colour * 1.05, leaf.Open, leaf.Lean, leaf.Shake, LEAF)
		Triangle(s, a, b, c)
		return
	end
	local lift = leaf.Normal * (side.Magnitude * 0.35)
	if outline then
		local tip = Point(s, leaf.At + along + lift * 0.6, leaf.Normal, leaf.Colour * 0.85, leaf.Open, leaf.Lean, leaf.Shake, LEAF)
		local foot = Point(s, leaf.At, leaf.Normal, leaf.Colour * 0.75, leaf.Open, leaf.Lean, leaf.Shake, LEAF)
		for hand = -1, 1, 2 do
			local out = side * hand
			local normal = (leaf.Normal - out.Unit * 0.4).Unit
			local low = Point(s, leaf.At + along * 0.24 + out * 0.86 + lift, normal, leaf.Colour, leaf.Open, leaf.Lean, leaf.Shake, LEAF)
			local high = Point(s, leaf.At + along * 0.6 + out * 0.78 + lift, normal, leaf.Colour * 1.1, leaf.Open, leaf.Lean, leaf.Shake, LEAF)
			Triangle(s, foot, low, high)
			Triangle(s, foot, high, tip)
		end
		return
	end
	local middle = leaf.At + along * 0.34
	local a = Point(s, leaf.At, leaf.Normal, leaf.Colour * 0.8, leaf.Open, leaf.Lean, leaf.Shake, LEAF)
	local b = Point(s, middle + side + lift, (leaf.Normal - side.Unit * 0.4).Unit, leaf.Colour, leaf.Open, leaf.Lean, leaf.Shake, LEAF)
	local c = Point(s, leaf.At + along, leaf.Normal, leaf.Colour, leaf.Open, leaf.Lean, leaf.Shake, LEAF)
	local d = Point(s, middle - side + lift, (leaf.Normal + side.Unit * 0.4).Unit, leaf.Colour, leaf.Open, leaf.Lean, leaf.Shake, LEAF)
	Triangle(s, a, b, c)
	Triangle(s, a, c, d)
end

-- One side rib of a frond: a narrow blade with leaflets along both edges that do not touch, sagging to its tip. From far
-- off a plain lozenge.
local function DrawPinna(s: Sheet, pinna: Pinna, wide: number, teeth: number)
	local along, side = pinna.Along, pinna.Side * wide
	local normal, colour, open, lean = pinna.Normal, pinna.Colour, pinna.Open, pinna.Lean
	local sag = normal * (-0.16 * along.Magnitude)
	local core = if teeth == 0 then 0.62 else 1 / (teeth + 1)
	-- Few leaflets stand foot to foot, many leave a gap.
	local gap = if teeth < 4 then 0.02 else 0.12
	local a = Point(s, pinna.At, normal, colour * 0.7, open, lean, lean * 0.1, LEAF)
	local b = Point(s, pinna.At + along * 0.35 + side * core + sag * 0.12, normal, colour * 0.9, open, lean, lean * 0.1, LEAF)
	local c = Point(s, pinna.At + along + sag, normal, colour, open, lean, lean * 0.1, LEAF)
	local d = Point(s, pinna.At + along * 0.35 - side * core + sag * 0.12, normal, colour * 0.9, open, lean, lean * 0.1, LEAF)
	Triangle(s, a, b, c)
	Triangle(s, a, c, d)
	for tooth = 1, teeth do
		local from, to = (tooth - 1 + gap) / teeth, (tooth - gap) / teeth
		local first = pinna.At + along * from + sag * (from * from)
		local second = pinna.At + along * to + sag * (to * to)
		for hand = -1, 1, 2 do
			-- No two leaflets are quite alike, or a slope of fern shows rows.
			local own = 0.5 + 0.5 * math.sin(first.X * 911 + first.Z * 577 + first.Y * 331 + hand * 2.1)
			local span = side * (hand * (1 - 0.78 * from) * (0.78 + 0.4 * own))
			local tip = (first + second) * 0.5 + span + along * (0.4 / teeth) + normal * ((own - 0.65) * 0.35 * span.Magnitude)
			local lit = (normal + span.Unit * 0.3).Unit
			local tone = colour * (0.82 + 0.36 * own)
			local e = Point(s, first, lit, tone * 0.72, open * 0.85, lean, lean * 0.1, LEAF)
			local f = Point(s, second, lit, tone * 0.8, open * 0.85, lean, lean * 0.1, LEAF)
			local g = Point(s, tip, lit, tone * 1.1, open, lean, lean * 0.06, LEAF)
			Triangle(s, e, f, g)
		end
	end
end

local function DrawStem(s: Sheet, stem: Stem, wide: number, sides: number)
	local knots = stem.Knots
	local first = s.Count
	for index, at in knots do
		local t = (index - 1) / (#knots - 1)
		local way = (knots[math.min(index + 1, #knots)] - knots[math.max(index - 1, 1)]).Unit
		local side = way:Cross(Vector3.new(0.31, 0.05, 0.95)).Unit
		local other = way:Cross(side)
		local radius = (stem.Thick + (stem.Thin - stem.Thick) * t) * wide
		for step = 0, sides - 1 do
			local angle = 2 * math.pi * step / sides
			local out = side * math.cos(angle) + other * math.sin(angle)
			Point(s, at + out * radius, out, stem.Low:Lerp(stem.High, t), stem.Open, stem.Sway * t * t, 0, WOOD)
		end
	end
	for ring = 0, #knots - 2 do
		for step = 0, sides - 1 do
			local a = first + ring * sides + step
			local b = first + ring * sides + (step + 1) % sides
			Triangle(s, a, b, b + sides)
			Triangle(s, a, b + sides, a + sides)
		end
	end
end

local function DrawMound(s: Sheet, mound: Mound, rings: number)
	local spokes = rings * 2 + 3
	local reach, long = mound.Radius * 0.12, mound.Long or 1
	local first = s.Count
	for ring = 0, rings do
		local out = ring / rings
		for spoke = 0, spokes - 1 do
			local angle = 2 * math.pi * (spoke + ring * 0.5) / spokes
			local x, z = math.cos(angle) * mound.Radius * out * long, math.sin(angle) * mound.Radius * out
			local y = mound.Rise(x, z)
			local normal = Vector3.new(mound.Rise(x - reach, z) - mound.Rise(x + reach, z), 2 * reach, mound.Rise(x, z - reach) - mound.Rise(x, z + reach)).Unit
			local share = 1 - out * out
			local colour = mound.Low:Lerp(mound.High, share)
			if mound.Paint then
				colour *= mound.Paint(x, z)
			end
			Point(s, Vector3.new(x, if ring == rings then -0.05 else y, z), normal, colour, 0.25 + 0.45 * share, 0, 0, LEAF)
			if ring > 0 then
				local a, b = first + (ring - 1) * spokes + spoke, first + (ring - 1) * spokes + (spoke + 1) % spokes
				local c, d = a + spokes, b + spokes
				Triangle(s, a, d, c)
				Triangle(s, a, b, d)
			end
		end
	end
end

local function DrawLump(s: Sheet, lump: Lump, rings: number)
	local spokes = rings + 3
	local at, size = lump.At, lump.Size
	local function Corner(way: Vector3): number
		local dent = 1 + 0.3 * math.noise(way.X * 1.6 + at.X * 7.1, way.Y * 1.6 + at.Y * 7.1, way.Z * 1.6 + at.Z * 7.1)
		if lump.Tissue == LEAF then
			-- Ragged, or it shows as a ball between the leaves.
			dent += 0.4 * math.noise(way.X * 4.3 + at.X * 5.3, way.Y * 4.3 + at.Y * 5.3, way.Z * 4.3 + at.Z * 5.3)
		end
		local share = 0.5 + 0.5 * way.Y
		return Point(s, at + way * size * dent, (way / size).Unit, lump.Low:Lerp(lump.High, share), lump.Open * (0.35 + 0.65 * share), lump.Lean, 0, lump.Tissue)
	end
	local top = Corner(Vector3.yAxis)
	local first = s.Count
	for ring = 1, rings - 1 do
		local down = math.pi * ring / rings
		for spoke = 0, spokes - 1 do
			local angle = 2 * math.pi * (spoke + ring * 0.5) / spokes
			Corner(Vector3.new(math.cos(angle) * math.sin(down), math.cos(down), math.sin(angle) * math.sin(down)))
		end
	end
	local bottom = Corner(-Vector3.yAxis)
	for spoke = 0, spokes - 1 do
		local after = (spoke + 1) % spokes
		Triangle(s, top, first + after, first + spoke)
		for ring = 0, rings - 3 do
			local a, b = first + ring * spokes + spoke, first + ring * spokes + after
			Triangle(s, a, b, b + spokes)
			Triangle(s, a, b + spokes, a + spokes)
		end
		local last = first + (rings - 2) * spokes
		Triangle(s, last + spoke, last + after, bottom)
	end
end

-- The engine takes a mesh at its next tick and holds whoever hands it over until then, so each one waits by itself.
local pending = 0

-- Hands a mesh over. `smooth` works its normals out from the triangles.
function Pen.Upload(mesh: EditableMesh, layout: EditableMeshBufferLayout, points: buffer, order: buffer, smooth: boolean)
	pending += 1
	task.spawn(function()
		assert(mesh:SetGeometryFromBuffer(layout, points, order), `{mesh.Name}: the geometry was refused`)
		if smooth then
			assert(mesh:RecalculateNormals(), `{mesh.Name}: the normals were refused`)
		end
		pending -= 1
	end)
end

-- Waits until every mesh handed over is in.
function Pen.Settle()
	while pending > 0 do
		task.wait()
	end
end

-- One mesh for each level, finest first. Returns their content names and how many triangles each has.
function Pen.Finish(plant: Plant, name: string, levels: { Level }, store: Instance): ({ string }, { number })
	Shuffle(plant.Random, plant.Blades)
	Shuffle(plant.Random, plant.Leaves)
	Shuffle(plant.Random, plant.Pinnae)
	local ids, triangles = {}, {}
	for number, level in levels do
		local sheet: Sheet = { Points = buffer.create(1024 * STRIDE), Order = buffer.create(8192), Count = 0, Corners = 0 }
		if plant.Mound then
			DrawMound(sheet, plant.Mound, level.Rings)
		end
		for index = 1, math.ceil(#plant.Lumps * (level.Lumps or 1)) do
			DrawLump(sheet, plant.Lumps[index], math.max(level.Rings - 2, 3))
		end
		for index = 1, math.ceil(#plant.Blades * level.Blades) do
			Pace.Spend(2)
			DrawBlade(sheet, plant.Blades[index], level.BladeWide, level.Segments)
		end
		for index = 1, math.ceil(#plant.Leaves * level.Leaves) do
			Pace.Spend(2.4)
			DrawLeaf(sheet, plant.Leaves[index], level.LeafWide, level.Outline, level.Single)
		end
		for index = 1, math.ceil(#plant.Pinnae * level.Pinnae) do
			Pace.Spend(9)
			DrawPinna(sheet, plant.Pinnae[index], level.PinnaWide, level.Teeth)
		end
		for index = 1, math.ceil(#plant.Stems * level.Stems) do
			DrawStem(sheet, plant.Stems[index], level.StemWide or 1, level.Sides)
		end
		local points = buffer.create(sheet.Count * STRIDE)
		buffer.copy(points, 0, sheet.Points, 0, buffer.len(points))
		local order = buffer.create(sheet.Corners * 4)
		buffer.copy(order, 0, sheet.Order, 0, buffer.len(order))
		local mesh = Instance.new("EditableMesh")
		mesh.Name = `{name}{number}`
		mesh.Parent = store
		Pen.Upload(mesh, {
			VertexCount = sheet.Count,
			IndexFormat = "u32",
			Stride = STRIDE,
			Position = 0,
			Normal = 12,
			Attribute0 = 24,
			Attribute1 = 40,
		}, points, order, false)
		ids[number] = mesh.ContentId
		triangles[number] = sheet.Corners // 3
	end
	return ids, triangles
end

return Pen
