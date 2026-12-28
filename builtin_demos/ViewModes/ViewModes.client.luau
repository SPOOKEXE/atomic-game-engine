--!strict
-- The four lenses of `ViewModes.luau`. Only properties of one camera change.

local Players = game:GetService("Players")
local UserInputService = game:GetService("UserInputService")
local RunService = game:GetService("RunService")

local camera = Instance.new("Camera")
local name = script:GetAttribute("Name")
camera.Name = if typeof(name) == "string" then name else "Camera"
camera.FarPlaneZ = 400
camera.CameraSubject = nil
camera.Parent = workspace

local MIDDLE = Vector3.new(0, 2.4, -2)

type View = { Name: string, Look: (camera: Camera) -> () }
local VIEWS: { View } = {
	{
		Name = "3D",
		Look = function(lens: Camera)
			lens.Projection = Enum.CameraProjection.Perspective
			lens.FieldOfView = 42
			lens.CFrame = CFrame.lookAt(Vector3.new(13, 12, 24), MIDDLE)
		end,
	},
	{
		Name = "Orthographic",
		Look = function(lens: Camera)
			lens.Projection = Enum.CameraProjection.Orthographic
			lens.OrthographicSize = 22
			-- Equal parts right, up and back is the isometric angle.
			lens.CFrame = CFrame.lookAt(MIDDLE + Vector3.new(30, 30, 30), MIDDLE)
		end,
	},
	{
		Name = "Pseudo 3D",
		Look = function(lens: Camera)
			lens.Projection = Enum.CameraProjection.Oblique
			lens.OrthographicSize = 19
			lens.ObliqueAngle = 50
			lens.ObliqueDepth = 0.5
			-- The quay, 32 metres ahead, does not lean.
			lens.ObliqueDistance = 32
			lens.CFrame = CFrame.lookAt(Vector3.new(1.5, 6, 32), Vector3.new(1.5, 6, 0))
		end,
	},
	{
		Name = "2D",
		Look = function(lens: Camera)
			lens.Projection = Enum.CameraProjection.Orthographic
			lens.OrthographicSize = 17
			lens.CFrame = CFrame.lookAt(Vector3.new(0, 5, 32), Vector3.new(0, 5, 0))
		end,
	},
}
local KEYS = { Enum.KeyCode.One, Enum.KeyCode.Two, Enum.KeyCode.Three, Enum.KeyCode.Four }

local start = script:GetAttribute("Start")
local current = if typeof(start) == "number" then math.clamp(start, 1, #VIEWS) else 1
local held = script:GetAttribute("Hold") == true
local shown = 0

-- Which key gives which view, with the one on screen in brackets.
local label = Instance.new("TextLabel")
label.Position = UDim2.fromOffset(12, 12)
label.Size = UDim2.fromOffset(560, 28)
label.BackgroundColor3 = Color3.fromRGB(0, 0, 0)
label.BorderSizePixel = 0
label.TextColor3 = Color3.fromRGB(255, 255, 255)
label.TextSize = 16

local function show(index: number)
	current = index
	shown = 0
	local names = {}
	for key, view in VIEWS do
		table.insert(names, if key == index then `[{key} {view.Name}]` else `{key} {view.Name}`)
	end
	label.Text = table.concat(names, "    ")
	VIEWS[index].Look(camera)
	print(`ViewModes: {VIEWS[index].Name}`)
end
show(current)
workspace.CurrentCamera = camera

local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script

task.spawn(function()
	local player = Players.LocalPlayer :: Player?
	local playerGui = if player ~= nil then player:WaitForChild("PlayerGui", 10) else nil
	if playerGui == nil then
		return
	end
	local screen = Instance.new("ScreenGui")
	screen.Name = "ViewModes"
	screen.Parent = playerGui
	label.Parent = screen
end)

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	local index = table.find(KEYS, input.KeyCode)
	if processed or index == nil then
		return
	end
	held = true
	show(index)
end)

RunService.Heartbeat:Connect(function(deltaTime: number)
	if held then
		return
	end
	shown += deltaTime
	if shown >= 6 then
		show(current % #VIEWS + 1)
	end
end)
