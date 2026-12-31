--!native
--!strict
--!optimize 2
-- What the water is like at a place, and how well it suits each kind of life there: from depth, warmth, rock and salt, and
-- patches that belong to the planet's `Seed`.

local Grid = require(script.Parent.Grid)

local Where = {}

-- A square of a sea, lake or river bed.
export type Floor = {
	Key: number,
	-- The middle of the square at the level of its water, and three ways of length one.
	Middle: Vector3,
	Up: Vector3,
	North: Vector3,
	East: Vector3,
	-- The way from the planet's middle, as three numbers of full size.
	WayX: number,
	WayY: number,
	WayZ: number,
	Radius: number,
	-- Metres to each side.
	HalfNorth: number,
	HalfEast: number,
	-- Metres of water at `Side` times `Side` places, row by row from south to north. Below zero on land.
	Side: number,
	Depths: { number },
	Deepest: number,
	Shallowest: number,
	-- Metres of the water over the planet's zero height, and whether it is a sea.
	Level: number,
	Salt: boolean,
	-- Metres a second.
	Flow: number,
	-- Degrees at the surface, how hard the rock is and how wet the land, both 0 to 1.
	Warm: number,
	Rock: number,
	Wet: number,
}

local Hash = Grid.Hash

-- 0 at `low` and 1 at `high`, either of which may be the larger, with soft ends.
local function Smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end
Where.Smooth = Smooth

-- The cube of each `salt` that was asked last, and the chances at its corners: neighbours ask for the same one.
local cubes: { { number } } = {}

-- 0 to 1 and even on the whole, with hills as wide as `metres`. It has no seam round the ball.
local function Noise(x: number, y: number, z: number, metres: number, salt: number): number
	x, y, z = x / metres + 40000, y / metres + 40000, z / metres + 40000
	local cx, cy, cz = math.floor(x), math.floor(y), math.floor(z)
	local fx, fy, fz = x - cx, y - cy, z - cz
	fx, fy, fz = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy), fz * fz * (3 - 2 * fz)
	local cube = cubes[salt]
	if cube == nil or cube[9] ~= cx or cube[10] ~= cy or cube[11] ~= cz or cube[12] ~= Grid.Sown() then
		local deep = cz + salt * 65537
		cube = {
			Hash(cx, cy, deep), Hash(cx + 1, cy, deep), Hash(cx, cy + 1, deep), Hash(cx + 1, cy + 1, deep),
			Hash(cx, cy, deep + 1), Hash(cx + 1, cy, deep + 1), Hash(cx, cy + 1, deep + 1), Hash(cx + 1, cy + 1, deep + 1),
			cx, cy, cz, Grid.Sown(),
		}
		cubes[salt] = cube
	end
	local a, b, c, d, e, f, g, h = cube[1], cube[2], cube[3], cube[4], cube[5], cube[6], cube[7], cube[8]
	local low = (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy
	local high = (e + (f - e) * fx) + ((g + (h - g) * fx) - (e + (f - e) * fx)) * fy
	return low + (high - low) * fz
end

-- The noise at a place of a floor, `east` and `north` metres from its middle.
function Where.Patch(floor: Floor, east: number, north: number, metres: number, salt: number): number
	local e, n, r = floor.East, floor.North, floor.Radius
	return Noise(
		floor.WayX * r + e.X * east + n.X * north,
		floor.WayY * r + e.Y * east + n.Y * north,
		floor.WayZ * r + e.Z * east + n.Z * north,
		metres,
		salt
	)
end

-- Eight places round the middle of a cell, as shares of its half.
local Look8 = { -0.85, -0.85, 0.85, 0.85, -0.85, 0.85, 0.85, -0.85, 0, 0.7, 0.7, 0, 0, -0.7, -0.7, 0 }

-- `Rest` is told of each few questions to the ground, and gives true if it waited for another frame.
export type Asker = { Ground: Terrain, Planet: TerrainPlanet, Radius: number, Rest: ((questions: number) -> boolean)? }

-- The floor of a cell, or nil where no water stands on it, and then true if the planet cannot tell yet. `side` is how many
-- depths it has each way.
function Where.At(asker: Asker, cell: Grid.Cell, side: number): (Floor?, boolean)
	local ground, planet = asker.Ground, asker.Planet
	local latitude, longitude = math.rad(cell.Latitude), math.rad(cell.Longitude)
	local sea = (planet.SeaLevel or 0) :: number
	local middle = planet:PointAt(cell.Latitude, cell.Longitude, sea)
	local up = workspace:GetUpAt(middle)
	local pole = Vector3.yAxis - up * up.Y
	local north = if pole.Magnitude > 1e-4 then pole.Unit else Vector3.xAxis
	local east = north:Cross(up)
	local climate = planet:GetClimateAt(middle)
	if climate == nil then
		return nil, true
	end
	-- Asked from high up, for under its bed a mountain lake is no water.
	local above = middle + up * 9000
	local found = workspace:GetWaterAt(above)
	-- A shore's cell may have water at its side alone.
	for index = 0, 7 do
		if found ~= nil then
			break
		end
		local x, z = Look8[index * 2 + 1], Look8[index * 2 + 2]
		found = workspace:GetWaterAt(above + east * (cell.East * x) + north * (cell.North * z))
	end
	if found == nil then
		return nil, false
	end
	local water = found :: WaterSample
	local level: number = water.RestHeight
	if math.abs(level - sea) > 0.01 then
		middle += up * (level - sea)
	end
	local depths = table.create(side * side, 0)
	local deepest: number, shallowest: number = -math.huge, math.huge
	for row = 0, side - 1 do
		if asker.Rest ~= nil and asker.Rest(side * 2) then
			-- The world may have another zero by now.
			middle = planet:PointAt(cell.Latitude, cell.Longitude, level)
		end
		for column = 0, side - 1 do
			local at = middle + east * cell.East * (column / (side - 1) * 2 - 1) + north * cell.North * (row / (side - 1) * 2 - 1)
			local first: number = ground:GetDistance(at) or 0
			-- Counted along the slope at first, so once more from there.
			local depth = first + (ground:GetDistance(at - up * first) or 0)
			depths[row * side + column + 1] = depth
			deepest, shallowest = math.max(deepest, depth), math.min(shallowest, depth)
		end
	end
	if deepest < -0.6 then
		return nil, false
	end
	return {
		Key = cell.Key,
		Middle = middle,
		Up = up,
		North = north,
		East = east,
		WayX = math.cos(latitude) * math.sin(longitude),
		WayY = math.sin(latitude),
		WayZ = math.cos(latitude) * math.cos(longitude),
		Radius = asker.Radius,
		HalfNorth = cell.North,
		HalfEast = cell.East,
		Side = side,
		Depths = depths,
		Deepest = deepest :: number,
		Shallowest = shallowest :: number,
		Level = level,
		Salt = math.abs(level - sea) < 0.3,
		Flow = water.Velocity.Magnitude,
		Warm = climate.Temperature,
		Rock = climate.Rock,
		Wet = climate.Moisture,
	}, false
end

-- Metres of water at a place, and how far the bed rises for each metre to the east and to the north.
function Where.Depth(floor: Floor, east: number, north: number): (number, number, number)
	local side, depths = floor.Side, floor.Depths
	local x = math.clamp((east / floor.HalfEast * 0.5 + 0.5) * (side - 1), 0, side - 1.0001)
	local y = math.clamp((north / floor.HalfNorth * 0.5 + 0.5) * (side - 1), 0, side - 1.0001)
	local column, row = math.floor(x), math.floor(y)
	local fx, fy = x - column, y - row
	local at = row * side + column + 1
	local a, b, c, d = depths[at], depths[at + 1], depths[at + side], depths[at + side + 1]
	local low, high = a + (b - a) * fx, c + (d - c) * fx
	return low + (high - low) * fy,
		-((b - a) + (d - c - b + a) * fy) * (side - 1) * 0.5 / floor.HalfEast,
		(low - high) * (side - 1) * 0.5 / floor.HalfNorth
end

-- --- who likes it ------------------------------------------------------------

-- Each gives 0 to 1. `depth` is in metres. `least` is what the caller has use for: where it can not be more than that, the answer
-- may be 0 at once, without the noise that takes all the time.

-- Coral, in warm clear water that the sun gets down to.
function Where.Reef(f: Floor, east: number, north: number, depth: number, least: number?): number
	if not f.Salt or f.Warm < 17 or depth < 1 or depth > 42 then
		return 0
	end
	local most = Smooth(17, 22, f.Warm) * Smooth(1, 3, depth) * Smooth(42, 24, depth)
	if most <= (least or 0) then
		return 0
	end
	local wide = Where.Patch(f, east, north, 620, 1) * 0.6 + Where.Patch(f, east, north, 150, 2) * 0.4
	return most * Smooth(0.36, 0.54, wide + 0.25 * (f.Rock - 0.45))
end

-- Kelp, which wants rock to hold on to and cold water.
function Where.Kelp(f: Floor, east: number, north: number, depth: number, least: number?): number
	if not f.Salt or f.Warm > 18 or f.Warm < -3 or depth < 4 or depth > 34 then
		return 0
	end
	local most = Smooth(18, 14.5, f.Warm) * Smooth(-3, 2, f.Warm) * Smooth(4, 7, depth) * Smooth(34, 22, depth)
	if most <= (least or 0) then
		return 0
	end
	local wide = Where.Patch(f, east, north, 420, 3) * 0.55 + Where.Patch(f, east, north, 70, 4) * 0.45
	return most * Smooth(0.38, 0.58, wide + 0.5 * (f.Rock - 0.5))
end

-- Meadows on sand, `steep` being how far the bed rises for a metre.
function Where.Grass(f: Floor, east: number, north: number, depth: number, steep: number, least: number?): number
	if not f.Salt or f.Warm < 8 or depth < 0.7 or depth > 15 then
		return 0
	end
	local most = Smooth(8, 13, f.Warm) * Smooth(0.7, 1.6, depth) * Smooth(15, 8, depth) * Smooth(0.35, 0.12, steep)
	if most <= (least or 0) then
		return 0
	end
	local wide = Where.Patch(f, east, north, 260, 5) * 0.55 + Where.Patch(f, east, north, 34, 6) * 0.45
	return most * Smooth(0.44, 0.56, wide + 0.3 * (0.45 - f.Rock))
end

-- What clings to stones about the line of the water, and a little under it.
function Where.Tide(f: Floor, depth: number): number
	if not f.Salt then
		return 0
	end
	return Smooth(-0.9, 0.1, depth) * Smooth(6, 2, depth) * Smooth(0.3, 0.55, f.Rock)
end

-- Plants of fresh water that root under it, and leaves that lie on it.
function Where.Pond(f: Floor, east: number, north: number, depth: number): (number, number)
	if f.Salt or f.Warm < 2 then
		return 0, 0
	end
	local calm = Smooth(0.9, 0.35, f.Flow)
	local patch = Where.Patch(f, east, north, 46, 7)
	return Smooth(2, 8, f.Warm) * calm * Smooth(0.3, 0.9, depth) * Smooth(7, 3.5, depth) * Smooth(0.28, 0.46, patch),
		Smooth(6, 12, f.Warm) * Smooth(0.35, 0.12, f.Flow) * Smooth(0.25, 0.6, depth) * Smooth(3.4, 2, depth) * Smooth(0.46, 0.6, Where.Patch(f, east, north, 30, 8))
end

-- Sponges and worms where no light comes.
function Where.Deep(f: Floor, east: number, north: number, depth: number): number
	if not f.Salt or depth < 45 then
		return 0
	end
	return Smooth(45, 90, depth) * Smooth(0.5, 0.68, Where.Patch(f, east, north, 55, 9) + 0.2 * (f.Rock - 0.5))
end

return Where
