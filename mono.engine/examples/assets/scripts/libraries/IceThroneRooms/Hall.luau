--!strict
-- The hall south of the throne room: a nave, stairs to a round medallion between four horsemen, and stairs to a
-- half-round landing before the doors.

local Layout = require(script.Parent.Layout)
local Place = require(script.Parent.Place)

local Room = Layout.Hall
local v = Vector3.new
local put = Place.Put

local SLABS = { "floor-slab-a", "floor-slab-b", "floor-slab-c" }
-- Three ornaments on one body, in turn down the hall and alike on both sides.
local PILLARS = { "pillar-hall", "pillar-hall-b", "pillar-hall-c" }
local STRETCHED: Place.Options = { Stretch = v(Room.Bay / Room.DrawnBay, 1, 1) }

local Hall = {}

-- Rails along an arc round (0, z), from one angle to another, in degrees from the south.
local function railing(parent: Instance, y: number, z: number, radius: number, from: number, to: number)
	local long = math.rad(math.abs(to - from)) * radius
	local count = math.max(1, math.round(long / 2))
	for index = 1, count do
		local angle = from + (to - from) * (index - 0.5) / count
		local around = math.rad(angle)
		put(parent, "balustrade", math.sin(around) * radius, y, z + math.cos(around) * radius, angle, {
			Stretch = v(long / count / 2, 1, 1),
		})
	end
end

local function newel(parent: Instance, y: number, z: number, radius: number, angle: number)
	local around = math.rad(angle)
	put(parent, "newel", math.sin(around) * radius, y, z + math.cos(around) * radius, angle)
end

-- Carved plinths round a drum, between two angles from the south. Each is 5.5 m long and 1.06 m high as drawn.
local function clad(parent: Instance, x: number, y: number, z: number, radius: number, high: number, from: number, to: number)
	local long = math.rad(to - from) * radius
	local count = math.max(6, math.round(long / 2.6))
	local each = (to - from) / count
	for index = 1, count do
		local angle = from + (index - 0.5) * each
		local around = math.rad(angle)
		put(parent, "plinth", x + math.sin(around) * radius, y, z + math.cos(around) * radius, angle, {
			Stretch = v(2 * (radius + 0.25) * math.tan(math.rad(each) / 2) / 5.5, high / 1.06, 0.4),
		})
	end
end

local function floors(parent: Instance)
	local dice = Random.new(23)
	for z = Room.North + 1, Room.South, 2 do
		for index = 0, 5 do
			local x = 2.8 + 2 * index
			for _, side in { -1, 1 } do
				-- Under the landing and the round platform nobody looks.
				local landing = math.sqrt(x * x + (z - Room.North) ^ 2) < Room.LandingRadius - 1.5
				local platform = math.sqrt(x * x + (z - Room.MedallionZ) ^ 2) < Room.MedallionRadius - 1.5
				if not landing and not platform then
					local slab = if index >= 4 then "floor-dark" else SLABS[dice:NextInteger(1, 3)]
					put(parent, slab, side * x, Room.Nave, z, 90 * dice:NextInteger(0, 3))
				end
			end
		end
	end
	for _, z in Room.Compasses do
		for _, side in { -1, 1 } do
			put(parent, "floor-compass", side * Room.CompassX, Room.Nave + 0.017, z)
		end
	end
	Place.Run(parent, "carpet-hall", 4, v(0, Room.Nave + 0.005, Room.SouthStairs + Room.StairLong), v(0, Room.Nave + 0.005, Room.South - 2))
	put(parent, "carpet-end", 0, Room.Nave + 0.005, Room.South - 2, 0, { Stretch = v(3.6 / 3.2, 1, 1) })
	Place.Run(parent, "carpet-hall", 4, v(0, 0.005, Room.North), v(0, 0.005, Room.NorthStairs))
	Place.Block(parent, "Ground", v(30, 0.5, 72), v(0, Room.Nave - 0.6, 55.5), "IceDark")
end

local function platforms(parent: Instance)
	local z = Room.MedallionZ
	-- Both drums end under the deepest parts of the medallions, which would drown in them.
	Place.Block(parent, "MedallionDrum", v(2 * Room.MedallionRadius, 1.46, 2 * Room.MedallionRadius), v(0, -2.48, z), "IceDark", Enum.PartType.Cylinder)
	clad(parent, 0, Room.Nave, z, Room.MedallionRadius - 0.1, 1.5, 0, 360)
	put(parent, "floor-round", 0, Room.Platform, z)
	put(parent, "floor-collar", 0, Room.Platform, z)
	-- Its other half lies under the slabs of the throne room.
	Place.Block(parent, "LandingDrum", v(2 * Room.LandingRadius, 3, 2 * Room.LandingRadius), v(0, -1.7, Room.North), "IceDark", Enum.PartType.Cylinder)
	clad(parent, 0, Room.Nave, Room.North, Room.LandingRadius - 0.1, 3.1, -90, 90)
	put(parent, "floor-round", 0, -0.02, Room.North, 0, { Size = 0.84 })

	put(parent, "stair-hall", 0, Room.Landing, Room.NorthStairs)
	put(parent, "stair-hall", 0, Room.Platform, Room.SouthStairs)
	put(parent, "carpet-stair", 0, Room.Landing, Room.NorthStairs)
	put(parent, "carpet-stair", 0, Room.Platform, Room.SouthStairs)

	-- Two lengths of rail down each side of both stairs.
	for _, stair in { v(0, Room.Landing, Room.NorthStairs), v(0, Room.Platform, Room.SouthStairs) } do
		for _, side in { -1, 1 } do
			for _, down in { 1, 3 } do
				put(parent, "balustrade-stair-hall", side * (Room.StairWide / 2 - 0.16), stair.Y - 0.4 * down + 0.2, stair.Z + down, 90)
			end
		end
	end

	-- Angles are from the south. Rails leave the stairs, the side ways and the horsemen free.
	local rim = Room.MedallionRadius - 0.2
	for _, side in { -1, 1 } do
		railing(parent, 0, Room.North, Room.LandingRadius - 0.2, 19 * side, 88 * side)
		newel(parent, 0, Room.North, Room.LandingRadius - 0.2, 18 * side)
		for _, half in { 0, 180 } do
			local function at(angle: number): number
				return side * math.abs(half - angle)
			end
			railing(parent, Room.Platform, z, rim, at(15), at(41))
			railing(parent, Room.Platform, z, rim, at(65), at(75))
			newel(parent, Room.Platform, z, rim, at(14.5))
			newel(parent, Room.Platform, z, rim, at(75.5))
		end
		-- The way to the side door.
		Place.Block(parent, "SideWay", v(5, 1.58, 5.2), v(side * 12, -2.42, z), "IceDark")
		Place.Run(parent, "carpet-hall", 4, v(side * 9.9, Room.Platform + 0.005, z), v(side * 13.9, Room.Platform + 0.005, z))
		for _, edge in { -1, 1 } do
			put(parent, "balustrade", side * 12, Room.Platform, z + edge * 2.45, 90 - 90 * edge, { Stretch = v(1.9, 1, 1) })
		end
	end
end

local function statues(parent: Instance)
	local kinds = { "statue-knight-a", "statue-knight-b", "statue-knight-b", "statue-knight-a" }
	local index = 0
	for _, along in { -1, 1 } do
		for _, side in { -1, 1 } do
			index += 1
			local x, z = side * Room.HorseX, Room.MedallionZ + along * Room.HorseZ
			-- They look past the middle towards the nave, so whoever comes sees neither flank nor face alone.
			local turned = math.deg(math.atan2(-x, -along * Room.HorseZ)) + side * 24
			Place.Block(parent, "HorseBase", v(3.6, 1.6, 3.6), v(x, -2.4, z), "IceDark", Enum.PartType.Cylinder)
			clad(parent, x, Room.Nave, z, 1.75, 1.5, 0, 360)
			put(parent, kinds[index], x, Room.Platform, z, turned)
		end
	end
	local foot = Room.SouthStairs + Room.StairLong + 0.4
	put(parent, "statue-guardian-a", -3.3, Room.Nave, foot)
	put(parent, "statue-guardian-b", 3.3, Room.Nave, foot)
	local step = Room.NorthStairs + Room.StairLong + 0.5
	put(parent, "newel", -2.9, Room.Platform, step)
	put(parent, "newel", 2.9, Room.Platform, step)
end

local function walls(parent: Instance)
	local pillar: Place.Options = { Stretch = v(1, Room.PillarStretch, 1) }
	for _, side in { -1, 1 } do
		local x, turned = side * Room.East, -90 * side
		for bay = 1, Room.Bays do
			local z = Room.North + (bay - 0.5) * Room.Bay
			local door = math.abs(z - Room.MedallionZ) < 1
			put(parent, if door then "wall-door-side" elseif bay % 2 == 0 then "wall-hall-b" else "wall-hall", x, if door then Room.Platform else Room.Nave, z, turned, STRETCHED)
			if bay < Room.Bays then
				put(parent, PILLARS[bay % 3 + 1], side * Room.PillarX, Room.Nave, z + Room.Bay / 2, turned, pillar)
			end
		end
		for _, z in { Room.North + 0.6, Room.South - 0.6 } do
			put(parent, "pillar-hall", side * 13.5, Room.Nave, z, turned, pillar)
		end
		-- Beside the doorway, and at the south end beside the way in.
		put(parent, "wall-hall", side * 10, Room.Nave, Room.North, 0)
		put(parent, "wall-hall", side * 9.34, Room.Nave, Room.South, 180, { Stretch = v(1.17, 1, 1) })
	end
	put(parent, "wall-door-side", 0, Room.Nave, Room.South, 180, { Stretch = v(1.17, 1, 1) })
	-- The ends of the vault, over the doorway and over the way in.
	put(parent, "gable-hall", 0, Room.Nave, Room.North - 0.35, 0)
	put(parent, "gable-hall-south", 0, Room.Nave, Room.South + 0.35, 180)
	for bay = 1, Room.Bays do
		put(parent, "vault-hall", 0, Room.Nave, Room.North + (bay - 0.5) * Room.Bay, 0, { Stretch = v(1, 1, Room.Bay / Room.DrawnBay) })
	end
	for _, side in { -1, 1 } do
		Place.Block(parent, "Shell", v(0.5, 22, 74), v(side * 15.6, 7, 56.5), "IceDark")
	end
	Place.Block(parent, "Roof", v(32, 0.6, 74), v(0, 18.4, 56.5), "IceDark")
	Place.Block(parent, "SouthShell", v(32, 22, 0.5), v(0, 7, 92.4), "IceDark")
end

function Hall.Build(parent: Instance)
	floors(Place.Folder(parent, "Floor"))
	platforms(Place.Folder(parent, "Platforms"))
	statues(Place.Folder(parent, "Statues"))
	walls(Place.Folder(parent, "Walls"))
	put(parent, "chandelier", 0, 15.4, Room.MedallionZ, 0, { Size = 1.15 })
end

return Hall
