--!native
--!strict
--!optimize 2
-- All that is rooted under water, and what drifts there, cell by cell round the eye. One thread builds the meshes and lays the cells, a little of
-- it each frame. What stands where follows from the planet's `Seed` and the place alone.
--
-- Three things reach far, to be seen from above: the heads of a reef, the mats of a meadow, and kelp that lies on the
-- water. The rest is there near the eye alone, and grows out of the ground at the edge of its reach.
--
-- The nearest is laid first, whatever it is, and what the eye will be near in a moment counts as near. Meshes are made as soon
-- as the demo runs, while there is nothing else to do. As long as all that is near stands, a frame has little work, and the
-- nearer something is that is missing, the more.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Mesh = require(script.Parent.Parent.ReefKit.Mesh)
local Kinds = require(script.Parent.Parent.ReefForms.Kinds)
local Looks = require(script.Parent.Parent.ReefForms.Looks)
local Ahead = require(script.Parent.Ahead)
local Beds = require(script.Parent.Beds)
local Crabs = require(script.Parent.Crabs)
local Drift = require(script.Parent.Drift)
local Dress = require(script.Parent.Dress)
local Grid = require(script.Parent.Grid)
local Rocks = require(script.Parent.Rocks)
local Weeds = require(script.Parent.Weeds)
local Where = require(script.Parent.Where)

local Rooted = {}

local Hash = Grid.Hash
local Smooth = Where.Smooth
local TAU = math.pi * 2
local v3, rgb = Vector3.new, Color3.fromRGB

-- Work for one frame, counted in questions to the ground, some 15 microseconds each: as a rule, when things are missing that
-- should stand by now, in the first second at a new place, and for meshes that nobody needs yet.
local CALM, QUICK, HASTY, EARLY = 16, 240, 600, 24
-- The share of such a question that it takes to find out whether something stands at one place of a cell.
local TRY = 0.25
-- Points of a mesh that take as long as one such question.
local POINTS = 24
-- A place where the eye is in a second counts as so many metres further off than it is from there.
local HURRY = 40
-- Metres round the eye that far things, corals, kelp, grass and weeds are laid in.
local FAR, REEF, KELP, GRASS, WEED, DRIFT = 1400, 84, 108, 36, 60, 64
-- The share of a layer's reach at which its shader has let everything shrink to nothing, so that a whole cell can come unseen.
local EDGE = 0.9

-- --- meshes --------------------------------------------------------------------

-- `Shadow` is for what never moves, see the rock in `Dress`.
export type Ladder = { Name: string, Make: (level: number) -> Mesh.Builder, Look: Material, Smooth: boolean?, Shadow: boolean? }

-- Three meshes for near and far as one template. The middle of its box is its foot, for that is what a point places.
local function Template(one: Ladder): MeshPart
	local half = Vector3.zero
	local built = {}
	for level = 1, 3 do
		local b = one.Make(level - 1)
		half = half:Max(-b.Low):Max(b.High)
		built[level] = b
	end
	local part: MeshPart
	for level, b in built do
		Mesh.Point(b, -half, Vector3.yAxis)
		Mesh.Point(b, half, Vector3.yAxis)
		local shape = Mesh.Finish(b, `Sea{one.Name}{level}`, one.Smooth)
		if level == 1 then
			part = Mesh.Part(one.Name, shape, one.Look, CFrame.identity, ReplicatedStorage)
			part.CastShadow = one.Shadow == true
			part.CustomLodLevels = 3
		elseif level == 2 then
			part.CustomLod1MeshId = shape.Id
			part.CustomLod1Ratio = built[2].Corners / built[1].Corners
		else
			part.CustomLod2MeshId = shape.Id
			part.CustomLod2Ratio = built[3].Corners / built[1].Corners
		end
	end
	return part
end

-- --- the corals ------------------------------------------------------------------

type Coral = { Kind: Kinds.Kind, First: number, Forms: number }

-- The kinds that are built twice, as an eye would know one of them again.
local TWICE = { Table = true, Staghorn = true, Elkhorn = true, Boulder = true, Brain = true, Lettuce = true, Fan = true, Tree = true, Bush = true }

local function Kind(list: { Kinds.Kind }, name: string): Kinds.Kind
	for _, kind in list do
		if kind.Name == name then
			return kind
		end
	end
	error(`no coral is called {name}`)
end

-- --- the cells --------------------------------------------------------------------

type Head = { East: number, North: number, Depth: number, Size: number, Form: number, Turn: number, Slot: Beds.Slot? }
type Held = {
	Stamp: number,
	Slot: Beds.Slot?,
	-- Where it is, and of a far cell its heads and its water.
	Cell: Grid.Cell,
	Heads: { Head }?,
	Floor: Where.Floor?,
	-- Whether corals may stand on some of its heads.
	Crowned: boolean?,
	-- The second at which a cell without water is asked again, for the water of a new place may come later than the eye.
	Doubt: number?,
}
-- `Far` is metres from the eye to its nearest side, see `HURRY`.
type Want = { Row: number, Column: number, Key: number, Far: number }
type Layer = {
	Name: string,
	Grid: Grid.Grid,
	Reach: number,
	Side: number,
	Room: number,
	Bed: Beds.Bed?,
	Ladders: { Ladder },
	-- Those of them that are made.
	Parts: { MeshPart },
	Looks: { Material },
	-- What of the far cells has to be there before this is laid at all.
	Wants: string?,
	Fill: (floor: Where.Floor, points: buffer, held: Held) -> number,
	Held: { [number]: Held },
	Count: number,
	Missing: { Want },
	-- Where its looks were told that the eye is.
	Told: Vector3,
	-- Where the eye was at the last look round, on the ball, and how high.
	Latitude: number,
	Longitude: number,
	High: number,
	Again: boolean,
	-- The first `Doubt` of its cells.
	Doubt: number,
}

export type Rooted = {
	-- `jumped` if the eye was put somewhere else, and `way` has to know where it is.
	Step: (jumped: boolean) -> (),
	-- Cells that have something in them, points, and whether anything is still to come.
	Count: () -> (number, number, boolean),
	-- Whether all meshes are made.
	Ready: () -> boolean,
	Destroy: () -> (),
}

function Rooted.new(ground: Terrain, planet: TerrainPlanet, camera: Camera, way: Ahead.Way, parent: Instance): Rooted
	Grid.Sow(planet.Seed)
	local dress = Dress.Make()
	local corals = Looks.Round()

	-- --- time --------------------------------------------------------------------

	local worker: thread? = nil
	local spent, allowed, haste, alive = 0, CALM, true, true
	-- Everything that takes time says how much, and waits for the next frame when this one has had enough.
	local function rest(work: number): boolean
		spent += work
		if spent < allowed then
			return false
		end
		spent = 0
		task.wait()
		return true
	end
	local asker: Where.Asker = { Ground = ground, Planet = planet, Radius = planet.Radius, Rest = rest }
	Mesh.Breathe = function()
		if coroutine.running() == worker then
			rest(256 / POINTS)
		end
	end

	-- --- laying --------------------------------------------------------------------

	-- What the points of the cell that is being laid are counted from.
	local zero = Vector3.zero
	-- As `rest`, amid the points of a cell. It may take until another frame, in which the world has another zero, so places from
	-- before it are worth nothing.
	local function pause(f: Where.Floor, work: number)
		if rest(work) then
			local middle = planet:PointAt(math.deg(math.asin(f.WayY)), math.deg(math.atan2(f.WayX, f.WayZ)), f.Level)
			zero += middle - f.Middle
			f.Middle = middle
		end
	end
	-- The place of the bed under a spot of a floor, and the water over it. The depths of a floor are its first guess. It pauses.
	local function footing(f: Where.Floor, east: number, north: number, depth: number): (Vector3, number)
		pause(f, 0)
		local at = f.Middle + f.East * east + f.North * north - f.Up * depth
		local off = ground:GetDistance(at) or 0
		spent += 1
		return at - f.Up * off, depth + off
	end
	local function slope(f: Where.Floor, dx: number, dn: number): Vector3
		return (f.Up - f.East * dx - f.North * dn).Unit
	end
	local function shade(from: Color3, luck: number, wide: number): Color3
		local by = 1 + (luck - 0.5) * wide
		return Color3.new(math.min(from.R * by, 1), math.min(from.G * by, 1), math.min(from.B * by, 1))
	end

	-- What each kind of coral is worth at a place, and one of them by chance.
	local reef: { Coral } = {}
	local coralLadders: { Ladder } = {}
	local small: { [string]: number } = {}
	do
		local list = table.clone(Kinds.Large)
		for _, name in { "Bush", "Fingers", "Plume", "Whips", "Tubes" } do
			table.insert(list, Kind(Kinds.Middling, name))
		end
		local function add(kind: Kinds.Kind, seed: number)
			table.insert(coralLadders, {
				Name = kind.Name,
				Make = function(level)
					return kind.Make(seed, level)
				end,
				Look = corals[kind.Skin],
				Smooth = kind.Smooth,
			})
		end
		for _, kind in list do
			local forms = if TWICE[kind.Name] then 2 else 1
			table.insert(reef, { Kind = kind, First = #coralLadders + 1, Forms = forms })
			for seed = 1, forms do
				add(kind, seed)
			end
		end
		for _, kind in { Kinds.Clam, Kinds.Mantle, Kinds.Anemone, Kinds.Urchin, Kinds.Star, Kinds.Feathers, Kinds.Rubble } do
			small[kind.Name] = #coralLadders + 1
			add(kind, 1)
		end
	end
	local worths = table.create(#reef, 0)
	-- One kind rules here and another there, as the first that settled has spread. Neighbours have the same rulers.
	local rules, ruled = table.create(#reef, 0), -1
	-- Writes one coral. `normal` and the place are the world's, `up` is straight up and `key` its own chance.
	local function coral(points: buffer, index: number, at: Vector3, normal: Vector3, up: Vector3, depth: number, open: number, scale: number, key: number, luck: number, f: Where.Floor): number
		-- Asking every kind how it likes a place takes as long as some questions to the ground.
		spent += 2
		local level = normal:Dot(up)
		local place: Kinds.Place = { At = v3(0, -4 - depth * 0.25, 0), Normal = v3(0, level, 0), Open = open, Up = level, High = 1 }
		local whole = 0
		if f.Key // 7 ~= ruled then
			ruled = f.Key // 7
			for number in reef do
				rules[number] = 0.12 + 1.6 * Hash(ruled, number, 60) ^ 2
			end
		end
		for number, one in reef do
			local worth = one.Kind.Likes(place) * rules[number]
			worths[number] = worth
			whole += worth
		end
		if whole <= 0 then
			return index
		end
		local pick = Hash(key, luck, 61) * whole
		local chosen = reef[1]
		for number, one in reef do
			pick -= worths[number]
			if pick <= 0 then
				chosen = one
				break
			end
		end
		local kind = chosen.Kind
		local own = Hash(key, luck, 62)
		local size = (kind.Size[1] + (kind.Size[2] - kind.Size[1]) * own ^ 2) * scale
		local colours = kind.Colours
		local colour = colours[1 + math.floor((Hash(f.Key // 3, chosen.First, 63) * 0.6 + Hash(key, luck, 64) * 0.4) * #colours) % #colours]
		local stands = (normal * kind.Out + up * kind.Rise).Unit
		Beds.Write(points, index, at - normal * 0.03, stands, Hash(key, luck, 65) * TAU, v3(size, size * (kind.Squash or 1), size), shade(colour, Hash(key, luck, 66), 0.3), chosen.First + math.floor(Hash(key, luck, 67) * chosen.Forms), Hash(key, luck, 68))
		return index + 1
	end
	local function little(points: buffer, index: number, name: string, kind: Kinds.Kind, at: Vector3, normal: Vector3, key: number, luck: number): number
		local size = kind.Size[1] + (kind.Size[2] - kind.Size[1]) * Hash(key, luck, 70)
		local colour = kind.Colours[1 + math.floor(Hash(key, luck, 71) * #kind.Colours)]
		Beds.Write(points, index, at, normal, Hash(key, luck, 72) * TAU, Vector3.one * size, shade(colour, Hash(key, luck, 73), 0.2), small[name], Hash(key, luck, 74))
		return index + 1
	end

	-- --- layers --------------------------------------------------------------------

	local layers: { Layer } = {}
	-- Of a degree.
	local metres = math.rad(1) * planet.Radius
	local function layer(name: string, metres: number, reach: number, side: number, room: number, wants: string?, dressed: { Material }, ladders: { Ladder }, fill: any): Layer
		local one: Layer = {
			Name = name, Grid = Grid.new(planet.Radius, metres), Reach = reach, Side = side, Room = room, Ladders = ladders, Parts = {}, Looks = dressed, Wants = wants,
			Fill = fill, Held = {}, Count = 0, Missing = {}, Told = Vector3.one * math.huge, Latitude = 1e9, Longitude = 1e9, High = 1e9, Again = true, Doubt = math.huge,
		}
		table.insert(layers, one)
		return one
	end
	-- What the far cells within so many metres have.
	local near: { [string]: number } = { Reef = math.huge, Kelp = math.huge, Grass = math.huge }

	local HEADS, RAFTS, MATS = 230, 64, 128
	local far = layer("Patches", 192, FAR, 9, HEADS + RAFTS + MATS, nil, { dress.Raft, dress.Mat }, (function(): { Ladder }
		local list: { Ladder } = {}
		for form = 1, Rocks.Forms do
			table.insert(list, { Name = "Head", Make = function(level) return Rocks.Make(form, level) end, Look = dress.Rock, Smooth = true, Shadow = true })
		end
		for form = 1, 2 do
			table.insert(list, { Name = "Raft", Make = function(level) return Weeds.Raft(form, level) end, Look = dress.Raft })
		end
		table.insert(list, { Name = "Mat", Make = function(level) return Weeds.Mat(1, level) end, Look = dress.Mat })
		return list
	end)(), function(f: Where.Floor, points: buffer, held: Held): number
		local index, key = 0, f.Key
		if not f.Salt then
			return 0
		end
		local heads: { Head } = {}
		held.Heads, held.Floor = heads, f
		local reefs, woods, meadows = 0, 0, 0
		for try = 1, HEADS do
			local east, north = (Hash(key, try, 1) * 2 - 1) * f.HalfEast, (Hash(key, try, 2) * 2 - 1) * f.HalfNorth
			local depth = Where.Depth(f, east, north)
			local luck = Hash(key, try, 3)
			pause(f, TRY)
			if Where.Reef(f, east, north, depth, luck / 1.1) * 1.1 > luck then
				local foot, deep = footing(f, east, north, depth)
				local size = math.min(0.3 + 1.25 * Hash(key, try, 4) ^ 1.7, (deep - 0.8) / 2.6)
				if size > 0.25 then
					local turn, form = Hash(key, try, 5) * TAU, 1 + math.floor(Hash(key, try, 6) * Rocks.Forms)
					Beds.Write(points, index, foot - f.Up * 0.25 * size - zero, f.Up, turn, Vector3.one * size, shade(rgb(225, 225, 225), Hash(key, try, 7), 0.35), form, Hash(key, try, 8))
					table.insert(heads, { East = east, North = north, Depth = deep + 0.25 * size, Size = size, Form = form, Turn = turn })
					index += 1
					reefs += 1
				end
			end
		end
		for try = 1, RAFTS do
			local east, north = (Hash(key, try, 11) * 2 - 1) * f.HalfEast, (Hash(key, try, 12) * 2 - 1) * f.HalfNorth
			local least = 0.25 + 0.6 * Hash(key, try, 13)
			pause(f, TRY)
			if Where.Kelp(f, east, north, (Where.Depth(f, east, north)), least) > least then
				woods += 1
				Beds.Write(points, index, f.Middle + f.East * east + f.North * north + f.Up * 0.06 - zero, f.Up, 0, Vector3.one * (0.7 + 0.8 * Hash(key, try, 15)), shade(rgb(122, 104, 42), Hash(key, try, 16), 0.4), Rocks.Forms + 1 + try % 2, 0)
				index += 1
			end
		end
		for try = 1, MATS do
			local east, north = (Hash(key, try, 21) * 2 - 1) * f.HalfEast, (Hash(key, try, 22) * 2 - 1) * f.HalfNorth
			local depth, dx, dn = Where.Depth(f, east, north)
			local least = 0.3 + 0.5 * Hash(key, try, 23)
			pause(f, TRY)
			if Where.Grass(f, east, north, depth, math.sqrt(dx * dx + dn * dn), least) > least then
				meadows += 1
				local foot = footing(f, east, north, depth)
				local normal = slope(f, dx, dn)
				Beds.Write(points, index, foot + normal * 0.12 - zero, normal, Hash(key, try, 24) * TAU, Vector3.one * (0.8 + 0.7 * Hash(key, try, 25)), shade(rgb(92, 104, 52), Hash(key, try, 26), 0.35), Rocks.Forms + 3, 0)
				index += 1
			end
		end
		return index
	end)

	local CORALS = 96
	local coralLooks = { corals.Branch, corals.Star, corals.Brain, corals.Sponge, corals.Flesh, corals.Fan, corals.Mantle }
	-- On the ground between the heads.
	local garden = layer("Corals", 16, REEF, 3, CORALS, "Reef", coralLooks, coralLadders, function(f: Where.Floor, points: buffer): number
		local index, key = 0, f.Key
		for try = 1, CORALS - 2 do
			local east, north = (Hash(key, try, 1) * 2 - 1) * f.HalfEast, (Hash(key, try, 2) * 2 - 1) * f.HalfNorth
			local depth, dx, dn = Where.Depth(f, east, north)
			local luck = Hash(key, try, 3)
			pause(f, TRY)
			local like = Where.Reef(f, east, north, depth, luck)
			if luck < like then
				-- They stand in clumps, with sand between.
				like *= Smooth(0.36, 0.58, Where.Patch(f, east, north, 9, 10))
			end
			if luck < like then
				local foot, deep = footing(f, east, north, depth)
				local normal = slope(f, dx, dn)
				if luck < like * 0.12 then
					index = little(points, index, "Rubble", Kinds.Rubble, foot - zero, normal, key, try)
				elseif luck < like * 0.17 then
					index = little(points, index, "Urchin", Kinds.Urchin, foot - zero, normal, key, try)
				elseif luck < like * 0.2 then
					index = little(points, index, "Star", Kinds.Star, foot - zero, normal, key, try)
				else
					index = coral(points, index, foot - zero, normal, f.Up, deep, 0.85, 0.85, key, try, f)
				end
			end
		end
		return index
	end)

	-- The corals of one head.
	local function crown(record: Held, head: Head, number: number)
		local f, bed = record.Floor :: Where.Floor, garden.Bed :: Beds.Bed
		local middle = planet:PointAt(math.deg(math.asin(f.WayY)), math.deg(math.atan2(f.WayX, f.WayZ)), f.Level)
		local foot = middle + f.East * head.East + f.North * head.North - f.Up * head.Depth
		local home, from = bed:HomeAt(foot)
		local points = buffer.create(CORALS * Beds.Point)
		local key = f.Key * 131 + number
		-- The turn that `Beds.Write` gave the rock: about +Y first, and then from +Y to straight up.
		local stand = CFrame.fromRotationBetweenVectors(Vector3.yAxis, f.Up) * CFrame.Angles(0, head.Turn, 0)
		local index = 0
		local count = math.min(math.floor(14 + 44 * head.Size * head.Size + 24 * head.Size), CORALS)
		for try = 1, count do
			local q = math.sqrt((try - 0.4) / count) * 0.99
			local turn = try * 2.39996 + Hash(key, 0, 1) * TAU
			local x, z = math.cos(turn) * q * Rocks.Wide * 0.86, math.sin(turn) * q * Rocks.Wide * 0.86
			local high = Rocks.Height(head.Form, x, z)
			-- All of these places are counted from the head, so they stand it when the world gets another zero.
			rest(0)
			if high > 0.1 then
				local normal = stand:VectorToWorldSpace(Rocks.Normal(head.Form, x, z))
				local at = foot + stand:VectorToWorldSpace(v3(x, high, z)) * head.Size
				local luck = Hash(key, try, 2)
				if luck < 0.03 then
					index = little(points, index, "Anemone", Kinds.Anemone, at - from, normal, key, try)
				elseif luck < 0.06 then
					index = little(points, index, "Feathers", Kinds.Feathers, at - from, normal, key, try)
				elseif luck < 0.075 and index < CORALS - 1 and normal:Dot(f.Up) > 0.8 then
					little(points, index, "Clam", Kinds.Clam, at - from, normal, key, try)
					index = little(points, index + 1, "Mantle", Kinds.Mantle, at - from, normal, key, try)
				else
					index = coral(points, index, at - from, normal, f.Up, head.Depth, math.clamp(0.4 + high * 0.4, 0.3, 1), 0.65 + 0.15 * head.Size, key, try, f)
				end
			end
		end
		local floor = f :: Where.Floor
		local latitude, longitude = math.deg(math.asin(floor.WayY)) + head.North / metres, math.deg(math.atan2(floor.WayX, floor.WayZ))
		local east, north = way.From(way.Spots[1], latitude, longitude)
		head.Slot = bed:Lay(home, points, index, not way.Fresh() and math.sqrt((east + head.East) ^ 2 + north ^ 2) < REEF)
	end

	-- Metres that the three heights of kelp are made for.
	local TALL = { 8, 14, 22 }
	layer("Kelp", 24, KELP, 3, 40, "Kelp", { dress.Kelp }, (function(): { Ladder }
		local list: { Ladder } = {}
		for _, tall in TALL do
			for form = 1, 2 do
				table.insert(list, {
					Name = "Kelp",
					Make = function(level)
						return Weeds.Kelp({ Tall = tall, Stems = 2 + form, Blades = 3.4, Long = 0.75, Wide = 0.1, Trail = 2.5, Crown = if form == 1 then 0 else 0.3 }, form + tall, level)
					end,
					Look = dress.Kelp,
				})
			end
		end
		return list
	end)(), function(f: Where.Floor, points: buffer): number
		local index, key = 0, f.Key
		for try = 1, 40 do
			local east, north = (Hash(key, try, 1) * 2 - 1) * f.HalfEast, (Hash(key, try, 2) * 2 - 1) * f.HalfNorth
			local depth = Where.Depth(f, east, north)
			local luck = Hash(key, try, 3)
			pause(f, TRY)
			if Where.Kelp(f, east, north, depth, luck / 0.75) * 0.75 > luck then
				local foot, deep = footing(f, east, north, depth)
				local class = if deep < 11 then 1 elseif deep < 18 then 2 else 3
				-- Some are young and end below the surface.
				local grown = if Hash(key, try, 4) < 0.25 then 0.35 + 0.5 * Hash(key, try, 5) else 1
				local tall = deep * grown / TALL[class]
				local wide = math.clamp(tall, 0.6, 1.3)
				Beds.Write(points, index, foot - zero, f.Up, (Hash(key, try, 6) - 0.5) * 0.9, v3(wide, tall, wide), shade(rgb(132, 118, 44), Hash(key, try, 7), 0.45), class * 2 - 1 + try % 2, Hash(key, try, 8))
				index += 1
			end
		end
		return index
	end)

	layer("Grass", 12, GRASS, 3, 110, "Grass", { dress.Grass }, (function(): { Ladder }
		local list: { Ladder } = {}
		for form = 1, 3 do
			table.insert(list, {
				Name = "Grass",
				Make = function(level)
					return Weeds.Tuft(0.55 + 0.12 * form, 1.5, 44, 0.014 + 0.003 * form, form, level)
				end,
				Look = dress.Grass,
			})
		end
		return list
	end)(), function(f: Where.Floor, points: buffer): number
		local index, key = 0, f.Key
		for try = 1, 110 do
			local east, north = (Hash(key, try, 1) * 2 - 1) * f.HalfEast, (Hash(key, try, 2) * 2 - 1) * f.HalfNorth
			local depth, dx, dn = Where.Depth(f, east, north)
			local luck = Hash(key, try, 3)
			pause(f, TRY)
			local like = Where.Grass(f, east, north, depth, math.sqrt(dx * dx + dn * dn), luck)
			if like > luck then
				local foot = footing(f, east, north, depth)
				local tall = 0.5 + 0.6 * like * (0.6 + 0.5 * Hash(key, try, 4))
				Beds.Write(points, index, foot - zero, slope(f, dx, dn), Hash(key, try, 5) * TAU, v3(1, tall, 1), shade(rgb(122, 142, 62), Hash(key, try, 6), 0.35), 1 + try % 3, Hash(key, try, 7))
				index += 1
			end
		end
		return index
	end)

	-- Everything else: what clings to rocks, stands in ponds and lives where it is dark.
	local WRACK, LETTUCE, SHELLS, PONDWEED, LILY, BLOSSOM, WORMS, GLASS, URCHIN, STAR, CRAB = 1, 3, 4, 5, 7, 9, 10, 12, 14, 15, 16
	local crab = Crabs.Look()
	local weeds = layer("Weeds", 24, WEED, 4, 110, nil, { dress.Weed, dress.Shell, dress.Pond, dress.Petal, dress.Worm, dress.Glass, corals.Star, crab }, (function(): { Ladder }
		local list: { Ladder } = {}
		local function add(name: string, forms: number, make: (seed: number, level: number) -> Mesh.Builder, look: Material, smooth: boolean?)
			for form = 1, forms do
				table.insert(list, { Name = name, Make = function(level) return make(form, level) end, Look = look, Smooth = smooth })
			end
		end
		add("Wrack", 2, Weeds.Wrack, dress.Weed)
		add("Lettuce", 1, Weeds.Lettuce, dress.Weed)
		add("Shells", 1, Weeds.Shells, dress.Shell)
		add("Pondweed", 2, Weeds.Pondweed, dress.Pond)
		add("Lily", 2, Weeds.Lily, dress.Pond)
		add("Blossom", 1, Weeds.Blossom, dress.Petal)
		add("Worms", 2, Weeds.Worms, dress.Worm)
		add("Glass", 2, Weeds.Glass, dress.Glass)
		add("Urchin", 1, Kinds.Urchin.Make, corals.Star)
		add("Star", 1, Kinds.Star.Make, corals.Star)
		add("Crab", 2, Crabs.Make, crab)
		return list
	end)(), function(f: Where.Floor, points: buffer): number
		local index, key = 0, f.Key
		local function put(at: Vector3, up: Vector3, size: Vector3, colour: Color3, mesh: number, try: number)
			Beds.Write(points, index, at - zero, up, Hash(key, try, 5) * TAU, size, shade(colour, Hash(key, try, 6), 0.4), mesh, Hash(key, try, 7))
			index += 1
		end
		for try = 1, 100 do
			local east, north = (Hash(key, try, 1) * 2 - 1) * f.HalfEast, (Hash(key, try, 2) * 2 - 1) * f.HalfNorth
			local depth, dx, dn = Where.Depth(f, east, north)
			local luck, own = Hash(key, try, 3), Hash(key, try, 4)
			pause(f, TRY)
			if f.Salt then
				local normal = slope(f, dx, dn)
				local tide = Where.Tide(f, depth)
				if luck > 0.84 and f.Warm > 12 and depth > -1.4 and depth < 1.4 then
					-- They wade as well. Red ones on rocks, and on sand the colour of sand.
					local foot = footing(f, east, north, depth)
					put(foot, normal, Vector3.one * (0.7 + 0.9 * own * own), if f.Rock > 0.6 then rgb(188, 62, 36) elseif own < 0.5 then rgb(206, 178, 138) else rgb(178, 112, 70), CRAB + (if f.Rock < 0.6 and own > 0.5 then 1 else 0), try)
					continue
				end
				if luck < tide then
					local foot, deep = footing(f, east, north, depth)
					local size = Vector3.one * (0.6 + 0.8 * own)
					if luck < tide * 0.62 then
						put(foot, normal, size * 1.2, if f.Warm > 16 then rgb(150, 124, 52) else rgb(108, 96, 40), WRACK + try % 2, try)
					elseif luck < tide * 0.78 then
						put(foot, normal, size, rgb(110, 158, 48), LETTUCE, try)
					elseif deep < 2.5 then
						put(foot, normal, size, rgb(74, 80, 104), SHELLS, try)
					end
					continue
				end
				local wood = Where.Kelp(f, east, north, depth, luck / 0.5)
				if luck < wood * 0.5 then
					local foot = footing(f, east, north, depth)
					if luck < wood * 0.4 then
						put(foot, normal, Vector3.one * (0.8 + 1.4 * own), if own < 0.45 then rgb(142, 56, 58) else rgb(116, 104, 44), WRACK + try % 2, try)
					elseif luck < wood * 0.47 then
						put(foot, normal, Vector3.one * (0.5 + 0.4 * own), rgb(108, 46, 98), URCHIN, try)
					else
						put(foot, normal, Vector3.one * (1 + own), rgb(206, 98, 46), STAR, try)
					end
					continue
				end
				local dark = Where.Deep(f, east, north, depth)
				if luck < dark * 0.3 then
					local foot = footing(f, east, north, depth)
					if own < 0.45 then
						put(foot, normal, Vector3.one * (0.7 + 1.6 * own), rgb(214, 206, 188), GLASS + try % 2, try)
					else
						put(foot, normal, Vector3.one * (0.4 + 0.8 * own), rgb(224, 220, 204), WORMS + try % 2, try)
					end
				elseif luck > 0.985 and depth > 1.5 and depth < 60 then
					put(footing(f, east, north, depth), normal, Vector3.one * (0.7 + 0.6 * own), rgb(196, 112, 60), STAR, try)
				end
			elseif depth > 0.2 and depth < 8 then
				local weeds, lilies = Where.Pond(f, east, north, depth)
				local flat = try % 4 == 0
				if flat and luck < lilies or not flat and luck < weeds * 0.8 then
					local foot, deep = footing(f, east, north, depth)
					-- A river falls on its way through the cell, so its surface is asked for again.
					local water = workspace:GetWaterAt(foot + f.Up * 0.3)
					spent += 1
					if water == nil then
						continue
					end
					deep += water.RestHeight - f.Level
					if deep < 0.2 then
						continue
					end
					if flat then
						local top = foot + f.Up * deep
						local size = Vector3.one * (0.8 + 0.7 * own)
						put(top, f.Up, size, rgb(104, 142, 62), LILY + try % 2, try)
						if own > 0.55 and index < 109 then
							put(top + f.North * 0.12, f.Up, Vector3.one * (0.9 + 0.5 * own), if own > 0.8 then rgb(250, 190, 214) else rgb(250, 246, 236), BLOSSOM, try)
						end
					else
						local tall = math.min(deep * (0.4 + 0.45 * own), 2.6)
						put(foot, f.Up, v3(math.min(0.7 + tall * 0.3, 1.4), tall, math.min(0.7 + tall * 0.3, 1.4)), rgb(98, 124, 50), PONDWEED + try % 2, try)
					end
				end
			end
		end
		return index
	end)

	-- Jellyfish come in swarms, and where it is dark there are others, that shine.
	local drifts = Drift.Make()
	layer("Drift", 32, DRIFT, 3, 24, nil, { drifts.Look }, drifts.Ladders, function(f: Where.Floor, points: buffer): number
		local index, key = 0, f.Key
		if not f.Salt or f.Deepest < 4 then
			return 0
		end
		for try = 1, 24 do
			local east, north = (Hash(key, try, 1) * 2 - 1) * f.HalfEast, (Hash(key, try, 2) * 2 - 1) * f.HalfNorth
			local depth = Where.Depth(f, east, north)
			local dark = Smooth(120, 220, depth)
			local swarm = Smooth(0.62, 0.74, Where.Patch(f, east, north, 90, 11))
			if depth < 4 or Hash(key, try, 3) > math.max(swarm, dark) then
				continue
			end
			local own = Hash(key, try, 4)
			-- In the sunlit sea some metres under the surface, in the deep some metres over the bed: that is where eyes are.
			local sunk = if dark > 0.5 then depth - 1.5 - 14 * own * own else math.min(1.5 + 9 * own, depth - 1.8)
			local which = if dark > 0.5 then 3 + math.floor(Hash(key, try, 5) * 3) elseif f.Warm > 16 then 1 else 2
			local lean = (f.Up + (f.East * (Hash(key, try, 6) - 0.5) + f.North * (Hash(key, try, 7) - 0.5)) * 0.7).Unit
			local place = f.Middle + f.East * east + f.North * north - f.Up * sunk
			local size = 0.55 + 0.8 * Hash(key, try, 8) ^ 2
			Beds.Write(points, index, place - zero, lean, Hash(key, try, 9) * TAU, Vector3.one * size, shade(drifts.Colours[which], Hash(key, try, 10), 0.3), which, Hash(key, try, 11))
			index += 1
		end
		return index
	end)

	-- --- coming and going ----------------------------------------------------------------

	local stamp = 0
	local eye = camera.CFrame.Position
	-- Metres of the eye over the sea.
	local over = math.huge

	local function drop(one: Layer, key: number, held: Held)
		if held.Slot ~= nil then
			(one.Bed :: Beds.Bed):Take(held.Slot)
			one.Count -= 1
		end
		for _, head in held.Heads or {} :: { Head } do
			if head.Slot ~= nil then
				(garden.Bed :: Beds.Bed):Take(head.Slot)
			end
		end
		one.Held[key] = nil
	end

	-- How far a layer reaches on the ground from an eye so high over its water, and that height.
	local function reachOf(one: Layer, spot: Ahead.Spot): (number, number)
		local high = math.max(if one == weeds then spot.Low else spot.Over, 0)
		if high >= one.Reach or one.Wants ~= nil and near[one.Wants] > one.Reach then
			return 0, high
		end
		return math.sqrt(one.Reach * one.Reach - high * high), high
	end

	-- Within how many metres of the eye a layer has to stand. Under water nobody sees the far cells.
	local function needOf(one: Layer): number
		return if one == far then math.clamp(150 + 6 * over, 150, FAR) else one.Reach
	end

	-- Finds what cells are missing and lets go of those that are too far off from the eye and from where it goes.
	local function look(one: Layer)
		stamp += 1
		local wants: { [number]: Want } = {}
		local missing: { Want } = {}
		local now, visits = time(), 0
		-- From the middle of a cell to its side, and somewhat more towards its corners.
		local half = one.Grid.Metres * 0.7
		one.Doubt = math.huge
		for _, spot in way.Spots do
			local reach, high = reachOf(one, spot)
			if reach <= 0 then
				continue
			end
			-- What stays has a little more room than what comes, so that nobody at the edge comes and goes.
			one.Grid:Near(spot.Latitude, spot.Longitude, reach + one.Grid.Metres * 1.5, function(key, row, column, off)
				visits += 1
				local held = one.Held[key]
				if held ~= nil then
					held.Stamp = stamp
					local doubt = held.Doubt
					if doubt == nil then
						return
					elseif doubt > now then
						one.Doubt = math.min(one.Doubt, doubt)
						return
					end
				elseif off >= reach + half then
					return
				end
				local side = math.max(off - half, 0)
				local away = math.sqrt(side * side + high * high) + spot.Later * HURRY
				local want = wants[key]
				if want == nil then
					want = { Row = row, Column = column, Key = key, Far = away }
					wants[key] = want
					table.insert(missing, want)
				elseif away < want.Far then
					want.Far = away
				end
			end)
		end
		table.sort(missing, function(a: Want, b: Want)
			return a.Far > b.Far
		end)
		one.Missing = missing
		for key, held in one.Held do
			if held.Stamp ~= stamp then
				drop(one, key, held)
			end
		end
		local spot = way.Spots[1]
		one.Latitude, one.Longitude, one.High, one.Again = spot.Latitude, spot.Longitude, spot.Over, false
		rest(1 + visits * 0.05)
	end

	-- Makes the next mesh of a layer, and its bed with the last one.
	local function make(one: Layer)
		local parts = one.Parts
		table.insert(parts, Template(one.Ladders[#parts + 1]))
		if #parts == #one.Ladders then
			one.Bed = Beds.new(one.Name, parts :: any, one.Room, if one == far then FAR else one.Reach + 30, parent)
		end
		rest(1)
	end

	local function lay(one: Layer, want: Want)
		local cell = one.Grid:At(want.Row, want.Column)
		local held: Held = { Cell = cell, Stamp = stamp }
		local floor, later = Where.At(asker, cell, one.Side)
		spent += 6
		if later then
			one.Again = true
			return
		end
		if floor == nil then
			-- Everything else goes by the far cells, so those are asked twice.
			if one == far and one.Held[want.Key] == nil then
				local again = time() + 4
				held.Doubt = again
				one.Doubt = math.min(one.Doubt, again)
			end
			one.Held[want.Key] = held
			return
		end
		one.Held[want.Key] = held
		local bed = one.Bed :: Beds.Bed
		local home, from = bed:HomeAt(floor.Middle)
		zero = from
		local points = buffer.create(one.Room * Beds.Point)
		local count = one.Fill(floor, points, held)
		if count > 0 then
			-- What somebody could see come grows.
			local east, north = way.From(way.Spots[1], cell.Latitude, cell.Longitude)
			local high = math.max(over, 0)
			local seen = not way.Fresh() and math.sqrt(east * east + north * north + high * high) - one.Grid.Metres * 0.7 < needOf(one)
			local slot = bed:Lay(home, points, count, seen)
			held.Slot = slot
			one.Count += 1
			if seen and held.Heads ~= nil and #held.Heads > 0 then
				bed:Rise(slot, points, #held.Heads)
			end
		elseif home.Used == 0 then
			bed:Tidy()
		end
	end

	-- Heads near the eye that have no corals, the nearest last, and where the eye was when they were looked for.
	type Bare = { Held: Held, Head: Head, Number: number, Far: number }
	local bare: { Bare } = {}
	local surveyed: Ahead.Spot = { Latitude = 1e9, Longitude = 1e9, Over = 1e9, Low = 1e9, Later = 0 }

	-- Metres from the eye to the nearest far cell with a reef, a kelp wood or a meadow, on the ground. Finds the bare heads too, and
	-- takes the corals from those that are far off.
	local function survey()
		surveyed = way.Spots[1]
		local before = { Reef = near.Reef <= REEF, Kelp = near.Kelp <= KELP, Grass = near.Grass <= GRASS }
		near.Reef, near.Kelp, near.Grass = math.huge, math.huge, math.huge
		table.clear(bare)
		for _, held in far.Held do
			local floor, heads = held.Floor, held.Heads
			if floor == nil then
				continue
			end
			local close = false
			local cell = held.Cell
			for _, spot in way.Spots do
				local east, north = way.From(spot, cell.Latitude, cell.Longitude)
				local off = math.sqrt(north * north + east * east)
				if off > 400 or spot.Over > FAR * 0.5 then
					continue
				end
				close = close or off < REEF + 150 and spot.Over < REEF
				-- To the side of the cell, not to its middle.
				off = math.max(off - floor.HalfNorth * 1.42, 0)
				if floor.Warm > 17 and floor.Shallowest < 42 and floor.Deepest > 1 then
					near.Reef = math.min(near.Reef, off)
				end
				if floor.Warm < 18 and floor.Shallowest < 34 and floor.Deepest > 4 then
					near.Kelp = math.min(near.Kelp, off)
				end
				if floor.Warm > 8 and floor.Shallowest < 15 and floor.Deepest > 0.7 then
					near.Grass = math.min(near.Grass, off)
				end
			end
			if heads == nil or #heads == 0 or not close and not held.Crowned then
				continue
			end
			held.Crowned = close
			for number, head in heads do
				local least, away = math.huge, math.huge
				if close then
					for _, spot in way.Spots do
						if spot.Over < REEF then
							local east, north = way.From(spot, cell.Latitude, cell.Longitude)
							local x, z, high = east + head.East, north + head.North, math.max(spot.Over, 0)
							local off = math.sqrt(x * x + z * z + high * high)
							least, away = math.min(least, off), math.min(away, off + spot.Later * HURRY)
						end
					end
				end
				if head.Slot == nil then
					if least < REEF + 8 then
						table.insert(bare, { Held = held, Head = head, Number = number, Far = away :: number })
					end
				elseif least > REEF + 16 then
					(garden.Bed :: Beds.Bed):Take(head.Slot)
					head.Slot = nil
				end
			end
		end
		table.sort(bare, function(a: Bare, b: Bare)
			return a.Far > b.Far
		end)
		for _, one in layers do
			if one.Wants ~= nil and before[one.Wants] ~= (near[one.Wants] <= one.Reach) then
				one.Again = true
			end
		end
	end

	-- Looks round where the eye has moved. False if there is nothing below for any layer.
	local stale = true
	local function refresh(): boolean
		local spot, some = way.Spots[1], false
		-- Whoever is fast does not have to look in each frame.
		local slack = way.Speed * 0.08
		for _, one in layers do
			local reaches = next(one.Held) ~= nil
			for _, next_ in way.Spots do
				reaches = reaches or reachOf(one, next_) > 0
			end
			if not reaches then
				table.clear(one.Missing)
				continue
			end
			some = true
			local east, north = way.From(spot, one.Latitude, one.Longitude)
			local step = one.Grid.Metres * 0.25
			local moved = math.max(math.abs(east), math.abs(north), math.abs(spot.Over - one.High) * 0.5)
			if one.Again or not (moved < math.max(step, slack)) or time() > one.Doubt then
				look(one)
			end
		end
		if some then
			local east, north = way.From(spot, surveyed.Latitude, surveyed.Longitude)
			if stale or not (math.max(math.abs(east), math.abs(north), math.abs(spot.Over - surveyed.Over)) < math.max(2, slack)) then
				stale = false
				survey()
				rest(2)
			end
		end
		return some
	end

	local function work()
		-- The map of climates comes some time after the ball.
		local mapped = false
		while alive do
			mapped = mapped or planet:GetClimateAt(eye) ~= nil
			local some = mapped and refresh()
			-- The nearest of all that is missing.
			local one: Layer? = nil
			local away = math.huge
			if some then
				for _, layer_ in layers do
					local want = layer_.Missing[#layer_.Missing]
					if want ~= nil and want.Far < away then
						one, away = layer_, want.Far
					end
				end
			end
			local head = if some then bare[#bare] else nil
			if head ~= nil and head.Far < away then
				one, away = garden, head.Far
			else
				head = nil
			end
			if one ~= nil then
				-- Whoever is fast is there before calm work is done.
				local late = 1 - away / needOf(one)
				haste = haste and late > 0
				local pressing = math.max(late * 5, if one ~= far or way.Lands then (way.Speed - 5) / 10 else 0)
				allowed = if haste then HASTY else CALM + (QUICK - CALM) * math.clamp(pressing, 0, 1)
				if one.Bed == nil then
					make(one)
				elseif head ~= nil then
					table.remove(bare)
					if head.Head.Slot == nil and head.Held.Heads ~= nil then
						crown(head.Held, head.Head, head.Number)
					end
				else
					lay(one, table.remove(one.Missing) :: Want)
					stale = stale or one == far
				end
				rest(1)
				continue
			end
			haste = haste and not mapped
			allowed = EARLY
			for _, layer_ in layers do
				if layer_.Bed == nil then
					one = layer_
					break
				end
			end
			if one ~= nil then
				make(one)
			else
				-- High over the planet there is nothing to do.
				spent = 0
				task.wait(if not some then 0.1 elseif way.Speed > 5 then 0 else 0.05)
			end
		end
	end

	-- --- each frame ----------------------------------------------------------------------

	-- `toldAbove` is 1 where the kelp was told that the eye is over the water.
	local turn, toldAbove = 0, 0
	return {
		Step = function(jumped: boolean)
			local now = camera.CFrame.Position
			eye, over = now, way.Spots[1].Over
			haste = haste or jumped
			if worker == nil then
				worker = task.spawn(function()
					worker = coroutine.running()
					work()
				end)
			end
			-- Every look has to know where the eye is, since things grow out of the ground by that. The layers take turns, unless
			-- the eye is fast or has jumped, as it does when the world's zero moves.
			local above = math.round(math.clamp(over, 0, 1) * 20) / 20
			if above ~= toldAbove then
				toldAbove = above
				dress.Kelp:SetMaterialParameter("above", above)
			end
			turn = turn % #layers + 1
			for index, one in layers do
				local off = (now - one.Told).Magnitude
				if (index == turn and off > one.Reach * 0.003 or not (off < one.Reach * 0.01)) and one.Bed ~= nil and #one.Bed.Homes > 0 then
					one.Told = now
					for _, material in one.Looks do
						material:SetMaterialParameter("eye", Rect.new(now.X, now.Y, now.Z, one.Reach * EDGE))
					end
				end
			end
		end,
		Count = function()
			local cells, points = 0, 0
			for _, one in layers do
				cells += one.Count
				for _, home in if one.Bed ~= nil then one.Bed.Homes else {} do
					points += home.Used * one.Room
				end
			end
			return cells, points, haste
		end,
		Ready = function()
			for _, one in layers do
				if one.Bed == nil then
					return false
				end
			end
			return true
		end,
		Destroy = function()
			alive = false
			Mesh.Breathe = nil
		end,
	}
end

return Rooted
