--!strict
-- Hair as single locks: each is one narrow triangle that grows out of the skin and lies over those behind it, so a coat
-- has an edge and shadows of its own. They follow the trunk's own line, so they lie right on a steep neck too.
--
-- `Paint` gets the part "Root" for the foot of a lock and "Lock" for its tip, with the name of its part before them if it
-- has one: "PlumeRoot".

local Fur = {}

-- 0 up to `low`, 1 from `high` on, and smooth between. `low` may be the higher one.
function Fur.Soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- A colour as wind and sun leave it: patches some `size` metres wide, up to `strength` lighter or darker.
function Fur.Worn(colour: Color3, place: Vector3, size: number, strength: number): Color3
	local p = place / size
	local wide = math.noise(p.X + 5.3, p.Y * 1.2 + 2.9, p.Z * 0.7 + 8.1)
	local fine = math.noise(p.X * 2.9 + 1.7, p.Y * 2.5 + 6.1, p.Z * 1.9 + 3.3)
	local much = 1 + strength * math.clamp(wide * 1.5 + fine * 0.8, -1, 1)
	return Color3.new(colour.R * much, colour.G * much, colour.B * much)
end

export type Row = { number }

-- Where hair grows on the rows of a `Spine`: between two rows, counted from 1, and between two heights round it, from -1
-- under the belly to 1 on the back. `Many` is for each of the three levels.
export type Coat = {
	Many: { number },
	From: number,
	To: number,
	Low: number,
	High: number,
	Long: number,
	Wide: number,
	-- Metres that a tip stands off the skin, and metres added to the skin where legs stand out of the trunk.
	Lift: number,
	Out: number?,
	-- How much a lock falls to the ground, against 1 along the body to the rump.
	Fall: number,
	Seed: number,
	-- True for a curtain, which is seen from its inner side too.
	Both: boolean?,
	Part: string?,
	-- What else than the trunk it grows on, "Tail" for one, whose rows it then goes by. See `Body.Point`.
	On: string?,
}

-- One lock from `root` to `tip`, that looks along `out`.
function Fur.Lock(body: any, root: Vector3, tip: Vector3, out: Vector3, wide: number, both: boolean?, part: string?, on: string?)
	local name = part or ""
	local across = (tip - root):Cross(out)
	if across.Magnitude < 1e-6 then
		return
	end
	across = across.Unit * (wide / 2)
	-- The tip looks a little down, as its hairs do.
	local lower = (out - Vector3.yAxis * 0.25).Unit
	local a = body.Point(root - across, out, name .. "Root", nil, on)
	local b = body.Point(root + across, out, name .. "Root", nil, on)
	local c = body.Point(tip, lower, name .. "Lock", nil, on)
	local outside = (across * 2):Cross(tip - root + across):Dot(out) > 0
	if outside or both then
		body.Triangle(a, b, c)
	end
	if not outside or both then
		body.Triangle(a, c, b)
	end
end

-- Covers a part of the trunk with locks, evenly over its length and never in rows. Fewer ones far off are wider.
function Fur.Cover(body: any, rows: { Row }, coat: Coat)
	local many = coat.Many[body.Level]
	if many < 1 then
		return
	end
	-- Metres along the line to each row.
	local far = { 0 }
	for index = 2, #rows do
		far[index] = far[index - 1] + math.sqrt((rows[index][1] - rows[index - 1][1]) ^ 2 + (rows[index][2] - rows[index - 1][2]) ^ 2)
	end
	local function metres(t: number): number
		local index = math.clamp(math.floor(t), 1, #rows - 1)
		return far[index] + (far[index + 1] - far[index]) * (t - index)
	end
	local first, last = metres(coat.From), metres(coat.To)
	local grows = math.min(math.sqrt(coat.Many[1] / many), 2.6)
	local random = Random.new(coat.Seed)
	for index = 1, many do
		local along = first + (last - first) * ((index * 0.754877666 + 0.13) % 1)
		local high = coat.Low + (coat.High - coat.Low) * ((index * 0.569840296 + 0.41) % 1)
		local row = 1
		while row < #rows - 1 and far[row + 1] < along do
			row += 1
		end
		local a, b = rows[row], rows[row + 1]
		local t = math.clamp((along - far[row]) / (far[row + 1] - far[row]), 0, 1)
		local function mix(column: number): number
			return a[column] + (b[column] - a[column]) * t
		end
		local wide, tall = mix(3) + (coat.Out or 0), mix(if high > 0 then 4 else 5)
		-- To the rump, and away from the belly.
		local way = Vector3.new(0, b[2] - a[2], b[1] - a[1]).Unit
		local up = Vector3.new(0, way.Z, -way.Y)
		local side = if index % 2 == 0 then 1 else -1
		local angle = math.asin(math.clamp(high, -1, 1))
		local x, rise = math.cos(angle), math.sin(angle)
		local out = (Vector3.xAxis * (side * x / wide) + up * (rise / tall)).Unit
		local root = Vector3.new(0, mix(2), mix(1)) + Vector3.xAxis * (side * x * wide) + up * (rise * tall)
		local flow = way - Vector3.yAxis * coat.Fall + Vector3.new(random:NextNumber(-0.16, 0.16), random:NextNumber(-0.16, 0.16), 0)
		-- Along the skin, unless it hangs free below.
		flow -= out * flow:Dot(out) * (if high < -0.7 then 0.3 else 1)
		if flow.Magnitude < 1e-3 then
			continue
		end
		local long = coat.Long * random:NextNumber(0.7, 1.25) * (0.5 + grows * 0.5)
		local tip = root + flow.Unit * long + out * (coat.Lift * random:NextNumber(0.5, 1.5))
		Fur.Lock(body, root - out * (coat.Long * 0.05 + (coat.Out or 0)), tip, out, coat.Wide * grows * random:NextNumber(0.75, 1.25), coat.Both, coat.Part, coat.On)
	end
end

-- Hair that hangs from the trunk instead of lying along it, as of an ox: down over the skin, and straight down where that
-- turns in under it.
export type Hanging = {
	Many: { number },
	-- Between two places along the trunk, in metres, and two heights round it as above.
	From: number,
	To: number,
	Low: number,
	High: number,
	Long: number,
	Wide: number,
	-- Metres that a tip stands off the skin, and how much of a lock's way goes to the rump, against 1 down.
	Lift: number,
	Back: number,
	Seed: number?,
	-- No tip hangs lower than this height.
	Floor: number?,
	-- True for a fringe, which is seen from its inner side too.
	Both: boolean?,
}

-- Covers a part of the trunk with hanging locks, evenly and never in rows.
function Fur.Hang(body: any, rows: { Row }, coat: Hanging)
	local many = coat.Many[body.Level]
	if many < 1 then
		return
	end
	local grows = math.min(math.sqrt(coat.Many[1] / many), 2.6)
	local random = Random.new(coat.Seed or many + math.floor(coat.Long * 1000))
	local first = random:NextNumber()
	for index = 1, many do
		-- The first and the last locks stand at no common line.
		local z = coat.From + (coat.To - coat.From) * ((index * 0.754877666 + first) % 1) + random:NextNumber(-0.3, 0.3) * coat.Long
		local high = coat.Low + (coat.High - coat.Low) * ((index * 0.569840296 + first * 0.7) % 1)
		local side = if index % 2 == 0 then 1 else -1
		local row = 1
		while row < #rows - 1 and rows[row + 1][1] < z do
			row += 1
		end
		local a, b = rows[row], rows[row + 1]
		local t = math.clamp((z - a[1]) / (b[1] - a[1]), 0, 1)
		local function mix(column: number): number
			return a[column] + (b[column] - a[column]) * t
		end
		local wide, tall = mix(3), mix(if high > 0 then 4 else 5)
		local angle = math.asin(math.clamp(high, -1, 1))
		local x, rise = math.cos(angle), math.sin(angle)
		local out = Vector3.new(side * x / wide, rise / tall, 0).Unit
		local root = Vector3.new(side * x * wide, mix(2) + rise * tall, z) - out * coat.Wide * 0.12
		local along = Vector3.new(side * rise * wide, -x * tall, 0)
		along = if along.Magnitude > 1e-6 then along.Unit else Vector3.new(side, 0, 0)
		along = along:Lerp(-Vector3.yAxis, math.clamp(0.3 - high, 0, 1))
		along = (along + Vector3.new(0, 0, coat.Back + random:NextNumber(-0.2, 0.2))).Unit
		local tip = root + along * coat.Long * random:NextNumber(0.7, 1.25) * (0.5 + grows * 0.5) + out * coat.Lift * random:NextNumber(0.5, 1.5)
		if coat.Floor ~= nil then
			tip = Vector3.new(tip.X, math.max(tip.Y, coat.Floor + random:NextNumber(0, coat.Long * 0.3)), tip.Z)
		end
		Fur.Lock(body, root, tip, out, coat.Wide * grows * random:NextNumber(0.75, 1.25), coat.Both)
	end
end

-- Hair that stands up along the middle, as the mane of a wild horse: rows are those of `Body.Blade`,
-- {z, y of its foot, y of its edge, z of its edge}. `many` is for the three levels, `spread` how far to the side it leans.
function Fur.Crest(body: any, rows: { Row }, many: { number }, wide: number, spread: number)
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
		Fur.Lock(body, foot, tip, Vector3.new(side, 0.25, 0).Unit, wide * many[1] / count * random:NextNumber(0.8, 1.2), true, "Mane")
	end
end

-- A pair of flat dark spots on the skin, such as nostrils, for a few triangles: `at` on the right side, looking along `out`.
function Fur.Spots(body: any, at: Vector3, out: Vector3, radius: number, part: string)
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
			body.Triangle(rim[1], rim[index + 1], rim[index])
		end
	end
end

return Fur
