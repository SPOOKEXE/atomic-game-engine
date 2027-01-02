--!strict
-- A motor on a hinge, a spring with a rest length and a rope that snaps.

local PhysicsService = game:GetService("PhysicsService")
local RunService = game:GetService("RunService")

local function part(name: string, at: Vector3, anchored: boolean): Part
	local made = Instance.new("Part")
	made.Name = name
	made.Size = Vector3.one
	made.Position = at
	made.Anchored = anchored
	made.Parent = workspace
	return made
end

local function attachment(on: Part, frame: CFrame): Attachment
	local made = Instance.new("Attachment")
	made.CFrame = frame
	made.Parent = on
	return made
end

local function join(joint: Constraint, first: Part, a: CFrame, second: Part, b: CFrame)
	joint.Attachment0 = attachment(first, a)
	joint.Attachment1 = attachment(second, b)
	joint.Parent = second
end

-- The hinge axis is the X axis of Attachment0, turned here to point up.
local up = CFrame.Angles(0, 0, math.pi / 2)
local post = part("Post", Vector3.new(0, 5, 0), true)
local rotor = part("Rotor", Vector3.new(0, 6, 0), false)
local hinge = Instance.new("HingeConstraint")
hinge.AngularActuator = Enum.ActuatorType.Motor
hinge.AngularVelocity = 3
join(hinge, post, CFrame.new(0, 1, 0) * up, rotor, up)

local hook = part("Hook", Vector3.new(5, 8, 0), true)
local bob = part("Bob", Vector3.new(5, 5, 0), false)
local spring = Instance.new("SpringConstraint")
-- The rest length is the length of Target's position. Unset, it is zero.
spring.Target = CFrame.new(0, 3, 0)
spring.Stiffness = 40
spring.Damping = 8
join(spring, hook, CFrame.new(), bob, CFrame.new())

local beam = part("Beam", Vector3.new(-5, 8, 0), true)
local weight = part("Weight", Vector3.new(-5, 5, 0), false)
weight.CustomPhysicalProperties = true
weight.Density = 20
local rope = Instance.new("RopeConstraint")
rope.UpperLimit = 3
rope.BreakForce = 100 -- it carries 20 kg, about 196 N
join(rope, beam, CFrame.new(), weight, CFrame.new())

PhysicsService.ConstraintBroke:Connect(function(news)
	print(`rope broke at {math.floor(news.Force)} N, Broken {rope.Broken}, Enabled {rope.Enabled}`)
end)

local frame = 0
RunService.Heartbeat:Connect(function()
	frame += 1
	if frame == 100 then
		print(`rotor turns at {math.floor(rotor:GetAngularVelocity().Magnitude * 10 + 0.5) / 10} rad/s`)
		print(`bob hangs {math.floor((hook.Position - bob.Position).Magnitude * 10) / 10} m under the hook`)
	end
end)
