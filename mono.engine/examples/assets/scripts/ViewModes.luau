--!strict
-- One small harbour town seen four ways. The camera changes and the world does not:
--
--   1  3D             a perspective camera
--   2  Orthographic   an isometric view: nothing gets smaller with distance
--   3  Pseudo 3D      an oblique camera: fronts keep their true shape, depth leans away
--   4  2D             an orthographic camera that looks straight at the fronts
--
-- Press 1 to 4 to choose. Until then the view changes every six seconds. The lenses
-- are in `client/DemoCameras/ViewModes.client.luau`.
--
-- The frame is the world's and not the camera's. The default one draws all four. To
-- see the frame made for flat games, which skips shadows and reflections, holds still
-- on whole pixels and sorts what is see-through, name it:
--
--     client --script ViewModes.luau
--     client --script ViewModes.luau --render-pipeline "Default 2D"

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 14.5
Lighting.Brightness = 1.1
Lighting.Ambient = Color3.fromRGB(58, 64, 78)
Lighting.OutdoorAmbient = Color3.fromRGB(66, 74, 92)

local sky = Instance.new("SkyboxCompute")
sky.Name = "HarbourSky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.ZenithColor = Color3.fromRGB(70, 116, 176)
sky.HorizonColor = Color3.fromRGB(184, 206, 222)
-- The haze over open water, which is all a view from above has behind the town.
sky.GroundColor = Color3.fromRGB(96, 134, 156)
sky.Parent = Lighting

local function block(name: string, size: Vector3, position: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.Position = position
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

-- The ground: a quay of planks on a stone wall, the water before it and a lawn behind.
for index = 0, 14 do
	local tone = if index % 2 == 0 then Color3.fromRGB(150, 116, 82) else Color3.fromRGB(132, 100, 70)
	block(`Plank{index}`, Vector3.new(2, 0.6, 6), Vector3.new(-14 + index * 2, -0.3, 1), tone)
end
block("QuayWall", Vector3.new(30, 4.4, 5.6), Vector3.new(0, -2.8, 1), Color3.fromRGB(92, 92, 96))
block("Lawn", Vector3.new(30, 0.6, 14), Vector3.new(0, -0.3, -9), Color3.fromRGB(104, 146, 84))
block("Earth", Vector3.new(30, 4.4, 13.6), Vector3.new(0, -2.8, -9), Color3.fromRGB(104, 82, 62))
block("Seabed", Vector3.new(30, 0.4, 8.2), Vector3.new(0, -4.8, 7.9), Color3.fromRGB(38, 66, 84))
local water = block("Water", Vector3.new(29.9, 3.85, 8.1), Vector3.new(0, -2.625, 7.9), Color3.fromRGB(52, 118, 156))
water.Transparency = 0.4
water.CastShadow = false

-- A house: a body, a flat roof with a lip, a door and two windows on its front.
local function house(name: string, x: number, z: number, width: number, height: number, colour: Color3)
	local depth = 3.6
	block(name, Vector3.new(width, height, depth), Vector3.new(x, height / 2, z), colour)
	block(`{name}Roof`, Vector3.new(width + 0.6, 0.4, depth + 0.6), Vector3.new(x, height + 0.2, z), Color3.fromRGB(96, 58, 52))
	local front = z + depth / 2
	block(`{name}Door`, Vector3.new(0.9, 1.7, 0.12), Vector3.new(x - width / 4, 0.85, front), Color3.fromRGB(70, 48, 36))
	for level = 1, math.floor(height / 2.4) do
		local pane = block(
			`{name}Window{level}`,
			Vector3.new(1, 0.9, 0.12),
			Vector3.new(x + width / 4, level * 2.2 - 0.6, front),
			Color3.fromRGB(255, 226, 150)
		)
		pane.EmissiveTint = Color3.fromRGB(255, 214, 130)
		pane.EmissiveStrength = 0.5
	end
end
house("Bakery", -10, -5, 4.4, 4.2, Color3.fromRGB(226, 190, 140))
house("Inn", -4.4, -5.6, 5, 6.6, Color3.fromRGB(188, 98, 82))
house("Chandler", 1.6, -5, 4.2, 4.6, Color3.fromRGB(110, 150, 168))
house("Loft", 8, -8.5, 6, 8.4, Color3.fromRGB(206, 200, 186))

-- Trees behind and between, each a trunk and two balls.
local function tree(index: number, x: number, z: number, size: number)
	block(`Trunk{index}`, Vector3.new(0.4, size, 0.4), Vector3.new(x, size / 2, z), Color3.fromRGB(92, 66, 48))
	for crown = 0, 1 do
		local width = size * (1.1 - crown * 0.35)
		local ball = block(
			`Crown{index}-{crown}`,
			Vector3.new(width, width, width),
			Vector3.new(x, size + crown * size * 0.45, z),
			Color3.fromRGB(70 + crown * 26, 124 + crown * 22, 66)
		)
		ball.Shape = Enum.PartType.Ball
	end
end
tree(1, -13, -8.5, 2.4)
tree(2, -7.2, -9.5, 2.8)
tree(3, -0.9, -10, 2.6)
tree(4, 4.2, -3.6, 1.7)
tree(5, 13, -4.6, 2.3)

-- Crates in steps, which show the depth of a view at once.
for step = 0, 3 do
	block(
		`Crate{step}`,
		Vector3.new(1.3, 1.3 * (step + 1), 1.3),
		Vector3.new(7 + step * 1.5, 0.65 * (step + 1), 0.4 - step * 0.9),
		Color3.fromRGB(210 - step * 24, 156 - step * 10, 84 + step * 26)
	)
end

-- A shop mirror that faces the quay, and lamps with their names on them.
local mirror = block("Mirror", Vector3.new(3, 3.4, 0.2), Vector3.new(13, 1.8, -0.6), Color3.new(1, 1, 1))
mirror.CastShadow = false
local reflection = Instance.new("SurfaceCamera")
reflection.Name = "Reflection"
reflection.SurfaceSize = Vector3.new(512, 580, 0)
reflection.Face = Enum.NormalId.Back
reflection.Parent = mirror
for index, x in { -12, -2, 5 } do
	block(`LampPost{index}`, Vector3.new(0.2, 3.4, 0.2), Vector3.new(x, 1.7, 3), Color3.fromRGB(44, 46, 54))
	local lamp = block(`Lamp{index}`, Vector3.new(0.7, 0.7, 0.7), Vector3.new(x, 3.6, 3), Color3.fromRGB(255, 208, 120))
	lamp.Shape = Enum.PartType.Ball
	lamp.EmissiveTint = Color3.fromRGB(255, 196, 96)
	lamp.EmissiveStrength = 1.6
end

-- A walker on the quay and a boat on the water, so each view has something that moves.
local walker = block("Walker", Vector3.new(0.9, 1.8, 0.7), Vector3.new(0, 0.9, 1.8), Color3.fromRGB(230, 74, 66))
local boat = block("Boat", Vector3.new(4, 0.9, 1.7), Vector3.new(0, -0.4, 7.4), Color3.fromRGB(236, 232, 220))
local sail = block("Sail", Vector3.new(1.9, 3, 0.1), Vector3.new(0, 1.7, 7.4), Color3.fromRGB(244, 122, 70))

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "ViewModesCamera")
-- The view to begin with, 1 to 4. A picture of one view sets `Hold` as well.
demoCamera:SetAttribute("Start", 1)
demoCamera:SetAttribute("Hold", false)

local elapsed = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += math.clamp(deltaTime, 0, 0.1)
	walker.Position = Vector3.new(math.sin(elapsed * 0.5) * 9, 0.9 + math.abs(math.sin(elapsed * 5)) * 0.15, 1.8)
	local drift = math.sin(elapsed * 0.22) * 8
	boat.Position = Vector3.new(drift, -0.4, 7.4)
	sail.Position = Vector3.new(drift + 0.3, 1.5, 7.4)
end)
