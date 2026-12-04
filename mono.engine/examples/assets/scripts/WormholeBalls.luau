--!strict
-- Physics balls rolled through a wormhole of every shape at many speeds.
--
-- Six mouth pairs stand in a row in room A (red floor), each naming a twin with
-- the same orientation in room B (blue floor), so a ball through the opening
-- carries straight on in room B. A launcher fires balls at each mouth every
-- LAUNCH_SECONDS at speeds from 2 to 40 studs per second; every fourth ball of
-- a doorway lane (disc, square and triangle) is aimed at its frame, at the same
-- speeds, and is stopped there. Arrivals in
-- room B are counted per shape in the workspace attributes `Arrived<Shape>`,
-- frame hits in `Bounced<Shape>`, and frame shots that got through anyway in
-- `Leaked<Shape>`; arrivals and bounces are printed every five seconds. The
-- client script shows room A full screen with room B's arrival row in an
-- inset, so a ball is seen going in and coming out at once.
--
--     client --script WormholeBalls.luau

local RunService = game:GetService("RunService")

workspace.Gravity = 0

local ROOM_B_OFFSET = Vector3.new(400, 0, 0)
local MOUTH_HEIGHT = 4
local SPACING = 8
local LAUNCH_SECONDS = 0.6
-- Long enough that the slowest ball (2 studs a second from 12 studs out)
-- is seen rolling a few studs on in room B before it goes.
local LIFETIME = 12
-- When a ball still in front of its mouth is counted as stopped by the frame.
local BOUNCE_SECONDS = 7.9
local SPEEDS = {2, 5, 10, 20, 40}

-- A flat checker floor so the ball paths read.
local function floor(name: string, origin: Vector3, colour: Color3)
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = Vector3.new(80, 1, 60)
	part.Position = origin + Vector3.new(SPACING * 2.5, -0.5, 0)
	part.Color = colour
	part.Parent = workspace
end
floor("FloorA", Vector3.zero, Color3.fromRGB(200, 60, 50))
floor("FloorB", ROOM_B_OFFSET, Color3.fromRGB(50, 80, 200))

-- Shape, size, and how far off the axis a frame shot aims (nil: no frame).
type ShapeRow = {Name: string, Shape: Enum.WormholeShape, Size: Vector3, Frame: number?}
local SHAPES: {ShapeRow} = {
	{Name = "Sphere", Shape = Enum.WormholeShape.Sphere, Size = Vector3.new(1.5, 1.5, 1.5)},
	{Name = "Disc", Shape = Enum.WormholeShape.Disc, Size = Vector3.new(1.5, 1.5, 0.05), Frame = 1.75},
	{Name = "Box", Shape = Enum.WormholeShape.Box, Size = Vector3.new(1.5, 1.2, 0.05), Frame = 1.75},
	{Name = "Prism", Shape = Enum.WormholeShape.Prism, Size = Vector3.new(1.8, 1.8, 0.05), Frame = 1.4},
	{Name = "Torus", Shape = Enum.WormholeShape.Torus, Size = Vector3.new(1.5, 0.5, 0.5)},
	{Name = "Cylinder", Shape = Enum.WormholeShape.Cylinder, Size = Vector3.new(1.2, 1.2, 1)},
}

type Lane = {Name: string, Origin: Vector3, Aim: Vector3, Frame: number?, Shots: number}
local lanes: {Lane} = {}
for index, shape in SHAPES do
	local origin = Vector3.new((index - 1) * SPACING, MOUTH_HEIGHT, 0)
	local near = Instance.new("Wormhole")
	near.Name = `Mouth{shape.Name}A`
	near.CFrame = CFrame.new(origin)
	near.Shape = shape.Shape
	near.Size = shape.Size
	near.Depth = 0.2
	near.Softness = 0.08
	near.Parent = workspace
	local far = Instance.new("Wormhole")
	far.Name = `Mouth{shape.Name}B`
	far.CFrame = CFrame.new(origin + ROOM_B_OFFSET)
	far.Parent = workspace
	near.Destination = far
	-- A torus is crossed through its tube, not its flat middle.
	local aim = if shape.Shape == Enum.WormholeShape.Torus then Vector3.new(shape.Size.X, 0, 0) else Vector3.zero
	table.insert(lanes, {Name = shape.Name, Origin = origin, Aim = aim, Frame = shape.Frame, Shots = 0})
	workspace:SetAttribute(`Arrived{shape.Name}`, 0)
	workspace:SetAttribute(`Bounced{shape.Name}`, 0)
	workspace:SetAttribute(`Leaked{shape.Name}`, 0)
end

type Ball = {Part: BasePart, Lane: Lane, Age: number, Counted: boolean, Framed: boolean}
local balls: {Ball} = {}

local function launch(lane: Lane)
	-- Counted per lane: one counter shared by six lanes never lands a
	-- multiple of four on the square doorway's lane.
	lane.Shots += 1
	local framed = lane.Frame ~= nil and lane.Shots % 4 == 0
	local speed = SPEEDS[(if framed then lane.Shots // 4 else lane.Shots) % #SPEEDS + 1]
	local offset = if framed then Vector3.new(lane.Frame :: number, 0, 0) else lane.Aim
	local ball = Instance.new("MeshPart")
	ball.Name = `Ball{lane.Name}`
	ball.MeshId = "engine.Sphere"
	ball.CollisionShape = Enum.ShapeKind.Sphere
	ball.Anchored = false
	ball.Size = Vector3.new(0.3, 0.3, 0.3)
	ball.Position = lane.Origin + offset + Vector3.new(0, 0, -12)
	ball.Color = if framed then Color3.fromRGB(250, 220, 60) else Color3.fromRGB(240, 240, 240)
	ball.Parent = workspace
	ball:SetLinearVelocity(Vector3.new(0, 0, speed))
	table.insert(balls, {Part = ball, Lane = lane, Age = 0, Counted = false, Framed = framed})
end

local sinceLaunch = 0
local sinceReport = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	sinceLaunch += deltaTime
	sinceReport += deltaTime
	if sinceReport >= 5 then
		sinceReport = 0
		local line = {}
		for _, lane in lanes do
			table.insert(line, `{lane.Name} {workspace:GetAttribute(`Arrived{lane.Name}`)}/{workspace:GetAttribute(`Bounced{lane.Name}`)}`)
		end
		print(`arrived/bounced: {table.concat(line, ", ")}`)
	end
	if sinceLaunch >= LAUNCH_SECONDS then
		sinceLaunch = 0
		for _, lane in lanes do
			launch(lane)
		end
	end
	for index = #balls, 1, -1 do
		local ball = balls[index]
		ball.Age += deltaTime
		local position = ball.Part.Position
		if not ball.Counted and position.X > ROOM_B_OFFSET.X / 2 then
			ball.Counted = true
			local key = if ball.Framed then `Leaked{ball.Lane.Name}` else `Arrived{ball.Lane.Name}`
			workspace:SetAttribute(key, (workspace:GetAttribute(key) :: number) + 1)
		elseif not ball.Counted and ball.Age > BOUNCE_SECONDS and position.Z < 0 then
			-- Still in front of the mouth at the end: it hit the frame.
			ball.Counted = true
			local key = `Bounced{ball.Lane.Name}`
			workspace:SetAttribute(key, (workspace:GetAttribute(key) :: number) + 1)
		end
		if ball.Age > LIFETIME then
			ball.Part:Destroy()
			table.remove(balls, index)
		end
	end
end)

-- A sky, so open ground meets something instead of black, and each mouth's
-- cube shows it where it saw no geometry.
local sky = Instance.new("SkyboxCompute")
sky.Parent = game:GetService("Lighting")
