--!strict
-- The eye over Aurelia, and what a person reads there.
--
-- Keys: F flies from space down to the ground, along it and out again, always the same way in the same time. Space
-- stops the flight where it is and lets it go on. 1 to 8 look at the ball from its eight sides, N to NW. 0 stands
-- on the ground below the eye.
--
-- Attributes: `View` is "Flight", or a side such as "NE". `Second` is where the flight begins, and `Held` true stops
-- it there. `Labels` set to false hides the lines of text.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local PlanetFlight = require((script :: any).PlanetFlight)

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

local mode = "" -- "Flight", the name of a side, or "On foot"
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

local function showSide(side: Side)
	mode, speed = side.Name, 0
	takeCamera(40)
	-- From two and a half radii up the whole ball is in the picture.
	local eye = aurelia:PointAt(side.Latitude, side.Longitude, radius * 2.5)
	local up = workspace:GetUpAt(eye)
	local north = if math.abs(side.Latitude) == 90 then Vector3.zAxis else Vector3.yAxis
	camera.CFrame = CFrame.lookAt(eye, eye - up, north)
	print(`Planet: side {side.Name}`)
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
	takeCamera(60)
	showFlight()
	print("Planet: flight")
end

local function stand()
	local eye = camera.CFrame.Position
	local way = (eye - aurelia:PointAt(0, 0, -radius)).Unit
	mode, speed = "On foot", 0
	local player = Players.LocalPlayer :: Player
	local before = player.Character
	walk:FireServer(math.deg(math.asin(math.clamp(way.Y, -1, 1))), math.deg(math.atan2(way.X, way.Z)))
	local waited = 0
	while (player.Character == before or player.Character == nil) and waited < 10 do
		waited += task.wait()
	end
	local character = player.Character
	local body = if character ~= nil then character:WaitForChild("Humanoid", 10) :: Humanoid? else nil
	if body ~= nil and mode == "On foot" then
		camera.FieldOfView = 66
		camera.CameraSubject = body
		camera.CameraType = Enum.CameraType.Custom
		print("Planet: on foot")
	end
end

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed then
		return
	end
	if input.KeyCode == Enum.KeyCode.F then
		held = false
		fly(0)
	elseif input.KeyCode == Enum.KeyCode.Space and mode == "Flight" then
		held = not held
	elseif input.KeyCode == Enum.KeyCode.Zero and mode ~= "On foot" then
		stand()
	else
		for _, side in SIDES do
			if side.Key == input.KeyCode then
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
	return if length >= 10000 then string.format("%.0f km", length / 1000) elseif length >= 1000 then string.format("%.2f km", length / 1000) else string.format("%.0f m", length)
end

local since, frames, worst = 0, 0, 0
local function tell(delta: number)
	since, frames, worst = since + delta, frames + 1, math.max(worst, delta)
	if since < 0.25 then
		return
	end
	local eye = camera.CFrame.Position
	local altitude = aurelia:GetAltitudeAt(eye)
	local way = (eye - aurelia:PointAt(0, 0, -radius)).Unit
	local latitude, longitude = math.deg(math.asin(math.clamp(way.Y, -1, 1))), math.deg(math.atan2(way.X, way.Z))
	local over = if altitude < 100000 then altitude - heightAt(latitude, longitude) else altitude
	local where = string.format("%.2f %s  %.2f %s", math.abs(latitude), if latitude < 0 then "S" else "N", math.abs(longitude), if longitude < 0 then "W" else "E")
	reading.Text = `{metres(over)} over the ground   {metres(speed)}/s   {where}   {string.format("%.1f ms, worst %.1f", since / frames * 1000, worst * 1000)}\n`
		.. `F fly from space   Space stop   1 to 8 sides   0 on foot   [{mode}{if held then ", stopped" else ""}]`
	since, frames, worst = 0, 0, 0
end

if script:GetAttribute("Labels") ~= false then
	task.spawn(function()
		local screen = Instance.new("ScreenGui")
		screen.Name = "PlanetReadings"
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
	end
	if reading.Parent ~= nil then
		tell(delta)
	end
end)

local view = script:GetAttribute("View")
local first = SIDES[2]
for _, side in SIDES do
	if side.Name == view then
		first = side
	end
end
showSide(first)
if view == "Flight" then
	held = script:GetAttribute("Held") == true
	local from = script:GetAttribute("Second")
	fly(if type(from) == "number" then from else 0)
end
