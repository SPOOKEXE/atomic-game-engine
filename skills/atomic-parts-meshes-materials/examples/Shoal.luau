--!strict
-- 20,000 fish of three looks in one InstanceGroup: mixed by weight, wagged by the shader
-- and swum round a ring by writing their points each frame.

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local COUNT = 20000
local POINT = 48 -- bytes: position, turn, scale, colour, mesh, value

local wag = Instance.new("ShaderScript")
wag.Name = "ShoalWag"
wag.Source = [[
#pragma parameter float speed = 9
void Vertex(inout VertexInput v) {
	// Every fish has a beat of its own, and the tail goes further than the head.
	float beat = v.Time * speed * (0.8 + 0.4 * v.Random) + v.Random * 6.283;
	float tail = 0.5 + v.Local.z;
	MoveLocal(v, vec3(0.12 * tail * tail * sin(beat - v.Local.z * 4.0), 0.0, 0.0));
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {}
]]
wag.Parent = ReplicatedStorage

local group = Instance.new("InstanceGroup")
group.Name = "Shoal"
for index, colour in { Color3.new(0.55, 0.7, 0.8), Color3.new(0.9, 0.75, 0.3), Color3.new(0.8, 0.35, 0.3) } do
	local fish = Instance.new("Part")
	fish.Shape = Enum.PartType.Ball
	fish.Size = Vector3.new(0.12, 0.3, 0.8)
	fish.Color = colour
	local skin = Instance.new("Material")
	skin.Shader = wag.Name
	skin.Parent = fish
	fish.Parent = ReplicatedStorage

	local mesh = Instance.new("InstanceMesh")
	mesh.Template = fish
	mesh.Index = index
	mesh.Weight = 1 / index
	mesh.MinimumScale, mesh.MaximumScale = 0.7, 1.4
	mesh.ColorVariation = 0.3
	mesh.Parent = group
end
group.Parent = workspace

local random = Random.new(3)
local rings: { { number } } = {}
for index = 1, COUNT do
	rings[index] = { random:NextNumber(18, 34), random:NextNumber(-6, 6), random:NextNumber(0, 6.283) }
end

local points = buffer.create(COUNT * POINT)
local clock = 0
RunService.Heartbeat:Connect(function(delta)
	clock += delta
	for index, ring in rings do
		local at = (index - 1) * POINT
		local angle = ring[3] + clock * 5 / ring[1]
		buffer.writef32(points, at, math.cos(angle) * ring[1])
		buffer.writef32(points, at + 4, 9 + ring[2] + math.sin(angle * 3))
		buffer.writef32(points, at + 8, math.sin(angle) * ring[1])
		-- A turn about the vertical is only the y of a quaternion, with w not negative.
		local half = -angle / 2
		buffer.writef32(points, at + 16, math.sin(half) * (if math.cos(half) < 0 then -1 else 1))
	end
	group:SetPoints(points)
end)

local camera = workspace.CurrentCamera :: Camera
camera.CameraType = Enum.CameraType.Scriptable
camera.CFrame = CFrame.lookAt(Vector3.new(0, 14, 52), Vector3.new(0, 8, 0))

group:SetFrames({ CFrame.new(0, 9, 0) }, 2) -- until the first step
print(`{group:GetPointCount()} point, then {COUNT} each frame`)
