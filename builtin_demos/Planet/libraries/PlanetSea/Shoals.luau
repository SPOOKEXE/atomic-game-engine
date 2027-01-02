--!native
--!strict
--!optimize 2
-- Schools of small fish near the eye. A school is one point of an `InstanceGroup` with all its fish in its mesh, and the
-- shader swims them, so a school costs a script nothing once it is there. A part for each would be drawn cluster by cluster,
-- in hundreds of draws. Who swims in a cell follows from the water there, and all that swim within reach are there, so whoever
-- comes back finds the same ones. A school comes and goes where its fish have shrunk to nothing for the eye.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Kit = script.Parent.Parent.ReefKit
local ReefForms = script.Parent.Parent.ReefForms
local Mesh = require(Kit.Mesh)
local Schools = require(ReefForms.Schools)
local Swim = require(ReefForms.Swim)
local Ahead = require(script.Parent.Ahead)
local Beds = require(script.Parent.Beds)
local Fish = require(script.Parent.Fish)
local Grid = require(script.Parent.Grid)
local Where = require(script.Parent.Where)

local Shoals = {}

local Hash, Smooth = Grid.Hash, Where.Smooth
local TAU = math.pi * 2
-- Metres of a cell, and how far from the eye a fish is still there.
local CELL, REACH = 28, 50
-- Nobody sees that far in a lake or a river, so there are more of them near by.
local FRESH_REACH = 34
-- Metres that the eye may go before a school is looked for again, and how much further off than it comes a school goes.
local STEP, SLACK = 2, 6
-- As in `Rooted`: a place where the eye is in a second counts as so many metres further off.
local HURRY = 40

-- What a place offers.
type Place = { Floor: Where.Floor, Depth: number, Reef: number, Kelp: number, Grass: number, Warm: number, Slow: number }

type Kind = {
	Name: string,
	Count: number,
	-- Metres from mouth to tail, the least and the most.
	Size: { number },
	-- "Ball" goes round a ring, "Cruise" too but in a short train round a wide one, and "Hover" stays at a place.
	Way: string,
	-- Metres from the middle to the side: the radius of the ring, or half the room that it hovers in.
	Wide: number,
	Pace: number,
	-- Metres over the bed, or else under the surface.
	Over: { number }?,
	Under: { number }?,
	Worth: (at: Place) -> number,
}

local function warm(at: Place): number
	return Smooth(16, 20, at.Warm)
end
local function cool(at: Place): number
	return Smooth(19, 15, at.Warm)
end

-- What lives in the sea.
local SALT: { Kind } = {
	{ Name = "Anthias", Count = 70, Size = { 0.07, 0.12 }, Way = "Hover", Wide = 2.4, Pace = 0.4, Over = { 2.2, 3.6 }, Worth = function(at) return 1.6 * at.Reef end },
	{ Name = "Chromis", Count = 60, Size = { 0.06, 0.09 }, Way = "Hover", Wide = 2, Pace = 0.4, Over = { 1.6, 3 }, Worth = function(at) return 1.3 * at.Reef end },
	{ Name = "Sergeant", Count = 26, Size = { 0.12, 0.17 }, Way = "Hover", Wide = 2.2, Pace = 0.5, Over = { 1.5, 4 }, Worth = function(at) return 0.8 * at.Reef * Smooth(16, 6, at.Depth) end },
	{ Name = "Butterfly", Count = 4, Size = { 0.16, 0.2 }, Way = "Hover", Wide = 1.5, Pace = 0.6, Over = { 0.9, 1.8 }, Worth = function(at) return 0.7 * at.Reef end },
	{ Name = "Banner", Count = 9, Size = { 0.16, 0.22 }, Way = "Hover", Wide = 1.4, Pace = 0.4, Over = { 1.8, 3.5 }, Worth = function(at) return 0.5 * at.Reef end },
	{ Name = "Tang", Count = 18, Size = { 0.2, 0.28 }, Way = "Cruise", Wide = 8, Pace = 0.8, Over = { 1.6, 2.6 }, Worth = function(at) return 0.7 * at.Reef end },
	{ Name = "Powder", Count = 22, Size = { 0.18, 0.24 }, Way = "Cruise", Wide = 7, Pace = 0.8, Over = { 1.4, 2.4 }, Worth = function(at) return 0.6 * at.Reef * Smooth(18, 8, at.Depth) end },
	{ Name = "Parrot", Count = 6, Size = { 0.35, 0.5 }, Way = "Cruise", Wide = 9, Pace = 0.7, Over = { 1.6, 2.6 }, Worth = function(at) return 0.6 * at.Reef + 0.2 * at.Grass * warm(at) end },
	{ Name = "Napoleon", Count = 1, Size = { 1.1, 1.5 }, Way = "Cruise", Wide = 10, Pace = 0.6, Over = { 2.5, 4 }, Worth = function(at) return 0.16 * at.Reef * Smooth(6, 12, at.Depth) end },
	{ Name = "Snapper", Count = 60, Size = { 0.22, 0.3 }, Way = "Ball", Wide = 2.6, Pace = 0.45, Over = { 1.8, 2.6 }, Worth = function(at) return 0.6 * at.Reef end },
	{ Name = "Fusilier", Count = 90, Size = { 0.2, 0.27 }, Way = "Cruise", Wide = 13, Pace = 1.5, Over = { 3, 6 }, Worth = function(at) return 0.8 * at.Reef + 0.25 * warm(at) end },
	{ Name = "Jack", Count = 150, Size = { 0.45, 0.6 }, Way = "Ball", Wide = 4.5, Pace = 1.1, Over = { 4, 7 }, Worth = function(at) return 0.35 * warm(at) * Smooth(12, 18, at.Depth) end },
	{ Name = "Silverside", Count = 180, Size = { 0.07, 0.1 }, Way = "Ball", Wide = 2.2, Pace = 0.5, Under = { 1, 2.5 }, Worth = function(at) return (0.5 * at.Grass + 0.3) * warm(at) * Smooth(14, 5, at.Depth) end },
	{ Name = "Herring", Count = 220, Size = { 0.2, 0.27 }, Way = "Ball", Wide = 3.4, Pace = 1, Under = { 2.5, 6 }, Worth = function(at) return 0.7 * cool(at) end },
	{ Name = "Mackerel", Count = 90, Size = { 0.3, 0.4 }, Way = "Cruise", Wide = 13, Pace = 1.8, Under = { 2.5, 7 }, Worth = function(at) return 0.6 * cool(at) end },
	{ Name = "Cod", Count = 5, Size = { 0.6, 0.95 }, Way = "Cruise", Wide = 7, Pace = 0.4, Over = { 0.8, 1.6 }, Worth = function(at) return 0.5 * cool(at) end },
	{ Name = "Rockfish", Count = 7, Size = { 0.28, 0.4 }, Way = "Hover", Wide = 2.2, Pace = 0.8, Over = { 0.8, 2 }, Worth = function(at) return 1.3 * at.Kelp + 0.15 * cool(at) * at.Floor.Rock end },
	{ Name = "Damsel", Count = 5, Size = { 0.2, 0.28 }, Way = "Hover", Wide = 2.5, Pace = 0.9, Over = { 1, 3 }, Worth = function(at) return 1.2 * at.Kelp end },
	{ Name = "Invented1", Count = 40, Size = { 0.1, 0.18 }, Way = "Hover", Wide = 2.2, Pace = 0.5, Over = { 1.5, 3 }, Worth = function(at) return 1.1 * at.Reef end },
	{ Name = "Invented2", Count = 40, Size = { 0.18, 0.3 }, Way = "Cruise", Wide = 9, Pace = 0.9, Over = { 1.8, 3 }, Worth = function(at) return 0.8 * at.Reef + 0.2 * warm(at) end },
	{ Name = "Invented3", Count = 12, Size = { 0.25, 0.4 }, Way = "Cruise", Wide = 8, Pace = 0.6, Over = { 1.2, 2.2 }, Worth = function(at) return 0.4 * at.Reef + 0.5 * at.Grass * warm(at) end },
	{ Name = "Invented4", Count = 30, Size = { 0.15, 0.25 }, Way = "Hover", Wide = 2.6, Pace = 0.6, Over = { 1.5, 4 }, Worth = function(at) return 0.8 * at.Kelp end },
	{ Name = "Invented5", Count = 40, Size = { 0.2, 0.32 }, Way = "Cruise", Wide = 10, Pace = 1, Over = { 1.5, 4 }, Worth = function(at) return 0.4 * cool(at) + 0.4 * at.Kelp end },
	{ Name = "Invented6", Count = 14, Size = { 0.2, 0.3 }, Way = "Cruise", Wide = 6, Pace = 0.5, Over = { 0.7, 1.3 }, Worth = function(at) return 0.5 * at.Grass * cool(at) + 0.2 * cool(at) end },
}

local FRESH: { Kind } = {
	{ Name = "Trout", Count = 4, Size = { 0.3, 0.5 }, Way = "Hover", Wide = 1.6, Pace = 0.2, Over = { 0.35, 0.7 }, Worth = function(at) return Smooth(17, 11, at.Warm) end },
	{ Name = "Perch", Count = 14, Size = { 0.18, 0.28 }, Way = "Cruise", Wide = 4, Pace = 0.45, Over = { 0.5, 0.9 }, Worth = function(at) return Smooth(24, 17, at.Warm) * at.Slow end },
	{ Name = "Minnow", Count = 70, Size = { 0.05, 0.08 }, Way = "Ball", Wide = 1.3, Pace = 0.3, Under = { 0.3, 0.6 }, Worth = function(at) return 0.9 * Smooth(3, 8, at.Warm) end },
	{ Name = "Carp", Count = 5, Size = { 0.45, 0.7 }, Way = "Cruise", Wide = 4, Pace = 0.35, Over = { 0.45, 0.7 }, Worth = function(at) return 0.8 * Smooth(9, 14, at.Warm) * at.Slow end },
	{ Name = "Cichlid", Count = 16, Size = { 0.12, 0.18 }, Way = "Hover", Wide = 1.6, Pace = 0.6, Over = { 0.6, 1.2 }, Worth = function(at) return 1.2 * Smooth(19, 23, at.Warm) * at.Slow end },
	{ Name = "Tetra", Count = 90, Size = { 0.04, 0.06 }, Way = "Cruise", Wide = 2.4, Pace = 0.35, Over = { 0.5, 1 }, Worth = function(at) return 1.2 * Smooth(20, 24, at.Warm) end },
	{ Name = "Invented7", Count = 22, Size = { 0.1, 0.18 }, Way = "Cruise", Wide = 3, Pace = 0.4, Over = { 0.5, 0.9 }, Worth = function(at) return 0.7 * at.Slow end },
	{ Name = "Invented8", Count = 8, Size = { 0.2, 0.32 }, Way = "Hover", Wide = 1.8, Pace = 0.5, Over = { 0.6, 1 }, Worth = function() return 0.5 end },
	{ Name = "Invented9", Count = 40, Size = { 0.06, 0.1 }, Way = "Hover", Wide = 1.4, Pace = 0.5, Over = { 0.6, 1.2 }, Worth = function(at) return 0.6 * at.Slow end },
}

-- Where no light comes.
local DARK: { Kind } = {
	{ Name = "Lanternfish", Count = 46, Size = { 0.09, 0.15 }, Way = "Hover", Wide = 4, Pace = 0.8, Over = { 2, 7 }, Worth = function() return 1 end },
	{ Name = "Viperfish", Count = 3, Size = { 0.25, 0.4 }, Way = "Hover", Wide = 3, Pace = 0.9, Over = { 1.5, 3 }, Worth = function() return 0.5 end },
}

-- --- one school ----------------------------------------------------------------

-- Metres from the middle of a school to its side as it swims in a row, and to its highest and lowest fish.
local function Room(kind: Kind): (number, number)
	local slim = math.clamp(kind.Count ^ (1 / 3) * kind.Size[2] * 0.75, 0.25, kind.Wide * 0.6)
	local tall = if kind.Way == "Cruise" then slim * 0.6 elseif kind.Way == "Ball" then kind.Wide * 0.4 else kind.Wide * 0.6
	-- Flat enough for the least room that it has.
	return slim, math.min(tall, (kind.Over or kind.Under or { 1 })[1] * 0.9)
end

-- All schools of a kind are the same fish, at another second of their way.
local function Make(kind: Kind, look: Material, rest: () -> ()): MeshPart
	local list: { Schools.One } = {}
	local seed = kind.Count * 7 + kind.Wide * 100 // 1 + #kind.Name
	local mode = if kind.Way == "Hover" then Swim.Hover else Swim.Mill
	local slim, tall = Room(kind)
	local long = math.min(kind.Count * kind.Size[2] * 0.9 / kind.Wide, 1.3)
	for index = 1, kind.Count do
		local function luck(salt: number): number
			return Mesh.Chance(seed, index, salt)
		end
		local place: Vector3
		local set: { number }
		if mode == Swim.Hover then
			local way = Vector3.new(luck(1) - 0.5, luck(2) - 0.5, luck(3) - 0.5)
			way = way.Unit * luck(4) ^ 0.45
			place = Vector3.new(way.X * kind.Wide, way.Y * tall, way.Z * kind.Wide)
			set = { kind.Wide * 0.22, 1.8 + 2 * luck(5), 0, 0.25 }
		elseif kind.Way == "Ball" then
			place = Vector3.new(TAU * luck(1), TAU * luck(2), math.sqrt(luck(3)))
			set = { kind.Wide, kind.Wide * 0.42, tall, 0.1 }
		else
			place = Vector3.new(long * (luck(1) + luck(4) - 1), TAU * luck(2), math.sqrt(luck(3)))
			set = { kind.Wide, slim, tall, 0 }
		end
		list[index] = {
			Place = place, Seed = luck(6), Size = kind.Size[1] + (kind.Size[2] - kind.Size[1]) * luck(7), Pace = kind.Pace, Mode = mode, Set = set,
		}
	end
	local reach = kind.Wide * 1.35 + 1
	local part: MeshPart
	local corners = 0
	for level, detail in { "Near", "Far", "Speck" } do
		local shape = Schools.Shape(`{kind.Name} {level}`, kind.Name, detail, list, reach)
		if level == 1 then
			corners = shape.Triangles
			part = Mesh.Part(kind.Name, shape, look, CFrame.identity, ReplicatedStorage)
			part.CastShadow = false
			part.CustomLodLevels = 3
		elseif level == 2 then
			part.CustomLod1MeshId = shape.Id
			part.CustomLod1Ratio = shape.Triangles / corners
		else
			part.CustomLod2MeshId = shape.Id
			part.CustomLod2Ratio = shape.Triangles / corners
		end
		rest()
	end
	return part
end

-- --- all of them -----------------------------------------------------------------

type School = {
	Kind: Kind,
	Number: number,
	Bed: Beds.Bed,
	-- Where it is from the middle of its cell, and how far under the level of the water there.
	East: number,
	North: number,
	Down: number,
	Turn: number,
	Own: number,
	-- How far from its middle a fish may be.
	Wide: number,
	Slot: Beds.Slot?,
	-- Metres from the eye, and with the way there, see `HURRY`.
	Off: number,
	Far: number,
}
type Held = { Stamp: number, Cell: Grid.Cell, Floor: Where.Floor?, Schools: { School } }

export type Shoals = {
	-- `eye` in the world, the seconds since the last time, metres of water over it, and `jumped` if it was put somewhere else.
	Step: (eye: Vector3, delta: number, depth: number, jumped: boolean) -> (),
	Count: () -> (number, number),
	Destroy: () -> (),
}

-- `strange` is how far the kinds that the planet makes up are from Earth's, and `invented` how many of the schools are of them.
-- `idle` says whether nobody else makes meshes ahead of time.
function Shoals.new(ground: Terrain, planet: TerrainPlanet, way: Ahead.Way, parent: Instance, invented: number, strange: number, idle: () -> boolean): Shoals
	local grid = Grid.new(planet.Radius, CELL)
	local held: { [number]: Held } = {}
	local waters = { SALT, FRESH, DARK }
	-- One bed for each water. The number of a kind in its list is that of its mesh.
	local beds: { [{ Kind }]: Beds.Bed } = {}
	for _, list in waters do
		beds[list] = Beds.new("Fish", {}, 1, REACH + 30, parent)
	end
	local look: Material? = nil
	local wanted, haste, alive = false, false, true
	local stamp, schools, count = 0, 0, 0
	local eye = Vector3.zero
	-- Metres that fish are seen from here, and where that is going.
	local reach, goal = REACH, REACH
	-- Cells and schools that are missing, the nearest last, and where the eye was when they were looked for.
	type Want = { Row: number, Column: number, Key: number, Far: number }
	local cells: { Want } = {}
	local missing: { School } = {}
	local homes: { [School]: Held } = {}
	local looked: Ahead.Spot = { Latitude = 1e9, Longitude = 1e9, Over = 1e9, Low = 1e9, Later = 0 }
	local asker: Where.Asker = { Ground = ground, Planet = planet, Radius = planet.Radius }

	local function take(school: School)
		if school.Slot ~= nil then
			school.Bed:Take(school.Slot)
			school.Slot = nil
			schools -= 1
			count -= school.Kind.Count
		end
	end

	-- Those that may live about here: their meshes are made before anybody needs them.
	local likely: { [Kind]: boolean } = {}
	local worths: { number } = {}
	local function choose(list: { Kind }, at: Place, luck: number): (Kind?, number)
		local whole = 0
		for index, kind in list do
			local worth = kind.Worth(at)
			if string.sub(kind.Name, 1, 8) == "Invented" then
				worth *= invented * 2
			end
			worths[index] = worth
			whole += worth
		end
		for index, kind in list do
			likely[kind] = likely[kind] or worths[index] > 0.02 * whole
		end
		local pick = luck * math.max(whole, 1)
		for index, kind in list do
			pick -= worths[index]
			if pick <= 0 then
				return kind, index
			end
		end
		return nil, 0
	end

	-- Finds out who may live in the sea below an eye that is still far from any water.
	local guessed = math.huge
	local function guess(at: Vector3)
		local climate = planet:GetClimateAt(at)
		if climate == nil or math.abs(climate.Temperature - guessed) < 2 then
			return
		end
		guessed = climate.Temperature
		local warmth = Smooth(17, 22, guessed)
		for _, depth in { 5, 12, 22 } do
			choose(SALT, {
				Floor = { Rock = climate.Rock } :: any, Depth = depth, Reef = warmth, Kelp = Smooth(18, 14.5, guessed),
				Grass = Smooth(15, 8, depth), Warm = guessed, Slow = 1,
			}, 0)
		end
	end

	-- Who lives in a cell. False if the planet can not tell yet.
	local function settle(want: Want): boolean
		local place = grid:At(want.Row, want.Column)
		local f, later = Where.At(asker, place, 3)
		if later then
			return false
		end
		local cell: Held = { Stamp = stamp, Cell = place, Floor = f, Schools = {} }
		held[want.Key] = cell
		if f == nil then
			return true
		end
		local key = want.Key
		for try = 1, if f.Salt then 5 else 7 do
			local east, north = (Hash(key, try, 1) * 2 - 1) * f.HalfEast, (Hash(key, try, 2) * 2 - 1) * f.HalfNorth
			local depth, dx, dn = Where.Depth(f, east, north)
			if depth < 0.7 then
				continue
			end
			local at: Place = {
				Floor = f, Depth = depth, Reef = Where.Reef(f, east, north, depth), Kelp = Where.Kelp(f, east, north, depth),
				Grass = Where.Grass(f, east, north, depth, math.sqrt(dx * dx + dn * dn)), Warm = f.Warm, Slow = Smooth(0.9, 0.3, f.Flow),
			}
			local list = if not f.Salt then FRESH elseif depth > 180 then DARK else SALT
			local kind, number = choose(list, at, Hash(key, try, 3))
			if kind == nil then
				continue
			end
			local over = 0
			local _, tall = Room(kind)
			local luck = Hash(key, try, 4)
			if kind.Over ~= nil then
				over = kind.Over[1] + (kind.Over[2] - kind.Over[1]) * luck
			elseif kind.Under ~= nil then
				over = depth - (kind.Under[1] + (kind.Under[2] - kind.Under[1]) * luck)
			end
			-- Room below and above, and beds that rise within its ring.
			local steep = math.sqrt(dx * dx + dn * dn) * kind.Wide
			if over < math.max(tall, steep) or depth - over < 0.15 + tall then
				continue
			end
			local down = (ground:GetDistance(f.Middle + f.East * east + f.North * north) or 0) - over
			table.insert(cell.Schools, {
				Kind = kind, Number = number, Bed = beds[list], East = east, North = north, Down = down, Turn = luck * TAU, Own = Hash(key, try, 5),
				Wide = kind.Wide * 1.35 + 1, Off = math.huge, Far = math.huge,
			})
		end
		return true
	end

	-- Metres from a spot of the eye's way to a school.
	local function away(cell: Held, school: School, spot: Ahead.Spot): number
		local f = cell.Floor :: Where.Floor
		local east, north = way.From(spot, cell.Cell.Latitude, cell.Cell.Longitude)
		local x, z, y = east + school.East, north + school.North, f.Level - school.Down - spot.Over
		return math.sqrt(x * x + y * y + z * z)
	end

	-- Looks which schools come and which go, and what cells nobody has looked into.
	local function review()
		stamp += 1
		table.clear(homes)
		local wants: { [number]: Want } = {}
		local cellsNow: { Want }, missingNow: { School } = {}, {}
		local widest = reach + CELL * 0.5 + 14
		for _, spot in way.Spots do
			if not wanted and spot.Low > REACH then
				continue
			end
			grid:Near(spot.Latitude, spot.Longitude, widest + CELL, function(key, row, column, off)
				local cell = held[key]
				if cell ~= nil then
					cell.Stamp = stamp
				elseif off < widest then
					local far = off + spot.Later * HURRY
					local want = wants[key]
					if want == nil then
						want = { Row = row, Column = column, Key = key, Far = far }
						wants[key] = want
						table.insert(cellsNow, want)
					elseif far < want.Far then
						want.Far = far
					end
				end
			end)
		end
		table.sort(cellsNow, function(a: Want, b: Want)
			return a.Far > b.Far
		end)
		for key, cell in held do
			for _, school in cell.Schools do
				school.Off, school.Far = math.huge, math.huge
				if cell.Stamp == stamp then
					for _, spot in way.Spots do
						local off = away(cell, school, spot)
						school.Off = math.min(school.Off, off)
						school.Far = math.min(school.Far, off + spot.Later * HURRY)
					end
				end
				local room = reach + school.Wide + STEP
				if school.Off > room + SLACK then
					take(school)
				elseif school.Slot == nil and school.Off < room then
					homes[school] = cell
					table.insert(missingNow, school)
				end
			end
			if cell.Stamp ~= stamp then
				held[key] = nil
			end
		end
		table.sort(missingNow, function(a: School, b: School)
			return a.Far > b.Far
		end)
		cells, missing, looked = cellsNow, missingNow, way.Spots[1]
	end

	-- Makes the mesh of a kind, over some frames.
	local function dress(list: { Kind }, number: number)
		local made = look or Fish.Dress(strange)
		look = made
		beds[list]:Dress(number, Make(list[number], made, function()
			task.wait()
		end))
	end

	local function lay(school: School)
		local cell = homes[school]
		local f, bed = cell.Floor :: Where.Floor, school.Bed
		local middle = planet:PointAt(cell.Cell.Latitude, cell.Cell.Longitude, f.Level)
		local place = middle + f.East * school.East + f.North * school.North - f.Up * school.Down
		local points = buffer.create(Beds.Point)
		local home, zero = bed:HomeAt(place)
		Beds.Write(points, 0, place - zero, f.Up, school.Turn, Vector3.one, Color3.new(1, 1, 1), school.Number, school.Own)
		school.Slot = bed:Lay(home, points, 1, not way.Fresh() and away(cell, school, way.Spots[1]) < reach + school.Wide)
		schools += 1
		count += school.Kind.Count
	end

	task.spawn(function()
		-- The mesh of a large school takes some milliseconds, so it is made over some frames, and over more if nobody needs it yet.
		local mine, breaths, each, others = coroutine.running(), 0, 4, Mesh.Breathe
		Mesh.Breathe = function()
			if coroutine.running() == mine then
				breaths += 1
				if breaths % (if haste then 16 else each) == 0 then
					task.wait()
				end
			elseif others ~= nil then
				others()
			end
		end
		while alive do
			local spot = way.Spots[1]
			local east, north = way.From(spot, looked.Latitude, looked.Longitude)
			local moved = math.max(math.abs(east), math.abs(north), math.abs(spot.Over - looked.Over))
			local near = wanted
			for _, next_ in way.Spots do
				near = near or next_.Low < REACH
			end
			local busy = false
			if (near or next(held) ~= nil) and not (moved < math.max(STEP, way.Speed * 0.08)) then
				review()
			end
			each = 4
			-- Many are missing at a new place alone.
			for _ = 1, if haste then 12 elseif #cells > 12 then 3 else 1 do
				local want = cells[#cells]
				if want == nil then
					break
				end
				busy = true
				if not settle(want) then
					break
				end
				cells[#cells] = nil
				if #cells % 4 == 0 then
					review()
				end
			end
			for _ = 1, if haste then 60 else 6 do
				local school = missing[#missing]
				if school == nil then
					break
				end
				busy = true
				missing[#missing] = nil
				if school.Bed.Templates[school.Number] ~= nil then
					lay(school)
					continue
				end
				for _, list in waters do
					if beds[list] == school.Bed then
						dress(list, school.Number)
					end
				end
				-- The eye has moved meanwhile.
				review()
				break
			end
			if not busy then
				haste = false
				each = 4
				if idle() then
					if not near then
						guess(eye)
					end
					for _, list in waters do
						for number, kind in list do
							if not busy and likely[kind] and beds[list].Templates[number] == nil then
								busy = true
								dress(list, number)
							end
						end
					end
				end
			end
			task.wait(if busy or way.Speed > 5 then 0 else 0.05)
		end
	end)

	local toldAt, toldReach = Vector3.zero, 0
	return {
		Step = function(at: Vector3, delta: number, depth: number, jumped: boolean)
			haste = haste or jumped
			eye = at
			-- From above, fish are seen in shallow water alone, and from near by.
			local spot = way.Spots[1]
			wanted = depth > 0 or spot.Low < REACH
			-- A lake begins where a sea ends, and the fish that are too far off for it shrink meanwhile.
			local cell = held[grid:Key(spot.Latitude, spot.Longitude)]
			if cell ~= nil and cell.Floor ~= nil then
				goal = if cell.Floor.Salt then REACH else FRESH_REACH
			end
			reach = if jumped then goal else reach + math.clamp(goal - reach, -8 * delta, 8 * delta)
			if look ~= nil and ((at - toldAt).Magnitude > 0.12 or reach ~= toldReach) then
				toldAt, toldReach = at, reach
				look:SetMaterialParameter("eye", Rect.new(at.X, at.Y, at.Z, reach))
			end
		end,
		Count = function()
			return schools, count
		end,
		Destroy = function()
			alive = false
		end,
	}
end

return Shoals
