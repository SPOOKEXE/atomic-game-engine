--!strict
-- What the coats of the steppe share: soft edges, fur that is nowhere of one tone, and hair in single locks, lying or
-- upright. Locks give a coat an edge of its own; a smooth skin with hairs painted on it looks like clay.

local Hair = {}

-- 0 up to `low`, 1 from `high` on, and smooth between. `low` may be the higher one.
function Hair.Soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- The colour as wind, dust and sun leave it: patches some `size` metres wide, up to `strength` lighter or darker.
function Hair.Worn(colour: Color3, place: Vector3, size: number, strength: number): Color3
	local p = place / size
	local wide = math.noise(p.X + 6.7, p.Y * 1.2 + 1.3, p.Z * 0.7 + 4.4)
	local fine = math.noise(p.X * 2.8 + 3.9, p.Y * 2.6 + 8.2, p.Z * 1.9 + 0.7)
	local much = 1 + strength * math.clamp(wide * 1.5 + fine * 0.8, -1, 1)
	return Color3.new(colour.R * much, colour.G * much, colour.B * much)
end

export type Row = { number }

-- Where hair lies on the rows of a `Spine`: between two places along it, and between two heights round it, from -1 under
-- the belly to 1 on the back.
export type Coat = {
	-- How many locks at each of the three levels. The fewer far off are wider.
	Many: { number },
	From: number,
	To: number,
	Low: number,
	High: number,
	Long: number,
	Wide: number,
	-- Metres that a tip stands off the skin, and how much of a lock's way goes to the rump.
	Lift: number,
	Back: number,
}

-- The section of a trunk at a place along it: height of its middle, half its width, up and down.
local function section(rows: { Row }, z: number): (number, number, number, number)
	local index = 1
	while index < #rows - 1 and rows[index + 1][1] < z do
		index += 1
	end
	local a, b = rows[index], rows[index + 1]
	local t = math.clamp((z - a[1]) / (b[1] - a[1]), 0, 1)
	return a[2] + (b[2] - a[2]) * t, a[3] + (b[3] - a[3]) * t, a[4] + (b[4] - a[4]) * t, a[5] + (b[5] - a[5]) * t
end

-- One lock, a narrow triangle that looks along `out`, seen from both sides with `both`. `Paint` gets `part` with "Root" or
-- "Lock" behind it for its two ends.
local function lock(body: any, root: Vector3, tip: Vector3, out: Vector3, wide: number, part: string, both: boolean)
	local across = (tip - root):Cross(out)
	if across.Magnitude < 1e-6 then
		return
	end
	across = across.Unit * (wide / 2)
	-- The light falls on a lock nearly as on the skin under it, or each would stand out like a shingle.
	local a = body.Point(root - across, (out - across.Unit * 0.2).Unit, part .. "Root")
	local b = body.Point(root + across, (out + across.Unit * 0.2).Unit, part .. "Root")
	local c = body.Point(tip, out, part .. "Lock")
	local outside = (across * 2):Cross(tip - root + across):Dot(out) > 0
	if outside or both then
		body.Triangle(a, b, c)
	end
	if not outside or both then
		body.Triangle(a, c, b)
	end
end

-- Covers a part of the trunk with locks, evenly and never in rows.
function Hair.Cover(body: any, rows: { Row }, coat: Coat)
	local many = coat.Many[body.Level]
	if many < 1 then
		return
	end
	local grows = math.min(math.sqrt(coat.Many[1] / many), 2.6)
	local random = Random.new(many + math.floor(coat.Long * 1000))
	for index = 1, many do
		local z = coat.From + (coat.To - coat.From) * ((index * 0.754877666 + 0.37) % 1)
		local high = coat.Low + (coat.High - coat.Low) * ((index * 0.569840296 + 0.21) % 1)
		local side = if index % 2 == 0 then 1 else -1
		local y, wide, up, down = section(rows, z)
		local tall = if high > 0 then up else down
		local angle = math.asin(math.clamp(high, -1, 1))
		local x, rise = math.cos(angle), math.sin(angle)
		local out = Vector3.new(side * x / wide, rise / tall, 0).Unit
		local root = Vector3.new(side * x * wide, y + rise * tall, z) - out * coat.Wide * 0.15
		-- Down over the skin, and straight down once the skin turns in under it.
		local along = Vector3.new(side * rise * wide, -x * tall, 0)
		along = if along.Magnitude > 1e-6 then along.Unit else Vector3.new(side, 0, 0)
		along = along:Lerp(-Vector3.yAxis, math.clamp(0.3 - high, 0, 1))
		along = (along + Vector3.new(0, 0, coat.Back + random:NextNumber(-0.2, 0.2))).Unit
		local tip = root + along * coat.Long * random:NextNumber(0.7, 1.25) * (0.6 + grows * 0.4) + out * coat.Lift * random:NextNumber(0.5, 1.5)
		lock(body, root, tip, out, coat.Wide * grows * random:NextNumber(0.75, 1.25), "", false)
	end
end

-- Hair that stands up along the middle, as the mane of a wild horse: rows are those of `Body.Blade`,
-- {z, y of its foot, y of its edge, z of its edge}. `many` is for the three levels, `spread` how far to the side it leans.
function Hair.Crest(body: any, rows: { Row }, many: { number }, wide: number, spread: number)
	local count = many[body.Level]
	local random = Random.new(count + 7)
	for index = 1, count do
		local t = 1 + (#rows - 1) * (index - 0.5) / count
		local row = math.min(math.floor(t), #rows - 1)
		local a, b, k = rows[row], rows[row + 1], t - row
		local function at(column: number): number
			return a[column] + (b[column] - a[column]) * k
		end
		local side = if index % 2 == 0 then 1 else -1
		local foot = Vector3.new(side * spread * 0.4, at(2) - 0.01, at(1))
		local tip = Vector3.new(side * spread * random:NextNumber(0.2, 1), at(3), at(4)) + Vector3.new(0, random:NextNumber(-0.012, 0.016), random:NextNumber(-0.015, 0.015))
		lock(body, foot, tip, Vector3.new(side, 0.25, 0).Unit, wide * many[1] / count * random:NextNumber(0.8, 1.2), "Mane", true)
	end
end

-- A pair of flat dark spots on the skin, such as nostrils, for a few triangles: `at` on the right side, looking along `out`.
function Hair.Spots(body: any, at: Vector3, out: Vector3, radius: number, part: string)
	for side = -1, 1, 2 do
		local turn = Vector3.new(side, 1, 1)
		local middle, way = at * turn, (out * turn).Unit
		local across = way:Cross(Vector3.yAxis).Unit
		local up = across:Cross(way)
		local rim: { number } = {}
		for index = 0, 5 do
			local angle = index * math.pi / 3
			rim[index + 1] = body.Point(middle + (across * math.cos(angle) + up * math.sin(angle)) * radius, way, part)
		end
		for index = 2, 5 do
			body.Triangle(rim[1], rim[index], rim[index + 1])
		end
	end
end

return Hair
