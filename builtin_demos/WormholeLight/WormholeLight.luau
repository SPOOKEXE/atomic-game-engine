--!strict
-- Light that goes through doorways, comes back, and goes on.
--
-- The white gallery has no lamp. Its left doorway opens on a red room and its right one on a blue
-- room, each hundreds of metres away with a glowing ceiling of its own. The picture is path
-- traced, so light follows the doorways:
--
--   - the white ball is red on one side and blue on the other
--   - when the red lamp goes out, the red room is lit by the blue one alone: that light went
--     through both doorways and across the gallery
--   - a green block walks from one room to the other and takes its light with it
--   - the doorway in the back wall leads to the one in front, so the gallery goes on behind
--     itself, and its light goes round with it
--
-- The mirror balls show the rooms behind the doorways, and the glass cube bends them.
-- Set the attribute `Traced` to false for a raster frame: a mouth then gives only an even glow.
--
--     client --script WormholeLight.luau

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local DemoSet = require((script :: any).DemoSet)
DemoSet.HandTour(script, (script :: any).DemoTour)

local TRACED = script:GetAttribute("Traced") ~= false

local v = Vector3.new

Lighting.Brightness = 0
Lighting.Ambient = if TRACED then Color3.new(0, 0, 0) else Color3.new(0.05, 0.05, 0.06)
Lighting.OutdoorAmbient = Lighting.Ambient
if TRACED then
	Lighting.RaytraceProfile = Enum.RaytraceProfile.PathTraced
	Lighting.RaytraceBounces = 6
end
local bloom = Instance.new("BloomEffect")
bloom.Intensity = 0.1
bloom.Threshold = 1
bloom.Radius = 10
bloom.Parent = Lighting

local set = DemoSet.New(workspace)
local POLISHED = set:Finish("Polished", 40, 0)
local SATIN = set:Finish("Satin", 170, 0)
local MIRROR = set:Finish("Mirror", 0, 255)
local GLASS = set:Glass("Glass", 1.8)

local WHITE = Color3.fromRGB(226, 226, 230)
local RED = Color3.fromRGB(255, 26, 8)
local BLUE = Color3.fromRGB(10, 70, 255)
local GREEN = Color3.fromRGB(70, 255, 120)

-- The gallery, in metres. Doorways are high enough for a character to walk through.
local WIDTH, LENGTH, HEIGHT = 20, 24, 8
local DOOR, DOOR_HEIGHT = 6, 6.4
local WALL = 0.6
-- The far rooms, and how far away they stand.
local SIDE = 13
local RED_ROOM, BLUE_ROOM = v(-300, 0, 0), v(300, 0, 0)

local QUARTER = math.pi / 2

-- --- the gallery --------------------------------------------------------------

set:Block("Floor", v(WIDTH + 2, 1, LENGTH + 2), CFrame.new(0, -0.5, 0), Color3.fromRGB(150, 150, 156), POLISHED)
set:Block("Ceiling", v(WIDTH + 2, 1, LENGTH + 2), CFrame.new(0, HEIGHT + 0.5, 0), WHITE, SATIN)
local opening = { { At = 0, Width = DOOR, Height = DOOR_HEIGHT } }
for _, side in { -1, 1 } do
	local x, z = side * (WIDTH / 2 + WALL / 2), side * (LENGTH / 2 + WALL / 2)
	set:Wall("SideWall", Vector2.new(LENGTH + 2, HEIGHT), WALL, CFrame.new(x, 0, 0) * CFrame.Angles(0, QUARTER, 0), WHITE, opening, SATIN)
	set:Wall("EndWall", Vector2.new(WIDTH, HEIGHT), WALL, CFrame.new(0, 0, z), WHITE, opening, SATIN)
	-- What closes the building behind a doorway, where nobody looks. A body half through a doorway
	-- is still in this place too, so no shell may stop it.
	set:Block("Shell", v(0.4, HEIGHT, LENGTH), CFrame.new(side * (WIDTH / 2 + 1.2), HEIGHT / 2, 0), WHITE).CanCollide = false
	set:Block("Shell", v(WIDTH, HEIGHT, 0.4), CFrame.new(0, HEIGHT / 2, side * (LENGTH / 2 + 1.2)), WHITE).CanCollide = false
end

-- A frame round an opening, so a doorway reads as one.
local function trim(foot: CFrame)
	local dark = Color3.fromRGB(28, 28, 32)
	for _, side in { -1, 1 } do
		set:Block("Trim", v(0.3, DOOR_HEIGHT + 0.3, 0.3), foot * CFrame.new(side * (DOOR / 2 + 0.15), DOOR_HEIGHT / 2 + 0.15, 0), dark, SATIN)
	end
	set:Block("Trim", v(DOOR, 0.3, 0.3), foot * CFrame.new(0, DOOR_HEIGHT + 0.15, 0), dark, SATIN)
end

-- --- the coloured rooms -------------------------------------------------------

type Lamp = { Panel: Part, Bulb: Light }

-- A closed room whose one doorway is in the wall its frame stands at, looking in. Its glowing
-- ceiling is what a script turns up and down.
local function room(name: string, at: Vector3, turn: number, tint: Color3, glow: Color3): (Lamp, CFrame)
	local frame = CFrame.new(at) * CFrame.Angles(0, turn, 0)
	local half = SIDE / 2
	set:Block(`{name}Floor`, v(SIDE + 1, 1, SIDE + 1), frame * CFrame.new(0, -0.5, 0), Color3.fromRGB(150, 150, 156), POLISHED)
	set:Block(`{name}Ceiling`, v(SIDE + 1, 1, SIDE + 1), frame * CFrame.new(0, HEIGHT + 0.5, 0), WHITE, SATIN)
	set:Wall(`{name}Front`, Vector2.new(SIDE, HEIGHT), WALL, frame * CFrame.new(0, 0, half + WALL / 2), WHITE, opening, SATIN)
	set:Block(`{name}Shell`, v(SIDE, HEIGHT, 0.4), frame * CFrame.new(0, HEIGHT / 2, half + 1.2), WHITE).CanCollide = false
	set:Block(`{name}Back`, v(SIDE, HEIGHT, WALL), frame * CFrame.new(0, HEIGHT / 2, -half - WALL / 2), tint, SATIN)
	for _, side in { -1, 1 } do
		set:Block(`{name}Side`, v(WALL, HEIGHT, SIDE + 1), frame * CFrame.new(side * (half + WALL / 2), HEIGHT / 2, 0), WHITE, SATIN)
	end
	-- Steps of blocks, so the light has something to climb.
	for index = 0, 4 do
		local tall = 1 + index * 0.8
		set:Block(`{name}Step`, v(1.5, tall, 1.5), frame * CFrame.new(-4.4 + index * 2.2, tall / 2, -half + 1.4), WHITE, SATIN)
	end
	set:Ball(`{name}Mirror`, 2.2, (frame * CFrame.new(-4.2, 1.1, 1.6)).Position, Color3.fromRGB(235, 238, 242), MIRROR)
	local lamp = set:Neon(`{name}Lamp`, v(6, 0.2, 6), frame * CFrame.new(0, HEIGHT - 0.4, 0), glow, 0)
	-- What a doorway shows is a drawn picture, without light that bounced, so the room has a lamp
	-- that such a picture knows too.
	local bulb = Instance.new("SurfaceLight")
	bulb.Name = "Bulb"
	bulb.Face = Enum.NormalId.Bottom
	bulb.Angle = 150
	bulb.Color = glow
	bulb.Range = 14
	bulb.Brightness = 0
	bulb.Parent = lamp
	return { Panel = lamp, Bulb = bulb }, frame * CFrame.new(0, 0, half)
end
local redLamp, redDoor = room("Red", RED_ROOM, QUARTER, Color3.fromRGB(230, 120, 96), RED)
local blueLamp, blueDoor = room("Blue", BLUE_ROOM, -QUARTER, Color3.fromRGB(110, 150, 232), BLUE)

local leftDoor = CFrame.new(-WIDTH / 2, 0, 0) * CFrame.Angles(0, -QUARTER, 0)
local rightDoor = CFrame.new(WIDTH / 2, 0, 0) * CFrame.Angles(0, QUARTER, 0)
local backDoor = CFrame.new(0, 0, -LENGTH / 2) * CFrame.Angles(0, math.pi, 0)
local frontDoor = CFrame.new(0, 0, LENGTH / 2)
set:Doorway("Red", leftDoor, redDoor, DOOR, DOOR_HEIGHT)
set:Doorway("Blue", rightDoor, blueDoor, DOOR, DOOR_HEIGHT)
set:Doorway("Loop", backDoor, frontDoor, DOOR, DOOR_HEIGHT)
for _, foot in { leftDoor, rightDoor, backDoor, frontDoor } do
	trim(foot)
	if TRACED then
		set:Film(foot * CFrame.new(0, DOOR_HEIGHT / 2, 0), DOOR, DOOR_HEIGHT)
	end
end

-- --- what stands in the gallery -----------------------------------------------

set:Block("Plinth", v(3, 1, 3), CFrame.new(0, 0.5, -4.5), WHITE, SATIN)
set:Ball("WhiteBall", 3.4, v(0, 2.7, -4.5), WHITE, SATIN)
set:Ball("MirrorBall", 2.4, v(-5, 1.2, -6.4), Color3.fromRGB(235, 238, 242), MIRROR)
set:Ball("MirrorBall", 1.6, v(5.2, 0.8, 5.4), Color3.fromRGB(235, 238, 242), MIRROR)
local glassCube = set:Block("GlassCube", v(1.8, 1.8, 1.8), CFrame.new(5, 2.2, -6.4), Color3.fromRGB(236, 250, 255), GLASS)
set:Block("GlassPlinth", v(1.6, 1, 1.6), CFrame.new(5, 0.5, -6.4), WHITE, SATIN)
for _, x in { -7.6, 7.6 } do
	for _, z in { -8.6, 5.6 } do
		set:Block("Column", v(1, HEIGHT, 1), CFrame.new(x, HEIGHT / 2, z), WHITE, SATIN)
	end
end

-- --- what moves ---------------------------------------------------------------

-- The green block goes from the blue room to the red one and back. It has a part for each room, as
-- a part that jumped between them would be drawn on the way.
local WAY = SIDE / 2 - 2
local couriers: { Lamp } = {}
for index = 1, 3 do
	local part = set:Neon("Courier", v(0.9, 0.9, 0.9), CFrame.new(0, 2, 0), GREEN, 0)
	part.CanCollide = false
	local bulb = Instance.new("PointLight")
	bulb.Name = "Bulb"
	bulb.Color = GREEN
	bulb.Range = 12
	bulb.Brightness = 0
	bulb.Parent = part
	couriers[index] = { Panel = part, Bulb = bulb }
end

local ROUND, LAMP, BULB, COURIER = 24, 7, 18, 2.5

-- How bright a lamp is, 0 to 1: it is out for the seconds `from` to `to` of a round, and takes one
-- second to go and to come.
local function lit(at: number, from: number, to: number): number
	return 1 - math.clamp(math.min(at - from, to - at) + 0.5, 0, 1)
end

-- Seconds since the start. The attribute `At` begins later, such as at 9, when the red lamp is out.
local begun = script:GetAttribute("At")
local clock = if type(begun) == "number" then begun else 0
RunService.Heartbeat:Connect(function(passed: number)
	clock += math.clamp(passed, 0, 0.1)
	local at = clock % ROUND
	local red, blue = lit(at, 6, 12), lit(at, 14, 20)
	redLamp.Panel.EmissiveStrength, redLamp.Bulb.Brightness = LAMP * red, BULB * red
	blueLamp.Panel.EmissiveStrength, blueLamp.Bulb.Brightness = LAMP * blue, BULB * blue

	-- Metres along its way, out and back in a round, a metre deep into each room at the ends.
	local whole = WIDTH + WAY * 2
	local gone = whole * (0.5 - 0.5 * math.cos(at / ROUND * math.pi * 2))
	local leg = if gone < WAY then 1 elseif gone < WAY + WIDTH then 2 else 3
	local height = 2.4 + 0.5 * math.sin(clock * 1.7)
	local spin = CFrame.Angles(clock * 0.6, clock, 0)
	local x = WIDTH / 2 - (gone - WAY)
	if leg == 1 then
		x = BLUE_ROOM.X - SIDE / 2 + (WAY - gone)
	elseif leg == 3 then
		x = RED_ROOM.X + SIDE / 2 - (gone - WAY - WIDTH)
	end
	for index, courier in couriers do
		local here = index == leg
		courier.Panel.Visible = here
		courier.Panel.EmissiveStrength = if here then COURIER else 0
		courier.Bulb.Brightness = if here then BULB / 8 else 0
	end
	couriers[leg].Panel.CFrame = CFrame.new(x, height, 2) * spin
	glassCube.CFrame = CFrame.new(5, 2.4, -6.4) * CFrame.Angles(0, clock * 0.4, 0)
end)

local pad = Instance.new("SpawnLocation")
pad.Name = "SpawnLocation"
pad.Size = v(4, 0.2, 4)
pad.CFrame = CFrame.new(0, 0.05, 7)
pad.Anchored = true
pad.Visible = false
pad.CanCollide = false
pad.Parent = workspace
