--!strict
-- A hall that never ends, whichever way you look. Two mirrors that face each other repeat it to the
-- north and the south. The doorways in its side walls are the two mouths of one wormhole, so
-- behind the right wall comes the left one, and the hall repeats that way too. A monitor on the
-- wall films itself.
--
-- How deep, how sharp and how dear the views inside the picture are is written in the frame,
-- `RecursionHall.pipeline`, and not in this script:
--
--   - `reflections` states the mirrors: 3 levels, each 0.7 of the size of the one
--     that shows it, and 1.5 megapixels a frame for all of them together;
--   - `geometry` states the render cameras: 0.75 of their size, 0.2 megapixels a
--     frame, drawn with the frame named `feed`, which has no shadows, no weather and
--     no mirrors.
--
-- Open the set in Studio, change a number and the picture and the times by depth
-- change with it. The monitor shows its own last picture, so it goes one level
-- deeper every time it draws.
--
-- Run it:
--
--     client --script RecursionHall.luau --render-pipeline RecursionHall.pipeline

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")
local DemoSet = require((script :: any).DemoSet)

local v = Vector3.new

local WIDTH, HEIGHT, LENGTH = 16, 9, 26
-- The doorway in both side walls: metres along the hall, its width and its height.
local DOOR_AT, DOOR, DOOR_HEIGHT = 7, 6, 6
local QUARTER = math.pi / 2

Lighting.ClockTime = 0
Lighting.Brightness = 0
Lighting.Ambient = Color3.fromRGB(16, 17, 26)
Lighting.OutdoorAmbient = Color3.fromRGB(16, 17, 26)
local bloom = Instance.new("BloomEffect")
bloom.Intensity = 0.14
bloom.Threshold = 1
bloom.Radius = 12
bloom.Parent = Lighting

local set = DemoSet.New(workspace)
local STONE = set:Finish("Stone", 60, 0)
local PLASTER = set:Finish("Plaster", 190, 0)
local BRASS = set:Finish("Brass", 70, 255)
local GOLD = Color3.fromRGB(226, 160, 74)
local EMBER, TIDE = Color3.fromRGB(255, 122, 48), Color3.fromRGB(64, 156, 255)

-- --- the hall -----------------------------------------------------------------

-- A floor of two tones, so each level of reflection can be counted along it.
for index = 0, 12 do
	for lane = 0, 7 do
		local dark = (index + lane) % 2 == 0
		local tone = if dark then Color3.fromRGB(30, 32, 44) else Color3.fromRGB(150, 146, 140)
		set:Block("Tile", v(2, 1, 2), CFrame.new(-7 + lane * 2, -0.5, -12 + index * 2), tone, STONE)
	end
end
set:Block("Ceiling", v(WIDTH + 1, 0.5, LENGTH + 1), CFrame.new(0, HEIGHT + 0.25, 0), Color3.fromRGB(44, 46, 66), PLASTER)
for _, side in { -1, 1 } do
	local tint = if side < 0 then Color3.fromRGB(104, 72, 96) else Color3.fromRGB(62, 86, 112)
	-- The wall's X runs to -Z, so the doorway is on the other side of its middle.
	set:Wall("SideWall", Vector2.new(LENGTH + 1, HEIGHT), 0.5, CFrame.new(side * (WIDTH / 2 + 0.25), 0, 0) * CFrame.Angles(0, QUARTER, 0), tint, {
		{ At = -DOOR_AT, Width = DOOR, Height = DOOR_HEIGHT },
	}, PLASTER)
	-- Brass round the doorway, and a line of light inside it.
	for _, edge in { -1, 1 } do
		set:Block("Trim", v(0.4, DOOR_HEIGHT, 0.35), CFrame.new(side * (WIDTH / 2 - 0.2), DOOR_HEIGHT / 2, DOOR_AT + edge * (DOOR / 2 + 0.17)), GOLD, BRASS)
	end
	-- What the deepest doorway shows, which has no picture of its own: a plain passage.
	set:Block("Passage", v(9, 0.5, DOOR), CFrame.new(side * (WIDTH / 2 + 5), -0.25, DOOR_AT), Color3.fromRGB(70, 70, 84), PLASTER)
	set:Block("Passage", v(9, 0.5, DOOR), CFrame.new(side * (WIDTH / 2 + 5), DOOR_HEIGHT + 0.25, DOOR_AT), Color3.fromRGB(44, 46, 66), PLASTER)
	set:Block("Passage", v(0.5, DOOR_HEIGHT, DOOR), CFrame.new(side * (WIDTH / 2 + 9.6), DOOR_HEIGHT / 2, DOOR_AT),
		if side < 0 then Color3.fromRGB(62, 86, 112) else Color3.fromRGB(104, 72, 96), PLASTER)
	for _, edge in { -1, 1 } do
		set:Block("Passage", v(9, DOOR_HEIGHT, 0.5), CFrame.new(side * (WIDTH / 2 + 5), DOOR_HEIGHT / 2, DOOR_AT + edge * (DOOR / 2 + 0.25)), tint, PLASTER)
	end
	local passageLamp = Instance.new("PointLight")
	passageLamp.Color = Color3.fromRGB(255, 214, 170)
	passageLamp.Brightness = 9
	passageLamp.Range = 9
	passageLamp.Shadows = false
	local holder = set:Block("PassageLamp", v(0.1, 0.1, 0.1), CFrame.new(side * (WIDTH / 2 + 4), DOOR_HEIGHT - 1, DOOR_AT), Color3.new())
	holder.Visible = false
	passageLamp.Parent = holder
	set:Block("Trim", v(0.4, 0.35, DOOR + 0.7), CFrame.new(side * (WIDTH / 2 - 0.2), DOOR_HEIGHT + 0.17, DOOR_AT), GOLD, BRASS)
end
set:Doorway(
	"Side",
	CFrame.new(-WIDTH / 2, 0, DOOR_AT) * CFrame.Angles(0, -QUARTER, 0),
	CFrame.new(WIDTH / 2, 0, DOOR_AT) * CFrame.Angles(0, QUARTER, 0),
	DOOR,
	DOOR_HEIGHT
)

-- Ribs over the hall, each with a line of light, warm at one end and cold at the other.
for index = 0, 4 do
	local z = -10.4 + index * 5.2
	local colour = EMBER:Lerp(TIDE, index / 4)
	for _, side in { -1, 1 } do
		if math.abs(z - DOOR_AT) > DOOR / 2 + 0.7 then
			set:Block("Column", v(0.8, HEIGHT, 0.8), CFrame.new(side * (WIDTH / 2 - 0.4), HEIGHT / 2, z), Color3.fromRGB(120, 116, 128), PLASTER)
			set:Neon("ColumnLight", v(0.06, HEIGHT - 2, 0.16), CFrame.new(side * (WIDTH / 2 - 0.82), HEIGHT / 2, z), colour, 1.8)
		end
	end
	set:Block("Rib", v(WIDTH, 0.6, 0.8), CFrame.new(0, HEIGHT - 0.3, z), Color3.fromRGB(120, 116, 128), PLASTER)
	set:Neon("RibLight", v(WIDTH - 2, 0.06, 0.16), CFrame.new(0, HEIGHT - 0.62, z), colour, 1.8)
	local lamp = Instance.new("PointLight")
	lamp.Color = colour:Lerp(Color3.new(1, 1, 1), 0.25)
	lamp.Brightness = 11
	lamp.Range = 13
	local holder = set:Block("RibLamp", v(0.1, 0.1, 0.1), CFrame.new(0, HEIGHT - 1, z), Color3.new())
	holder.Visible = false
	lamp.Parent = holder
end

local function mirror(name: string, z: number, face: Enum.NormalId)
	local pane = set:Block(name, v(WIDTH, HEIGHT, 0.4), CFrame.new(0, HEIGHT / 2, z), Color3.new(1, 1, 1))
	pane.CastShadow = false
	local reflection = Instance.new("SurfaceCamera")
	reflection.Name = "Reflection"
	reflection.SurfaceSize = v(1024, 576, 0)
	reflection.Face = face
	reflection.Parent = pane
	-- A bright frame in the plane of the glass, so each level is a smaller ring.
	local inner = z - math.sign(z) * 0.3
	set:Block(name .. "Top", v(WIDTH, 0.35, 0.3), CFrame.new(0, HEIGHT - 0.17, inner), GOLD, BRASS)
	set:Block(name .. "Left", v(0.35, HEIGHT, 0.3), CFrame.new(-WIDTH / 2 + 0.17, HEIGHT / 2, inner), GOLD, BRASS)
	set:Block(name .. "Right", v(0.35, HEIGHT, 0.3), CFrame.new(WIDTH / 2 - 0.17, HEIGHT / 2, inner), GOLD, BRASS)
end
mirror("MirrorNorth", -LENGTH / 2 - 0.2, Enum.NormalId.Back)
mirror("MirrorSouth", LENGTH / 2 + 0.2, Enum.NormalId.Front)

-- What stands behind each mirror, laid out as its reflection. The picture in a doorway leaves
-- mirrors out, so there the hall goes on through the place where one hangs.
for _, side in { -1, 1 } do
	local away, warm = side * LENGTH / 2, if side < 0 then EMBER else TIDE
	for row = 1, 5 do
		for lane = 0, 7 do
			-- The first row past the glass is the last one before it again.
			local dark = (row - 1 + lane) % 2 == 0
			local tone = if dark then Color3.fromRGB(30, 32, 44) else Color3.fromRGB(150, 146, 140)
			set:Block("Tile", v(2, 1, 2), CFrame.new(-7 + lane * 2, -0.5, away + side * (row * 2 - 1 + 0.4)), tone, STONE)
		end
	end
	local middle = away + side * 5.6
	set:Block("Ceiling", v(WIDTH + 1, 0.5, 10.4), CFrame.new(0, HEIGHT + 0.25, middle), Color3.fromRGB(44, 46, 66), PLASTER)
	for _, across in { -1, 1 } do
		local tint = if across < 0 then Color3.fromRGB(104, 72, 96) else Color3.fromRGB(62, 86, 112)
		set:Block("SideWall", v(0.5, HEIGHT, 10.4), CFrame.new(across * (WIDTH / 2 + 0.25), HEIGHT / 2, middle), tint, PLASTER)
		set:Neon("ColumnLight", v(0.06, HEIGHT - 2, 0.16), CFrame.new(across * (WIDTH / 2 - 0.1), HEIGHT / 2, away + side * 3), warm, 1.8)
	end
	set:Block("EndWall", v(WIDTH, HEIGHT, 0.5), CFrame.new(0, HEIGHT / 2, away + side * 10.6), Color3.fromRGB(70, 70, 84), PLASTER)
	set:Block("Rib", v(WIDTH, 0.6, 0.8), CFrame.new(0, HEIGHT - 0.3, away + side * 3), Color3.fromRGB(120, 116, 128), PLASTER)
	set:Neon("RibLight", v(WIDTH - 2, 0.06, 0.16), CFrame.new(0, HEIGHT - 0.62, away + side * 3), warm, 1.8)
	local lamp = Instance.new("PointLight")
	lamp.Color = warm:Lerp(Color3.new(1, 1, 1), 0.25)
	lamp.Brightness = 11
	lamp.Range = 12
	lamp.Shadows = false
	local holder = set:Block("RibLamp", v(0.1, 0.1, 0.1), CFrame.new(0, HEIGHT - 1, away + side * 4), Color3.new())
	holder.Visible = false
	lamp.Parent = holder
end

-- --- what stands and moves in it ------------------------------------------------

-- Two lamps on posts, and rings of blocks that turn within one another between them.
for _, post in { { X = -4.8, Z = -7.8, Colour = EMBER }, { X = 4.8, Z = -3, Colour = TIDE } } do
	set:Block("Post", v(0.7, 3, 0.7), CFrame.new(post.X, 1.5, post.Z), Color3.fromRGB(40, 42, 48), STONE)
	set:Neon("PostLamp", v(1.3, 1.3, 1.3), CFrame.new(post.X, 3.7, post.Z), post.Colour, 2.2).Shape = Enum.PartType.Ball
	local lamp = Instance.new("PointLight")
	lamp.Color = post.Colour
	lamp.Brightness = 18
	lamp.Range = 11
	lamp.Shadows = true
	local holder = set:Block("PostGlow", v(0.1, 0.1, 0.1), CFrame.new(post.X * 0.8, 3.7, post.Z), Color3.new())
	holder.Visible = false
	lamp.Parent = holder
end

local HEART = CFrame.new(0, 4.2, -6)
local moving: { Instance }, frames: { CFrame } = {}, {}
type Ring = { First: number, Count: number, Radius: number, Pace: number, Axis: Vector3 }
local rings: { Ring } = {}
for index, ring in { { 10, 1.5, 1.1, v(1, 0.2, 0) }, { 16, 2.3, -0.7, v(0.2, 0, 1) }, { 22, 3.1, 0.45, v(0.7, 0.7, 0.1) } } do
	local count, radius = ring[1] :: number, ring[2] :: number
	table.insert(rings, { First = #moving, Count = count, Radius = radius, Pace = ring[3] :: number, Axis = (ring[4] :: Vector3).Unit })
	for piece = 1, count do
		local colour = Color3.fromHSV((piece / count + index * 0.2) % 1, 0.75, 0.9)
		local block: Part = set:Block("RingBlock", v(0.5, 0.34, 0.5), HEART, colour, if piece % 2 == 0 then BRASS else PLASTER)
		table.insert(moving, block)
	end
end
set:Neon("Heart", Vector3.one * 1.1, HEART, Color3.fromRGB(255, 196, 110), 2.6).Shape = Enum.PartType.Ball
local heartLight = Instance.new("PointLight")
heartLight.Color = Color3.fromRGB(255, 214, 150)
heartLight.Brightness = 24
heartLight.Range = 14
heartLight.Shadows = true
local heartHolder = set:Block("HeartGlow", v(0.1, 0.1, 0.1), HEART, Color3.new())
heartHolder.Visible = false
heartLight.Parent = heartHolder

-- A line of lit cubes that goes in at one side and has never come to an end. It is as long as two
-- halls: what is past a wall is behind it, and the doorway shows it as what comes next.
local CUBES = 16
local firstCube = #moving
for index = 1, CUBES do
	local colour = Color3.fromHSV((index % 8) / 8, 0.9, 1)
	local walker: Part = set:Neon("Walker", Vector3.one * 0.62, CFrame.new(0, 2, DOOR_AT), colour, 1.7)
	table.insert(moving, walker)
end
for _, part in moving do
	(part :: Part).CanCollide = false
end

-- --- the monitor and the camera that films it -----------------------------------

local camera = Instance.new("RenderCamera")
camera.Name = "HallCamera"
camera.CFrame = CFrame.lookAt(v(4.4, 5.2, 1.6), v(-8, 4.4, -1.4))
camera.FieldOfView = 46
camera.ImageWidth = 640
camera.ImageHeight = 400
camera.FPS = 30
camera.Parent = workspace

set:Block("MonitorFrame", v(0.3, 5.4, 8.4), CFrame.new(-7.85, 4.5, -1.4), Color3.fromRGB(20, 20, 24), STONE)
local monitor = set:Block("Monitor", v(0.2, 5, 8), CFrame.new(-7.65, 4.5, -1.4), Color3.new(0, 0, 0))
local picture = Instance.new("Decal")
picture.Face = Enum.NormalId.Right
picture.Texture = camera.ContentId
picture.Parent = monitor

DemoSet.HandTour(script, (script :: any).DemoTour)

local elapsed = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += math.clamp(deltaTime, 0, 0.1)
	for _, ring in rings do
		local turn = HEART * CFrame.fromAxisAngle(ring.Axis, elapsed * ring.Pace)
		for piece = 1, ring.Count do
			frames[ring.First + piece] = turn * CFrame.Angles(0, piece / ring.Count * math.pi * 2, 0) * CFrame.new(0, 0, ring.Radius)
		end
	end
	for index = 1, CUBES do
		local x = (index * WIDTH * 2 / CUBES + elapsed * 1.6) % (WIDTH * 2) - WIDTH
		-- The wave fits the hall once, so it goes on through the doorway.
		local height = 2.4 + 0.7 * math.sin(x / WIDTH * math.pi * 2 + elapsed)
		frames[firstCube + index] = CFrame.new(x, height, DOOR_AT) * CFrame.Angles(elapsed + x, x, 0)
	end
	workspace:BulkMoveTo(moving, frames)
end)
