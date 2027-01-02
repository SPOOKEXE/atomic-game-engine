--!strict
-- Doors that lead somewhere else: thin wormhole mouths with tiny throats.
--
-- A hub with a wall of three doors, square, circle and triangle. Each door is
-- a thin mouth whose throat is 1 mm deep, so it reads as a flat doorway with
-- a lensed rim, and walking through it lands in a garden of its own colour
-- far along X. Beside the wall:
--
-- - A shed ten studs across whose door opens into a hall a hundred studs across
--   (the room bigger on the inside).
-- - A hallway that turns right five times. Three turns are in the hub; the
--   third leg would run into the first, so a door in it continues the hallway
--   in another place, where it turns twice more and ends in a yellow room.
--
-- Every door is one mouth pair with both mouths facing the same way, so a body
-- walking through keeps its heading. The client half
-- (`WormholeDoors.client.luau`) cycles fixed views on E.
-- The scene is also the capture scene for `scripts/demos/capture-wormholes.sh`.
--
--     client --script WormholeDoors.luau

local Lighting = game:GetService("Lighting")

-- The hallway and the hall are closed, so the sun does not reach them.
Lighting.Ambient = Color3.new(0.35, 0.35, 0.35)
Lighting.OutdoorAmbient = Color3.new(0.35, 0.35, 0.35)

-- Lengths below are laid out small and multiplied by SCALE at the end, so a
-- character (four wide at its arms, five tall) walks through every door.
local SCALE = 2.5
local WALL_THICKNESS = 0.4
local WALL_HEIGHT = 6
local STRIP = 0.04
local THROAT_DEPTH = 0.001
local THROAT_SOFTNESS = 0.02
local function box(parent: Instance, name: string, cframe: CFrame, size: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = cframe
	part.Color = colour
	part.Parent = parent
	return part
end

local function folder(name: string): Folder
	local made = Instance.new("Folder")
	made.Name = name
	made.Parent = workspace
	return made
end

-- A door shape: the mouth's shape and size, the height of its centre over the
-- floor, and the opening's half width at a height `y` above that centre (nil
-- where the opening does not reach).
type Door = {
	Shape: Enum.WormholeShape,
	Size: Vector3,
	Centre: number,
	HalfWidth: (y: number) -> number?,
	-- X the opening's half width, Y how far its top is above Centre.
	Bound: Vector3,
}

local function squareDoor(halfWidth: number, halfHeight: number): Door
	return {
		Shape = Enum.WormholeShape.Box,
		Size = Vector3.new(halfWidth, halfHeight, 0.05),
		Centre = halfHeight,
		HalfWidth = function(y: number): number?
			return if math.abs(y) <= halfHeight then halfWidth else nil
		end,
		Bound = Vector3.new(halfWidth, halfHeight, 0),
	}
end

-- Sunk below the floor by `sunk`: a circle that only touches the floor
-- narrows to a point there and catches a walker's feet.
local function circleDoor(radius: number, sunk: number): Door
	return {
		Shape = Enum.WormholeShape.Disc,
		Size = Vector3.new(radius, radius, 0.05),
		Centre = radius - sunk,
		HalfWidth = function(y: number): number?
			return if math.abs(y) < radius then math.sqrt(radius * radius - y * y) else nil
		end,
		Bound = Vector3.new(radius, radius, 0),
	}
end

-- Apex up, flat bottom, as `wormhole::FramePieces` builds its frame.
local function triangleDoor(halfSide: number): Door
	local inradius = halfSide / math.sqrt(3)
	return {
		Shape = Enum.WormholeShape.Prism,
		Size = Vector3.new(halfSide, halfSide, 0.05),
		Centre = inradius,
		HalfWidth = function(y: number): number?
			if y < -inradius or y > 2 * inradius then
				return nil
			end
			return halfSide * (2 * inradius - y) / (3 * inradius)
		end,
		Bound = Vector3.new(halfSide, 2 * inradius, 0),
	}
end

-- A wall `width` wide and `height` high centred on `cframe` (on the floor,
-- facing its look vector), with an opening the shape of `door` in its middle.
-- Around the opening the wall is built from horizontal strips, so a round or
-- pointed door is round or pointed in the wall too. Each strip is as narrow as
-- the opening is anywhere in it: a wider one would leave a notch beside the
-- mouth that shows this side of the wall through it.
local function doorWall(parent: Instance, cframe: CFrame, width: number, height: number, door: Door, colour: Color3)
	local half = width / 2
	local boundX = door.Bound.X
	local top = door.Centre + door.Bound.Y
	local function piece(left: number, right: number, low: number, high: number)
		if right - left < 1e-3 or high - low < 1e-3 then
			return
		end
		local centre = Vector3.new((left + right) / 2, (low + high) / 2, 0)
		box(parent, "Wall", cframe * CFrame.new(centre), Vector3.new(right - left, high - low, WALL_THICKNESS), colour)
	end
	piece(-half, -boundX, 0, height)
	piece(boundX, half, 0, height)
	piece(-boundX, boundX, top, height)
	local y = 0
	while y < top - 1e-6 do
		local high = math.min(y + STRIP, top)
		local below = door.HalfWidth(y - door.Centre)
		local above = door.HalfWidth(high - door.Centre)
		if below == nil or above == nil then
			piece(-boundX, boundX, y, high)
		else
			local opening = math.min(below, above)
			piece(-boundX, -opening, y, high)
			piece(opening, boundX, y, high)
		end
		y = high
	end
end

-- One side of a door pair: where its wall stands, how big it is, its colour.
type Side = {Frame: CFrame, Width: number, Height: number, Colour: Color3}

-- One door pair: mouth A in a wall at `from`, mouth B in a wall at `to`, both
-- facing the same way.
local function doorPair(name: string, door: Door, from: Side, to: Side)
	local parent = folder(name)
	doorWall(parent, from.Frame, from.Width, from.Height, door, from.Colour)
	doorWall(parent, to.Frame, to.Width, to.Height, door, to.Colour)
	local fromFrame = from.Frame
	local toFrame = to.Frame
	local near = Instance.new("Wormhole")
	near.Name = `{name}A`
	near.CFrame = fromFrame * CFrame.new(0, door.Centre, 0)
	near.Shape = door.Shape
	near.Size = door.Size
	near.Depth = THROAT_DEPTH
	near.Softness = THROAT_SOFTNESS
	near.Parent = workspace
	local far = Instance.new("Wormhole")
	far.Name = `{name}B`
	far.CFrame = toFrame * CFrame.new(0, door.Centre, 0)
	far.Parent = workspace
	near.Destination = far
end

-- A floor with a ring of pillars, so where you are and how far reads.
local function garden(name: string, origin: Vector3, colour: Color3, pillar: Color3)
	local parent = folder(name)
	box(parent, "Floor", CFrame.new(origin + Vector3.new(0, -0.5, -20)), Vector3.new(60, 1, 60), colour)
	for index = 0, 7 do
		local angle = index * math.pi / 4
		local at = origin + Vector3.new(math.cos(angle) * 14, 3, -20 + math.sin(angle) * 14)
		box(parent, "Pillar", CFrame.new(at), Vector3.new(1.5, 6, 1.5), pillar)
	end
end

-- The hub: a floor, and the wall of three doors along X at z = 0, faced from +Z.
local HUB = folder("Hub")
box(HUB, "Floor", CFrame.new(0, -0.5, 0), Vector3.new(120, 1, 120), Color3.fromRGB(150, 150, 150))
local GARDENS = Vector3.new(1000, 0, 0)
local DOORS: {{Name: string, Door: Door, X: number, Colour: Color3, Pillar: Color3}} = {
	{
		Name = "SquareDoor",
		Door = squareDoor(1, 1.5),
		X = -8,
		Colour = Color3.fromRGB(60, 160, 70),
		Pillar = Color3.fromRGB(230, 240, 230),
	},
	{
		Name = "CircleDoor",
		Door = circleDoor(1.5, 0.2),
		X = 0,
		Colour = Color3.fromRGB(220, 130, 40),
		Pillar = Color3.fromRGB(80, 40, 20),
	},
	{
		Name = "TriangleDoor",
		Door = triangleDoor(2.2),
		X = 8,
		Colour = Color3.fromRGB(130, 60, 200),
		Pillar = Color3.fromRGB(240, 230, 120),
	},
}
for index, row in DOORS do
	local place = GARDENS + Vector3.new(0, 0, (index - 1) * 200)
	garden(`{row.Name}Garden`, place, row.Colour, row.Pillar)
	local wall = Color3.fromRGB(200, 200, 205)
	doorPair(
		row.Name,
		row.Door,
		{Frame = CFrame.new(row.X, 0, 0), Width = 8, Height = WALL_HEIGHT, Colour = wall},
		{Frame = CFrame.new(place), Width = 8, Height = WALL_HEIGHT, Colour = wall}
	)
end

-- The shed: a closed box 4 across before SCALE, its door on the +Z face.
local SHED = Vector3.new(-24, 0, 16)
local SHED_HALF = 2
local SHED_HEIGHT = 4
local shed = folder("Shed")
local shedColour = Color3.fromRGB(120, 80, 50)
box(shed, "Roof", CFrame.new(SHED + Vector3.new(0, SHED_HEIGHT + 0.2, 0)), Vector3.new(4.8, 0.4, 4.8), shedColour)
box(shed, "Back", CFrame.new(SHED + Vector3.new(0, SHED_HEIGHT / 2, -SHED_HALF)), Vector3.new(4.4, SHED_HEIGHT, 0.4), shedColour)
box(shed, "Left", CFrame.new(SHED + Vector3.new(-SHED_HALF, SHED_HEIGHT / 2, 0)), Vector3.new(0.4, SHED_HEIGHT, 4.4), shedColour)
box(shed, "Right", CFrame.new(SHED + Vector3.new(SHED_HALF, SHED_HEIGHT / 2, 0)), Vector3.new(0.4, SHED_HEIGHT, 4.4), shedColour)

-- The hall: forty across before SCALE, its door in the +Z wall, the inside at -Z.
local HALL = Vector3.new(2000, 0, 0)
local HALL_HALF = 20
local HALL_HEIGHT = 12
local hall = folder("Hall")
local hallColour = Color3.fromRGB(235, 225, 200)
box(hall, "Floor", CFrame.new(HALL + Vector3.new(0, -0.5, -HALL_HALF)), Vector3.new(2 * HALL_HALF, 1, 2 * HALL_HALF), Color3.fromRGB(90, 60, 40))
box(hall, "Ceiling", CFrame.new(HALL + Vector3.new(0, HALL_HEIGHT + 0.5, -HALL_HALF)), Vector3.new(2 * HALL_HALF, 1, 2 * HALL_HALF), hallColour)
box(hall, "Back", CFrame.new(HALL + Vector3.new(0, HALL_HEIGHT / 2, -2 * HALL_HALF)), Vector3.new(2 * HALL_HALF, HALL_HEIGHT, 0.4), hallColour)
box(hall, "Left", CFrame.new(HALL + Vector3.new(-HALL_HALF, HALL_HEIGHT / 2, -HALL_HALF)), Vector3.new(0.4, HALL_HEIGHT, 2 * HALL_HALF), hallColour)
box(hall, "Right", CFrame.new(HALL + Vector3.new(HALL_HALF, HALL_HEIGHT / 2, -HALL_HALF)), Vector3.new(0.4, HALL_HEIGHT, 2 * HALL_HALF), hallColour)
for row = 0, 2 do
	for column = 0, 2 do
		local at = HALL + Vector3.new(-12 + column * 12, HALL_HEIGHT / 2, -8 - row * 12)
		box(hall, "Column", CFrame.new(at), Vector3.new(1.5, HALL_HEIGHT, 1.5), Color3.fromRGB(70, 110, 170))
	end
end
-- The shed's front and the hall's front wall, each with the same square door.
doorPair(
	"ShedDoor",
	squareDoor(1, 1.5),
	{Frame = CFrame.new(SHED + Vector3.new(0, 0, SHED_HALF)), Width = 2 * SHED_HALF + 0.4, Height = SHED_HEIGHT, Colour = shedColour},
	{Frame = CFrame.new(HALL), Width = 2 * HALL_HALF, Height = HALL_HEIGHT, Colour = hallColour}
)

-- The hallway: three wide and four high before SCALE, made of axis-aligned legs.
local HALLWAY = Vector3.new(24, 0, 30)
local HALLWAY_WIDTH = 3
local HALLWAY_HEIGHT = 4
local hallway = folder("Hallway")
local hallwayColour = Color3.fromRGB(180, 200, 220)
-- The hallway lies on the floor of the hub, so its own floor stands a hair higher: two floors at one
-- height would both claim the same pixels.
local HALLWAY_FLOOR = -0.49
local function leg(parent: Instance, from: Vector3, to: Vector3, colour: Color3)
	local middle = (from + to) / 2
	local along = to - from
	local length = along.Magnitude
	local across = Vector3.new(-along.Unit.Z, 0, along.Unit.X)
	local size = if math.abs(along.X) > 0 then Vector3.new(length, 1, HALLWAY_WIDTH) else Vector3.new(HALLWAY_WIDTH, 1, length)
	local wallSize = if math.abs(along.X) > 0 then Vector3.new(length, HALLWAY_HEIGHT, 0.4) else Vector3.new(0.4, HALLWAY_HEIGHT, length)
	box(parent, "Floor", CFrame.new(middle + Vector3.new(0, HALLWAY_FLOOR, 0)), size, Color3.fromRGB(70, 70, 80))
	box(parent, "Ceiling", CFrame.new(middle + Vector3.new(0, HALLWAY_HEIGHT + 0.5, 0)), size, colour)
	for _, sign in {-1, 1} do
		box(parent, "Wall", CFrame.new(middle + across * sign * (HALLWAY_WIDTH / 2 + 0.2) + Vector3.new(0, HALLWAY_HEIGHT / 2, 0)), wallSize, colour)
	end
end
-- A right-hand corner at `at`, entered heading `inward` and left heading
-- `outward`: a floor and ceiling square and the two walls on its outside.
local function corner(parent: Instance, at: Vector3, inward: Vector3, outward: Vector3, colour: Color3)
	local square = Vector3.new(HALLWAY_WIDTH + 0.8, 1, HALLWAY_WIDTH + 0.8)
	box(parent, "Floor", CFrame.new(at + Vector3.new(0, HALLWAY_FLOOR, 0)), square, Color3.fromRGB(70, 70, 80))
	box(parent, "Ceiling", CFrame.new(at + Vector3.new(0, HALLWAY_HEIGHT + 0.5, 0)), square, colour)
	for _, facing in {inward, -outward} do
		local size = if math.abs(facing.X) > 0 then Vector3.new(0.4, HALLWAY_HEIGHT, HALLWAY_WIDTH + 0.8) else Vector3.new(HALLWAY_WIDTH + 0.8, HALLWAY_HEIGHT, 0.4)
		box(parent, "Wall", CFrame.new(at + facing * (HALLWAY_WIDTH / 2 + 0.2) + Vector3.new(0, HALLWAY_HEIGHT / 2, 0)), size, colour)
	end
end
local NORTH = Vector3.new(0, 0, -1)
local WEST = Vector3.new(-1, 0, 0)
local SOUTH = Vector3.new(0, 0, 1)
local EAST = Vector3.new(1, 0, 0)
local LEG = 12
local CORNER = HALLWAY_WIDTH / 2 + 0.4
-- Six legs, each a right turn from the one before: north, east, south and
-- west here, then west, north and east beyond the door.
local turn1 = HALLWAY + NORTH * LEG
local turn2 = turn1 + EAST * LEG
local turn3 = turn2 + SOUTH * (LEG / 2)
leg(hallway, HALLWAY, turn1 + SOUTH * CORNER, hallwayColour)
corner(hallway, turn1, NORTH, EAST, hallwayColour)
leg(hallway, turn1 + EAST * CORNER, turn2 + WEST * CORNER, hallwayColour)
corner(hallway, turn2, EAST, SOUTH, hallwayColour)
leg(hallway, turn2 + SOUTH * CORNER, turn3 + NORTH * CORNER, hallwayColour)
corner(hallway, turn3, SOUTH, WEST, hallwayColour)
-- Leg 4 heads west toward leg 1; a door halfway along continues it elsewhere.
local doorAt = turn3 + WEST * (LEG / 2)
leg(hallway, turn3 + WEST * CORNER, doorAt, hallwayColour)
local ELSEWHERE = Vector3.new(3000, 0, 0)
local farColour = Color3.fromRGB(220, 190, 160)
local elsewhere = folder("HallwayElsewhere")
local turn4 = ELSEWHERE + WEST * (LEG / 2)
local turn5 = turn4 + NORTH * LEG
leg(elsewhere, ELSEWHERE, turn4 + EAST * CORNER, farColour)
corner(elsewhere, turn4, WEST, NORTH, farColour)
leg(elsewhere, turn4 + NORTH * CORNER, turn5 + SOUTH * CORNER, farColour)
corner(elsewhere, turn5, NORTH, EAST, farColour)
local endRoom = turn5 + EAST * (LEG / 2)
leg(elsewhere, turn5 + EAST * CORNER, endRoom, farColour)
box(elsewhere, "End", CFrame.new(endRoom + Vector3.new(0.2, HALLWAY_HEIGHT / 2, 0)), Vector3.new(0.4, HALLWAY_HEIGHT, HALLWAY_WIDTH), Color3.fromRGB(240, 210, 40))
-- The door: both mouths face west (their Z axis along the leg), in a wall
-- across the hallway at each end.
local facingWest = CFrame.fromMatrix(Vector3.zero, NORTH, Vector3.yAxis, EAST)
doorPair(
	"HallwayDoor",
	squareDoor(1, 1.5),
	{Frame = CFrame.new(doorAt) * facingWest, Width = HALLWAY_WIDTH, Height = HALLWAY_HEIGHT, Colour = hallwayColour},
	{Frame = CFrame.new(ELSEWHERE) * facingWest, Width = HALLWAY_WIDTH, Height = HALLWAY_HEIGHT, Colour = farColour}
)

-- Everything to its walkable size: positions and part sizes by SCALE, and
-- each mouth's opening (not its thin depth or 1 mm throat).
for _, item in workspace:GetDescendants() do
	if item:IsA("BasePart") then
		local part = item :: BasePart
		part.Size *= SCALE
		part.CFrame = part.CFrame.Rotation + part.Position * SCALE
	elseif item:IsA("Wormhole") then
		local mouth = item :: Wormhole
		mouth.Size = Vector3.new(mouth.Size.X * SCALE, mouth.Size.Y * SCALE, mouth.Size.Z)
		mouth.CFrame = mouth.CFrame.Rotation + mouth.CFrame.Position * SCALE
	end
end

workspace:SetAttribute("WormholeDoorsReady", true)

-- A sky, so open ground meets something instead of black, and each mouth's
-- cube shows it where it saw no geometry.
local sky = Instance.new("SkyboxCompute")
sky.Parent = game:GetService("Lighting")
