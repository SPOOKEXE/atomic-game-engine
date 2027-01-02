--!strict
--!optimize 2
-- Spruces and pines, needle by needle near the eye. A level is the same tree with fewer and larger twigs, cut out
-- of the same branches, so one turns into the next without the crown changing its shape.

local Barks = require(script.Parent.Barks)
local Weave = require(script.Parent.Weave)

local Day = require(script.Parent.Parent.RallyWeather.Day)
local Dice = require(script.Parent.Parent.RallyShared.Dice)

local Conifers = {}

local UP = Vector3.yAxis
-- Tufts of far pines are twice as many and smaller. Without it they are stars against the sky.
local FINE_PINES = true
-- Far pines carry their needles close about each limb, and near spruces have broad dark twigs under their boughs. Without
-- it far crowns break up into dots and the sky shows through near ones as specks.
local CLOSED = true
local INNER = Vector3.new(0.026, 0.031, 0.016)
-- Needles are grey-green and olive, as in rain. Without it they are a fresher green.
local OLIVE = true
local NEEDLE = if OLIVE then Vector3.new(0.058, 0.083, 0.046) else Vector3.new(0.058, 0.092, 0.04)
local FRESH = if OLIVE then Vector3.new(0.1, 0.13, 0.056) else Vector3.new(0.105, 0.146, 0.052)
-- How grey the needles of the near wood are: 0 is a fresh green, 1 the grey-black of a wood in heavy rain. They must still read as
-- green from behind the car, or the wood is one dark smear.
local GLOOM = 0.06
local SOOT, DULL = Vector3.new(0.036, 0.044, 0.036), Vector3.new(0.088, 0.099, 0.08)
-- How dark the foot of each bough is below its twigs, which keep their light: this is what parts one layer of a crown from the next.
local HOLLOW = 0.2
-- Metres up to which the ground's dark reaches on a tree that is bare below, and the light that is left at the ground itself.
local DUSK, LEFT = 6, 0.75
-- The farthest level takes this share of all of these, `SERE` too: there the haze has done the same already.
local FAR = 0.35
-- The light that dead boughs and what is caught between the trunks have kept. At 1 they are pale tangles before a dark wood.
local SERE = 0.5
-- Dead twigs are grey with lichen, and paler than all that stands behind them.
local DRY = Vector3.new(0.21, 0.2, 0.172)

-- How open the foot of a branch and the tips of the lowest branches are. In raster this is all the light there is in a
-- crown, so more is let in there: near firs show their branches, and in the haze further off nobody sees it.
local CLOSE = if Day.Traced then 0.1 else 0.3
local LOWEST = if Day.Traced then 0.42 else 0.62
-- And the tips of the twigs are paler there, so that one branch stands out from the next.
local TIPS = if Day.Traced then 1 else 1.4

-- No two boughs of a spruce are one piece used twice. 0 gives every bough of a tree the same droop, straight out from the stem;
-- 1 lets one lie flat beside one that hangs, and sweeps them to a side.
local UNLIKE = 1
-- Radians by which twigs are rolled out of the plane of their bough, and the share of them that hangs from it like a curtain.
-- Without it all needles of a bough lie in one plate.
local ROLLED, CURTAIN = 1, 0.3
-- Share of the boughs whose end broke off, which leaves a gap in the row.
local SHORT = 0.2
-- How unevenly the boughs sit along the stem. 0 sets them in rows a hand apart, which read as stacked layers.
local SCATTER = 1
-- Share of the boughs that are dead at the foot of the crown. It falls to nothing a third of the crown up.
local DEAD_LOW = 0.42
-- Boughs that died lately are browner than the old dry twigs.
local DEAD = Vector3.new(0.222, 0.196, 0.156)
-- How long the dry twigs along a dead bough are, as a share of the needles on a green one. 0 leaves bare wood.
local BRUSH = 0.9

export type Spruce = {
	Height: number,
	Foot: number, -- metres up at which the living crown begins
	Bare: number, -- metres up at which the dead twigs begin
	Spread: number, -- length of the longest branches
	Full: number, -- 1 is a dense crown
	Hang: number, -- how far the branches droop
	-- What tells one outline from the next against the sky.
	Blunt: number?, -- 0 is a spire, 1 an old tree with a round top
	Ragged: number?, -- how much longer or shorter whole parts of the crown are than its outline
	Crook: number?, -- metres its last fifth leans over
	Bow: number?, -- metres the whole stem swings to one side and back
	Gaps: number?, -- how much of the crown is patches where boughs broke off short: about a fifth of it at 0.3
	-- Share of the height where the top broke off. A side branch has turned up since and stands beside the stump.
	Snapped: number?,
	Fork: number?, -- share of the height where the stem parts into two tops
	-- Long dead boughs under the crown, a metre of stem holds five times this many: broken, and caught in each other.
	Snarl: number?,
	Bald: number?, -- how much shorter the branches of one side are, where a neighbour took the light; 1 leaves none
	Dies: number?, -- share of the height from which the branches have no needles left; 0 is a dead tree
}

-- Metres from a broken top to the branch that has taken its place.
local BESIDE = Vector3.new(0.8, 0, -0.6) * 0.75

Conifers.Sere = SERE

local function Flat(angle: number): Vector3
	return Vector3.new(math.cos(angle), 0, math.sin(angle))
end

-- How far the second top of a forked spruce stands from the first, as a share of the metres above the fork, and at which
-- share of those metres it ends.
local PARTED, SECOND = 0.3, 0.8

-- A trunk that is nearly straight, and how thick it is at each height.
local function Trunk(seed: number, height: number, thick: number, level: number, wander: number): ({ Vector3 }, { number })
	local spine, radii = {}, {}
	local rings = ({ 110, 18, 7, 4 })[level + 1]
	for ring = 0, rings do
		-- More rings near the ground, where the eye is.
		local t = (ring / rings) ^ 1.6
		local y = t * height
		local flare = 1 + 0.55 * math.exp(-y / 0.35)
		table.insert(radii, thick * (1 - t) ^ 0.85 * flare + 0.004)
		local off = math.min(y / 3, 1) * wander
		table.insert(spine, Vector3.new(math.noise(y * 0.13, seed, 1.5) * off, y - (if ring == 0 then 0.35 else 0), math.noise(y * 0.13, seed, 7.5) * off))
	end
	return spine, radii
end
Conifers.Trunk = Trunk

-- Where the middle of the stem is at a height.
local function Middle(seed: number, y: number, wander: number): Vector3
	local off = math.min(y / 3, 1) * wander
	return Vector3.new(math.noise(y * 0.13, seed, 1.5) * off, y, math.noise(y * 0.13, seed, 7.5) * off)
end
Conifers.Middle = Middle

function Conifers.Spruce(seed: number, shape: Spruce, level: number): Weave.Weave
	local height = shape.Height
	local haze = if level == 3 then FAR else 1
	local gloom, hollow = GLOOM * haze, HOLLOW * haze
	local sere = 1 - (1 - SERE) * haze
	local needle, fresh, inside = NEEDLE:Lerp(SOOT, gloom), FRESH:Lerp(DULL, gloom), INNER * (1 - 0.5 * hollow)
	local w = Weave.New(height, 0.012 * height, ({ 65536, 32768, 8192, 2048 })[level + 1])
	local dice = Dice.new(seed)
	local thick = height * 0.0086 + 0.014
	local spine, radii = Trunk(seed, height, thick, level, 0.35)
	local crook, broken = shape.Crook or 0, height * (shape.Snapped or 2)
	local bow, gaps = shape.Bow or 0, shape.Gaps or 0
	local function Axis(y: number): Vector3
		local over = math.max(y / height - 0.8, 0) * 5
		return Middle(seed, y, 0.35) + Vector3.new(0.6, 0, 0.8) * (crook * over * math.sqrt(over)) + Vector3.new(0.8, 0, -0.6) * (bow * math.sin(5.4 * (y / height) ^ 1.3))
	end
	if crook > 0 and level > 1 then
		-- Few rings are left here, so one goes into the bend, or the stem would pass beside its own crown.
		spine[#spine - 1] = Axis(height * 0.88)
		radii[#spine - 1] = thick * 0.12 ^ 0.85
	end
	for ring, at in spine do
		if at.Y > broken then
			-- The last ring that is left closes the stump, the others lie in it.
			spine[ring] = Axis(broken + 0.03 * ring)
			radii[ring] = 0.02
		elseif crook + bow > 0 and at.Y > 0 then
			spine[ring] = Axis(at.Y)
		end
	end
	local dies = height * (shape.Dies or 2)
	local fork = height * (shape.Fork or 2)
	-- Where the second top is at a height. It leaves the stem in a curve and then goes up beside it.
	local function Twin(y: number): Vector3
		local up = (y - fork) / (height - fork)
		return Axis(y) + Vector3.new(-0.7, 0, 0.7) * (PARTED * (height - fork) * up ^ 0.6)
	end
	if fork < height then
		local last = fork + (height - fork) * SECOND
		Weave.Stem(w, { Axis(fork - 0.3), Twin(fork + (last - fork) * 0.35), Twin(last) }, { thick * 0.45, thick * 0.32, 0.012 }, if level < 2 then 6 else 3, function()
			return INNER * 1.6, 0.6
		end)
	end
	local bark = if dies == 0 then Barks.Dead(seed, height) else Barks.Spruce(seed, height, shape.Foot)
	Weave.Stem(w, spine, radii, ({ 24, 8, 5, 3 })[level + 1], bark, nil, if level < 2 then Barks.Relief(seed, thick, 0.07) else nil)

	-- The dry lower twigs of a tree that stands among others. They lie in tiers, as the living branches did.
	if shape.Bare < shape.Foot then
		local brittle = Dice.new(seed + 500)
		local tier, angle = 0, 0
		for index = 0, math.floor((shape.Foot - shape.Bare) * 20) do
			if index % 5 == 0 then
				tier = brittle:NextNumber(shape.Bare, shape.Foot + 1)
			end
			angle += 1.2566 + brittle:NextNumber(-0.5, 0.5)
			local y = tier + brittle:NextNumber(-0.07, 0.07)
			-- Longer the nearer they are to the living crown, which has shaded them last.
			local long = brittle:NextNumber(0.35, 1) * (0.9 + 1.1 * math.clamp((y - shape.Bare) / (shape.Foot - shape.Bare), 0, 1))
			local dip, grey = brittle:NextNumber(-0.42, 0.06), brittle:NextNumber(0.6, 1.3)
			-- Further off only the long ones, wide enough to fill a part of a pixel.
			if long < ({ 0, 0, 0.8, 1.25 })[level + 1] then
				continue
			end
			local way = (Flat(angle) + UP * dip).Unit
			local from = Middle(seed, y, 0.35)
			Weave.Splinter(w, from, way * long, ({ 0.015, 0.015, 0.022, 0.036 })[level + 1], DRY * grey, 0.52 * sere)
			if level < 2 then
				local forks = if level == 0 then 5 else 3
				for fork = 1, forks do
					local t = (fork + 0.2) / (forks + 1)
					local side = Flat(angle + (if fork % 2 == 0 then 0.75 else -0.75))
					Weave.Splinter(w, from + way * long * t, (side + UP * dip * 1.4).Unit * long * 0.45 * (1.15 - t), 0.009, DRY * grey, 0.52 * sere)
				end
			end
		end
	end

	if shape.Snarl then
		local brittle = Dice.new(seed + 700)
		for index = 1, math.round((shape.Foot - shape.Bare) * 5 * shape.Snarl) do
			local y = brittle:NextNumber(shape.Bare + 0.4, shape.Foot + 0.8)
			local angle, long = index * 2.39996 + brittle:NextNumber(-0.6, 0.6), brittle:NextNumber(1.2, 2.5)
			local grey, knee = DRY * brittle:NextNumber(0.6, 1.25) * sere, brittle:NextNumber(0.45, 0.8)
			local twist, dip = brittle:NextNumber(-0.7, 0.7), brittle:NextNumber(0.5, 1.6)
			-- Out to the knee, and from there the broken end hangs.
			local from, way = Middle(seed, y, 0.35), (Flat(angle) + UP * brittle:NextNumber(-0.4, 0.15)).Unit
			local bent = from + way * (long * knee)
			local down = (Flat(angle + twist) - UP * dip).Unit
			local wide = ({ 0.02, 0.02, 0.028, 0.04 })[level + 1]
			Weave.Splinter(w, from, way * (long * (knee + 0.12)), wide, grey, 0.55)
			Weave.Splinter(w, bent, down * (long * (1.05 - knee)), wide * 0.75, grey, 0.6)
			for spur = 1, ({ 9, 7, 3, 0 })[level + 1] do
				local s, hand = brittle:NextNumber(0.2, 1), if spur % 2 == 0 then 1 else -1
				local out = Flat(angle + hand * brittle:NextNumber(0.5, 1.3)) - UP * brittle:NextNumber(0.1, 1.1)
				Weave.Splinter(w, from + way * (long * knee * s), out.Unit * (long * brittle:NextNumber(0.22, 0.5)), wide * 0.55, grey, 0.55)
			end
		end
	end

	-- Whorls of branches from the foot of the crown to its top.
	local crown = height - shape.Foot
	local y = shape.Foot
	local turn = dice:NextNumber(0, 6.283)
	local astray = if Weave.Uneven then 1.9 else 1
	local taper, ragged = 0.82 * (1 - 0.72 * (shape.Blunt or 0)), shape.Ragged or 0
	while y < height - 0.25 do
		local t = (y - shape.Foot) / crown
		local reach = shape.Spread * math.min((1 - t) ^ taper, 0.55 + 2.2 * t + 0.2) + 0.12
		-- Round the break the stump is bare. Above it is only the branch that took over: a thin top, set aside.
		local beside = Vector3.zero
		if y > broken - 0.9 then
			reach *= if y > broken then 0.75 else 0.42
			beside = if y > broken then BESIDE else beside
		end
		-- The leader stays whole: a gap up there would cut the tip off the tree.
		local uneven = ragged * math.min((height - y) / 5, 1)
		local many = math.max(math.round((5.2 - 1.2 * t) * shape.Full), 3)
		for index = 1, many do
			turn += 2 * math.pi / many
			local angle = turn + dice:NextNumber(-0.35, 0.35) * astray
			local long = reach * (if Weave.Uneven then dice:NextNumber(0.58, 1.18) else dice:NextNumber(0.62, 1.12))
			long *= 1 + uneven * 2 * math.noise(y * 0.45, math.cos(angle) * 0.8 + seed, math.sin(angle) * 0.8)
			long *= 1 - (shape.Bald or 0) * math.clamp(0.35 + 0.9 * math.cos(angle - seed), 0, 1)
			if gaps > 0 then
				-- Noise lies between -0.5 and 0.5, most of it in the middle.
				local patch = math.noise(y * 0.42, math.cos(angle) * 1.1 + seed * 0.37, math.sin(angle) * 1.1)
				long *= 1 - 0.65 * math.clamp((patch - 0.32 + 0.55 * gaps) * 7, 0, 1) * math.min((height - y) / 6, 1)
			end
			local from = Axis(math.clamp(y + dice:NextNumber(-0.16, 0.16) * (1 + (astray - 1) * 2) * (1 + 0.6 * SCATTER * (1 - t)), 0.05, height - 0.2)) + beside
			if y > fork + 0.4 then
				-- The two tops share the branches between them, and each is thinner on the side of the other.
				local second = index % 2 == 0
				if second and y < fork + (height - fork) * SECOND then
					from += Twin(y) - Axis(y)
				end
				long *= 0.86 + (if second then -0.16 else 0.16) * math.cos(angle - 2.356)
			end
			local flat = Flat(angle)
			local side = Vector3.new(-flat.Z, 0, flat.X)
			-- Young branches at the top point up, old ones sink and lift their tips. A round top is flat, or it would be a fan.
			local rise = 0.75 * t * t * t * (1 - 0.8 * (shape.Blunt or 0)) + 0.18 * t - shape.Hang * 0.42 * (1 - t) + dice:NextNumber(-0.09, 0.09) * astray
			local sag = -shape.Hang * 0.5 * (1 - t)
			local tip = shape.Hang * 0.42 * (1 - 0.5 * t)
			local sweep = 0
			local function Along(s: number): Vector3
				return from + flat * (long * s * (1 - 0.06 * s)) + side * (long * sweep * s * s) + UP * (long * (rise * s + sag * s * s + tip * s * s * s))
			end
			local hue = dice:NextNumber(0, 1)
			local dusk = if shape.Foot > 1 then 1 - haze * (1 - LEFT) * (1 - math.min(y / DUSK, 1)) else 1
			local light = dice:NextNumber(0.72, 1.18) * (0.82 + 0.25 * t) * dusk
			local phase = dice:NextNumber(0, 1)
			local outer = needle:Lerp(fresh, 0.25 + 0.6 * hue) * TIPS
			-- Low branches stand under all the others.
			local sky = LOWEST + (1 - LOWEST) * t
			local close = (CLOSE + 0.12 * t) * (1 - 0.6 * hollow)
			local seedling = dice:NextInteger(1, 1000000)
			-- What sets this bough apart comes from numbers of its own, so that it is the same bough at every level.
			local nature = Dice.new(seedling + 7)
			local calm = UNLIKE * (1 - 0.7 * t)
			rise += calm * nature:NextNumber(-0.26, 0.42)
			sag *= 1 + calm * nature:NextNumber(-0.8, 0.8)
			tip *= 1 + calm * nature:NextNumber(-0.8, 0.6)
			-- None hangs so steeply that its needles become one dark blade, or so low that it is before the road for a camera at the car.
			rise = math.max(rise, math.max(-0.5, math.min((2 - from.Y) / long, -0.2)) - sag - tip)
			sweep = calm * nature:NextNumber(-0.2, 0.2)
			if height > 8 and nature:NextNumber() < SHORT * (1 - t) then
				long *= nature:NextNumber(0.3, 0.6)
			end
			if height > 8 and from.Y < 4 then
				-- The lowest reach no further than a camera beside the road can stand.
				long = math.min(long, 3.8)
			end

			-- The far level keeps the green ones: in the haze a dead bough is only a hole in the crown.
			local withered = if level == 3 then 0 else DEAD_LOW * math.max(1 - 3 * t, 0)
			if y > dies or height > 8 and phase < 0.02 + 0.12 * (1 - t) + withered then
				-- Some branches of old trees have died and lost their needles, more of them low down. The end broke and hangs.
				local wide, grey = ({ 0.016, 0.016, 0.024, 0.036 })[level + 1], DEAD * nature:NextNumber(0.5, 0.95) * sere
				-- Without needles over it more light falls on it than on a green bough at that height.
				local knee, bleak = nature:NextNumber(0.45, 0.95), math.max(sky, 0.78)
				local bare, bent = Along(knee) - from, Along(knee - 0.04)
				Weave.Splinter(w, from, bare * 1.1, wide, grey, bleak)
				-- The brush of dry twigs along it: a dark fringe with a body, where bare lines alone would glitter from afar.
				local fringe = math.min(0.12 + 0.16 * long, 0.5) * BRUSH
				if level < 3 then
					Weave.Spray(w, from, bare * 1.1, 0, 0, (UP + side * nature:NextNumber(-1, 1)).Unit, math.clamp(math.round(long * ({ 9, 9, 4 })[level + 1]), 3, 24), false, fringe, 0.9, grey * 0.32, grey * 0.5, 1, close, sky, 0.006, phase)
				end
				Weave.Splinter(w, bent, (flat + side * nature:NextNumber(-0.9, 0.9) - UP * nature:NextNumber(0, 0.9)).Unit * (long * (1.05 - knee)), wide * 0.75, grey, bleak)
				for spur = 1, ({ 5, 5, 2, 2 })[level + 1] do
					local hand = if spur % 2 == 0 then 1 else -1
					local out = (flat * nature:NextNumber(0.2, 0.9) + side * (hand * nature:NextNumber(0.4, 1)) + UP * nature:NextNumber(-1, 0.25)).Unit
					Weave.Splinter(w, from + bare * nature:NextNumber(0.15, 1), out * (long * nature:NextNumber(0.12, 0.42)), wide * 0.85, grey, bleak)
				end
			elseif level > 1 then
				-- The branch and what hangs from it. The next level has the same branches with fewer teeth, so that nothing
				-- moves against the sky where one fades into the other.
				local tail = Along(1) + flat * 0.1 - from
				local steps = if level == 3 then (if CLOSED then math.clamp(math.round(long * 3.1), if t > 0.6 then 4 else 3, 8) else math.clamp(math.round(long * (if ragged > 0.4 then 5.5 else 3.6)), 4, 12)) else math.clamp(math.round(long * 7.5), 5, 32)
				local comb = math.min(0.15 + 0.26 * long, 0.68) * (if level == 3 then (if CLOSED then 1.7 else 1.55) - 0.2 * t else 0.85)
				-- Tipped to one side at the level before the last. The last is far off, where a row that is seen edge on would be a gap.
				local tilt = if level == 2 then side * (ROLLED * nature:NextNumber(-0.7, 0.7)) else Vector3.zero
				Weave.Spray(w, from, tail, long * sag, long * tip, (UP + flat * 0.4 + tilt).Unit, steps, level == 3, comb, 0.3 + 0.6 * shape.Hang * (1 - t), inside, outer * 0.92, light, close, sky, 0.012, phase)
				if level == 2 then
					-- A side bough to each hand, one lower than the other: the breadth that the twigs of the nearer level give.
					for hand = -1, 1, 2 do
						local at = Along(0.3 + 0.1 * hand * (hue - 0.5))
						local reach = (flat * 0.42 + side * (hand * (0.26 + 0.14 * hue)) + UP * (rise * 0.4 - shape.Hang * (0.12 + 0.1 * hand * (hue - 0.5)) * (1 - t) - ROLLED * nature:NextNumber(-0.16, 0.12) * (1 - t))) * long
						Weave.Spray(w, at, reach, long * sag * 0.3, 0, (UP + flat * 0.3 + side * (hand * (0.3 + ROLLED * nature:NextNumber(-0.3, 1.1)))).Unit, math.clamp(math.round(long * 3), 2, 11), false, comb * 0.72, 0.4 + 0.6 * shape.Hang * (1 - t), inside, outer * 0.85, light, close, close + 0.6 * (sky - close), 0.012, phase + hand * 0.23)
					end
				end
			else
				-- Twigs down both sides of the branch, each with shorter ones of its own.
				local own = Dice.new(seedling)
				Weave.Splinter(w, from, Along(0.7) - from, 0.008 + 0.005 * long, Vector3.new(0.05, 0.04, 0.032), close * 1.6)
				-- Old dark twigs under the branch close the crown: without them the stem shows from top to bottom.
				for hand = -1, 1 do
					local under = (Along(0.5) - from) * (1 - 0.25 * math.abs(hand)) + side * (hand * 0.2 * long) - UP * (0.05 * long)
					Weave.Spray(w, from, under - UP * (0.06 * long), -0.06 * long, 0, (UP + flat * 0.3 - side * (hand * 0.4)).Unit, if level == 0 then 14 else 10, false, (0.08 * long + 0.07) * (if CLOSED then 1.45 else 1), 0.8, inside * 0.8, inside, light, close * 0.7, close + 0.25 * (sky - close), 0.006, phase + hand * 0.31)
				end
				local gap = if level == 0 then 0.12 else 0.17
				local s = 0.1 + own:NextNumber(0, gap / long)
				local hand = 1
				while s < 1 do
					hand = -hand
					local at = Along(s)
					local out = math.min((0.13 + 0.52 * (1 - s) * math.min(s * 3.2, 1)) * long + 0.07, 0.85) * own:NextNumber(0.7, 1.2)
					local lean = (side * hand + flat * own:NextNumber(0.55, 1.05) - UP * (shape.Hang * own:NextNumber(0.1, 0.62) * (1 - t))).Unit
					local open = close + (sky - close) * math.min(s * 1.05, 1) ^ 1.3
					local roll = ROLLED * own:NextNumber(-1, 1)
					if own:NextNumber() < CURTAIN * (1 - t) then
						lean = (lean * 0.55 - UP * own:NextNumber(0.5, 1.1)).Unit
						out *= 0.75
						roll *= 1.5
					end
					local lift = (UP + lean * 0.35 + flat * 0.2).Unit
					lift = (lift * math.cos(roll) + lean:Cross(lift) * math.sin(roll)).Unit
					local bright = light * own:NextNumber(0.8, 1.2)
					local tooth = if level == 0 then 0.062 else 0.1
					local pitch = if level == 0 then 0.052 else 0.085
					local droop = out * shape.Hang * own:NextNumber(0.15, 0.55)
					local hang = 0.25 + 0.75 * shape.Hang * (1 - t)
					Weave.Spray(w, at, lean * out - UP * droop, -droop, 0, lift, math.max(math.round(out / pitch), 2), false, tooth, hang, inside, outer, bright, open * 0.5, open, 0.012, phase)
					local fingers = math.floor(out / (if level == 0 then 0.085 else 0.15))
					local flatter = lean:Cross(lift).Unit
					for finger = 1, fingers do
						local f = (finger - 0.2) / (fingers + 0.6)
						local reachOf = (0.36 * (1 - f) * out + 0.075) * own:NextNumber(0.75, 1.25)
						local wing = if finger % 2 == 0 then 1 else -1
						local root = at + lean * (out * f) - UP * (droop * f * f)
						local spur = (lean * 0.95 + flatter * wing * 0.8 - UP * 0.5 * shape.Hang * (1 - t)).Unit
						Weave.Spray(w, root, spur * reachOf - UP * (reachOf * 0.2), -reachOf * 0.2, 0, lift, if level == 0 then math.clamp(math.round(reachOf / 0.05), 2, 4) else 1, false, tooth, hang, inside, outer, bright, open * (0.5 + 0.4 * f), open, 0.014, phase)
					end
					s += gap / long * own:NextNumber(0.75, 1.25)
				end
				local before = Along(0.86)
				Weave.Spray(w, before, Along(1) + flat * 0.1 - before, 0, 0, (UP + flat * 0.3).Unit, 4, false, 0.09, 0.3, inside, outer * 1.1, light, sky * 0.8, sky, 0.014, phase)
			end
		end
		y += (0.36 + 0.13 * (1 - t)) * math.clamp(height / 16, 0.42, 1.12) * (1 + dice:NextNumber(-0.2, 0.2) * (1 + 1.8 * SCATTER))
	end
	-- The leader.
	local top = Axis(height - 0.5) + (if height > broken then BESIDE else Vector3.zero)
	if height > broken then
		-- The new leader's wood, up from under the break, and the split end of the old one.
		local root = Axis(broken - 0.7)
		Weave.Stem(w, { root, Axis(broken) + BESIDE * 0.9, top }, { 0.08, 0.075, 0.012 }, 3, function()
			return DRY * 0.4, 0.6
		end)
		for shard = 1, 3 do
			Weave.Splinter(w, Axis(broken) + Flat(shard * 2.1) * 0.03, UP * (0.3 + 0.4 * shard) + Flat(shard * 2.1) * 0.08, 0.05, DRY, 0.9)
		end
	end
	if dies < height then
		return w
	end
	Weave.Spray(w, top, UP * 0.7, 0, 0, Vector3.xAxis, 4, false, 0.22, 0.1, inside, fresh, 1, 0.9, 1, 0.01, 0.3)
	return w
end

-- A Scots pine: a long bare stem that turns orange, and a loose crown of tufts high up. An `open` one is old: its stem
-- bends, and few heavy limbs each carry flat pads of needles with the sky between them.
function Conifers.Pine(seed: number, height: number, level: number, open: boolean?): Weave.Weave
	local w = Weave.New(height, 0.014 * height, ({ 65536, 32768, 8192, 2048 })[level + 1])
	local dice = Dice.new(seed)
	local thick = height * 0.0094
	local wander = if open then 1.5 else 0.45
	local spine, radii = Trunk(seed, height, thick, level, wander)
	Weave.Stem(w, spine, radii, ({ 24, 8, 5, 3 })[level + 1], Barks.Pine(seed, height), nil, if level < 2 then Barks.Relief(seed, thick, 0.1) else nil)
	-- Stubs and dry branches below the crown, more of them the higher they are.
	for _ = 1, 34 do
		local y, angle, long = height * (0.14 + 0.44 * dice:NextNumber() ^ 0.7), dice:NextNumber(0, 6.283), dice:NextNumber(0.3, 1.7)
		if level < 2 or level == 2 and long > 0.9 then
			local from, way = Middle(seed, y, wander), (Flat(angle) + UP * -0.1) * long
			Weave.Splinter(w, from, way, if level == 2 then 0.032 else 0.02, DRY * 0.75, 0.55)
			if level < 2 then
				for hand = -1, 1, 2 do
					Weave.Splinter(w, from + way * (0.55 + 0.12 * hand), (Flat(angle + 0.7 * hand) + UP * 0.15) * (long * 0.38), 0.011, DRY * 0.75, 0.55)
				end
			end
		end
	end
	local wood = Vector3.new(0.13, 0.066, 0.034)
	local limbs = if open then 15 else 34
	local bodied = CLOSED and level > 1
	local needle = Vector3.new(0.074, 0.106, 0.058):Lerp(Vector3.new(0.052, 0.06, 0.047), GLOOM * (if level == 3 then FAR else 1))
	for limb = 1, limbs do
		local t = limb / limbs
		local from = Middle(seed, height * (if open then 0.55 + 0.42 * t ^ 0.8 else 0.5 + 0.48 * t), wander)
		local angle = limb * 2.39996 + dice:NextNumber(-0.4, 0.4)
		local long = (0.17 * height * math.min(1.25 * (1 - t) + 0.24, 0.42 + 1.4 * t)) * dice:NextNumber(0.6, 1.15)
		if open then
			long = height * (0.1 + 0.1 * math.sin(math.pi * math.min(t + 0.15, 1))) * dice:NextNumber(0.65, 1.25)
		end
		local flat = Flat(angle)
		local rise = dice:NextNumber(0, 0.4) + 0.6 * t * t
		local seedling = dice:NextInteger(1, 1000000)
		local own = Dice.new(seedling)
		local bend = own:NextNumber(-0.25, 0.35)
		local side = Vector3.new(-flat.Z, 0, flat.X)
		local function Along(s: number): Vector3
			return from + flat * (long * s) + side * (long * bend * s * s) + UP * (long * rise * s * (0.55 + 0.45 * s))
		end
		if level < 3 then
			local line = if level == 0 then { Along(0), Along(0.35), Along(0.7), Along(1) } else { Along(0), Along(1) }
			local sizes = if level == 0 then { 0.045, 0.032, 0.02, 0.006 } else { 0.045, 0.012 }
			Weave.Stem(w, line, sizes, if level == 0 then 5 else 3, function()
				return wood, 0.5
			end)
		end
		local tufts = math.round(long * (if bodied and open then { 0, 0, 22, 7.6 } elseif bodied then { 0, 0, 17, 5.2 } elseif open then { 90, 46, 18, 7 } elseif FINE_PINES then { 62, 32, 14, 5.5 } else { 62, 32, 10, 2.7 })[level + 1])
		local needles = (if bodied then { 0, 0, 5, 3 } else { 14, 9, 6, 4 })[level + 1]
		local size = (if open or FINE_PINES then { 0.17, 0.24, 0.34, 0.46 } else { 0.17, 0.24, 0.4, 0.7 })[level + 1]
		local wide = (if bodied then { 0, 0, 0.06, 0.22 } elseif open or FINE_PINES then { 0.0075, 0.016, 0.045, 0.12 } else { 0.0075, 0.016, 0.05, 0.16 })[level + 1]
		for index = 1, tufts do
			local s = own:NextNumber(0.28, 1) ^ 0.7
			local out = 0.42 * long * (1.15 - s) + 0.12
			local puff = Vector3.new(own:NextNumber(-1, 1), own:NextNumber(-0.3, 0.7), own:NextNumber(-1, 1))
			local at = Along(s) + puff * out
			if open then
				-- Three pads to a limb: one at its end and one to each side of it.
				local pad = index % 3
				local middle = Along(0.5 + 0.25 * pad) + side * (long * 0.3 * (if pad == 0 then 1 elseif pad == 1 then -1 else 0))
				at = middle + puff * Vector3.new(1, 0.45, 1) * (0.22 * long + 0.35)
			end
			if bodied then
				-- Drawn in towards the wood, so that a limb is one clump with an edge and no cloud of loose needles.
				at = Along(s):Lerp(at, if open then 0.72 else 0.62)
			end
			local way = (puff + UP * (if bodied then 0.4 else 0.9) + flat * 0.4).Unit
			if level == 0 then
				Weave.Splinter(w, Along(s * 0.93), at - Along(s * 0.93), 0.005, wood * 0.6, 0.4)
			end
			local open = math.clamp(0.42 + 0.3 * t + 0.42 * puff.Y + 0.2 * (s - 0.5), 0.12, 1)
			Weave.Tuft(w, at, way, needles, size * own:NextNumber(0.8, 1.2), wide, needle, own:NextNumber(0.7, 1.25), open, 0.012, own:NextNumber(0, 1))
		end
	end
	return w
end

return Conifers
