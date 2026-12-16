--!strict
-- A hall of every look the engine ships as a shader, each on its own ball.
--
-- Press Play and walk between the plinths, or look on from the doorway. The rows
-- rise towards the back, so all of them show at once, and each plinth has the
-- name to write in `Material.Shader`.
--
--   * No `ShaderScript` is in this world: `engine.Burn` and the rest are the
--     engine's own, listed in Studio's Assets panel under the `engine` tab
--   * `SetMaterialParameter` sets the values a shader declares. Every one has
--     `size`, the part's radius in metres, which its pattern is drawn to
--   * The balls turn, which shows that a pattern belongs to its part
--
-- Run it:
--
--     client --script ShaderGallery.luau

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

-- Front row first. The last of each row stands on the right.
local ROWS: { { string } } = {
	{ "Outline", "Burn", "Tree", "Grass", "Rock", "Icicles", "Cloud" },
	{ "Droplets", "LiquidLevel", "Blob", "Bubblegum", "Sunrise", "Pearl", "Spectrum" },
	{ "KismetX", "KismetY", "Wireframe", "Hologram", "NeonGrid", "NeonOutline", "Charge" },
	{ "Smoke2D", "Smoke3D", "Fireflies", "Shimmer", "Rain", "SurfaceScatter", "VolumeScatter" },
	{ "Molly", "Patchwork", "MosaicDissolve", "StainedGlass", "FlowLines", "PanelScan", "Starfield" },
}

-- These are soft at the edges. With any Transparency they blend, and without it
-- they dither.
local SOFT = { Smoke2D = true, KismetX = true, KismetY = true, Fireflies = true, Hologram = true, Charge = true }

-- A shadow is the whole part's, whatever its shader leaves open, so the looks
-- with holes in them cast none.
local OPEN = { Smoke3D = true, LiquidLevel = true, Wireframe = true, Rain = true, SurfaceScatter = true, VolumeScatter = true }

local RADIUS = 2.4
local ACROSS = 8.5
local DEEP = 9.5
local FIRST_ROW = -14
local TURNS_A_SECOND = 0.04

Lighting.ClockTime = 10
Lighting.Brightness = 1.2
Lighting.Ambient = Color3.fromRGB(44, 44, 50)
Lighting.OutdoorAmbient = Color3.fromRGB(44, 44, 50)

local function Block(name: string, size: Vector3, at: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = at
	part.Color = colour
	part.Parent = workspace
	return part
end

local STONE = Color3.fromRGB(26, 26, 29)
local PLINTH = Color3.fromRGB(52, 52, 57)
Block("Floor", Vector3.new(76, 2, 84), Vector3.new(0, -1, -22), STONE)
Block("BackWall", Vector3.new(76, 30, 2), Vector3.new(0, 15, -63), STONE)

local spawn = Instance.new("SpawnLocation")
spawn.Anchored = true
spawn.Size = Vector3.new(8, 0.4, 8)
spawn.Position = Vector3.new(0, 0.2, 8)
spawn.Color = PLINTH
spawn.Parent = workspace

local balls: { Part } = {}
local places: { Vector3 } = {}

for row, names in ROWS do
	local height = 1.6 + (row - 1) * 3.4
	for column, name in names do
		local ground = Vector3.new((column - 4) * ACROSS, 0, FIRST_ROW - (row - 1) * DEEP)
		local plinth = Block(`{name}Plinth`, Vector3.new(5.2, height, 5.2), ground + Vector3.new(0, height / 2, 0), PLINTH)

		local ball = Instance.new("Part")
		ball.Name = name
		ball.Shape = Enum.PartType.Ball
		ball.Anchored = true
		ball.Size = Vector3.one * RADIUS * 2
		ball.Position = ground + Vector3.new(0, height + RADIUS + 0.5, 0)
		ball.Color = Color3.fromRGB(58, 58, 60)
		ball.Transparency = if SOFT[name] then 0.02 else 0
		ball.CastShadow = not (SOFT[name] or OPEN[name])

		local material = Instance.new("Material")
		material.Shader = "engine." .. name
		material.Parent = ball
		ball.Parent = workspace
		material:SetMaterialParameter("size", RADIUS)
		table.insert(balls, ball)
		table.insert(places, ball.Position)

		local sign = Instance.new("SurfaceGui")
		sign.Face = Enum.NormalId.Back
		sign.CanvasSize = Vector2.new(520, math.round(height * 100))
		sign.Parent = plinth
		local text = Instance.new("TextLabel")
		text.Size = UDim2.new(1, -24, 0, 78)
		text.Position = UDim2.fromOffset(12, 12)
		text.BackgroundTransparency = 1
		text.TextColor3 = Color3.new(1, 1, 1)
		-- As large as the name fits across the plinth.
		text.TextSize = math.min(72, math.floor(880 / #material.Shader))
		text.Text = material.Shader
		text.Parent = sign
	end
end

local turned = 0
RunService.Heartbeat:Connect(function(delta: number)
	turned += delta * TURNS_A_SECOND * math.pi * 2
	local turn = CFrame.Angles(0, turned, 0)
	for index, ball in balls do
		ball.CFrame = CFrame.new(places[index]) * turn
	end
end)

-- What a viewer without a character sees. The client companion hands this camera
-- to the character once one exists.
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "ShaderGalleryCamera")
eye:SetAttribute("FieldOfView", 50)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 25, 20), Vector3.new(0, 8, -28)))
