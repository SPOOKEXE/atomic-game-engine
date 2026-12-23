--!strict

-- A sunlit courtyard with a deep arcade, drawn by each of the engine's frames in
-- turn. E steps to the next one, Shift+E back.
--
-- What rays change here, against the first frame of the list:
-- - the arcade is dark at the back and light at its mouth, from the light that
--   comes off the paving outside
-- - the red and blue banners colour the wall behind them
-- - the pool and the polished ball show the yard above and behind the camera
-- - the turning arms throw a shadow with a soft far edge
--
-- A frame is picked with one line, `Lighting.RenderingProfile = "Path Traced"`.

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

Lighting.Ambient = Color3.fromRGB(70, 76, 90)
Lighting.OutdoorAmbient = Color3.fromRGB(70, 76, 90)
Lighting.Brightness = 1.9
Lighting.ClockTime = 14.6
Lighting.RenderingProfile = "Ray Traced Quality"

local sky = Instance.new("SkyboxCompute")
sky.Name = "YardSky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.ZenithColor = Color3.fromRGB(64, 112, 196)
sky.HorizonColor = Color3.fromRGB(188, 206, 226)
sky.SunSize = 0
sky.Parent = Lighting

local STONE = Color3.fromRGB(168, 158, 140)
local PAVING = Color3.fromRGB(150, 142, 128)
local PLASTER = Color3.fromRGB(196, 188, 174)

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

local function metal(part: BasePart, roughness: number)
	local finish = Instance.new("Material")
	finish.RoughnessMap = flatMap(`{part.Name}Roughness`, roughness)
	finish.MetalnessMap = flatMap(`{part.Name}Metalness`, 255)
	finish.Parent = part
end

-- The yard: 24 metres across, open above and behind the camera.
block("Paving", Vector3.new(60, 1, 60), CFrame.new(0, -0.5, 0), PAVING)
block("LeftWall", Vector3.new(1, 9, 26), CFrame.new(-12.5, 4.5, 0), PLASTER)
block("RightWall", Vector3.new(1, 9, 26), CFrame.new(12.5, 4.5, 0), PLASTER)

-- The arcade along the back: a deep room behind five arches.
block("ArcadeBack", Vector3.new(26, 5, 0.6), CFrame.new(0, 2.5, -14.8), PLASTER)
block("ArcadeRoof", Vector3.new(26, 0.6, 8), CFrame.new(0, 5.3, -11.2), STONE)
block("UpperWall", Vector3.new(26, 4, 0.8), CFrame.new(0, 7.4, -7.6), PLASTER)
for index = 0, 5 do
	block(`Pillar{index + 1}`, Vector3.new(0.9, 5, 0.9), CFrame.new(-12 + 4.8 * index, 2.5, -7.6), STONE)
end

-- Banners on the left wall, side on to the sun.
for index, colour in { Color3.fromRGB(196, 34, 26), Color3.fromRGB(34, 74, 190), Color3.fromRGB(214, 160, 30) } do
	block(`Banner{index}`, Vector3.new(1.6, 5, 0.08), CFrame.new(-11.1, 4, -5 + 4.4 * (index - 1)), colour)
end

-- A lamp in the arcade, the only light at its far end.
local lamp = block("ArcadeLamp", Vector3.new(0.5, 0.5, 0.5), CFrame.new(9.2, 3.6, -12.4), PLASTER)
lamp.EmissiveTint = Color3.fromRGB(255, 190, 110)
lamp.EmissiveStrength = 30

-- A pool with polished edges, and two metal shapes beside it.
local pool = block("Pool", Vector3.new(7, 0.1, 4), CFrame.new(3.4, 0.03, -1.6), Color3.fromRGB(170, 196, 206))
metal(pool, 6)
for _, side in { -1, 1 } do
	block(`PoolRim{if side < 0 then "Near" else "Far"}`, Vector3.new(7.8, 0.3, 0.4), CFrame.new(3.4, 0.15, -1.6 + 2.2 * side), STONE)
	block(`PoolEnd{if side < 0 then "Left" else "Right"}`, Vector3.new(0.4, 0.3, 4), CFrame.new(3.4 + 3.7 * side, 0.15, -1.6), STONE)
end
local ball = block("PolishedBall", Vector3.new(2.6, 2.6, 2.6), CFrame.new(-4.6, 1.3, -1.2), Color3.fromRGB(236, 232, 224))
ball.Shape = Enum.PartType.Ball
metal(ball, 12)
local brushed = block("BrushedBlock", Vector3.new(1.6, 1.6, 1.6), CFrame.new(-1.6, 0.8, 1.4) * CFrame.Angles(0, math.rad(24), 0), Color3.fromRGB(214, 140, 84))
metal(brushed, 92)

-- The arms that turn, on a post by the pool.
block("Post", Vector3.new(0.3, 4, 0.3), CFrame.new(8.6, 2, 1.6), STONE)
local HUB = CFrame.new(8.6, 4.1, 1.6)
local arms = {
	block("ArmLong", Vector3.new(5.4, 0.22, 0.5), HUB, Color3.fromRGB(60, 120, 92)),
	block("ArmShort", Vector3.new(0.5, 0.22, 5.4), HUB, Color3.fromRGB(60, 120, 92)),
}
local turn = 0
RunService.Heartbeat:Connect(function(step: number)
	turn = (turn + step * 0.7) % (2 * math.pi)
	for _, arm in arms do
		arm.CFrame = HUB * CFrame.Angles(0, turn, 0)
	end
end)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "YardCamera")
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(1.5, 3.4, 12), Vector3.new(0, 2.2, -4)))
demoCamera:SetAttribute("FieldOfView", 62)
demoCamera:SetAttribute("FarPlaneZ", 400)

print("Press E for the next rendering profile, Shift+E for the one before.")
