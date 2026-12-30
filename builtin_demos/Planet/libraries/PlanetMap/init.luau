--!strict
-- The map: every body as it stands in space now, a globe of one of them to turn about, and places to go to.
--
-- A click on a body picks it. The globe turns with a drag, and a click on it or on a name goes there. While a journey is
-- got ready the map stays open and shows the view from there with what of its ground there is.
--
-- The pictures are of the world itself, one `RenderCamera` for each. They are drawn while they change and until all of
-- their ground is there, and after that they cost nothing.
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local PlanetTravel = require(script.Parent.PlanetTravel)

local PlanetMap = {}

type Place = PlanetTravel.Place
export type Row = {
	Body: TerrainPlanet,
	Places: { Place },
}
type Picture = {
	Row: Row,
	Camera: RenderCamera,
	-- Where its eye is, in degrees.
	Latitude: number,
	Longitude: number,
	-- Whether it has to be drawn again.
	Stale: boolean,
}

local BLACK, PANEL, LINE = Color3.new(0, 0, 0), Color3.fromRGB(10, 10, 10), Color3.fromRGB(31, 31, 35)
local TEXT, MUTED, ACCENT = Color3.new(1, 1, 1), Color3.fromRGB(161, 161, 170), Color3.fromRGB(255, 160, 60)
local SIDE, THUMB, ROW = 268, 36, 20
-- The eye of a picture stands this many radii from the middle, and a body fills nine tenths of the picture.
local AWAY = 3.5
local FIELD = 2 * math.asin(1 / AWAY) / 0.9
local EDGE = math.tan(FIELD / 2)
-- Where a click goes to: metres over the ground, and how steeply it looks down.
local OVER, DOWN = 400, -12

local function make(class: string, parent: Instance?, properties: { [string]: any }): any
	local made = (Instance :: any).new(class)
	if made:IsA("GuiObject") then
		made.BorderSizePixel = 0
		made.BackgroundColor3 = PANEL
		if class ~= "Frame" then
			made.BackgroundTransparency = 1
		end
		if made:IsA("TextLabel") or made:IsA("TextButton") then
			made.TextColor3, made.TextSize, made.Text = TEXT, 12, ""
			made.TextXAlignment = Enum.TextXAlignment.Left
		end
		if made:IsA("GuiButton") then
			made.AutoButtonColor = false
		end
	end
	for key, value in properties do
		made[key] = value
	end
	made.Parent = parent
	return made
end

-- The way from the middle of a body to a latitude and a longitude, as `TerrainPlanet:PointAt` has them.
local function wayOf(latitude: number, longitude: number): Vector3
	local up, round = math.rad(latitude), math.rad(longitude)
	return Vector3.new(math.cos(up) * math.sin(round), math.sin(up), math.cos(up) * math.cos(round))
end

local function degrees(latitude: number, longitude: number): string
	return string.format("%.1f %s %.1f %s", math.abs(latitude), if latitude < 0 then "S" else "N", math.abs(longitude), if longitude < 0 then "W" else "E")
end

local function degreesOf(way: Vector3): (number, number)
	return math.deg(math.asin(math.clamp(way.Y, -1, 1))), math.deg(math.atan2(way.X, way.Z))
end

-- Right and up in the picture of an eye that looks at the middle from a way.
local function axes(way: Vector3): (Vector3, Vector3)
	local right = Vector3.yAxis:Cross(way).Unit
	return right, way:Cross(right)
end

-- Where a place of the ball is in such a picture, from -1 to 1 each way and up, or nil on the far side.
function PlanetMap.Seen(eye: Vector3, way: Vector3): Vector2?
	if way:Dot(eye) < 1 / AWAY then
		return nil
	end
	local right, up = axes(eye)
	local off = way - eye * AWAY
	return Vector2.new(off:Dot(right), off:Dot(up)) / (-off:Dot(eye) * EDGE)
end

-- The way of the ball that such a place of the picture shows, or nil beside the ball.
function PlanetMap.Under(eye: Vector3, at: Vector2): Vector3?
	local right, up = axes(eye)
	local ray = (right * at.X * EDGE + up * at.Y * EDGE - eye).Unit
	local along = -ray:Dot(eye) * AWAY
	local inside = along * along - AWAY * AWAY + 1
	return if inside < 0 then nil else (eye * AWAY + ray * (along - math.sqrt(inside))).Unit
end

-- Makes the map, closed. `Go` is called with a body and a place, and `Sun` says which way the light comes from.
function PlanetMap.new(ground: Terrain, rows: { Row }, sun: () -> Vector3, go: (TerrainPlanet, Place) -> ())
	local map = { Open = false }
	local screen = make("ScreenGui", nil, { Name = "PlanetMap", ResetOnSpawn = false, Enabled = false, DisplayOrder = 20, IgnoreGuiInset = true })
	local back = make("Frame", screen, { Size = UDim2.fromScale(1, 1), BackgroundColor3 = BLACK, Active = true })
	local list = make("Frame", back, { Size = UDim2.new(0, SIDE, 1, 0) })
	make("Frame", back, { Position = UDim2.fromOffset(SIDE, 0), Size = UDim2.new(0, 1, 1, 0), BackgroundColor3 = LINE })
	local globe = make("ImageLabel", back, { Name = "Globe", AnchorPoint = Vector2.new(0.5, 0.5), Position = UDim2.new(0.5, SIDE / 2, 0.5, 0) })
	local dots = make("Frame", globe, { Name = "Dots", Size = UDim2.fromScale(1, 1), BackgroundTransparency = 1 })
	local told = make("TextLabel", back, { Name = "Told", Position = UDim2.fromOffset(SIDE + 12, 10), Size = UDim2.new(1, -SIDE - 24, 0, 16), TextColor3 = MUTED })
	local view = make("ImageLabel", back, { Name = "View", AnchorPoint = Vector2.new(1, 1), Position = UDim2.new(1, -12, 1, -12), Size = UDim2.fromOffset(480, 270), Visible = false, BorderSizePixel = 1, BorderColor3 = LINE, BackgroundColor3 = BLACK, BackgroundTransparency = 0 })

	local shown: Picture? = nil
	local pictures: { Picture } = {}
	-- Whether the click that is under way went to a name on the globe.
	local chosen = false

	local function picture(row: Row, pixels: number): Picture
		local camera = Instance.new("RenderCamera")
		camera.Name = `Map of {row.Body.Name}`
		camera.CameraType = Enum.CameraType.Scriptable
		camera.FieldOfView = math.deg(FIELD)
		-- Just round the body, for sixty thousand kilometres from the origin little of a depth is exact.
		camera.NearPlaneZ, camera.FarPlaneZ = row.Body.Radius, row.Body.Radius * 8
		camera.ImageWidth, camera.ImageHeight = pixels, pixels
		camera.AutoRender = false
		-- A bit off the light, so that the edge of the night is in the picture.
		local latitude, longitude = degreesOf(sun())
		return { Row = row, Camera = camera, Latitude = math.clamp(latitude * 0.5, -50, 50), Longitude = longitude - 38, Stale = true }
	end

	local function aim(one: Picture)
		local body = one.Row.Body
		local eye = body:PointAt(one.Latitude, one.Longitude, body.Radius * (AWAY - 1))
		one.Camera.CFrame = CFrame.lookAlong(eye, -wayOf(one.Latitude, one.Longitude), Vector3.yAxis)
	end

	local function mark()
		local at = shown
		if at == nil then
			return
		end
		local eye = wayOf(at.Latitude, at.Longitude)
		for index, dot in dots:GetChildren() do
			local place = at.Row.Places[index]
			local seen = PlanetMap.Seen(eye, wayOf(place.Latitude, place.Longitude))
			dot.Visible = seen ~= nil
			if seen ~= nil then
				dot.Position = UDim2.fromScale(0.5 + seen.X / 2, 0.5 - seen.Y / 2)
			end
		end
	end

	local function describe(row: Row): string
		local body = row.Body
		return `{body.Name}   {if body.Radius >= 10000 then string.format("%.0f km", body.Radius / 1000) else string.format("%.0f m", body.Radius)} radius   {string.format("%.1f", body.Gravity)} m/s² pull   drag turns it, a click goes there`
	end

	local places = make("Frame", list, { Name = "Places", Position = UDim2.fromOffset(0, #rows * (THUMB + 1) + 9), Size = UDim2.new(1, 0, 0, 0), BackgroundTransparency = 1 })
	local names: { any } = {}

	local function show(row: Row)
		local before = shown
		if before ~= nil then
			before.Camera:Destroy()
		end
		local made = picture(row, 900)
		shown = made
		globe.Image = made.Camera.ContentId
		made.Camera.Parent = workspace
		told.Text = describe(row)
		for index, name in names do
			name.TextColor3 = if rows[index] == row then ACCENT else TEXT
		end
		places:ClearAllChildren()
		dots:ClearAllChildren()
		for index, place in row.Places do
			local name = make("TextButton", places, { Name = place.Name, Position = UDim2.fromOffset(12, (index - 1) * ROW), Size = UDim2.new(1, -24, 0, ROW), Text = place.Name })
			make("TextLabel", name, {
				Size = UDim2.fromScale(1, 1),
				TextXAlignment = Enum.TextXAlignment.Right,
				TextColor3 = MUTED,
				Font = Enum.Font.Code,
				Text = degrees(place.Latitude, place.Longitude),
			})
			name.MouseEnter:Connect(function()
				name.TextColor3 = ACCENT
			end)
			name.MouseLeave:Connect(function()
				name.TextColor3 = TEXT
			end)
			name.MouseButton1Click:Connect(function()
				go(row.Body, place)
			end)
			local dot = make("Frame", dots, { Name = place.Name, AnchorPoint = Vector2.new(0.5, 0.5), Size = UDim2.fromOffset(5, 5), BackgroundColor3 = ACCENT })
			local label = make("TextButton", dot, { Position = UDim2.fromOffset(9, -6), Size = UDim2.fromOffset(#place.Name * 7, 16), Text = place.Name, TextStrokeTransparency = 0.3, TextStrokeColor3 = BLACK })
			label.MouseButton1Click:Connect(function()
				chosen = true
				go(row.Body, place)
			end)
		end
		mark()
	end

	for index, row in rows do
		local line = make("TextButton", list, { Name = row.Body.Name, Position = UDim2.fromOffset(0, (index - 1) * (THUMB + 1)), Size = UDim2.new(1, 0, 0, THUMB) })
		local small = make("ImageLabel", line, { Position = UDim2.fromOffset(12, 0), Size = UDim2.fromOffset(THUMB, THUMB) })
		names[index] = make("TextLabel", line, { Position = UDim2.fromOffset(THUMB + 24, 0), Size = UDim2.new(1, -THUMB - 24, 1, 0), Text = row.Body.Name })
		make("Frame", line, { Position = UDim2.new(0, 0, 1, 0), Size = UDim2.new(1, 0, 0, 1), BackgroundColor3 = LINE })
		local made = picture(row, 128)
		small.Image = made.Camera.ContentId
		pictures[index] = made
		line.MouseButton1Click:Connect(function()
			show(row)
		end)
	end

	-- Opens it at a body, or closes it.
	function map.Show(body: TerrainPlanet?)
		map.Open = body ~= nil
		screen.Enabled = map.Open
		if body == nil then
			view.Visible = false
			for _, one in pictures do
				(one.Camera :: any).Parent = nil
			end
			local at = shown
			if at ~= nil then
				at.Camera:Destroy()
				shown = nil
			end
			return
		end
		for index, row in rows do
			local fresh = picture(row, 128)
			fresh.Camera:Destroy()
			pictures[index].Latitude, pictures[index].Longitude, pictures[index].Stale = fresh.Latitude, fresh.Longitude, true
			if row.Body == body then
				show(row)
			end
		end
	end

	-- What the scout of a journey sees, and how much of its ground is there.
	function map.Tell(scout: RenderCamera?, name: string, seconds: number)
		view.Visible = scout ~= nil
		if scout ~= nil then
			view.Image = scout.ContentId
			told.Text = string.format("%s   %d chunks there, %d to come   %.1f s", name, scout.GroundChunks, scout.GroundChunksWaiting, seconds)
		else
			local at = shown
			told.Text = if at ~= nil then describe(at.Row) else ""
		end
	end

	-- --- what the pointer does -------------------------------------------------

	local pressed: Vector2? = nil
	local moved = 0

	local function onGlobe(at: Vector2): Vector2
		local from = (at - globe.AbsolutePosition) * (2 / globe.AbsoluteSize.X)
		return Vector2.new(from.X - 1, 1 - from.Y)
	end

	UserInputService.InputBegan:Connect(function(input: InputObject)
		if map.Open and input.UserInputType == Enum.UserInputType.MouseButton1 then
			local at = Vector2.new(input.Position.X, input.Position.Y)
			local on = onGlobe(at)
			if math.max(math.abs(on.X), math.abs(on.Y)) <= 1 then
				pressed, moved, chosen = at, 0, false
			end
		end
	end)
	-- Every frame, for `InputChanged` hears only of what moved in the frame of a tick.
	local function drag()
		local from, at = pressed, shown
		if from == nil or at == nil then
			return
		end
		local to = UserInputService:GetMouseLocation()
		local by = to - from
		if by.Magnitude == 0 then
			return
		end
		pressed, moved = to, moved + by.Magnitude
		-- The ground keeps under the pointer in the middle of the globe.
		local turn = math.deg((AWAY - 1) * EDGE * 2 / globe.AbsoluteSize.X)
		at.Longitude -= by.X * turn / math.max(math.cos(math.rad(at.Latitude)), 0.2)
		at.Latitude = math.clamp(at.Latitude + by.Y * turn, -85, 85)
		at.Stale = true
		mark()
	end
	UserInputService.InputEnded:Connect(function(input: InputObject)
		local from, at = pressed, shown
		if from == nil or input.UserInputType ~= Enum.UserInputType.MouseButton1 then
			return
		end
		pressed = nil
		local way = if at == nil or moved > 4 then nil else PlanetMap.Under(wayOf(at.Latitude, at.Longitude), onGlobe(from))
		-- A name under the pointer hears of the click as well, and a moment later.
		task.wait()
		if at ~= nil and way ~= nil and not chosen then
			local latitude, longitude = degreesOf(way)
			local body = at.Row.Body
			go(body, { Name = degrees(latitude, longitude), Latitude = latitude, Longitude = longitude, Over = math.min(OVER, body.Radius * 0.4), Heading = 0, Pitch = DOWN })
		end
	end)

	-- One picture asks at a time, the globe first, so opening the map does not make eight bodies in one frame.
	local since = 0
	RunService.Heartbeat:Connect(function(delta: number)
		if not map.Open then
			return
		end
		drag()
		local room = back.AbsoluteSize
		local side = math.min(room.X - SIDE, room.Y) - 24
		globe.Size = UDim2.fromOffset(side, side)
		since += delta
		local queue: { Picture } = {}
		if shown ~= nil then
			table.insert(queue, shown :: Picture)
		end
		for _, one in pictures do
			table.insert(queue, one)
		end
		for _, one in queue do
			local camera = one.Camera
			if one.Stale then
				camera.Parent = workspace
				aim(one)
				camera:Render()
				one.Stale = false
				since = 0
				return
			elseif not camera.GroundReady then
				if since > 0.1 then
					since = 0
					aim(one)
					camera:Render()
				end
				return
			end
		end
	end)

	screen.Parent = (Players.LocalPlayer :: Player):WaitForChild("PlayerGui", 10)
	return map
end

return PlanetMap
