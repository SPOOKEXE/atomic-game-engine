--!strict
--!optimize 2
-- Birches, aspens and rowans in late September, leaf by leaf near the eye.

local Barks = require(script.Parent.Barks)
local Dice = require(script.Parent.Parent.RallyShared.Dice)
local Weave = require(script.Parent.Weave)

local Broadleaves = {}

local UP = Vector3.yAxis

-- Most trees with leaves are still in the dull green of late summer, and what has turned is ochre. Without it the wood is
-- in full autumn colour.
local LATE_GREEN = true
-- Leaves of one twig are nearly as light as each other. Without it two of five glow, which before a dark wood are specks.
local QUIET_LEAVES = true
-- Birches stand straight and stout, with scars on the bark and dead boughs below the crown. Without it their stems swing.
local STOUT_BIRCHES = true
-- The inside of a crown is closed by large dark leaves, and twigs differ less in light. Far crowns have
-- smaller and duller leaves. Without it crowns are speckled near the road, and blots of leaf sit on the spruces further off.
local CALM_CROWNS = true

-- How much of their colour the leaves of birches have lost to the rain, and how much darker the lowest ones are than those at the
-- top. 0 and 0 give birches that are the greenest thing beside a dark wood.
local MUTED, SHADED = 0.1, 0.16

export type Kind = {
	Height: number,
	Thick: number, -- radius of the stem at the foot
	Foot: number, -- share of the height that is bare
	Spread: number, -- share of the height the longest limb reaches
	Limbs: number,
	Rise: number, -- how steeply limbs climb
	Hang: number, -- metres the last twigs hang down
	Leaves: number, -- at the finest level
	Long: number, -- metres of one leaf
	Wide: number,
	Broad: number, -- share of its length where a leaf is widest
	Green: Vector3,
	Gold: Vector3,
	Turned: number, -- share of the leaves that have changed colour
	Sprays: boolean, -- leaves in pairs down a stalk, as a rowan has them
	Shaded: number?, -- how much darker the lowest leaves are than those from the middle of the crown up
	Bark: (seed: number, height: number) -> Weave.Bark,
	Wood: Vector3, -- colour of thin twigs
}

local function Flat(angle: number): Vector3
	return Vector3.new(math.cos(angle), 0, math.sin(angle))
end

-- Leaves kept at each level, and how much larger each is so that the crown stays nearly as full. From the second level on
-- a leaf is one triangle. The sprays of a rowan cost more each, so fewer are kept.
local KEPT = { 0.7, 0.8, 0.2, if CALM_CROWNS then 0.04 else 0.042 }
local LARGER = { 1.08, 1, 2, if CALM_CROWNS then 3.8 else 4.4 }
-- Leaves drawn lighter than this are the ones light comes through, and what passing a leaf does to its colour.
local LIT = 1.056
local GLOW = Vector3.new(1.1, 1.05, 0.58)
local SPRAYS_KEPT = { 1.3, 1.25, 0.45, 0.11 }
local SPRAYS_LARGER = { 0.8, 0.8, 1.3, 2.7 }
local SPRAYS_TEETH = { 6, 4, 3, 2 }

function Broadleaves.Tree(seed: number, kind: Kind, level: number): Weave.Weave
	local height = kind.Height
	local w = Weave.New(height, 0.02 * height, ({ 65536, 32768, 8192, 2048 })[level + 1])
	local dice = Dice.new(seed)
	local straight = STOUT_BIRCHES and kind.Bark == Barks.Birch
	local bow = Vector3.new(dice:NextNumber(-1, 1), 0, dice:NextNumber(-1, 1)) * ((if straight then 0.022 else 0.05) * height)
	local function Middle(t: number): Vector3
		return bow * (t * t)
			+ Vector3.new(math.noise(t * 3.1, seed, 0.5), 0, math.noise(t * 3.1, seed, 5.5)) * ((if straight then 0.016 else 0.05) * height * math.min(t * 3, 1))
			+ UP * (height * t)
	end
	local spine, radii = {}, {}
	local rings = (if straight then { 36, 30, 10, 4 } else { 24, 18, 7, 4 })[level + 1]
	for ring = 0, rings do
		local t = (ring / rings) ^ 1.45
		table.insert(spine, if ring == 0 then Middle(0) - UP * 0.3 else Middle(t))
		table.insert(radii, kind.Thick * ((1 - t) ^ 0.9 + 0.4 * math.exp(-t * height / 0.3)) + 0.004)
	end
	Weave.Stem(w, spine, radii, ({ 10, 8, 5, 3 })[level + 1], kind.Bark(seed, height), nil, if level < 2 then Barks.Relief(seed, kind.Thick, 0.05) else nil)

	if straight and level < 3 then
		local marks = Dice.new(seed + 900)
		for _ = 1, 26 do
			-- A scar lies across the stem.
			local t, turn = marks:NextNumber(0.03, 0.6), marks:NextNumber(0, 6.283)
			local thick, out = kind.Thick * (1 - t) ^ 0.9 * 1.03, Flat(turn)
			local along = Vector3.new(-out.Z, 0, out.X) * thick
			Weave.Splinter(w, Middle(t) + out * thick - along * 0.55, along * 1.2, marks:NextNumber(0.012, 0.035), Vector3.new(0.022, 0.019, 0.017), 0.5)
		end
		for bough = 1, 6 do
			local t, turn = kind.Foot * marks:NextNumber(0.55, 1.35), bough * 2.39996 + marks:NextNumber(-0.5, 0.5)
			local way = (Flat(turn) + UP * marks:NextNumber(-0.1, 0.5)) * marks:NextNumber(0.7, 1.9)
			Weave.Splinter(w, Middle(t), way, 0.022, kind.Wood * 1.3, 0.5)
			for fork = 1, if level == 2 then 1 else 3 do
				local hand = if fork % 2 == 0 then 0.8 else -0.8
				Weave.Splinter(w, Middle(t) + way * (0.25 * fork), (Flat(turn + hand) + UP * marks:NextNumber(-0.3, 0.4)) * (0.45 * way.Magnitude * (1.1 - 0.25 * fork)), 0.012, kind.Wood * 1.3, 0.5)
			end
		end
	end

	local each = kind.Leaves * (if kind.Sprays then SPRAYS_KEPT else KEPT)[level + 1] / kind.Limbs
	local larger = (if kind.Sprays then SPRAYS_LARGER else LARGER)[level + 1]
	local owed = 0
	for limb = 1, kind.Limbs do
		local t = kind.Foot + (0.98 - kind.Foot) * ((limb - 0.5) / kind.Limbs) ^ 0.85
		local up = (t - kind.Foot) / (1 - kind.Foot)
		local from = Middle(t)
		local flat = Flat(limb * 2.39996 + dice:NextNumber(-0.5, 0.5))
		local long = kind.Spread * height * math.min(0.55 + 1.6 * up, 1.25 * (1 - up) + 0.22) * dice:NextNumber(0.6, 1.2)
		local rise = kind.Rise * dice:NextNumber(0.6, 1.3) + 0.5 * up
		local hang = kind.Hang * dice:NextNumber(0.5, 1.3)
		local dim = 1 - (kind.Shaded or 0) * math.max(1 - 1.8 * up, 0)
		local own = Dice.new(dice:NextInteger(1, 1000000))
		local gold = math.clamp(kind.Turned + own:NextNumber(-0.42, 0.42) * (if LATE_GREEN then 0.3 + kind.Turned else 1) + 0.15 * (up - 0.5), 0, 1)
		local function Along(s: number): Vector3
			return from + flat * (long * s) + UP * (long * rise * (s - 0.32 * s * s))
		end
		if level < 3 then
			local line = if level == 0 then { Along(0), Along(0.3), Along(0.65), Along(1) } elseif level == 1 then { Along(0), Along(0.5), Along(1) } else { Along(0), Along(1) }
			local stout = kind.Thick * 0.34 * (1 - 0.65 * up)
			local sizes = if level == 0 then { stout, stout * 0.7, stout * 0.4, 0.004 } elseif level == 1 then { stout, stout * 0.55, 0.006 } else { stout, 0.008 }
			Weave.Stem(w, line, sizes, if level == 0 then 5 else 3, function()
				return kind.Wood, 0.5
			end)
		end
		owed += each * (0.45 + 0.9 * long / (kind.Spread * height))
		local leaves = math.floor(owed)
		owed -= leaves
		-- Leaves sit along thin twigs that leave the limb and bend down.
		local sprig = if kind.Sprays then 5 elseif level < 2 then 16 else 11
		local put = 0
		while put < leaves do
			local s = own:NextNumber(0.18, 1) ^ 0.75
			local root = Along(s)
			local puff = Vector3.new(own:NextNumber(-1, 1), own:NextNumber(-0.5, 1), own:NextNumber(-1, 1)).Unit
			local out = long * (0.18 + 0.32 * (1 - s)) + 0.16
			local way = (puff + flat * 0.6 + UP * 0.15).Unit * out
			local drop = hang * own:NextNumber(0.4, 1.2)
			-- Without its twig a tuft of leaves hangs loose in the sky. Past the third level it is a few pixels.
			if level < 3 then
				Weave.Splinter(w, root, way * 0.9 - UP * drop * 0.6, ({ 0.006, 0.01, 0.022 })[level + 1], kind.Wood, 0.55)
			end
			local shade = math.clamp(0.36 + 0.34 * up + 0.4 * puff.Y + 0.3 * (s - 0.4), 0.14, 1)
			local turned = math.clamp(gold + own:NextNumber(-0.3, 0.3) * (if LATE_GREEN then 0.5 else 1), 0, 1)
			local colour = kind.Green:Lerp(kind.Gold, turned)
			local bright = own:NextNumber(0.78, 1.18) * dim
			if CALM_CROWNS then
				shade = 0.26 + 0.6 * shade
				bright = (0.55 * dim + 0.45 * bright) * (if level > 1 then 0.88 else 1)
			end
			local phase = own:NextNumber(0, 1)
			for _ = 1, math.min(sprig, leaves - put) do
				put += 1
				local f = own:NextNumber(0.25, 1.1)
				local size = larger * own:NextNumber(0.75, 1.25)
				local core = CALM_CROWNS and put % 14 == 0
				if core then
					f, size = 0.3 * f, size * (if level < 2 then 2.8 else 1.7)
				end
				local stray = Vector3.new(own:NextNumber(-1, 1), own:NextNumber(-1, 1), own:NextNumber(-1, 1))
				local at = root + way * f - UP * (drop * f * f) + stray * (0.045 * size + 0.02)
				local face = (stray + UP * 0.75 + puff * 0.7).Unit
				if kind.Sprays then
					local reach = (way.Unit + stray * 0.8 - UP * 0.35).Unit * (kind.Long * size)
					Weave.Feather(w, at, reach, kind.Long * size * 0.25, (face + UP * 0.6).Unit, SPRAYS_TEETH[level + 1], kind.Wide * size, 0.35, colour * 0.8, colour, bright * own:NextNumber(0.8, 1.2), shade * 0.7, shade, 0.03, phase, 0.3)
				else
					Weave.Reserve(w, 4, 6)
					local tip = (stray:Cross(face) - UP * 0.7).Unit
					-- No two leaves of a twig have turned as far as each other.
					local hue = kind.Green:Lerp(kind.Gold, math.clamp(turned + (if LATE_GREEN then 0.16 else 0.32) * stray.X, 0, 1))
					local light, up, open = own:NextNumber(0.72, 1.28), (face + UP * 0.4).Unit, shade
					if QUIET_LEAVES then
						-- The outermost leaves have nothing but the wood behind them, and shine least.
						light = (0.76 + 0.24 * light) * (if core then 0.55 elseif f > 0.8 then 0.86 else 1)
					elseif level < 2 then
						-- The day has no sun that could shine through a leaf, so it is painted: two leaves of five have the
						-- sky behind them and glow, also low in the crown. The others hang in front of them, and the crown as a
						-- whole is as light as from afar.
						if light > LIT then
							light *= 1.12
							open = 0.4 + 0.6 * shade
							hue *= GLOW
							up = (up + UP).Unit
						else
							light *= 0.72
						end
					end
					if level == 0 then
						Weave.Leaf(w, at, tip, up, kind.Long * 1.12 * size, kind.Wide * size, kind.Broad, hue, bright * light, open, 0.035, phase)
					else
						Weave.Blade(w, at, tip, up, kind.Long * size, kind.Wide * size, hue, bright * light, open, 0.035, phase)
					end
				end
			end
		end
	end
	return w
end

local BIRCH_GREEN = if LATE_GREEN then Vector3.new(0.082, 0.114, 0.042) else Vector3.new(0.1, 0.15, 0.032)
local BIRCH_GOLD = if LATE_GREEN then Vector3.new(0.27, 0.2, 0.052) else Vector3.new(0.46, 0.31, 0.045)

-- The same leaf, as light as before and nearer to grey.
local function Mute(colour: Vector3): Vector3
	return colour:Lerp(Vector3.one * (0.2126 * colour.X + 0.7152 * colour.Y + 0.0722 * colour.Z), MUTED)
end

-- `turned` is the share in full autumn. In late summer a third as many leaves have changed, all of them on the trees that
-- turn first.
local function Turned(turned: number): number
	return if LATE_GREEN then math.max((turned - 0.48) * 1.7, 0.05) else turned
end

function Broadleaves.Birch(height: number, turned: number): Kind
	return {
		Height = height, Thick = if STOUT_BIRCHES then 0.0092 * height + 0.014 else 0.0072 * height + 0.01, Foot = 0.24, Spread = 0.21, Limbs = 34, Rise = 1.05, Hang = 0.075 * height,
		Leaves = 26000, Long = 0.058, Wide = 0.043, Broad = 0.3, Green = Mute(BIRCH_GREEN), Gold = Mute(BIRCH_GOLD), Turned = Turned(turned), Sprays = false, Shaded = SHADED,
		Bark = Barks.Birch, Wood = Vector3.new(0.042, 0.022, 0.018),
	}
end

-- A birch no taller than a car is long, with leaves down to the grass.
function Broadleaves.YoungBirch(height: number, turned: number): Kind
	local kind = Broadleaves.Birch(height, turned)
	kind.Foot, kind.Spread, kind.Limbs, kind.Leaves, kind.Hang = 0.08, 0.26, 26, 8600, 0.1
	kind.Long, kind.Wide = 0.042, 0.031
	kind.Bark = Barks.Rowan
	-- What has turned on a young one stays a yellow spot at the road.
	kind.Gold, kind.Shaded = BIRCH_GOLD, nil
	return kind
end

function Broadleaves.Aspen(height: number, turned: number): Kind
	return {
		Height = height, Thick = 0.0095 * height, Foot = 0.2, Spread = 0.2, Limbs = 28, Rise = 0.75, Hang = 0.12,
		Leaves = 17500, Long = 0.053, Wide = 0.055, Broad = 0.45, Green = if LATE_GREEN then Vector3.new(0.09, 0.122, 0.044) else Vector3.new(0.115, 0.155, 0.045),
		Gold = if LATE_GREEN then Vector3.new(0.25, 0.175, 0.045) else Vector3.new(0.46, 0.265, 0.03),
		Turned = Turned(turned), Sprays = false, Bark = Barks.Aspen, Wood = Vector3.new(0.09, 0.085, 0.06),
	}
end

function Broadleaves.Rowan(height: number, turned: number): Kind
	return {
		Height = height, Thick = 0.0105 * height, Foot = 0.14, Spread = 0.3, Limbs = 24, Rise = 0.95, Hang = 0.15,
		Leaves = 2300, Long = 0.19, Wide = 0.06, Broad = 0.5, Green = if LATE_GREEN then Vector3.new(0.078, 0.108, 0.036) else Vector3.new(0.095, 0.13, 0.036),
		Gold = if LATE_GREEN then Vector3.new(0.22, 0.1, 0.034) else Vector3.new(0.4, 0.13, 0.025),
		Turned = Turned(turned), Sprays = true, Bark = Barks.Rowan, Wood = Vector3.new(0.06, 0.05, 0.042),
	}
end

return Broadleaves
