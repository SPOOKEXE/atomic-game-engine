--!strict
-- Views to look at a wide land from and one flight over it, for the camera script of any
-- demo with ground from `Terrain` and its sea at zero. Such a demo's own script hangs this
-- module under its `DemoCamera`, and that one calls `DemoViews.Show`.
--
-- Keys 1 to 9 go to a view and hold it, or the key that a view names. F flies the same way over the land in the same
-- time, whatever the machine. 0 goes back to your character, or without one to the first
-- view. Every change is printed, so a table of frame times can be read beside the log.
--
-- Attributes of the camera script choose what a run without a keyboard shows: `View` is the
-- name of a view, or "Flight". `Labels` set to false hides the line of names. `Name`,
-- `FieldOfView`, `NearPlaneZ` and `FarPlaneZ` are the camera's.
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")
local WorldStreamingService = game:GetService("WorldStreamingService")

local DemoViews = {}

-- Where the eye is and what it looks at, in metres from the world's zero. The height of
-- an eye is over the ground or the sea under it, that of an aim is over the sea. A view may have
-- a `Field` of view of its own, in degrees.
export type View = { Name: string, Eye: Vector3, Aim: Vector3, Key: Enum.KeyCode?, Field: number? }

local KEYS = {
	Enum.KeyCode.One,
	Enum.KeyCode.Two,
	Enum.KeyCode.Three,
	Enum.KeyCode.Four,
	Enum.KeyCode.Five,
	Enum.KeyCode.Six,
	Enum.KeyCode.Seven,
	Enum.KeyCode.Eight,
	Enum.KeyCode.Nine,
}

-- The world's zero in the numbers of now: it moves after whoever looks.
local zero = Vector3.zero
WorldStreamingService.OriginMoved:Connect(function(moved: Vector3)
	zero += moved
end)

local ground = workspace.Terrain

-- Such a place in the numbers of now, its height taken from the ground or the sea.
local function overGround(place: Vector3): Vector3
	local above = zero + Vector3.new(place.X, 4000, place.Z)
	local found = ground:FindGround(above, Vector3.new(0, -8000, 0))
	local height = if found ~= nil then math.max(found.Y, zero.Y) else zero.Y
	return Vector3.new(above.X, height + place.Y, above.Z)
end

-- Makes the camera, shows the view the attributes name and listens to the keys.
--
-- @param holder         The camera script, which has the attributes.
-- @param views          In the order of their keys. Those after the ninth name their own.
-- @param flight         Places it goes over, in the measure of an eye, two or more.
-- @param secondsBetween Seconds from each place to the next.
function DemoViews.Show(holder: Instance, views: { View }, flight: { Vector3 }, secondsBetween: number)
	local camera = Instance.new("Camera")
	local name = holder:GetAttribute("Name")
	camera.Name = if type(name) == "string" then name else "Camera"
	local fieldOfView = holder:GetAttribute("FieldOfView")
	if type(fieldOfView) == "number" then
		camera.FieldOfView = fieldOfView
	end
	local nearPlaneZ = holder:GetAttribute("NearPlaneZ")
	if type(nearPlaneZ) == "number" then
		camera.NearPlaneZ = nearPlaneZ
	end
	local farPlaneZ = holder:GetAttribute("FarPlaneZ")
	if type(farPlaneZ) == "number" then
		camera.FarPlaneZ = farPlaneZ
	end
	local usual = camera.FieldOfView
	camera.CameraSubject = nil
	camera.Parent = workspace

	local published = Instance.new("ObjectValue")
	published.Name = "PublishedCamera"
	published.Value = camera
	published.Parent = holder

	local label = Instance.new("TextLabel")
	label.Position = UDim2.fromOffset(12, 12)
	label.Size = UDim2.fromOffset(0, 24)
	label.AutomaticSize = Enum.AutomaticSize.X
	label.BackgroundColor3 = Color3.fromRGB(0, 0, 0)
	label.BorderSizePixel = 0
	label.TextColor3 = Color3.fromRGB(255, 255, 255)
	label.TextSize = 14

	local function say(what: string)
		local names = {}
		for index, view in views do
			local key = if view.Key == Enum.KeyCode.Zero then "0" elseif view.Key ~= nil then view.Key.Name else tostring(index)
			table.insert(names, if view.Name == what then `[{key} {view.Name}]` else `{key} {view.Name}`)
		end
		table.insert(names, if what == "Flight" then "[F Flight]" else "F Flight")
		label.Text = table.concat(names, "   ")
		print(`{camera.Name}: {what}`)
	end

	-- Seconds into the flight, or nil while a view or a character is followed.
	local flown: number? = nil
	-- The way of the flight from its first place on, whatever the zero is by now.
	local way: { Vector3 } = {}
	-- Whether somebody chose, so a character that arrives does not take the camera away.
	local chosen = false

	local function follow(cameraFrame: CFrame)
		camera.CameraSubject = nil
		camera.CameraType = Enum.CameraType.Scriptable
		camera.CFrame = cameraFrame
		workspace.CurrentCamera = camera
	end

	local function show(view: View)
		flown = nil
		camera.FieldOfView = view.Field or usual
		follow(CFrame.lookAt(overGround(view.Eye), zero + view.Aim))
		say(view.Name)
	end

	local function fly()
		table.clear(way)
		for _, place in flight do
			table.insert(way, overGround(place) - zero)
		end
		flown = 0
		camera.FieldOfView = usual
		say("Flight")
	end

	-- Where the flight is after so many seconds.
	local function along(seconds: number): Vector3
		local at = math.clamp(seconds / secondsBetween, 0, #way - 1.001)
		local index = math.floor(at)
		local t = at - index
		local a, b = way[math.max(index, 1)], way[index + 1]
		local c, d = way[math.min(index + 2, #way)], way[math.min(index + 3, #way)]
		return ((b * 2) + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * t ^ 2 + (b * 3 - a - c * 3 + d) * t ^ 3) * 0.5
	end

	local function human(): Humanoid?
		local player = Players.LocalPlayer :: Player?
		local character = if player ~= nil then player.Character else nil
		return if character ~= nil then character:FindFirstChildOfClass("Humanoid") :: Humanoid? else nil
	end

	local function walk()
		local body = human()
		if body == nil then
			return show(views[1])
		end
		flown = nil
		chosen = true
		-- The first body a camera follows is followed from as far as the camera is, so it
		-- goes behind this one before, wherever the last view was.
		local character = body.Parent
		local root = if character ~= nil then character:FindFirstChild("HumanoidRootPart") else nil
		if root ~= nil then
			local at = (root :: BasePart).CFrame
			camera.CFrame = CFrame.lookAt((at * CFrame.new(0, 4, 11)).Position, at.Position + Vector3.new(0, 1.5, 0))
		end
		camera.CameraSubject = body
		camera.CameraType = Enum.CameraType.Custom
		say("on foot")
	end

	local start = holder:GetAttribute("View")
	if start == "Flight" then
		chosen = true
		fly()
	else
		local first = views[1]
		for _, view in views do
			-- Underlines stand for the spaces a command line has no room for.
			if view.Name == start or type(start) == "string" and view.Name == string.gsub(start, "_", " ") then
				first = view
				chosen = true
			end
		end
		show(first)
	end

	if holder:GetAttribute("Labels") ~= false then
		task.spawn(function()
			local player = Players.LocalPlayer :: Player?
			local playerGui = if player ~= nil then player:WaitForChild("PlayerGui", 10) else nil
			if playerGui == nil then
				return
			end
			local screen = Instance.new("ScreenGui")
			screen.Name = "DemoViews"
			screen.Parent = playerGui
			label.Parent = screen
		end)
	end

	UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
		if processed then
			return
		end
		local wanted: View? = views[table.find(KEYS, input.KeyCode) or 0]
		for _, view in views do
			if view.Key == input.KeyCode then
				wanted = view
			end
		end
		if wanted ~= nil then
			chosen = true
			show(wanted)
		elseif input.KeyCode == Enum.KeyCode.F then
			chosen = true
			fly()
		elseif input.KeyCode == Enum.KeyCode.Zero then
			walk()
		end
	end)

	RunService.Heartbeat:Connect(function(deltaTime: number)
		if not chosen and human() ~= nil then
			walk()
		end
		local seconds = flown
		if seconds == nil then
			return
		end
		local last = (#way - 1) * secondsBetween
		-- It looks where it will be in a second and a half, a little down.
		local eye, ahead = along(seconds), along(math.min(seconds + 1.5, last))
		local level = (ahead - eye) * Vector3.new(1, 0.6, 1)
		if level.Magnitude > 0.5 then
			follow(CFrame.lookAt(zero + eye, zero + eye + level.Unit - Vector3.new(0, 0.08, 0)))
		end
		flown = seconds + deltaTime
		if seconds >= last then
			flown = nil
			print(`{camera.Name}: the flight is over`)
		end
	end)
end

return DemoViews
