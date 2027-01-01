--!strict
-- Where it rains and snows on a planet just now, and what that sounds like.
--
-- The engine lets it fall out of the clouds by itself. `TerrainPlanet:GetWeatherAt` says where, the same for a server
-- and for every player, and here that is asked over and over to find something worth looking at.
local PlanetRain = {}

-- Something to see. `Near` is the biome in `PlanetBiomes.Places` the search begins at, `On` the biomes it takes, `Least`
-- how many millimetres an hour have to fall, and `Off` how many metres from the rim of the shower the eye stands: nil is
-- in the middle of it.
export type View = { Name: string, Near: string, On: { string }?, Snow: boolean, Least: number, Off: number?, Over: number, Pitch: number }

PlanetRain.Views = {
	{ Name = "Rain", Near = "Rain Forest", On = { "Rain Forest" }, Snow = false, Least = 15, Over = 2.5, Pitch = 4 },
	{ Name = "Snow", Near = "Tundra", On = { "Tundra", "Ice", "Boreal Forest" }, Snow = true, Least = 2.5, Over = 2.5, Pitch = 4 },
	{ Name = "Shower", Near = "River", Snow = false, Least = 20, Off = 150, Over = 6, Pitch = 9 },
	{ Name = "Storm", Near = "River", Snow = false, Least = 25, Off = 2000, Over = 40, Pitch = 6 },
} :: { View }

local GOLDEN = math.rad(137.50776)
-- Kilometres between two places that are asked.
local APART = 5
local TRIES = 24000
-- Metres over the sea.
local LOW = 400

local function falls(planet: TerrainPlanet, latitude: number, longitude: number, snow: boolean, height: number?): number
	local weather = planet:GetWeatherAt(planet:PointAt(latitude, longitude, height or 0))
	if weather == nil then
		return 0
	end
	return if snow then weather.SnowMillimetresPerHour else weather.LiquidMillimetresPerHour
end

local function cloud(planet: TerrainPlanet, latitude: number, longitude: number): number
	local weather = planet:GetWeatherAt(planet:PointAt(latitude, longitude, 0))
	return if weather == nil then 1 else weather.Cloud
end

-- So many metres from a place along a heading, in degrees.
local function beside(planet: TerrainPlanet, latitude: number, longitude: number, heading: number, metres: number): (number, number)
	local degree = math.rad(planet.Radius)
	local turn = math.rad(heading)
	return latitude + metres * math.cos(turn) / degree, longitude + metres * math.sin(turn) / degree / math.max(math.cos(math.rad(latitude)), 0.05)
end

-- The heading along which the ground ahead stays the most level, a little under the eye, and how steep it is at the worst.
local function level(planet: TerrainPlanet, latitude: number, longitude: number, heightAt: (latitude: number, longitude: number) -> number): (number, number)
	local here = heightAt(latitude, longitude)
	local best, least, steepest = 0, math.huge, 0
	for heading = 0, 345, 15 do
		local worst = 0
		for _, metres in { 15, 40, 90 } do
			local north, east = beside(planet, latitude, longitude, heading, metres)
			worst = math.max(worst, math.abs(heightAt(north, east) - here + metres * 0.03) / metres)
		end
		steepest = math.max(steepest, worst)
		if worst < least then
			best, least = heading, worst
		end
	end
	return best, steepest
end

-- Where to stand to see it and which way to look, in degrees, or nil where there is none within some hundred
-- kilometres. It yields now and then.
function PlanetRain.Find(
	planet: TerrainPlanet,
	view: View,
	latitude: number,
	longitude: number,
	heightAt: (latitude: number, longitude: number) -> number
): (number?, number, number)
	local sea = if planet.HasSea then planet.SeaLevel else 0
	-- Land so low that there is room under the clouds.
	local function isLand(north: number, east: number): boolean
		local height = heightAt(north, east) - sea
		return height > 3 and height < LOW
	end
	for try = 1, TRIES do
		if try % 400 == 0 then
			task.wait()
		end
		local north, east = beside(planet, latitude, longitude, math.deg(try * GOLDEN), APART * 1000 * math.sqrt(try))
		if math.abs(north) < 85 and falls(planet, north, east, view.Snow) >= view.Least and isLand(north, east) and falls(planet, north, east, view.Snow, heightAt(north, east)) >= view.Least * 0.5 then
			local share = if view.On == nil then 1 else 0
			for _, name in view.On or {} do
				share += (planet:GetBiomeAt(planet:PointAt(north, east, 0)) or {})[name] or 0
			end
			local off = view.Off
			if share > 0.6 and off == nil then
				local heading, steep = level(planet, north, east, heightAt)
				if steep < 0.15 then
					return north, east, heading
				end
			elseif share > 0.6 and off ~= nil then
				-- Out of it the shortest way, and on where it stays dry, to a place with little cloud over it and
				-- little behind the shower, or nobody would see it stand there.
				for step = 1, 40 do
					for side = 0, 330, 30 do
						local y, x = beside(planet, north, east, side, step * 100)
						if falls(planet, y, x, view.Snow) < 0.05 then
							local dry, most = true, step * 100 + off
							for part = 0.25, 1, 0.25 do
								local n, e = beside(planet, north, east, side, step * 100 + off * part)
								dry = dry and falls(planet, n, e, view.Snow) < 0.05
							end
							local n, e = beside(planet, north, east, side, most)
							local behind, beyond = beside(planet, north, east, side + 180, 9000)
							if dry and isLand(n, e) and cloud(planet, n, e) < 0.3 and cloud(planet, behind, beyond) < 0.5 then
								return n, e, (side + 180) % 360
							end
						end
					end
				end
			end
		end
	end
	return nil, 0, 0
end

-- Lets the rain about the eye be heard. `sounds` is the module of that name in `StormKit`.
function PlanetRain.Hear(planet: TerrainPlanet, camera: Camera, sounds: any)
	local state = Instance.new("Configuration")
	state.Name = "PlanetRainState"
	sounds.Start(state)
	task.spawn(function()
		while true do
			local weather = planet:GetWeatherAt(camera.CFrame.Position)
			state:SetAttribute("Rain", if weather ~= nil then weather.LiquidMillimetresPerHour else 0)
			task.wait(0.25)
		end
	end)
end

return PlanetRain
