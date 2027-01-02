--!strict
--!optimize 2
-- What grows: every plant is a foliage species, so ten thousand of them are a few draws, they lean in the
-- wind, and the renderer picks the coarser mesh and then the picture of a plant that is far away.
--
-- The engine's own plant growing makes ferns, flowers, rushes, bushes and spruces in native code. What it has
-- no form for is put together here: clover, tufts of grass, lilies, ivy, weed, boughs and sprays of leaves.

local VegetationService = game:GetService("VegetationService")

local Shapes = require(script.Parent.Shapes)
local Skins = require(script.Parent.Skins)

local Plants = {}

local Chance = Shapes.Chance

type Species = {
	Name: string,
	-- Metres from its foot to its top at scale 1.
	Variants: number,
	-- The mesh of a variant at a level, 0 the finest.
	Make: (seed: number, level: number) -> string,
	Levels: number,
	-- Where each coarser level begins, and where it is no longer drawn.
	Far: { number },
	Cull: number,
	Impostor: number?,
	Low: number,
	High: number,
	Shake: number?,
	Glow: number?,
	Shadow: boolean?,
	Rough: number?,
	CrownShade: number?,
	-- Tints from one to the other, one for each plant.
	Dark: Vector3?,
	Light: Vector3?,
}

local folder = Instance.new("Folder")
folder.Name = "Species"
folder.Parent = Skins.Store

local function Grown(name: string, base: string, changes: { [string]: { [string]: any } }): (number, number) -> string
	local recipe = VegetationService:GetRecipe(base)
	local wish: { [string]: any } = recipe
	for group, fields in changes do
		local own = table.clone(wish[group] or {})
		for field, value in fields do
			own[field] = value
		end
		wish[group] = own
	end
	wish.Name = nil
	local made = false
	return function(seed: number, level: number): string
		if not made then
			VegetationService:SetRecipe(name, wish)
			made = true
		end
		local mesh = VegetationService:CreatePlantMesh(name, { Seed = seed, Age = 1, Season = 0.4, Level = level })
		mesh.Name = `{name}{seed}L{level}`
		mesh.Parent = folder
		return mesh.ContentId
	end
end

local function Spine(from: Vector3, way: Vector3, reach: number, droop: number, steps: number): { Vector3 }
	local spine = {}
	for step = 0, steps do
		local t = step / steps
		spine[step + 1] = from + way * reach * t - Vector3.yAxis * droop * reach * t * t
	end
	return spine
end

local function Still(): (number, number, number, number)
	return 0, 0, 0, 0.5
end

local function Flat(angle: number): Vector3
	return Vector3.new(math.cos(angle), 0, math.sin(angle))
end

-- A sword fern: fronds that arch out of one crown, each a rib with a row of narrow blades on both sides.
local function Fern(seed: number, level: number): string
	local b = Shapes.New(4096)
	local fronds = ({ 15, 13, 9 })[level + 1]
	local pairs_ = ({ 28, 12, 0 })[level + 1]
	for frond = 1, fronds do
		local angle = frond * 2.39996 + seed * 1.3
		local inner = (frond - 1) / fronds
		-- The young fronds in the middle stand up, the old ones outside lie down.
		local steep = 0.55 + 0.85 * (1 - inner) + 0.25 * (Chance(seed, frond, 1) - 0.5)
		local reach = (0.72 + 0.4 * Chance(seed, frond, 2)) * (0.75 + 0.35 * inner)
		local out = Flat(angle)
		local side = Vector3.new(-out.Z, 0, out.X)
		local way = (out + Vector3.yAxis * steep).Unit
		local bow = (Chance(seed, frond, 3) - 0.5) * 0.3
		local function rib(t: number): Vector3
			return way * reach * t + side * bow * reach * t * t - Vector3.yAxis * reach * (0.62 + 0.25 * inner) * t * t * t + out * reach * 0.12 * t * t
		end
		local light = Chance(seed, frond, 4)
		local colour = Vector3.new(0.011, 0.036, 0.012):Lerp(Vector3.new(0.034, 0.08, 0.02), light * 0.7 + 0.3 * (1 - inner))
		if inner > 0.6 and Chance(seed, frond, 7) < 0.22 then
			-- An old frond, dry and brown, low down.
			colour = Vector3.new(0.034, 0.023, 0.012):Lerp(Vector3.new(0.07, 0.047, 0.023), light)
		end
		local tip = colour:Lerp(Vector3.new(0.095, 0.155, 0.04), if colour.X > colour.Y then 0.1 else 0.45)
		local phase = frond * 0.17 % 1
		if pairs_ == 0 then
			local spine = {}
			for step = 0, 4 do
				spine[step + 1] = rib(step / 4)
			end
			Shapes.Leaf(b, spine, side, 0.2, colour * 0.7, tip, 0.35, function(t)
				return t * t * reach * 0.22, 0.01 * t, phase, 1
			end)
			continue
		end
		Shapes.Leaf(b, { rib(0), rib(0.33), rib(0.66), rib(1) }, side, 0.012, colour * 0.3, tip * 0.45, 0.35, function(t)
			return t * t * reach * 0.22, 0, phase, 1
		end)
		for index = 1, pairs_ do
			local t = 0.1 + 0.9 * (index - 0.4) / pairs_
			local at = rib(t)
			local along = (rib(math.min(t + 0.04, 1)) - at).Unit
			local up = side:Cross(along).Unit
			-- Widest a third of the way out, and short again near the crown.
			local long = 0.155 * math.sin(math.clamp(t * 0.86 + 0.13, 0, 1) ^ 0.72 * math.pi) * (0.9 + 0.2 * Chance(seed, frond * 40 + index, 5))
			local wide = 0.0155 * (if level == 0 then 1 else 2.6) * (1 - 0.35 * t)
			local paint = colour:Lerp(tip, t) * math.min(0.45 + t * 1.6, 1) * (0.85 + 0.3 * Chance(seed, frond * 40 + index, 6))
			local open = 0.15 + 0.85 * math.clamp(t * 1.15, 0, 1)
			for half = -1, 1, 2 do
				local blade = (side * half + along * (0.22 + 0.5 * t) - up * 0.18).Unit
				local first = b.Count
				-- The two rows of a frond stand like a roof, no blade quite like the next. Blades that all face up
				-- would all throw a low sun at the camera at once.
				local face = (up + blade * 0.85 + along * 0.8 * (Chance(seed, frond * 80 + index * 2 + half, 9) - 0.5)).Unit
				local function point(place: Vector3, bright: number, shake: number)
					Shapes.Point(b, place, face, 0, 0)
					Shapes.Row(b, 0, paint.X * bright, paint.Y * bright, paint.Z * bright, open)
					Shapes.Row(b, 1, t * t * reach * 0.22, 0.008 * shake, phase, 1)
				end
				-- Each blade bends down along its length, and no two the same.
				local bend = 0.16 + 0.3 * Chance(seed, frond * 80 + index * 2 + half, 8)
				point(at, 0.4, 0)
				point(at + blade * long * 0.28 + along * wide * 0.6, 1.05, 0.3)
				point(at + blade * long * 0.28 - along * wide * 0.6, 0.75, 0.3)
				if level == 0 then
					local far = at + blade * long * 0.68 - up * long * bend * 0.4 + along * long * 0.04
					point(far + along * wide * 0.42, 1.15, 0.7)
					point(far - along * wide * 0.42, 0.9, 0.7)
					point(at + blade * long * 0.98 - up * long * bend + along * long * 0.12, 1.3, 1)
					Shapes.Triangle(b, first, first + 1, first + 2)
					Shapes.Triangle(b, first + 1, first + 3, first + 2)
					Shapes.Triangle(b, first + 2, first + 3, first + 4)
					Shapes.Triangle(b, first + 3, first + 5, first + 4)
				else
					point(at + blade * long - up * long * bend * 0.8, 1.25, 1)
					Shapes.Triangle(b, first, first + 1, first + 2)
					Shapes.Triangle(b, first + 1, first + 3, first + 2)
				end
			end
		end
	end
	return Shapes.Finish(b, `Fern{seed}L{level}`).Id
end

-- A cushion of clover, three leaves on each stalk, half a metre across.
local function Clover(seed: number, level: number): string
	local b = Shapes.New(2048)
	local stalks = ({ 64, 34, 14 })[level + 1]
	local larger = ({ 1, 1.35, 2.1 })[level + 1]
	for index = 1, stalks do
		local angle = index * 2.39996
		local out = math.sqrt(index / stalks) * 0.3
		local tall = (0.1 + 0.07 * Chance(seed, index, 1)) * (1.15 - out * 1.6)
		local top = Flat(angle) * out + Vector3.new((Chance(seed, index, 2) - 0.5) * 0.06, tall, (Chance(seed, index, 3) - 0.5) * 0.06)
		local size = (0.028 + 0.016 * Chance(seed, index, 4)) * larger
		local light = Chance(seed, index, 5)
		local colour = Vector3.new(0.013, 0.042, 0.014):Lerp(Vector3.new(0.04, 0.09, 0.022), light)
		local pale = colour:Lerp(Vector3.new(0.1, 0.175, 0.065), 0.35)
		local function sway(): (number, number, number, number)
			return tall * 0.25, 0.004, index * 0.13 % 1, 1
		end
		for leaf = 0, 2 do
			local turn = leaf * 2.0944 + Chance(seed, index, 6) * 6.28
			local way = Flat(turn)
			local side = Vector3.new(-way.Z, 0, way.X)
			local first = b.Count
			local lift = 0.25 + 0.35 * Chance(seed, index * 3 + leaf, 7)
			local open = math.clamp(tall * 8 - 0.35, 0.3, 1)
			local function point(along: number, across: number, up: number, paint: Vector3)
				Shapes.Point(b, top + way * along * size + side * across * size + Vector3.yAxis * up * size, (Vector3.yAxis - way * (lift + 0.35) + side * across * 0.6).Unit, along, across)
				Shapes.Row(b, 0, paint.X, paint.Y, paint.Z, open)
				Shapes.Row(b, 1, sway())
			end
			point(0, 0, 0, colour * 0.7)
			point(0.62, -0.62, lift * 0.6 + 0.12, colour)
			point(0.62, 0.62, lift * 0.6 + 0.12, colour)
			point(0.6, 0, lift * 0.6 - 0.05, pale)
			if level < 2 then
				point(1.12, -0.42, lift, colour)
				point(1.12, 0.42, lift, colour)
				point(1, 0, lift - 0.06, colour)
				Shapes.Triangle(b, first + 1, first + 4, first + 3)
				Shapes.Triangle(b, first + 4, first + 6, first + 3)
				Shapes.Triangle(b, first + 3, first + 6, first + 5)
				Shapes.Triangle(b, first + 3, first + 5, first + 2)
			end
			Shapes.Triangle(b, first, first + 1, first + 3)
			Shapes.Triangle(b, first, first + 3, first + 2)
		end
	end
	return Shapes.Finish(b, `Clover{seed}L{level}`).Id
end

-- Blades of grass from one place. `spread` metres across, `tall` metres high.
local function Grass(name: string, tall: number, spread: number, blades: number, low: Vector3, high: Vector3, bend: number, wide: number): (number, number) -> string
	return function(seed: number, level: number): string
		local b = Shapes.New(2048)
		local count = math.max(blades // ({ 1, 2, 5 })[level + 1], 6)
		local steps = ({ 4, 2, 1 })[level + 1]
		for index = 1, count do
			local angle = index * 2.39996 + seed
			local out = math.sqrt(index / count)
			local reach = tall * (0.55 + 0.5 * Chance(seed, index, 1))
			local from = Flat(angle) * out * spread * 0.5
			local over = bend * (0.4 + Chance(seed, index, 2))
			local way = (Flat(angle + (Chance(seed, index, 3) - 0.5) * 2) * (0.15 + 0.35 * out) + Vector3.yAxis).Unit
			local side = Flat(angle + 1.57 + Chance(seed, index, 4) * 2)
			local half = wide * 0.5 * ({ 1, 1.5, 2.6 })[level + 1] * (0.7 + 0.6 * Chance(seed, index, 5))
			local light = low:Lerp(high, Chance(seed, index, 6) * 0.7)
			local tip = light:Lerp(high, 0.75) * 1.25
			local normal = (way:Cross(side) + Vector3.yAxis * 0.9).Unit
			local first = b.Count
			for step = 0, steps do
				local t = step / steps
				local at = from + way * reach * t + (Flat(angle) * over * 0.8 - Vector3.yAxis * over * 0.45) * reach * t * t
				local paint = (light * 0.3):Lerp(tip, t ^ 0.8)
				for corner = -1, 1, 2 do
					if step < steps or corner == -1 then
						Shapes.Point(b, at + side * corner * half * (1 - t ^ 2.5), (normal + side * corner * 0.6).Unit, corner * 0.5 + 0.5, t)
						Shapes.Row(b, 0, paint.X, paint.Y, paint.Z, 0.35 + 0.65 * t)
						Shapes.Row(b, 1, reach * t * t * 0.7, 0.01 * t, Chance(seed, index, 7) * 0.4, 1)
					end
				end
			end
			for step = 0, steps - 1 do
				local a = first + step * 2
				Shapes.Triangle(b, a, a + 1, a + 2)
				if step < steps - 1 then
					Shapes.Triangle(b, a + 1, a + 3, a + 2)
				end
			end
		end
		return Shapes.Finish(b, `{name}{seed}L{level}`).Id
	end
end

-- A bushy yellow lily: strap leaves at the foot, stalks with open trumpets.
local function Lily(seed: number, level: number): string
	local b = Shapes.New(1024)
	local green, pale = Vector3.new(0.045, 0.1, 0.02), Vector3.new(0.12, 0.21, 0.05)
	for index = 1, if level == 0 then 14 else 7 do
		local way = (Flat(index * 2.4 + seed) + Vector3.yAxis * 1.5).Unit
		local reach = 0.3 + 0.16 * Chance(seed, index, 1)
		Shapes.Leaf(b, Spine(Vector3.zero, way, reach, 0.55, if level == 0 then 4 else 2), Vector3.new(-way.Z, 0, way.X).Unit, 0.035, green, pale, 0.35, function(t)
			return t * t * 0.16, 0.006 * t, index * 0.17 % 1, 1
		end)
	end
	for stalk = 1, if level == 2 then 2 else 4 do
		local angle = stalk * 1.9 + seed
		local tall = 0.38 + 0.2 * Chance(seed, stalk, 2)
		local top = Flat(angle) * 0.13 + Vector3.yAxis * tall
		Shapes.Tube(b, { { At = Vector3.zero, Radius = 0.004 }, { At = top * 0.55 - Flat(angle) * 0.02, Radius = 0.0035 }, { At = top, Radius = 0.003 } }, {
			Sides = 3,
			Colour = green,
			Sway = function(along)
				return (along / tall) ^ 2 * 0.2, 0, stalk * 0.21, 0.9
			end,
		})
		local face = (Flat(angle) * 0.8 + Vector3.yAxis * 0.6).Unit
		local right = face:Cross(Vector3.yAxis).Unit
		local up = right:Cross(face)
		for petal = 0, 5 do
			local turn = petal * math.pi / 3
			local out = right * math.cos(turn) + up * math.sin(turn)
			local spine = {}
			for step = 0, 3 do
				local t = step / 3
				spine[step + 1] = top + face * (t * 0.05 - t * t * 0.018) + out * (0.006 + 0.062 * t ^ 1.4)
			end
			Shapes.Leaf(b, spine, face:Cross(out).Unit, 0.034, Vector3.new(0.62, 0.3, 0.02), Vector3.new(0.9, 0.62, 0.05), 0.9, function()
				return 0.2, 0.004, stalk * 0.21, 2
			end)
		end
	end
	return Shapes.Finish(b, `Lily{seed}L{level}`).Id
end

-- A strand that hangs from its own foot, leaves on both sides: ivy off a branch or a wall.
local function Ivy(seed: number, level: number): string
	local b = Shapes.New(2048)
	local long = 1.1 + 0.5 * Chance(seed, 1, 1)
	local strands = 5
	for strand = 1, strands do
		local down = long * (0.45 + 0.55 * Chance(seed, strand, 2))
		local from = Vector3.new((strand / strands - 0.6) * 0.5, 0, (Chance(seed, strand, 3) - 0.5) * 0.12)
		local leaves = math.round(down * ({ 26, 13, 6 })[level + 1])
		for index = 0, leaves do
			local t = index / leaves
			local at = from + Vector3.new(math.sin(t * 5 + strand) * 0.05, -t * down, math.cos(t * 4 + strand * 2) * 0.05)
			local way = (Flat(index * 2.1 + strand) + Vector3.new(0, -0.7, 0)).Unit
			local size = (0.055 + 0.035 * Chance(seed, index + strand * 60, 4)) * (1 - 0.45 * t) * ({ 1, 1.4, 2 })[level + 1]
			local light = Chance(seed, index + strand * 60, 5)
			local colour = Vector3.new(0.028, 0.075, 0.016):Lerp(Vector3.new(0.1, 0.18, 0.036), light)
			Shapes.Leaf(b, Spine(at, way, size, 0.3, if level == 0 then 3 else 2), Vector3.new(-way.Z, 0, way.X).Unit, size * 0.85, colour, colour * 1.4, 0.75, function(s)
				return t * t * 0.3, 0.012 * s, strand * 0.19 % 1, 1
			end)
		end
	end
	return Shapes.Finish(b, `Ivy{seed}L{level}`).Id
end

-- Weed under water: long ribbons that sway far.
local function Weed(seed: number, level: number): string
	local b = Shapes.New(1024)
	local steps = ({ 9, 5, 3 })[level + 1]
	for index = 1, if level == 2 then 5 else 11 do
		local angle = index * 2.39996 + seed
		local tall = 0.8 + 0.9 * Chance(seed, index, 1)
		local spine = {}
		for step = 0, steps do
			local t = step / steps
			spine[step + 1] = Flat(angle) * (0.05 + 0.12 * t + 0.07 * math.sin(t * 7 + index)) + Vector3.new(0.06 * math.sin(t * 5 + index * 2), t * tall, 0)
		end
		local light = Chance(seed, index, 2)
		local colour = Vector3.new(0.03, 0.07, 0.018):Lerp(Vector3.new(0.12, 0.13, 0.03), light)
		Shapes.Leaf(b, spine, Flat(angle + 1.57), 0.05 + 0.04 * light, colour * 0.6, colour * 1.7, 0.4, function(t)
			return t * t * 0.5, 0.03 * t, index * 0.31 % 1, 1
		end)
	end
	return Shapes.Finish(b, `Weed{seed}L{level}`).Id
end

-- One conifer branch from its foot along +X: wood that sags and lifts again at its tip, side twigs at all
-- angles, and on them short fine needles. Twigs overlap, so no leaflet and no even outline can be read.
-- Lichen hangs from some. `long` is metres of branch, `pad` asks for
-- the thick bough of a whole tree, and is how wide a dark mat lies under it, in lengths.
local function Branch(b: Shapes.Builder, seed: number, level: number, at: CFrame, long: number, shade: number, wood: boolean, pad: number?)
	local bend = 0.16 + 0.2 * Chance(seed, 1, 1)
	local sideways = (Chance(seed, 2, 1) - 0.5) * 0.5
	local function stem(t: number): Vector3
		local sag = -bend * long * math.sin(t * 2.6) + 0.12 * long * t * t * t
		return Vector3.new(long * t, sag, sideways * long * t * t + 0.05 * math.sin(t * 9 + seed))
	end
	local lean = long * 0.11
	local phase = Chance(seed, 3, 1)
	if wood then
		local knots: { Shapes.Knot } = {}
		for step = 0, 5 do
			local t = step / 5
			knots[step + 1] = { At = at:PointToWorldSpace(stem(t)), Radius = long * 0.0125 * (1 - 0.85 * t) }
		end
		Shapes.Tube(b, knots, { Sides = if level == 0 then 5 else 3, Colour = Vector3.new(0.115, 0.07, 0.048), Sway = function(along)
			return (along / long) ^ 2 * lean, 0, phase, 0.9
		end })
	end
	if pad and pad > 0 then
		-- What lies behind the needles: a dark ragged mat under the branch, so that no light comes through it.
		local steps = if level < 2 then 7 elseif level == 2 then 5 else 3
		local first = b.Count
		for step = 0, steps do
			local t = 0.02 + 0.86 * step / steps
			local wide = pad * long * math.sin(math.min(t * 1.15 + 0.12, 1) * math.pi) ^ 0.7
			for half = -1, 1, 2 do
				local ragged = wide * (if (step + (half + 1) // 2) % 2 == 0 then 1.1 else 0.7) * (0.75 + 0.5 * Chance(seed, step * 2 + half, 12))
				local place = stem(t) + Vector3.new(ragged * 0.35, -0.02 - ragged * (0.3 + 0.3 * Chance(seed, step, 13)), ragged * half)
				Shapes.Point(b, at:PointToWorldSpace(place), at:VectorToWorldSpace(Vector3.new(0.2, 0.9, 0.35 * half).Unit), 0, 0)
				local tone = shade * (0.7 + 0.7 * t)
				Shapes.Row(b, 0, 0.0075 * tone, 0.0165 * tone, 0.0085 * tone, 0.35 + 0.35 * t)
				Shapes.Row(b, 1, t * t * lean, 0, phase, 1)
			end
		end
		for step = 0, steps - 1 do
			local a = first + step * 2
			Shapes.Triangle(b, a, a + 1, a + 2)
			Shapes.Triangle(b, a + 1, a + 3, a + 2)
		end
	end
	local twigs = math.round(({ 21, 21, 15, 9 })[level + 1] * (if pad then 1.35 else 1))
	for twig = 1, twigs do
		local own = seed * 41 + twig
		local t = 0.14 + 0.86 * (twig - 0.6 * Chance(own, 1, 2)) / twigs
		local from = stem(t)
		local reach = long * (0.12 + 0.2 * Chance(own, 2, 2)) * (1.25 - 0.75 * t) * (if pad then 0.85 else 1)
		local sign = if twig % 2 == 0 then 1 else -1
		-- Forward, to a side, and up or down by chance: mixed angles, not a comb.
		local way = Vector3.new(0.25 + 0.9 * Chance(own, 3, 2), (if pad then 0.4 - 0.6 * Chance(own, 4, 2) else 0.55 - 1.05 * Chance(own, 4, 2)), sign * (0.35 + 0.75 * Chance(own, 5, 2))).Unit
		local drop = 0.35 + 0.5 * Chance(own, 6, 2)
		local light = Chance(own, 7, 2)
		local colour = Vector3.new(0.007, 0.021, 0.009):Lerp(Vector3.new(0.026, 0.052, 0.015), light) * shade
		local side = way:Cross(Vector3.yAxis).Unit
		if level > 0 then
			-- From further off a twig is one flat feather: a toothed edge on both sides of its rib, each tooth
			-- a bunch of needles that points forward.
			-- As many as its length asks for, so that no tooth grows into a leaf.
			local teeth = math.clamp(math.round(reach / ({ 0.055, 0.12, 0.25 })[level]), ({ 5, 3, 2 })[level], ({ 14, 11, 6 })[level])
			local roll = (Chance(own, 1, 6) - 0.5) * 0.9
			local flat = (side * (if side.Z < 0 then -1 else 1) + Vector3.yAxis * roll).Unit
			local normal = flat:Cross(way).Unit
			normal = if normal.Y < 0 then -normal else normal
			local wide = (0.08 + math.min(reach, 0.7) * 0.27) * (0.85 + 0.4 * Chance(own, 2, 6)) * (if pad then 1.25 else 1)
			reach *= 1.12
			local first = b.Count
			local function point(place: Vector3, paint: Vector3, s: number, open: number)
				Shapes.Point(b, at:PointToWorldSpace(place), at:VectorToWorldSpace(normal), 0, 0)
				Shapes.Row(b, 0, paint.X, paint.Y, paint.Z, open)
				Shapes.Row(b, 1, t * t * lean + s * 0.02, 0.006 * s, (phase + twig * 0.05) % 1, 1)
			end
			local function rib(s: number): Vector3
				return from + way * reach * s - Vector3.yAxis * drop * reach * s * s
			end
			for tooth = 0, teeth do
				local s = tooth / teeth
				point(rib(s), colour * (0.6 + 0.6 * s), s, 0.55)
			end
			for tooth = 0, teeth - 1 do
				local s = tooth / teeth
				local long_ = wide * math.sin(math.min(s * 0.9 + 0.22, 1) * math.pi) ^ 0.6 + reach * 0.03
				for half = -1, 1, 2 do
					local uneven = 0.75 + 0.5 * Chance(own * 3 + tooth, half, 7)
					local tip = rib(s) + (flat * half + way * 0.75).Unit * long_ * uneven - Vector3.yAxis * long_ * (0.1 + 0.35 * Chance(own * 3 + tooth, half, 9))
					point(tip, colour * (1.25 + 0.7 * s) + Vector3.new(0.004, 0.007, 0) * shade, s, 0.8)
					Shapes.Triangle(b, first + tooth, first + tooth + 1, b.Count - 1)
				end
			end
			continue
		end
		local sprigs = 6
		for sprig = 1, sprigs do
			local s = sprig / sprigs
			local base = from + way * reach * s * 0.86 - Vector3.yAxis * drop * reach * s * s
			local turn = if sprig == sprigs then 0 else (if sprig % 2 == 0 then 1 else -1) * (0.5 + 0.6 * Chance(own, sprig, 3))
			local out = (way + side * turn - Vector3.yAxis * (drop * s + 0.25 * Chance(own, sprig, 4))).Unit
			local size = (0.13 + 0.11 * Chance(own, sprig, 5)) * math.clamp(long * 0.42, 0.7, 2.2)
			local across = out:Cross(Vector3.yAxis)
			across = if across.Magnitude < 0.05 then Vector3.zAxis else across.Unit
			across = (across + Vector3.yAxis * (Chance(own, sprig, 6) - 0.5) * 1.2).Unit
			local normal = across:Cross(out).Unit
			normal = if normal.Y < 0 then -normal else normal
			local tone = colour * (0.75 + 0.5 * Chance(own, sprig, 7))
			local fresh = tone * 1.7 + Vector3.new(0.006, 0.01, 0) * shade
			local function point(place: Vector3, paint: Vector3, open: number)
				Shapes.Point(b, at:PointToWorldSpace(place), at:VectorToWorldSpace(normal), 0, 0)
				Shapes.Row(b, 0, paint.X, paint.Y, paint.Z, open)
				Shapes.Row(b, 1, t * t * lean + s * 0.02, 0.006 * s, (phase + twig * 0.05) % 1, 1)
			end
			-- Needles in two ragged rows, each a thin sliver.
			for needle = 1, 9 do
				local u = needle / 9
				local spot = base + out * size * u * 0.9
				local fine = size * (0.42 - 0.2 * u) * (0.75 + 0.5 * Chance(own * 7 + sprig, needle, 8))
				for half = -1, 1, 2 do
					local tip = spot + (across * half * 0.85 + out * 0.6 + normal * (Chance(own * 7 + sprig, needle * 2 + half, 9) - 0.6) * 0.8).Unit * fine
					local first = b.Count
					point(spot - out * 0.006, tone * 0.7, 0.5)
					point(spot + out * 0.007, tone * 0.7, 0.5)
					point(tip, fresh, 0.8)
					Shapes.Triangle(b, first, first + 1, first + 2)
				end
			end
		end
		if level < 2 and twig % 6 == 1 then
			-- Lichen: grey-green threads.
			for thread = 1, 3 do
				local hang = 0.1 + 0.24 * Chance(own, thread, 10)
				local place = stem(math.clamp(t + (thread - 2) * 0.03, 0, 1))
				local first = b.Count
				for corner = 0, 2 do
					local where = place + (if corner == 2 then Vector3.new(0.02, -hang, 0.01) else Vector3.new((corner - 0.5) * 0.035, 0, 0))
					Shapes.Point(b, at:PointToWorldSpace(where), at:VectorToWorldSpace(Vector3.new(0, 0.6, 0.8)), 0, 0)
					local pale = Vector3.new(0.085, 0.105, 0.05) * shade * (if corner == 2 then 1.3 else 0.7)
					Shapes.Row(b, 0, pale.X, pale.Y, pale.Z, 0.7)
					Shapes.Row(b, 1, t * t * lean + (if corner == 2 then 0.05 else 0), 0.01, phase, 1)
				end
				Shapes.Triangle(b, first, first + 1, first + 2)
			end
		end
	end
end

local function Bough(seed: number, level: number): string
	local b = Shapes.New(8192)
	-- Two branches out of nearly one place, the shorter above the longer.
	Branch(b, seed * 3, level, CFrame.identity, 2.3, 1, true)
	Branch(b, seed * 3 + 1, level, CFrame.new(-0.1, 0.22, 0) * CFrame.Angles(0, if seed % 2 == 0 then 0.55 else -0.6, 0.16), 1.5, 1.15, true)
	return Shapes.Finish(b, `Bough{seed}L{level}`).Id
end

-- What is left of a dead branch: a bare broken spike along +X.
local function Stub(seed: number, level: number): string
	local b = Shapes.New(128)
	local long = 0.45 + 0.55 * Chance(seed, 1, 1)
	local function spike(from: Vector3, way: Vector3, reach: number, thick: number)
		local knots: { Shapes.Knot } = {}
		for step = 0, 3 do
			local t = step / 3
			knots[step + 1] = { At = from + way * reach * t + Vector3.new(0, -0.16 * reach * t * t, 0.06 * math.sin(t * 6 + seed)), Radius = thick * (1 - 0.72 * t) }
		end
		Shapes.Tube(b, knots, { Sides = if level == 0 then 6 else 3, Colour = Vector3.new(0.15, 0.08, 0.054), Sway = Still, Close = true })
		return knots[3].At
	end
	local fork = spike(Vector3.zero, Vector3.xAxis, long, 0.06)
	spike(fork, Vector3.new(0.6, 0.35, if seed % 2 == 0 then 0.7 else -0.7).Unit, long * 0.45, 0.024)
	return Shapes.Finish(b, `Stub{seed}L{level}`).Id
end

-- A whole redwood for the wood behind: a trunk and boughs from top to ground, 24 m high. Never for near by.
local function FarRedwood(seed: number, level: number): string
	local b = Shapes.New(8192)
	local rings, sides = ({ 14, 9, 6 })[level + 1], ({ 30, 16, 5 })[level + 1]
	local knots: { Shapes.Knot } = {}
	for step = 0, rings do
		local up = 24 * (step / rings) ^ 1.6
		knots[step + 1] = { At = Vector3.new(0, up - 0.4, 0), Radius = 0.62 * (1 - up / 25.5) + 0.42 * math.exp(-up * 1.1) }
	end
	-- Every second point round stands in a furrow, 1, or on a cord, 0, no two alike. The coarsest trunk has none.
	local function furrow(turn: number): number
		local step = math.round(turn * sides) % sides
		return if level == 2 then 0.5 elseif step % 2 == 1 then 0.35 + 0.9 * Chance(seed, step, 4) else 0.45 * Chance(seed, step, 4)
	end
	local function lump(turn: number, along: number, fine: number): number
		local angle = turn * 2 * math.pi
		return math.noise(math.cos(angle) * fine + seed, along * 0.2, math.sin(angle) * fine)
	end
	Shapes.Tube(b, knots, {
		Sides = sides,
		Relief = function(turn: number, along: number): number
			return 0.1 * lump(turn, along, 3) - 0.05 * furrow(turn) * math.exp(-along * 0.06)
		end,
		-- The colour carries the bark: a mesh of a plant wears no painted surface.
		Tone = function(turn: number, along: number): Vector3
			local worn = 1.2 - 0.75 * furrow(turn) + 1.5 * lump(turn, along * 2.3, 7)
			local moss = math.clamp(0.55 - along * 0.3 + 1.8 * lump(turn, along + 40, 3), 0, 0.7)
			return (Vector3.new(0.05, 0.026, 0.018) * math.max(worn, 0.3)):Lerp(Vector3.new(0.019, 0.028, 0.008) * math.max(worn, 0.4), moss)
		end,
		Sway = Still,
	})
	local count = ({ 46, 40, 34 })[level + 1]
	for index = 1, count do
		local up = 1.2 + 22.4 * ((index - 0.7 * Chance(seed, index, 1)) / count) ^ 1.05
		local high = up / 24
		-- The lowest are short and few, the longest sit a third of the way up, and the top is a spire.
		local long = (0.5 + 3.4 * math.sin(math.clamp(high * 0.9 + 0.16, 0, 1) * math.pi) ^ 0.8) * (0.6 + 0.6 * Chance(seed, index, 2)) * (if high < 0.18 then 0.55 else 1)
		local turn = CFrame.Angles(0, index * 2.39996 + seed, 0) * CFrame.Angles(0, 0, -0.12 - 0.3 * Chance(seed, index, 3) + 0.35 * high)
		Branch(b, seed * 100 + index, math.max(level + 1, 2), CFrame.new(0, up, 0) * turn, long, 0.85, false, 0)
	end
	return Shapes.Finish(b, `FarRedwood{seed}L{level}`).Id
end

-- A spruce 18 m high, boughs in layers from its spire down to the ground: long ones that sag at the foot,
-- short ones that rise at the top, each on a dark mat, so the tree is full and its shade is deep.
-- A bough for afar: one closed, ragged roof that hangs to both sides of its spine. Needles would be thinner
-- there than a pixel, and the wood behind would shine through the tree.
local function Roof(b: Shapes.Builder, seed: number, at: CFrame, long: number, shade: number)
	local phase = Chance(seed, 3, 1)
	local green = Vector3.new(0.007, 0.021, 0.009):Lerp(Vector3.new(0.026, 0.052, 0.015), 0.6 * Chance(seed, 7, 2)) * shade
	local lop = (Chance(seed, 8, 2) - 0.5) * 0.7
	local function point(t: number, side: number, drop: number, light: number): number
		local place = Vector3.new(long * t, -long * 0.2 * math.sin(t * 2.6) - drop, side)
		local index = Shapes.Point(b, at:PointToWorldSpace(place), at:VectorToWorldSpace(Vector3.new(0.35, 0.8, math.sign(side) * 0.55).Unit), 0, 0)
		Shapes.Row(b, 0, green.X * light, green.Y * light, green.Z * light, 0.45 + 0.35 * t)
		Shapes.Row(b, 1, t * t * long * 0.11, 0, phase, 1)
		return index
	end
	local spine = { point(0, 0, 0, 0.3), point(0.38, 0, 0, 0.5), point(0.74, 0, 0, 0.85), point(1.12, 0, 0.05 * long, 1.5) }
	for half = -1, 1, 2 do
		local edge: { number } = {}
		for step = 1, 3 do
			local wide = (0.14 + long * ({ 0.16, 0.27, 0.13 })[step]) * (0.55 + 0.9 * Chance(seed, step * 2 + half, 12)) * (1 + lop * half)
			edge[step] = point(({ 0.3, 0.68, 0.98 })[step] + 0.14 * (Chance(seed, step * 2 + half, 14) - 0.5), wide * half, wide * (0.6 + 0.6 * Chance(seed, step * 2 + half, 13)), ({ 0.45, 0.95, 1.2 })[step])
		end
		for step = 1, 3 do
			Shapes.Triangle(b, spine[step], edge[step], spine[step + 1])
			if step < 3 then
				Shapes.Triangle(b, edge[step], edge[step + 1], spine[step + 1])
			end
		end
	end
end

local function Spruce(seed: number, level: number): string
	local b = Shapes.New(16384)
	local knots: { Shapes.Knot } = {}
	for step = 0, 6 do
		local up = 18 * step / 6
		knots[step + 1] = { At = Vector3.new(0.05 * math.sin(step + seed), up - 0.3, 0.05 * math.cos(step * 1.3 + seed)), Radius = 0.27 * (1 - up / 18.4) + 0.12 * math.exp(-up * 1.5) }
	end
	Shapes.Tube(b, knots, { Sides = ({ 9, 6, 4, 3 })[level + 1], Colour = Vector3.new(0.045, 0.032, 0.024), Sway = Still })
	if level >= 2 then
		-- The dark within the crown.
		local core: { Shapes.Knot } = {}
		for step = 0, 3 do
			core[step + 1] = { At = Vector3.new(0, 0.9 + 15.6 * step / 3, 0), Radius = (if level == 2 then 0.45 else 0.85) * (1 - step / 3.15) }
		end
		Shapes.Tube(b, core, { Sides = 5, Colour = Vector3.new(0.006, 0.013, 0.007), Sway = Still })
	end
	local count = ({ 104, 92, 70, 92 })[level + 1]
	for index = 1, count do
		local high = ((index - 0.8 * Chance(seed, index, 1)) / count) ^ 1.12
		local up = 0.35 + 17.3 * high
		-- A ragged cone. Every eighth bough is a gap or stands out of it.
		local odd = Chance(seed, index, 2)
		local long = (0.22 + 3.5 * (1 - high) ^ 0.82) * (if odd < 0.09 then 0.45 elseif odd > 0.93 then 1.25 else 0.8 + 0.3 * Chance(seed, index, 3))
		local rise = -0.3 + 0.85 * high ^ 1.4 + 0.2 * (Chance(seed, index, 4) - 0.5)
		local place = CFrame.new(0, up, 0) * CFrame.Angles(0, index * 2.39996 + seed + 0.5 * Chance(seed, index, 5), 0) * CFrame.Angles(0, 0, rise)
		if level == 3 then
			Roof(b, seed * 200 + index, place, long, 1.55 + 0.4 * high)
		else
			Branch(b, seed * 200 + index, level + 1, place, long, 1.55 + 0.4 * high, false, if level == 2 then nil else 0.19)
			if level == 2 then
				Roof(b, seed * 200 + index, place, long * 0.95, 1.1 + 0.3 * high)
			end
		end
	end
	-- The leader.
	Branch(b, seed * 200, math.min(level + 1, 3), CFrame.new(0, 17.2, 0) * CFrame.Angles(0, 0, 1.5), 1.1, 1.4, false)
	return Shapes.Finish(b, `Spruce{seed}L{level}`).Id
end

-- A few broad leaves on stalks round one place, as of a plantain lily.
local function Broadleaf(seed: number, level: number): string
	local b = Shapes.New(1024)
	local leaves = ({ 13, 9, 6 })[level + 1]
	for index = 1, leaves do
		local angle = index * 2.39996 + seed
		local out = Flat(angle)
		local inner = index / leaves
		local way = (out * (0.45 + 0.75 * inner) + Vector3.yAxis).Unit
		local reach = 0.36 + 0.2 * Chance(seed, index, 1)
		local tone = Chance(seed, index, 2)
		local colour = Vector3.new(0.018, 0.05, 0.014):Lerp(Vector3.new(0.045, 0.098, 0.022), tone)
		local spine = Spine(Vector3.zero, way, reach, 0.75 * inner + 0.15, ({ 7, 4, 3 })[level + 1])
		Shapes.Leaf(b, spine, Vector3.new(-out.Z, 0, out.X), 0.13 + 0.07 * Chance(seed, index, 3), colour * 0.55, colour * 1.5, 0.35, function(t)
			return t * t * 0.09, 0.006 * t, index * 0.13 % 1, 1
		end)
	end
	return Shapes.Finish(b, `Broadleaf{seed}L{level}`).Id
end

-- A loose ball of leaves about a metre and a half across, for the crowns of oaks and for bushes.
local function Spray(name: string, count: number, size: number, dark: Vector3, light: Vector3): (number, number) -> string
	return function(seed: number, level: number): string
		local b = Shapes.New(4096)
		local leaves = count // ({ 1, 2, 5 })[level + 1]
		local larger = ({ 1, 1.4, 2.2 })[level + 1]
		for index = 1, leaves do
			local y = 1 - 2 * (index - 0.5) / leaves
			local way = Flat(index * 2.39996 + seed) * math.sqrt(1 - y * y) + Vector3.yAxis * y
			local out = 0.32 + 0.45 * Chance(seed, index, 1)
			local at = way * out * Vector3.new(1, 0.62, 1)
			local lean = (way * 0.6 + Flat(Chance(seed, index, 2) * 6.28) + Vector3.new(0, -0.25, 0)).Unit
			local side = lean:Cross(Vector3.yAxis).Unit
			local colour = dark:Lerp(light, Chance(seed, index, 3) * 0.7 + 0.3 * math.clamp(y * 0.5 + 0.5, 0, 1))
			Shapes.Leaf(b, Spine(at, lean, size * larger * (0.8 + 0.5 * Chance(seed, index, 4)), 0.3, if level == 0 then 3 else 2), side, size * larger * 0.6, colour, colour * 1.25, 0.45 + 0.4 * out, function(t)
				return 0.12, 0.02 * (0.4 + t), Chance(seed, index, 5), 1
			end)
		end
		return Shapes.Finish(b, `{name}{seed}L{level}`).Id
	end
end

-- A dead branch with a few twigs that lies on the ground, about a metre long.
local function Stick(seed: number, level: number): string
	local b = Shapes.New(512)
	local function branch(from: Vector3, angle: number, long: number, thick: number, depth: number, own: number)
		local knots: { Shapes.Knot } = {}
		local steps = if level == 0 then 6 else 3
		local at, heading = from, angle
		for step = 0, steps do
			local t = step / steps
			knots[step + 1] = { At = at, Radius = thick * (1 - 0.7 * t) }
			heading += (Chance(seed * 5 + own, step, 1) - 0.5) * 0.9
			at += Vector3.new(math.cos(heading), 0.12 * (Chance(seed * 5 + own, step, 2) - 0.4), math.sin(heading)) * long / steps
			at = Vector3.new(at.X, math.max(at.Y, thick * 0.4), at.Z)
		end
		local tone = 0.7 + 0.6 * Chance(seed, own, 3)
		Shapes.Tube(b, knots, { Sides = if level == 0 then 6 else 3, Colour = Vector3.new(0.085, 0.058, 0.04) * tone, Sway = Still })
		if depth < 2 then
			for child = 1, 3 - depth do
				local spot = knots[math.clamp(1 + child * (steps // 3 + 1), 2, steps)]
				local turn = heading + (if child % 2 == 0 then 0.8 else -0.7)
				branch(spot.At, turn, long * 0.42, spot.Radius * 0.7, depth + 1, own * 4 + child)
			end
		end
	end
	branch(Vector3.new(-0.5, 0.015, 0), 0, 1, 0.017, if level == 0 then 0 else 1, 1)
	return Shapes.Finish(b, `Stick{seed}L{level}`).Id
end

-- A handful of small stones half sunk in the ground.
local function Pebbles(seed: number, level: number): string
	local b = Shapes.New(512)
	local sides = ({ 8, 5 })[level + 1]
	for index = 1, if level == 0 then 16 else 8 do
		local angle = index * 2.39996 + seed
		local out = 0.34 * math.sqrt(index / 16)
		local size = 0.012 + 0.05 * Chance(seed, index, 1) ^ 4
		local at = Flat(angle) * out
		local tone = Chance(seed, index, 2)
		local colour = Vector3.new(0.045, 0.036, 0.029):Lerp(Vector3.new(0.13, 0.112, 0.092), tone)
		local long = Flat(Chance(seed, index, 3) * 6.28)
		local across = Vector3.new(-long.Z, 0, long.X)
		local first = b.Count
		for ring = 0, 2 do
			local wide, high = ({ 1, 0.86, 0.45 })[ring + 1], ({ -0.3, 0.38, 0.66 })[ring + 1]
			for side = 0, sides - 1 do
				local turn = side / sides * 6.2832
				local way = long * math.cos(turn) * 1.3 + across * math.sin(turn)
				local rough = 0.85 + 0.3 * Chance(seed * 3 + index, side, 4)
				local index_ = Shapes.Point(b, at + way * size * wide * rough + Vector3.yAxis * high * size, (way + Vector3.yAxis * (ring * 0.9 + 0.1)).Unit, 0, 0)
				local paint = colour * ({ 0.5, 0.95, 1.1 })[ring + 1]
				Shapes.Row(b, 0, paint.X, paint.Y, paint.Z, 0.6 + 0.2 * ring, index_)
				Shapes.Row(b, 1, 0, 0, 0, 0.5, index_)
			end
		end
		local top = Shapes.Point(b, at + Vector3.yAxis * size * 0.72, Vector3.yAxis, 0, 0)
		Shapes.Row(b, 0, colour.X * 1.1, colour.Y * 1.1, colour.Z * 1.1, 1)
		Shapes.Row(b, 1, 0, 0, 0, 0.5)
		for ring = 0, 1 do
			for side = 0, sides - 1 do
				local a, c = first + ring * sides + side, first + ring * sides + (side + 1) % sides
				Shapes.Triangle(b, a, a + sides, c)
				Shapes.Triangle(b, c, a + sides, c + sides)
			end
		end
		for side = 0, sides - 1 do
			Shapes.Triangle(b, first + 2 * sides + side, top, first + 2 * sides + (side + 1) % sides)
		end
	end
	return Shapes.Finish(b, `Pebbles{seed}L{level}`).Id
end

local KINDS: { [string]: Species } = {
	Stick = { Name = "Stick", Variants = 4, Levels = 2, Far = { 8 }, Cull = 45, Low = 0.5, High = 1.4, Shadow = true, Make = Stick, Rough = 0.9 },
	Pebbles = { Name = "Pebbles", Variants = 4, Levels = 2, Far = { 7 }, Cull = 35, Low = 0.7, High = 1.4, Make = Pebbles, Rough = 0.8 },
	Fern = {
		Name = "Fern", Variants = 4, Levels = 3, Far = { 7, 18 }, Cull = 110, Low = 0.8, High = 1.45, Shadow = true, Make = Fern,
		Dark = Vector3.new(0.75, 0.85, 0.8), Light = Vector3.new(1.15, 1.1, 0.95),
	},
	Clover = {
		Name = "Clover", Variants = 4, Levels = 3, Far = { 6, 16 }, Cull = 60, Low = 0.75, High = 1.35, Make = Clover,
		Dark = Vector3.new(0.7, 0.8, 0.75), Light = Vector3.new(1.15, 1.1, 0.95),
	},
	Grass = {
		Name = "Grass", Variants = 4, Levels = 3, Far = { 8, 22 }, Cull = 90, Low = 0.7, High = 1.35,
		Make = Grass("Grass", 0.36, 0.34, 46, Vector3.new(0.014, 0.038, 0.013), Vector3.new(0.066, 0.115, 0.03), 0.55, 0.009),
		Dark = Vector3.new(0.75, 0.85, 0.8), Light = Vector3.new(1.2, 1.1, 0.9),
	},
	TallGrass = {
		Name = "TallGrass", Variants = 4, Levels = 3, Far = { 9, 24 }, Cull = 100, Low = 0.7, High = 1.4, Shadow = true,
		Make = Grass("TallGrass", 0.78, 0.42, 54, Vector3.new(0.014, 0.038, 0.013), Vector3.new(0.07, 0.12, 0.032), 0.75, 0.012),
		Dark = Vector3.new(0.7, 0.85, 0.85), Light = Vector3.new(1.25, 1.1, 0.85),
	},
	Broadleaf = {
		Name = "Broadleaf", Variants = 3, Levels = 3, Far = { 8, 22 }, Cull = 80, Low = 0.75, High = 1.5, Shadow = true, Make = Broadleaf,
		Dark = Vector3.new(0.7, 0.85, 0.9), Light = Vector3.new(1.2, 1.1, 0.85),
	},
	Stub = { Name = "Stub", Variants = 4, Levels = 2, Far = { 12 }, Cull = 70, Low = 0.6, High = 1.5, Shadow = true, Make = Stub, Rough = 0.95 },
	FarRedwood = {
		Name = "FarRedwood", Variants = 3, Levels = 3, Far = { 30, 48 }, Cull = 3000, Low = 0.8, High = 1.35, Shadow = true, Make = FarRedwood,
		Dark = Vector3.new(0.8, 0.85, 0.9), Light = Vector3.new(1.15, 1.1, 1),
	},
	GoldenGrass = {
		Name = "GoldenGrass", Variants = 4, Levels = 3, Far = { 10, 26 }, Cull = 130, Low = 0.75, High = 1.4,
		Make = Grass("GoldenGrass", 0.62, 0.4, 44, Vector3.new(0.17, 0.125, 0.04), Vector3.new(0.5, 0.36, 0.14), 0.7, 0.008),
		Dark = Vector3.new(0.8, 0.85, 0.8), Light = Vector3.new(1.15, 1.05, 0.95),
	},
	Daisy = {
		Name = "Daisy", Variants = 3, Levels = 4, Far = { 8, 18, 36 }, Cull = 80, Low = 0.8, High = 1.3,
		Make = Grown("TuftDaisy", "Daisy", {}),
	},
	Poppy = {
		Name = "Poppy", Variants = 3, Levels = 4, Far = { 8, 18, 36 }, Cull = 90, Low = 0.8, High = 1.3,
		Make = Grown("TuftPoppy", "Poppy", {}),
	},
	Lupin = {
		Name = "Lupin", Variants = 3, Levels = 4, Far = { 9, 20, 42 }, Cull = 110, Low = 0.75, High = 1.25,
		Make = Grown("TuftLupin", "Lupin", {}),
	},
	Lily = { Name = "Lily", Variants = 3, Levels = 3, Far = { 9, 22 }, Cull = 80, Low = 0.8, High = 1.25, Make = Lily },
	Ivy = {
		Name = "Ivy", Variants = 3, Levels = 3, Far = { 9, 24 }, Cull = 100, Low = 0.75, High = 1.35, Make = Ivy,
		Dark = Vector3.new(0.75, 0.8, 0.8), Light = Vector3.new(1.15, 1.15, 0.95),
	},
	Reed = {
		Name = "Reed", Variants = 3, Levels = 4, Far = { 10, 25, 50 }, Cull = 140, Low = 0.7, High = 1.1,
		Make = Grown("TuftReed", "Bulrush", {}),
	},
	Weed = { Name = "Weed", Variants = 3, Levels = 3, Far = { 9, 24 }, Cull = 70, Low = 0.7, High = 1.6, Shake = 1.6, Make = Weed },
	Bush = {
		Name = "Bush", Variants = 3, Levels = 3, Far = { 10, 24 }, Cull = 160, Low = 0.7, High = 1.3, Shadow = true,
		Make = Spray("Bush", 340, 0.1, Vector3.new(0.012, 0.034, 0.011), Vector3.new(0.05, 0.095, 0.022)),
	},
	Bough = { Name = "Bough", Variants = 3, Levels = 3, Far = { 11, 26 }, Cull = 260, Low = 0.7, High = 1.5, Shadow = true, Make = Bough, Dark = Vector3.new(0.75, 0.85, 0.9), Light = Vector3.new(1.2, 1.1, 0.9) },
	OakSpray = {
		Name = "OakSpray", Variants = 4, Levels = 3, Far = { 16, 40 }, Cull = 420, Low = 0.8, High = 1.4, Shadow = true,
		Make = Spray("OakSpray", 260, 0.105, Vector3.new(0.05, 0.09, 0.016), Vector3.new(0.2, 0.27, 0.05)),
	},
	Spruce = {
		Name = "Spruce", Variants = 3, Levels = 4, Far = { 18, 45, 90 }, Cull = 3000, Low = 0.75, High = 1.3, Shadow = true, CrownShade = 0.6,
		-- Never a picture: that is painted from the finest mesh at 64 pixels, where needles vanish and poles stay.
		Impostor = -1, Make = Spruce,
		Dark = Vector3.new(0.75, 0.8, 0.85), Light = Vector3.new(1.1, 1.1, 1),
	},
}
Plants.Kinds = KINDS

local planted: { [string]: boolean } = {}

-- The species of one variant, made when it is first asked for.
local function SpeciesOf(kind: string, variant: number): string
	local plan = assert(KINDS[kind], `TuftNature has no plant "{kind}"`)
	local name = `Tuft{kind}Plant{variant}`
	if planted[name] then
		return name
	end
	planted[name] = true
	local species = Instance.new("FoliageSpecies")
	species.Name = name
	species.MeshId = plan.Make(variant, 0)
	if plan.Levels > 1 then
		species.Lod1MeshId, species.Lod1Distance = plan.Make(variant, 1), plan.Far[1]
	end
	if plan.Levels > 2 then
		species.Lod2MeshId, species.Lod2Distance = plan.Make(variant, 2), plan.Far[2]
	end
	if plan.Levels > 3 then
		species.Lod3MeshId, species.Lod3Distance = plan.Make(variant, 3), plan.Far[3]
	end
	species.CullDistance = plan.Cull
	species.ImpostorDistance = plan.Impostor or 0
	species.CastShadow = plan.Shadow == true
	-- A leaf has no gloss: seen against a low sun even a little of it is a white sheen that drowns the green
	-- light through the leaf.
	species.Roughness = plan.Rough or 1
	species.Translucency = 1
	species.WindStrength = plan.Shake or 1
	species.WindFlutter = 1
	species.CrownShade = plan.CrownShade or 0
	species.Parent = folder
	return name
end

export type Batch = { Bytes: buffer, Count: number }
export type Bed = { Field: FoliageField, Frame: CFrame, Waiting: { [string]: Batch } }

-- A bed is one foliage field that plants are put in. `Flush` hands them to the renderer.
function Plants.Bed(parent: Instance?, frame: CFrame, name: string?): Bed
	local field = Instance.new("FoliageField")
	field.Name = name or "Plants"
	field.CFrame = frame
	field.Parent = parent :: Instance
	return { Field = field, Frame = frame, Waiting = {} }
end

local BATCH = 8192

local function Send(bed: Bed, species: string, batch: Batch)
	if batch.Count == 0 then
		return
	end
	local bytes = buffer.create(batch.Count * 32)
	buffer.copy(bytes, 0, batch.Bytes, 0, batch.Count * 32)
	assert(bed.Field:AddPlants(species, bytes), `{species}: the plants were refused`)
	batch.Count = 0
end

function Plants.Flush(bed: Bed)
	for species, batch in bed.Waiting do
		Send(bed, species, batch)
	end
end

-- Puts one plant in, `at` in the bed's own space. `scale` is on top of the kind's own spread of sizes, and
-- `shade` on top of its own tint: a clump that shares one looks like a clump.
function Plants.Put(bed: Bed, kind: string, seed: number, at: CFrame, scale: number?, shade: Vector3?)
	local plan = assert(KINDS[kind], `TuftNature has no plant "{kind}"`)
	local species = SpeciesOf(kind, seed % plan.Variants + 1)
	local batch = bed.Waiting[species]
	if batch == nil then
		batch = { Bytes = buffer.create(BATCH * 32), Count = 0 }
		bed.Waiting[species] = batch
	end
	local bytes, offset = batch.Bytes, batch.Count * 32
	local place = at.Position
	buffer.writef32(bytes, offset, place.X)
	buffer.writef32(bytes, offset + 4, place.Y)
	buffer.writef32(bytes, offset + 8, place.Z)
	buffer.writef32(bytes, offset + 12, (plan.Low + (plan.High - plan.Low) * Chance(seed, 1, 61)) * (scale or 1))
	local axis, angle = at:ToAxisAngle()
	local half = math.sin(angle * 0.5) * 32767
	buffer.writei16(bytes, offset + 16, math.round(axis.X * half))
	buffer.writei16(bytes, offset + 18, math.round(axis.Y * half))
	buffer.writei16(bytes, offset + 20, math.round(axis.Z * half))
	buffer.writei16(bytes, offset + 22, math.round(math.cos(angle * 0.5) * 32767))
	local tint = Vector3.one * 0.78
	if plan.Dark and plan.Light then
		tint = plan.Dark:Lerp(plan.Light, Chance(seed, 2, 61)) * 0.8
	end
	if shade then
		tint *= shade
	end
	buffer.writeu8(bytes, offset + 24, math.clamp(math.round(tint.X * 255), 0, 255))
	buffer.writeu8(bytes, offset + 25, math.clamp(math.round(tint.Y * 255), 0, 255))
	buffer.writeu8(bytes, offset + 26, math.clamp(math.round(tint.Z * 255), 0, 255))
	buffer.writeu8(bytes, offset + 27, 255)
	buffer.writeu16(bytes, offset + 28, 65535)
	buffer.writeu16(bytes, offset + 30, math.floor(Chance(seed, 3, 61) * 65535))
	batch.Count += 1
	if batch.Count == BATCH then
		Send(bed, species, batch)
	end
end

-- One plant by itself, in a bed of its own.
function Plants.Plant(kind: string, seed: number, at: CFrame, parent: Instance?, scale: number?): FoliageField
	local bed = Plants.Bed(parent, at, kind)
	Plants.Put(bed, kind, seed, CFrame.identity, scale)
	Plants.Flush(bed)
	return bed.Field
end

return Plants
