--!strict
-- The throne room's walls, floor, vault, dais and doors. What grows and hangs in it is `Dressing`.

local Layout = require(script.Parent.Layout)
local Place = require(script.Parent.Place)

local Room = Layout.Throne
local v = Vector3.new
local put = Place.Put

local SLABS = { "floor-slab-a", "floor-slab-b", "floor-slab-c" }

local ThroneRoom = {}

local function floors(parent: Instance)
	local dice = Random.new(11)
	local half = Room.Medallion / 2
	for x = -14, 14, 2 do
		for z = -20, 18, 2 do
			local medallion = math.abs(x) < half and math.abs(z) < half
			local dais = math.abs(x) < 4 and z < -14
			if not medallion and not dais then
				put(parent, SLABS[dice:NextInteger(1, 3)], x, 0, z, 90 * dice:NextInteger(0, 3))
			end
		end
	end
	put(parent, "floor-medallion", 0, 0, 0)
	-- Both carpets end in a tip before the medallion.
	local edge = half + 1.4
	Place.Run(parent, "carpet-throne", 4, v(0, 0.005, -edge), v(0, 0.005, Room.DaisSouth + 0.2))
	put(parent, "carpet-end", 0, 0.005, -edge)
	Place.Run(parent, "carpet-throne", 4, v(0, 0.005, edge), v(0, 0.005, 20))
	put(parent, "carpet-end", 0, 0.005, edge, 180)
	-- Holds the slabs together where a joint between them lets the eye through.
	Place.Block(parent, "Ground", v(32, 0.5, 40), v(0, -0.6, -1), "IceDark")
end

local function walls(parent: Instance)
	for _, side in { -1, 1 } do
		local x, turned = side * Room.East, -90 * side
		for _, z in Room.Windows do
			put(parent, "wall-window", x, 0, z, turned)
		end
		for index, z in Room.Walls do
			put(parent, if index % 2 == 0 then "wall-bay-b" else "wall-bay", x, 0, z, turned)
		end
		for _, z in Room.Joints do
			put(parent, "pillar", side * 14.4, 0, z, turned)
		end
		for z = 14, -13.5, -Room.Bay do
			put(parent, "cornice", x, 10.1, z, turned)
		end
		for _, z in Room.ShortPillars do
			put(parent, "pillar-short", side * Room.ShortPillarX, 0, z, 30 * side)
		end
		-- The south wall beside the doorway.
		put(parent, "wall-bay", side * 8.75, 0, Room.South, 180)
		put(parent, "wall-bay", side * 14.25, 0, Room.South, 180)
	end
	-- Close the ends of the vault, over the doorway and behind the gothic wall.
	put(parent, "gable-throne", 0, 0, Room.North - 1.2)
	put(parent, "gable-throne", 0, 0, Room.South + 0.35, 180)
	for z = 14, -19, -Room.Bay do
		put(parent, "vault-throne", 0, 0, z)
	end
end

-- Dark blocks outside, so the moon comes in by the windows alone.
local function shell(parent: Instance)
	Place.Block(parent, "Roof", v(35, 0.6, 45), v(0, 20.4, -2.5), "IceDark")
	Place.Block(parent, "WestShell", v(0.5, 21, 45), v(-17, 10, -2.5), "IceDark")
	Place.Block(parent, "NorthShell", v(35, 21, 0.5), v(0, 10, -24.4), "IceDark")
	Place.Block(parent, "EastShellNorth", v(0.5, 21, 19), v(17, 10, -15.5), "IceDark")
	Place.Block(parent, "EastShellTop", v(0.5, 9, 26), v(17, 16, 6), "IceDark")
	Place.Block(parent, "EastShellSouth", v(0.5, 21, 3), v(16.2, 10, 18.3), "IceDark")
	-- Bars before the east windows. Nobody sees them through the glass, but they lay a lattice into the moonlight, whose
	-- edge would run straight over the carpet without it.
	for _, z in Room.Windows do
		for index = -2, 2 do
			Place.Block(parent, "Bar", v(0.12, 9, 0.2), v(16.4, 5, z + index * 0.72), "IceDark")
		end
		for index = 0, 6 do
			Place.Block(parent, "Bar", v(0.12, 0.2, 4), v(16.4, 1.8 + index * 1.05, z), "IceDark")
		end
	end
end

local function north(parent: Instance)
	for _, asset in { "dais", "dais-rail", "backwall-middle", "backwall-wing", "backwall-wing-west", "gallery", "gallery-west" } do
		put(parent, asset, 0, 0, 0)
	end
	local seat = Room.Throne
	put(parent, "throne", seat.X, seat.Y, seat.Z)
	put(parent, "rune-ring", seat.X, seat.Y + 0.005, seat.Z)
	put(parent, "throne-canopy", seat.X, 11.5, seat.Z - 0.6)
	for _, side in { -1, 1 } do
		put(parent, "stair-side", side * Room.GalleryX, 0, (Room.GalleryStairSouth + Room.GalleryStairNorth) / 2)
		-- Four lengths of rail on the string of the stair that faces the room.
		local long = (Room.GalleryStairSouth - Room.GalleryStairNorth) / 4
		for index = 1, 4 do
			local share = (index - 0.5) / 4
			put(parent, "balustrade-stair-side", side * (Room.GalleryX - 2.36), Room.GalleryHigh * share + 0.2, Room.GalleryStairSouth - 7 * share, 90, {
				Size = long / 2,
			})
		end
		put(parent, "brazier", side * Room.BrazierX, 0, Room.BrazierZ, 30 * side)
	end
	put(parent, "statue-maiden-a", -9.4, 0, -7.4, 12)
	put(parent, "statue-maiden-b", 9.4, 0, -7.4, -12)
end

local function doorway(parent: Instance)
	local door = Layout.Doorway
	put(parent, "doorway", 0, 0, door.Z)
	put(parent, "door-left", -door.HalfWide, 0, door.Z + door.Hinge, -door.Opened)
	put(parent, "door-right", door.HalfWide, 0, door.Z + door.Hinge, door.Opened)
end

function ThroneRoom.Build(parent: Instance)
	floors(Place.Folder(parent, "Floor"))
	walls(Place.Folder(parent, "Walls"))
	shell(Place.Folder(parent, "Shell"))
	north(Place.Folder(parent, "Dais"))
	doorway(Place.Folder(parent, "Doorway"))
	put(parent, "chandelier", 0, 17.6, 0, 0, { Size = 1.5 })
end

return ThroneRoom
