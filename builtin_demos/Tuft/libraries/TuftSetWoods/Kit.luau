--!strict
-- What the three places of the wood share: land with its middle anywhere, plants put down by hand, and
-- trunks that stand on the land they are given.
--
-- A place is laid out in metres of its own, the camera looking about along -Z.

local Nature = require(script.Parent.Parent.TuftNature)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Pace = require(script.Parent.Parent.TuftShow.Pace)
local Types = require(script.Parent.Parent.TuftShow.Types)

local Kit = {}

-- A place of the wood. `Build` puts it under `parent` at `frame` and answers its shot, in its own metres.
export type Place = {
	At: Vector3,
	Build: (parent: Instance, frame: CFrame) -> Types.Shot,
	Step: ((seconds: number) -> ())?,
}

export type Land = {
	Parent: Instance,
	Frame: CFrame,
	Middle: Vector2,
	Surface: Nature.Surface,
	-- The height at a place, and that place as a point on the land.
	Y: (x: number, z: number) -> number,
	Point: (x: number, z: number) -> Vector3,
	-- The same place in the world, standing upright.
	Stand: (x: number, z: number) -> CFrame,
}

export type Plan = {
	Middle: Vector2,
	Size: Vector2,
	Cell: number,
	Height: (x: number, z: number) -> number,
	-- The middle of the path at places down the land, and its width and depth.
	Path: { Vector2 }?,
	Width: number?,
	Depth: number?,
	Paint: { string }?,
	Weights: ((x: number, z: number, slope: number) -> (number, number, number))?,
	Waterline: number?,
	-- Trunks that keep litter round them, as far as their roots run.
	Trees: { Tree }?,
	Name: string,
}

function Kit.Smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

function Kit.Mix(a: number, b: number, t: number): number
	return a + (b - a) * t
end

function Kit.Land(parent: Instance, frame: CFrame, plan: Plan): Land
	local middle = plan.Middle
	local path = nil
	if plan.Path then
		local places: { Vector2 } = {}
		for index, place in plan.Path do
			places[index] = place - middle
		end
		path = Nature.Path(places, plan.Width or 1.6, plan.Depth)
	end
	local bare: { Vector3 } = {}
	for index, tree in plan.Trees or {} do
		bare[index] = Vector3.new(tree.X - middle.X, tree.Radius * (1.1 + 0.9 * (tree.Tangle or 0)) + 0.4, tree.Z - middle.Y)
	end
	local weights = plan.Weights
	local surface = Nature.Ground({
		Size = plan.Size,
		Cell = plan.Cell,
		Height = function(x: number, z: number): number
			Pace.Work(1)
			return plan.Height(x + middle.X, z + middle.Y)
		end,
		Path = path,
		Bare = bare,
		Paint = plan.Paint,
		Weights = if weights
			then function(x: number, z: number, slope: number, _fromPath: number): (number, number, number)
				return weights(x + middle.X, z + middle.Y, slope)
			end
			else nil,
		-- The painted shore is a height in the world.
		Waterline = if plan.Waterline then frame.Position.Y + plan.Waterline else nil,
		Name = plan.Name,
	}, frame * CFrame.new(middle.X, 0, middle.Y), parent)
	local function y(x: number, z: number): number
		return (surface.At(x - middle.X, z - middle.Y))
	end
	return {
		Parent = parent,
		Frame = frame,
		Middle = middle,
		Surface = surface,
		Y = y,
		Point = function(x: number, z: number): Vector3
			return Vector3.new(x, y(x, z), z)
		end,
		Stand = function(x: number, z: number): CFrame
			return frame * CFrame.new(x, y(x, z), z)
		end,
	}
end

-- `Tangle` gives a trunk great roots that run so many radii, and `Ivy` so many strands on its bark.
export type Tree = { X: number, Z: number, Radius: number, Seed: number, Height: number?, Boughs: (number | false)?, Roots: number?, Tangle: number?, Ivy: number? }

-- Great trunks whose roots follow the land.
function Kit.Trunks(land: Land, trees: { Tree })
	local ivy = Nature.Bed(land.Parent, land.Frame, "Ivy")
	for _, tree in trees do
		local foot = land.Y(tree.X, tree.Z)
		local function ground(x: number, z: number): number
			return land.Y(tree.X + x, tree.Z + z) - foot
		end
		local at = land.Frame * CFrame.new(tree.X, foot, tree.Z)
		Nature.Trunk(tree.Seed, at, land.Parent, {
			Radius = tree.Radius,
			Height = tree.Height,
			Boughs = tree.Boughs,
			Roots = if tree.Tangle then 0 else tree.Roots,
			Ground = ground,
		})
		if tree.Tangle then
			Nature.Roots(tree.Seed, at, land.Parent, { Radius = tree.Radius, Reach = tree.Tangle, Ground = ground })
		end
		-- The strands hang on the side the camera sees, +Z, thickest low down.
		for index = 1, tree.Ivy or 0 do
			local own = tree.Seed * 61 + index
			local up = 0.9 + 6 * Shapes.Chance(own, 1, 5) ^ 1.6
			local turn = (Shapes.Chance(own, 2, 5) - 0.5) * 3
			local high = (up - 0.5) / tree.Radius
			local bark = tree.Radius * (0.95 + 0.42 * math.exp(-high * 1.15) + 0.07 * math.exp(-high * 0.24))
			Nature.Put(ivy, "Ivy", own, CFrame.new(tree.X, foot + up, tree.Z) * CFrame.Angles(0, turn, 0) * CFrame.new(0, 0, bark), 0.8 + 0.5 * Shapes.Chance(own, 3, 5))
		end
	end
	Nature.Flush(ivy)
end

-- Boughs on one side of a trunk: how many, between which heights, and where they point, in degrees from +X towards
-- +Z, which is towards the camera, with `Fan` to each side.
export type Crown = { X: number, Z: number, Radius: number, Seed: number, Count: number, Low: number, High: number, Way: number, Fan: number, Long: number? }

-- Boughs where the picture needs them and the sun does not.
function Kit.Crowns(land: Land, crowns: { Crown })
	local bed = Nature.Bed(land.Parent, land.Frame, "Crowns")
	for _, crown in crowns do
		local foot = land.Y(crown.X, crown.Z)
		for index = 1, crown.Count do
			local own = crown.Seed * 211 + index
			local up = Kit.Mix(crown.Low, crown.High, (index - Shapes.Chance(own, 1, 7)) / crown.Count)
			local turn = math.rad(crown.Way + (Shapes.Chance(own, 2, 7) * 2 - 1) * crown.Fan)
			local out = CFrame.Angles(0, -turn, 0.12 - 0.4 * Shapes.Chance(own, 3, 7))
			Nature.Put(
				bed,
				"Bough",
				own,
				CFrame.new(crown.X, foot + up, crown.Z) * out * CFrame.new(crown.Radius * 0.8, 0, 0) * CFrame.Angles((Shapes.Chance(own, 4, 7) - 0.5) * 0.9, 0, 0),
				(crown.Long or 1) * (0.8 + 0.5 * Shapes.Chance(own, 5, 7))
			)
		end
	end
	Nature.Flush(bed)
end

-- A root that runs over the land through places, `Thick` metres through the half where it starts.
export type Root = { Thick: number, Way: { Vector2 } }

-- Long roots that lie half sunk in the land, all one mesh.
function Kit.Roots(land: Land, seed: number, roots: { Root })
	local b = Shapes.New(6000)
	for number_, root in roots do
		local own = seed * 31 + number_
		local points: { Vector3 } = {}
		for index, place in root.Way do
			points[index] = Vector3.new(place.X, 0, place.Y)
		end
		local way = Spline.new(points)
		local long = way.Length
		local steps = math.ceil(long / 0.16)
		local knots: { Shapes.Knot } = {}
		for step = 0, steps do
			local t = step / steps
			local at = way:PositionAtDistance(long * t)
			local aside = 0.1 * math.noise(t * long * 0.9, own * 1.7, 3.1)
			local thick = root.Thick * (1 - 0.75 * t) * (1 + 0.25 * math.noise(t * long * 1.8, own * 2.3, 5.7))
			local x, z = at.X + aside, at.Z + aside
			-- Here and there the earth covers it, and its end goes under.
			local sunk = 0.35 * math.noise(t * long * 0.7, own * 3.9, 8.3) + 1.2 * math.max(t - 0.8, 0) * 5
			knots[step + 1] = { At = Vector3.new(x, land.Y(x, z) + thick * (0.2 - sunk), z), Radius = thick }
		end
		Shapes.Tube(b, knots, {
			Sides = 9,
			Relief = function(turn: number, along: number, knot: number): number
				local angle = turn * 2 * math.pi
				return knots[knot].Radius * 0.4 * math.abs(math.noise(math.cos(angle) * 1.8 + own, along * 0.6, math.sin(angle) * 1.8))
			end,
			Paint = function(_turn: number, along: number): (number, number)
				return 0.1 + 0.5 * math.noise(along * 0.8, own * 3.7, 5.1), 0.1
			end,
		})
	end
	local look: Nature.Look = { Skin = "Redwood", Metres = 1.5, Along = true, Moss = 0.35, Relief = 1.5 }
	Shapes.Part("Roots", Shapes.Finish(b, `WoodsRoots{seed}`, true), Nature.Material("BarkRedwood", look :: any), land.Frame, land.Parent)
end

-- 1 far from every trunk and 0 in it, so nothing grows out of the bark.
function Kit.ClearOf(trees: { Tree }): (number, number) -> number
	return function(x: number, z: number): number
		for _, tree in trees do
			if (x - tree.X) ^ 2 + (z - tree.Z) ^ 2 < (tree.Radius * 1.35) ^ 2 then
				return 0
			end
		end
		return 1
	end
end

-- A part of the land: its middle and how wide and long it is.
export type Window = { Middle: Vector2, Size: Vector2 }

-- Grows a recipe on the land. `keep` says how much grows at a place of the land, 0 to 1, and `focus` where
-- the camera goes: far from it plants thin out. With a window only that part of the land is asked, since
-- every place that is asked costs time, grown or not.
function Kit.Grow(land: Land, recipe: any, seed: number, keep: (number, number) -> number, focus: { Vector2 }, near: number, window: Window?, without: { string }?): number
	local whole = land.Surface
	local surface = whole
	local middle = land.Middle
	if window then
		middle = window.Middle
		local dx, dz = middle.X - land.Middle.X, middle.Y - land.Middle.Y
		local path, bare = whole.Path, whole.Bare
		surface = table.clone(whole)
		surface.Frame = whole.Frame * CFrame.new(dx, 0, dz)
		surface.Size = window.Size
		surface.At = function(x: number, z: number): (number, Vector3)
			return whole.At(x + dx, z + dz)
		end
		surface.Shown = function(x: number, z: number): (number, number, number, number)
			return whole.Shown(x + dx, z + dz)
		end
		if bare then
			surface.Bare = function(x: number, z: number): number
				return bare(x + dx, z + dz)
			end
		end
		if path then
			local moved = table.clone(path)
			moved.Distance = function(x: number, z: number): (number, number)
				return path.Distance(x + dx, z + dz)
			end
			surface.Path = moved
		end
	end
	local places: { Vector2 } = {}
	for index, place in focus do
		places[index] = place - middle
	end
	return Nature.Scatter(land.Parent, surface, recipe, {
		Seed = seed,
		Keep = function(x: number, z: number): number
			Pace.Work(1)
			return keep(x + middle.X, z + middle.Y)
		end,
		Focus = places,
		Near = near,
		Without = without,
	})
end

-- What grows outside the window: few and large, for the haze to take.
local THIN = {
	{ Kind = "Grass", Density = 2.4, Drift = 3, Share = 0.75, Zone = NumberRange.new(0, 0.6), On = { Soil = 0.4 }, Follow = 0.3, Scale = 1.4 },
	{ Kind = "Fern", Density = 1, Drift = 3, Share = 0.8, Zone = NumberRange.new(0.5, 1), Follow = 0.3, Scale = 1.5 },
	{ Kind = "TallGrass", Density = 0.8, Drift = 4, Share = 0.4, Follow = 0.2, Scale = 1.2 },
	{ Kind = "Lupin", Density = 0.5, Drift = 4, Share = 0.2, Follow = 0.1, Scale = 1.2 },
	{ Kind = "Bush", Density = 0.08, Drift = 7, Share = 0.5 },
}

-- The wood's floor: thick in the window, thin on the rest of the land, and loose stones on the path. `without` names
-- kinds to leave out of the thick part.
function Kit.Floor(land: Land, seed: number, window: Window, keep: (number, number) -> number, focus: { Vector2 }, without: { string }?)
	Kit.Grow(land, "ForestFloor", seed, keep, focus, 22, window, without)
	local low, high = window.Middle - window.Size / 2, window.Middle + window.Size / 2
	Kit.Grow(land, THIN, seed + 1, function(x: number, z: number): number
		return if x > low.X and x < high.X and z > low.Y and z < high.Y then 0 else keep(x, z)
	end, focus, 60)
end

-- Whether something tall at a place would keep the sun from a line of the land. `turn` is where the sun
-- stands, in degrees from -Z towards +X, and `reach` how far off tall things still throw their shade on it.
function Kit.Lane(turn: number, from: Vector2, to: Vector2, reach: number): (number, number) -> boolean
	local way = Vector2.new(math.sin(math.rad(turn)), -math.cos(math.rad(turn)))
	local line = to - from
	local det = line.X * way.Y - line.Y * way.X
	return function(x: number, z: number): boolean
		local off = Vector2.new(x, z) - from
		local along = (off.X * way.Y - off.Y * way.X) / det
		local out = (line.X * off.Y - line.Y * off.X) / det
		return along > 0 and along < 1 and out > 0 and out < reach
	end
end

-- A stone on the land, or standing at a height of its own. Its middle is at the place.
function Kit.Stone(land: Land, kind: string, seed: number, x: number, z: number, size: number, y: number?, look: Nature.Look?): MeshPart
	return Nature.Rock(kind, seed, size, land.Frame * CFrame.new(x, y or land.Y(x, z), z), land.Parent, look)
end

export type Sprig = { Kind: string, X: number, Z: number, Scale: number?, Up: number?, Lean: Vector2?, Seed: number? }

-- Plants set by hand, for the places the camera looks at. `Up` lifts one off the land, onto a stone, and
-- `Lean` tips it, in radians about X and Z.
function Kit.Set(land: Land, name: string, sprigs: { Sprig })
	local bed = Nature.Bed(land.Parent, land.Frame, name)
	for index, sprig in sprigs do
		local lean = sprig.Lean or Vector2.zero
		local seed = sprig.Seed or index * 17 + 5
		Nature.Put(
			bed,
			sprig.Kind,
			seed,
			CFrame.new(sprig.X, (sprig.Up or land.Y(sprig.X, sprig.Z)) - 0.01, sprig.Z)
				* CFrame.Angles(lean.X, 0, lean.Y)
				* CFrame.Angles(0, index * 2.4, 0),
			sprig.Scale
		)
	end
	Nature.Flush(bed)
end

-- Dark conifers behind the land's own trees: one about every `apart` metres in a box, where `keep` lets one
-- stand. `floor` is the height they stand on, which goes on past the land's edge.
function Kit.Forest(land: Land, seed: number, low: Vector2, high: Vector2, apart: number, size: number, keep: (number, number) -> boolean, floor: (number, number) -> number)
	local places: { Vector3 } = {}
	local index = 0
	for z = low.Y, high.Y, apart do
		for x = low.X, high.X, apart do
			index += 1
			local px = x + (Shapes.Chance(seed, index, 1) - 0.5) * apart * 0.9
			local pz = z + (Shapes.Chance(seed, index, 2) - 0.5) * apart * 0.9
			if keep(px, pz) then
				table.insert(places, Vector3.new(px, floor(px, pz) - 0.2, pz))
			end
		end
	end
	Nature.Forest(seed, places, land.Frame, land.Parent, size)
end

-- The far wood before a camera that stands at `eye` and looks along -Z: whole redwoods and bushes that fade into
-- the haze. `keep` and `floor` as for `Forest`.
function Kit.Backdrop(land: Land, seed: number, eye: Vector2, keep: (number, number) -> boolean, floor: (number, number) -> number)
	local foot = floor(eye.X, eye.Y)
	Nature.Backdrop(seed, land.Frame * CFrame.new(eye.X, foot, eye.Y), land.Parent, {
		Near = 20,
		Far = 72,
		Ground = function(x: number, z: number): number
			return floor(eye.X + x, eye.Y + z) - foot
		end,
		Keep = function(x: number, z: number): number
			return if keep(eye.X + x, eye.Y + z) then 1 else 0
		end,
	})
end

-- A stone in water, wet at its foot, `size` metres across and `tall` from its foot to its top, which is at `top`.
function Kit.Island(land: Land, seed: number, x: number, z: number, size: number, tall: number, top: number, moss: number): MeshPart
	local stone = Nature.Rock("Step", seed, size, land.Frame * CFrame.new(x, 0, z), land.Parent, {
		Skin = "Stone",
		Metres = 1.3,
		Moss = moss,
		Waterline = land.Frame.Position.Y + 0.02,
	})
	stone.Size = Vector3.new(stone.Size.X, tall, stone.Size.Z)
	stone.CFrame = land.Frame * CFrame.new(x, top - tall / 2, z) * stone.CFrame.Rotation
	return stone
end

-- One river through places, each with its width, depth and speed. White water is where it is fast and shallow.
export type Bend = { X: number, Y: number, Z: number, Width: number, Depth: number, Speed: number }
function Kit.River(land: Land, name: string, bends: { Bend }): WaterBody
	local river = Instance.new("WaterBody")
	river.Name = name
	river.Shape = Enum.WaterShape.River
	river.Position = land.Frame:PointToWorldSpace(Vector3.new(bends[1].X, bends[1].Y, bends[1].Z))
	for index, bend in bends do
		local point = Instance.new("WaterPoint")
		point.Name = string.format("Point %02d", index)
		point.Position = land.Frame:PointToWorldSpace(Vector3.new(bend.X, bend.Y, bend.Z))
		point.Width = bend.Width
		point.Depth = bend.Depth
		point.Speed = bend.Speed
		point.Parent = river
	end
	-- Clear brown water of a wood, with little foam of its own along the shore.
	river.Color = Color3.fromRGB(26, 28, 17)
	river.Absorption = Color3.new(0.42, 0.4, 0.62)
	river.Turbidity = 0.3
	river.ShoreFoamDepth = 0.07
	river.Foam = 0.8
	river.WetShore = 0.2
	river.WaveModel = Enum.WaterWaveModel.Calm
	return river
end

return Kit
