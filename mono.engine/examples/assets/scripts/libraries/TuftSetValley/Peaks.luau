--!strict
-- The great rocks of the valley: crags with spires, a long cliff, and capes far out at sea. Each is one
-- mesh, broken along upright joints and stepped in beds, and answers where trees can stand on it.

local Land = require(script.Parent.Land)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Skins = require(script.Parent.Parent.TuftNature.Skins)

local Peaks = {}

local noise, abs, sqrt, floor = math.noise, math.abs, math.sqrt, math.floor

-- One column of a crag: where it stands beside the crag's middle, how thick it is at the foot, how high
-- it goes, and how it narrows: 1 is a cone, a large number a tower with a flat top.
export type Pillar = { X: number, Z: number, Radius: number, Top: number, Point: number }

-- A tree's place: its foot, and how high such a place lets it grow.
export type Perch = { At: Vector3, Size: number }

-- How far beds of hard rock stand out at a height.
local function beds(y: number, seed: number): number
	local bed = y * 0.16 + noise(y * 0.05, seed * 1.7, 0.5) * 1.5
	local index = floor(bed)
	local inside = bed - index
	return (Shapes.Chance(seed, index + 500, 3) - 0.5) * math.min(inside * 6, (1 - inside) * 4, 1)
end

-- How far the rock stands out of its plain shape at a place, in metres: buttresses, joints, blocks. And how
-- far in it lies there, below 0 in a crack.
local function relief(x: number, y: number, z: number, seed: number): (number, number)
	local great = 0.5 - abs(noise(x * 0.036 + seed, y * 0.006, z * 0.036)) * 2.4
	local joint = 0.4 - abs(noise(x * 0.11, y * 0.017 + seed, z * 0.11)) * 2.2
	local block = noise(x * 0.29, y * 0.13 + seed, z * 0.29)
	return great * 8 + joint * 3.6 + block * 1.9 + beds(y + noise(x * 0.05, seed, z * 0.05) * 7, seed) * 2.4, math.min(joint + 0.25, great + 0.45) + block * 0.3
end

local function material(skin: string, metres: number, moss: number): Material
	return Skins.Make({ Skin = skin, Metres = metres, Moss = moss, Patches = 0.9, Relief = 1.3 })
end

-- The grey crags: cliffs with tiles of thirty metres, and between them boulder stone with tiles of fourteen.
local CRAG = Skins.Make({ Skin = "CliffGrey", Metres = 14, Paint = { "Moss", "Stone", "CliffWarm", "CliffGrey" }, Patches = 0.9, Relief = 1.4 })

-- Adds one body of rock whose sides can all be seen from its middle: where several pillars reach a way,
-- the farthest is the surface.
local function body(b: any, middle: Vector3, low: number, pillars: { Pillar }, sides: number, step: number, seed: number, perches: { Perch }, moss: number?)
	local top = 0
	for _, pillar in pillars do
		if pillar.X == 0 and pillar.Z == 0 then
			top = math.max(top, pillar.Top)
		end
	end
	local rows = math.ceil((top - low) / step)
	local first = b.Count
	local before = table.create(sides, 0)
	for row = 0, rows do
		local y = low + (top - low) * row / rows
		for side = 0, sides do
			local index
			local angle = (side % sides) / sides * 2 * math.pi
			local cx, cz = math.cos(angle), math.sin(angle)
			local reach = 0
			for _, pillar in pillars do
				local up = (y - low) / (pillar.Top - low)
				if up < 1 then
					local radius = pillar.Radius * (1 - up ^ pillar.Point)
					local along = cx * pillar.X + cz * pillar.Z
					local off = cx * pillar.Z - cz * pillar.X
					local inside = radius * radius - off * off
					if inside > 0 then
						reach = math.max(reach, along + sqrt(inside))
					end
				end
			end
			local x, z = middle.X + cx * reach, middle.Z + cz * reach
			local out = 0
			if reach > 0 then
				out = math.max(reach + (relief(x, y, z, seed)) * math.min(reach / 14, 1), reach * 0.35)
			end
			local place = Vector3.new(middle.X + cx * out, y, middle.Z + cz * out)
			index = Shapes.Point(b, place, Vector3.new(cx, 0, cz), side, y)
			local ledge = 0
			if side < sides and row > 0 then
				local set = before[side + 1] - out
				ledge = math.clamp(set / step - 0.7, 0, 1)
				if set > step * 1.1 and Shapes.Chance(seed, index, 71) < 0.42 then
					table.insert(perches, {
						At = Vector3.new(middle.X + cx * (out + set * 0.5), y - step * 0.75, middle.Z + cz * (out + set * 0.5)),
						Size = math.clamp(4 + set * 1.6, 5, 13),
					})
				end
				before[side + 1] = out
			elseif side < sides then
				before[side + 1] = out
			end
			if moss then
				-- Great stains, longer than they are wide as water leaves them, darker in the cracks and pale on what stands out.
				-- They and the second stone hide that each picture of rock repeats.
				local crack = select(2, relief(x, y, z, seed))
				local stain = noise(x * 0.021, y * 0.012 + seed, z * 0.021) + 0.55 * noise(x * 0.07, y * 0.03, z * 0.07 + seed)
				local drift = Land.Smooth(0.2, 0.5, noise(x * 0.04, y * 0.04, z * 0.04 + seed * 3.1))
				local green = math.clamp((ledge * 1.2 + drift * 0.4) * moss * 2.4, 0, 1)
				local dark = math.max(Land.Smooth(0.1, 0.45, stain), Land.Smooth(-0.4, -1, crack) * 0.8) * (1 - green)
				-- Never the one stone alone: it is smooth, and a whole face of it in shade is a black hole.
				dark *= 0.52
				local pale = Land.Smooth(-0.1, -0.45, stain) * 0.45 * (1 - green - dark)
				Shapes.Row(b, 0, green, dark, pale, 1)
				Shapes.Row(b, 1, place.X, place.Y, place.Z, 0)
			else
				Shapes.Row(b, 0, ledge * 0.7 - 0.12, 0, 0, 0)
			end
			if side == sides then
				Shapes.Weld(b, index, index - sides)
			end
		end
	end
	for row = 0, rows - 1 do
		for side = 0, sides - 1 do
			local a = first + row * (sides + 1) + side
			local c = a + sides + 1
			Shapes.Triangle(b, a, c, a + 1)
			Shapes.Triangle(b, a + 1, c, c + 1)
		end
	end
end

export type Plan = {
	Seed: number,
	Low: number,
	Pillars: { Pillar },
	-- Spires that stand on the crag by themselves.
	Spires: { { At: Vector3, Radius: number, Top: number } }?,
	Skin: string?,
	Metres: number?,
	Moss: number?,
	-- Metres between points.
	Step: number?,
	Sides: number?,
	-- Builds it at one size and shows it at another: a rock of ten metres then has the joints of a crag.
	Scale: number?,
}

-- A crag round `middle`. The first pillar stands on the middle and is the highest.
function Peaks.Crag(name: string, middle: Vector3, plan: Plan, origin: CFrame, parent: Instance): { Perch }
	local perches: { Perch } = {}
	local step = plan.Step or 2.4
	local b = Shapes.New(16000)
	-- A crag of the far country is wider than many tiles of its rock, so it is painted with several.
	local painted = if plan.Skin == nil then plan.Moss or 0.42 else nil
	body(b, middle, plan.Low, plan.Pillars, plan.Sides or 200, step, plan.Seed, perches, painted)
	for index, spire in plan.Spires or {} do
		local foot = { X = 0, Z = 0, Radius = spire.Radius, Top = spire.Top, Point = 1.25 }
		body(b, middle + spire.At, middle.Y + spire.At.Y, { foot }, 28, step * 0.7, plan.Seed + index, {}, painted)
	end
	local shape = Shapes.Finish(b, `Valley{name}`, true)
	local paint = if plan.Skin then material(plan.Skin, plan.Metres or 16, plan.Moss or 0.42) else CRAG
	Shapes.Part(name, shape, paint, origin, parent, Vector3.one * (plan.Scale or 1))
	return perches
end

-- A long cliff along places on its foot, facing to the left of the way they go. `top` says how high the
-- land behind it is.
function Peaks.Wall(
	name: string,
	places: { Vector2 },
	low: number,
	top: (x: number, z: number) -> number,
	-- `Relief` is how much larger its forms are than a crag's.
	plan: { Seed: number, Step: number, Metres: number, Relief: number, Lean: number },
	origin: CFrame,
	parent: Instance
): ({ Perch }, (along: number, y: number) -> Vector3)
	local points = {}
	for _, place in places do
		table.insert(points, Vector3.new(place.X, 0, place.Y))
	end
	local lengths = { 0 }
	for index = 2, #points do
		lengths[index] = lengths[index - 1] + (points[index] - points[index - 1]).Magnitude
	end
	local whole = lengths[#points]
	local columns = math.ceil(whole / plan.Step)
	local perches: { Perch } = {}
	-- Where the face is so far along and so high, and how high the cliff is there.
	local function face(along: number, up: number): (Vector3, number, Vector3, number)
		local span = 1
		while span < #points - 1 and lengths[span + 1] < along do
			span += 1
		end
		local t = math.clamp((along - lengths[span]) / (lengths[span + 1] - lengths[span]), 0, 1)
		local before, after = points[math.max(span - 1, 1)], points[math.min(span + 2, #points)]
		local a, c = points[span], points[span + 1]
		local m, n = (c - before) * 0.5, (after - a) * 0.5
		local t2, t3 = t * t, t * t * t
		local foot = a * (2 * t3 - 3 * t2 + 1) + m * (t3 - 2 * t2 + t) + c * (3 * t2 - 2 * t3) + n * (t3 - t2)
		local way = (c - a).Unit
		local out = Vector3.new(way.Z, 0, -way.X)
		local high = top(foot.X - out.X * 14, foot.Z - out.Z * 14) + 3 + 7 * noise(along * 0.06, plan.Seed, 1.5)
		-- It is a sheet without a back, so at both ends it goes down into the ground.
		high = low + (high - low) * sqrt(math.clamp(math.min(along, whole - along) / 26, 0.0004, 1))
		local y = low + (high - low) * up
		local stands, crack = relief(foot.X, y, foot.Z, plan.Seed)
		-- Great ledges, broken along the wall, on which moss and trees find a hold.
		stands += beds(y * 0.42 + noise(along * 0.03, plan.Seed, 2.2) * 9, plan.Seed + 3) * 5
		return foot + out * (stands * plan.Relief - up * up * plan.Lean * (high - low)) + Vector3.yAxis * y, high, out, crack
	end
	local rows = 0
	for column = 0, 8 do
		local _, high = face(whole * column / 8, 0)
		rows = math.max(rows, math.ceil((high - low) / plan.Step))
	end
	local b = Shapes.New((columns + 1) * (rows + 5))
	for column = 0, columns do
		local along = whole * column / columns
		local before = Vector3.zero
		for row = 0, rows + 4 do
			local back = math.max(row - rows, 0)
			local place, _, out, crack = face(along, math.min(row / rows, 1))
			-- Over the edge it runs back under the land.
			place += -out * back * back * 1.6 - Vector3.yAxis * back * back * 1.3
			local index = Shapes.Point(b, place, out, along, place.Y)
			local ledge = 0
			if row > 0 and back == 0 then
				local set = (before - place):Dot(out)
				ledge = math.clamp(set / plan.Step - 0.5, 0, 1)
				if set > plan.Step * 0.9 and Shapes.Chance(plan.Seed, index, 71) < 0.35 then
					table.insert(perches, { At = place:Lerp(before, 0.5) - Vector3.yAxis * 0.4, Size = math.clamp(3 + set * 1.6, 3, 9) })
				end
			end
			before = place
			-- Moss and turf on the ledges and in drifts down the face, dark rock in the cracks, warm rock on what
			-- stands out.
			local drift = Land.Smooth(0.12, 0.42, noise(along * 0.045, place.Y * 0.03, 7.7) + 0.5 * noise(along * 0.17, place.Y * 0.09, 3.1))
			local green = if back > 0 then 1 else math.clamp(ledge * 1.3 + drift * 0.55, 0, 1)
			local dark = Land.Smooth(-0.35, -0.95, crack) * (1 - green)
			local turf = green * (0.35 + 0.4 * noise(along * 0.2, place.Y * 0.2, 1.1))
			Shapes.Row(b, 0, green - turf, dark, turf, 1)
			Shapes.Row(b, 1, place.X, place.Y, place.Z, 0)
		end
	end
	local across = rows + 5
	for column = 0, columns - 1 do
		for row = 0, rows + 3 do
			local a = column * across + row
			local c = a + across
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
		end
	end
	local shape = Shapes.Finish(b, `Valley{name}`, true)
	local paint = Skins.Make({ Skin = "CliffWarm", Metres = plan.Metres, Paint = { "Moss", "CliffGrey", "Turf", "CliffWarm" }, Patches = 0.9, Relief = 1.4 })
	Shapes.Part(name, shape, paint, origin, parent)
	return perches, function(along: number, y: number): Vector3
		local _, high = face(along, 0)
		return (face(along, math.clamp((y - low) / (high - low), 0, 1)))
	end
end

-- A cape far off: a back `high` metres over the sea between two places, seen from the set's middle. It is a
-- sheet that slopes to the eye, with the whole detail in its upper edge.
function Peaks.Cape(name: string, from: Vector2, to: Vector2, high: number, seed: number, origin: CFrame, parent: Instance)
	local COLUMNS, ROWS = 220, 7
	local b = Shapes.New((COLUMNS + 1) * (ROWS + 1))
	local way = to - from
	local out = Vector2.new(way.Y, -way.X).Unit
	if out:Dot(from + to) > 0 then
		out = -out
	end
	for column = 0, COLUMNS do
		local t = column / COLUMNS
		local ends = math.clamp(math.min(t, 1 - t) * 7, 0, 1)
		local crest = 0.55 + 0.5 * noise(t * 3.1, seed, 0.3) + 0.3 * noise(t * 9, seed, 4.4) + 0.12 * noise(t * 31, seed, 2.4) + 0.05 * noise(t * 90, seed, 7.4)
		crest = math.max(crest, 0.05) * ends ^ 0.7 * high
		for row = 0, ROWS do
			local up = row / ROWS
			local fold = 1 + 0.35 * noise(t * 22, up * 2, seed)
			local place = from + way * t + out * (1 - up) ^ 1.6 * high * 1.1 * fold
			Shapes.Point(b, Vector3.new(place.X, crest * up - 6, place.Y), Vector3.new(out.X, 0.6, out.Y).Unit, column, row)
			Shapes.Row(b, 0, 0.25 * up, 0, 0, 0)
		end
	end
	local flip = Vector3.new(way.X, 0, way.Y):Cross(Vector3.yAxis):Dot(Vector3.new(out.X, 0, out.Y)) < 0
	for column = 0, COLUMNS - 1 do
		for row = 0, ROWS - 1 do
			local a = column * (ROWS + 1) + row
			local c = a + ROWS + 1
			if flip then
				Shapes.Triangle(b, a, c, a + 1)
				Shapes.Triangle(b, a + 1, c, c + 1)
			else
				Shapes.Triangle(b, a, a + 1, c)
				Shapes.Triangle(b, a + 1, c + 1, c)
			end
		end
	end
	Shapes.Part(name, Shapes.Finish(b, `Valley{name}`, true), material("CliffGrey", 60, 0.6), origin, parent)
end

return Peaks
