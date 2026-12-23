--!strict
-- A corridor between two mirrors that face each other, with a monitor on its wall
-- that films itself. How deep, how sharp and how dear the views inside the picture
-- are is written in the frame, `RecursionHall.pipeline`, and not in this script:
--
--   - `reflections` states the mirrors: 3 levels, each 0.7 of the size of the one
--     that shows it, and 1.5 megapixels a frame for all of them together;
--   - `geometry` states the render cameras: 0.75 of their size, 0.2 megapixels a
--     frame, drawn with the frame named `feed`, which has no shadows, no weather and
--     no mirrors.
--
-- Open the set in Studio, change a number and the picture and the times by depth
-- change with it. The monitor shows its own last picture, so it goes one level
-- deeper every time it draws.
--
-- Run it:
--
--     client --script RecursionHall.luau --render-pipeline RecursionHall.pipeline

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 14
Lighting.Brightness = 1.0
Lighting.Ambient = Color3.fromRGB(70, 74, 86)
Lighting.OutdoorAmbient = Color3.fromRGB(90, 96, 112)

local sky = Instance.new("SkyboxCompute")
sky.Name = "HallSky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.ZenithColor = Color3.fromRGB(34, 48, 84)
sky.HorizonColor = Color3.fromRGB(120, 138, 170)
sky.Parent = Lighting

local WIDTH = 16
local HEIGHT = 9
local LENGTH = 26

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

-- A floor of two tones, so each level of reflection can be counted along it.
for index = 0, 12 do
	local tone = if index % 2 == 0 then Color3.fromRGB(52, 54, 62) else Color3.fromRGB(112, 114, 122)
	block(`Floor{index}`, Vector3.new(WIDTH, 1, 2), Vector3.new(0, -0.5, -12 + index * 2), tone)
end
block("LeftWall", Vector3.new(0.5, HEIGHT, LENGTH + 1), Vector3.new(-WIDTH / 2 - 0.25, HEIGHT / 2, 0), Color3.fromRGB(86, 92, 108))
block("RightWall", Vector3.new(0.5, HEIGHT, LENGTH + 1), Vector3.new(WIDTH / 2 + 0.25, HEIGHT / 2, 0), Color3.fromRGB(108, 96, 84))

local function mirror(name: string, z: number, face: Enum.NormalId)
	local pane = block(name, Vector3.new(WIDTH, HEIGHT, 0.4), Vector3.new(0, HEIGHT / 2, z), Color3.new(1, 1, 1))
	pane.CastShadow = false
	local reflection = Instance.new("SurfaceCamera")
	reflection.Name = "Reflection"
	reflection.SurfaceSize = Vector3.new(1024, 576, 0)
	reflection.Face = face
	reflection.Parent = pane
	-- A bright frame in the plane of the glass, so each level is a smaller ring.
	local trim = Color3.fromRGB(214, 150, 60)
	local inner = z - math.sign(z) * 0.3
	block(name .. "Top", Vector3.new(WIDTH, 0.35, 0.3), Vector3.new(0, HEIGHT - 0.17, inner), trim)
	block(name .. "Left", Vector3.new(0.35, HEIGHT, 0.3), Vector3.new(-WIDTH / 2 + 0.17, HEIGHT / 2, inner), trim)
	block(name .. "Right", Vector3.new(0.35, HEIGHT, 0.3), Vector3.new(WIDTH / 2 - 0.17, HEIGHT / 2, inner), trim)
end
mirror("MirrorNorth", -LENGTH / 2 - 0.2, Enum.NormalId.Back)
mirror("MirrorSouth", LENGTH / 2 + 0.2, Enum.NormalId.Front)

-- Two posts of different colours on either side of the walk, and a ring that turns
-- between them.
local function post(name: string, x: number, z: number, colour: Color3)
	block(name, Vector3.new(0.7, 5, 0.7), Vector3.new(x, 2.5, z), Color3.fromRGB(40, 42, 48))
	local top = block(name .. "Lamp", Vector3.new(1.5, 1.5, 1.5), Vector3.new(x, 5.6, z), colour)
	top.Shape = Enum.PartType.Ball
	top.EmissiveTint = colour
	top.EmissiveStrength = 1.4
end
post("Ember", -4.6, -7, Color3.fromRGB(255, 110, 50))
post("Tide", 4.8, -3, Color3.fromRGB(60, 160, 255))
local spinner = block("Spinner", Vector3.new(2, 2, 2), Vector3.new(0.5, 2.2, -8), Color3.fromRGB(250, 214, 70))

-- The monitor and the camera that films it.
local camera = Instance.new("RenderCamera")
camera.Name = "HallCamera"
camera.CFrame = CFrame.lookAt(Vector3.new(4.4, 5.2, 1.6), Vector3.new(-8, 4.4, -1.4))
camera.FieldOfView = 46
camera.ImageWidth = 640
camera.ImageHeight = 400
camera.FPS = 30
camera.Parent = workspace

block("MonitorFrame", Vector3.new(0.3, 5.4, 8.4), Vector3.new(-7.85, 4.5, -1.4), Color3.fromRGB(20, 20, 24))
local monitor = block("Monitor", Vector3.new(0.2, 5, 8), Vector3.new(-7.65, 4.5, -1.4), Color3.new(0, 0, 0))
local picture = Instance.new("Decal")
picture.Face = Enum.NormalId.Right
picture.Texture = camera.ContentId
picture.Parent = monitor

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "RecursionHallCamera")
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(3.4, 5.6, 10.5), Vector3.new(-1.8, 4.3, -13)))
demoCamera:SetAttribute("FarPlaneZ", 400)
demoCamera:SetAttribute("FieldOfView", 66)

local elapsed = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += math.clamp(deltaTime, 0, 0.1)
	spinner.CFrame = CFrame.new(0.5, 2.2, -8) * CFrame.Angles(elapsed * 0.7, elapsed, 0)
end)
