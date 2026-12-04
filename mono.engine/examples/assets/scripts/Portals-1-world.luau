--!strict
-- A square building with four quarters and three rooms in it.
--
-- **The shape is the whole demonstration, so it is worth stating before any
-- code.** From outside this is an ordinary block: eighty metres square, one
-- door in the west wall, four quarters' worth of building. Inside there are
-- three rooms - hall, library, garden - laid out clockwise around the middle,
-- and the fourth quarter is walled off with no way in.
--
-- The way round is a loop. Out of the hall through its east doorway into the
-- library, out of the library through its south doorway into the garden, then
-- **straight through the garden's west wall and back into the hall**, which is
-- where the fourth quarter should have been. Three rooms, three right turns,
-- and you are where you started facing the way you set off.
--
-- A square needs four. That missing quarter-turn is the point: the middle of
-- this building is a cone point with ninety degrees of angle missing, and
-- walking a lap around it turns you a quarter more than you turned yourself.
-- Nothing in the engine knows that. It is one `Wormhole` pair.
--
-- ## Why the pair below is a corner and not a corridor
--
-- The two mouths are the two inner walls that bound the empty quarter: the
-- hall's south wall, which runs east-west, and the garden's west wall, which
-- runs north-south. They are **perpendicular to each other**, so the map
-- between them carries a quarter turn - walk west out of the garden and you
-- come out walking north into the hall, having turned nothing yourself.
--
-- That is where the deficit lives. An earlier version of this scene put three
-- rooms three hundred metres apart and paired parallel walls, which is an
-- impossible *adjacency* - two rooms through opposite walls of a third. This is
-- an impossible *angle*, it fits in one building, and you can walk it.
--
-- **The gluing is coherent**, which is the one thing that had to be got right
-- by hand: the end of each wall at the middle of the building maps to the
-- other wall's end at the middle. Get that backwards and the corner is a twist
-- rather than a cone - every check still passes and the room arrives mirrored.
--
-- ## What you can and cannot do
--
-- **You can walk through it.** A body or character that enters the doorway
-- rides its 1 mm throat and leaves the other wall, so a character walks the
-- loop - press Play in the studio, or host this file with
-- `scripts/demos/run-local-server.sh`. The `SpawnLocation` below is inside the
-- door for exactly that.
--
-- The camera and a demo character at the bottom of this file both walk the lap:
-- in through the door, round the three rooms, through the doorway, round
-- again, forever. Neither route performs its own teleport, so the traversal
-- system is what closes the lap.
--
-- ## The look
--
-- Checkers, out of parts, because this engine's textures come off a CDN and a
-- demo that needs `--cdn` to be legible is a demo that usually is not run. A
-- flat colour is also the worst possible surface to judge a doorway by: no
-- pattern means no parallax, and no parallax means a hole and a painted mural
-- look the same. Eight hundred five-metre tiles is a rounding error against
-- `SkyGrid.luau` and it gives every surface something to slide against.

local RunService = game:GetService("RunService")
local CharacterService = game:GetService("CharacterService")

-- ## One grid, and everything measured off it
--
-- Every distance the layout is measured in is a multiple of `TILE`, so no wall
-- ends mid-tile and no doorway is a tile and a half wide. A scene laid out this
-- way cannot drift out of agreement with itself the way one with independent
-- constants can. The two thicknesses below are the exception and say why.
local TILE = 5
local ROOM = TILE * 8
local HALF = ROOM / 2

-- The building is two rooms across, so its outer wall is `ROOM` from the
-- middle and each room's centre is `HALF`.
local OUTER = ROOM

local WALL_HEIGHT = TILE * 3
local WALL_THICKNESS = 2

-- Two tiles wide and two high, which leaves a lintel row above every opening.
local DOOR_HALF = TILE
local DOOR_HEIGHT = TILE * 2

local GROUND = 240
local GROUND_TILE = 20


type Checker = { A: Color3, B: Color3 }

local GRASS: Checker = { A = Color3.fromRGB(104, 176, 72), B = Color3.fromRGB(142, 204, 96) }
-- **Near white, because a wall in this engine is as bright as its albedo lets
-- it be.** The renderer's ambient term is a constant 0.26 and the sun is a
-- fixed direction, so an interior face turned away from it is lit by ambient
-- alone - a mid-grey wall comes out at a quarter of mid-grey, which is black
-- with a hint. The checker is what keeps it readable at that brightness.
local STONE: Checker = { A = Color3.fromRGB(242, 242, 246), B = Color3.fromRGB(178, 178, 186) }
local ROOF: Checker = { A = Color3.fromRGB(26, 26, 26), B = Color3.fromRGB(52, 52, 52) }

-- **A floor colour per room, and that is how you tell where you are.** Through
-- a hole the floor arrives before anything else does, so three rooms that
-- differ only in furniture are three rooms nobody can tell apart at a glance.
local BLUE: Checker = { A = Color3.fromRGB(0, 132, 214), B = Color3.fromRGB(122, 200, 240) }
local RED: Checker = { A = Color3.fromRGB(196, 20, 30), B = Color3.fromRGB(140, 14, 22) }
local LIME: Checker = { A = Color3.fromRGB(150, 220, 40), B = Color3.fromRGB(96, 184, 32) }

local PAD = Color3.fromRGB(38, 114, 216)

type Room = {
	Name: string,
	Centre: Vector3,
	Floor: Checker,
	Accent: Color3,
}

-- Clockwise from the north-west, which is the order the walk visits them in.
-- The fourth quarter - south-west, behind the two mouths - is not in this list
-- because it is not a room: it has outer walls so the building is a square from
-- outside, and no floor, no ceiling and no door, because nothing can ever be in
-- it to see them.
local HALL: Room = {
	Name = "Hall",
	Centre = Vector3.new(-HALF, 0, -HALF),
	Floor = BLUE,
	Accent = Color3.fromRGB(90, 190, 255),
}
-- **The library is the one through the doorway and the garden is the one
-- through the hole**, and their colours are that way round on purpose: the
-- ordinary adjacency is the quiet green one and the impossible one is the red
-- that catches the eye from the middle of the hall.
local LIBRARY: Room = {
	Name = "Library",
	Centre = Vector3.new(HALF, 0, -HALF),
	Floor = LIME,
	Accent = Color3.fromRGB(180, 255, 90),
}
local GARDEN: Room = {
	Name = "Garden",
	Centre = Vector3.new(HALF, 0, HALF),
	Floor = RED,
	Accent = Color3.fromRGB(255, 110, 90),
}

local ROOMS: { Room } = { HALL, LIBRARY, GARDEN }

-- **Anchored and shadowless, all of it.** Anchored because scenery the solver
-- may move is scenery that ends up somewhere else after a character has leaned
-- on it, and an anchored part carries no rigid body at all. Shadowless because
-- a room with four walls and a lid would otherwise rake its own floor with
-- shadow and bury everything this scene exists to show.
local function block(name: string, size: Vector3, at: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.CastShadow = false
	part.Size = size
	part.Position = at
	part.Color = colour
	part.Parent = workspace
	return part
end

local function shadeOf(shade: Checker, index: number): Color3
	return if index % 2 == 0 then shade.A else shade.B
end

-- A square of tiles lying flat, centred on `at`, used for every floor, every
-- ceiling and the grass. `keepOut` drops the tiles whose centre is inside a
-- centred square of that half-width, which is how the lawn makes room for the
-- building rather than z-fighting its floors.
local function tileFloor(
	name: string,
	at: Vector3,
	extent: number,
	tile: number,
	thickness: number,
	shade: Checker,
	keepOut: number?
)
	local steps = math.floor(extent / tile)

	for row = 0, steps - 1 do
		for column = 0, steps - 1 do
			local offset = Vector3.new((column + 0.5) * tile - extent / 2, 0, (row + 0.5) * tile - extent / 2)

			if keepOut ~= nil and math.abs(offset.X) < keepOut and math.abs(offset.Z) < keepOut then
				continue
			end

			block(name, Vector3.new(tile, thickness, tile), at + offset, shadeOf(shade, row + column))
		end
	end
end

-- One room-length of wall, tiled, standing on the floor at `at` and running
-- `ROOM` metres along `axis`. `door` cuts the two-by-two opening out of the
-- middle - every doorway in this scene is in the middle of its wall, because
-- the walk goes room centre to room centre and a door anywhere else would put a
-- kink in it.
local function tileWall(name: string, at: Vector3, axis: Vector3, tile: Vector3, shade: Checker, door: boolean)
	local columns = math.floor(ROOM / TILE)
	local rows = math.floor(WALL_HEIGHT / TILE)

	for column = 0, columns - 1 do
		local along = (column + 0.5) * TILE - ROOM / 2

		for row = 0, rows - 1 do
			local height = (row + 0.5) * TILE

			if door and math.abs(along) < DOOR_HALF and height < DOOR_HEIGHT then
				continue
			end

			block(name, tile, at + axis * along + Vector3.new(0, height, 0), shadeOf(shade, column + row))
		end
	end
end

local ALONG_X = Vector3.new(1, 0, 0)
local ALONG_Z = Vector3.new(0, 0, 1)

local WALL_X = Vector3.new(TILE, TILE, WALL_THICKNESS)
local WALL_Z = Vector3.new(WALL_THICKNESS, TILE, TILE)

-- --- the ground, and the three rooms that have one ------------------------

-- Clear of a baseplate's top face at y = 0: coplanar surfaces do not flicker in
-- this engine, they resolve stably to whichever one the draw order happens to
-- favour. `scripts/demos/zfight-scan.sh` holds the control for that.
local GROUND_LIFT = 0.01

tileFloor("Ground", Vector3.new(0, -0.5 + GROUND_LIFT, 0), GROUND, GROUND_TILE, 1, GRASS, OUTER)

for _, room in ROOMS do
	tileFloor(room.Name .. "Floor", room.Centre + Vector3.new(0, -0.5 + GROUND_LIFT, 0), ROOM, TILE, 1, room.Floor)
	tileFloor(room.Name .. "Ceiling", room.Centre + Vector3.new(0, WALL_HEIGHT + 0.5, 0), ROOM, TILE, 1, ROOF)

	-- **A lamp per room, and it is a pool of light rather than room lighting.**
	-- A world's `Lighting` service round-trips and nothing reads it -
	-- `scene::LightingServiceComponent` says so in as many words - so the only
	-- light a scene can actually add is a `PointLight`, and `opaque.frag`'s
	-- falloff is a windowed inverse square. Over a forty-metre room that cannot
	-- be flat: whatever brightness lights the far corner blows out the ceiling
	-- it hangs from. So this is authored as what it can be - a fitting with
	-- light under it, brightest at the middle of the room the walk turns in.
	--
	-- **A hundred and twenty is not a typo.** `Brightness = 1` against
	-- `1 / (1 + d²)` is invisible at any distance a room has; the number that
	-- reads as "a lamp" at ten metres is two orders up, and `Range` is only the
	-- cutoff the window closes at.
	local fitting = block(
		room.Name .. "Lamp",
		Vector3.new(TILE / 2, 0.5, TILE / 2),
		room.Centre + Vector3.new(0, WALL_HEIGHT - 1, 0),
		Color3.fromRGB(255, 250, 235)
	)
	fitting.CanCollide = false

	local bulb = Instance.new("PointLight")
	bulb.Name = "Bulb"
	bulb.Color = Color3.fromRGB(255, 248, 232)
	bulb.Brightness = 120
	bulb.Range = 60
	bulb.Parent = fitting
end

-- --- the outside, which is a plain square with one door in it -------------

tileWall("HallNorth", Vector3.new(-HALF, 0, -OUTER), ALONG_X, WALL_X, STONE, false)
tileWall("LibraryNorth", Vector3.new(HALF, 0, -OUTER), ALONG_X, WALL_X, STONE, false)
tileWall("LibraryEast", Vector3.new(OUTER, 0, -HALF), ALONG_Z, WALL_Z, STONE, false)
tileWall("GardenEast", Vector3.new(OUTER, 0, HALF), ALONG_Z, WALL_Z, STONE, false)
tileWall("GardenSouth", Vector3.new(HALF, 0, OUTER), ALONG_X, WALL_X, STONE, false)

-- The two that face the quarter nobody can reach. They are here so the
-- building is a square from the outside; there is nothing behind them.
tileWall("QuarterSouth", Vector3.new(-HALF, 0, OUTER), ALONG_X, WALL_X, STONE, false)
tileWall("QuarterWest", Vector3.new(-OUTER, 0, HALF), ALONG_Z, WALL_Z, STONE, false)

-- **The break, and it is the only way in.** In the middle of the hall's west
-- wall, on the line the walk runs down.
tileWall("HallWest", Vector3.new(-OUTER, 0, -HALF), ALONG_Z, WALL_Z, STONE, true)

-- --- the cross in the middle: two doorways and two holes ------------------
--
-- Four arms, one per quarter-boundary. The two that separate rooms are
-- ordinary walls with ordinary doors; the two that bound the empty quarter are
-- the pair, and they are what the fourth room would have been reached through.

tileWall("HallEast", Vector3.new(0, 0, -HALF), ALONG_Z, WALL_Z, STONE, true)
tileWall("LibrarySouth", Vector3.new(HALF, 0, 0), ALONG_X, WALL_X, STONE, true)

-- **One wormhole, wall-sized.** Each side of the pair is a whole inner wall:
-- a square doorway forty wide and fifteen high with a 1 mm throat, so it
-- reads as an opening the size of the wall. A wall built out of sixteen
-- doorways would be sixteen mouths and fifteen frames down the picture.
--
-- `at` is the middle of the wall's face, `inward` the way its face looks into
-- the room it is seen from.
local function wallFace(at: Vector3, inward: Vector3): CFrame
	-- A doorway's front is its -Z side, so -Z looks into the room.
	return CFrame.lookAt(at, at + inward)
end

-- The garden's west wall faces east into the garden.
local gardenWest = wallFace(Vector3.new(0, WALL_HEIGHT / 2, HALF), Vector3.new(1, 0, 0))

-- **The one rotation in this file, and it is the corner itself.** The hall's
-- south wall runs east-west and faces north into the hall, a quarter turn
-- from the garden's west wall: walk west out of the garden and you come out
-- walking north into the hall, having turned nothing yourself.
local hallSouth = wallFace(Vector3.new(-HALF, WALL_HEIGHT / 2, 0), Vector3.new(0, 0, -1))

-- Mouth A in the garden's wall, mouth B in the hall's turned half a lap, so a
-- walker going into the garden wall's face leaves the hall wall's face into
-- the hall. **The gluing is coherent**: each wall's end at the middle of the
-- building is the other's end there (mouth A's -X and mouth B's -X are both
-- the building's middle). Two-way, so the lap runs backwards too.
local toHall = Instance.new("Wormhole")
toHall.Name = "ToHall"
toHall.CFrame = gardenWest
toHall.Shape = Enum.WormholeShape.Box
toHall.Size = Vector3.new(ROOM / 2, WALL_HEIGHT / 2, 0.05)
toHall.Depth = 0.001
toHall.Softness = 0.001
toHall.Parent = workspace
local toGarden = Instance.new("Wormhole")
toGarden.Name = "ToGarden"
toGarden.CFrame = hallSouth * CFrame.Angles(0, math.pi, 0)
toGarden.Parent = workspace
toHall.Destination = toGarden

-- Where a character starts, just inside the door. The name is the contract:
-- `scene::FindSpawn` looks for exactly this under `Workspace` and a world
-- without one spawns everybody at the origin - which here is inside the wall
-- between two rooms.
block("SpawnLocation", Vector3.new(TILE * 2, 1, TILE * 2), Vector3.new(-ROOM + TILE * 2, 0.5, -HALF), PAD)

-- --- something moving in every room ---------------------------------------
--
-- Deterministic placement, for `Rings.luau`'s reason: a shared generator makes
-- the scene depend on the order things happened to be created in.
local function hashed(index: number, salt: number): number
	local value = bit32.bxor(index * 0x9E3779B1, salt * 0x85EBCA77)
	value = bit32.bxor(value, bit32.rshift(value, 15))
	value = (value * 0x2545F491) % 0x100000000
	value = bit32.bxor(value, bit32.rshift(value, 13))
	return (value % 100000) / 100000
end

local function range(index: number, salt: number, low: number, high: number): number
	return low + hashed(index, salt) * (high - low)
end

type Drifter = { Part: Part, Base: Vector3, Phase: number, Rate: number }
local drifters: { Drifter } = {}

-- Motion in every room, because a still doorway reads as a painted mural. It is
-- the parallax of something moving on the far side that says the hole is a view
-- rather than a texture.
--
-- **Kept out of the middle of each room**, because the middle is where the walk
-- turns and a drifter parked there is a cube the camera flies through.
for index = 0, 17 do
	local room = ROOMS[(index % 3) + 1]

	local part = Instance.new("Part")
	part.Name = "Drifter"
	part.Anchored = true

	local edge = range(index, 31, 1.2, 2.6)
	part.Size = Vector3.new(edge, edge, edge)
	part.Color = room.Accent

	local base = room.Centre
		+ Vector3.new(
			range(index, 3, 8, 16) * (if index % 2 == 0 then 1 else -1),
			range(index, 7, 3, 10),
			range(index, 5, 8, 16) * (if index % 4 < 2 then 1 else -1)
		)

	part.Position = base
	part.Parent = workspace

	table.insert(drifters, {
		Part = part,
		Base = base,
		Phase = range(index, 11, 0, 6.283185),
		Rate = range(index, 13, 0.4, 1.2),
	})
end

-- --- the lap, crossed by the engine ---------------------------------------
--
-- The legs below are the walk: in through the door, east through the hall,
-- south through the library, west across the garden into its wall, and out of
-- the hall's south wall heading north. The last two are one straight line to
-- whoever is walking it and a quarter turn in world coordinates, which is the
-- whole scene in two table entries.
--
-- The camera and the character below both walk continuously into the garden's
-- wall. The wormhole's throat supplies the quarter-turn and the destination;
-- no hand-written jump can hide a traversal regression.
local EAST = Vector3.new(1, 0, 0)
local SOUTH = Vector3.new(0, 0, 1)
local WEST = Vector3.new(-1, 0, 0)
local NORTH = Vector3.new(0, 0, -1)

local EYE = 6
local PACE = 9

type Route = { Stage: number }

local function heading(route: Route, at: Vector3): Vector3
	if route.Stage == 1 and at.X >= -HALF then
		route.Stage = 2
	elseif route.Stage == 2 and at.X >= HALF then
		route.Stage = 3
	elseif route.Stage == 3 and at.Z >= HALF then
		route.Stage = 4
	elseif route.Stage == 4 and at.X < -HALF / 2 then
		-- Only the wormhole can move the westbound traveller from the garden's
		-- non-negative X coordinates to the hall at X = -HALF.
		route.Stage = 5
	elseif route.Stage == 5 and at.Z <= -HALF then
		route.Stage = 2
	end

	if route.Stage == 1 or route.Stage == 2 then
		return EAST
	elseif route.Stage == 3 then
		return SOUTH
	elseif route.Stage == 4 then
		return WEST
	else
		return NORTH
	end
end

local view = assert(
	assert(game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")):FindFirstChild("DemoCamera"),
	"the demo camera companion is missing"
)
view:SetAttribute("Name", "Viewer")
view:SetAttribute("FieldOfView", 70)
view:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(-OUTER - 30, EYE, -HALF), Vector3.new(-OUTER - 29, EYE, -HALF)))
view:SetAttribute("Half", HALF)
view:SetAttribute("Pace", PACE)

-- Player-free: the script drives it through `Humanoid:Move`, which takes a
-- script lease, so no `Player` stands in for somebody at a keyboard.
local character = CharacterService:CreateCharacter({ Name = "PortalWalker" })
local root: BasePart? = nil
local humanoid: Humanoid? = nil
if character ~= nil then
	root = character:FindFirstChild("HumanoidRootPart") :: BasePart?
	humanoid = character:FindFirstChild("Humanoid") :: Humanoid?
	if root ~= nil then
		root.CFrame = CFrame.lookAt(Vector3.new(-OUTER - 22, 3, -HALF), Vector3.new(-OUTER, 3, -HALF))
	end
	if humanoid ~= nil then
		humanoid.WalkSpeed = PACE
	end
end
local characterRoute: Route = { Stage = 1 }

RunService.Heartbeat:Connect(function(deltaTime: number)
	for _, drifter in drifters do
		drifter.Phase += drifter.Rate * deltaTime
		drifter.Part.Position = drifter.Base + Vector3.new(0, math.sin(drifter.Phase) * 1.6, 0)
		drifter.Part.CFrame *= CFrame.Angles(0, drifter.Rate * deltaTime, 0)
	end

	if root ~= nil and humanoid ~= nil then
		humanoid:Move(heading(characterRoute, root.Position))
	end
end)

print(`wormholes: one building, four quarters, three rooms - a lap of three right angles that closes`)

-- A sky, so open ground meets something instead of black, and each mouth's
-- cube shows it where it saw no geometry.
local sky = Instance.new("SkyboxCompute")
sky.Parent = game:GetService("Lighting")
