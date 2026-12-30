--!strict
-- A small round world: grow it, dig on its far side, and ask for the ground there.
local ground = workspace.Terrain
ground.Smooth = true -- without it a planet pulls, but has no ground

local planet = Instance.new("TerrainPlanet")
planet.Position = Vector3.new(0, -3000, 0) -- its middle, so its north pole is near the origin
planet.Radius = 3000
planet.Relief = 120 -- the highest land, at most a fifth of Radius
planet.Seed = 7
planet.Parent = ground

local sand = Instance.new("TerrainLayer")
sand.Index = 0
sand.Color = Color3.fromRGB(176, 152, 108)
sand.MaximumHeight = -10 -- metres over the planet's zero height, on every side
sand.HeightBlend = 8
sand.Parent = ground

-- Where the ground is at a latitude and a longitude: a line from above it down along its own up.
local function landAt(latitude: number, longitude: number): Vector3?
	local above = planet:PointAt(latitude, longitude, planet.Relief + 50)
	return ground:FindGround(above, workspace:GetUpAt(above) * -(planet.Relief * 2 + 100))
end

for _, side in { Vector2.new(90, 0), Vector2.new(0, 90), Vector2.new(-60, 200) } do
	local place = landAt(side.X, side.Y)
	if place then
		local up = workspace:GetUpAt(place)
		assert(ground:DigBall(place, 10, 2), "refused")
		local floor = ground:FindGround(place + up * 20, up * -60)
		local deep = if floor then (place - floor):Dot(up) else 0
		print(`latitude {side.X}: land at {planet:GetAltitudeAt(place) // 1} m, dug {deep // 1} m deep`)
	end
end
