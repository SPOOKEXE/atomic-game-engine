--!strict
--!optimize 2
-- What grows beside the road, plant by plant: how each is built and how far off its coarser meshes take over.
-- Lengths are metres. Colours are of wet leaves late in September: dull greens, straw, rust.

local Dice = require(script.Parent.Parent.RallyShared.Dice)
local Pace = require(script.Parent.Parent.RallyShared.Pace)
local Pen = require(script.Parent.Pen)

local Plants = {}

-- Olive in place of lawn green, as dark as that. Without it a mown strip shines out of the verge.
local OLIVE = true

local rgb = Pen.Colour
local GREEN = if OLIVE then rgb(92, 96, 56) else rgb(82, 100, 50)
local DEEP = if OLIVE then rgb(66, 74, 44) else rgb(56, 78, 38)
local FRESH = if OLIVE then rgb(108, 116, 64) else rgb(100, 128, 50)
local STRAW = rgb(154, 136, 92)
local OCHRE = rgb(150, 116, 60)
local SEED = rgb(126, 116, 82)
local RUST = rgb(122, 80, 52)
local AMBER = rgb(148, 118, 70)
local DARK_RUST = rgb(86, 58, 42)
local MOSS = rgb(92, 100, 44)
local SOIL = rgb(58, 46, 32)
local BARK = rgb(92, 86, 78)
local BIRCH_BARK = rgb(184, 178, 168)

local TURN = 2 * math.pi

local function Around(angle: number, out: number, up: number): Vector3
	return Vector3.new(math.cos(angle) * out, up, math.sin(angle) * out)
end

local function Between(random: Dice.Dice, low: number, high: number): number
	return low + (high - low) * random:NextNumber()
end

export type Sward = {
	Tufts: number, -- bunches in the patch
	Blades: number, -- in each of them
	Radius: number, -- of the patch
	Low: number, -- height of the shortest and the tallest bunch
	High: number,
	Wide: number, -- of a blade
	Bow: number, -- 0 stands, 1 lies down
	Straw: number, -- share of dead blades
	Green: Vector3,
	Dry: Vector3,
	Heads: number, -- seed stalks in each bunch
	Laid: number?, -- which way rain has laid it, as an angle from its own X; by chance without it
	Burnt: number?, -- how far dead blades may go to ochre
	Plume: number?, -- size of a seed head, 1 without it
	Stalk: Vector3?, -- colour of a seed stalk at its foot
	Uneven: boolean?, -- blades of every length and lean in one bunch
	Flat: boolean?, -- beaten down from its root on, a mat no higher than a hand
	Combed: boolean?, -- wind and spray have laid its blades one way, though none quite like the next
	Mixed: boolean?, -- as `Uneven`, and thin and pale at the foot: long and short, upright and lying blades in one bunch, as where salt and wheels have been at it
}

-- Grass is bunches that rain has laid over, most of them the same way.
local function Grass(seed: number, look: Sward): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	local laid = look.Laid or random:NextNumber() * TURN
	local plume = look.Plume or 1
	local uneven = look.Mixed or look.Uneven
	for tuft = 1, look.Tufts do
		local angle = TURN * (tuft + random:NextNumber()) / look.Tufts
		local middle = Around(angle, look.Radius * (if tuft == 1 then 0.1 else Between(random, 0.45, 1)), 0)
		local tall = Between(random, look.Low, look.High)
		local tone = if look.Mixed then Between(random, 0.68, 1.2) else Between(random, 0.85, 1.15)
		for _ = 1, look.Blades do
			local own = random:NextNumber() * TURN
			local root = middle + Around(own, 0.09 * math.sqrt(random:NextNumber()) * (1 + look.Radius), 0)
			local height = tall * (if uneven then 0.25 + 1.05 * random:NextNumber() ^ 1.6 else Between(random, 0.55, 1.05))
			local lay = laid + Between(random, -1.1, 1.1) * (if look.Flat then 0.4 elseif look.Mixed and not look.Combed then 2 elseif uneven then 1.3 else 1)
			local bow = look.Bow * (if look.Combed then Between(random, 0.5, 1.5) elseif uneven then Between(random, 0.15, 1.7) else Between(random, 0.5, 1.4))
			local reach = Around(own, height * Between(random, 0.12, 0.5), 0) + Around(lay, height * bow * 0.6, 0)
			local tip = root + reach + Vector3.new(0, height * math.max(1 - bow * 0.8, 0.12), 0)
			-- Beaten grass leans from its root on; other grass rises and hangs over at the top.
			local knee = root + reach * (if uneven then 0.5 else 0.28) + Vector3.new(0, height * (if uneven then 0.62 else 0.75 + 0.35 * bow), 0)
			if look.Flat then
				-- Some ends of it stand up again.
				local lifts = if random:NextNumber() < 0.14 then Between(random, 0.2, 0.45) else Between(random, 0.04, 0.16)
				tip = root + Around(lay, height * Between(random, 0.8, 1), height * lifts)
				knee = root:Lerp(tip, 0.34) + Vector3.new(0, height * Between(random, 0.14, 0.3), 0)
			end
			local dry = random:NextNumber()
			local dead = dry < look.Straw
			local high = if dead
				then look.Dry:Lerp(OCHRE, random:NextNumber() * (look.Burnt or 0.7))
				else look.Green:Lerp(look.Dry, (dry - look.Straw) ^ 2 * 0.55)
			local low = (if dead then look.Dry * 0.42 else look.Green * 0.46) * (if look.Mixed then 1.45 else 1)
			table.insert(plant.Blades, {
				Root = root,
				Knee = knee,
				Tip = tip,
				Wide = look.Wide * Between(random, 0.7, 1.25),
				Low = low * tone,
				High = high * tone,
				-- Thin grass lets the day in to its foot.
				OpenLow = if look.Mixed then 0.4 else 0.12,
				OpenHigh = 1,
				Sway = height * 0.11,
			})
		end
		for _ = 1, look.Heads do
			local own = random:NextNumber() * TURN
			local root = middle + Around(own, 0.07, 0)
			local height = tall * Between(random, 1.15, 1.6)
			local tip = root + Around(laid + Between(random, -1.4, 1.4), height * Between(random, 0.15, 0.55), height * 0.86)
			local knee = root + Vector3.new(0, height * 0.7, 0) + (tip - root) * 0.12
			table.insert(plant.Blades, {
				Root = root, Knee = knee, Tip = tip, Wide = 0.005 * math.sqrt(plume), Low = look.Stalk or GREEN, High = SEED,
				OpenLow = 0.3, OpenHigh = 1, Sway = height * 0.11,
			})
			-- A plume that hangs from the tip, and two loose grains under it.
			for grain = 1, 3 do
				local t = if grain == 1 then 0.84 else 0.66 + grain * 0.05
				local at = root:Lerp(knee, t):Lerp(knee:Lerp(tip, t), t)
				local along = if grain == 1 then (tip - at) * 1.25 + Vector3.new(0, -0.02, 0) else Around(random:NextNumber() * TURN, 0.02, 0.05) * plume
				table.insert(plant.Leaves, {
					At = at, Along = along, Side = Around(random:NextNumber() * TURN, (if grain == 1 then 0.008 else 0.005) * plume, 0), Normal = Vector3.yAxis,
					Colour = SEED:Lerp(OCHRE, random:NextNumber() * 0.5) * 0.85, Open = 0.9, Lean = height * 0.11 * t * t, Shake = 0.006,
				})
			end
		end
	end
	return plant
end

-- Flower stems that died standing, a few from one root. `umbel` ends each in an umbrella of rays, as hogweed does; without it withered leaves hang along it and
-- grey fluff sits on its top, as on willowherb.
local function Stalks(seed: number, count: number, low: number, high: number, umbel: boolean): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	for _ = 1, count do
		local height = Between(random, low, high)
		local root = Around(random:NextNumber() * TURN, 0.3 * math.sqrt(random:NextNumber()), 0)
		local tip = root + Around(random:NextNumber() * TURN, height * Between(random, 0.04, 0.26), height)
		local knee = root:Lerp(tip, 0.5) + Around(random:NextNumber() * TURN, height * 0.05, height * 0.06)
		local tone = (if umbel then rgb(98, 80, 58) else rgb(112, 70, 48)) * Between(random, 0.75, 1.2)
		local sway = height * 0.1
		local function At(t: number): Vector3
			return root:Lerp(knee, t):Lerp(knee:Lerp(tip, t), t)
		end
		local function Rib(from: Vector3, to: Vector3, wide: number, t: number)
			table.insert(plant.Blades, {
				Root = from, Knee = from:Lerp(to, 0.5) - Vector3.new(0, 0.015, 0), Tip = to, Wide = wide, Low = tone * 0.8, High = tone,
				OpenLow = 0.7, OpenHigh = 1, Sway = sway * t,
			})
		end
		local thick = if umbel then 0.009 else 0.007
		table.insert(plant.Stems, {
			Knots = { root, At(0.5), tip }, Thick = thick, Thin = thick * 0.5, Low = tone * 0.5, High = tone, Open = 0.7, Sway = sway,
		})
		if umbel then
			local function Head(at: Vector3, size: number, t: number)
				for ray = 1, 9 do
					local out = at + Around(ray * 2.4, size * math.sqrt(ray / 9), size * (0.75 - 0.35 * ray / 9))
					Rib(at, out, 0.006, t)
					table.insert(plant.Leaves, {
						At = out - Vector3.new(0.012, 0, 0), Along = Vector3.new(0.036, 0, 0), Side = Vector3.new(0, 0.004, 0.016), Normal = Vector3.yAxis,
						Colour = tone * Between(random, 0.55, 0.95), Open = 1, Lean = sway * t, Shake = 0.004,
					})
				end
			end
			Head(tip, Between(random, 0.08, 0.13), 1)
			for _ = 1, random:NextInteger(0, 2) do
				local t = Between(random, 0.5, 0.8)
				local from = At(t)
				local out = from + Around(random:NextNumber() * TURN, height * 0.13, height * 0.2)
				Rib(from, out, 0.008, t)
				Head(out, Between(random, 0.05, 0.08), t)
			end
		else
			for leaf = 1, 22 do
				local t = 0.3 + 0.42 * leaf / 22
				local ahead = Around(leaf * 2.4, 1, Between(random, -1.3, 0.1)).Unit
				local side = ahead:Cross(Vector3.yAxis).Unit
				table.insert(plant.Leaves, {
					At = At(t), Along = ahead * Between(random, 0.05, 0.1), Side = side * 0.007, Normal = (ahead * 0.5 + Vector3.yAxis).Unit,
					Colour = RUST:Lerp(AMBER, random:NextNumber()) * Between(random, 0.6, 1.1), Open = 0.5 + 0.5 * t, Lean = sway * t * t, Shake = 0.008,
				})
			end
			for tuft = 1, 14 do
				local t = 0.72 + 0.28 * tuft / 14
				local ahead = Around(tuft * 2.4, 1, Between(random, -0.2, 0.9)).Unit
				table.insert(plant.Leaves, {
					At = At(t), Along = ahead * Between(random, 0.035, 0.065), Side = ahead:Cross(Vector3.yAxis).Unit * 0.009, Normal = Vector3.yAxis,
					Colour = rgb(150, 140, 122) * Between(random, 0.7, 1.05), Open = 1, Lean = sway * t * t, Shake = 0.008,
				})
			end
		end
	end
	return plant
end

export type Fern = {
	Fronds: number,
	Stalk: number, -- bare length under the leaf
	Length: number,
	Wide: number, -- half the width of the leaf where it is widest
	Pairs: number,
	Rise: number, -- how steeply a frond stands, 0 to 1
	Colours: { Vector3 },
	Withered: number, -- share of fronds that hang down brown
}

-- Bracken and ferns: arching fronds with side ribs that get shorter to the tip.
local function Fronds(seed: number, look: Fern): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	for frond = 1, look.Fronds do
		local heading = TURN * (frond + Between(random, -0.3, 0.3)) / look.Fronds
		local ahead = Around(heading, 1, 0)
		local size = Between(random, 0.55, 1.15)
		local withered = random:NextNumber() < look.Withered
		local rise = look.Rise * Between(random, 0.6, 1.25) * (if withered then 0.5 else 1)
		local root = Around(random:NextNumber() * TURN, 0.12 * random:NextNumber(), 0)
		local stalk = look.Stalk * size
		local crook = root + ahead * (stalk * (1 - rise) * 0.8) + Vector3.new(0, stalk * rise + 0.02, 0)
		local length = look.Length * size
		local lift = ahead * length * 0.55 + Vector3.new(0, length * (if withered then 0.05 else 0.42 * rise + 0.08), 0)
		local tip = crook + ahead * length * 0.94 + Vector3.new(0, if withered then -stalk * 0.7 else length * (0.3 * rise - 0.3), 0)
		local tone = if withered then DARK_RUST else look.Colours[random:NextInteger(1, #look.Colours)]
		tone *= Between(random, 0.8, 1.15)
		local tint = look.Colours[random:NextInteger(1, #look.Colours)]
		local side = Vector3.new(-ahead.Z, Between(random, -0.55, 0.55), ahead.X).Unit
		local sway = (crook.Y + length * 0.3) * 0.12
		local function Arch(t: number): Vector3
			return crook:Lerp(crook + lift, t):Lerp((crook + lift):Lerp(tip, t), t)
		end
		table.insert(plant.Stems, {
			Knots = { root, crook, Arch(0.35), Arch(0.7), tip }, Thick = 0.0055, Thin = 0.0015,
			Low = SOIL:Lerp(OCHRE, 0.35), High = tone * 0.8, Open = 0.5, Sway = sway,
		})
		for pair = 1, look.Pairs do
			local t = (pair - 0.6) / look.Pairs
			local a, b = crook:Lerp(crook + lift, t), (crook + lift):Lerp(tip, t)
			local at = a:Lerp(b, t)
			local way = (b - a).Unit
			local normal = side:Cross(way).Unit
			normal *= if normal.Y < 0 then -1 else 1
			local reach = look.Wide * size * (1 - t) ^ 0.8 * math.min(1, 0.72 + t * 2)
			local droop = Vector3.new(0, -reach * (if withered then 0.6 else 0.18), 0)
			for hand = -1, 1, 2 do
				-- Some have broken off.
				if random:NextNumber() < 0.07 then
					continue
				end
				local out = side * (hand * reach) + way * (reach * Between(random, 0.25, 0.6)) + droop * Between(random, -0.8, 2.2)
				local gap = length / look.Pairs
				table.insert(plant.Pinnae, {
					At = at,
					Along = out * Between(random, 0.8, 1.12),
					Side = way * (gap * 0.72 + 0.003),
					Normal = (normal + Vector3.new(0, 0.5, 0) + side * (hand * 0.25)).Unit,
					Colour = tone:Lerp(tint, random:NextNumber() * 0.6 + t * 0.25) * Between(random, 0.68, 1.28),
					Open = math.clamp(0.35 + at.Y * 0.9, 0.3, 1),
					Lean = sway * (0.4 + 0.6 * t),
				})
			end
		end
	end
	return plant
end

-- Low cushions of fine sprigs over a closed body: heather, bilberry, gorse, moss. `sprig` adds one at a place on it.
local function Cushion(
	seed: number,
	count: number,
	radius: number,
	tall: number,
	body: Vector3,
	sprig: (Pen.Plant, Vector3, Vector3, number) -> ()
): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	-- Lumps, so that the outline is not one bowl.
	local lumps = {}
	for lump = 1, 6 do
		lumps[lump] = Around(random:NextNumber() * TURN, radius * Between(random, 0.1, 0.62), Between(random, 0.55, 1))
	end
	local function Rise(x: number, z: number): number
		local top = 0
		for _, lump in lumps do
			local offX, offZ = (x - lump.X) / (radius * 0.6), (z - lump.Z) / (radius * 0.6)
			top = math.max(top, lump.Y * (1 - offX * offX - offZ * offZ))
		end
		local out = math.sqrt(x * x + z * z) / radius
		return tall * math.max(top, 0.45 * (1 - out * out))
	end
	plant.Mound = {
		Radius = radius * 0.94,
		Rise = function(x: number, z: number): number
			-- Its foot is ragged, or from above it is a round dot.
			local out = math.sqrt(x * x + z * z) / radius
			return Rise(x, z) * 0.86 - tall * 0.9 * math.max(out - 0.6 + 0.8 * math.noise(x * 3.1, z * 3.1, seed + 0.5), 0)
		end,
		Low = body * 0.5,
		High = body,
		-- Far off few sprigs are left, and the body has to look like them.
		Paint = function(x: number, z: number): Vector3
			return Vector3.one * (1.3 + 1.1 * math.noise(x * 5.3, z * 5.3, seed + 3.5))
		end,
	}
	local reach = radius * 0.1
	for _ = 1, count do
		local flat = Around(random:NextNumber() * TURN, radius * math.sqrt(random:NextNumber()), 0)
		local high = Rise(flat.X, flat.Z)
		local slopeX, slopeZ = Rise(flat.X + reach, flat.Z) - Rise(flat.X - reach, flat.Z), Rise(flat.X, flat.Z + reach) - Rise(flat.X, flat.Z - reach)
		local normal = (Vector3.new(-slopeX, 2 * reach, -slopeZ).Unit + Vector3.new(0, 0.35, 0)).Unit
		local depth = Between(random, 0.75, 1)
		sprig(plant, flat + Vector3.new(0, high * depth, 0), normal, depth * math.clamp(0.45 + high / tall * 0.7, 0, 1))
	end
	return plant
end

-- The wood behind the bushes is dark and grey in the rain. Their green leaves have lost `MUTED` of their colour as well, and the
-- light goes out of them toward the ground and the inside: `FOOT` of it is left at the ground, `INSIDE` between the boughs.
-- Only the outer leaves keep it all.
local MUTED, FOOT, INSIDE = 0.42, 0.2, 0.7

-- The same leaf, as light as before and nearer to grey.
local function Mute(colour: Vector3): Vector3
	return colour:Lerp(Vector3.one * (0.2126 * colour.X + 0.7152 * colour.Y + 0.0722 * colour.Z), MUTED)
end

-- One round clump of a crown. `Light` is how light it is as a whole, among its neighbours.
type Clump = { At: Vector3, Size: Vector3, Light: number, Lean: number }

-- Clumps round a crown's middle, gaps between them, and their dark bodies. A crown reads by these from far off, where
-- its leaves are finer than a pixel.
local function Clumps(plant: Pen.Plant, count: number, middle: Vector3, half: Vector3, share: number, dark: Vector3?, ragged: number): { Clump }
	local random = plant.Random
	local clumps: { Clump } = {}
	local tall = middle.Y + half.Y
	local function Put(at: Vector3, size: Vector3, body: boolean, thick: number?, pale: number?)
		-- What stands high and to the outside sees the sky, what hangs low is under all the rest.
		local light = (0.62 + 0.5 * math.clamp(at.Y / tall, 0, 1)) * Between(random, 0.86, 1.14)
		local lean = at.Y * 0.033
		table.insert(clumps, { At = at, Size = size, Light = light, Lean = lean })
		if dark and body then
			table.insert(plant.Lumps, {
				At = at, Size = size * (thick or 0.35), Low = dark * (0.16 * INSIDE * light * (pale or 1)), High = dark * (0.4 * INSIDE * light * (pale or 1)), Open = 0.7, Lean = lean, Tissue = Pen.Leaf,
			})
		end
	end
	local gone = random:NextNumber() * TURN
	-- It leans away from there.
	local lean = Around(gone + math.pi, half.X * 0.22 * ragged, 0)
	Put(middle - Vector3.new(0, half.Y * 0.2, 0) + lean * 0.4, half * (0.62 - 0.05 * ragged), true)
	if ragged > 0 then
		-- The stem goes on up through the gaps, and leaves stand along it. Without them a crown with a gap is a ring.
		-- Each reaches well into the next, stands to another side of the stem and is narrower than the one below, and the last ends
		-- under the tip, which is loose leaves. Alike and apart they are the roofs of a pagoda from afar, where the bodies show.
		local own = Dice.new(count * 100 + math.round(tall * 10))
		for step = 1, 3 do
			local high = -0.72 + 0.41 * step + Between(own, -0.04, 0.04)
			local wide = half.X * (0.8 - 0.12 * step) * Between(own, 0.88, 1.12)
			local at = middle + Vector3.new(0, half.Y * high, 0) + lean * (0.5 + 0.5 * high) + Around(step * 2.1 + Between(own, -0.5, 0.5), half.X * Between(own, 0.14, 0.26), 0)
			Put(at, Vector3.new(wide, half.Y * (0.62 - 0.06 * step), wide * Between(own, 0.75, 1)), true, 0.5, 1.7)
		end
	end
	for index = 1, count do
		local high = 1 - 1.75 * (index - 0.5) / count
		local ring = math.sqrt(1 - high * high)
		local angle = index * 2.4 + Between(random, -0.35, 0.35)
		local out = Between(random, 0.5, 0.88) * (1 + ragged * Between(random, -0.35, 0.42))
		-- Boughs have gone on one side of it, and here and there another.
		local off = math.abs((angle - gone + math.pi) % TURN - math.pi)
		if index > 1 and high < 0.8 and random:NextNumber() < ragged * (if off < 0.8 then 0.75 else 0.16) then
			continue
		end
		local size = share * Between(random, 0.7, 1.28) * (1 - 0.22 * math.max(high, 0))
		-- The topmost stand against the sky, where a body would show.
		Put(
			middle + Vector3.new(math.cos(angle) * ring, high, math.sin(angle) * ring) * half * out + lean * (0.5 + 0.5 * high),
			Vector3.new(half.X, half.Y * 0.35 + half.X * 0.45, half.Z) * size,
			high < 0.6
		)
	end
	return clumps
end

-- A way out of a clump, and how much of the light from above falls on that side, 0 to 1.
local function OnClump(random: Dice.Dice, clump: Clump, middle: Vector3): (Vector3, number)
	local high = random:NextNumber() * 1.85 - 0.85
	local way = Around(random:NextNumber() * TURN, math.sqrt(1 - math.min(high * high, 1)), high)
	-- None on the side that is inside the crown.
	local out = clump.At - middle
	if out.Magnitude > 0.05 and way:Dot(out.Unit) < -0.3 then
		way = way - out.Unit * (2 * way:Dot(out.Unit))
	end
	return way, math.clamp(0.5 + 0.55 * way.Y, 0, 1)
end

export type Bush = {
	Stems: number,
	Clumps: number,
	Clump: number, -- size of one, as a share of the crown
	Height: number,
	Spread: number, -- radius of the crown
	Dead: number?, -- dead boughs that stick out of the crown
	Ragged: number?, -- 0 a whole crown, 1 one that storms and frost have broken
	Bare: number, -- share of the height without leaves; below zero the crown sinks into the grass
	Open: boolean?, -- one sees through it: no dark bodies, and twigs that start deep inside
	Twigs: number,
	Twig: number, -- length of one
	Leaves: number, -- on each twig
	Leaf: number, -- length of one
	Slim: number, -- width of a leaf over its length
	Splay: number, -- 0 its leaves lie along the twig, 1 they stand off it
	Rise: number, -- 1 its twigs stand up, -1 they hang
	Colours: { Vector3 },
	Shoots: number?, -- share of the upper twigs that grow out of the crown, for a broken outline
	Turning: boolean?, -- all of it is in its autumn colours
	Turned: number, -- share of leaves in the last colour
	Bark: Vector3,
	Thick: number,
}

-- Bushes and saplings: a crown of clumps, stems up into the topmost, leafy twigs out of all of them.
local function Woody(seed: number, look: Bush): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	local half = Vector3.new(look.Spread, look.Height * (1 - look.Bare) * 0.5, look.Spread)
	local middle = Vector3.new(0, look.Height - half.Y, 0)
	local clumps = Clumps(plant, look.Clumps, middle, half, look.Clump, if look.Open then nil else look.Colours[1], look.Ragged or 0)
	-- They go behind the living stems, as the far meshes keep the first few and one of those has to hold up the crown.
	local dead: { typeof(plant.Stems[1]) } = {}
	local grey = rgb(126, 118, 106)
	for bough = 1, look.Dead or 0 do
		local heading = bough * 2.4 + Between(random, -0.6, 0.6)
		local root = Around(heading, 0.02 * look.Stems, -0.05)
		local reach = look.Spread * Between(random, 0.9, 1.35)
		-- One of them has broken and hangs to the ground.
		local high = if bough == 2 then look.Height * 0.12 else look.Height * Between(random, 0.55, 1.08)
		local tip = Around(heading, reach, high)
		local knee = Around(heading + Between(random, -0.3, 0.3), reach * 0.45, look.Height * (if bough == 2 then 0.42 else 0.4))
		local own = grey * Between(random, 0.7, 1.15)
		local fork = knee:Lerp(tip, 0.5) + Around(random:NextNumber() * TURN, 0.07 * look.Spread, 0.05)
		table.insert(dead, {
			Knots = { root, knee, fork, tip }, Thick = look.Thick * 0.75, Thin = look.Thick * 0.2, Low = own * 0.6, High = own, Open = 0.9, Sway = tip.Y * 0.03,
		})
		for twig = 1, 9 do
			local t = twig / 9
			local from = if t < 0.5 then knee:Lerp(fork, t * 2) else fork:Lerp(tip, t * 2 - 1)
			local to = from + ((tip - knee).Unit * 0.7 + Around(random:NextNumber() * TURN, 0.8, Between(random, -0.2, 0.7))).Unit * look.Twig * Between(random, 0.5, 1.1)
			table.insert(plant.Blades, {
				Root = from, Knee = from:Lerp(to, 0.5) + Vector3.new(0, 0.02, 0), Tip = to, Wide = 0.008, Low = own * 0.8, High = own, OpenLow = 0.8, OpenHigh = 1, Sway = from.Y * 0.03,
			})
		end
	end
	local turned: { number } = {}
	-- The first stem goes up through the crown to its top, the others to the clumps that stand furthest from it. A clump
	-- with sky all round and no wood in it hangs in the air.
	local top = clumps[1]
	for _, clump in clumps do
		top = if clump.At.Y > top.At.Y then clump else top
	end
	local held: { Clump } = { clumps[1] }
	for index = 2, math.min(look.Stems, #clumps) do
		local furthest, most = clumps[1], -1
		for _, clump in clumps do
			local own = (clump.At - top.At).Magnitude
			for _, other in held do
				own = math.min(own, (clump.At - other.At).Magnitude)
			end
			if own > most then
				furthest, most = clump, own
			end
		end
		held[index] = furthest
	end
	for index, clump in held do
		-- They bow outward.
		local root = Around(index * 2.4, 0.03 * look.Stems, -0.05)
		local bend = root:Lerp(clump.At, 0.5) + Vector3.new(0, clump.At.Y * 0.14, 0)
		local knots = if index == 1
			then { root, bend, clump.At, top.At }
			else { root, root:Lerp(bend, 0.6), bend:Lerp(clump.At, 0.3), clump.At }
		table.insert(plant.Stems, {
			Knots = knots, Thick = look.Thick, Thin = look.Thick * (if index == 1 then 0.75 else 0.4),
			Low = look.Bark, High = look.Bark * 0.6, Open = 0.55, Sway = (if index == 1 then top else clump).Lean,
		})
	end
	table.move(dead, 1, #dead, #plant.Stems + 1, plant.Stems)
	for index in clumps do
		-- Autumn comes to one bough before the next.
		turned[index] = look.Turned * Between(random, 0, 2)
	end
	local last = #look.Colours
	-- Leaves in the shade between the bodies and the twigs, every way round. Without them one looks through the crown.
	for index = 1, if look.Open then 0 else look.Twigs * 5 do
		Pace.Spend(3.8)
		local clump = clumps[index % #clumps + 1]
		local way, lit = OnClump(random, clump, middle)
		local ahead = (Around(random:NextNumber() * TURN, 1, Between(random, -0.7, 0.7)) + way * 0.3).Unit
		local side = ahead:Cross(way + Around(random:NextNumber() * TURN, 0.7, 0)).Unit
		local size = look.Leaf * 1.2 * Between(random, 0.8, 1.25)
		table.insert(plant.Leaves, {
			At = clump.At + way * clump.Size * Between(random, 0.1, 0.74) - ahead * (size * 0.5), Along = ahead * size,
			Side = side * (size * math.max(look.Slim, 0.5) * 0.5), Normal = (way + Vector3.new(0, 0.2, 0)).Unit,
			Colour = look.Colours[random:NextInteger(1, last - 1)] * (clump.Light * INSIDE * (0.17 + 0.36 * lit) * Between(random, 0.7, 1.2)),
			Open = 0.15 + 0.4 * lit, Lean = clump.Lean, Shake = 0.006,
		})
	end
	for index = 1, look.Twigs do
		Pace.Spend(6 + 2.3 * look.Leaves)
		local number = index % #clumps + 1
		local clump = clumps[number]
		local way, lit = OnClump(random, clump, middle)
		-- A few long shoots on the upper side break the outline.
		local shoot = way.Y > 0.2 and random:NextNumber() < (look.Shoots or 0.13)
		local from, ahead
		if look.Open or shoot then
			from = clump.At + way * clump.Size * Between(random, 0.05, 0.6)
			ahead = (way + Around(random:NextNumber() * TURN, 0.45, look.Rise * 0.6 + Between(random, -0.3, 0.3))).Unit
		else
			-- They lie over the clump like shingles, their tips off it, so that leaves turn their faces out.
			from = clump.At + way * clump.Size * Between(random, 0.55, 0.86)
			ahead = Around(random:NextNumber() * TURN, 0.8, look.Rise + Between(random, -0.35, 0.35))
			ahead = (ahead - way * (ahead:Dot(way) - Between(random, 0.15, 0.75))).Unit
			from -= ahead * (look.Twig * 0.4)
		end
		local length = look.Twig * Between(random, 0.7, 1.25) * (if shoot then Between(random, 1.4, 2.3) else 1)
		local hang = Vector3.new(0, length * (if shoot then 0.12 else 0.2) * math.min(look.Rise, 0.3), 0)
		local tip = from + ahead * length + hang
		local knee = from + ahead * (length * 0.55)
		table.insert(plant.Blades, {
			Root = from, Knee = knee, Tip = tip, Wide = 0.004 + length * 0.007, Low = look.Bark * (0.45 + 0.3 * lit), High = look.Bark * (0.6 + 0.5 * lit),
			OpenLow = 0.4, OpenHigh = 0.5 + 0.5 * lit, Sway = clump.Lean,
		})
		local side = ahead:Cross(way + Around(random:NextNumber() * TURN, 0.5, 0.2))
		side = if side.Magnitude < 0.05 then ahead:Cross(Vector3.xAxis).Unit else side.Unit
		local top = side:Cross(ahead)
		top *= if top:Dot(way) < 0 then -1 else 1
		for leaf = 1, look.Leaves do
			-- Left and right by turns, the last one at the tip.
			local t = 0.2 + 0.8 * (leaf - 0.5 * random:NextNumber()) / look.Leaves
			local hand = if leaf == look.Leaves then 0 else (leaf % 2) * 2 - 1
			local own = (ahead + (side * hand + top * Between(random, -0.35, 0.6)) * look.Splay + Vector3.new(0, Between(random, -0.35, 0.05), 0)).Unit
			local across = own:Cross(top + side * Between(random, -0.6, 0.6)).Unit
			local size = look.Leaf * Between(random, 0.7, 1.2) * (1.1 - 0.35 * t)
			local colour = if random:NextNumber() < turned[number] then look.Colours[last] else look.Colours[random:NextInteger(1, last - 1)]
			-- An outer leaf seen from below has the sky behind it: it glows yellower instead of going dark.
			local glow = t * (1 - lit)
			colour = Vector3.new(colour.X * (1 + 0.32 * glow), colour.Y * (1 + 0.27 * glow), colour.Z * (1 - 0.08 * glow))
			table.insert(plant.Leaves, {
				At = from:Lerp(knee, t):Lerp(knee:Lerp(tip, t), t),
				Along = own * size,
				Side = across * (size * look.Slim * 0.5),
				-- Mostly the clump's own roundness, so that light runs over it as over one thing.
				Normal = (way + top * 0.4 + across * Between(random, -0.35, 0.35) + Vector3.new(0, 0.25, 0)).Unit,
				-- What is deep in the crown is dark, what is at the tip is young and light.
				Colour = colour * (clump.Light * (0.36 + 0.84 * lit + 0.3 * glow) * (0.68 + 0.62 * t) * Between(random, 0.85, 1.15)),
				Open = (0.22 + 0.78 * lit + 0.25 * glow) * (0.7 + 0.3 * t),
				Lean = clump.Lean,
				Shake = 0.009,
			})
		end
	end
	-- Under the crown it is dusk: what hangs near the ground goes dark, so the bush stands on its own shade. An open crown lets
	-- more of the light down.
	local foot = if look.Open then FOOT + 0.25 else FOOT
	local function Dusk(high: number): number
		return foot + (1 - foot) * math.clamp(high / (0.42 * look.Height), 0, 1)
	end
	for _, leaf in plant.Leaves do
		local dusk = Dusk(leaf.At.Y)
		leaf.Colour *= dusk
		leaf.Open *= dusk
	end
	for _, twig in plant.Blades do
		local dusk = Dusk(twig.Root.Y)
		twig.Low *= dusk
		twig.High *= dusk
		twig.OpenHigh *= dusk
	end
	return plant
end

-- Leaves that fell: flat on the ground, a few still curled up. `Strew` sinks each plant a little, so they start above it.
-- `long` stretches the patch along its own X, and rain has beaten the leaves of such a one flat.
local function Fallen(seed: number, count: number, radius: number, colours: { Vector3 }, long: number?): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	for _ = 1, count do
		local angle = random:NextNumber() * TURN
		local tilt = Around(random:NextNumber() * TURN, (if long then 0.12 else 0.35) * random:NextNumber(), 1).Unit
		local along = Around(angle, 1, 0):Cross(tilt).Unit
		local length = Between(random, 0.05, 0.095)
		local at = Around(random:NextNumber() * TURN, radius * math.sqrt(random:NextNumber()), Between(random, 0.024, if long then 0.034 else 0.06))
		table.insert(plant.Leaves, {
			At = at * Vector3.new(long or 1, 1, 1),
			Along = along * length, Side = along:Cross(tilt) * (length * Between(random, 0.26, 0.42)), Normal = tilt,
			Colour = colours[random:NextInteger(1, #colours)] * Between(random, 0.7, 1.2), Open = 0.9, Lean = 0, Shake = 0,
		})
	end
	return plant
end

-- Stones the plough and the tyres left beside the asphalt, a few large among many small.
local function Grit(seed: number): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	-- Darker than dry ones: water fills their pores and leaves a skin that mirrors the sky.
	local tones = { rgb(98, 95, 88), rgb(80, 76, 69), rgb(108, 96, 76), rgb(66, 62, 57) }
	for index = 1, 18 do
		local size = 0.11 / index ^ 0.5 * Between(random, 0.75, 1.15)
		local tone = tones[random:NextInteger(1, #tones)] * Between(random, 0.85, 1.15)
		table.insert(plant.Lumps, {
			At = Around(random:NextNumber() * TURN, 0.55 * math.sqrt(random:NextNumber()), size * 0.36),
			Size = Vector3.new(size * Between(random, 0.8, 1.25), size * Between(random, 0.6, 0.9), size), Low = tone * 0.45, High = tone,
			Open = 1.2, Lean = 0, Tissue = Pen.Wood,
		})
	end
	return plant
end

-- What rain and wheels sweep to the edge of the asphalt: a low ragged ridge of rotten leaves along its own X, with whole
-- leaves and small stones in it. From far off its brown body alone tells the gravel from the road.
local function Drift(seed: number): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	local half, long = 0.33, 2.9
	local function Rise(x: number, z: number): number
		local out = math.sqrt((x / long) ^ 2 + z * z) / half
		-- Broken: in places it lies under the gravel.
		return 0.026 + 0.1 * math.noise(x * 4.7, z * 6.1, seed + 0.5) - 0.05 * out ^ 3
	end
	plant.Mound = { Radius = half, Long = long, Rise = Rise, Low = rgb(100, 82, 60), High = rgb(108, 82, 54) }
	local colours = { rgb(134, 106, 60), rgb(118, 82, 48), rgb(98, 68, 44), rgb(80, 58, 43), rgb(106, 76, 48) }
	for _ = 1, 170 do
		-- Thick in the ridge, a few strewn to both sides.
		local spread = random:NextNumber() ^ 1.5 * 1.6
		local x = Between(random, -1, 1) * half * long
		local z = (if random:NextNumber() < 0.5 then -1 else 1) * spread * half
		local tilt = Around(random:NextNumber() * TURN, 0.45 * random:NextNumber(), 1).Unit
		local along = Around(random:NextNumber() * TURN, 1, 0):Cross(tilt).Unit
		local length = Between(random, 0.045, 0.085)
		table.insert(plant.Leaves, {
			At = Vector3.new(x, math.max(Rise(x, z), 0.022) + Between(random, 0.004, 0.022), z), Along = along * length,
			Side = along:Cross(tilt) * (length * Between(random, 0.28, 0.42)), Normal = tilt,
			Colour = colours[random:NextInteger(1, #colours)] * Between(random, 0.65, 1.1), Open = 0.9, Lean = 0, Shake = 0,
		})
	end
	for index = 1, 12 do
		local size = 0.05 / index ^ 0.4 * Between(random, 0.75, 1.2)
		local tone = rgb(92, 86, 76) * Between(random, 0.7, 1.15)
		table.insert(plant.Lumps, {
			At = Vector3.new(Between(random, -0.8, 0.8), size * 0.4 + 0.01, Between(random, -0.3, 0.3)),
			Size = Vector3.new(size * 1.2, size * 0.8, size), Low = tone * 0.45, High = tone, Open = 1.1, Lean = 0, Tissue = Pen.Wood,
		})
	end
	return plant
end

-- Dead sticks on the floor of the wood.
local function Sticks(seed: number): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	for _ = 1, 9 do
		local from = Around(random:NextNumber() * TURN, 0.6 * random:NextNumber(), 0.02)
		local way = Around(random:NextNumber() * TURN, Between(random, 0.3, 1.1), Between(random, 0, 0.22))
		local thick = Between(random, 0.004, 0.014)
		local tone = BARK * Between(random, 0.6, 1.3)
		local kink = from + way * 0.5 + Around(random:NextNumber() * TURN, 0.06, 0.03)
		table.insert(plant.Stems, { Knots = { from, kink, from + way }, Thick = thick, Thin = thick * 0.4, Low = tone, High = tone, Open = 0.7, Sway = 0 })
	end
	return plant
end

-- A bed on the floor of the wood, a stride or two wide, that runs out into the ground in bays and tongues. Its paint has
-- patches of its own, so that from above one bed is not one blot.
local function Bed(seed: number, radius: number, tall: number, dark: Vector3, light: Vector3, spots: Vector3): Pen.Plant
	local plant = Pen.New(seed)
	local function Rise(x: number, z: number): number
		local out = math.sqrt(x * x + z * z) / radius + 0.75 * math.noise(x * 1.3 / radius, z * 1.3 / radius, seed + 0.5) + 0.3 * math.noise(x * 3.9, z * 3.9, seed + 7.5)
		local whole = math.clamp((0.86 - out) * 3.2, 0, 1)
		local hump = 0.75 + 0.9 * math.noise(x * 1.9, z * 1.9, seed + 2.5) + 0.35 * math.noise(x * 5.1, z * 5.1, seed + 4.5)
		return (0.03 + tall * math.max(hump, 0.1)) * whole * (2 - whole) - 0.09 * (1 - whole)
	end
	plant.Mound = {
		Radius = radius,
		Rise = Rise,
		Low = Vector3.one,
		High = Vector3.one,
		Paint = function(x: number, z: number): Vector3
			local broad = math.clamp(0.5 + 1.3 * math.noise(x * 1.5, z * 1.5, seed + 9.5) + 0.7 * math.noise(x * 4.7, z * 4.7, seed + 11.5), 0, 1)
			local own = dark:Lerp(light, broad)
			return own:Lerp(spots, math.clamp(3.2 * math.noise(x * 2.3, z * 2.3, seed + 13.5) - 0.5, 0, 0.85))
		end,
	}
	return plant
end

-- Moss over roots and stones, dark and olive, with needles in its hollows and grass and twigs that come through it and hang
-- over its rim.
local function MossBed(seed: number, radius: number): Pen.Plant
	local plant = Bed(seed, radius, 0.13, MOSS * 0.42, MOSS:Lerp(OCHRE, 0.18) * 0.8, SOIL:Lerp(RUST, 0.25))
	local random = plant.Random
	local rise = (plant.Mound :: any).Rise
	for index = 1, 260 do
		local out = radius * (if index <= 90 then Between(random, 0.55, 0.92) else math.sqrt(random:NextNumber()) * 0.9)
		local flat = Around(random:NextNumber() * TURN, out, 0)
		local at = flat + Vector3.new(0, math.max(rise(flat.X, flat.Z), 0), 0)
		local way = Around(random:NextNumber() * TURN, 1, 0)
		local root, knee, tip, wide, tone
		if index <= 90 then
			-- Grass, most of it dead, bowed over the rim.
			local long = Between(random, 0.1, 0.27)
			root, knee, tip = at, at + way * (long * 0.3) + Vector3.new(0, long * 0.75, 0), at + way * (long * 0.85) + Vector3.new(0, long * 0.7, 0)
			wide, tone = 0.0075, (if random:NextNumber() < 0.6 then STRAW else GREEN) * Between(random, 0.5, 0.95)
		elseif index <= 240 then
			-- Needles by twos and threes.
			local long = Between(random, 0.04, 0.08)
			root, knee, tip = at - way * long + Vector3.new(0, 0.012, 0), at + Vector3.new(0, 0.026, 0), at + way * long + Vector3.new(0, 0.01, 0)
			wide, tone = 0.007, RUST * Between(random, 0.45, 0.95)
		else
			local long = Between(random, 0.12, 0.34)
			root, knee, tip = at - way * long + Vector3.new(0, 0.01, 0), at + Vector3.new(0, 0.05, 0), at + way * long + Vector3.new(0, 0.03, 0)
			wide, tone = 0.013, BARK * Between(random, 0.4, 0.9)
		end
		table.insert(plant.Blades, { Root = root, Knee = knee, Tip = tip, Wide = wide, Low = tone * 0.6, High = tone, OpenLow = 0.6, OpenHigh = 0.95, Sway = 0 })
	end
	for _ = 1, 470 do
		local flat = Around(random:NextNumber() * TURN, radius * 0.95 * math.sqrt(random:NextNumber()), 0)
		local high = rise(flat.X, flat.Z)
		if high > 0.01 then
			local at = flat + Vector3.new(0, high, 0)
			local up = Around(random:NextNumber() * TURN, 0.8, 1).Unit
			local tone = MOSS:Lerp(OCHRE, 0.25 * random:NextNumber()) * Between(random, 0.45, 1.05)
			table.insert(plant.Blades, {
				Root = at - up * 0.02, Knee = at + up * 0.014, Tip = at + up * Between(random, 0.02, 0.045), Wide = 0.015, Low = tone * 0.6, High = tone,
				OpenLow = 0.5, OpenHigh = 0.95, Sway = 0,
			})
		end
	end
	return plant
end

-- Rotten leaves and needles, almost black where they lie wet, and a few leaves of this autumn on them.
local function LitterBed(seed: number, radius: number): Pen.Plant
	local plant = Bed(seed, radius, 0.035, rgb(52, 41, 31), rgb(92, 71, 48), rgb(38, 32, 26))
	local random = plant.Random
	local rise = (plant.Mound :: any).Rise
	local colours = { rgb(116, 84, 48), rgb(96, 64, 42), rgb(76, 56, 40), rgb(134, 108, 62) }
	for _ = 1, 150 do
		local flat = Around(random:NextNumber() * TURN, radius * random:NextNumber() ^ 0.6, 0)
		local tilt = Around(random:NextNumber() * TURN, 0.3 * random:NextNumber(), 1).Unit
		local along = Around(random:NextNumber() * TURN, 1, 0):Cross(tilt).Unit
		local length = Between(random, 0.045, 0.085)
		table.insert(plant.Leaves, {
			At = flat + Vector3.new(0, math.max(rise(flat.X, flat.Z), 0.02) + Between(random, 0.004, 0.02), 0), Along = along * length,
			Side = along:Cross(tilt) * (length * Between(random, 0.28, 0.42)), Normal = tilt,
			Colour = colours[random:NextInteger(1, #colours)] * Between(random, 0.7, 1.15), Open = 0.9, Lean = 0, Shake = 0,
		})
	end
	return plant
end

-- A bough or thin trunk that came down long ago, along its own X, with what is left of its branches.
local function Deadwood(seed: number, long: number, thick: number): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	local knots = {}
	local bend = 0
	for step = 0, 5 do
		bend += Between(random, -0.09, 0.09) * long
		-- It lies on its own stumps, here on the ground and there a hand above it.
		table.insert(knots, Vector3.new((step / 5 - 0.5) * long, thick * 0.55 + Between(random, 0, 0.07), bend))
	end
	local grey = rgb(98, 90, 78)
	table.insert(plant.Stems, { Knots = knots, Thick = thick, Thin = thick * 0.45, Low = grey * 0.8, High = grey, Open = 0.85, Sway = 0 })
	for index = 1, 9 do
		local at = random:NextInteger(2, 5)
		local from = (knots[at] :: Vector3):Lerp(knots[at + 1], random:NextNumber())
		local side = if index % 2 == 0 then -1 else 1
		local reach = long * Between(random, 0.1, 0.28)
		local tip = from + Vector3.new(reach * Between(random, 0.4, 0.9), Between(random, 0, 0.22), side * reach * Between(random, 0.5, 1))
		local own = grey * Between(random, 0.6, 1.1)
		table.insert(plant.Stems, {
			Knots = { from, from:Lerp(tip, 0.5) + Around(random:NextNumber() * TURN, 0.05, 0.03), tip }, Thick = thick * Between(random, 0.22, 0.42),
			Thin = thick * 0.1, Low = own, High = own, Open = 0.8, Sway = 0,
		})
	end
	return plant
end

-- Grass that a car has driven down: it lies along its own X, pressed into the ground, with mud on it. `mat` puts old stalks
-- and mud under the blades, for soft ground; on gravel stones show between them.
local function Pressed(seed: number, mat: boolean): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	local lift = if mat then 0.05 else 0.02
	if mat then
		plant.Mound = {
			Radius = 0.78,
			-- It dips under the ground at a ragged edge.
			Rise = function(x: number, z: number): number
				local out = math.sqrt(x * x + z * z) / 0.78
				return 0.075 + 0.06 * math.noise(x * 2.7, z * 5.3, seed + 0.5) * (0.4 + out) - 0.12 * out ^ 4
			end,
			Low = SOIL * 0.85,
			High = SOIL:Lerp(STRAW, 0.08),
		}
	end
	for _ = 1, if mat then 330 else 190 do
		local root = Around(random:NextNumber() * TURN, 0.74 * math.sqrt(random:NextNumber()), lift + Between(random, 0, 0.03))
		local length = Between(random, 0.2, 0.55)
		local tip = root + Around(Between(random, -0.55, 0.55), length, Between(random, -0.01, 0.03))
		local dry = random:NextNumber()
		local high = (if dry < 0.4 then STRAW:Lerp(OCHRE, random:NextNumber() * 0.7) else GREEN:Lerp(STRAW, (dry - 0.4) * 0.5)) * Between(random, 0.55, 1.1)
		table.insert(plant.Blades, {
			Root = root, Knee = root:Lerp(tip, 0.4) + Vector3.new(0, Between(random, 0.015, 0.06), 0), Tip = tip, Wide = Between(random, 0.007, 0.013),
			Low = high:Lerp(SOIL, 0.6) * 0.7, High = high, OpenLow = 0.4, OpenHigh = 0.95, Sway = 0,
		})
	end
	return plant
end

-- A piece of a wheel's rut along its own X: wet mud with a raised lip on both sides, crumbs, and grass trodden into it.
local function Rut(seed: number): Pen.Plant
	local plant = Pen.New(seed)
	local random = plant.Random
	local half, long = 0.21, 3.1
	plant.Mound = {
		Radius = half,
		Long = long,
		Rise = function(x: number, z: number): number
			local aside, along = math.abs(z) / half, math.abs(x) / (half * long)
			local lip = 0.034 * math.exp(-((aside - 0.68) / 0.2) ^ 2) * (0.75 + 0.9 * math.noise(x * 6.1, z * 9, seed + 0.5))
			local lugs = 0.005 * math.sin(x * 46 + aside * 3)
			return 0.068 + lip + (if aside < 0.5 then lugs else 0) + 0.012 * math.noise(x * 4.3, z * 11, seed + 8.5) - 0.03 * along ^ 4
				-- Grass and crumbs break its rim, which seen from above would else be a ruled line.
				- 0.3 * math.max(aside - 0.74 + 0.55 * math.noise(x * 3.7, z * 2.1, seed + 5.5), 0)
		end,
		Low = SOIL * 0.75,
		High = SOIL * 0.5,
	}
	for _ = 1, 16 do
		local size = Between(random, 0.012, 0.034)
		local tone = SOIL * Between(random, 0.6, 1.15)
		table.insert(plant.Lumps, {
			At = Vector3.new(Between(random, -0.6, 0.6), 0.064 + size * 0.4, (if random:NextNumber() < 0.5 then -1 else 1) * Between(random, 0.12, 0.27)),
			Size = Vector3.new(size * 1.3, size * 0.8, size), Low = tone * 0.5, High = tone, Open = 0.9, Lean = 0, Tissue = Pen.Wood,
		})
	end
	for _ = 1, 34 do
		local side = if random:NextNumber() < 0.5 then -1 else 1
		local root = Vector3.new(Between(random, -0.6, 0.6), 0.07, side * Between(random, 0.1, 0.24))
		local tip = root + Around(Between(random, -0.6, 0.6), Between(random, 0.14, 0.34), 0.015)
		local high = GREEN:Lerp(STRAW, random:NextNumber()) * Between(random, 0.4, 0.8)
		table.insert(plant.Blades, {
			Root = root, Knee = root:Lerp(tip, 0.45) + Vector3.new(0, 0.04, 0), Tip = tip, Wide = 0.009, Low = SOIL * 0.6, High = high,
			OpenLow = 0.4, OpenHigh = 0.9, Sway = 0,
		})
	end
	return plant
end

-- Even the nearest blades are few and broad: finer than a pixel they break into light and dark dots.
-- The leaves here are the grains of seed heads. They hardly grow with distance, or they float over the grass as flakes.
local GRASS_LEVELS: { Pen.Level } = {
	{ Blades = 0.62, BladeWide = 1.6, Segments = 4, Leaves = 1, LeafWide = 1, Pinnae = 1, PinnaWide = 1, Teeth = 4, Stems = 1, Sides = 4, Rings = 7 },
	{ Blades = 0.38, BladeWide = 2, Segments = 2, Leaves = 0.36, LeafWide = 1.2, Pinnae = 1, PinnaWide = 1, Teeth = 1, Stems = 1, Sides = 3, Rings = 5 },
	{ Blades = 0.08, BladeWide = 5.8, Segments = 2, Leaves = 0.09, LeafWide = 1.5, Pinnae = 0.5, PinnaWide = 1.5, Teeth = 0, Stems = 0, Sides = 3, Rings = 3 },
}
-- The lawn at the road's edge: its far blades are as wide as a pixel or two, so few of them do.
local FINE_LEVELS: { Pen.Level } = {
	GRASS_LEVELS[1],
	-- Beside the car they are looked at from ten metres, and wider ones are straps.
	-- With two pieces a bowed blade is a hook.
	{ Blades = 0.42, BladeWide = 2.2, Segments = 3, Leaves = 0, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 5 },
	{ Blades = 0.14, BladeWide = 3.6, Segments = 2, Leaves = 0, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 3 },
}
-- Grass that hangs over to the road is all bow, so it has a piece more in each blade.
local HANG_LEVELS: { Pen.Level } = {
	GRASS_LEVELS[1],
	{ Blades = 0.46, BladeWide = 2, Segments = 3, Leaves = 0, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 5 },
	{ Blades = 0.16, BladeWide = 3.8, Segments = 2, Leaves = 0, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 3 },
}
-- Tall grass is known by its stalks and heads, which stand alone against the road and the haze, so more of them stay.
local TALL_LEVELS: { Pen.Level } = {
	{ Blades = 0.8, BladeWide = 1.35, Segments = 4, Leaves = 1, LeafWide = 1, Pinnae = 1, PinnaWide = 1, Teeth = 4, Stems = 1, Sides = 4, Rings = 7 },
	{ Blades = 0.42, BladeWide = 2.2, Segments = 2, Leaves = 0.55, LeafWide = 1.25, Pinnae = 1, PinnaWide = 1, Teeth = 1, Stems = 1, Sides = 3, Rings = 5 },
	{ Blades = 0.16, BladeWide = 4.2, Segments = 2, Leaves = 0.2, LeafWide = 1.7, Single = true, Pinnae = 1, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 3 },
}
-- Dead flower stems all stay to the end and get thicker, for there are only a few and nothing else holds up the heads.
local STALK_LEVELS: { Pen.Level } = {
	{ Blades = 1, BladeWide = 1, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 1, Sides = 4, Rings = 3 },
	{ Blades = 0.5, BladeWide = 1.8, Segments = 2, Leaves = 0.6, LeafWide = 1.35, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 1, StemWide = 1.35, Sides = 3, Rings = 3 },
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 0.32, LeafWide = 1.9, Single = true, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 1, StemWide = 2, Sides = 3, Rings = 3 },
}
-- Near by the leaflets of a frond are drawn one by one, then a few for each side rib, then the ribs alone.
local BRACKEN_LEVELS: { Pen.Level } = {
	{ Blades = 1, BladeWide = 1, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 1, PinnaWide = 1, Teeth = 7, Stems = 1, Sides = 3, Rings = 5 },
	{ Blades = 1, BladeWide = 1, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 0.55, PinnaWide = 1.4, Teeth = 3, Stems = 1, Sides = 3, Rings = 5 },
	{ Blades = 1, BladeWide = 1, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 0.42, PinnaWide = 2.3, Teeth = 0, Stems = 0, Sides = 3, Rings = 3 },
}
local FERN_LEVELS: { Pen.Level } = {
	{ Blades = 1, BladeWide = 1, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 1, PinnaWide = 1, Teeth = 4, Stems = 1, Sides = 3, Rings = 5 },
	{ Blades = 1, BladeWide = 1, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 1, PinnaWide = 1.4, Teeth = 0, Stems = 1, Sides = 3, Rings = 5 },
	{ Blades = 1, BladeWide = 1, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 0.34, PinnaWide = 2.75, Teeth = 0, Stems = 0, Sides = 3, Rings = 3 },
}
-- Cushions have a body that hides the ground by itself, so far off a few sprigs do.
-- Fallen leaves thin out the same way.
local CUSHION_LEVELS: { Pen.Level } = {
	{ Blades = 1, BladeWide = 1, Segments = 4, Leaves = 1, LeafWide = 1, Pinnae = 1, PinnaWide = 1, Teeth = 4, Stems = 1, Sides = 4, Rings = 7 },
	{ Blades = 0.26, BladeWide = 2.5, Segments = 2, Leaves = 0.26, LeafWide = 1.9, Pinnae = 1, PinnaWide = 1, Teeth = 0, Stems = 1, Sides = 3, Rings = 5 },
	{ Blades = 0.05, BladeWide = 5, Segments = 2, Leaves = 0.07, LeafWide = 3.3, Single = true, Pinnae = 1, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 4 },
}
local FALLEN_LEVELS: { Pen.Level } = {
	{ Blades = 1, BladeWide = 1, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 1, PinnaWide = 1, Teeth = 0, Stems = 1, Sides = 3, Rings = 5, Outline = true },
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 0.45, LeafWide = 1.5, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 5 },
	-- No leaf is larger than a hand, however far off: seen from above their size is plain beside the car.
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 0.2, LeafWide = 2.1, Single = true, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 3 },
}
-- Close by one sees twigs with leaves of their true size, 4 to 6 cm as on the trees behind; from there on fewer and larger
-- ones say the same.
local BUSH_LEVELS: { Pen.Level } = {
	-- Only the last has the bodies: in the others one looks in between the twigs, and they are smooth.
	{ Blades = 1, BladeWide = 1, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 1, PinnaWide = 1, Teeth = 0, Stems = 1, Sides = 4, Rings = 5, Lumps = 0 },
	{ Blades = 0.18, BladeWide = 2, Segments = 2, Leaves = 0.36, LeafWide = 1.9, Single = true, Pinnae = 1, PinnaWide = 1, Teeth = 0, Stems = 0.6, StemWide = 1.25, Sides = 3, Rings = 5, Lumps = 0 },
	{ Blades = 0.04, BladeWide = 5, Segments = 2, Leaves = 0.043, LeafWide = 4.4, Single = true, Pinnae = 1, PinnaWide = 1, Teeth = 0, Stems = 0.08, StemWide = 2.1, Sides = 3, Rings = 3, Lumps = 1 },
}
-- Broom and gorse stand no higher than the grass and by the hundred along a bank, so they get by with less than a bush.
local SHRUB_LEVELS: { Pen.Level } = {
	BUSH_LEVELS[1],
	{ Blades = 0.16, BladeWide = 2.1, Segments = 2, Leaves = 0.27, LeafWide = 2.15, Single = true, Pinnae = 1, PinnaWide = 1, Teeth = 0, Stems = 0.6, Sides = 3, Rings = 5, Lumps = 0 },
	{ Blades = 0.03, BladeWide = 5, Segments = 2, Leaves = 0.075, LeafWide = 3.5, Single = true, Pinnae = 1, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 3, Lumps = 1 },
}

-- A bush without a body and with few leaves is known by its twigs.
local BARE_LEVELS: { Pen.Level } = {
	BUSH_LEVELS[1],
	{ Blades = 0.5, BladeWide = 1.7, Segments = 2, Leaves = 0.6, LeafWide = 1.4, Single = true, Pinnae = 1, PinnaWide = 1, Teeth = 0, Stems = 1, Sides = 3, Rings = 5 },
	{ Blades = 0.2, BladeWide = 3.4, Segments = 2, Leaves = 0.2, LeafWide = 2.4, Single = true, Pinnae = 1, PinnaWide = 1, Teeth = 0, Stems = 0.5, Sides = 3, Rings = 3 },
}

local function Stones(share: number): Pen.Level
	return {
		Blades = 0, BladeWide = 1, Segments = 2, Leaves = 0, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 3,
		Lumps = share,
	}
end
-- The small ones go before they are finer than a pixel.
local GRIT_LEVELS: { Pen.Level } = { Stones(1), Stones(0.4), Stones(0.16) }

local CRUMB_LEVELS: { Pen.Level } = {
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 3, Outline = true, Lumps = 1 },
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 0.6, LeafWide = 1.3, Single = true, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 3, Lumps = 0.4 },
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 0.3, LeafWide = 1.8, Single = true, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 3, Lumps = 0.12 },
}

local DRIFT_LEVELS: { Pen.Level } = {
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 7, Outline = true },
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 0.4, LeafWide = 1.45, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 5, Lumps = 0.35 },
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 0.2, LeafWide = 1.8, Single = true, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 4, Lumps = 0 },
}

-- The outline of a bed is its noise read at the corners of its rings: with fewer of them it would be a wheel.
local BED_LEVELS: { Pen.Level } = {
	{ Blades = 0.8, BladeWide = 1.2, Segments = 2, Leaves = 1, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 13, Outline = true },
	{ Blades = 0.25, BladeWide = 2.2, Segments = 2, Leaves = 0.5, LeafWide = 1.4, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 10 },
	{ Blades = 0.05, BladeWide = 3.6, Segments = 2, Leaves = 0.22, LeafWide = 1.9, Single = true, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 7 },
}
local DEADWOOD_LEVELS: { Pen.Level } = {
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 0, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 1, Sides = 6, Rings = 3 },
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 0, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0.7, StemWide = 1.1, Sides = 4, Rings = 3 },
	{ Blades = 0, BladeWide = 1, Segments = 2, Leaves = 0, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0.5, StemWide = 1.25, Sides = 3, Rings = 3 },
}

local RUT_LEVELS: { Pen.Level } = {
	{ Blades = 1, BladeWide = 1, Segments = 2, Leaves = 0, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 9 },
	{ Blades = 0.4, BladeWide = 2, Segments = 2, Leaves = 0, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 6, Lumps = 0.4 },
	{ Blades = 0.1, BladeWide = 4, Segments = 2, Leaves = 0, LeafWide = 1, Pinnae = 0, PinnaWide = 1, Teeth = 0, Stems = 0, Sides = 3, Rings = 4, Lumps = 0 },
}

-- What a car does to a plant: "Floor" lies too low to mind it, "Herb" and "Wood" bend beside it and are taken away under
-- it. "Track" is what it leaves behind for good, and "Swept" the grass it leaves half up, which goes when it comes again.
export type Layer = "Floor" | "Herb" | "Wood" | "Track" | "Swept"
local BEND: { [string]: number } = { Floor = 0, Herb = 1, Wood = 0.75, Track = 0, Swept = 0 }
-- While something pushes one plant aside, the engine draws every plant of a species that can bend a second time, however
-- far off it stands. So only plants closer to the shoulder than this many metres can: they are a species of their own
-- with the same meshes. The car's middle gets some 2 metres past the shoulder and pushes 1.9 metres to each side.
Plants.Beside = 3.5
-- The name of that second species by the name of its kind, for kinds that bend.
Plants.Twin = {} :: { [string]: string }

export type Kind = {
	Name: string,
	Layer: Layer,
	Bend: number, -- how far it gives way beside the car
	Draw: () -> Pen.Plant,
	Levels: { Pen.Level },
	-- Metres at which the coarser meshes take over and where it ends, for a plant of scale one seen through a lens of 70
	-- degrees. The cockpit's lens of 42 sees as much 1.8 times as far off. `Starts` are for a picture of 1440 lines: the
	-- engine shortens them for a smaller one, by half at 720 lines.
	Starts: { number },
	Cull: number,
	Rough: number,
	Through: number, -- light through a leaf from behind
	Shade: number,
}

local kinds: { Kind } = {}
type Options = { Layer: Layer?, Bush: boolean?, Levels: { Pen.Level }?, Starts: { number }?, Cull: number?, Rough: number?, Through: number?, Stiff: boolean? }
local function Add(name: string, draw: () -> Pen.Plant, more: Options?)
	local options: Options = more or {}
	local bush = options.Bush == true
	local layer: Layer = options.Layer or (if bush then "Wood" else "Herb") :: Layer
	local bend = if options.Stiff then 0 else BEND[layer]
	if bend > 0 then
		Plants.Twin[name] = `{name}Beside`
	end
	table.insert(kinds, {
		Name = name,
		Layer = layer,
		Bend = bend,
		Draw = draw,
		Levels = options.Levels or (if bush then BUSH_LEVELS else GRASS_LEVELS),
		Starts = options.Starts or (if bush then { 11, 50 } else { 10, 32 }),
		Cull = options.Cull or (if bush then 180 else 95),
		Rough = options.Rough or 0.55,
		Through = options.Through or 0.35,
		-- The map of what crowns shade is drawn anew when a field with one changes, so nothing the car lays has any.
		Shade = if layer == "Wood" then 0.45 else 0,
	})
end

for variant = 1, 3 do
	Add(`GrassLong{variant}`, function()
		return Grass(100 + variant, {
			Tufts = 8, Blades = 34, Radius = 0.5, Low = 0.3, High = 0.98, Wide = 0.0105, Bow = 1.05, Uneven = true, Laid = 0, Straw = 0.12 + variant * 0.04,
			Green = if variant == 2 then GREEN:Lerp(FRESH, 0.35) else GREEN, Dry = STRAW, Heads = if variant == 1 then 1 else 0,
		})
	end, { Through = 0.24 })
end
for variant = 1, 2 do
	Add(`GrassStraw{variant}`, function()
		return Grass(120 + variant, {
			Tufts = 7, Blades = 36, Radius = 0.5, Low = 0.3, High = 1.05, Wide = 0.009, Bow = 1.2, Uneven = true, Laid = 0, Straw = 0.68,
			Green = GREEN, Dry = STRAW, Heads = 1,
		})
	end)
end
-- Short grass of the road's edge, at its true size. Living blades with dead ones between them; last year's straw, beaten
-- flat; and dark sodden clumps.
local EDGE_GRASS: { Sward } = {
	{
		Tufts = 9, Blades = 30, Radius = 0.46, Low = 0.13, High = 0.5, Wide = 0.0062, Bow = 1.05, Combed = true, Laid = 0, Straw = 0.48,
		Green = rgb(84, 87, 55), Dry = rgb(150, 132, 94), Heads = 0, Burnt = 0.8, Mixed = true,
	},
	{
		Tufts = 8, Blades = 32, Radius = 0.48, Low = 0.16, High = 0.5, Wide = 0.0058, Bow = 1.2, Combed = true, Laid = 0, Straw = 0.86,
		Green = rgb(88, 85, 57), Dry = rgb(156, 137, 101), Heads = 0, Burnt = 0.9, Mixed = true,
	},
	{
		Tufts = 5, Blades = 48, Radius = 0.38, Low = 0.14, High = 0.42, Wide = 0.007, Bow = 1.25, Combed = true, Laid = 0, Straw = 0.34,
		Green = rgb(72, 77, 48), Dry = rgb(112, 92, 64), Heads = 0, Burnt = 0.3, Mixed = true,
	},
}
for variant, look in EDGE_GRASS do
	Add(`GrassFine{variant}`, function()
		return Grass(140 + variant, look)
	end, { Levels = FINE_LEVELS, Starts = { 8, 24 }, Cull = 52, Stiff = true, Through = 0.18, Rough = if variant == 3 then 0.4 else 0.55 })
end
-- Long pale blades laid over to their own X, which `Strew` turns to the asphalt.
Add("GrassHang", function()
	return Grass(180, {
		Tufts = 3, Blades = 26, Radius = 0.26, Low = 0.3, High = 0.72, Wide = 0.0074, Bow = 1.1, Straw = 0.52,
		Green = rgb(88, 92, 58), Dry = rgb(160, 141, 102), Heads = 0, Laid = 0, Burnt = 0.75, Mixed = true,
	})
end, { Levels = HANG_LEVELS, Starts = { 11, 34 }, Stiff = true, Through = 0.2 })
-- Pale grass that wind and rain have laid flat, all of it to its own X.
Add("GrassLaid", function()
	return Grass(170, {
		Tufts = 6, Blades = 36, Radius = 0.42, Low = 0.5, High = 0.86, Wide = 0.0095, Bow = 1.3, Straw = 0.72, Green = rgb(104, 114, 66),
		Dry = rgb(182, 164, 118), Heads = 1, Laid = 0, Burnt = 0.55, Flat = true,
	})
end, { Stiff = true })
-- Ochre and olive grass, hip high, that leans over its own X towards the road.
for variant = 1, 2 do
	Add(`GrassLean{variant}`, function()
		return Grass(174 + variant, {
			Tufts = 3, Blades = 42, Radius = 0.28, Low = 0.55, High = 0.95, Wide = 0.0095, Bow = if variant == 1 then 0.62 else 0.85, Straw = 0.55,
			Green = rgb(102, 100, 60), Dry = rgb(162, 138, 92), Heads = 5, Laid = 0, Burnt = 0.7, Plume = 0.7, Stalk = rgb(120, 98, 62),
		})
	end, { Levels = TALL_LEVELS, Starts = { 10, 32 } })
end
-- Moor grass in one bunch, dead and pale by now, its stalks twice as high as the sward.
for variant = 1, 2 do
	Add(`GrassTall{variant}`, function()
		return Grass(190 + variant, {
			Tufts = 3, Blades = 52, Radius = 0.24, Low = 0.72, High = 1.12, Wide = 0.0085, Bow = if variant == 1 then 0.32 else 0.58, Straw = 0.88,
			Green = rgb(112, 118, 70), Dry = rgb(202, 182, 136), Heads = 11, Burnt = 0.45, Plume = 0.8, Stalk = rgb(120, 104, 66),
		})
	end, { Levels = TALL_LEVELS, Starts = { 11, 38 } })
end
Add("Hogweed", function()
	return Stalks(195, 4, 0.75, 1.4, true)
end, { Levels = STALK_LEVELS, Starts = { 12, 40 } })
Add("Willowherb", function()
	return Stalks(197, 8, 0.65, 1.3, false)
end, { Levels = STALK_LEVELS, Starts = { 12, 40 } })
Add("Rush", function()
	return Grass(160, {
		Tufts = 1, Blades = 130, Radius = 0.3, Low = 0.85, High = 0.95, Wide = 0.007, Bow = 0.3, Straw = 0.16, Green = DEEP, Dry = OCHRE, Heads = 0,
	})
end)

local BRACKEN = {
	{ RUST, AMBER, RUST * 0.8 },
	{ AMBER, AMBER * 0.85, GREEN },
	{ GREEN, FRESH * 0.9, AMBER },
}
for variant, colours in BRACKEN do
	Add(`Bracken{variant}`, function()
		return Fronds(200 + variant, {
			Fronds = 10, Stalk = 0.44, Length = 0.84, Wide = 0.37, Pairs = 13, Rise = 0.9, Colours = colours,
			Withered = if variant == 3 then 0.12 else 0.3,
		})
	end, { Levels = BRACKEN_LEVELS, Starts = { 11, 34 }, Rough = 0.55, Through = 0.3 })
end
-- Last year's, or broken by the first frost: brown, and no higher than a knee.
for variant = 1, 2 do
	Add(`BrackenDead{variant}`, function()
		return Fronds(210 + variant, {
			Fronds = 8, Stalk = 0.36, Length = 0.8, Wide = 0.3, Pairs = 12, Rise = if variant == 1 then 0.42 else 0.62,
			Colours = { RUST, DARK_RUST, RUST * 0.75, AMBER * 0.8 }, Withered = 0.6,
		})
	end, { Levels = BRACKEN_LEVELS, Starts = { 10, 28 }, Rough = 0.5, Through = 0.2, Stiff = true })
end
Add("Fern", function()
	return Fronds(220, {
		Fronds = 10, Stalk = 0.12, Length = 0.72, Wide = 0.13, Pairs = 15, Rise = 0.85, Colours = { GREEN, FRESH, DEEP }, Withered = 0.12,
	})
end, { Levels = FERN_LEVELS, Starts = { 9, 30 }, Cull = 50 })

Add("Heather", function()
	return Cushion(300, 760, 0.52, 0.36, rgb(50, 46, 34), function(plant, at, normal, depth)
		local random = plant.Random
		local up = (normal + Around(random:NextNumber() * TURN, 0.45, 0.5)).Unit
		local length = Between(random, 0.06, 0.13)
		local flower = random:NextNumber() < 0.28
		table.insert(plant.Blades, {
			Root = at - up * 0.05, Knee = at + up * length * 0.5, Tip = at + up * length, Wide = 0.013, Low = rgb(54, 48, 36),
			High = (if flower then rgb(114, 86, 84) else rgb(74, 76, 48)) * Between(random, 0.75, 1.3),
			OpenLow = 0.3, OpenHigh = 0.45 + 0.55 * depth, Sway = 0.01,
		})
	end)
end, { Levels = CUSHION_LEVELS, Starts = { 8, 24 }, Cull = 60, Stiff = true })
Add("Bilberry", function()
	local tones = { rgb(72, 88, 48), rgb(86, 100, 56), rgb(66, 80, 44), rgb(122, 72, 50) }
	return Cushion(320, 1150, 0.56, 0.3, rgb(46, 54, 30), function(plant, at, normal, depth)
		local random = plant.Random
		local ahead = Around(random:NextNumber() * TURN, 1, Between(random, -0.2, 0.7)).Unit
		local side = ahead:Cross((normal + Around(random:NextNumber() * TURN, 0.5, 0)).Unit)
		if side.Magnitude < 0.05 then
			return
		end
		local length = Between(random, 0.028, 0.052)
		local pick = if random:NextNumber() < 0.09 then 4 else random:NextInteger(1, 3)
		table.insert(plant.Leaves, {
			At = at + normal * Between(random, 0, 0.05), Along = ahead * length, Side = side.Unit * (length * 0.3), Normal = normal,
			Colour = tones[pick] * Between(random, 0.7, 1.3), Open = 0.35 + 0.65 * depth, Lean = 0.012, Shake = 0.003,
		})
	end)
end, { Levels = CUSHION_LEVELS, Starts = { 8, 24 }, Cull = 38, Stiff = true })
Add("Moss", function()
	return Cushion(360, 700, 0.6, 0.13, MOSS * 0.6, function(plant, at, normal, depth)
		local random = plant.Random
		local up = (normal + Around(random:NextNumber() * TURN, 0.8, 0.4)).Unit
		table.insert(plant.Blades, {
			Root = at - up * 0.02, Knee = at + up * 0.012, Tip = at + up * Between(random, 0.018, 0.034), Wide = 0.014, Low = MOSS * 0.5,
			High = MOSS * Between(random, 0.65, 1.3), OpenLow = 0.5, OpenHigh = 0.6 + 0.4 * depth, Sway = 0,
		})
	end)
end, { Layer = "Floor", Levels = CUSHION_LEVELS, Starts = { 7, 18 }, Cull = 30 })
for variant, radius in { 0.8, 1.15, 1.6 } do
	Add(`MossBed{variant}`, function()
		return MossBed(700 + 10 * variant, radius)
	end, { Layer = "Floor", Levels = BED_LEVELS, Starts = { 8, 22 }, Cull = 60, Rough = 0.7 })
end
for variant, radius in { 1, 1.5 } do
	Add(`LitterBed{variant}`, function()
		return LitterBed(750 + 10 * variant, radius)
	end, { Layer = "Floor", Levels = BED_LEVELS, Starts = { 9, 24 }, Cull = 60, Rough = 0.4, Through = 0.1 })
end
for variant, long in { 1.7, 2.6, 3.8 } do
	Add(`Deadwood{variant}`, function()
		return Deadwood(780 + variant, long, 0.012 + 0.014 * long)
	end, { Stiff = true, Levels = DEADWOOD_LEVELS, Starts = { 9, 26 }, Cull = 50, Rough = 0.6, Through = 0 })
end
Add("Fallen", function()
	return Fallen(380, 34, 0.6, { rgb(148, 122, 66), rgb(130, 94, 52), rgb(112, 74, 44), rgb(88, 66, 46) })
end, { Layer = "Floor", Levels = FALLEN_LEVELS, Starts = { 13, 32 }, Cull = 42, Rough = 0.24 })
-- Washed to the edge of the asphalt, dark with water and stuck to it.
Add("WetLeaves", function()
	return Fallen(385, 58, 0.24, { rgb(128, 92, 44), rgb(104, 68, 38), rgb(78, 54, 36), rgb(150, 116, 52) }, 3.4)
end, { Layer = "Floor", Levels = FALLEN_LEVELS, Starts = { 13, 32 }, Cull = 40, Rough = 0.16, Through = 0.1 })
-- Small stones and leaves that lie loose on the outer edge of the asphalt.
Add("Crumbs", function()
	local plant = Fallen(388, 13, 0.24, { rgb(136, 100, 48), rgb(104, 70, 40), rgb(82, 58, 38) }, 2.4)
	local random = plant.Random
	for index = 1, 26 do
		local size = 0.05 / index ^ 0.35 * Between(random, 0.7, 1.2)
		local tone = rgb(108, 100, 84) * Between(random, 0.6, 1.25)
		table.insert(plant.Lumps, {
			At = Around(random:NextNumber() * TURN, 0.26 * math.sqrt(random:NextNumber()), 0) * Vector3.new(2.4, 1, 1) + Vector3.new(0, 0.018 + size * 0.3, 0),
			Size = Vector3.new(size * Between(random, 0.8, 1.3), size * 0.7, size), Low = tone * 0.5, High = tone, Open = 1.1, Lean = 0, Tissue = Pen.Wood,
		})
	end
	return plant
end, { Layer = "Floor", Levels = CRUMB_LEVELS, Starts = { 12, 28 }, Cull = 40, Rough = 0.22, Through = 0 })
Add("Grit", function()
	return Grit(420)
end, { Layer = "Floor", Levels = GRIT_LEVELS, Starts = { 13, 32 }, Cull = 42, Rough = 0.17, Through = 0 })
Add("Drift", function()
	return Drift(430)
end, { Layer = "Floor", Levels = DRIFT_LEVELS, Starts = { 12, 34 }, Cull = 90, Rough = 0.3, Through = 0.1 })
Add("Sticks", function()
	return Sticks(400)
end, { Layer = "Floor", Bush = true, Starts = { 9, 18 }, Cull = 28, Rough = 0.7 })
for variant = 1, 2 do
	-- The first for gravel, the second for soft ground.
	Add(`Pressed{variant}`, function()
		return Pressed(440 + variant, variant == 2)
	end, { Layer = "Track", Starts = { 9, 24 }, Cull = 90, Rough = 0.4 })
	-- Beside the sill, bowed out over its own X.
	Add(`Bowed{variant}`, function()
		return Grass(480 + variant, {
			Tufts = 2, Blades = 46, Radius = 0.15, Low = 0.4, High = 0.62, Wide = 0.0095, Bow = 0.8, Straw = 0.3, Green = GREEN, Dry = STRAW, Heads = 0,
			Laid = 0,
		})
	end, { Layer = "Swept", Starts = { 9, 24 }, Cull = 70 })
	-- Between the wheels the floor only strokes it down.
	Add(`Stroked{variant}`, function()
		return Grass(490 + variant, {
			Tufts = 6, Blades = 34, Radius = 0.36, Low = 0.26, High = 0.46, Wide = 0.0095, Bow = 1.15, Straw = 0.36, Green = GREEN, Dry = STRAW, Heads = 0,
			Laid = 0,
		})
	end, { Layer = "Swept", Starts = { 9, 24 }, Cull = 70 })
	Add(`Rut{variant}`, function()
		return Rut(460 + variant)
	end, { Layer = "Track", Levels = RUT_LEVELS, Starts = { 9, 22 }, Cull = 110, Rough = 0.24, Through = 0 })
end

-- How far a bush of scale one reaches from its middle. `Strew` keeps crowns off the road by it.
Plants.Reach = {} :: { [string]: number }
-- And how high it stands.
Plants.Tall = {} :: { [string]: number }
-- `low` is for shrubs no higher than the grass. The last colour, that of the boughs that have turned, is never muted: they and the
-- two kinds with `Turning` are the only warm spots at the edge of the wood.
local function AddBush(name: string, seed: number, look: Bush, low: boolean?)
	Plants.Reach[name] = look.Spread + look.Twig * 0.5
	Plants.Tall[name] = look.Height
	if not look.Turning then
		for index = 1, #look.Colours - 1 do
			look.Colours[index] = Mute(look.Colours[index])
		end
	end
	Add(name, function()
		return Woody(seed, look)
	end, {
		Bush = true,
		Levels = if look.Open then BARE_LEVELS elseif low then SHRUB_LEVELS else nil,
		Starts = if low then { 10, 25 } else nil,
		Cull = if low then 85 else nil,
	})
end

local WILLOW, WILLOW_PALE, YELLOW = rgb(88, 104, 62), rgb(108, 120, 82), rgb(142, 124, 72)
AddBush("Willow", 500, {
	Stems = 6, Clumps = 12, Clump = 0.42, Height = 2.6, Spread = 1.4, Bare = 0.08, Dead = 3, Ragged = 0.9, Twigs = 1080, Twig = 0.4, Leaves = 18, Leaf = 0.06, Slim = 0.48,
	Shoots = 0.24, Splay = 0.9, Rise = 0.3, Colours = { WILLOW, WILLOW_PALE, WILLOW * 0.85, YELLOW }, Turned = 0.12, Bark = BARK, Thick = 0.026,
})
AddBush("Alder", 520, {
	Stems = 4, Clumps = 13, Clump = 0.4, Height = 3.2, Spread = 1.3, Bare = 0.08, Dead = 3, Ragged = 0.8, Twigs = 1100, Twig = 0.38, Leaves = 16, Leaf = 0.056, Slim = 0.76,
	Shoots = 0.24, Splay = 1, Rise = 0.2, Colours = { rgb(64, 78, 46), rgb(74, 92, 52), rgb(58, 70, 42), rgb(128, 112, 56) }, Turned = 0.07, Bark = BARK * 0.7,
	Thick = 0.036,
})
-- A young one has dark bark still. A pale stem would be lost in the haze behind it, and the crown would hang in the air.
AddBush("Birch", 547, {
	Stems = 2, Clumps = 15, Clump = 0.42, Height = 4.1, Spread = 1.15, Bare = 0.05, Dead = 2, Ragged = 0.4, Twigs = 1000, Twig = 0.42, Leaves = 18, Leaf = 0.05, Slim = 0.74,
	Shoots = 0.2, Splay = 0.9, Rise = -0.4, Colours = { rgb(92, 106, 60), rgb(102, 112, 62), rgb(120, 118, 66), rgb(146, 124, 68) }, Turned = 0.16,
	Bark = rgb(74, 62, 54), Thick = 0.058,
})
AddBush("Rowan", 560, {
	Stems = 4, Clumps = 11, Clump = 0.43, Height = 2.5, Spread = 1.1, Bare = 0.04, Dead = 3, Ragged = 0.9, Twigs = 860, Twig = 0.34, Leaves = 23, Leaf = 0.05, Slim = 0.42,
	Splay = 1.1, Rise = 0.1, Colours = { rgb(132, 80, 48), rgb(142, 96, 54), rgb(112, 66, 46), rgb(104, 104, 60) }, Turned = 0.3, Turning = true, Bark = BARK,
	Thick = 0.036,
})
-- Most of its leaves are down already.
AddBush("Bare", 570, {
	Stems = 8, Clumps = 11, Clump = 0.5, Height = 2.9, Spread = 1.2, Bare = 0.08, Open = true, Twigs = 1100, Twig = 0.55, Leaves = 4, Leaf = 0.056,
	Slim = 0.55, Splay = 0.9, Rise = 0.6, Colours = { rgb(116, 112, 62), rgb(134, 116, 62), rgb(126, 94, 54), rgb(150, 124, 66) }, Turned = 0.3, Turning = true,
	Bark = rgb(112, 98, 86), Thick = 0.022,
})
-- Undergrowth of the wood's edge, dull as the trees behind it. In the shade it grows long and thin: one sees through each
-- crown, and no two sides of it are alike.
AddBush("Sallow", 620, {
	Stems = 6, Clumps = 9, Clump = 0.42, Height = 2.1, Spread = 1.15, Bare = 0.12, Open = true, Twigs = 430, Twig = 0.52, Leaves = 11, Leaf = 0.072,
	Slim = 0.46, Splay = 0.9, Rise = 0.5, Colours = { rgb(100, 113, 84), rgb(116, 129, 99), rgb(86, 99, 70), rgb(140, 122, 78) }, Turned = 0.14,
	Bark = BARK * 0.9, Thick = 0.018,
})
AddBush("Hazel", 640, {
	Stems = 5, Clumps = 8, Clump = 0.46, Height = 2.4, Spread = 1.25, Bare = 0.2, Open = true, Twigs = 350, Twig = 0.55, Leaves = 10, Leaf = 0.086,
	Slim = 0.78, Splay = 1, Rise = 0.25, Colours = { rgb(95, 110, 67), rgb(107, 121, 77), rgb(81, 95, 59), rgb(145, 118, 66) }, Turned = 0.2,
	Bark = BARK * 0.85, Thick = 0.02,
})
AddBush("Sapling", 660, {
	Stems = 2, Clumps = 10, Clump = 0.4, Height = 3.4, Spread = 0.85, Bare = 0.22, Open = true, Twigs = 390, Twig = 0.5, Leaves = 11, Leaf = 0.06,
	Slim = 0.76, Splay = 0.95, Rise = 0.05, Colours = { rgb(104, 118, 72), rgb(118, 129, 80), rgb(130, 129, 77), rgb(160, 134, 74) }, Turned = 0.22,
	Bark = BIRCH_BARK * 0.6, Thick = 0.024,
})
AddBush("Broom", 580, {
	Stems = 4, Clumps = 9, Clump = 0.42, Height = 1.45, Spread = 0.85, Bare = -0.05, Dead = 3, Ragged = 1, Twigs = 640, Twig = 0.34, Leaves = 17, Leaf = 0.044, Slim = 0.36,
	Shoots = 0.36, Splay = 0.55, Rise = 0.8, Colours = { rgb(70, 84, 50), rgb(84, 100, 58), rgb(76, 90, 56), OCHRE }, Turned = 0.05, Bark = rgb(74, 84, 54),
	Thick = 0.01,
}, true)
AddBush("Gorse", 600, {
	Stems = 4, Clumps = 8, Clump = 0.44, Height = 1.05, Spread = 0.78, Bare = -0.12, Dead = 3, Ragged = 1, Twigs = 580, Twig = 0.25, Leaves = 16, Leaf = 0.04, Slim = 0.34,
	Shoots = 0.36, Splay = 0.9, Rise = 0.45, Colours = { rgb(58, 70, 44), rgb(70, 84, 52), rgb(64, 74, 46), OCHRE }, Turned = 0.06, Bark = rgb(84, 80, 58),
	Thick = 0.01,
}, true)

Plants.Kinds = kinds

-- Makes the meshes of every kind and returns its species by name, twins too. They hang under `parent`, and any field finds them there.
function Plants.Make(store: Instance, parent: Instance): { [string]: FoliageSpecies }
	local made: { [string]: FoliageSpecies } = {}
	-- Rays take the first mesh of a species for a box of haze over each square of 64 metres, the road in it too. With this
	-- many kinds a ray would meet dozens of them, and the wet road would mirror haze for the sky. A first mesh without a
	-- triangle makes no box, and the camera takes the next one in its place.
	local unseen = Instance.new("EditableMesh")
	unseen.Name = "UnseenByRays"
	unseen.Parent = store
	for _, kind in kinds do
		Pace.Spend(1000)
		local meshes = Pen.Finish(kind.Draw(), kind.Name, kind.Levels, store)
		for _, name in { kind.Name, Plants.Twin[kind.Name] } do
			local species = Instance.new("FoliageSpecies")
			species.Name = `Verge{name}`
			species.MeshId, species.Lod1MeshId, species.Lod2MeshId, species.Lod3MeshId = unseen.ContentId, meshes[1], meshes[2], meshes[3]
			species.Lod2Distance, species.Lod3Distance = kind.Starts[1], kind.Starts[2]
			-- The scene has 16 places for impostors, and the tall trees want them all.
			species.ImpostorDistance = -1
			species.CullDistance = kind.Cull
			-- Without an impostor the two wide sun maps would draw each caster's last mesh as far as 512 metres, for a sun
			-- too weak to show it. The shade in a crown and at the foot of the grass is painted and worked out instead.
			species.CastShadow = false
			species.Roughness = kind.Rough
			species.Translucency = kind.Through
			species.CrownShade = kind.Shade
			species.BendStrength = if name == kind.Name then 0 else kind.Bend
			species.Parent = parent
			made[name] = species
		end
	end
	return made
end

return Plants
