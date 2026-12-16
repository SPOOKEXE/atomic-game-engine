--!strict
-- One wormhole between two checker rooms, for looking at the lens.
--
-- Room A (red) is at the origin and room B (blue) is far along X; mouth A
-- floats in room A and mouth B in room B, so everything seen through the
-- throat is blue and everything bent back is red. Both rooms are closed, so
-- the environment cubes see only tiles.
--
-- The scene cycles mouth A through every shape, one every SHAPE_SECONDS, unless
-- the workspace attribute `WormholeLabHold` is set. The client half
-- (`client/DemoCameras/WormholeLab.client.luau`) cycles the view on E, the
-- shape on Q, and shows sliders for Depth, Squash, Softness and size. A client
-- cannot write the mouth's properties, so its controls reach this script
-- through the `WormholeLabControl` remote, which clamps each value, holds the
-- cycle and publishes the values as `WormholeLab<Name>` workspace attributes.
-- The same scene is the capture scene for `client.wormhole.render`, which
-- drives the shapes and the camera itself.
--
--     client --script WormholeLab.luau

local Lighting = game:GetService("Lighting")

-- Bright, neutral ambient: the rooms are closed, so the sun does not reach
-- them, and the tile colours should read as authored.
Lighting.Ambient = Color3.new(0.85, 0.85, 0.85)
Lighting.OutdoorAmbient = Color3.new(0.85, 0.85, 0.85)

local ROOM_HALF = 20
local ROOM_HEIGHT = 20
local TILE = 5
local ROOM_B_OFFSET = Vector3.new(400, 0, 0)
local MOUTH_HEIGHT = 8

-- Builds a closed checker room centred on `origin`: floor, ceiling and four walls.
local function checkerRoom(name: string, origin: Vector3, dark: Color3, light: Color3)
	local room = Instance.new("Folder")
	room.Name = name
	room.Parent = workspace
	local function tile(position: Vector3, size: Vector3, useDark: boolean)
		local part = Instance.new("Part")
		part.Anchored = true
		part.Size = size
		part.CFrame = CFrame.new(origin + position)
		part.Color = if useDark then dark else light
		part.Parent = room
	end
	local tiles = ROOM_HALF * 2 // TILE
	for row = 0, tiles - 1 do
		for column = 0, tiles - 1 do
			local a = -ROOM_HALF + (row + 0.5) * TILE
			local b = -ROOM_HALF + (column + 0.5) * TILE
			local up = (row + column) % 2 == 0
			tile(Vector3.new(a, -0.5, b), Vector3.new(TILE, 1, TILE), up)
			tile(Vector3.new(a, ROOM_HEIGHT + 0.5, b), Vector3.new(TILE, 1, TILE), not up)
		end
	end
	local rows = ROOM_HEIGHT // TILE
	for row = 0, rows - 1 do
		for column = 0, tiles - 1 do
			local height = (row + 0.5) * TILE
			local along = -ROOM_HALF + (column + 0.5) * TILE
			local up = (row + column) % 2 == 0
			tile(Vector3.new(along, height, -ROOM_HALF - 0.5), Vector3.new(TILE, TILE, 1), up)
			tile(Vector3.new(along, height, ROOM_HALF + 0.5), Vector3.new(TILE, TILE, 1), not up)
			tile(Vector3.new(-ROOM_HALF - 0.5, height, along), Vector3.new(1, TILE, TILE), up)
			tile(Vector3.new(ROOM_HALF + 0.5, height, along), Vector3.new(1, TILE, TILE), not up)
		end
	end
end

checkerRoom("RoomA", Vector3.zero, Color3.new(0.85, 0.08, 0.06), Color3.new(1, 0.55, 0.5))
checkerRoom("RoomB", ROOM_B_OFFSET, Color3.new(0.06, 0.12, 0.85), Color3.new(0.5, 0.6, 1))

local mouthA = Instance.new("Wormhole")
mouthA.Name = "MouthA"
mouthA.CFrame = CFrame.new(0, MOUTH_HEIGHT, 0)
mouthA.Shape = Enum.WormholeShape.Sphere
mouthA.Size = Vector3.new(2, 2, 2)
mouthA.Depth = 0.6
mouthA.Squash = 1
mouthA.Softness = 0.3
mouthA.Parent = workspace

local mouthB = Instance.new("Wormhole")
mouthB.Name = "MouthB"
mouthB.CFrame = CFrame.new(ROOM_B_OFFSET + Vector3.new(0, MOUTH_HEIGHT, 0))
mouthB.Parent = workspace

mouthA.Destination = mouthB

-- Each shape with a size that keeps its lens inside room A.
type ShapeRow = {Shape: Enum.WormholeShape, Size: Vector3}
local SHAPES: {ShapeRow} = {
	{Shape = Enum.WormholeShape.Sphere, Size = Vector3.new(2, 2, 2)},
	{Shape = Enum.WormholeShape.Disc, Size = Vector3.new(2, 2, 0.1)},
	{Shape = Enum.WormholeShape.Box, Size = Vector3.new(2, 1.6, 0.1)},
	{Shape = Enum.WormholeShape.Prism, Size = Vector3.new(2.4, 2, 0.1)},
	{Shape = Enum.WormholeShape.Torus, Size = Vector3.new(2, 0.7, 2)},
	{Shape = Enum.WormholeShape.Cylinder, Size = Vector3.new(1.6, 2, 1.2)},
}
local SHAPE_SECONDS = 4

-- The lab's controls: each slider's range and the step one press moves it.
type Slider = {Minimum: number, Maximum: number, Step: number}
local SLIDERS: {[string]: Slider} = {
	Depth = {Minimum = 0.01, Maximum = 1.5, Step = 0.1},
	Squash = {Minimum = 0.25, Maximum = 3, Step = 0.25},
	Softness = {Minimum = 0.01, Maximum = 1, Step = 0.05},
	Size = {Minimum = 0.5, Maximum = 2, Step = 0.25},
}
local shapeIndex = 1
local sizeScale = 1

local function applyShape()
	local row = SHAPES[shapeIndex]
	mouthA.Shape = row.Shape
	mouthA.Size = row.Size * sizeScale
end

-- What the client panel reads: one attribute per value, and the shape's name.
local function publish()
	workspace:SetAttribute("WormholeLabShape", mouthA.Shape.Name)
	workspace:SetAttribute("WormholeLabDepth", mouthA.Depth)
	workspace:SetAttribute("WormholeLabSquash", mouthA.Squash)
	workspace:SetAttribute("WormholeLabSoftness", mouthA.Softness)
	workspace:SetAttribute("WormholeLabSize", sizeScale)
end

-- One control: "Shape" cycles the shape, "<Slider>+" and "<Slider>-" step a
-- slider, "<Slider>=<number>" sets it. Values are clamped to the slider's range.
local function control(_sender: Player?, payload: any)
	if type(payload) ~= "string" or #payload > 32 then
		return
	end
	workspace:SetAttribute("WormholeLabHold", true)
	if payload == "Shape" then
		shapeIndex = shapeIndex % #SHAPES + 1
		applyShape()
		publish()
		return
	end
	local name, operator, number = string.match(payload, "^(%a+)([%+%-=])(.*)$")
	local slider = if name ~= nil then SLIDERS[name] else nil
	if slider == nil then
		return
	end
	local current = if name == "Size" then sizeScale else (mouthA :: any)[name] :: number
	local wanted = if operator == "+" then current + slider.Step
		elseif operator == "-" then current - slider.Step
		else tonumber(number)
	if wanted == nil or wanted ~= wanted then
		return
	end
	local value = math.clamp(wanted, slider.Minimum, slider.Maximum)
	if name == "Size" then
		sizeScale = value
		applyShape()
	elseif name == "Depth" then
		mouthA.Depth = value
	elseif name == "Squash" then
		mouthA.Squash = value
	else
		mouthA.Softness = value
	end
	publish()
end

local remote = Instance.new("RemoteEvent")
remote.Name = "WormholeLabControl"
remote.Parent = game:GetService("ReplicatedStorage")
remote.OnServerEvent:Connect(control)
publish()

local RunService = game:GetService("RunService")
local elapsed = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	if workspace:GetAttribute("WormholeLabHold") then
		return
	end
	elapsed += deltaTime
	local index = math.floor(elapsed / SHAPE_SECONDS) % #SHAPES + 1
	if index ~= shapeIndex then
		shapeIndex = index
		applyShape()
		publish()
	end
end)
