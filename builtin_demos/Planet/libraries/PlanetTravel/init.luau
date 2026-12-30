--!strict
-- From any place to any other at once, on whatever body.
--
-- A place is a body with a latitude, a longitude, metres over the ground and a way to look. The ground there is asked
-- for before anybody moves: a small camera, the scout, is put where the eye will stand, and what the engine makes for its
-- picture is there for the eye as well. The eye goes once the ground round the place is as fine as it gets; what is far
-- off gets finer later. After `Patience` seconds it goes `Higher` metres higher, where coarse ground will do, and comes
-- down as soon as the ground is there.
local PlanetTravel = {}

export type Place = {
	Name: string,
	Latitude: number,
	Longitude: number,
	-- Metres over the ground, or over the sea.
	Over: number,
	-- Degrees from north by east, and up.
	Heading: number,
	Pitch: number,
}

PlanetTravel.Patience = 5
PlanetTravel.Higher = 2000
-- Metres round the place that have to be there, and seconds after which the eye stays where it is.
local NEAR, LONGEST = 200, 30
-- The land of a planet comes from its map, and nobody can stand on a body before that is there.
local LAND = 30

-- The frame of an eye at a place, `lift` metres higher than the place says, or nil while its land is not known.
function PlanetTravel.Pose(ground: Terrain, body: TerrainPlanet, place: Place, lift: number): CFrame?
	local high = body.Relief * 2.4
	local above = body:PointAt(place.Latitude, place.Longitude, high)
	local up = workspace:GetUpAt(above)
	local found = ground:FindGround(above, up * -2 * high)
	if found == nil then
		return nil
	end
	local height = body:GetAltitudeAt(found)
	if body.HasSea then
		height = math.max(height, body.SeaLevel)
	end
	local eye = body:PointAt(place.Latitude, place.Longitude, height + place.Over + lift)
	-- Sixty thousand kilometres from the origin a place is only known to a few metres.
	eye += up * (eye.Magnitude / 4e6)
	local pole = Vector3.yAxis - up * up.Y
	local north = if pole.Magnitude > 1e-3 then pole.Unit else (Vector3.zAxis - up * up.Z).Unit
	local heading, pitch = math.rad(place.Heading), math.rad(place.Pitch)
	local ahead = north * math.cos(heading) + north:Cross(up) * math.sin(heading)
	return CFrame.lookAlong(eye, ahead * math.cos(pitch) + up * math.sin(pitch), up)
end

-- Puts the camera to a place, `lift` metres higher than that says. Nothing happens while its land is not known.
local function stand(camera: Camera, ground: Terrain, body: TerrainPlanet, place: Place, lift: number): boolean
	local pose = PlanetTravel.Pose(ground, body, place, lift)
	if pose == nil then
		return false
	end
	camera.CFrame = pose
	camera:CutTo(pose)
	-- The world's origin comes after the eye, and only then can a place be told to the millimetre.
	for _ = 1, 10 do
		task.wait()
		local exact = PlanetTravel.Pose(ground, body, place, lift)
		if exact ~= nil then
			camera.CFrame = exact
			if exact.Position.Magnitude < 8192 then
				camera:CutTo(exact)
				break
			end
		end
	end
	return true
end

-- Takes the camera to a place. Waits until it stands there.
--
-- `told` hears of the scout and the seconds in every frame, and answers false to call the journey off.
-- Returns how many metres higher than asked for it stands, or nil when it went nowhere.
function PlanetTravel.Go(camera: Camera, ground: Terrain, body: TerrainPlanet, place: Place, told: ((RenderCamera, number) -> boolean)?): number?
	local scout = Instance.new("RenderCamera")
	scout.Name = "Planet scout"
	scout.CameraType = Enum.CameraType.Scriptable
	scout.FieldOfView = camera.FieldOfView
	scout.FarPlaneZ = camera.FarPlaneZ
	-- Its ground is made a step further with each picture, so it has as many as the screen.
	scout.ImageWidth, scout.ImageHeight = 480, 270
	-- Shadows alone, whose maps are too coarse for an eye this far from the world's zero.
	scout.RenderFeatureDisableMask = 1

	local near = math.max(NEAR, place.Over)
	local waited, lift, placed = 0, nil :: number?, false
	while true do
		local pose = PlanetTravel.Pose(ground, body, place, 0)
		if pose ~= nil then
			scout.CFrame = pose
			scout.NearPlaneZ = camera.NearPlaneZ
			scout.Parent = workspace
			placed = true
		end
		waited += task.wait()
		if placed and (scout.GroundReady or scout.GroundFineWithin >= near) and stand(camera, ground, body, place, 0) then
			lift = 0
			break
		end
		if waited >= LONGEST or (told ~= nil and not told(scout, waited)) then
			break
		end
		if lift == nil and waited >= PlanetTravel.Patience and stand(camera, ground, body, place, PlanetTravel.Higher) then
			lift = PlanetTravel.Higher
		end
	end
	-- What it holds is let go only when the eye holds it.
	task.delay(1, function()
		scout:Destroy()
	end)
	return lift
end

return PlanetTravel
