--!strict
-- From any place to any other at once, on whatever body.
--
-- A place is a body with a latitude, a longitude, metres over the ground and a way to look. The ground there is asked
-- for before anybody moves: a small camera, the scout, is put where the eye will stand, and what the engine makes for its
-- picture is there for the eye as well. The eye goes once the scout's picture is whole. After `Patience` seconds it goes
-- anyway and stands `Higher` metres higher, where coarse ground will do.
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
	scout.ImageWidth, scout.ImageHeight = 480, 270
	scout.FPS = 12
	-- Shadows alone, whose maps are too coarse for an eye this far from the world's zero.
	scout.RenderFeatureDisableMask = 1

	local waited, ready = 0, false
	while not ready do
		local pose = PlanetTravel.Pose(ground, body, place, 0)
		if pose ~= nil then
			scout.CFrame = pose
			-- Numbers that far from the origin are too coarse for a nearer one: the ground would be cut away.
			scout.NearPlaneZ = math.max(camera.NearPlaneZ, pose.Position.Magnitude / 2e6)
			scout.Parent = workspace
		end
		if waited >= (if pose ~= nil then PlanetTravel.Patience else LAND) then
			break
		end
		waited += task.wait()
		ready = scout.GroundReady
		if told ~= nil and not told(scout, waited) then
			scout:Destroy()
			return nil
		end
	end

	local lift = if ready then 0 else PlanetTravel.Higher
	local pose = PlanetTravel.Pose(ground, body, place, lift)
	if pose == nil then
		scout:Destroy()
		return nil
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
	-- What it holds is let go only when the eye holds it.
	task.delay(1, function()
		scout:Destroy()
	end)
	return lift
end

return PlanetTravel
