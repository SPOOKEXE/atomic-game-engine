--!strict
-- The woven houses. An egg of twigs in five layers: a shell with twigs painted on it, hundreds of real twigs
-- wound round it that dip in and out of one another, stout vines up the outside, a bundle of sticks tied at the
-- top for a roof, and a hood of moss and leaves over its shoulders. Three are made and turned, stretched and shared.

local Nature = require(script.Parent.Parent.TuftNature)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Layout = require(script.Parent.Layout)
local Paint = require(script.Parent.Paint)

local Nests = {}

local Chance = Shapes.Chance
local TAU = 2 * math.pi

-- The nest every other is a copy of: metres to its side, and to where the sticks are tied.
local WIDE, HIGH = 3, 6
local OUTLINE = { 0.8, 0.93, 1, 1, 0.965, 0.88, 0.75, 0.57, 0.38, 0.2, 0.075 }

type Opening = { Turn: number, Y: number, Radius: number, Cloth: boolean }
type Plan = { Seed: number, Twigs: number, Openings: { Opening } }
-- Each looks along -Z. An opening with cloth over it glows, the others show the room behind.
local PLANS: { Plan } = {
	{ Seed = 1, Twigs = 440, Openings = { { Turn = 0, Y = 2.1, Radius = 0.95, Cloth = false } } },
	{ Seed = 2, Twigs = 400, Openings = { { Turn = 0, Y = 0.75, Radius = 0.72, Cloth = false }, { Turn = 0.08, Y = 2.95, Radius = 0.46, Cloth = true } } },
	{ Seed = 3, Twigs = 400, Openings = { { Turn = -0.35, Y = 2.5, Radius = 0.5, Cloth = true }, { Turn = 0.62, Y = 0.7, Radius = 0.62, Cloth = false } } },
}

local function Reach(y: number): number
	local at = math.clamp(y / HIGH, 0, 1) * (#OUTLINE - 1)
	local index = math.min(math.floor(at), #OUTLINE - 2)
	local t = at - index
	local a, b = OUTLINE[math.max(index, 1)], OUTLINE[index + 1]
	local c, d = OUTLINE[index + 2], OUTLINE[math.min(index + 3, #OUTLINE)]
	return WIDE * (b * 2 + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * t * t + (b * 3 - a - c * 3 + d) * t * t * t) * 0.5
end

-- A place on the egg, `out` metres off it. Angle 0 is -Z and grows towards +X.
local function On(seed: number, turn: number, y: number, out: number): Vector3
	local x, z = math.sin(turn), -math.cos(turn)
	local lump = 1 + 0.07 * math.noise(x * 1.2 + seed * 3.1, y * 0.45, z * 1.2)
	local reach = Reach(y) * lump + out
	return Vector3.new(x * reach, y, z * reach)
end

local function Inside(openings: { Opening }, seed: number, at: Vector3, more: number): boolean
	for _, opening in openings do
		if (at - On(seed, opening.Turn, opening.Y, 0)).Magnitude < opening.Radius * more then
			return true
		end
	end
	return false
end

local function Shell(plan: Plan, room: boolean): Shapes.Shape
	local seed = plan.Seed
	local sides, rows = if room then 24 else 60, if room then 12 else 40
	local b = Shapes.New((sides + 1) * (rows + 1))
	for row = 0, rows do
		local y = row / rows * HIGH * (if room then 0.8 else 1)
		for step = 0, sides do
			local turn = (step % sides) / sides * TAU
			local at = On(seed, turn, y, if room then -0.28 else 0)
			local way = Vector3.new(math.sin(turn), 0, -math.cos(turn))
			local index = Shapes.Point(b, at, if room then -way else way, step / sides * 12, y)
			local patch_ = math.noise(at.X * 0.5 + seed, y * 0.6, at.Z * 0.5)
			local moss = if room then 0 else math.clamp((y / HIGH - 0.52) * 3, 0, 0.75) + math.clamp(0.5 - y, 0, 0.5) + patch_ * 0.7 - 0.12
			Shapes.Row(b, 0, moss, if room then 0.15 else 0.28 + 0.4 * math.clamp(1 - y, 0, 1), 0, 0)
			if step == sides then
				Shapes.Weld(b, index, index - sides)
			end
		end
	end
	for row = 0, rows - 1 do
		for step = 0, sides - 1 do
			local a = row * (sides + 1) + step
			local c = a + sides + 1
			local middle = (Shapes.Place(b, a) + Shapes.Place(b, c + 1)) * 0.5
			if not room and Inside(plan.Openings, seed, middle, 1.04) then
				continue
			end
			if room then
				Shapes.Triangle(b, a, a + 1, c)
				Shapes.Triangle(b, a + 1, c + 1, c)
			else
				Shapes.Triangle(b, a, c, a + 1)
				Shapes.Triangle(b, a + 1, c, c + 1)
			end
		end
	end
	return Shapes.Finish(b, `Nest{seed}{if room then "Room" else "Shell"}`, true)
end

-- How far down the hood of moss hangs at a side, always clear of the windows.
local function Hem(plan: Plan, turn: number): number
	local seed = plan.Seed
	local x, z = math.sin(turn), math.cos(turn)
	local hem = HIGH * (0.55 + 0.26 * math.noise(x * 1.1 + seed * 5.3, z * 1.1, 0.5) + 0.07 * math.noise(x * 4.1, z * 4.1, seed * 2.7) + 0.035 * math.noise(x * 11, z * 11, seed))
	for _, opening in plan.Openings do
		local away = math.abs((turn - opening.Turn + math.pi) % TAU - math.pi) * Reach(opening.Y)
		local clear = opening.Radius * 1.45
		if away < clear * 1.3 then
			hem = math.max(hem, opening.Y + clear * math.sqrt(math.max(1 - (away / (clear * 1.3)) ^ 2, 0)))
		end
	end
	return math.min(hem, HIGH * 0.78)
end

-- Moss grown over the shoulders: it comes out from between the roof sticks, swells, and ends in a ragged hem.
local function Hood(plan: Plan): Shapes.Shape
	local seed = plan.Seed
	local sides, rows = 88, 13
	local b = Shapes.New((sides + 1) * (rows + 1))
	for row = 0, rows do
		local t = row / rows
		for step = 0, sides do
			local turn = (step % sides) / sides * TAU
			local hem = Hem(plan, turn)
			local y = HIGH * 0.86 + (hem - HIGH * 0.86) * math.min(t * 1.06, 1)
			local x, z = math.sin(turn), -math.cos(turn)
			local lump = 0.07 * math.noise(x * 7 + seed, y * 2.6, z * 7) + 0.09 * math.noise(x * 2.6, y * 1.1 + seed, z * 2.6)
			-- The last row turns in under the hem, so that it has a thickness.
			local out = if row == rows then -0.02 else 0.02 + 0.2 * math.sin(math.min(t * 1.5, 1) * math.pi * 0.5) + lump * math.min(t * 4, 1)
			local index = Shapes.Point(b, On(seed, turn, y, out), Vector3.new(x, 0.5, z).Unit, step / sides * 12, y)
			Shapes.Row(b, 0, 0, if row == rows then 0.6 else 0.12 - lump * 1.6, 0, 0)
			if step == sides then
				Shapes.Weld(b, index, index - sides)
			end
		end
	end
	for row = 0, rows - 1 do
		for step = 0, sides - 1 do
			local a = row * (sides + 1) + step
			local c = a + sides + 1
			-- Rows go down here, the other way than in the shell.
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
		end
	end
	return Shapes.Finish(b, `Nest{seed}Hood`, true)
end

-- Every twig, vine and roof stick of a nest in one mesh. The colour of each is its own.
local function Weave(plan: Plan): Shapes.Shape
	local seed = plan.Seed
	local b = Shapes.New(24000)

	local function strand(knots: { Shapes.Knot }, sides: number, colour: Vector3, shade: number, moss: number)
		if #knots < 3 then
			return
		end
		local whole = #knots
		Shapes.Tube(b, knots, {
			Sides = sides,
			Colour = colour,
			Paint = function(_turn: number, _along: number, knot: number): (number, number)
				-- The ends go in under others.
				return moss, shade + (if knot == 1 or knot == whole then 0.25 else 0)
			end,
		})
	end

	for index = 1, plan.Twigs do
		local layer = index / plan.Twigs
		local turn = Chance(seed, index, 1) * TAU
		-- More of them where the eye looks, and none above the shoulder where the roof begins.
		local y = 0.1 + Chance(seed, index, 2) * HIGH * 0.66
		local thick = 0.014 + 0.03 * Chance(seed, index, 3) ^ 2.2
		local long = 1.5 + 2.6 * Chance(seed, index, 4)
		local slope = (Chance(seed, index, 5) - 0.5) * (if index % 4 == 0 then 2.4 else 0.75)
		local bend = (Chance(seed, index, 6) - 0.5) * 0.7
		local phase = Chance(seed, index, 7) * TAU
		local steps = 8
		local light = Chance(seed, index, 8)
		local colour = Vector3.new(0.62, 0.55, 0.45):Lerp(Vector3.new(1.75, 1.6, 1.25), light * light)
		if index % 9 == 0 then
			colour = Vector3.new(2.6, 2.5, 1.9)
		end
		local knots: { Shapes.Knot } = {}
		for step = 0, steps do
			local t = step / steps
			local up = math.max(y, 0.03)
			local out = 0.015 + 0.075 * layer + 0.035 * math.sin(phase + t * 11)
			local at = On(seed, turn, up, out)
			if up > HIGH * 0.8 then
				break
			end
			if Inside(plan.Openings, seed, at, 1.06) then
				-- A twig that meets a window ends there, and may go on behind it.
				strand(knots, 5, colour, 0.12 * (1 - layer), 0)
				knots = {}
			else
				table.insert(knots, { At = at, Radius = thick * (1 - 0.45 * math.abs(t * 2 - 1) ^ 3) })
			end
			local go = long / steps
			local way = slope + bend * (t - 0.5) * 2
			local flat = go / math.sqrt(1 + way * way)
			turn += flat / math.max(Reach(up), 0.4) * (if index % 2 == 0 then 1 else -1)
			y += flat * way
		end
		strand(knots, 5, colour, 0.12 * (1 - layer), 0)
	end

	-- Loose ends that stand off the weave.
	for index = 1, 70 do
		local turn, y = Chance(seed, index, 21) * TAU, 0.3 + Chance(seed, index, 22) * HIGH * 0.62
		local foot = On(seed, turn, y, 0.02)
		if not Inside(plan.Openings, seed, foot, 1.3) then
			local side = if index % 2 == 0 then 0.25 else -0.25
			strand({
				{ At = foot, Radius = 0.014 },
				{ At = On(seed, turn + side * 0.5, y + 0.05, 0.13), Radius = 0.011 },
				{ At = On(seed, turn + side, y + (Chance(seed, index, 23) - 0.4) * 0.5, 0.24 + 0.2 * Chance(seed, index, 24)), Radius = 0.004 },
			}, 4, Vector3.new(1.5, 1.35, 1), 0, 0)
		end
	end

	-- Vines as thick as an arm that hold it all.
	for index = 1, 19 do
		local turn = (index + 0.7 * Chance(seed, index, 31)) / 19 * TAU
		local thick = 0.04 + 0.055 * Chance(seed, index, 32)
		local knots: { Shapes.Knot } = {}
		for step = 0, 17 do
			local t = step / 17
			local y = -0.15 + t * HIGH * (0.62 + 0.25 * Chance(seed, index, 33))
			local wander = 0.34 * math.noise(t * 2.6, index * 1.7, seed * 2.3) + 0.09 * math.sin(t * 9 + index)
			local at = On(seed, turn + wander, math.max(y, 0), 0.11 + thick * 0.4)
			at = Vector3.new(at.X, y, at.Z) * (if step == 0 then 1.03 else 1)
			-- A vine goes round a window, not through it.
			for _, opening in plan.Openings do
				local middle = On(seed, opening.Turn, opening.Y, 0)
				local from = at - middle
				local clear = opening.Radius * 1.32
				if from.Magnitude < clear then
					local pushed = middle + from.Unit * clear
					at = On(seed, math.atan2(pushed.X, -pushed.Z), pushed.Y, 0.13)
				end
			end
			local before = knots[#knots]
			-- Where the way round changes sides the vine ends, or it would lie across the window.
			if before and Inside(plan.Openings, seed, (before.At + at) * 0.5, 1.02) then
				break
			end
			table.insert(knots, { At = at, Radius = thick * (1 - 0.5 * t) })
		end
		strand(knots, 7, Vector3.new(0.85, 0.8, 0.72) * (0.7 + 0.6 * Chance(seed, index, 34)), 0, if index % 3 == 0 then 0.35 else 0.1)
	end

	-- The roof: sticks that lean together, cross at the tie and stand out above it.
	for index = 1, 44 do
		local turn = (index + 0.8 * Chance(seed, index, 41)) / 44 * TAU
		local foot = HIGH * (0.52 + 0.14 * Chance(seed, index, 42))
		local over = 0.35 + 0.75 * Chance(seed, index, 43)
		local cross = turn + math.pi + (Chance(seed, index, 44) - 0.5) * 1.6
		local lean = Vector3.new(math.sin(cross), 0, -math.cos(cross))
		local thick = 0.03 + 0.028 * Chance(seed, index, 45)
		local tie = On(seed, turn, HIGH * 0.965, 0.02 + 0.07 * Chance(seed, index, 46))
		local knots = {
			{ At = On(seed, turn, foot, 0.06), Radius = thick * 0.7 },
			{ At = On(seed, turn + 0.05, foot + (HIGH * 0.965 - foot) * 0.35, 0.13), Radius = thick },
			{ At = On(seed, turn, foot + (HIGH * 0.965 - foot) * 0.72, 0.11), Radius = thick },
			{ At = tie, Radius = thick * 0.85 },
			{ At = tie + lean * over * 0.22 + Vector3.yAxis * over * 0.55, Radius = thick * 0.6 },
			{ At = tie + lean * over * 0.55 + Vector3.yAxis * over, Radius = thick * 0.22 },
		}
		strand(knots, 6, Vector3.new(1.05, 0.95, 0.8) * (0.7 + 0.75 * Chance(seed, index, 47)), 0.05, 0)
	end
	for ring = 0, 3 do
		local knots: { Shapes.Knot } = {}
		for step = 0, 16 do
			local at = On(seed, step / 16 * TAU, HIGH * 0.95 + ring * 0.055, 0.13 + 0.015 * math.sin(step * 2 + ring))
			knots[step + 1] = { At = at, Radius = 0.034 }
		end
		strand(knots, 5, Vector3.new(3.2, 2.9, 2), 0, 0)
	end

	-- A hoop of wound withies round every opening, and bars over the cloth.
	for number, opening in plan.Openings do
		local middle = On(seed, opening.Turn, opening.Y, 0)
		local side = Vector3.new(math.cos(opening.Turn), 0, math.sin(opening.Turn))
		local function rim(angle: number, reach: number, out: number): Vector3
			local flat = middle + side * math.cos(angle) * reach + Vector3.yAxis * math.sin(angle) * reach
			return On(seed, math.atan2(flat.X, -flat.Z), math.max(flat.Y, 0.02), out)
		end
		for rope = 0, 5 do
			local knots: { Shapes.Knot } = {}
			for step = 0, 30 do
				local angle = step / 30 * TAU
				local wind = angle * 5 + rope / 6 * TAU
				knots[step + 1] = {
					At = rim(angle, opening.Radius * 1.03 + 0.055 * math.cos(wind), 0.1 + 0.055 * math.sin(wind)),
					Radius = 0.036 + 0.012 * (rope % 2),
				}
			end
			strand(knots, 6, Vector3.new(1.5, 1.3, 1) * (0.65 + 0.12 * rope), 0, 0)
		end
		if opening.Cloth then
			-- Two strong bars, and thin ones between them, none quite straight.
			for bar = 1, 12 do
				local strong = bar > 10
				local up = bar % 2 == 0
				local off = if strong then 0.06 else ((bar - 1) // 2 - 2) * 0.36 + 0.05 * math.sin(bar * 2.7 + number)
				local half = math.sqrt(1 - off * off)
				local knots: { Shapes.Knot } = {}
				for step = 0, 6 do
					local run = (step / 6 * 2 - 1) * half
					local bow = off + 0.025 * math.sin(step * 1.1 + bar)
					local x, y = if up then bow else run, if up then run else bow
					knots[step + 1] = { At = rim(math.atan2(y, x), math.sqrt(x * x + y * y) * opening.Radius, if strong then 0.1 else 0.075), Radius = if strong then 0.026 else 0.011 }
				end
				strand(knots, 5, Vector3.new(0.8, 0.65, 0.45), 0, 0)
			end
		end
	end
	return Shapes.Finish(b, `Nest{seed}Weave`, true)
end

-- What shows through the oiled cloth, `x` and `y` from -1 to 1 across the window: a lamp to one side, the glow round
-- it on the far wall, and dark before it a shelf with jars and a bundle that hangs from the roof.
local function Behind(x: number, y: number): Vector3
	local lamp = (x + 0.3) ^ 2 + (y - 0.12) ^ 2
	local colour = Vector3.new(0.3, 0.085, 0.014) * (1 - 0.45 * (x * x + y * y))
		+ Vector3.new(0.62, 0.27, 0.06) * math.exp(-lamp * 3.6)
		+ Vector3.new(0.6, 0.5, 0.3) * math.exp(-lamp * 42)
	local function block(cx: number, cy: number, wide: number, tall: number): number
		return (1 - Layout.Smooth(0.75, 1.25, math.abs(x - cx) / wide)) * (1 - Layout.Smooth(0.8, 1.2, math.abs(y - cy) / tall))
	end
	local dark = math.max(
		block(0.1, -0.5, 1.2, 0.05),
		block(-0.5, -0.33, 0.1, 0.13),
		block(-0.18, -0.36, 0.08, 0.1),
		block(0.2, -0.28, 0.12, 0.18),
		block(0.52, -0.36, 0.1, 0.1),
		block(0.42, 0.62, 0.13, 0.34)
	)
	return colour * (1 - 0.8 * dark)
end

-- The oiled cloth in the windows that have it.
local CLOTH_RINGS, CLOTH_SIDES = 14, 48
local function Cloth(plan: Plan): Shapes.Shape?
	local b = Shapes.New(CLOTH_RINGS * CLOTH_SIDES + 1)
	for _, opening in plan.Openings do
		if opening.Cloth then
			local middle = On(plan.Seed, opening.Turn, opening.Y, 0.05)
			local out = Vector3.new(math.sin(opening.Turn), 0, -math.cos(opening.Turn))
			local side = Vector3.new(math.cos(opening.Turn), 0, math.sin(opening.Turn))
			local first = Shapes.Point(b, middle + out * 0.04, out, 0, 0, Behind(0, 0))
			for ring = 1, CLOTH_RINGS do
				local reach = ring / CLOTH_RINGS
				for step = 0, CLOTH_SIDES - 1 do
					local angle = step / CLOTH_SIDES * TAU
					local x, y = math.cos(angle) * reach, math.sin(angle) * reach
					local flat = middle + (side * x + Vector3.yAxis * y) * opening.Radius
					local at = On(plan.Seed, math.atan2(flat.X, -flat.Z), flat.Y, 0.02 + 0.04 * (1 - reach))
					Shapes.Point(b, at, out, x * 0.5, y * 0.5, Behind(x, y))
				end
			end
			for step = 0, CLOTH_SIDES - 1 do
				local after = (step + 1) % CLOTH_SIDES
				Shapes.Triangle(b, first, first + 1 + after, first + 1 + step)
				for ring = 0, CLOTH_RINGS - 2 do
					local inner, outer = first + 1 + ring * CLOTH_SIDES, first + 1 + (ring + 1) * CLOTH_SIDES
					Shapes.Triangle(b, inner + step, inner + after, outer + step)
					Shapes.Triangle(b, inner + after, outer + after, outer + step)
				end
			end
		end
	end
	return if b.Count > 0 then Paint.Finish(b, `Nest{plan.Seed}Cloth`) else nil
end

type Made = { Shell: Shapes.Shape, Room: Shapes.Shape, Hood: Shapes.Shape, Weave: Shapes.Shape, Cloth: Shapes.Shape? }
local made: { [number]: Made } = {}

export type Options = {
	-- 1 to 3: which of the three it is.
	Kind: number,
	Radius: number,
	Tall: number,
	Seed: number,
	-- 0 to 1: how much grows on it.
	Leaves: number?,
	-- Whether a lamp burns inside.
	Lit: boolean?,
}

-- Puts a nest at `at`, its foot on the ground and its first opening along -Z. `bed` is a plant bed whose frame is
-- the world's own, that all nests share. Answers the middle of the first opening, in the world.
function Nests.Place(at: CFrame, parent: Instance, bed: any, options: Options): CFrame
	local plan = PLANS[options.Kind]
	local own = made[options.Kind]
	if own == nil then
		own = { Shell = Shell(plan, false), Room = Shell(plan, true), Hood = Hood(plan), Weave = Weave(plan), Cloth = Cloth(plan) }
		made[options.Kind] = own
	end
	local scale = Vector3.new(options.Radius / WIDE, options.Tall / HIGH, options.Radius / WIDE)
	local model = Instance.new("Model")
	model.Name = "Nest"
	local sunk = at * CFrame.new(0, -0.12, 0)
	Shapes.Part("Shell", own.Shell, Nature.Material("Twigs", { Metres = 1.4, Moss = 0.3, Patches = 0.7 }), sunk, model, scale)
	Shapes.Part("Weave", own.Weave, Nature.Material("BarkRedwood", { Metres = 0.5, Along = true, Moss = 0.12, Relief = 1.1, Tint = Color3.new(1.05, 1.1, 1.05) }), sunk, model, scale)
	Shapes.Part("Hood", own.Hood, Nature.Material("Moss", { Metres = 1.3, Relief = 1.3 }), sunk, model, scale)
	local room = Shapes.Part("Room", own.Room, Nature.Material("Twigs", { Metres = 1.2, Tint = Color3.new(1.3, 1.1, 0.8) }), sunk, model, scale)
	room.CastShadow = false
	if own.Cloth then
		local cloth = Shapes.Part("Cloth", own.Cloth, Paint.Material({ Rough = 0.8, Glow = 0.8, Grain = 9, Show = 0.3 }), sunk, model, scale)
		cloth.CastShadow = false
	end
	if options.Lit then
		local lamp = Instance.new("PointLight")
		lamp.Color = Color3.new(1, 0.6, 0.24)
		lamp.Brightness = 9
		lamp.Range = options.Radius * 2.2
		lamp.Shadows = false
		lamp.Parent = room
	end
	model.Parent = parent

	local seed, much = options.Seed, options.Leaves or 1
	-- `lean` tips the plant away from the wall, in degrees; one that hangs looks away from it.
	local function put(kind: string, index: number, turn: number, y: number, out: number, size: number, lean: number?)
		local place = On(plan.Seed, turn, y, out)
		if Inside(plan.Openings, plan.Seed, place - Vector3.yAxis * (if lean then 0 else 0.35), 1.3) then
			return
		end
		local world = sunk:PointToWorldSpace(place * scale)
		local away = at:VectorToWorldSpace(Vector3.new(math.sin(turn), 0, -math.cos(turn)))
		local frame = CFrame.lookAlong(world, away)
		if lean then
			frame *= CFrame.Angles(-math.rad(lean), 0, 0) * CFrame.Angles(0, Chance(seed, index, 53) * TAU, 0)
		end
		Nature.Put(bed, kind, seed * 977 + index, frame, size)
	end
	-- Sprays of leaves on the hood, in clumps with moss between, most of them along its hem; then strands that hang
	-- out from under it, and a few low leaves about the foot.
	for index = 1, math.round(150 * much) do
		local turn = index * 2.39996 + seed
		local hem = Hem(plan, turn)
		local down = Chance(seed, index, 52) ^ 0.6
		local clump = math.noise(math.sin(turn) * 1.7 + seed * 2.3, down * 1.6, math.cos(turn) * 1.7)
		if clump > -0.16 then
			local y = HIGH * 0.82 + (hem - 0.1 - HIGH * 0.82) * down
			put(if index % 3 == 0 then "OakSpray" else "Bush", index, turn, y, 0.22, (0.62 + 0.4 * Chance(seed, index, 54)) * (0.8 + clump), 38 + 30 * Chance(seed, index, 58))
		end
	end
	for index = 1, math.round(44 * much) do
		local turn = index * 2.39996 * 1.7 + seed * 2
		put("Ivy", index + 200, turn, Hem(plan, turn) + 0.1 - 0.9 * Chance(seed, index, 55) ^ 2, 0.2, 0.75 + 0.6 * Chance(seed, index, 56))
	end
	for index = 1, math.round(14 * much) do
		put("Bush", index + 400, index / 14 * TAU + seed, 0.12, 0.2, 0.36 + 0.3 * Chance(seed, index, 57), 25)
	end
	local first = plan.Openings[1]
	local middle = sunk:PointToWorldSpace((On(plan.Seed, first.Turn, first.Y, 0) * scale))
	return CFrame.lookAlong(middle, at:VectorToWorldSpace(Vector3.new(math.sin(first.Turn), 0, -math.cos(first.Turn))))
end

return Nests
