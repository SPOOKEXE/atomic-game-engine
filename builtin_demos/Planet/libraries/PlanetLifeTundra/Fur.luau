--!strict
-- What the coats of the tundra share: soft edges, fur that is nowhere of one tone, and long hair in locks that hang over
-- one another. Locks give a coat an edge of its own; a smooth skin with hairs painted on it looks like clay.

local Fur = {}

-- 0 up to `low`, 1 from `high` on, and smooth between. `low` may be the higher one.
function Fur.Soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- The colour as wind and sun leave it: patches some `size` metres wide, up to `strength` lighter or darker.
function Fur.Worn(colour: Color3, place: Vector3, size: number, strength: number): Color3
	local p = place / size
	local wide = math.noise(p.X + 5.3, p.Y * 1.2 + 2.9, p.Z * 0.7 + 8.1)
	local fine = math.noise(p.X * 2.9 + 1.7, p.Y * 2.5 + 6.1, p.Z * 1.9 + 3.3)
	local much = 1 + strength * math.clamp(wide * 1.5 + fine * 0.8, -1, 1)
	return Color3.new(colour.R * much, colour.G * much, colour.B * much)
end

export type Row = { number }

-- Where hair grows on the rows of a `Spine`: between two places along it, and between two heights round it, from -1
-- under the belly to 1 on the back.
export type Hair = {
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
	-- No tip hangs lower than this height.
	Floor: number?,
	-- True for a fringe, which is seen from its inner side too.
	Both: boolean?,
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

-- One lock, a narrow triangle that looks along `out`. `Paint` gets the parts "Root" and "Lock" for its two ends.
local function lock(body: any, root: Vector3, tip: Vector3, out: Vector3, wide: number, both: boolean?)
	local across = (tip - root):Cross(out)
	if across.Magnitude < 1e-6 then
		return
	end
	across = across.Unit * (wide / 2)
	local a = body.Point(root - across, (out - across.Unit * 0.3).Unit, "Root")
	local b = body.Point(root + across, (out + across.Unit * 0.3).Unit, "Root")
	local c = body.Point(tip, (out - Vector3.yAxis * 0.3).Unit, "Lock")
	local outside = (across * 2):Cross(tip - root + across):Dot(out) > 0
	if outside or both then
		body.Triangle(a, b, c)
	end
	if not outside or both then
		body.Triangle(a, c, b)
	end
end

-- Covers a part of the trunk with locks, evenly and never in rows.
function Fur.Cover(body: any, rows: { Row }, hair: Hair)
	local many = hair.Many[body.Level]
	if many < 1 then
		return
	end
	local grows = math.min(math.sqrt(hair.Many[1] / many), 2.8)
	local random = Random.new(many + math.floor(hair.Long * 1000))
	local seed = random:NextNumber()
	for index = 1, many do
		-- The first and the last locks stand at no common line.
		local z = hair.From + (hair.To - hair.From) * ((index * 0.754877666 + seed) % 1) + random:NextNumber(-0.3, 0.3) * hair.Long
		local high = hair.Low + (hair.High - hair.Low) * ((index * 0.569840296 + seed * 0.7) % 1)
		local side = if index % 2 == 0 then 1 else -1
		local y, wide, up, down = section(rows, z)
		local tall = if high > 0 then up else down
		local angle = math.asin(math.clamp(high, -1, 1))
		local x, rise = math.cos(angle), math.sin(angle)
		local out = Vector3.new(side * x / wide, rise / tall, 0).Unit
		local root = Vector3.new(side * x * wide, y + rise * tall, z) - out * hair.Wide * 0.12
		-- Down over the skin, and straight down once the skin turns in under it.
		local along = Vector3.new(side * rise * wide, -x * tall, 0)
		along = if along.Magnitude > 1e-6 then along.Unit else Vector3.new(side, 0, 0)
		along = along:Lerp(-Vector3.yAxis, math.clamp(0.3 - high, 0, 1))
		along = (along + Vector3.new(0, 0, hair.Back + random:NextNumber(-0.2, 0.2))).Unit
		local tip = root + along * hair.Long * random:NextNumber(0.7, 1.25) * (0.6 + grows * 0.4) + out * hair.Lift * random:NextNumber(0.5, 1.5)
		if hair.Floor ~= nil then
			tip = Vector3.new(tip.X, math.max(tip.Y, hair.Floor + random:NextNumber(0, hair.Long * 0.3)), tip.Z)
		end
		lock(body, root, tip, out, hair.Wide * grows * random:NextNumber(0.75, 1.25), hair.Both)
	end
end

return Fur
