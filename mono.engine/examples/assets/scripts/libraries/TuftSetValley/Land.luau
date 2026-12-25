--!strict
-- The valley as numbers: how high the land is at any place, in the set's own space. The big mesh, the
-- trees, the mist and every foreground read the same function, so nothing floats and nothing is buried.
--
-- The sea is at 0. The way out to it is ahead (-Z) and to the left (-X); the land rises behind and to the
-- right. A trough runs through it with a lake at its near end, and the film looks at it from its rim.

local Land = {}

-- The lake: the middle of its surface, and how far it reaches along X and Z.
Land.LAKE = Vector3.new(97, 95, -248)
Land.LAKE_REACH = Vector2.new(48, 66)

-- Where the foregrounds of the shots stand, and the way each looks in degrees to the left of -Z. The land
-- comes up to them from behind within `Reach` metres, and falls away in front within `Ahead`. `Fall` is how
-- steeply it goes down on the left, in metres a metre.
export type Site = { X: number, Z: number, Y: number, Turn: number, Flat: number, Reach: number, Ahead: number, Fall: number }
Land.Perch = { X = 0, Z = 0, Y = 200, Turn = 0, Flat = 7, Reach = 50, Ahead = 16, Fall = 0.25 } :: Site
Land.Edge = { X = 118, Z = -10, Y = 193, Turn = 9, Flat = 9, Reach = 60, Ahead = 18, Fall = 0 } :: Site
Land.Ridge = { X = 420, Z = 60, Y = 262, Turn = 24, Flat = 26, Reach = 110, Ahead = 90, Fall = 0.95 } :: Site
local SITES: { Site } = { Land.Perch, Land.Edge, Land.Ridge }

local function smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end
Land.Smooth = smooth

-- Metres from the shore of the sea, inland above 0.
function Land.Inland(x: number, z: number): number
	return 950 + x * 0.5 + z * 0.87 + 90 * math.noise(x * 0.0031, 4.2, z * 0.0031) + 30 * math.noise(x * 0.011, 9.7, z * 0.011)
end

-- The middle of the trough at a Z.
local function axis(z: number): number
	return 70 + math.min(z + 300, 0) * 0.27
end

-- How far a place is from the lake's shore: 1 on it, 0 in the middle.
function Land.Across(x: number, z: number): number
	local dx, dz = (x - Land.LAKE.X) / Land.LAKE_REACH.X, (z - Land.LAKE.Z) / Land.LAKE_REACH.Y
	local round = math.sqrt(dx * dx + dz * dz)
	return round * (1 + 0.16 * math.noise(dx / (round + 0.2) * 1.7, 2.6, dz / (round + 0.2) * 1.7))
end

-- The place on the shore in a direction, `out` times as far from the middle as the water's edge.
function Land.Shore(angle: number, out: number): (number, number)
	local dx, dz = math.cos(angle), math.sin(angle)
	local reach = 1
	for _ = 1, 4 do
		local x, z = Land.LAKE.X + dx * reach * Land.LAKE_REACH.X, Land.LAKE.Z + dz * reach * Land.LAKE_REACH.Y
		reach *= out / Land.Across(x, z)
	end
	return Land.LAKE.X + dx * reach * Land.LAKE_REACH.X, Land.LAKE.Z + dz * reach * Land.LAKE_REACH.Y
end

function Land.Height(x: number, z: number): number
	local inland = Land.Inland(x, z)
	if inland < -60 then
		return -30
	end
	local rise = smooth(-20, 900, inland)
	-- Long backs with sharp tops, broken again at a third and at a tenth of the size.
	local back = 1 - math.abs(math.noise(x * 0.0042 + 3.1, 1.7, z * 0.0042)) * 2.4
	local spur = 1 - math.abs(math.noise(x * 0.0135, 6.3, z * 0.0135)) * 2.2
	local rough = math.noise(x * 0.045, 2.2, z * 0.045)
	local high: number = -16 + 60 * smooth(-20, 150, inland) + 150 * rise + (back - 0.35) * 46 * (0.35 + rise * 0.65) + (spur - 0.4) * 15 + rough * 7
	-- On the left it sinks sooner, so that the sea is seen from the rim.
	high -= 70 * smooth(-60, -260, x) * smooth(0, 200, inland)
	high += 75 * smooth(170, 430, x) * smooth(-420, -80, z)
	-- One wooded back between the two crags, seen from the rim against the far haze.
	local bx, bz = (x - 30) / 90, (z + 740) / 55
	high += 62 * math.exp(-bx * bx - bz * bz)

	local floor = 94 * smooth(-10, 620, inland) + rough * 5 + spur * 3
	local wide = 62 + 26 * smooth(-420, -800, z) + 12 * math.noise(x * 0.012, 8.8, z * 0.012)
	local dx = x - axis(z)
	local span = if dx > 0 and z > -420 then 70 else 165
	-- The near end is broad and steep: the rim the film looks from, whose backs stay under the eye.
	local near = smooth(-190, -110, z)
	high += (178 - 52 * smooth(-15, -130, x) + (back - 0.35) * 16 + (spur - 0.4) * 8 - high) * near * smooth(330, 190, x)
	dx = math.max(math.abs(dx) - wide - 24 * near, 0)
	local dz = math.max(z + 92, 0)
	local wall = smooth(0, span + (72 - span) * near, math.sqrt(dx * dx + dz * dz))
	local y = floor + (high - floor) * wall

	-- The lake's bowl, and a shore that comes down to it.
	local across = Land.Across(x, z)
	if across < 1.5 then
		-- Shallow on the left, where the bed shines through green, and deep under the cliff.
		local deep = 5 + 8 * smooth(-0.55, 0.3, (x - Land.LAKE.X) / Land.LAKE_REACH.X + 0.5 * rough)
		local bowl = Land.LAKE.Y + (if across < 1 then -deep * (1 - across * across) ^ 1.6 else (across - 1) * 26)
		local part = smooth(1.5, 1.04, across)
		y += (math.min(y, bowl + rough * 1.2) - y) * part
	end
	-- Round it the land stays over the water, which is one flat ellipse and would show in every hollow.
	if across >= 1 and across < 2.4 then
		y = math.max(y, Land.LAKE.Y + math.min((across - 1) * 9, 2.4 + rough) - 9 * smooth(1.7, 2.4, across))
	end
	for _, site in SITES do
		local sx, sz = x - site.X, z - site.Z
		local from = math.sqrt(sx * sx + sz * sz)
		if from < site.Reach then
			local turn = math.rad(site.Turn)
			local ahead = smooth(-0.1, 0.45, (-sx * math.sin(turn) - sz * math.cos(turn)) / math.max(from, 0.1))
			local reach = site.Reach + (site.Ahead - site.Reach) * ahead
			local left = -(sx * math.cos(turn) - sz * math.sin(turn))
			y += (site.Y - site.Fall * math.max(left - 5, 0) - y) * smooth(reach, site.Flat, from + rough * 3)
		end
	end
	return y
end

return Land
