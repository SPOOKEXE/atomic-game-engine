--!strict
-- What lives in the waters of a planet: the plants and animals of its seas, lakes and rivers, near the eye alone.
--
--     local sea = PlanetSea.new(workspace.Terrain, planet, camera)
--     RunService.Heartbeat:Connect(sea.Step)
--
-- `Where` says what a place under water is like and whom it suits, `Rooted` lays what grows there, `Water` has its colour
-- and light, and `Dives` are good places to look at.

local Rooted = require(script.Rooted)
local Water = require(script.Water)

local PlanetSea = {}
PlanetSea.Dives = require(script.Dives)

export type Sea = {
	Step: (delta: number) -> (),
	-- Cells of plants, their points, and whether some are still to come.
	Count: () -> (number, number, boolean),
	-- Metres of water over the eye, and the share of the light over the water that comes down to it.
	Light: () -> (number, number),
	Destroy: () -> (),
}

function PlanetSea.new(ground: Terrain, planet: TerrainPlanet, camera: Camera): Sea
	local folder = Instance.new("Folder")
	folder.Name = "PlanetSea"
	folder.Parent = workspace
	local rooted = Rooted.new(ground, planet, camera, folder)
	local water = Water.new(planet, camera)
	return {
		Step = function(delta: number)
			debug.profilebegin("PlanetSea")
			local eye = camera.CFrame.Position
			water.Step(delta, eye, planet:GetAltitudeAt(eye))
			rooted.Step()
			debug.profileend()
		end,
		Count = rooted.Count,
		Light = function()
			return water.Depth, water.Light
		end,
		Destroy = function()
			rooted.Destroy()
			water.Destroy()
			folder:Destroy()
		end,
	}
end

return PlanetSea
