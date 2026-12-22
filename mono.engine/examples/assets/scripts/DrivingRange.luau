--!strict
-- A car to drive, a car that drives itself, and people who do not look where they
-- stand.
--
--   * Walk up to the blue car to get in. The keys that walk now drive: forwards
--     and back are the throttle, left and right the steering. Jump gets out
--     beside it, and never into a wall
--   * The red car goes round in a circle with `VehicleController:Drive`, the same
--     controls a seated player's keys become
--   * Anybody a moving car reaches falls limp where they stood, gets pushed about
--     by the car like any other pile of parts, and stands up again once they have
--     come to rest and there is room to. The player too
--
-- A car is ordinary parts: a chassis, four wheels, and a `WheelConstraint` for
-- each, which is its axle, its suspension and its steering.
--
-- Features exercised: `VehicleController`, `WheelConstraint`, `Seat`,
-- `RagdollController`, `CharacterService:CreateCharacter`.
--
-- Run it:
--
--     client --script DrivingRange.luau
--     SCENE=DrivingRange.luau scripts/demos/run-local-server.sh

local CharacterService = game:GetService("CharacterService")
local Lighting = game:GetService("Lighting")
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 15
Lighting.Brightness = 1
Lighting.Ambient = Color3.fromRGB(44, 48, 56)
Lighting.OutdoorAmbient = Color3.fromRGB(80, 88, 104)

-- How near a car gets before whoever stands there goes down, and the slowest it
-- does that at.
local HIT_REACH = 6.5
local HIT_SPEED = 3

-- How near the car a player has to come to get in, and how long after getting out
-- they may walk away.
local DOOR_REACH = 6
local DOOR_SECONDS = 2

local CIRCLE = Vector3.new(0, 0, -30)
local CIRCLE_RADIUS = 18
local CIRCLE_SPEED = 9

local WHEEL_BASE = 6.8
local STEER_DEGREES = 32

local function Block(name: string, size: Vector3, frame: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = frame
	part.Color = colour
	part.Parent = workspace
	return part
end

Block("Ground", Vector3.new(220, 2, 220), CFrame.new(0, -1, 0), Color3.fromRGB(58, 62, 70))
for at = -2, 2 do
	local ramp = CFrame.new(60, 0.4, at * 18) * CFrame.Angles(0, 0, math.rad(10))
	Block("Ramp", Vector3.new(16, 1, 12), ramp, Color3.fromRGB(96, 104, 118))
end

local pad = Instance.new("SpawnLocation")
pad.Name = "Start"
pad.Anchored = true
pad.Size = Vector3.new(8, 0.4, 8)
pad.Position = Vector3.new(-14, 0.2, 22)
pad.Parent = workspace

-- --- the cars ----------------------------------------------------------------

type Car = { Chassis: Part, Controller: VehicleController, Seat: Seat }

local function BuildCar(name: string, frame: CFrame, colour: Color3): Car
	local model = Instance.new("Model")
	model.Name = name
	model.Parent = workspace

	local chassis = Instance.new("Part")
	chassis.Name = "Chassis"
	chassis.Size = Vector3.new(5, 1.2, 10)
	chassis.CFrame = frame * CFrame.new(0, 1.8, 0)
	chassis.Color = colour
	chassis.CustomPhysicalProperties = true
	chassis.Density = 25
	chassis.Friction = 0.3
	chassis.Anchored = false
	chassis.Parent = model

	local controller = Instance.new("VehicleController")
	controller.Chassis = chassis
	controller.MaxSpeed = 22
	controller.DriveTorque = 6000
	controller.BrakeTorque = 9000
	controller.HandbrakeTorque = 12000
	controller.Parent = chassis

	for _, corner in { Vector3.new(-1, 0, -1), Vector3.new(1, 0, -1), Vector3.new(-1, 0, 1), Vector3.new(1, 0, 1) } do
		local front = corner.Z < 0
		local mount = Instance.new("Attachment")
		mount.Name = "Mount"
		mount.CFrame = CFrame.new(corner.X * 2.9, -0.7, corner.Z * WHEEL_BASE / 2)
		mount.Parent = chassis

		-- A cylinder stands on its Y axis, so a wheel lies on its side.
		local sideways = CFrame.Angles(0, 0, -math.pi / 2)
		local wheel = Instance.new("Part")
		wheel.Name = if front then "FrontWheel" else "RearWheel"
		wheel.Shape = Enum.PartType.Cylinder
		wheel.Size = Vector3.new(2, 0.7, 2)
		wheel.CFrame = chassis.CFrame * mount.CFrame * sideways
		wheel.Color = Color3.fromRGB(26, 26, 28)
		wheel.CustomPhysicalProperties = true
		wheel.Density = 25
		wheel.Friction = 0.9
		wheel.Anchored = false
		wheel.Parent = model
		local hub = Instance.new("Attachment")
		hub.Name = "Hub"
		hub.CFrame = sideways:Inverse()
		hub.Parent = wheel

		local axle = Instance.new("WheelConstraint")
		axle.Attachment0 = mount
		axle.Attachment1 = hub
		axle.MaxSteerAngle = if front then STEER_DEGREES else 0
		axle.DriveShare = if front then 0 else 1
		axle.HandbrakeShare = if front then 0 else 1
		axle.Parent = wheel
	end

	local seat = Instance.new("Seat")
	seat.Vehicle = controller
	seat.CFrame = CFrame.new(0, 0.6, 0.5)
	seat.Parent = chassis
	return { Chassis = chassis, Controller = controller, Seat = seat }
end

local blue = BuildCar("BlueCar", CFrame.new(0, 0, 14), Color3.fromRGB(60, 120, 235))
local red = BuildCar("RedCar", CFrame.new(CIRCLE + Vector3.new(-18, 0, 0)), Color3.fromRGB(225, 70, 60))
local cars = { blue, red }

-- --- the people --------------------------------------------------------------

local people: { [Model]: RagdollController } = {}

local function Count(name: string): IntValue
	local value = Instance.new("IntValue")
	value.Name = name
	value.Parent = workspace
	return value
end
local fallen = Count("Fallen")
local risen = Count("Risen")

local function LetFall(model: Model)
	if people[model] ~= nil then
		return
	end
	local ragdoll = Instance.new("RagdollController")
	ragdoll.Name = "Ragdoll"
	ragdoll.MinimumTime = 2
	ragdoll.Parent = model
	people[model] = ragdoll
end

-- Some on the red car's circle and some out of its way.
for index = 1, 6 do
	local angle = math.rad(index * 60 + 30)
	local far = if index % 2 == 0 then 18 else 6
	local at = CIRCLE + Vector3.new(math.cos(angle) * far, 0, math.sin(angle) * far)
	LetFall(CharacterService:CreateCharacter({ Name = `Bystander{index}`, CFrame = CFrame.new(at) }))
end

local function Join(joined: Instance)
	local player = joined :: Player
	player.CharacterAdded:Connect(function(character)
		LetFall(character :: Model)
	end)
	if player.Character ~= nil then
		LetFall(player.Character :: Model)
	end
end
Players.PlayerAdded:Connect(Join)
for _, player in Players:GetPlayers() do
	Join(player)
end

-- --- the rules ---------------------------------------------------------------

-- Steers for a point on the circle a little ahead of the car, at the angle whose
-- turn passes through it, and holds its speed.
local function DriveRound(car: Car)
	local frame = car.Chassis.CFrame
	local out = frame.Position - CIRCLE
	local angle = math.atan2(out.Z, out.X) + 0.45
	local ahead = CIRCLE + Vector3.new(math.cos(angle), 0, math.sin(angle)) * CIRCLE_RADIUS
	local aim = frame:PointToObjectSpace(ahead)
	local turn = math.atan(WHEEL_BASE * 2 * aim.X / (aim.X * aim.X + aim.Z * aim.Z))
	local throttle = math.clamp((CIRCLE_SPEED - car.Controller.Speed) * 0.5, 0, 1)
	car.Controller:Drive(math.clamp(math.deg(turn) / STEER_DEGREES, -1, 1), throttle)
end

local elapsed = 0
local mayEnter: { [Model]: number } = {}

RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += deltaTime
	DriveRound(red)

	for model, ragdoll in people do
		local root = model:FindFirstChild("HumanoidRootPart") :: Part?
		local humanoid = model:FindFirstChild("Humanoid") :: Humanoid?
		if root == nil or humanoid == nil then
			people[model] = nil
			mayEnter[model] = nil
			continue
		end
		local seated = humanoid:GetState() == "Seated"
		if seated then
			mayEnter[model] = elapsed + DOOR_SECONDS
			continue
		end
		if ragdoll.Limp then
			continue
		end
		for _, car in cars do
			local near = (car.Chassis.Position - root.Position).Magnitude
			if math.abs(car.Controller.Speed) > HIT_SPEED and near < HIT_REACH then
				ragdoll.Active = true
				fallen.Value += 1
				local rising: RBXScriptConnection
				rising = humanoid.StateChanged:Connect(function(old: string)
					if old == "Ragdoll" then
						risen.Value += 1
						rising:Disconnect()
					end
				end)
				break
			end
		end
		local player = Players:GetPlayerFromCharacter(model)
		local near = (blue.Chassis.Position - root.Position).Magnitude < DOOR_REACH
		if player ~= nil and near and not ragdoll.Active and elapsed > (mayEnter[model] or 0) then
			blue.Seat.Occupant = humanoid
		end
	end
end)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "RangeCamera")
eye:SetAttribute("FieldOfView", 50)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(16, 22, 34), Vector3.new(0, 0, -14)))
