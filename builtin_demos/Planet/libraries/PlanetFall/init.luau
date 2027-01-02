--!strict
-- The keys and the wheel of somebody who falls on one wood after another, for a machine to measure.
--
-- From 6 km down as fast as the ground lets the eye, along it over the trees, up and on at the speed of a jet: each
-- wood is one that nobody has been near, so everything that stands there has to come while the eye flies.
local PlanetBiomes = require(script.Parent.PlanetBiomes)

local PlanetFall = {}
PlanetFall.__index = PlanetFall

local WOODS = { "Temperate Forest", "Rain Forest", "Dry Tropical Forest" }
local HIGH = 6000 -- metres over the ground at the start

-- For how many seconds which way, as right, up and ahead, how fast the wheel says, and the pitch over the horizon.
type Stretch = { For: number, Keys: Vector3, Wish: number, Pitch: number? }
local PLAN: { Stretch } = {
	{ For = 7, Keys = Vector3.new(0, 0, 1), Wish = 1e5 },
	{ For = 3, Keys = Vector3.new(0, 0, 1), Wish = 60, Pitch = -0.12 },
	{ For = 1.5, Keys = Vector3.new(0, 1, 0), Wish = 200, Pitch = -0.3 },
	{ For = 3.5, Keys = Vector3.new(0, 0, 1), Wish = 300, Pitch = -0.05 },
}

type Fields = {
	Camera: Camera,
	Body: TerrainPlanet,
	HeightAt: (number, number) -> number,
	-- What `PlanetFree.Step` is asked for, set by each step here.
	Keys: Vector3,
	Wish: number,
	Wood: number,
	Stretch: number,
	Left: number,
}
export type Fall = typeof(setmetatable({} :: Fields, PlanetFall))

function PlanetFall.new(camera: Camera, body: TerrainPlanet, heightAt: (number, number) -> number): Fall
	return setmetatable({ Camera = camera, Body = body, HeightAt = heightAt, Keys = Vector3.zero, Wish = 0, Wood = 0, Stretch = #PLAN, Left = 0 } :: Fields, PlanetFall)
end

-- Goes on by `delta` seconds. Tells the wood when the eye has just been put over the next one.
function PlanetFall.Step(self: Fall, delta: number): PlanetBiomes.Place?
	self.Left -= delta
	if self.Left > 0 then
		return nil
	end
	self.Stretch = self.Stretch % #PLAN + 1
	local stretch = PLAN[self.Stretch]
	self.Left, self.Keys, self.Wish = stretch.For, stretch.Keys, stretch.Wish
	local camera, pitch = self.Camera, stretch.Pitch
	if pitch ~= nil then
		local frame = camera.CFrame
		local up = workspace:GetUpAt(frame.Position)
		local ahead = (frame.LookVector - up * frame.LookVector:Dot(up)).Unit
		camera.CFrame = CFrame.lookAlong(frame.Position, ahead * math.cos(pitch) + up * math.sin(pitch), up)
		return nil
	end
	self.Wood = self.Wood % #WOODS + 1
	for _, place in PlanetBiomes.Places do
		if place.Name == WOODS[self.Wood] then
			local foot = self.Body:PointAt(place.Latitude, place.Longitude, self.HeightAt(place.Latitude, place.Longitude))
			local up = workspace:GetUpAt(foot)
			local aside = up:Cross(Vector3.yAxis).Unit
			camera.CFrame = CFrame.lookAt(foot + (up - aside * 1.2) * HIGH, foot, up)
			print(`Planet: falling on the {place.Name}`)
			return place
		end
	end
	return nil
end

return PlanetFall
