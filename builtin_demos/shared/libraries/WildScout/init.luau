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

return WildScout
