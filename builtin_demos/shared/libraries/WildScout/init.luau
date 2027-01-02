--!strict
--!native
-- Looks a land over and finds places in it, so that a demo has a hilltop, a creek and a beach to show on every seed.
--
--   local land = WildScout.Survey({ Radius = 2600, Step = 50, Layer = wood })
--   local top = land.Best(function(place) return if place.Wood < 0.4 then place.Height else nil end)
--
-- Heights are over the sea at zero, places are in metres from the world's zero. A survey of 100 by 100 places takes a
-- tenth of a second or so.
local VegetationService = game:GetService("VegetationService")
local WorldStreamingService = game:GetService("WorldStreamingService")

local WildScout = {}

export type Place = {
	X: number,
	Z: number,
	-- Of the ground, below zero under the sea.
	Height: number,
	-- Metres up for each metre along, and the way down.
	Slope: number,
	Down: Vector3,
	-- How good the soil is, 0 to 1. `Wildwood` has trees from about 0.5 on and open grass below 0.42.
	Wood: number,
	-- Metres of fresh water over the ground, and metres the ground lies over the nearest river, or over the water line
	-- of the layer where no river is near.
	Water: number,
	River: number,
	-- Steps of the survey to the nearest sea, up to 12.
	Inland: number,
}
export type Land = {
	Places: { Place },
	Step: number,
	-- The place nearest to a point, or nil outside.
	At: (x: number, z: number) -> Place?,
	-- The place `score` likes best. Nil from it leaves a place out.
	Best: (score: (place: Place) -> number?) -> Place?,
	-- The height of the ground at any point.
	Height: (x: number, z: number) -> number,
	-- Metres from the edge of the nearest river or pond, below zero in it and 6 for further off.
	Shore: (x: number, z: number) -> number,
}
export type Options = {
	Radius: number,
	Step: number?,
	Centre: Vector3?,
	Layer: Instance?,
}

-- The world's zero in the numbers of now: it moves after whoever looks.
local zero = Vector3.zero
WorldStreamingService.OriginMoved:Connect(function(moved: Vector3)
	zero += moved
end)

function WildScout.Zero(): Vector3
	return zero
end

local function heightAt(x: number, z: number): number
	local found = workspace.Terrain:FindGround(zero + Vector3.new(x, 3000, z), Vector3.new(0, -6000, 0))
	return if found ~= nil then found.Y - zero.Y else -200
end

function WildScout.Survey(options: Options): Land
	local step, centre = options.Step or 50, options.Centre or Vector3.zero
	local half = math.ceil(options.Radius / step)
	local side = 2 * half + 1
	local places = table.create(side * side) :: { Place }
	for row = -half, half do
		for column = -half, half do
			local x, z = centre.X + column * step, centre.Z + row * step
			table.insert(places, { X = x, Z = z, Height = heightAt(x, z), Slope = 0, Down = Vector3.zero, Wood = 0, Water = 0, River = 1000, Inland = 12 })
		end
	end
	local function near(row: number, column: number): Place
		return places[math.clamp(row, 0, side - 1) * side + math.clamp(column, 0, side - 1) + 1]
	end
	for row = 0, side - 1 do
		for column = 0, side - 1 do
			local place = near(row, column)
			if place.Height <= 0 then
				place.Inland = 0
				continue
			end
			local east = near(row, column + 1).Height - near(row, column - 1).Height
			local south = near(row + 1, column).Height - near(row - 1, column).Height
			local rise = Vector3.new(east, 0, south) / (2 * step)
			place.Slope = rise.Magnitude
			place.Down = if rise.Magnitude > 1e-4 then -rise.Unit else Vector3.new(0, 0, 1)
			local here = zero + Vector3.new(place.X, place.Height, place.Z)
			if options.Layer ~= nil then
				local climate = VegetationService:SampleClimate(options.Layer, here)
				place.Wood, place.River = climate.Fertility, climate.WaterDistance
			end
			-- The sea lies under all land, so only water over the ground counts.
			local water = workspace:GetWaterAt(here + Vector3.new(0, 2, 0))
			if water ~= nil then
				place.Water = math.max(water.Height - here.Y, 0)
			end
		end
	end
	-- Twice over the grid, there and back, is enough for how far the sea is.
	for turn = 1, 2 do
		for index = 0, side * side - 1 do
			local at = if turn == 1 then index else side * side - 1 - index
			local row, column = at // side, at % side
			local place, back = places[at + 1], if turn == 1 then -1 else 1
			place.Inland = math.min(place.Inland, near(row + back, column).Inland + 1, near(row, column + back).Inland + 1)
		end
	end
	return {
		Places = places,
		Step = step,
		Shore = function(x: number, z: number): number
			return buffer.readf32(workspace.Terrain:ReadWater(zero + Vector3.new(x, 0, z), 1, 1, 1), 0)
		end,
		At = function(x: number, z: number): Place?
			local column, row = math.round((x - centre.X) / step) + half, math.round((z - centre.Z) / step) + half
			return if column < 0 or row < 0 or column >= side or row >= side then nil else places[row * side + column + 1]
		end,
		Best = function(score: (place: Place) -> number?): Place?
			local best, most = nil :: Place?, -math.huge
			for _, place in places do
				local value = if place.Height > 0 then score(place) else nil
				if value ~= nil and value > most then
					best, most = place, value
				end
			end
			return best
		end,
		Height = heightAt,
	}
end

-- The way from a place with the widest look over land, as an angle a camera can take: lower ground near by and
-- land for a long way behind it.
function WildScout.Outlook(land: Land, from: Place, eye: number, far: number): Vector3
	local best, most = Vector3.new(0, 0, -1), -math.huge
	for turn = 0, 23 do
		local angle = turn / 24 * 2 * math.pi
		local way = Vector3.new(math.sin(angle), 0, -math.cos(angle))
		local score, highest = 0, -math.huge
		for out = 1, 14 do
			local metres = far * out / 14
			local place = land.At(from.X + way.X * metres, from.Z + way.Z * metres)
			if place == nil then
				break
			end
			-- Seen when nothing before it stands higher against the sky.
			local rise = (math.max(place.Height, 0) - from.Height - eye) / metres
			if rise > highest then
				score += if place.Height > 0 then 1 + math.min(place.Height / 200, 1) else 0.1
				highest = rise
			end
		end
		if score > most then
			best, most = way, score
		end
	end
	return best
end

-- A place to look from and what is looked at, as `DemoViews` wants them: `Eye.Y` is over the ground, `Aim.Y` over the sea.
export type View = { Name: string, Eye: Vector3, Aim: Vector3 }

function WildScout.View(land: Land, name: string, place: Place, up: number, way: Vector3, tilt: number): View
	local eye = math.max(land.Height(place.X, place.Z), 0) + up
	local ahead = way.Unit * 100
	return {
		Name = name,
		Eye = Vector3.new(place.X, up, place.Z),
		Aim = Vector3.new(place.X + ahead.X, eye + math.tan(math.rad(tilt)) * 100, place.Z + ahead.Z),
	}
end

-- The same from the spot within some steps where no trunk stands before the eye and no twig hangs in it.
function WildScout.Clear(land: Land, view: View): View
	local up, height = view.Eye.Y, land.Height(view.Eye.X, view.Eye.Z)
	local plants = VegetationService:GetPlantsNear(zero + Vector3.new(view.Eye.X, height, view.Eye.Z), 32, nil, { Ground = false })
	local ahead = ((view.Aim - view.Eye) * Vector3.new(1, 0, 1)).Unit
	local bare: { [string]: number } = {}
	-- The share of a species' height that has no boughs.
	local function bareOf(species: string): number
		local known = bare[species]
		if known == nil then
			local stem = VegetationService:GetRecipe(species).Stem
			known = if stem ~= nil and stem.BareStem ~= nil then stem.BareStem else 0
			bare[species] = known
		end
		return known
	end
	local best, least = Vector3.zero, math.huge
	for x = -16, 16, 2 do
		for z = -16, 16, 2 do
			local off = Vector3.new(x, 0, z)
			local bad = off.Magnitude / 80
			for _, plant in plants do
				if plant.Height > up * 0.7 then
					local to = (plant.Position - zero - view.Eye - off) * Vector3.new(1, 0, 1)
					-- A tree whose boughs begin well over one's head is only a trunk here, for boughs hang. Any
					-- other is as wide as its boughs, and a twig needs a metre before it is sharp.
					local wide = if plant.Height * bareOf(plant.Species) < up + 3.5 then math.min(0.42 * plant.Height + 1.2, 5.5) else 1.4
					local along = math.clamp(to:Dot(ahead), 0, 9)
					bad += math.max(wide + 0.13 * along - (to - ahead * along).Magnitude, 0) / (1 + 0.2 * along)
				end
			end
			if bad < least then
				best, least = off, bad
			end
		end
	end
	local risen = land.Height(view.Eye.X + best.X, view.Eye.Z + best.Z) - height
	return { Name = view.Name, Eye = Vector3.new(view.Eye.X + best.X, up, view.Eye.Z + best.Z), Aim = view.Aim + best + Vector3.new(0, risen, 0) }
end

-- The way to the nearest sea and the metres to it, or nil when there is none within `most`.
function WildScout.ToSea(land: Land, x: number, z: number, most: number): (Vector3?, number)
	local seaward, soonest = nil :: Vector3?, most
	for turn = 0, 23 do
		local angle = turn / 24 * 2 * math.pi
		local way = Vector3.new(math.sin(angle), 0, -math.cos(angle))
		for metres = 5, soonest, 5 do
			if land.Height(x + way.X * metres, z + way.Z * metres) < 0.7 then
				if metres < soonest then
					seaward, soonest = way, metres
				end
				break
			end
		end
	end
	return seaward, soonest
end

-- Eight views that every wooded land by the sea has, by name: "Hills", "Over the wood", "Meadow", "Beech hall",
-- "Forest floor", "Wooded slope", "Creek" and "Shore".
function WildScout.Nature(land: Land): { [string]: View }
	-- What a place is worth, or the middle of the land where no place will do.
	local function find(score: (place: Place) -> number?): Place
		return land.Best(score) or land.At(0, 0) or land.Places[1]
	end
	local function woodAt(x: number, z: number): number
		local place = land.At(x, z)
		return if place ~= nil and place.Height > 0 then place.Wood else 0
	end
	local top = find(function(place)
		return if place.Wood < 0.43 then place.Height - 40 * math.max(place.Slope - 0.3, 0) else nil
	end)
	local farTop = WildScout.Outlook(land, top, 40, 2600)
	-- A slope half way up, over a valley full of trees.
	local over = find(function(place)
		if place.Inland < 6 or place.Height < 40 or place.Height > 120 then
			return nil
		end
		local below = place.Down * 320
		return woodAt(place.X + below.X, place.Z + below.Z) + woodAt(place.X + below.X * 2, place.Z + below.Z * 2) + place.Slope
	end)
	-- Open ground with trees on one side and more meadow on the other.
	local meadow = find(function(place)
		if place.Wood > 0.42 or place.Slope > 0.2 or place.Inland < 5 then
			return nil
		end
		local most = 0
		for turn = 0, 7 do
			local angle = turn / 8 * 2 * math.pi
			most = math.max(most, woodAt(place.X + math.sin(angle) * 90, place.Z - math.cos(angle) * 90))
		end
		return most - place.Slope - 0.3 * math.abs(place.Wood - 0.36)
	end)
	local deep = find(function(place)
		return if place.Inland > 5 and place.Slope < 0.22 and place.River > 5 then place.Wood - 0.3 * place.Slope else nil
	end)
	local steep = find(function(place)
		return if place.Inland > 5 and place.Slope > 0.3 and place.Slope < 0.55 and place.River > 6 then place.Wood else nil
	end)
	-- Deeper water is a pond, and an eye on its bank may be under it.
	local creek = find(function(place)
		return if place.Water > 0.05 and place.Water < 0.75 and place.Inland > 3 then place.Water + 0.6 * place.Slope + 0.5 * place.Wood else nil
	end)
	local shore = find(function(place)
		return if place.Inland <= 2 and place.Height > 0.8 and place.Height < 6 and place.Wood < 0.46 then 0.5 * woodAt(place.X * 0.93, place.Z * 0.93) - place.Slope - 0.2 * place.Inland + math.min(place.River, 20) * 0.01 else nil
	end)

	-- Along the edge of the meadow, trees on one side.
	local function edgeWay(place: Place): Vector3
		local best, most = Vector3.new(1, 0, 0), -math.huge
		for turn = 0, 15 do
			local angle = turn / 16 * 2 * math.pi
			local way = Vector3.new(math.sin(angle), 0, -math.cos(angle))
			local side = Vector3.new(-way.Z, 0, way.X)
			local score = math.abs(woodAt(place.X + way.X * 120 + side.X * 70, place.Z + way.Z * 120 + side.Z * 70) - woodAt(place.X + way.X * 120 - side.X * 70, place.Z + way.Z * 120 - side.Z * 70))
			if score > most then
				best, most = way, score
			end
		end
		return best
	end

	-- The creek from its bank: the bed is the lowest ground round it, and it is looked at up its way.
	local up = -creek.Down
	local bank = Vector3.new(creek.X, 0, creek.Z) - up * 7 + Vector3.new(-up.Z, 0, up.X) * 2.2
	local bed = Vector3.new(creek.X, 0, creek.Z) + up * 6

	-- Out over the sand until the feet are nearly wet.
	local seaward, metres = WildScout.ToSea(land, shore.X, shore.Z, 150)
	local toSea = seaward or Vector3.new(0, 0, 1)
	local sand = table.clone(shore)
	if seaward ~= nil then
		sand.X, sand.Z = shore.X + seaward.X * metres, shore.Z + seaward.Z * metres
	end

	-- Along the beach, to the side where it goes on longest with the sea on one hand and land on the other.
	local function beachWay(from: Place, out: Vector3): Vector3
		local best, most = Vector3.new(-out.Z, 0, out.X), -math.huge
		for _, hand in { -1, 1 } do
			for turn = -30, 60, 10 do
				local way = CFrame.Angles(0, math.rad(hand * (90 - turn)), 0):VectorToWorldSpace(out)
				local side = Vector3.new(-way.Z, 0, way.X)
				side *= if side:Dot(out) > 0 then 1 else -1
				local score = -math.abs(turn) / 60
				for _, metres in { 15, 30, 60, 100, 160, 240 } do
					local along = Vector3.new(from.X, 0, from.Z) + way * metres
					local off = 0.3 * metres
					score += if land.Height(along.X + side.X * off, along.Z + side.Z * off) < 0 then 1 else 0
					score += if land.Height(along.X - side.X * off, along.Z - side.Z * off) > 0.5 then 1 else 0
				end
				if score > most then
					best, most = way, score
				end
			end
		end
		return best
	end

	local views: { [string]: View } = {}
	for _, view in {
		WildScout.View(land, "Hills", top, 26, farTop, -9),
		WildScout.View(land, "Over the wood", over, 55, over.Down, -14),
		WildScout.View(land, "Meadow", meadow, 1.7, edgeWay(meadow), 1),
		WildScout.Clear(land, WildScout.View(land, "Beech hall", deep, 1.7, WildScout.Outlook(land, deep, 2, 400), 2)),
		WildScout.Clear(land, WildScout.View(land, "Forest floor", deep, 0.7, -deep.Down, -7)),
		WildScout.Clear(land, WildScout.View(land, "Wooded slope", steep, 1.7, Vector3.new(-steep.Down.Z, 0, steep.Down.X), 3)),
		{ Name = "Creek", Eye = Vector3.new(bank.X, 2.4, bank.Z), Aim = Vector3.new(bed.X, land.Height(bed.X, bed.Z) + 0.4, bed.Z) },
		WildScout.View(land, "Shore", sand, 1.9, beachWay(sand, toSea), -1),
	} :: { View } do
		views[view.Name] = view
	end
	return views
end

return WildScout
