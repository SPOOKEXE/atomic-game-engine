--!strict
-- What grows on Aurelia, and one good place to see each of its biomes from.
local PlanetBiomes = {}

export type Place = { Name: string, Latitude: number, Longitude: number, Heading: number }

-- Found once on the map: gentle land that is all of one biome for a kilometre around, and those of water at a shore.
-- After those a wide slow river and one that falls down a gorge.
-- `Heading` is where to look, in degrees from north: down a slope or over the water.
PlanetBiomes.Places = {
	{ Name = "Ice", Latitude = -62.2379, Longitude = 135.5715, Heading = 338 },
	{ Name = "Tundra", Latitude = -61.0829, Longitude = 140.4538, Heading = 338 },
	{ Name = "Boreal Forest", Latitude = 49.2445, Longitude = 71.2916, Heading = 338 },
	{ Name = "Cold Steppe", Latitude = 33.7480, Longitude = -105.5340, Heading = 315 },
	{ Name = "Temperate Forest", Latitude = 32.5400, Longitude = -61.2748, Heading = 180 },
	{ Name = "Temperate Rain Forest", Latitude = 34.4092, Longitude = -124.2900, Heading = 160 },
	{ Name = "Meadow", Latitude = 39.2385, Longitude = -47.2849, Heading = 250 },
	{ Name = "Dry Scrub", Latitude = -25.6954, Longitude = 133.7804, Heading = 90 },
	{ Name = "Desert", Latitude = 25.5663, Longitude = -102.2808, Heading = 200 },
	{ Name = "Savanna", Latitude = 1.6845, Longitude = -3.1420, Heading = 200 },
	{ Name = "Dry Tropical Forest", Latitude = 9.3553, Longitude = 149.7241, Heading = 225 },
	{ Name = "Rain Forest", Latitude = -9.6536, Longitude = -172.5337, Heading = 135 },
	{ Name = "Wetland", Latitude = 51.5806, Longitude = -71.7206, Heading = 225 },
	{ Name = "Tropical Shore", Latitude = -5.7607, Longitude = -105.0744, Heading = 185 },
	{ Name = "River", Latitude = -6.9903, Longitude = -63.5989, Heading = 140 },
	{ Name = "Waterfall", Latitude = 5.94644, Longitude = -11.77404, Heading = 144 },
} :: { Place }

-- Behind the last trees the ground carries their tops: shading in the colour of the wood, out to the horizon and seen
-- from space. Each row ends where its forests do, so open meadows stay meadows. The ground's own rows end before these.
local FAR_WOODS = {
	{ Index = 13, Name = "Far leaf woods", Color = Color3.new(0.107, 0.168, 0.031),
		Rules = { MinimumTemperature = 7, TemperatureBlend = 3, MinimumMoisture = 0.48, MoistureBlend = 0.07 } },
	{ Index = 14, Name = "Far needle woods", Color = Color3.new(0.082, 0.128, 0.031),
		Rules = { MinimumTemperature = -2, MaximumTemperature = 5.5, TemperatureBlend = 2.5, MinimumMoisture = 0.37, MoistureBlend = 0.05 } },
	{ Index = 15, Name = "Far rain woods", Color = Color3.new(0.028, 0.06, 0.021),
		Rules = { MinimumTemperature = 8, MaximumTemperature = 18, TemperatureBlend = 2.5, MinimumMoisture = 0.82, MoistureBlend = 0.08 } },
}

-- Plants the whole planet: one layer that grows every biome where the climate has it, and the woods past its last tree.
-- `invented` is how much of each biome are species that this planet's `Seed` made up, and `strangeness` how far those are
-- from what grows on Earth, both from 0 to 1.
function PlanetBiomes.Plant(ground: Terrain, invented: number, strangeness: number): VegetationLayer
	local plants = Instance.new("VegetationLayer")
	plants.Name = "Plants of Aurelia"
	plants.Biome = "Planet"
	plants.Density = 1.5
	plants.ViewDistance = 160
	plants.GroundDistance = 56
	plants.FarDistance = 1600
	plants.Invented = invented
	plants.Strangeness = strangeness
	plants.Parent = ground
	for _, wood in FAR_WOODS do
		local layer = Instance.new("TerrainLayer")
		layer.Name = wood.Name
		layer.Index = wood.Index
		layer.Color = wood.Color
		layer.Roughness = 1
		-- Well before the trees end, so that the ground between two far ones is the wood's as well.
		layer.From = 450
		layer.CrownSize = 9
		layer.MaximumSlope = 36
		layer.SlopeBlend = 8
		layer.MinimumHeight = 3
		for property, value in wood.Rules do
			(layer :: any)[property] = value
		end
		layer.Parent = ground
	end
	return plants
end

-- Where to stand within 30 m of `eye` so that no branch is in the face of somebody who looks along `ahead`. Which trees
-- there are is up to `Seed` and `Invented`, so no table can know it. `eye` itself where that is free.
function PlanetBiomes.OpenSpot(ground: Terrain, eye: Vector3, ahead: Vector3): Vector3
	local up = workspace:GetUpAt(eye)
	local plants = game:GetService("VegetationService")
		:GetPlantsNear(eye, 45, ground:FindFirstChild("Plants of Aurelia"), { Ground = false, MaxPlants = 600 })
	-- Metres from the nearest twigs, those ahead counted from 5 m further off.
	local function free(spot: Vector3): number
		local least = 4
		for _, plant in plants do
			if plant.Height > 1.4 then
				local crown = math.min(plant.Height * 0.3, 4)
				local way = plant.Position - spot
				way -= up * way:Dot(up)
				local along = math.clamp(way:Dot(ahead), 0, 5)
				least = math.min(least, way.Magnitude - crown, (way - ahead * along).Magnitude - crown * 0.6)
			end
		end
		return least
	end
	local best, most = eye, free(eye)
	local side = ahead:Cross(up)
	for ring = 1, 6 do
		if most > 1 then
			break
		end
		for step = 0, 11 do
			local turn = math.rad(step * 30)
			local spot = eye + (ahead * math.cos(turn) + side * math.sin(turn)) * ring * 5
			local found = free(spot)
			if found > most then
				best, most = spot, found
			end
		end
	end
	return best
end

-- How much of the light the roof of each wood keeps out.
local ROOFS: { [string]: number } = {
	["Boreal Forest"] = 0.4,
	["Temperate Forest"] = 0.45,
	["Temperate Rain Forest"] = 1,
	["Dry Tropical Forest"] = 0.4,
	["Rain Forest"] = 1,
}

-- 0 under the open sky to 1 in the shade of a closed wood, for an eye so many metres over the ground.
function PlanetBiomes.ShadeAt(planet: TerrainPlanet, place: Vector3, over: number): number
	local shares = if over < 30 then planet:GetBiomeAt(place) else nil
	local shade = 0
	for name, share in shares or {} do
		shade += share * (ROOFS[name] or 0)
	end
	return shade * math.clamp((30 - over) / 20, 0, 1)
end

-- What somebody would call a place: the biome it has most of, and the next one where that is a good part as well.
function PlanetBiomes.NameAt(planet: TerrainPlanet, place: Vector3): string
	local shares = planet:GetBiomeAt(place)
	if shares == nil then
		return ""
	end
	local first, second, most, next = "", "", 0, 0
	for name, share in shares do
		if share > most then
			second, next = first, most
			first, most = name, share
		elseif share > next then
			second, next = name, share
		end
	end
	return if next > 0.25 then `{first} and {second}` else first
end

return PlanetBiomes
