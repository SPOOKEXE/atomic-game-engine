--!strict
-- What a body meets in the palace: floors, ramps in place of stairs, walls and round posts. Nobody sees these; the
-- carved things themselves meet nothing.

local Layout = require(script.Parent.Layout)
local Place = require(script.Parent.Place)

local v = Vector3.new
local ROUND = Enum.PartType.Cylinder

local Collisions = {}

-- A box between two corners.
local function box(parent: Instance, name: string, low: Vector3, high: Vector3, small: boolean?)
	local middle = (low + high) / 2
	Place.Solid(parent, name, high - low, Layout.At(middle.X, middle.Y, middle.Z), nil, small)
end

local function post(parent: Instance, name: string, x: number, y: number, z: number, radius: number, high: number, small: boolean?)
	Place.Solid(parent, name, v(2 * radius, high, 2 * radius), Layout.At(x, y + high / 2, z), ROUND, small)
end

-- A round floor with its top at `y`: four square slabs turned into a disc of sixteen corners. On the lid of a cylinder this
-- wide a walking body is in the air for a tick now and then, and its legs jump.
local function disc(parent: Instance, name: string, y: number, z: number, radius: number, high: number)
	local side = radius * math.sqrt(2)
	for index = 0, 3 do
		Place.Solid(parent, name, v(side, high, side), Layout.At(0, y - high / 2, z, index * 22.5))
	end
end

-- A board whose top goes from one place to another, `wide` across.
local function ramp(parent: Instance, name: string, from: Vector3, to: Vector3, wide: number)
	local THICK = 0.5
	local start, finish = Layout.At(from.X, from.Y, from.Z).Position, Layout.At(to.X, to.Y, to.Z).Position
	local frame = CFrame.lookAt((start + finish) / 2, finish)
	Place.Solid(
		parent,
		name,
		v(wide, THICK, (to - from).Magnitude + 0.1),
		frame * CFrame.new(0, -THICK / 2 * Layout.SCALE, 0)
	)
end

-- A wall that follows an arc round (0, z), angles in degrees from the south.
local function arc(parent: Instance, name: string, y: number, z: number, radius: number, from: number, to: number)
	local pieces = math.max(1, math.ceil(math.abs(to - from) / 12))
	local each = (to - from) / pieces
	for index = 1, pieces do
		local angle = from + (index - 0.5) * each
		local around = math.rad(angle)
		Place.Solid(
			parent,
			name,
			v(2 * radius * math.tan(math.rad(math.abs(each)) / 2) + 0.1, 1.6, 0.3),
			Layout.At(math.sin(around) * radius, y + 0.8, z + math.cos(around) * radius, angle),
			nil,
			true
		)
	end
end

local function throneRoom(parent: Instance)
	local Room = Layout.Throne
	box(parent, "Floor", v(-16, -1, -22), v(16, 0, 20))
	box(parent, "WallNorth", v(-16, 0, -21), v(16, 14, -19.8))
	for _, side in { -1, 1 } do
		box(parent, "Wall", v(math.min(side * 14.1, side * 16), 0, -21), v(math.max(side * 14.1, side * 16), 14, 19))
		-- Beside the door, with the depth of the doorway.
		box(parent, "WallSouth", v(math.min(side * 2.95, side * 16), 0, 18), v(math.max(side * 2.95, side * 16), 14, 20))
		for _, z in Room.ShortPillars do
			post(parent, "ShortPillar", side * Room.ShortPillarX, 0, z, 0.8, 3.2)
		end
		post(parent, "Brazier", side * Room.BrazierX, 0, Room.BrazierZ, 0.45, 2.2, true)
		post(parent, "Maiden", side * 9.4, 0, -7.4, 0.55, 2.8, true)
		post(parent, "Crystals", side * 13, 0, 14.2, 1.1, 2, true)
		post(parent, "Crystals", side * 13.4, 0, 3, 0.9, 2, true)
		post(parent, "Crystals", side * 8.2, 0, -18.2, 1.3, 4, true)

		local x = side * Room.GalleryX
		ramp(parent, "GalleryStair", v(x, 0, Room.GalleryStairSouth), v(x, Room.GalleryHigh, Room.GalleryStairNorth), 5)
		box(parent, "Gallery", v(x - 2.5, 0, -20), v(x + 2.5, Room.GalleryHigh, Room.GalleryStairNorth))
		-- Nobody walks off the open side of the stair or of the gallery.
		local open = side * 9.9
		box(parent, "GalleryEdge", v(open - 0.15, 0, -20), v(open + 0.15, Room.GalleryHigh + 1.3, Room.GalleryStairNorth), true)
		box(parent, "GalleryStairEdge", v(open - 0.15, 0, Room.GalleryStairNorth), v(open + 0.15, 3.4, Room.GalleryStairSouth - 0.4), true)
	end

	box(parent, "Dais", v(-5, 0, -20), v(5, Room.DaisHigh, Room.DaisSouth))
	for _, side in { -1, 1 } do
		-- The stairs sweep up in four straight boards.
		local sweep = Room.StairTurn
		local last: Vector3? = nil
		for step = 0, 4 do
			local angle = math.rad(sweep.Degrees * step / 4)
			local here = v(side * (sweep.X + sweep.Radius * math.cos(angle)), Room.DaisHigh * step / 4, sweep.Z - sweep.Radius * math.sin(angle))
			if last ~= nil then
				ramp(parent, "DaisStair", last, here, sweep.Wide)
			end
			last = here
		end
		box(parent, "DaisRail", v(-5, Room.DaisHigh, Room.DaisSouth - 0.1), v(5, Room.DaisHigh + 1, Room.DaisSouth + 0.1), true)
	end
	local seat = Room.Throne
	box(parent, "Throne", v(-1.1, seat.Y, seat.Z - 1.4), v(1.1, seat.Y + 4.5, seat.Z + 0.9), true)
end

local function doorway(parent: Instance)
	local door = Layout.Doorway
	for _, side in { -1, 1 } do
		-- The opened leaf, from its hinge into the hall.
		local turned = math.rad(door.Opened - 90)
		local middle = Vector3.new(side * (door.HalfWide + 1.5 * math.sin(turned)), 4.5, door.Z + door.Hinge + 1.5 * math.cos(turned))
		Place.Solid(parent, "DoorLeaf", v(0.35, 9, 3), Layout.At(middle.X, middle.Y, middle.Z, side * (door.Opened - 90)))
	end
end

local function hall(parent: Instance)
	local Room = Layout.Hall
	box(parent, "Floor", v(-16, Room.Nave - 1, 19), v(16, Room.Nave, 92))
	box(parent, "WallSouth", v(-16, Room.Nave, Room.South - 0.6), v(16, 9, 92))
	box(parent, "Beam", v(-16, 12, 19), v(16, 13, 20))
	disc(parent, "Landing", Room.Landing, Room.North, Room.LandingRadius, 3.2)
	disc(parent, "Platform", Room.Platform, Room.MedallionZ, Room.MedallionRadius, 1.6)
	local half = Room.StairWide / 2
	for _, stair in { v(0, Room.Landing, Room.NorthStairs), v(0, Room.Platform, Room.SouthStairs) } do
		ramp(parent, "Stair", stair, stair + v(0, -1.6, Room.StairLong), Room.StairWide)
		for _, side in { -1, 1 } do
			-- The sides of a stair keep people on it.
			local x = side * (half + 0.1)
			box(parent, "StairEdge", v(x - 0.1, stair.Y - 1.6, stair.Z), v(x + 0.1, stair.Y + 0.8, stair.Z + Room.StairLong), true)
		end
	end
	for _, side in { -1, 1 } do
		box(parent, "Wall", v(math.min(side * 13.4, side * 16), Room.Nave, 19), v(math.max(side * 13.4, side * 16), 12, 92))
		box(parent, "WallNorth", v(math.min(side * 6, side * 16), Room.Nave, 18), v(math.max(side * 6, side * 16), 12, Room.North))
		box(parent, "SideWay", v(math.min(side * 9, side * 14), Room.Nave, Room.MedallionZ - 2.6), v(math.max(side * 9, side * 14), Room.Platform, Room.MedallionZ + 2.6))
		for _, edge in { -1, 1 } do
			local z = Room.MedallionZ + edge * 2.45
			box(parent, "SideRail", v(math.min(side * 10, side * 14), Room.Platform, z - 0.15), v(math.max(side * 10, side * 14), Room.Platform + 1.2, z + 0.15), true)
			post(parent, "Horseman", side * Room.HorseX, Room.Nave, Room.MedallionZ + edge * Room.HorseZ, 1.7, 5.4, true)
		end
		for bay = 1, Room.Bays - 1 do
			post(parent, "Pillar", side * Room.PillarX, Room.Nave, Room.North + bay * Room.Bay, 1, 12)
		end
		local foot = Room.SouthStairs + Room.StairLong + 0.4
		box(parent, "Guardian", v(side * 3.3 - 0.6, Room.Nave, foot - 0.6), v(side * 3.3 + 0.6, Room.Nave + 2.2, foot + 0.6), true)
		local rim = Room.MedallionRadius - 0.2
		arc(parent, "LandingRail", 0, Room.North, Room.LandingRadius - 0.2, 18 * side, 90 * side)
		arc(parent, "PlatformRail", Room.Platform, Room.MedallionZ, rim, 14 * side, 76 * side)
		arc(parent, "PlatformRail", Room.Platform, Room.MedallionZ, rim, 104 * side, 166 * side)
	end
end

function Collisions.Build(parent: Instance)
	throneRoom(Place.Folder(parent, "ThroneRoomSolid"))
	doorway(Place.Folder(parent, "DoorwaySolid"))
	hall(Place.Folder(parent, "HallSolid"))
end

return Collisions
