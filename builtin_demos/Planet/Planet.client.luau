--!strict
-- The eye over Aurelia, and what a person reads there.
--
-- Keys: F flies from space down to the ground, along it and out again, always the same way in the same time. Space
-- stops the flight where it is and lets it go on. 1 to 8 look at the ball from its eight sides, N to NW. 0 stands
-- on the ground below the eye, on whatever body that is, and 0 again flies on from there. B goes from one biome to the
-- next, a step over its ground. V goes under water: a reef, a kelp wood, a meadow of seagrass, mantas, whales, a lake, a
-- river, the deep, and a shore of mangroves with crabs. R looks for weather: rain in a forest, snow, the rim of a shower
-- and a storm from afar, wherever that is just now.
-- W A S D E Q fly free from wherever the eye is, the right mouse button turns the look, and the wheel sets the speed. Tab
-- opens the map of all bodies.
--
-- Attributes: `View` is "Flight", a side such as "NE", or a biome such as "Rain Forest". `Second` is where the flight
-- begins, and `Held` true stops it there. "Fall" falls on one wood after another until a key is
-- pressed. A name of `PlanetSea.Dives` is a place under water. `Sea` set to false leaves the waters empty.
-- A name of `PlanetRain.Views`, such as "Rain" or "Snow", is that weather.
-- "Map" is the map, and "Khepri Terraces" a body with one of its places. `Eye`
-- is how many metres over the ground a biome is seen from. `Labels` set to false hides the lines of text.
-- `Animals` set to false leaves the planet without them. `Animal` true, or the name of a kind, looks at the nearest ones of the
-- biome that `View` names, from as many metres off as `From` says; "6 25 80" goes from one to the next. `LifeSecond`
-- is the second of the shared clock at which the animals begin, for a picture that can be taken twice.
local InputActionService = game:GetService("InputActionService")
local Lighting = game:GetService("Lighting")
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local PlanetBiomes = require((script :: any).PlanetBiomes)
local PlanetFall = require((script :: any).PlanetFall)
local PlanetFlight = require((script :: any).PlanetFlight)
local PlanetFree = require((script :: any).PlanetFree)
local PlanetLife = require((script :: any).PlanetLife)
local PlanetMap = require((script :: any).PlanetMap)
local PlanetRain = require((script :: any).PlanetRain)
local PlanetSea = require((script :: any).PlanetSea)
local PlanetSystem = require((script :: any).PlanetSystem)
local PlanetTravel = require((script :: any).PlanetTravel)

local ground = workspace.Terrain
local aurelia = ground:WaitForChild("Aurelia", 30) :: TerrainPlanet
local walk = ReplicatedStorage:WaitForChild("PlanetWalk", 30) :: RemoteEvent
local radius = aurelia.Radius

local camera = Instance.new("Camera")
camera.Name = "Planet camera"
camera.FieldOfView = 60
camera.NearPlaneZ = 0.1
camera.FarPlaneZ = 1e7
camera.CameraSubject = nil
camera.CameraType = Enum.CameraType.Scriptable
camera.Parent = workspace
workspace.CurrentCamera = camera

local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script

PlanetSystem.Strew(6000)
PlanetRain.Hear(aurelia, camera, require((script :: any).Sounds))

local bodies: { TerrainPlanet } = { aurelia }
for _, row in PlanetSystem.Bodies do
	table.insert(bodies, ground:WaitForChild(row.Name, 30) :: TerrainPlanet)
end
local free = PlanetFree.new(camera, ground, bodies)

local life: any = if script:GetAttribute("Animals") ~= false then PlanetLife.new(aurelia, ground) else nil
local lifeBegins = script:GetAttribute("LifeSecond")
local lifeRuns = 0
local function lifeClock(): number
	return if type(lifeBegins) == "number" then lifeBegins + lifeRuns else workspace:GetServerTimeNow()
end
local sea: any = if script:GetAttribute("Sea") ~= false then PlanetSea.new(ground, aurelia, camera, { Invented = script:GetAttribute("Invented") :: any, Strangeness = script:GetAttribute("Strangeness") :: any }) else nil

-- --- places ------------------------------------------------------------------

type Side = { Name: string, Key: Enum.KeyCode, Latitude: number, Longitude: number }
local SIDES: { Side } = {
	{ Name = "N", Key = Enum.KeyCode.One, Latitude = 90, Longitude = 0 },
	{ Name = "NE", Key = Enum.KeyCode.Two, Latitude = 45, Longitude = 0 },
	{ Name = "E", Key = Enum.KeyCode.Three, Latitude = 0, Longitude = 90 },
	{ Name = "SE", Key = Enum.KeyCode.Four, Latitude = -45, Longitude = 0 },
	{ Name = "S", Key = Enum.KeyCode.Five, Latitude = -90, Longitude = 0 },
	{ Name = "SW", Key = Enum.KeyCode.Six, Latitude = -45, Longitude = 180 },
	{ Name = "W", Key = Enum.KeyCode.Seven, Latitude = 0, Longitude = -90 },
	{ Name = "NW", Key = Enum.KeyCode.Eight, Latitude = 45, Longitude = 180 },
}

-- Metres of the land or the sea over the zero height.
local function heightAt(latitude: number, longitude: number): number
	local above = aurelia:PointAt(latitude, longitude, 14000)
	local found = ground:FindGround(above, workspace:GetUpAt(above) * -26000)
	local height = if found ~= nil then aurelia:GetAltitudeAt(found) else 0
	return if aurelia.HasSea then math.max(height, aurelia.SeaLevel) else height
end

-- --- the eye -----------------------------------------------------------------

-- What the last key could not do, and when it was pressed.
local refused, refusedAt = "", -math.huge

local mode = "" -- "Flight", "Free", the name of a side or of a biome, or "On foot"
local path: any = nil -- a `PlanetFlight.Path`, once there is one
local seconds, held = 0, false
local speed = 0

local function look(eye: Vector3, ahead: Vector3, up: Vector3, pitch: number)
	camera.CFrame = CFrame.lookAt(eye, eye + ahead * math.cos(pitch) + up * math.sin(pitch), up)
end

local function takeCamera(field: number)
	camera.CameraSubject = nil
	camera.CameraType = Enum.CameraType.Scriptable
	camera.FieldOfView = field
end

-- The sun stands still over the land of the flight. A biome on the far side brings its own, or it would be seen at
-- night.
local function sunOver(latitude: number, longitude: number, heading: number)
	PlanetFlight.TurnSun(PlanetFlight.Sun({ Latitude = latitude, Longitude = longitude, Heading = heading }, 34, 118))
end

local function sunOfFlight()
	sunOver(script:GetAttribute("Latitude") :: number, script:GetAttribute("Longitude") :: number, script:GetAttribute("Heading") :: number)
end

local function showSide(side: Side)
	mode, speed = side.Name, 0
	sunOfFlight()
	takeCamera(40)
	-- From two and a half radii up the whole ball is in the picture.
	local eye = aurelia:PointAt(side.Latitude, side.Longitude, radius * 2.5)
	local up = workspace:GetUpAt(eye)
	local north = if math.abs(side.Latitude) == 90 then Vector3.zAxis else Vector3.yAxis
	camera.CFrame = CFrame.lookAt(eye, eye - up, north)
	print(`Planet: side {side.Name}`)
end

-- Eyes get used to the shade of a wood within a second or two, and a wood lights itself from leaf to leaf.
local BRIGHTNESS, AMBIENT, OUTDOOR = Lighting.Brightness, Lighting.Ambient, Lighting.OutdoorAmbient
local shade, used = 0, 0

local lit = 1
local function adapt(part: number)
	local next = shade + (used - shade) * part
	-- Under water there is less light the deeper it is, and an eye there has got used to it.
	local light = 1
	if sea ~= nil then
		local depth, left = sea.Light()
		light = left * (1 + 0.7 * math.min(depth, 3) / 3)
	end
	if math.abs(next - shade) < 0.001 and math.abs(light - lit) < 0.004 * lit then
		return
	end
	shade, lit = next, light
	Lighting.Brightness = BRIGHTNESS * (1 + 1.4 * shade) * lit
	Lighting.OutdoorAmbient = Color3.new():Lerp(OUTDOOR:Lerp(Color3.new(0.55, 0.62, 0.66), shade), lit)
	Lighting.Ambient = Color3.new():Lerp(AMBIENT:Lerp(Color3.new(0.14, 0.16, 0.12), shade), lit)
end

local nextBiome = 1

local function showBiome(index: number)
	local place = PlanetBiomes.Places[index]
	nextBiome = index % #PlanetBiomes.Places + 1
	mode, speed = place.Name, 0
	sunOver(place.Latitude, place.Longitude, place.Heading)
	takeCamera(60)
	local given = script:GetAttribute("Eye")
	local over = if type(given) == "number" then given else 2.5
	local eye = aurelia:PointAt(place.Latitude, place.Longitude, heightAt(place.Latitude, place.Longitude) + over)
	local up = workspace:GetUpAt(eye)
	local north = (Vector3.yAxis - up * up.Y).Unit
	local heading = math.rad(place.Heading)
	local ahead = north * math.cos(heading) + north:Cross(up) * math.sin(heading)
	if over < 10 then
		local spot = PlanetBiomes.OpenSpot(ground, eye, ahead)
		local foot = ground:FindGround(spot + up * 50, up * -100)
		eye = if foot then foot + up * over else eye
	end
	-- The higher the eye, the more it looks down, or a hill's height shows nothing but the horizon. From space the horizon
	-- itself lies lower than that.
	local horizon = math.acos(radius / (radius + math.max(over, 0)))
	look(eye, ahead, up, -math.max(math.rad(math.min(over / 20, 14)), horizon))
	used = PlanetBiomes.ShadeAt(aurelia, eye, over)
	adapt(1)
	print(`Planet: {place.Name}`)
end

local nextDive = 1

-- For the dives that go along with an animal.
local watch: any = if life ~= nil then PlanetSea.Watch.new(life, aurelia, ground, camera) else nil

-- The nearest animal of a kind, or of a biome. Rare ones may be some way off: it looks further and further round the eye.
local function findAnimal(name: string): (Vector3?, Vector3, Vector3, any)
	if life == nil then
		return nil, Vector3.zero, Vector3.zero, nil
	end
	local eye = camera.CFrame.Position
	local altitude, up = aurelia:GetAltitudeAt(eye), workspace:GetUpAt(eye)
	local latitude, longitude = math.deg(math.asin(math.clamp(up.Y, -1, 1))), math.deg(math.atan2(up.X, up.Z))
	for try = 0, 40 do
		local out, turn = 0.45 * math.sqrt(try), try * 2.39996
		local north, east = out * math.cos(turn) / 111, out * math.sin(turn) / 111 / math.cos(math.rad(latitude))
		local from = if try == 0 then eye else aurelia:PointAt(latitude + north, longitude + east, altitude)
		life:Settle(lifeClock(), from)
		local place, ahead, middle, kind = life:Nearest(from, name)
		if place ~= nil then
			return place, ahead, middle, kind
		end
	end
	return nil, Vector3.zero, Vector3.zero, nil
end

local function showDive(index: number)
	local dive = PlanetSea.Dives[index]
	nextDive = index % #PlanetSea.Dives + 1
	mode, speed = dive.Name, 0
	sunOver(dive.Latitude, dive.Longitude, dive.Heading)
	takeCamera(dive.Field or 66)
	local above = aurelia:PointAt(dive.Latitude, dive.Longitude, 9000)
	local up = workspace:GetUpAt(above)
	local bed = ground:FindGround(above, up * -20000)
	local eye = above
	if dive.Over ~= nil and bed ~= nil then
		eye = bed + up * dive.Over
	else
		local water = workspace:GetWaterAt(if bed ~= nil then bed + up * 0.5 else above)
		local level = if water ~= nil then water.RestHeight else aurelia.SeaLevel
		eye = aurelia:PointAt(dive.Latitude, dive.Longitude, level - (dive.Under or 3))
		eye += up * (if bed ~= nil then math.max(1.5 - (eye - bed):Dot(up), 0) else 0)
	end
	local north = (Vector3.yAxis - up * up.Y).Unit
	local heading = math.rad(dive.Heading)
	look(eye, north * math.cos(heading) + north:Cross(up) * math.sin(heading), up, math.rad(dive.Pitch))
	used = 0
	adapt(1)
	print(`Planet: dive, {dive.Name}`)
	if watch ~= nil then
		watch:Stop()
		if dive.Watch ~= nil and script:GetAttribute("Animal") == nil then
			watch:Find(dive.Watch, dive.Off or 12, dive.Under or 6, lifeClock(), PlanetFlight.Sunward)
		end
	end
end

local nextWeather = 1

-- What stands open to the sky near a place on the ground, seen level.
local function showWeather(index: number)
	local view = PlanetRain.Views[index]
	nextWeather = index % #PlanetRain.Views + 1
	local from = PlanetBiomes.Places[1]
	for _, place in PlanetBiomes.Places do
		if place.Name == view.Near then
			from = place
		end
	end
	local latitude, longitude, heading = PlanetRain.Find(aurelia, view, from.Latitude, from.Longitude, heightAt)
	if latitude == nil then
		refused, refusedAt = `no {string.lower(view.Name)} anywhere near`, os.clock()
		print(`Planet: no {view.Name}`)
		return
	end
	mode, speed = view.Name, 0
	sunOver(latitude, longitude, heading)
	takeCamera(60)
	local eye = aurelia:PointAt(latitude, longitude, heightAt(latitude, longitude) + view.Over)
	local up = workspace:GetUpAt(eye)
	local north = (Vector3.yAxis - up * up.Y).Unit
	local turn = math.rad(heading)
	local ahead = north * math.cos(turn) + north:Cross(up) * math.sin(turn)
	local spot = PlanetBiomes.OpenSpot(ground, eye, ahead)
	local foot = ground:FindGround(spot + up * 50, up * -100)
	eye = if foot then foot + up * view.Over else eye
	look(eye, ahead, up, math.rad(view.Pitch))
	used = PlanetBiomes.ShadeAt(aurelia, eye, view.Over)
	adapt(1)
	print(`Planet: {view.Name} at {latitude}, {longitude}`)
end

local function showFlight()
	local flown = path
	if flown == nil then
		return
	end
	local pose = PlanetFlight.At(flown, seconds)
	local eye = aurelia:PointAt(pose.Latitude, pose.Longitude, pose.Altitude)
	speed = if held then 0 else pose.Speed
	look(eye, pose.Ahead, workspace:GetUpAt(eye), pose.Pitch)
end

local function fly(from: number)
	if path == nil then
		-- Its height comes from the land, which is there once the map is.
		local waited = 0
		while aurelia:GetClimateAt(aurelia:PointAt(0, 0, 0)) == nil and waited < 30 do
			waited += task.wait()
		end
		local course = {
			Latitude = script:GetAttribute("Latitude") :: number,
			Longitude = script:GetAttribute("Longitude") :: number,
			Heading = script:GetAttribute("Heading") :: number,
		}
		path = PlanetFlight.Plan(course, radius, heightAt)
		print(`Planet: the map was there after {waited * 1000 // 1} ms`)
	end
	mode, seconds = "Flight", from
	sunOfFlight()
	takeCamera(60)
	showFlight()
	print("Planet: flight")
end

-- Where a place lies on a body: the way there from its middle, and that in degrees.
local function degreesOn(body: TerrainPlanet, eye: Vector3): (number, number, Vector3)
	local way = (eye - body:PointAt(0, 0, -body.Radius)).Unit
	return math.deg(math.asin(math.clamp(way.Y, -1, 1))), math.deg(math.atan2(way.X, way.Z)), way
end

-- What presses the keys instead of a person, see `PlanetFall`.
local fall: any = nil

local function flyFree()
	mode, held, fall = "Free", false, nil
	takeCamera(60)
	free:Begin()
end


local function stand()
	local eye = camera.CFrame.Position
	local body = free:Nearest(eye)
	local latitude, longitude, way = degreesOn(body, eye)
	local high = body.Relief * 2.4
	local found = ground:FindGround(body:PointAt(latitude, longitude, high), way * -2 * high)
	if found == nil then
		refused, refusedAt = "no ground there yet", os.clock()
		return
	end
	local look = camera.CFrame.LookVector
	local pole = Vector3.yAxis - way * way.Y
	local north = if pole.Magnitude > 1e-3 then pole.Unit else (Vector3.zAxis - way * way.Z).Unit
	mode, speed = "On foot", 0
	local player = Players.LocalPlayer :: Player
	local before = player.Character
	walk:FireServer(body.Name, latitude, longitude, math.deg(math.atan2(look:Dot(north:Cross(way)), look:Dot(north))))
	local waited = 0
	while (player.Character == before or player.Character == nil) and waited < 10 do
		waited += task.wait()
	end
	local character = player.Character
	local humanoid = if character ~= nil then character:WaitForChild("Humanoid", 10) :: Humanoid? else nil
	if humanoid ~= nil and mode == "On foot" then
		camera.FieldOfView = 66
		-- The camera on foot goes on from as far off as the eye is.
		local root = character:WaitForChild("HumanoidRootPart", 10) :: BasePart?
		if root ~= nil then
			local up = root.CFrame.UpVector
			local head = root.Position + up * 1.5
			camera.CFrame = CFrame.lookAt(head - root.CFrame.LookVector * 9 + up * 2, head, up)
		end
		camera.CameraSubject = humanoid
		camera.CameraType = Enum.CameraType.Custom
		print(`Planet: on foot on {body.Name}`)
	end
end

-- Whoever stops walking leaves nothing behind that the keys would still move.
local function stepOff()
	if mode == "On foot" then
		mode = ""
		walk:FireServer(nil)
	end
end

-- As `PlanetTravel` has it.
type Place = { Name: string, Latitude: number, Longitude: number, Over: number, Heading: number, Pitch: number }

local map: any = nil
local journey = 0

local function travel(body: TerrainPlanet, place: Place)
	journey += 1
	local own = journey
	-- Every place is seen by day.
	PlanetFlight.TurnSun(PlanetFlight.Sun({ Latitude = place.Latitude, Longitude = place.Longitude, Heading = place.Heading }, 34, 118))
	stepOff()
	mode, speed = "", 0
	takeCamera(60)
	local lift = PlanetTravel.Go(camera, ground, body, place, function(scout: RenderCamera, seconds: number): boolean
		if own ~= journey then
			return false
		end
		if map ~= nil then
			map.Tell(scout, `{body.Name}, {place.Name}`, seconds)
		end
		return true
	end)
	if own ~= journey then
		return
	end
	if map ~= nil then
		map.Tell(nil, "", 0)
		if lift ~= nil then
			map.Show(nil)
		end
	end
	flyFree()
	print(if lift == nil then `Planet: no ground at {body.Name}, {place.Name}` else `Planet: at {body.Name}, {place.Name}, {lift} m higher`)
end

local function toggleMap()
	if map ~= nil and map.Open then
		journey += 1
		map.Tell(nil, "", 0)
		map.Show(nil)
		if mode == "" then
			flyFree()
		end
		return
	end
	if map == nil then
		local rows: { { Body: TerrainPlanet, Places: { Place } } } = {}
		for _, body in bodies do
			local places = table.clone(PlanetSystem.Places[body.Name] or {})
			if body == aurelia then
				for _, biome in PlanetBiomes.Places do
					table.insert(places, { Name = biome.Name, Latitude = biome.Latitude, Longitude = biome.Longitude, Over = 2.5, Heading = biome.Heading, Pitch = 0 })
				end
			end
			table.insert(rows, { Body = body, Places = places })
		end
		map = PlanetMap.new(ground, rows, function(): Vector3
			return PlanetFlight.Sunward
		end, function(body: TerrainPlanet, place: Place)
			task.spawn(travel, body, place)
		end)
	end
	map.Show((free:Nearest(camera.CFrame.Position)))
end

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if input.KeyCode == Enum.KeyCode.Tab then
		toggleMap()
	end
	if processed or (map ~= nil and map.Open) then
		return
	end
	if input.KeyCode == Enum.KeyCode.F then
		stepOff()
		held = false
		fly(0)
	elseif input.KeyCode == Enum.KeyCode.Space and mode == "Flight" then
		held = not held
	elseif input.KeyCode == Enum.KeyCode.Zero then
		if mode == "On foot" then
			stepOff()
			flyFree()
		else
			stand()
		end
	elseif input.KeyCode == Enum.KeyCode.B then
		stepOff()
		showBiome(nextBiome)
	elseif input.KeyCode == Enum.KeyCode.V then
		stepOff()
		showDive(nextDive)
	elseif input.KeyCode == Enum.KeyCode.R then
		stepOff()
		showWeather(nextWeather)
	elseif mode ~= "On foot" and (mode ~= "Free" or fall ~= nil) and (PlanetFree.Keys[input.KeyCode] ~= nil or input.UserInputType == Enum.UserInputType.MouseButton2) then
		flyFree()
	else
		for _, side in SIDES do
			if side.Key == input.KeyCode then
				stepOff()
				showSide(side)
			end
		end
	end
end)

-- --- what is read ------------------------------------------------------------

local reading = Instance.new("TextLabel")
reading.Position = UDim2.fromOffset(12, 12)
reading.Size = UDim2.fromOffset(0, 40)
reading.AutomaticSize = Enum.AutomaticSize.X
reading.BackgroundColor3 = Color3.fromRGB(0, 0, 0)
reading.BorderSizePixel = 0
reading.TextColor3 = Color3.fromRGB(255, 255, 255)
reading.TextSize = 14
reading.TextXAlignment = Enum.TextXAlignment.Left

local function metres(length: number): string
	return if length >= 10000 then string.format("%.0f km", length / 1000) elseif length >= 1000 then string.format("%.2f km", length / 1000) else string.format(if length < 10 then "%.1f m" else "%.0f m", length)
end

local since, frames, worst = 0, 0, 0
local function tell(delta: number)
	since, frames, worst = since + delta, frames + 1, math.max(worst, delta)
	if since < 0.25 then
		return
	end
	local eye = camera.CFrame.Position
	local body, altitude = free:Nearest(eye)
	local _, over = free:Clearance(eye)
	local latitude, longitude = degreesOn(body, eye)
	local where = string.format("%.2f %s  %.2f %s", math.abs(latitude), if latitude < 0 then "S" else "N", math.abs(longitude), if longitude < 0 then "W" else "E")
	local biome = if body == aurelia and altitude < 100000 then PlanetBiomes.NameAt(aurelia, eye) else ""
	local wish = if mode == "Free" then ` of {metres(free.Wish)}/s` else "/s"
	reading.Text = `{body.Name}   {metres(over)} over the ground   {metres(speed)}{wish}   {where}   {biome}   {camera.GroundChunks} chunks, {camera.GroundChunksWaiting} to come   {string.format("%.1f ms, worst %.1f", since / frames * 1000, worst * 1000)}\n`
		.. `Tab map   WASDEQ fly   wheel speed   right mouse look   F fly from space   Space stop   1 to 8 sides   B biomes   V dives   R rain   0 on foot, or swimming   [{mode}{if held then ", stopped" else ""}]{if os.clock() - refusedAt < 4 then `   {refused}` else ""}`
	since, frames, worst = 0, 0, 0
	used = if body == aurelia then PlanetBiomes.ShadeAt(aurelia, eye, over) else 0
end

if script:GetAttribute("Labels") ~= false then
	task.spawn(function()
		local screen = Instance.new("ScreenGui")
		screen.Name = "PlanetReadings"
		screen.ResetOnSpawn = false
		screen.Parent = assert(Players.LocalPlayer:WaitForChild("PlayerGui", 10))
		reading.Parent = screen
	end)
end

RunService.Heartbeat:Connect(function(delta: number)
	local flown = path
	if mode == "Flight" and flown ~= nil then
		if not held then
			seconds += delta
			if seconds >= flown.Seconds then
				seconds, held = flown.Seconds, true
				print("Planet: the flight is over")
			end
		end
		showFlight()
	elseif mode == "Free" then
		if map ~= nil and map.Open then
			speed = free:Step(delta, Vector3.zero, Vector2.zero)
		elseif fall ~= nil then
			local wood = fall:Step(delta)
			if wood ~= nil then
				sunOver(wood.Latitude, wood.Longitude, wood.Heading)
				free:Begin()
			end
			free.Wish = fall.Wish
			speed = free:Step(delta, fall.Keys, Vector2.zero)
		else
			free:Wheel(InputActionService:GetActionValue("ZoomStep") :: number)
			local turns = UserInputService:IsMouseButtonPressed(Enum.UserInputType.MouseButton2)
			speed = free:Step(delta, PlanetFree.Wanted(), if turns then UserInputService:GetMouseDelta() else Vector2.zero)
		end
	end
	if sea ~= nil then
		sea.Step(delta)
	end
	lifeRuns += delta
	if life ~= nil then
		life:Step(lifeClock(), delta, camera.CFrame.Position)
		-- After it, so that both have the same zero of the world.
		if watch ~= nil and mode == PlanetSea.Dives[(nextDive - 2) % #PlanetSea.Dives + 1].Name then
			watch:Step(delta, PlanetFlight.Sunward)
		end
	end
	tell(delta)
	adapt(1 - math.exp(-delta * 1.5))
end)

-- Where the bird is that the eye flies along with.
local aloftAt: Vector3? = nil

-- Looks at the nearest animal of a kind, or of a biome, from so many metres off, where nothing stands between.
local function showAnimal(name: string, metres: number): boolean
	if life == nil then
		return false
	end
	life.Calm = true
	local eye = camera.CFrame.Position
	local place, ahead, middle, kind = findAnimal(name)
	if place == nil or kind == nil then
		print(`Planet: no animal of {name} near here`)
		return false
	end
	local up = workspace:GetUpAt(place)
	-- From near by one animal fills the picture, from afar the group.
	local aim = if metres > 15 then middle:Lerp(place, 0.5) else place
	-- What swims or soars is looked at from its own height.
	local wet = kind.Way == "Swim"
	local aloft = kind.Way == "Circle" or kind.Way == "Wing"
	aim += up * (if wet then 0 else kind.Length * 0.55)
	-- Higher from afar, to look over the grass.
	local low = math.clamp(metres * 0.11, math.min(2.1, kind.Length * 3), 8)
	local group = life:Group(place, name)
	local function plantsNear(where: Vector3, radius: number)
		return game:GetService("VegetationService"):GetPlantsNear(where, radius, nil, { Ground = false, MaxPlants = 3000 })
	end
	local about = plantsNear(aim, math.min(metres + 15, 64))
	local near = about
	-- Whether a bush, a trunk or a crown stands between two places.
	local function hidden(from: Vector3, to: Vector3): boolean
		local line = to - from
		local far = line.Magnitude
		line /= far
		for index = 1, #about + (if near ~= about then #near else 0) do
			local plant = about[index] or near[index - #about]
			local off = plant.Position - from
			local along = off:Dot(line)
			if plant.Height > 0.5 and along > -2 and along < far + 1 then
				local high = (from + line * along - plant.Position):Dot(up) / plant.Height
				local aside = off - line * along
				aside -= up * aside:Dot(up)
				local wide = if plant.Height < 4 or high > 0.45 then 0.25 + plant.Height * 0.42 else 0.3 + plant.Height * 0.03
				if high < 1.05 and aside.Magnitude < wide then
					return true
				end
			end
		end
		return false
	end
	-- A place over the ground and over the water.
	local function clear(at: Vector3): Vector3
		local foot = ground:FindGround(at + up * 200, up * -500)
		if foot == nil then
			return at
		end
		local water = workspace:GetWaterAt(foot + up * 0.05)
		return at + up * math.max((foot - at):Dot(up) + (if water ~= nil then water.Depth else 0) + 1.6, 0)
	end
	local best, spot = -math.huge, eye
	local side = ahead:Cross(up).Unit
	for step = 0, 23 do
		local turn = math.rad(step * 15 + 7)
		local way = side * math.cos(turn) + ahead * math.sin(turn)
		local from = place + way * metres
		local foot = ground:FindGround(from + up * 40, up * -140)
		if wet or aloft or foot ~= nil and workspace:GetWaterAt(foot + up * 0.05) == nil then
			-- Under water level with it, and never in the bed.
			local at = if aloft then clear(from - up * metres * 0.35) elseif not wet then (foot :: Vector3) + up * low elseif foot ~= nil then from + up * math.max((foot - from):Dot(up) + 0.5, 0.1) else from
			-- Open ground between, the sun behind the eye, and a side view rather than a tail.
			local worth = way:Dot(PlanetFlight.Sunward) * 1.2 + math.abs(math.cos(turn)) * 0.6 + math.sin(turn) * 0.3
			local line = aim - at
			for part = 0.1, 0.9, 0.1 do
				local on = at + line * part
				local floor = ground:FindGround(on + up * 30, up * -60)
				if floor ~= nil and (on - floor):Dot(up) < 0.3 then
					worth -= 1
				end
			end
			near = if metres > 45 then plantsNear(at, 25) else about
			worth -= if hidden(at, aim) then 7 else 0
			-- The more of the group can be seen the better.
			for _, other in group do
				worth += if hidden(at, other + up * kind.Length * 0.6) then 0 else 5 / #group
			end
			if worth > best then
				best, spot = worth, at
			end
		end
	end
	aloftAt = if aloft then place else nil
	mode, speed = `{kind.Name} from {metres} m`, 0
	camera.CFrame = CFrame.lookAt(spot, aim, up)
	print(`Planet: {kind.Name}, {metres} m off, {life.Count} animals in {life.Groups} groups`)
	return true
end

-- Waits, and flies along with a bird that is in the air meanwhile.
local function stayWith(name: string, wait: number)
	local waited = 0
	while waited < wait do
		waited += task.wait()
		local before = aloftAt
		if before ~= nil and life ~= nil then
			local now = life:Nearest(before, name)
			if now ~= nil then
				camera.CFrame += now - before
				aloftAt = now
			end
		end
	end
end

-- What `Animal` and `From` ask for at the place that `View` names. The last line tells who takes the pictures in which
-- frame each view stands still.
local function showAnimals(biome: string)
	local wanted, from = script:GetAttribute("Animal"), script:GetAttribute("From")
	if wanted == nil or wanted == false then
		return
	end
	local name = if type(wanted) == "string" and wanted ~= "true" then wanted else biome
	for metres in string.gmatch(tostring(if from ~= nil then from else 25), "[%d%.]+") do
		local far = tonumber(metres) or 25
		if not showAnimal(name, far) then
			break
		end
		-- The land and the woods have to stand before anybody can look past them.
		local waited = 0
		task.wait(1)
		while camera.GroundChunksWaiting > 0 and waited < 12 do
			waited += task.wait()
		end
		task.wait(1)
		showAnimal(name, far)
		stayWith(name, 1)
		print(`Planet: still at {math.floor(lifeRuns * 60 + 0.5)}`)
		stayWith(name, 0.75)
	end
	print("Planet: that was all")
end

local view = script:GetAttribute("View")
local first = SIDES[2]
for _, side in SIDES do
	if side.Name == view then
		first = side
	end
end
showSide(first)
if view == "Map" then
	toggleMap()
end
for name, places in PlanetSystem.Places do
	for _, place in places do
		if view == `{name} {place.Name}` then
			task.spawn(travel, ground:FindFirstChild(name) :: TerrainPlanet, place)
		end
	end
end
if view == "Flight" then
	held = script:GetAttribute("Held") == true
	local from = script:GetAttribute("Second")
	fly(if type(from) == "number" then from else 0)
end
if view == "Fall" then
	while aurelia:GetClimateAt(aurelia:PointAt(0, 0, 0)) == nil do
		task.wait()
	end
	flyFree()
	fall = PlanetFall.new(camera, aurelia, heightAt)
end
for index, place in PlanetBiomes.Places do
	if place.Name == view then
		-- Its height comes from the land, which is there once the map is.
		local waited = 0
		while aurelia:GetClimateAt(aurelia:PointAt(0, 0, 0)) == nil and waited < 30 do
			waited += task.wait()
		end
		showBiome(index)
		showAnimals(place.Name)
	end
end
for index, weather in PlanetRain.Views do
	if weather.Name == view then
		local waited = 0
		while aurelia:GetClimateAt(aurelia:PointAt(0, 0, 0)) == nil and waited < 30 do
			waited += task.wait()
		end
		showWeather(index)
	end
end
for index, dive in PlanetSea.Dives do
	if dive.Name == view then
		local waited = 0
		while aurelia:GetClimateAt(aurelia:PointAt(0, 0, 0)) == nil and waited < 30 do
			waited += task.wait()
		end
		showDive(index)
		showAnimals(PlanetLife.Kinds.Water)
	end
end
