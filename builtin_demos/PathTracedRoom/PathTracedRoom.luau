--!strict

-- A room drawn by the reference path tracer and nothing else: rays against the
-- world's real geometry, gathered over many frames until the picture settles.
--
-- Run it with its pipeline:
--
--     client --script PathTracedRoom.luau --render-pipeline PathTracedRoom.pipeline
--
-- Three things in it come from outside the picture or from a second bounce, where
-- a screen-space pass has nothing to read:
-- - the mirror on the back wall shows a blue ball that stands behind the camera
-- - the stripe of shadow on the red wall is cast by a post behind the camera, in
--   the beam of a lamp behind that
-- - the white blocks and floor take the red and green of the walls beside them
--
-- Nothing moves. Move the camera and the picture starts again from grain.

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

Lighting.Ambient = Color3.new(0, 0, 0)
Lighting.OutdoorAmbient = Color3.new(0, 0, 0)
Lighting.Brightness = 0

-- Dusk outside, the only light besides the panel and the lamp.
local sky = Instance.new("SkyboxCompute")
sky.Name = "DuskSky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.ZenithColor = Color3.fromRGB(10, 14, 30)
sky.HorizonColor = Color3.fromRGB(40, 34, 44)
sky.SunSize = 0
sky.Parent = Lighting

local WHITE = Color3.fromRGB(225, 225, 225)

local function block(name: string, size: Vector3, frame: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = frame
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

-- The room: 12 wide, 8 high and 12 deep, open towards the camera.
block("Floor", Vector3.new(60, 1, 60), CFrame.new(0, -0.5, 10), WHITE)
block("Ceiling", Vector3.new(14, 1, 13), CFrame.new(0, 8.5, -0.5), WHITE)
block("BackWall", Vector3.new(14, 8, 1), CFrame.new(0, 4, -6.5), WHITE)
block("RedWall", Vector3.new(1, 8, 12), CFrame.new(-6.5, 4, 0), Color3.fromRGB(200, 26, 20))
block("GreenWall", Vector3.new(1, 8, 12), CFrame.new(6.5, 4, 0), Color3.fromRGB(36, 160, 44))

local tall = CFrame.new(-3.4, 2.5, -2.6) * CFrame.Angles(0, math.rad(18), 0)
block("TallBlock", Vector3.new(2.6, 5, 2.6), tall, WHITE)
local low = CFrame.new(3.6, 1.2, 0.6) * CFrame.Angles(0, math.rad(-20), 0)
block("LowBlock", Vector3.new(2.4, 2.4, 2.4), low, WHITE)

-- An area light: any part that glows is one.
local panel = block("CeilingPanel", Vector3.new(3.4, 0.1, 3.4), CFrame.new(0, 7.94, -0.5), WHITE)
panel.EmissiveTint = Color3.fromRGB(255, 226, 190)
panel.EmissiveStrength = 5

-- One value over a whole map.
local function flatMap(name: string, level: number): string
	local image = Instance.new("EditableImage")
	image.Name = name
	image.Parent = ReplicatedStorage
	assert(image:Resize(4, 4), `{name} size was refused`)
	local pixels = buffer.create(4 * 4 * 4)
	for offset = 0, 60, 4 do
		buffer.writeu32(pixels, offset, 0xFF000000 + level * 0x010101)
	end
	assert(image:FromBuffer(pixels), `{name} buffer was refused`)
	return image.ContentId
end

-- Polished metal.
local mirror = Instance.new("MeshPart")
mirror.Name = "Mirror"
mirror.MeshId = "engine.Cube"
mirror.Size = Vector3.new(4.6, 4.2, 0.2)
mirror.Position = Vector3.new(2, 4.3, -5.9)
mirror.Color = Color3.fromRGB(245, 245, 245)
mirror.Anchored = true
mirror.Parent = workspace
local polish = Instance.new("Material")
polish.RoughnessMap = flatMap("MirrorRoughness", 0)
polish.MetalnessMap = flatMap("MirrorMetalness", 255)
polish.Parent = mirror

-- Behind the camera, out of every frame: the ball the mirror shows, the lamp, and
-- the post in its beam.
local ball = block("HiddenBall", Vector3.new(5, 5, 5), CFrame.new(6.6, 5, 21), Color3.fromRGB(40, 90, 235))
ball.Shape = Enum.PartType.Ball
block("HiddenPost", Vector3.new(0.6, 12, 0.6), CFrame.new(1.5, 6, 17.5), WHITE)
local aim = CFrame.lookAt(Vector3.new(6, 6, 28), Vector3.new(-6, 4, 1))
local lamp = block("HiddenLamp", Vector3.new(0.4, 0.4, 0.4), aim, WHITE)
lamp.Visible = false
local beam = Instance.new("SpotLight")
beam.Name = "HiddenBeam"
beam.Face = Enum.NormalId.Front
beam.Angle = 20
beam.Range = 90
beam.Shadows = true
beam.Brightness = 420
beam.Color = Color3.fromRGB(255, 236, 210)
beam.Parent = lamp

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "RoomCamera")
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 4, 16), Vector3.new(0, 4, 0)))
demoCamera:SetAttribute("FieldOfView", 42)
demoCamera:SetAttribute("FarPlaneZ", 200)

print("path traced room pipeline: PathTracedRoom.pipeline")
