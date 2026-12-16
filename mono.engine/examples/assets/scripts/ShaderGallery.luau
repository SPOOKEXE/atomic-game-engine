--!strict
-- Every look the engine ships as a shader, each on a ball with its name under it.
--
-- `Material.Shader` selects one by name, with no `ShaderScript` in the world. The
-- same names are in Studio's Assets panel under the engine's own tab.
-- `SetMaterialParameter` sets the values a shader declares; every one of them has
-- `size`, the part's radius in metres, which its pattern is drawn to.
--
--     client --script ShaderGallery.luau

local Lighting = game:GetService("Lighting")

local NAMES = {
	{ "Outline", "Burn", "Tree", "Grass", "Smoke2D", "Smoke3D" },
	{ "Rock", "KismetX", "KismetY", "Molly", "LiquidLevel", "Droplets" },
	{ "Shimmer", "Cloud", "Blob", "Wireframe", "SurfaceScatter", "VolumeScatter" },
	{ "Fireflies", "Icicles", "Rain", "Hologram", "Charge", "NeonGrid" },
	{ "FlowLines", "Patchwork", "NeonOutline", "Spectrum", "MosaicDissolve", "Pearl" },
	{ "Bubblegum", "Sunrise", "Starfield", "PanelScan", "StainedGlass" },
}

-- These are soft at the edges. With any Transparency they blend, and without it
-- they dither.
local SOFT = { Smoke2D = true, KismetX = true, KismetY = true, Fireflies = true, Hologram = true, Charge = true }

local RADIUS = 1
local ACROSS = 3.1
local DOWN = 2.9

Lighting.ClockTime = 11
Lighting.Brightness = 1.2
Lighting.Ambient = Color3.fromRGB(48, 48, 54)
Lighting.OutdoorAmbient = Color3.fromRGB(48, 48, 54)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local camera = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
camera:SetAttribute("Name", "ShaderGalleryCamera")
camera:SetAttribute("FieldOfView", 40)
camera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 0, 27), Vector3.zero))

local wall = Instance.new("Part")
wall.Name = "Wall"
wall.Anchored = true
wall.Size = Vector3.new(60, 40, 1)
wall.Position = Vector3.new(0, 0, -5)
wall.Color = Color3.fromRGB(12, 12, 13)
wall.Parent = workspace

for row, names in NAMES do
	for column, name in names do
		local ball = Instance.new("Part")
		ball.Name = name
		ball.Shape = Enum.PartType.Ball
		ball.Anchored = true
		ball.Size = Vector3.one * RADIUS * 2
		ball.Position = Vector3.new((column - 3.5) * ACROSS, (3.5 - row) * DOWN + 0.2, 0)
		ball.Color = Color3.fromRGB(58, 58, 60)
		-- A shadow is the whole part's, whatever its shader leaves open.
		ball.CastShadow = false
		ball.Transparency = if SOFT[name] then 0.02 else 0

		local material = Instance.new("Material")
		material.Shader = "engine." .. name
		material.Parent = ball
		ball.Parent = workspace
		material:SetMaterialParameter("size", RADIUS)

		local label = Instance.new("BillboardGui")
		label.Size = UDim2.fromOffset(150, 20)
		label.StudsOffset = Vector3.new(0, -1.3, 0)
		label.AlwaysOnTop = true
		label.Parent = ball
		local text = Instance.new("TextLabel")
		text.Size = UDim2.fromScale(1, 1)
		text.BackgroundTransparency = 1
		text.TextColor3 = Color3.new(1, 1, 1)
		text.TextSize = 14
		text.Text = material.Shader
		text.Parent = label
	end
end
