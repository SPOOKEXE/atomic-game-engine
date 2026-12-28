--!strict
-- A guard's desk with three screens, each fed by a camera a script made.
--
--   * Left: a camera that draws itself 15 times a second, with scan lines and
--     grain from its own shader
--   * Middle: the same yard from above, twice a second, in night-vision green
--   * Right: a photo. The camera draws nothing until the script calls
--     `Render()`, every other second, so the picture holds between calls
--
-- A `RenderCamera` is a `Camera` whose picture is a texture. Its `ContentId`
-- names that texture for anything that takes an image. A `RenderPass` under the
-- camera runs its shader over that picture and nothing else.
--
-- Run it:
--
--     client --script SecurityCameras.luau

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 14
Lighting.Brightness = 1
Lighting.Ambient = Color3.fromRGB(30, 32, 38)

local PIVOT = Vector3.new(0, 0, -30)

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

Block("Ground", Vector3.new(80, 2, 90), Vector3.new(0, -1, -20), Color3.fromRGB(70, 76, 84))
Block("Desk", Vector3.new(16, 1, 3), Vector3.new(0, 0.5, 6), Color3.fromRGB(60, 42, 30))

-- Something to watch: four blocks going round a pillar.
Block("Pillar", Vector3.new(2, 8, 2), PIVOT + Vector3.new(0, 4, 0), Color3.fromRGB(190, 190, 200))
local runners: { Part } = {}
for index, colour in
	{
		Color3.fromRGB(220, 60, 50),
		Color3.fromRGB(60, 200, 90),
		Color3.fromRGB(60, 110, 230),
		Color3.fromRGB(240, 200, 60),
	}
do
	runners[index] = Block(`Runner{index}`, Vector3.new(2, 2, 2), PIVOT, colour)
end

-- A screen on the desk showing whatever texture it is given.
local function Screen(name: string, x: number, content: string)
	local frame = Block(name, Vector3.new(4.8, 2.8, 0.2), Vector3.new(x, 3, 5), Color3.new(0, 0, 0))
	local picture = Instance.new("Decal")
	picture.Face = Enum.NormalId.Back
	picture.Texture = content
	picture.Parent = frame
end

-- A camera with its own shader, drawing at the screen's shape.
local function Watch(name: string, frame: CFrame, shader: string?): RenderCamera
	local camera = Instance.new("RenderCamera")
	camera.Name = name
	camera.CFrame = frame
	camera.ImageWidth = 480
	camera.ImageHeight = 280
	if shader ~= nil then
		local source = Instance.new("ShaderScript")
		source.Name = name .. "Look"
		source.Source = shader
		source.Parent = camera
		local pass = Instance.new("RenderPass")
		pass.Shader = source.Name
		pass.Stage = Enum.PassStage.Transparent
		pass.Parent = camera
	end
	camera.Parent = workspace
	return camera
end

local gate = Watch(
	"GateCamera",
	CFrame.lookAt(Vector3.new(14, 9, -14), PIVOT),
	[[
vec4 Pass(PassInput i) {
	vec3 lit = Colour(i.UV).rgb;
	float line = 0.75 + 0.25 * sin(i.UV.y / i.Texel.y * 2.0);
	float grain = fract(sin(dot(floor(i.UV / i.Texel), vec2(12.9898, 78.233)) + i.Time) * 43758.5453);
	return vec4(lit * line + (grain - 0.5) * 0.08, 1.0);
}
]]
)
gate.FPS = 15
Screen("GateScreen", -5.2, gate.ContentId)

local roof = Watch(
	"RoofCamera",
	CFrame.lookAt(PIVOT + Vector3.new(0, 26, 0.1), PIVOT),
	[[
vec4 Pass(PassInput i) {
	float light = dot(Colour(i.UV).rgb, vec3(0.3, 0.6, 0.1));
	float edge = smoothstep(0.75, 0.3, distance(i.UV, vec2(0.5)));
	return vec4(vec3(0.1, 1.0, 0.2) * light * 1.6 * edge, 1.0);
}
]]
)
roof.FPS = 2
Screen("RoofScreen", 0, roof.ContentId)

local still = Watch("PhotoCamera", CFrame.lookAt(Vector3.new(-12, 4, -16), PIVOT), nil)
still.AutoRender = false
Screen("PhotoScreen", 5.2, still.ContentId)

local elapsed = 0
local nextPhoto = 0
RunService.Heartbeat:Connect(function(delta: number)
	elapsed += delta
	for index, runner in runners do
		local angle = elapsed + index * math.pi / 2
		runner.CFrame = CFrame.new(PIVOT + Vector3.new(math.cos(angle) * 8, 1, math.sin(angle) * 8))
	end
	if elapsed >= nextPhoto then
		nextPhoto = elapsed + 2
		still:Render()
	end
end)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "GuardCamera")
eye:SetAttribute("FieldOfView", 55)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 5.5, 15), Vector3.new(0, 3.2, 0)))
