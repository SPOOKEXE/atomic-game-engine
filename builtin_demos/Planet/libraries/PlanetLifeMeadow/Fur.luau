--!strict
-- Long hair as single locks. Each is one narrow triangle that grows out of the skin and hangs over those below it, so
-- that a coat has an edge and shadows of its own. A smooth skin with hairs painted on it looks like clay.
--
-- `Paint` gets the part "Root" for the foot of a lock and "Lock" for its tip.

local Fur = {}

export type Row = { number }

-- Where hair grows on the rows of a `Spine`: between two places along it, and between two heights round it, from -1
-- under the belly to 1 on the back. `Many` is for each of the three levels.
export type Coat = {
	Many: { number },
	From: number,
	To: number,
	Low: number,
	High: number,
	Long: number,
	Wide: number,
	-- How far a tip stands off the skin, and how much of the lock's way goes to the rump.
	Lift: number,
	Back: number,
	Seed: number,
	-- True for a curtain, which is seen from its inner side too.
	Both: boolean?,
}

-- One lock from `root` to `tip`, that looks along `out`.
function Fur.Lock(body: any, root: Vector3, tip: Vector3, out: Vector3, wide: number, both: boolean?)
	local across = (tip - root):Cross(out)
	if across.Magnitude < 1e-6 then
		return
	end
	across = across.Unit * (wide / 2)
	-- The tip looks a little down, as its hairs do.
	local lower = (out - Vector3.yAxis * 0.35).Unit
	local a = body.Point(root - across, out, "Root")
	local b = body.Point(root + across, out, "Root")
	local c = body.Point(tip, lower, "Lock")
	local outside = (across * 2):Cross(tip - root + across):Dot(out) > 0
	if outside or both then
		body.Triangle(a, b, c)
	end
	if not outside or both then
		body.Triangle(a, c, b)
	end
end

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

-- Covers a part of the trunk with locks, evenly and never in rows. Fewer ones far off are wider.
function Fur.Cover(body: any, rows: { Row }, coat: Coat)
	local many = coat.Many[body.Level]
	if many < 1 then
		return
	end
	local grows = math.min(math.sqrt(coat.Many[1] / many), 2.6)
	local random = Random.new(coat.Seed)
	for index = 1, many do
		local z = coat.From + (coat.To - coat.From) * ((index * 0.754877666 + 0.13) % 1)
		local high = coat.Low + (coat.High - coat.Low) * ((index * 0.569840296 + 0.41) % 1)
		local side = if index % 2 == 0 then 1 else -1
		local y, wide, up, down = section(rows, z)
		local tall = if high > 0 then up else down
		local angle = math.asin(math.clamp(high, -1, 1))
		local x, rise = math.cos(angle), math.sin(angle)
		local out = Vector3.new(side * x / wide, rise / tall, 0).Unit
		local root = Vector3.new(side * x * wide, y + rise * tall, z) - out * 0.006
		-- Down over the skin, and straight down once the skin turns in under it.
		local along = Vector3.new(side * rise * wide, -x * tall, 0)
		along = if along.Magnitude > 1e-6 then along.Unit else Vector3.new(side, 0, 0)
		along = along:Lerp(-Vector3.yAxis, math.clamp(0.25 - high, 0, 1))
		along = (along + Vector3.new(0, 0, coat.Back + random:NextNumber(-0.22, 0.22))).Unit
		local long = coat.Long * random:NextNumber(0.7, 1.25) * (0.5 + grows * 0.5)
		local tip = root + along * long + out * (coat.Lift * random:NextNumber(0.6, 1.4) + 0.006)
		Fur.Lock(body, root, tip, out, coat.Wide * grows * random:NextNumber(0.75, 1.25), coat.Both)
	end
end

return Fur
