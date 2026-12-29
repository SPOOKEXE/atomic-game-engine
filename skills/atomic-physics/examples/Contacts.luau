--!strict
-- A conveyor, a trigger, a contact event and two groups that ignore each other.

local PhysicsService = game:GetService("PhysicsService")
local RunService = game:GetService("RunService")

PhysicsService:SetSurface("Belt", { Friction = 1, SurfaceVelocity = Vector3.new(4, 0, 0) })
PhysicsService:RegisterCollisionGroup("Ghosts")
PhysicsService:CollisionGroupSetCollidable("Ghosts", "Ghosts", false)

local function part(name: string, size: Vector3, at: Vector3, anchored: boolean): Part
	local made = Instance.new("Part")
	made.Name = name
	made.Size = size
	made.Position = at
	made.Anchored = anchored
	made.Parent = workspace
	return made
end

local belt: Instance = part("Belt", Vector3.new(20, 1, 4), Vector3.new(0, 0, 0), true)
local beltPart = belt :: Part
beltPart.SurfaceName = "Belt"
local crate = part("Crate", Vector3.one, Vector3.new(-6, 1.05, 0), false)

-- `CanCollide = false` makes a trigger: it reports and pushes nothing.
local gate = part("Gate", Vector3.new(1, 3, 4), Vector3.new(-4, 2, 0), true)
gate.CanCollide = false
gate.Touched:Connect(function(other: Instance)
	print(`{other.Name} passed the gate`)
end)

local landed = false
PhysicsService.ContactBegan:Connect(function(contact)
	if not landed and (contact.Part0 == belt or contact.Part1 == belt) then
		landed = true
		print(`landed on the belt, overlap {contact.Overlap}`)
	end
end)

local one = part("One", Vector3.one, Vector3.new(8, 3, 0), false)
local two = part("Two", Vector3.one, Vector3.new(8, 3, 0), false)
one.CollisionGroup = "Ghosts"
two.CollisionGroup = "Ghosts"
print(`ghosts collide: {PhysicsService:PartsAreCollidable(one, two)}, {PhysicsService:GetPairFilter(one, two)}`)

local frame = 0
RunService.Heartbeat:Connect(function()
	frame += 1
	if frame == 60 then
		print(`crate x {math.floor(crate.Position.X * 10) / 10}, speed {math.floor(crate:GetLinearVelocity().X)} m/s`)
		print(`crate mass {crate.Mass}`)
	end
end)
