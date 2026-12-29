--!strict
-- A plane turned into cloth and pinned on one side, a strand hung from a hook,
-- and a leg collider the strand cannot pass through.

local RunService = game:GetService("RunService")
local gravity = Vector3.new(0, -workspace.Gravity, 0)

local function part(name: string, at: Vector3, size: Vector3): Part
	local made = Instance.new("Part")
	made.Name = name
	made.Anchored = true
	made.CanCollide = false
	made.Size = size
	made.Position = at
	made.Parent = workspace
	return made
end

local plane = Instance.new("MeshPart")
plane.MeshId = "engine.Plane"
plane.Anchored = true
plane.CanCollide = false
plane.Size = Vector3.new(4, 0.1, 4)
plane.Position = Vector3.new(0, 8, 0)
plane.Parent = workspace
local cloth = Instance.new("MeshCloth")
cloth.Gravity = gravity
cloth.Resolution = 3
cloth.Parent = plane
local pin = Instance.new("ClothPin")
pin.Center = Vector3.new(-2, 0, 0) -- in the part's frame
pin.Radius = 2.1
pin.Parent = cloth

local hook = part("Hook", Vector3.new(8, 8, 0), Vector3.new(0.5, 0.5, 0.5))
local leg = Instance.new("DeformCollider")
leg.Group = "Legs"
leg.Shape = Enum.DeformColliderShape.Sphere
leg.Radius = 1
leg.Offset = CFrame.new(0, -3, 0)
leg.Parent = hook
local strand = Instance.new("ClothStrand")
strand.Gravity = gravity
strand.ColliderGroup = "Legs"
local points: { Vector3 } = {}
for i = 0, 8 do
	table.insert(points, Vector3.new(i * 0.6, 0, 0))
end
strand:SetPoints(points)
strand.Parent = hook

local frame = 0
RunService.Heartbeat:Connect(function()
	frame += 1
	if frame == 110 then
		local lowest = math.huge
		for _, at in cloth:GetDeformedVertices() do
			lowest = math.min(lowest, at.Y)
		end
		print(`cloth hangs down to y {math.floor(lowest * 10) / 10} from 8`)
		local nearest = math.huge
		local centre = hook.Position + Vector3.new(0, -3, 0)
		for _, at in strand:GetParticles() do
			nearest = math.min(nearest, (at - centre).Magnitude)
		end
		local tip = strand:GetParticles()[9]
		print(`strand tip y {math.floor(tip.Y * 10) / 10}, nearest point to the collider {math.floor(nearest * 100) / 100}`)
	end
end)
