--!strict
-- The town of the storm demos: houses, a church, a filling station, a farm, power lines and cars.
-- Everything is built from parts that hold each other up, in `BreakGroup`s, so the wind takes it to
-- pieces. `Town.Build` makes a fresh one and throws the old one away, wreck and all.
--
-- A character here is 5 metres tall, so a storey is 8 and a door 6.4.
local PhysicsService = game:GetService("PhysicsService")
local Skin = require(script.Parent.Skin)

local Town = {}

-- Collision groups: what stands, what flies, and the floor that only what flies meets.
Town.STANDING = "StormStanding"
Town.FLYING = "StormFlying"
Town.FLOOR = "StormFloor"

-- What the wind has to know of a piece.
export type Piece = {
	Part: BasePart,
	-- The wind in metres a second that tears it off.
	Holds: number,
	-- What it is, by the names in HOLDS.
	Kind: string,
}

-- One structure: its pieces, its middle, and how far they reach from there.
export type Structure = { Group: BreakGroup, Middle: Vector3, Reach: number, Pieces: { Piece }, Weakest: number }

-- A thing that is whole until the wind throws it: a car, a bale, a bin. `All` is its body and what hangs
-- on it.
export type Loose = { Body: BasePart, All: { BasePart }, Holds: number }

export type Built = {
	Model: Model,
	Structures: { Structure },
	Loose: { Loose },
	-- What turns or flaps in the wind.
	Rotor: BasePart?,
	RotorAt: CFrame,
	Flags: { ClothGroup },
	Lamps: { Light },
}

-- Metres a second that tear a piece off, by what it is. A storm of 50 takes roofs and leaves walls.
local HOLDS: { [string]: number } = {
	Shingle = 44,
	Tin = 38,
	Glass = 40,
	Trim = 46,
	Fence = 36,
	Awning = 36,
	Sign = 40,
	Wire = 48,
	Pole = 62,
	Gable = 56,
	Wall = 64,
	Inside = 58,
	Brick = 78,
	Tank = 72,
	Steel = 70,
}

local WHITE = Color3.fromRGB(206, 204, 196)
local SHADE = Color3.fromRGB(62, 58, 56)
local STEEL = Color3.fromRGB(120, 126, 130)
local TIMBER = Color3.fromRGB(148, 108, 66)
local CONCRETE = Color3.fromRGB(122, 120, 114)

-- Adds pieces to one structure. `at` is its middle on the ground, with its front towards -Z.
type Builder = {
	At: CFrame,
	Group: BreakGroup,
	Base: Part,
	Add: (
		name: string,
		kind: Skin.Kind,
		size: Vector3,
		frame: CFrame,
		colour: Color3,
		holds: string,
		on: { BasePart }?,
		shape: Enum.PartType?
	) -> Part,
}

local built: Built

local function dress(part: BasePart, kind: Skin.Kind, colour: Color3)
	part.Color = colour
	part.MaterialInstance = Skin.Of(kind)
end

-- Solid ground works of the town, which no wind moves.
local function fixed(name: string, kind: Skin.Kind, size: Vector3, frame: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = frame
	part.CollisionGroup = Town.STANDING
	dress(part, kind, colour)
	part.Parent = built.Model
	return part
end

-- Starts a structure on a slab of `size`, whose top is `size.Y` over the ground.
local function structure(name: string, at: CFrame, size: Vector3, colour: Color3?): Builder
	local base = fixed(`{name} base`, "Concrete", size + Vector3.new(0, 1, 0), at * CFrame.new(0, size.Y / 2 - 0.5, 0), colour or CONCRETE)
	local group = Instance.new("BreakGroup")
	group.Name = name
	group.AutoBreak = false
	-- Wreck stays where it falls, until the town is built again.
	group.DebrisLifetime = 0
	group.MaximumDebris = 1024
	group.Parent = built.Model
	local count = 0
	local made: Structure = { Group = group, Middle = at.Position, Reach = 1, Pieces = {}, Weakest = math.huge }
	table.insert(built.Structures, made)
	return {
		At = at,
		Group = group,
		Base = base,
		Add = function(part_, kind, size_, frame, colour_, holds, on, shape)
			local part = Instance.new("Part")
			part.Name = part_
			part.Anchored = true
			if shape ~= nil then
				part.Shape = shape
			end
			part.Size = size_
			part.CFrame = at * frame
			part.CustomPhysicalProperties = true
			-- Light enough for the storm to throw and not so light that the solver lets it buzz.
			part.Density = 0.18
			part.Friction = 0.7
			part.Elasticity = 0.1
			part.CollisionGroup = Town.STANDING
			dress(part, kind, colour_)
			part.Parent = group
			for _, support in on or { base } do
				local weld = Instance.new("WeldConstraint")
				weld.Part0 = part
				weld.Part1 = support
				weld.Parent = group
			end
			-- No two pieces go in the same gust.
			count += 1
			local spread = 1 + 0.16 * math.noise(count * 0.71, at.Position.X * 0.13, at.Position.Z * 0.17)
			local limit = HOLDS[holds] * spread
			table.insert(made.Pieces, { Part = part, Holds = limit, Kind = holds })
			made.Weakest = math.min(made.Weakest, limit)
			made.Reach = math.max(made.Reach, (part.Position - made.Middle).Magnitude + size_.Magnitude / 2)
			return part
		end,
	}
end

type House = {
	Name: string,
	Wide: number,
	Deep: number,
	Storeys: number,
	Wall: Color3,
	WallKind: Skin.Kind,
	Roof: Color3,
	Trim: Color3,
	Door: Color3,
	Pitch: number?,
	Porch: boolean?,
	Garage: boolean?,
	Steeple: boolean?,
}

local STOREY = 8.4
local THICK = 0.5

-- A window on a wall panel: a frame, the pane and its bars.
local function window(b: Builder, wall: Part, face: CFrame, wide: number, high: number, trim: Color3)
	local frame = b.Add("Frame", "Paint", Vector3.new(wide + 0.7, high + 0.7, 0.3), face, trim, "Trim", { wall })
	b.Add("Pane", "Glass", Vector3.new(wide, high, 0.12), face * CFrame.new(0, 0, -0.14), WHITE, "Glass", { frame })
	b.Add("Bar", "Paint", Vector3.new(0.16, high, 0.1), face * CFrame.new(0, 0, -0.2), trim, "Trim", { frame })
	b.Add("Bar", "Paint", Vector3.new(wide, 0.16, 0.1), face * CFrame.new(0, 0, -0.2), trim, "Trim", { frame })
	b.Add("Sill", "Paint", Vector3.new(wide + 1.2, 0.25, 0.6), face * CFrame.new(0, -high / 2 - 0.4, -0.2), trim, "Trim", { wall })
end

-- A gable house, 8.4 a storey. The front, with the door, looks to -Z.
local function house(at: CFrame, look: House): Builder
	local FLOOR = 0.9
	local b = structure(look.Name, at, Vector3.new(look.Wide + 0.6, FLOOR, look.Deep + 0.6))
	local halfWide, halfDeep = look.Wide / 2, look.Deep / 2
	local height = look.Storeys * STOREY
	-- The four walls: where each starts, which way it runs and which way it looks out.
	local sides = {
		{ Name = "Front", Length = look.Wide, Frame = CFrame.new(0, FLOOR, -halfDeep + THICK / 2) },
		{ Name = "Back", Length = look.Wide, Frame = CFrame.new(0, FLOOR, halfDeep - THICK / 2) * CFrame.Angles(0, math.pi, 0) },
		{ Name = "West", Length = look.Deep - 2 * THICK, Frame = CFrame.new(-halfWide + THICK / 2, FLOOR, 0) * CFrame.Angles(0, math.pi / 2, 0) },
		{ Name = "East", Length = look.Deep - 2 * THICK, Frame = CFrame.new(halfWide - THICK / 2, FLOOR, 0) * CFrame.Angles(0, -math.pi / 2, 0) },
	}
	-- The top panel of each wall at each place along it, which the roof lies on.
	local tops: { [string]: { Part } } = {}
	for _, side in sides do
		local count = math.max(2, math.floor(side.Length / 7 + 0.5))
		local wide = side.Length / count
		tops[side.Name] = {}
		local beside: { [number]: Part } = {}
		for column = 1, count do
			local below: Part? = nil
			for storey = 1, look.Storeys do
				local x = (column - 0.5) * wide - side.Length / 2
				local frame = side.Frame * CFrame.new(x, (storey - 0.5) * STOREY, 0)
				-- Panels hold on to their neighbours too, so a house that is lifted stays a house.
				local on: { BasePart } = { below or b.Base }
				if beside[storey] ~= nil then
					table.insert(on, beside[storey])
				end
				local wall = b.Add(
					"Wall", look.WallKind, Vector3.new(wide, STOREY, THICK), frame, look.Wall,
					if look.WallKind == "Brick" then "Brick" else "Wall", on
				)
				below, beside[storey] = wall, wall
				local isDoor = side.Name == "Front" and storey == 1 and column == math.ceil(count / 2)
				local isGarage = look.Garage and side.Name == "Front" and storey == 1 and column == count
				local outside = frame * CFrame.new(0, 0, -THICK / 2)
				if isDoor then
					local jamb = b.Add("Jamb", "Paint", Vector3.new(4.2, 7, 0.3), outside * CFrame.new(0, -STOREY / 2 + 3.5, 0), look.Trim, "Trim", { wall })
					b.Add("Door", "Paint", Vector3.new(3.4, 6.5, 0.3), outside * CFrame.new(0, -STOREY / 2 + 3.25, -0.12), look.Door, "Trim", { jamb })
					b.Add("Fanlight", "Glass", Vector3.new(2.2, 1.6, 0.12), outside * CFrame.new(0, -STOREY / 2 + 5, -0.3), WHITE, "Glass", { jamb })
				elseif isGarage then
					b.Add("Garage door", "Siding", Vector3.new(wide - 1, 6.8, 0.3), outside * CFrame.new(0, -STOREY / 2 + 3.4, -0.05), WHITE, "Trim", { wall })
				elseif column % 2 == (if side.Name == "Front" then math.ceil(count / 2) + 1 else 1) % 2 or look.Storeys > 1 then
					window(b, wall, outside * CFrame.new(0, 0.4, 0), math.min(3.4, wide - 2), 4.2, look.Trim)
				end
			end
			table.insert(tops[side.Name], below :: Part)
		end
	end
	for _, corner in { Vector3.new(-1, 0, -1), Vector3.new(1, 0, -1), Vector3.new(-1, 0, 1), Vector3.new(1, 0, 1) } do
		local wall = tops[if corner.Z < 0 then "Front" else "Back"]
		b.Add(
			"Corner", "Paint", Vector3.new(0.7, height, 0.7),
			CFrame.new(corner.X * (halfWide - 0.1), FLOOR + height / 2, corner.Z * (halfDeep - 0.1)), look.Trim, "Trim",
			{ wall[if corner.X * corner.Z > 0 then 1 else #wall] }
		)
	end

	-- The roof: two slopes, each in two rows, on walls and gables.
	local pitch = math.rad(look.Pitch or 34)
	local rise = halfDeep * math.tan(pitch)
	local eave = FLOOR + height
	local gables: { Part } = {}
	for end_ = -1, 1, 2 do
		for half = -1, 1, 2 do
			local wall = tops[if end_ < 0 then "West" else "East"]
			-- A wedge is highest at its -Z end, so the one before the ridge is turned round.
			local turn = if half < 0 then CFrame.Angles(0, math.pi, 0) else CFrame.identity
			table.insert(gables, b.Add(
				"Gable", look.WallKind, Vector3.new(THICK, rise, halfDeep),
				CFrame.new(end_ * (halfWide - THICK / 2), eave + rise / 2, half * halfDeep / 2) * turn, look.Wall, "Gable",
				{ wall[if half * end_ > 0 then 1 else #wall] }, Enum.PartType.Wedge
			))
		end
	end
	for beam = -1, 1 do
		b.Add("Rafter", "Timber", Vector3.new(0.4, 0.6, look.Deep - 1), CFrame.new(beam * look.Wide / 4, eave - 0.3, 0), TIMBER, "Gable", {
			tops.Front[math.clamp(math.floor((0.5 + beam / 4) * #tops.Front) + 1, 1, #tops.Front)],
		})
	end
	local over = 1.7
	local slope = (halfDeep + over) / math.cos(pitch)
	local columns = math.max(3, math.floor(look.Wide / 7.5 + 0.5))
	local along = (look.Wide + 2 * over) / columns
	for half = -1, 1, 2 do
		local wall = tops[if half < 0 then "Front" else "Back"]
		for column = 1, columns do
			local x = (column - 0.5) * along - halfWide - over
			local share = math.clamp((x / look.Wide + 0.5) * (if half < 0 then 1 else -1) + (if half < 0 then 0 else 1), 0, 0.999)
			local rows: { Part } = {}
			for row = 1, 2 do
				-- From the ridge down: the middle of this row.
				local down = (2.5 - row) / 2 * slope
				local frame = CFrame.new(x, eave + rise + 0.25, 0)
					* CFrame.Angles(0, if half < 0 then math.pi else 0, 0)
					* CFrame.Angles(pitch, 0, 0)
					* CFrame.new(0, 0, down)
				local on: { BasePart } = if row == 1 then { wall[math.floor(share * #wall) + 1] } else { rows[1], gables[if x < 0 then 1 else 3] }
				rows[row] = b.Add("Roof", "Shingle", Vector3.new(along, 0.4, slope / 2), frame, look.Roof, "Shingle", on)
			end
			if half > 0 then
				b.Add("Ridge", "Shingle", Vector3.new(along, 0.3, 1.1), CFrame.new(x, eave + rise + 0.42, 0), look.Roof, "Shingle", { rows[2] })
			end
		end
		b.Add("Gutter", "Paint", Vector3.new(look.Wide + 2 * over, 0.6, 0.35), CFrame.new(0, eave - over * math.tan(pitch) + 0.1, half * (halfDeep + over + 0.1)), look.Trim, "Trim", { wall[1], wall[#wall] })
	end

	-- What is inside shows once the roof is gone.
	b.Add("Floor", "Plank", Vector3.new(look.Wide - 1.1, 0.12, look.Deep - 1.1), CFrame.new(0, FLOOR + 0.06, 0), TIMBER, "Brick")
	b.Add("Inner wall", "Paint", Vector3.new(THICK, STOREY, look.Deep - 1.2), CFrame.new(look.Wide * 0.12, FLOOR + STOREY / 2, 0), Color3.fromRGB(196, 186, 168), "Inside")
	if look.Storeys > 1 then
		b.Add("Upper floor", "Plank", Vector3.new(look.Wide - 1.2, 0.4, look.Deep - 1.2), CFrame.new(0, FLOOR + STOREY, 0), TIMBER, "Wall", { tops.Front[1], tops.Back[1] })
	end
	b.Add("Sofa", "Paint", Vector3.new(6, 2, 2.6), CFrame.new(-look.Wide * 0.22, FLOOR + 1.1, halfDeep - 3), Color3.fromRGB(90, 40, 38), "Inside")
	b.Add("Sofa back", "Paint", Vector3.new(6, 2, 0.8), CFrame.new(-look.Wide * 0.22, FLOOR + 3, halfDeep - 1.6), Color3.fromRGB(90, 40, 38), "Inside")
	b.Add("Table", "Timber", Vector3.new(4.4, 0.3, 3), CFrame.new(look.Wide * 0.3, FLOOR + 2.6, -halfDeep * 0.3), TIMBER, "Inside")
	b.Add("Bed", "Paint", Vector3.new(4.6, 1.8, 6.4), CFrame.new(look.Wide * 0.3, FLOOR + 1, halfDeep - 4.4), Color3.fromRGB(170, 176, 190), "Inside")
	if not look.Steeple then
		local stack = b.Add("Chimney", "Brick", Vector3.new(2.6, eave + rise * 0.8, 2.6), CFrame.new(halfWide + 1, (eave + rise * 0.8) / 2, halfDeep * 0.3), Color3.fromRGB(116, 62, 50), "Brick")
		b.Add("Chimney top", "Brick", Vector3.new(3, 5, 3), CFrame.new(halfWide + 1, eave + rise * 0.8 + 2.5, halfDeep * 0.3), Color3.fromRGB(108, 56, 46), "Wall", { stack })
	end
	if look.Porch then
		local deck = b.Add("Deck", "Plank", Vector3.new(look.Wide * 0.72, 0.7, 6), CFrame.new(0, 0.35, -halfDeep - 3.2), Color3.fromRGB(126, 112, 96), "Brick")
		local posts: { BasePart } = {}
		for index = 0, 3 do
			table.insert(posts, b.Add("Post", "Paint", Vector3.new(0.5, 7, 0.5), CFrame.new((index / 3 - 0.5) * look.Wide * 0.68, 4.2, -halfDeep - 5.8), look.Trim, "Awning", { deck }))
		end
		b.Add("Porch roof", "Shingle", Vector3.new(look.Wide * 0.76, 0.35, 7.4), CFrame.new(0, 8.3, -halfDeep - 3.3) * CFrame.Angles(math.rad(-10), 0, 0), look.Roof, "Awning", posts)
		b.Add("Step", "Concrete", Vector3.new(5, 0.35, 1.6), CFrame.new(0, 0.17, -halfDeep - 7), CONCRETE, "Brick")
	end
	if look.Steeple then
		local z = -halfDeep - 3.6
		local tower: BasePart = b.Base
		for storey = 1, 3 do
			tower = b.Add("Tower", look.WallKind, Vector3.new(8, 9.5, 8), CFrame.new(0, (storey - 0.5) * 9.5, z), look.Wall, "Wall", { tower })
			if storey > 1 then
				window(b, tower :: Part, CFrame.new(0, (storey - 0.5) * 9.5, z - 4), 2.4, 4.6, look.Trim)
			else
				b.Add("Door", "Paint", Vector3.new(4.4, 7, 0.3), CFrame.new(0, 3.6, z - 4.05), look.Door, "Trim", { tower })
			end
		end
		local size, lift = 9, 28.5
		for step = 1, 5 do
			tower = b.Add("Spire", "Shingle", Vector3.new(size, 4, size), CFrame.new(0, lift + 2, z), look.Roof, "Gable", { tower })
			size -= 1.8
			lift += 4
		end
	end
	return b
end

-- A barn with upright boards and a tin roof that bends twice.
local function barn(at: CFrame)
	local WIDE, DEEP, HIGH = 40, 34, 13
	local b = structure("Barn", at, Vector3.new(WIDE + 1, 0.6, DEEP + 1))
	local red = Color3.fromRGB(104, 30, 24)
	local walls: { [string]: { Part } } = { Front = {}, Back = {}, West = {}, East = {} }
	for column = 1, 5 do
		local x = (column - 3) * WIDE / 5
		if column ~= 3 then
			table.insert(walls.Front, b.Add("Wall", "Plank", Vector3.new(WIDE / 5, HIGH, 0.5), CFrame.new(x, 0.6 + HIGH / 2, -DEEP / 2), red, "Wall"))
		end
		table.insert(walls.Back, b.Add("Wall", "Plank", Vector3.new(WIDE / 5, HIGH, 0.5), CFrame.new(x, 0.6 + HIGH / 2, DEEP / 2), red, "Wall"))
	end
	local over = b.Add("Lintel", "Plank", Vector3.new(WIDE / 5, 2.6, 0.5), CFrame.new(0, 0.6 + HIGH - 1.3, -DEEP / 2), red, "Wall", { walls.Front[2], walls.Front[3] })
	b.Add("Hay door", "Paint", Vector3.new(4, 4, 0.3), CFrame.new(0, 0.6 + HIGH + 4, -DEEP / 2 - 0.3), WHITE, "Trim", { over })
	for side = -1, 1, 2 do
		-- Each leaf stands open against the wall beside the way in.
		b.Add("Barn door", "Plank", Vector3.new(6.6, 9.8, 0.35), CFrame.new(side * 7.6, 5.5, -DEEP / 2 - 0.5), Color3.fromRGB(168, 160, 146), "Trim", { walls.Front[if side < 0 then 2 else 3] })
		for row = 1, 4 do
			table.insert(walls[if side < 0 then "West" else "East"], b.Add("Wall", "Plank", Vector3.new(0.5, HIGH, DEEP / 4), CFrame.new(side * WIDE / 2, 0.6 + HIGH / 2, (row - 2.5) * DEEP / 4), red, "Wall"))
		end
	end
	-- The roof runs front to back, so its gables look at the road.
	local eave = 0.6 + HIGH
	local lower, upper = math.rad(58), math.rad(24)
	local first, second = 10.5, WIDE / 2 - 10.5 * math.cos(lower)
	local knee = eave + first * math.sin(lower)
	local top = knee + second * math.tan(upper)
	for side = -1, 1, 2 do
		for row = 1, 4 do
			local z = (row - 2.5) * (DEEP + 3) / 4
			local on = walls[if side < 0 then "West" else "East"][row]
			local turn = CFrame.Angles(0, if side < 0 then math.pi else 0, 0)
			local low = b.Add("Roof", "Tin", Vector3.new(first + 1.4, 0.3, (DEEP + 3) / 4),
				CFrame.new(side * (WIDE / 2 - first * math.cos(lower) / 2 + 0.4), eave + first * math.sin(lower) / 2 - 0.4, z) * turn * CFrame.Angles(0, 0, -lower), STEEL, "Tin", { on })
			b.Add("Roof", "Tin", Vector3.new(second / math.cos(upper) + 0.6, 0.3, (DEEP + 3) / 4),
				CFrame.new(side * second / 2, (knee + top) / 2 + 0.1, z) * turn * CFrame.Angles(0, 0, -upper), STEEL, "Tin", { low })
		end
		for end_ = -1, 1, 2 do
			local wall = walls[if end_ < 0 then "Front" else "Back"]
			local z = end_ * DEEP / 2
			b.Add("Gable", "Plank", Vector3.new(WIDE - 2 * first * math.cos(lower), knee - eave, 0.5) * Vector3.new(0.5, 1, 1),
				CFrame.new(side * second / 2, (eave + knee) / 2, z), red, "Gable", { wall[if side < 0 then 1 else #wall] })
			b.Add("Gable", "Plank", Vector3.new(0.5, knee - eave, first * math.cos(lower)),
				CFrame.new(side * (second + first * math.cos(lower) / 2), (eave + knee) / 2, z) * CFrame.Angles(0, if side < 0 then -math.pi / 2 else math.pi / 2, 0), red, "Gable",
				{ wall[if side < 0 then 1 else #wall] }, Enum.PartType.Wedge)
			b.Add("Gable", "Plank", Vector3.new(0.5, top - knee, second),
				CFrame.new(side * second / 2, (knee + top) / 2, z) * CFrame.Angles(0, if side < 0 then -math.pi / 2 else math.pi / 2, 0), red, "Gable",
				{ wall[if side < 0 then 1 else #wall] }, Enum.PartType.Wedge)
		end
	end
	for index = 0, 5 do
		b.Add("Hay", "Plank", Vector3.new(5, 3, 3), CFrame.new(-13 + (index % 3) * 5.2, 2.1 + math.floor(index / 3) * 3, DEEP / 2 - 5), Color3.fromRGB(176, 140, 62), "Inside")
	end
end

local function silo(at: CFrame, radius: number, high: number)
	local b = structure("Silo", at, Vector3.new(radius * 2 + 1, 0.6, radius * 2 + 1))
	local below: BasePart = b.Base
	local rings = 5
	for ring = 1, rings do
		below = b.Add("Ring", "Tin", Vector3.new(radius * 2, high / rings, radius * 2), CFrame.new(0, 0.6 + (ring - 0.5) * high / rings, 0), STEEL, "Tank", { below }, Enum.PartType.Cylinder)
	end
	b.Add("Dome", "Tin", Vector3.new(radius * 2, radius * 2, radius * 2), CFrame.new(0, 0.6 + high, 0), STEEL, "Tin", { below }, Enum.PartType.Ball)
end

local function waterTower(at: CFrame)
	local b = structure("Water tower", at, Vector3.new(20, 0.5, 20))
	local legs: { BasePart } = {}
	for corner = 0, 3 do
		local x, z = if corner % 2 == 0 then -1 else 1, if corner < 2 then -1 else 1
		local foot, head = Vector3.new(x * 8.4, 0.5, z * 8.4), Vector3.new(x * 5.4, 37, z * 5.4)
		local middle = (foot + head) / 2
		table.insert(legs, b.Add("Leg", "Paint", Vector3.new(0.9, 0.9, (head - foot).Magnitude), CFrame.lookAt(middle, head), Color3.fromRGB(150, 158, 160), "Tank"))
	end
	for level = 1, 3 do
		local reach = 8.4 - level * 0.75
		for side = 0, 3 do
			b.Add("Brace", "Paint", Vector3.new(reach * 2, 0.35, 0.35), CFrame.Angles(0, side * math.pi / 2, 0) * CFrame.new(0, level * 9.4, reach), Color3.fromRGB(150, 158, 160), "Steel", { legs[1 + side % 4], legs[1 + (side + 1) % 4] })
		end
	end
	local pale = Color3.fromRGB(176, 186, 186)
	local deck = b.Add("Walkway", "Tin", Vector3.new(21, 0.5, 21), CFrame.new(0, 37, 0), STEEL, "Tank", legs, Enum.PartType.Cylinder)
	local tank = b.Add("Tank", "Paint", Vector3.new(17, 14, 17), CFrame.new(0, 44, 0), pale, "Tank", { deck }, Enum.PartType.Cylinder)
	b.Add("Band", "Paint", Vector3.new(17.15, 3.4, 17.15), CFrame.new(0, 45, 0), Color3.fromRGB(38, 74, 96), "Tank", { tank }, Enum.PartType.Cylinder)
	local size, lift = 17.6, 51
	for _ = 1, 4 do
		tank = b.Add("Cap", "Paint", Vector3.new(size, 1.5, size), CFrame.new(0, lift + 0.75, 0), Color3.fromRGB(120, 48, 40), "Tank", { tank }, Enum.PartType.Cylinder)
		size -= 4.6
		lift += 1.5
	end
end

-- A wind pump: its wheel turns as fast as the wind blows.
local function windPump(at: CFrame)
	local b = structure("Wind pump", at, Vector3.new(8, 0.4, 8))
	local legs: { BasePart } = {}
	for corner = 0, 3 do
		local x, z = if corner % 2 == 0 then -1 else 1, if corner < 2 then -1 else 1
		local foot, head = Vector3.new(x * 3.4, 0.4, z * 3.4), Vector3.new(x * 0.5, 32, z * 0.5)
		table.insert(legs, b.Add("Leg", "Paint", Vector3.new(0.35, 0.35, (head - foot).Magnitude), CFrame.lookAt((foot + head) / 2, head), STEEL, "Pole"))
	end
	for level = 1, 4 do
		local reach = 3.4 - level * 0.58
		for side = 0, 3 do
			b.Add("Brace", "Paint", Vector3.new(reach * 2, 0.2, 0.2), CFrame.Angles(0, side * math.pi / 2, 0) * CFrame.new(0, level * 6.4, reach), STEEL, "Pole", { legs[1] })
		end
	end
	local head = b.Add("Head", "Paint", Vector3.new(1.4, 1.4, 3), CFrame.new(0, 32.6, 0), Color3.fromRGB(130, 40, 34), "Pole", legs)
	b.Add("Tail", "Tin", Vector3.new(0.15, 3.4, 5), CFrame.new(0, 32.8, 5), STEEL, "Pole", { head })
	local hub = b.Add("Hub", "Paint", Vector3.new(1.2, 0.8, 1.2), CFrame.new(0, 32.6, -2) * CFrame.Angles(math.pi / 2, 0, 0), STEEL, "Pole", { head }, Enum.PartType.Cylinder)
	built.RotorAt = hub.CFrame
	-- The blades hang on the hub by plain welds, so turning the hub turns them all.
	for blade = 1, 14 do
		local leaf = Instance.new("Part")
		leaf.Name = "Blade"
		leaf.Size = Vector3.new(0.1, 1.25, 4.4)
		leaf.CFrame = hub.CFrame * CFrame.Angles(0, blade / 14 * 2 * math.pi, 0) * CFrame.new(0, 0, 3.2) * CFrame.Angles(0, 0, math.rad(62))
		leaf.CanCollide = false
		leaf.Anchored = true
		dress(leaf, "Tin", STEEL)
		leaf.Parent = hub
	end
	built.Rotor = hub
end

-- Poles along the north side of the road, with three wires that hang between them.
local function powerLine(from: number, to: number, z: number)
	local GAP, HIGH = 62, 31
	local b = structure("Power line", CFrame.new(0, 0, z), Vector3.new(0.5, 0.05, 0.5))
	local last: BasePart? = nil
	local lastX = 0
	for x = from, to, GAP do
		local foot = b.Add("Pole", "Timber", Vector3.new(1.1, HIGH * 0.5, 1.1), CFrame.new(x, HIGH * 0.25, 0), Color3.fromRGB(84, 62, 44), "Pole", nil, Enum.PartType.Cylinder)
		local pole = b.Add("Pole", "Timber", Vector3.new(0.95, HIGH * 0.5, 0.95), CFrame.new(x, HIGH * 0.75, 0), Color3.fromRGB(84, 62, 44), "Pole", { foot }, Enum.PartType.Cylinder)
		local arm = b.Add("Arm", "Timber", Vector3.new(0.45, 0.5, 8), CFrame.new(x, HIGH - 1.6, 0), Color3.fromRGB(84, 62, 44), "Pole", { pole })
		for wire = -1, 1 do
			b.Add("Insulator", "Paint", Vector3.new(0.35, 0.8, 0.35), CFrame.new(x, HIGH - 1, wire * 3.5), Color3.fromRGB(70, 90, 84), "Pole", { arm })
			if last ~= nil then
				local SEGMENTS, SAG = 6, 3.4
				local function hang(share: number): Vector3
					return Vector3.new(lastX + (x - lastX) * share, HIGH - 0.6 - SAG * 4 * share * (1 - share), wire * 3.5)
				end
				for segment = 1, SEGMENTS do
					local a, c = hang((segment - 1) / SEGMENTS), hang(segment / SEGMENTS)
					local strand = b.Add("Wire", "Paint", Vector3.new(0.12, 0.12, (c - a).Magnitude + 0.05), CFrame.lookAt((a + c) / 2, c), Color3.fromRGB(20, 20, 20), "Wire", { if segment <= SEGMENTS / 2 then last else arm })
					strand.CanCollide = false
				end
			end
		end
		last, lastX = arm, x
	end
end

local function fence(from: Vector3, to: Vector3)
	local way = to - from
	local count = math.max(1, math.floor(way.Magnitude / 8 + 0.5))
	local b = structure("Fence", CFrame.lookAt(from, to), Vector3.new(0.4, 0.02, 0.4))
	local step = way.Magnitude / count
	local grey = Color3.fromRGB(150, 138, 122)
	for index = 0, count do
		local post = b.Add("Post", "Timber", Vector3.new(0.5, 4.4, 0.5), CFrame.new(0, 2.1, -index * step), grey, "Fence")
		if index < count then
			for rail = 1, 3 do
				b.Add("Rail", "Timber", Vector3.new(0.16, 0.5, step), CFrame.new(0.2, rail * 1.25 + 0.1, -(index + 0.5) * step), grey, "Fence", { post })
			end
		end
	end
end

-- A flat canopy over pumps, a shop and a sign on a tall pole.
local function station(at: CFrame)
	local b = structure("Filling station", at, Vector3.new(58, 0.25, 40), Color3.fromRGB(116, 116, 112))
	local red, cream = Color3.fromRGB(150, 34, 30), Color3.fromRGB(198, 190, 170)
	local posts: { BasePart } = {}
	for index = 0, 3 do
		table.insert(posts, b.Add("Post", "Paint", Vector3.new(0.9, 12, 0.9), CFrame.new(if index % 2 == 0 then -14 else 14, 6.2, if index < 2 then -14 else -3), WHITE, "Steel"))
	end
	for bay = 0, 3 do
		local slab = b.Add("Canopy", "Tin", Vector3.new(10, 1, 20), CFrame.new(-15 + bay * 10, 12.7, -8.5), cream, "Awning", { posts[if bay < 2 then 1 else 2], posts[if bay < 2 then 3 else 4] })
		b.Add("Fascia", "Paint", Vector3.new(10, 2, 0.4), CFrame.new(-15 + bay * 10, 12.7, -18.6), red, "Sign", { slab })
		b.Add("Fascia", "Paint", Vector3.new(10, 2, 0.4), CFrame.new(-15 + bay * 10, 12.7, 1.6), red, "Sign", { slab })
	end
	for pump = -1, 1, 2 do
		b.Add("Island", "Concrete", Vector3.new(7, 0.6, 3), CFrame.new(pump * 9, 0.5, -8.5), CONCRETE, "Brick")
		local box = b.Add("Pump", "Paint", Vector3.new(2.4, 5, 1.6), CFrame.new(pump * 9, 3.2, -8.5), red, "Steel")
		b.Add("Dial", "Glass", Vector3.new(1.8, 1.3, 1.7), CFrame.new(pump * 9, 4.6, -8.5), WHITE, "Glass", { box })
	end
	local walls: { BasePart } = {}
	for column = 1, 5 do
		local x = (column - 3) * 8
		local front = b.Add("Wall", "Paint", Vector3.new(8, 10, 0.5), CFrame.new(x, 5.2, 6), cream, "Wall")
		table.insert(walls, front)
		if column == 3 then
			b.Add("Door", "Glass", Vector3.new(4.4, 7, 0.2), CFrame.new(x, 3.8, 5.7), WHITE, "Glass", { front })
		else
			local frame = b.Add("Frame", "Paint", Vector3.new(6.8, 5.6, 0.3), CFrame.new(x, 5, 5.72), red, "Trim", { front })
			b.Add("Pane", "Glass", Vector3.new(6.2, 5, 0.2), CFrame.new(x, 5, 5.6), WHITE, "Glass", { frame })
		end
		b.Add("Wall", "Paint", Vector3.new(8, 10, 0.5), CFrame.new(x, 5.2, 19), cream, "Wall")
		b.Add("Roof", "Tin", Vector3.new(8, 0.5, 14.6), CFrame.new(x, 10.5, 12.5), Color3.fromRGB(96, 96, 96), "Tin", { front })
	end
	for side = -1, 1, 2 do
		b.Add("Wall", "Paint", Vector3.new(0.5, 10, 12.5), CFrame.new(side * 19.8, 5.2, 12.5), cream, "Wall")
	end
	local mast = b.Add("Mast", "Paint", Vector3.new(1, 24, 1), CFrame.new(25, 12, -15), WHITE, "Steel")
	b.Add("Sign", "Paint", Vector3.new(10, 6, 0.8), CFrame.new(25, 25, -15), red, "Sign", { mast })
	b.Add("Sign", "Paint", Vector3.new(8.4, 2.2, 0.9), CFrame.new(25, 25.6, -15), WHITE, "Sign", { mast })
end

-- A thing the wind may roll away whole. `parts` hang on the first by plain welds.
local function loose(name: string, body: BasePart, parts: { BasePart }, holds: number, density: number)
	local model = Instance.new("Model")
	model.Name = name
	local all = { body }
	body.CustomPhysicalProperties = true
	body.Density = density
	body.Friction = 0.9
	body.Anchored = true
	body.CollisionGroup = Town.STANDING
	body.Parent = model
	for _, part in parts do
		part.CanCollide = false
		part.CustomPhysicalProperties = true
		part.Density = 0.01
		part.Anchored = true
		part.Parent = model
		local weld = Instance.new("WeldConstraint")
		weld.Part0 = part
		weld.Part1 = body
		weld.Parent = part
		table.insert(all, part)
	end
	model.Parent = built.Model
	table.insert(built.Loose, { Body = body, All = all, Holds = holds })
end

local function plain(name: string, kind: Skin.Kind, size: Vector3, frame: CFrame, colour: Color3, shape: Enum.PartType?): Part
	local part = Instance.new("Part")
	part.Name = name
	if shape ~= nil then
		part.Shape = shape
	end
	part.Size = size
	part.CFrame = frame
	dress(part, kind, colour)
	return part
end

-- A car or, with `bed`, a pickup. It looks towards -Z.
local function car(at: CFrame, colour: Color3, bed: boolean)
	local function on(x: number, y: number, z: number): CFrame
		return at * CFrame.new(x, y, z)
	end
	local body = plain("Body", "Paint", Vector3.new(5.6, 2.9, 13), on(0, 2.1, 0), colour)
	local parts: { BasePart } = {}
	local function add(part: Part)
		table.insert(parts, part)
	end
	local cabin = if bed then -1.4 else 0.8
	local long = if bed then 4.6 else 7
	add(plain("Cabin", "Glass", Vector3.new(4.9, 1.9, long), on(0, 4.4, cabin), WHITE))
	add(plain("Roof", "Paint", Vector3.new(4.7, 0.3, long - 1), on(0, 5.4, cabin), colour))
	for _, z in { cabin - long / 2 + 0.3, cabin + long / 2 - 0.3 } do
		for side = -1, 1, 2 do
			add(plain("Pillar", "Paint", Vector3.new(0.3, 2, 0.4), on(side * 2.4, 4.4, z), colour))
		end
	end
	if bed then
		add(plain("Bed", "Tin", Vector3.new(4.6, 0.1, 5), on(0, 3.6, 3.8), Color3.fromRGB(46, 46, 48)))
		for side = -1, 1, 2 do
			add(plain("Side", "Paint", Vector3.new(0.4, 1, 5.2), on(side * 2.6, 4, 3.9), colour))
		end
		add(plain("Tailgate", "Paint", Vector3.new(5.6, 1, 0.4), on(0, 4, 6.3), colour))
	end
	-- A cylinder stands along its Y.
	local lying = CFrame.Angles(0, 0, math.pi / 2)
	for corner = 0, 3 do
		local x, z = if corner % 2 == 0 then -2.6 else 2.6, if corner < 2 then -4.1 else 4.1
		add(plain("Tyre", "Paint", Vector3.new(2.6, 1, 2.6), on(x, 1.3, z) * lying, Color3.fromRGB(16, 16, 17), Enum.PartType.Cylinder))
		add(plain("Rim", "Tin", Vector3.new(1.4, 1.06, 1.4), on(x, 1.3, z) * lying, Color3.fromRGB(170, 172, 176), Enum.PartType.Cylinder))
	end
	add(plain("Bumper", "Tin", Vector3.new(5.7, 0.6, 0.5), on(0, 1.3, -6.6), Color3.fromRGB(130, 132, 136)))
	add(plain("Bumper", "Tin", Vector3.new(5.7, 0.6, 0.5), on(0, 1.3, 6.6), Color3.fromRGB(130, 132, 136)))
	for side = -1, 1, 2 do
		add(plain("Lamp", "Glass", Vector3.new(1, 0.7, 0.2), on(side * 2, 2.6, -6.5), WHITE))
		add(plain("Tail lamp", "Paint", Vector3.new(0.9, 0.6, 0.2), on(side * 2.1, 2.6, 6.5), Color3.fromRGB(120, 10, 8)))
	end
	loose(if bed then "Pickup" else "Car", body, parts, 42, 0.5)
end

local function bale(at: CFrame)
	loose("Bale", plain("Bale", "Plank", Vector3.new(5.6, 5, 5.6), at * CFrame.new(0, 2.8, 0) * CFrame.Angles(0, 0, math.pi / 2), Color3.fromRGB(172, 138, 66), Enum.PartType.Cylinder), {}, 34, 0.12)
end

local function bin(at: CFrame, colour: Color3)
	loose("Bin", plain("Bin", "Paint", Vector3.new(2, 3.6, 2), at * CFrame.new(0, 1.8, 0), colour), {
		plain("Lid", "Paint", Vector3.new(2.3, 0.3, 2.3), at * CFrame.new(0, 3.7, 0), SHADE),
	}, 19, 0.1)
end

local function letterBox(at: CFrame)
	local b = structure("Letter box", at, Vector3.new(0.3, 0.02, 0.3))
	local post = b.Add("Post", "Timber", Vector3.new(0.35, 3.6, 0.35), CFrame.new(0, 1.7, 0), TIMBER, "Fence")
	b.Add("Box", "Paint", Vector3.new(1, 1, 2), CFrame.new(0, 3.9, 0), Color3.fromRGB(60, 66, 74), "Fence", { post })
end

local function streetLamp(at: CFrame)
	local b = structure("Street lamp", at, Vector3.new(1.2, 0.4, 1.2))
	local post = b.Add("Post", "Paint", Vector3.new(0.5, 19, 0.5), CFrame.new(0, 9.7, 0), Color3.fromRGB(54, 58, 60), "Pole")
	local arm = b.Add("Arm", "Paint", Vector3.new(0.35, 0.35, 6), CFrame.new(0, 19, -2.8), Color3.fromRGB(54, 58, 60), "Pole", { post })
	local head = b.Add("Head", "Glass", Vector3.new(1.1, 0.35, 2.2), CFrame.new(0, 18.8, -5.8), WHITE, "Pole", { arm })
	local light = Instance.new("SpotLight")
	light.Name = "Glow"
	light.Face = Enum.NormalId.Bottom
	light.Color = Color3.fromRGB(255, 196, 120)
	light.Angle = 118
	light.Range = 46
	light.Brightness = 0
	light.Parent = head
	table.insert(built.Lamps, light)
end

-- A pole with a flag of cloth that shows which way the wind blows, and how hard.
local function flagPole(at: CFrame)
	fixed("Flag pole", "Paint", Vector3.new(0.4, 30, 0.4), at * CFrame.new(0, 15, 0), WHITE)
	local pole = fixed("Flag pole head", "Paint", Vector3.new(0.5, 7, 0.5), at * CFrame.new(0, 27, 0), WHITE)
	local group = Instance.new("ClothGroup")
	group.Name = "Flag"
	-- Heavy cloth, so that it hangs in still air and only a real wind lifts it.
	group.Gravity = Vector3.new(0, -196.2, 0)
	group.WindDrag = 1.5
	group.Parent = built.Model
	local flag = Instance.new("ClothLattice")
	flag.Name = "Flag"
	flag.CFrame = at * CFrame.new(4.5, 27, 0)
	flag.Width = 9
	flag.Height = 5.6
	flag.Columns = 18
	flag.Rows = 11
	flag.Rigidity = 0.1
	flag.Color = Color3.fromRGB(196, 74, 28)
	flag.Parent = group
	local held = Instance.new("ClothAnchor")
	held.Edge = Enum.ClothEdge.Left
	held.Target = pole
	held.Parent = flag
	table.insert(built.Flags, group)
end

-- --- the plan of the town ----------------------------------------------------------------

local PAINTS = {
	{ Wall = Color3.fromRGB(196, 190, 170), Door = Color3.fromRGB(120, 34, 28), Roof = Color3.fromRGB(70, 64, 62) },
	{ Wall = Color3.fromRGB(104, 128, 142), Door = Color3.fromRGB(190, 150, 60), Roof = Color3.fromRGB(56, 58, 64) },
	{ Wall = Color3.fromRGB(188, 164, 104), Door = Color3.fromRGB(40, 70, 60), Roof = Color3.fromRGB(84, 58, 48) },
	{ Wall = Color3.fromRGB(124, 142, 112), Door = Color3.fromRGB(196, 190, 176), Roof = Color3.fromRGB(64, 60, 54) },
	{ Wall = Color3.fromRGB(130, 70, 56), Door = Color3.fromRGB(30, 44, 62), Roof = Color3.fromRGB(58, 54, 54) },
	{ Wall = Color3.fromRGB(202, 202, 200), Door = Color3.fromRGB(34, 60, 90), Roof = Color3.fromRGB(80, 74, 72) },
}

-- Where houses stand: along the road, which side of it (north is -1), storeys and paint.
local HOUSES: { { X: number, Side: number, Storeys: number, Paint: number, Wide: number, Porch: boolean?, Garage: boolean? } } = {
	{ X = -186, Side = -1, Storeys = 1, Paint = 3, Wide = 36, Garage = true },
	{ X = -122, Side = -1, Storeys = 2, Paint = 1, Wide = 30, Porch = true },
	{ X = -58, Side = -1, Storeys = 1, Paint = 2, Wide = 36, Garage = true, Porch = false },
	{ X = 6, Side = -1, Storeys = 2, Paint = 5, Wide = 30 },
	{ X = -154, Side = 1, Storeys = 2, Paint = 4, Wide = 30, Porch = true },
	{ X = -90, Side = 1, Storeys = 1, Paint = 6, Wide = 34, Porch = true },
	{ X = -26, Side = 1, Storeys = 1, Paint = 5, Wide = 36, Garage = true },
	{ X = 38, Side = 1, Storeys = 2, Paint = 2, Wide = 30, Porch = true },
}

-- Where nothing may grow, as circles on the ground: middle and radius.
Town.Bare = {} :: { { At: Vector3, Radius: number } }
for _, plot in HOUSES do
	table.insert(Town.Bare, { At = Vector3.new(plot.X, 0, plot.Side * 46), Radius = 23 })
	table.insert(Town.Bare, { At = Vector3.new(plot.X + 13, 0, plot.Side * 22), Radius = 7 })
end
for _, spot in {
	{ At = Vector3.new(84, 0, -40), Radius = 34 },
	{ At = Vector3.new(172, 0, -52), Radius = 26 },
	{ At = Vector3.new(172, 0, 84), Radius = 34 },
	{ At = Vector3.new(214, 0, 78), Radius = 13 },
	{ At = Vector3.new(128, 0, 60), Radius = 8 },
	{ At = Vector3.new(-236, 0, 62), Radius = 15 },
	{ At = Vector3.new(98, 0, 40), Radius = 5 },
} do
	table.insert(Town.Bare, spot)
end

-- Flying pieces meet the town and a floor of their own. The ground is some thousand triangles, which is
-- too much for hundreds of bodies, and no player is held up by what has not landed.
-- Made before the first part that is in one of them.
local function groups()
	if PhysicsService:GetCollisionGroup(Town.FLYING) ~= nil then
		return
	end
	for _, name in { Town.STANDING, Town.FLYING, Town.FLOOR } do
		PhysicsService:RegisterCollisionGroup(name)
	end
	PhysicsService:CollisionGroupSetCollidable(Town.FLYING, "Default", false)
	PhysicsService:CollisionGroupSetCollidable(Town.FLYING, Town.FLYING, false)
	PhysicsService:CollisionGroupSetCollidable(Town.FLOOR, "Default", false)
	PhysicsService:CollisionGroupSetCollidable(Town.FLOOR, Town.STANDING, false)
	local floor = Instance.new("Part")
	floor.Name = "Floor of the wreck"
	floor.Anchored = true
	floor.CanQuery = false
	floor.Transparency = 1
	floor.CastShadow = false
	floor.Size = Vector3.new(2400, 20, 2400)
	floor.Position = Vector3.new(0, -9.95, 0)
	floor.CollisionGroup = Town.FLOOR
	floor.Parent = workspace
end

-- Builds the town afresh. What is left of the last one goes, wherever the storm carried it.
function Town.Build(): Built
	groups()
	if built ~= nil then
		built.Model:Destroy()
	end
	local model = Instance.new("Model")
	model.Name = "Town"
	built = { Model = model, Structures = {}, Loose = {}, Rotor = nil, RotorAt = CFrame.identity, Flags = {}, Lamps = {} }

	for piece = -4, 4 do
		fixed("Road", "Road", Vector3.new(210, 0.5, 22), CFrame.new(piece * 210, 0.05, 0), Color3.fromRGB(38, 38, 40))
	end
	for index, plot in HOUSES do
		local paint = PAINTS[plot.Paint]
		-- The front looks at the road.
		local at = CFrame.new(plot.X, 0, plot.Side * 46) * CFrame.Angles(0, if plot.Side < 0 then math.pi else 0, 0)
		house(at, {
			Name = `House {index}`,
			Wide = plot.Wide,
			Deep = 27,
			Storeys = plot.Storeys,
			Wall = paint.Wall,
			WallKind = if plot.Paint == 5 then "Brick" else "Siding",
			Roof = paint.Roof,
			Trim = WHITE,
			Door = paint.Door,
			Porch = plot.Porch,
			Garage = plot.Garage,
		})
		-- The drive is beside the front door, on the garage's side.
		local drive = at * CFrame.new(plot.Wide / 2 - 5, 0, 0)
		fixed("Drive", "Concrete", Vector3.new(9, 0.3, 22), CFrame.new(drive.Position.X, 0.04, plot.Side * 22), CONCRETE)
		if index % 2 == 1 or index == 8 then
			local ways = { Color3.fromRGB(126, 20, 18), Color3.fromRGB(28, 52, 88), Color3.fromRGB(168, 168, 164), Color3.fromRGB(40, 60, 44) }
			car(CFrame.new(drive.Position.X, 0.2, plot.Side * 24) * CFrame.Angles(0, if plot.Side < 0 then math.pi else 0, 0), ways[1 + index % 4], index % 4 == 1)
		end
		letterBox(CFrame.new(drive.Position.X + 7, 0, plot.Side * 13.4))
		bin(CFrame.new(drive.Position.X - 7, 0, plot.Side * 15), Color3.fromRGB(34, 64, 48))
	end
	house(CFrame.new(172, 0, -56) * CFrame.Angles(0, math.pi, 0), {
		Name = "Church", Wide = 26, Deep = 40, Storeys = 1, Wall = Color3.fromRGB(208, 206, 200), WallKind = "Siding",
		Roof = Color3.fromRGB(52, 52, 56), Trim = WHITE, Door = Color3.fromRGB(96, 34, 28), Pitch = 46, Steeple = true,
	})
	station(CFrame.new(84, 0, -38) * CFrame.Angles(0, math.pi, 0))
	car(CFrame.new(92, 0.6, -24) * CFrame.Angles(0, math.pi / 2, 0), Color3.fromRGB(172, 146, 60), false)
	barn(CFrame.new(172, 0, 86))
	silo(CFrame.new(204, 0, 92), 6.5, 38)
	silo(CFrame.new(220, 0, 92), 5, 28)
	windPump(CFrame.new(128, 0, 60))
	waterTower(CFrame.new(-236, 0, 62))
	flagPole(CFrame.new(98, 0, 40))
	powerLine(-330, 330, -16)
	for _, x in { -206, -106, -6, 94, 194 } do
		streetLamp(CFrame.new(x, 0, 13.4))
	end
	fence(Vector3.new(-52, 0, 90), Vector3.new(130, 0, 90))
	fence(Vector3.new(130, 0, 90), Vector3.new(130, 0, 150))
	fence(Vector3.new(232, 0, 18), Vector3.new(360, 0, 18))
	fence(Vector3.new(232, 0, 18), Vector3.new(232, 0, 140))
	fence(Vector3.new(-360, 0, -20), Vector3.new(-230, 0, -20))
	for index, place in { Vector3.new(60, 0, 118), Vector3.new(84, 0, 130), Vector3.new(38, 0, 134), Vector3.new(104, 0, 112), Vector3.new(12, 0, 120), Vector3.new(126, 0, 132) } do
		bale(CFrame.new(place) * CFrame.Angles(0, index * 1.1, 0))
	end
	car(CFrame.new(140, 0.2, 66) * CFrame.Angles(0, 0.7, 0), Color3.fromRGB(64, 74, 80), true)
	model.Parent = workspace
	return built
end

return Town
