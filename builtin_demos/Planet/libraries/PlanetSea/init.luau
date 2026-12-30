--!strict
-- What lives in the waters of a planet: the plants and animals of its seas, lakes and rivers, near the eye alone.
--
--     local sea = PlanetSea.new(workspace.Terrain, planet, camera, { Invented = 0.5, Strangeness = 0.1 })
--     RunService.Heartbeat:Connect(sea.Step)
--
-- `Where` says what a place under water is like and whom it suits, `Rooted` lays what grows there, `Shoals` are
-- the schools of small fish, `Water` has its colour and light, and `Dives` are good places to look at. What is large is in
-- `Animals`, for the kit of `PlanetLife`, which has all animals that go one by one.

local Rooted = require(script.Rooted)
local Shoals = require(script.Shoals)
local Water = require(script.Water)

local PlanetSea = {}
PlanetSea.Dives = require(script.Dives)

export type Sea = {
	Step: (delta: number) -> (),
	-- Schools, and how many fish they have.
	Fish: () -> (number, number),
	-- Cells of plants, their points, and whether some are still to come.
	Count: () -> (number, number, boolean),
	-- Metres of water over the eye, and the share of the light over the water that comes down to it.
	Light: () -> (number, number),
	Destroy: () -> (),
}

-- How much of the fish the planet's `Seed` makes up, and how far those are from Earth's, both 0 to 1.
export type Options = { Invented: number?, Strangeness: number? }

function PlanetSea.new(ground: Terrain, planet: TerrainPlanet, camera: Camera, options: Options?): Sea
	local set: Options = options or {}
	local folder = Instance.new("Folder")
	folder.Name = "PlanetSea"
	folder.Parent = workspace
	local rooted = Rooted.new(ground, planet, camera, folder)
	local water = Water.new(planet, camera)
	local shoals = Shoals.new(ground, planet, folder, set.Invented or 0.5, set.Strangeness or 0.1)
	return {
		Step = function(delta: number)
			debug.profilebegin("PlanetSea")
			local eye = camera.CFrame.Position
			local over = planet:GetAltitudeAt(eye)
			water.Step(delta, eye, over)
			local above = if over < 9000 then ground:GetDistance(eye) or math.huge else over
			rooted.Step(above)
			-- Lakes and rivers lie high.
			local low = math.min(over, above)
			if low < 3000 then
				local way = workspace:GetUpAt(eye)
				shoals.Step(eye, math.deg(math.asin(math.clamp(way.Y, -1, 1))), math.deg(math.atan2(way.X, way.Z)), water.Depth, low)
			end
			debug.profileend()
		end,
		Count = rooted.Count,
		Fish = shoals.Count,
		Light = function()
			return water.Depth, water.Light
		end,
		Destroy = function()
			rooted.Destroy()
			shoals.Destroy()
			water.Destroy()
			folder:Destroy()
		end,
	}
end

return PlanetSea
