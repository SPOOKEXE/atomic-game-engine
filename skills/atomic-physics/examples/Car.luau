--!strict
-- Four wheel joints on a chassis, driven by a script.

local RunService = game:GetService("RunService")

local ground = Instance.new("Part")
ground.Anchored = true
ground.Size = Vector3.new(200, 1, 200)
ground.Position = Vector3.new(0, -0.5, 0)
ground.Parent = workspace

local function body(name: string, size: Vector3, frame: CFrame): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = frame
	part.CustomPhysicalProperties = true
	part.Density = 25
	part.Parent = workspace
	return part
end

local chassis = body("Chassis", Vector3.new(5, 1.2, 10), CFrame.new(0, 1.8, 0))
chassis.Anchored = false
local controller = Instance.new("VehicleController")
controller.Chassis = chassis
controller.DriveTorque = 6000
controller.Parent = chassis

local wheels: { WheelConstraint } = {}
-- A cylinder stands on its Y axis, so a wheel lies on its side.
local sideways = CFrame.Angles(0, 0, -math.pi / 2)
for _, corner in { Vector2.new(-1, -1), Vector2.new(1, -1), Vector2.new(-1, 1), Vector2.new(1, 1) } do
	local mount = Instance.new("Attachment")
	mount.CFrame = CFrame.new(corner.X * 2.9, -0.7, corner.Y * 3.2)
	mount.Parent = chassis
	local wheel = body("Wheel", Vector3.new(2, 0.7, 2), chassis.CFrame * mount.CFrame * sideways)
	wheel.Shape = Enum.PartType.Cylinder
	wheel.Friction = 0.9
	wheel.Anchored = false
	local hub = Instance.new("Attachment")
	hub.CFrame = sideways:Inverse()
	hub.Parent = wheel
	local axle = Instance.new("WheelConstraint")
	axle.Attachment0 = mount
	axle.Attachment1 = hub
	axle.MaxSteerAngle = if corner.Y < 0 then 30 else 0
	axle.DriveShare = if corner.Y < 0 then 0 else 1
	axle.Parent = wheel
	table.insert(wheels, axle)
end

local frame = 0
RunService.Heartbeat:Connect(function()
	frame += 1
	controller:Drive(0, 1) -- steering, throttle
	if frame == 110 then
		-- The chassis looks along its own -Z.
		print(`speed {math.floor(controller.Speed)} m/s, z {math.floor(chassis.Position.Z)}`)
		print(`rear wheel grounded {wheels[3].Grounded}, load {math.floor(wheels[3].Load)} N`)
	end
end)
