--!strict
-- The views of BouncedLight.luau, the ball that rolls through its rooms, and a panel that lights the
-- same rooms in five ways. R goes back and forth between the baked light and the traced one.
local DemoViews = require((script :: any).DemoViews)
local Widgets = require((script :: any).DemoPanel)

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

-- The height of an eye is over the ground, in metres.
local VIEWS = {
	{ Name = "Room", Eye = Vector3.new(0.9, 1.7, 0.6), Aim = Vector3.new(-6, 0.9, -1.6) },
	{ Name = "Window", Eye = Vector3.new(-1.2, 1.7, -3), Aim = Vector3.new(-4.4, 0.6, 4) },
	{ Name = "Way", Eye = Vector3.new(-3.6, 1.6, -2.3), Aim = Vector3.new(6, 1.2, -1.8) },
	{ Name = "Back room", Eye = Vector3.new(2.4, 1.7, -3.4), Aim = Vector3.new(5.6, 0.8, 2.6) },
	{ Name = "Garden", Eye = Vector3.new(-3, 1.8, 12), Aim = Vector3.new(-1.6, 1.3, 0) },
}
local FLIGHT = {
	Vector3.new(4, 1.8, 12),
	Vector3.new(0.3, 1.7, 7),
	Vector3.new(0.2, 1.7, 2),
	Vector3.new(-1.4, 1.7, -1.6),
	Vector3.new(0.6, 1.7, -2.2),
	Vector3.new(3, 1.7, -2),
	Vector3.new(3.4, 1.7, 0.4),
}
DemoViews.Show(script, VIEWS, FLIGHT, 2.5)

-- The ball rolls this way and back. It is made here, so no bake has it standing in its light.
local WAY = {
	Vector3.new(0.25, 0.35, 8),
	Vector3.new(0.25, 0.35, 1),
	Vector3.new(-1.2, 0.35, -2.1),
	Vector3.new(4, 0.35, -2.1),
	Vector3.new(4, 0.35, 0.6),
}
local SPEED = 1.1
local ball = Instance.new("Part")
ball.Name = "Ball"
ball.Shape = Enum.PartType.Ball
ball.Size = Vector3.one * 0.7
ball.Color = Color3.fromRGB(230, 230, 230)
ball.Anchored = true
ball.CanCollide = false
ball.Parent = workspace

local length = 0
for index = 2, #WAY do
	length += (WAY[index] - WAY[index - 1]).Magnitude
end
local function PlaceAt(away: number): Vector3
	for index = 2, #WAY do
		local leg = WAY[index] - WAY[index - 1]
		if away <= leg.Magnitude then return WAY[index - 1] + leg.Unit * away end
		away -= leg.Magnitude
	end
	return WAY[#WAY]
end
local gone = 0
RunService.RenderStepped:Connect(function(step: number)
	gone = (gone + step * SPEED) % (length * 2)
	ball.Position = PlaceAt(if gone > length then length * 2 - gone else gone)
end)

local WORLD = Enum.RenderingProfile.WorldSetting

type Way = { Name: string, Hint: string, Profile: Enum.RenderingProfile, Picture: Enum.BouncedLightQuality, Probes: boolean }
local OFF, HALF = Enum.BouncedLightQuality.Off, Enum.BouncedLightQuality.Half
local WAYS: { Way } = {
	{ Name = "Flat", Hint = "One even light, indoors and out.", Profile = WORLD, Picture = OFF, Probes = false },
	{ Name = "Picture only", Hint = "Light off what is in view.", Profile = WORLD, Picture = HALF, Probes = false },
	{ Name = "Baked", Hint = "Probes and light off the picture.", Profile = WORLD, Picture = HALF, Probes = true },
	{
		Name = "Ray traced",
		Hint = "Flat at first, until its shaders are built.",
		Profile = Enum.RenderingProfile.RayTracedQuality,
		Picture = OFF,
		Probes = false,
	},
	{
		Name = "Path traced",
		Hint = "Flat at first too. The one to match.",
		Profile = Enum.RenderingProfile.PathTraced,
		Picture = OFF,
		Probes = false,
	},
}
local BAKED, TRACED = "Baked", "Ray traced"

Widgets.ForTouch(UserInputService.TouchEnabled)
local screen = Instance.new("ScreenGui")
screen.Name = "LightPanel"
screen.ResetOnSpawn = false
local panel = Instance.new("Frame")
panel.Name = "Panel"
-- The pointer stops here, so a click on the panel does not turn the camera.
panel.Active = true
panel.AnchorPoint = Vector2.new(1, 0)
panel.Position = UDim2.new(1, -8, 0, 8)
panel.Size = UDim2.fromOffset(232, 0)
panel.AutomaticSize = Enum.AutomaticSize.Y
panel.BackgroundColor3 = Widgets.BACK
panel.BorderColor3 = Widgets.LINE
panel.BorderSizePixel = 1
panel.Parent = screen
Widgets.Stack(panel)

-- A line of text of the panel's width.
local function Line(name: string, text: string, size: number, colour: Color3): TextLabel
	local label = Widgets.Label(panel, "", size, colour)
	label.Name = name
	label.Size = UDim2.new(1, 0, 0, Widgets.ROW)
	label.Text = "  " .. text
	return label
end
Line("Title", "Light", 14, Widgets.TEXT).Font = Enum.Font.Bold

local names = {}
for index, way in WAYS do
	names[index] = way.Name
end
local toggle = game:GetService("ReplicatedStorage"):WaitForChild("ShowProbes", 10) :: RemoteEvent?
local shown = ""
local Show: (name: string) -> ()
local grid = Widgets.Grid(panel, "Ways", names, 1, function(name: string)
	Show(name)
end)
local hint = Line("Hint", "", 12, Widgets.MUTED)
Line("Keys", "R: baked or ray traced", 12, Widgets.MUTED)

function Show(name: string)
	for _, way in WAYS do
		if way.Name ~= name then continue end
		shown = name
		Lighting.RenderingProfile = way.Profile
		Lighting.BouncedLight = way.Picture
		local asks = toggle
		if asks ~= nil then asks:FireServer(way.Probes) end
		grid.Show(name, true)
		hint.Text = "  " .. way.Hint
	end
end
local first = script:GetAttribute("Light")
Show(BAKED)
if type(first) == "string" then Show(first) end
screen.Parent = (game:GetService("Players").LocalPlayer :: any):WaitForChild("PlayerGui")

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if not processed and input.KeyCode == Enum.KeyCode.R then Show(if shown == BAKED then TRACED else BAKED) end
end)
