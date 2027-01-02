--!strict
-- What fell or died: standing dead stems, logs in the moss, stumps.

local Barks = require(script.Parent.Barks)
local Conifers = require(script.Parent.Conifers)
local Dice = require(script.Parent.Parent.RallyShared.Dice)
local Weave = require(script.Parent.Weave)

local Deadwood = {}

local UP = Vector3.yAxis
local GREY = Vector3.new(0.12, 0.112, 0.1)
-- Boughs that died lately, as `Conifers` has them.
local DEAD = Vector3.new(0.222, 0.196, 0.156)
local MURK = Vector3.new(0.03, 0.036, 0.028)
local MOSS = Vector3.new(0.058, 0.082, 0.02)
local WOOD = Vector3.new(0.21, 0.15, 0.09)
-- Wood that broke a moment ago, and the darker fibres in it.
local FRESH, TORN = Vector3.new(0.36, 0.25, 0.14), Vector3.new(0.17, 0.105, 0.055)

local function Flat(angle: number): Vector3
	return Vector3.new(math.cos(angle), 0, math.sin(angle))
end

-- A stem that lost its needles and its top.
function Deadwood.Snag(seed: number, height: number, level: number): Weave.Weave
	local w = Weave.New(height, 0.006 * height, 4096)
	local dice = Dice.new(seed)
	local spine, radii = Conifers.Trunk(seed, height * 1.35, height * 0.0135, level, 0.5)
	-- Broken off: the last rings stop short of where the trunk would have ended.
	local whole, thick = {}, {}
	for index, at in spine do
		if at.Y < height then
			table.insert(whole, at)
			table.insert(thick, radii[index])
		end
	end
	table.insert(whole, whole[#whole] + UP * 0.45 + Vector3.xAxis * 0.05)
	table.insert(thick, 0.008)
	Weave.Stem(w, whole, thick, ({ 11, 7, 5, 3 })[level + 1], Barks.Dead(seed, height))
	for _ = 1, 46 do
		local y = height * dice:NextNumber(0.12, 0.97)
		local long = dice:NextNumber(0.25, 1.7) * (1.15 - y / height)
		local way = (Flat(dice:NextNumber(0, 6.283)) + UP * dice:NextNumber(-0.6, 0.1)).Unit
		local split = dice:NextNumber(0.3, 0.8)
		if level < 3 then
			local from = Conifers.Middle(seed, y, 0.5)
			Weave.Splinter(w, from, way * long, 0.02, GREY, 0.7)
			if level == 0 then
				Weave.Splinter(w, from + way * long * split, (way + Flat(y * 40) * 0.8).Unit * long * 0.4, 0.008, GREY, 0.7)
			end
		end
	end
	return w
end

-- A trunk on the ground along X, half in the moss, with the stubs of its branches.
function Deadwood.Log(seed: number, long: number, thick: number, level: number): Weave.Weave
	local w = Weave.New(3, 0, 4096)
	local dice = Dice.new(seed)
	local spine, radii = {}, {}
	local rings = ({ 26, 12, 5, 3 })[level + 1]
	for ring = 0, rings do
		local t = ring / rings
		table.insert(spine, Vector3.new((t - 0.5) * long, thick * (0.62 - 0.25 * t), 0.22 * math.noise(t * 3, seed, 2.5) * long * 0.2))
		table.insert(radii, thick * (1 - 0.55 * t))
	end
	-- The cut or broken ends close.
	table.insert(spine, 1, spine[1] - Vector3.xAxis * 0.03)
	table.insert(radii, 1, 0.01)
	table.insert(spine, spine[#spine] + Vector3.xAxis * 0.2)
	table.insert(radii, 0.01)
	local bark = Barks.Dead(seed, long)
	Weave.Stem(w, spine, radii, ({ 12, 8, 6, 4 })[level + 1], function(turn, along, at)
		local colour = bark(turn, 0.5, Vector3.new(at.Z * 3, at.X, at.Y * 3)) * 0.7
		if along < 0.03 then
			return WOOD, 0.8
		end
		local top = math.clamp((at.Y / thick - 0.65) * 1.6 + 1.3 * math.noise(at.X * 1.8, seed, at.Z * 5), 0, 1)
		return colour:Lerp(MOSS, top * 0.85), math.clamp(0.25 + 0.6 * at.Y / (1.6 * thick), 0.1, 0.9)
	end)
	if level < 2 then
		for _ = 1, 16 do
			local t = dice:NextNumber(0.15, 0.95)
			local way = Vector3.new(0.4, dice:NextNumber(0.1, 1), dice:NextNumber(-1, 1)).Unit
			Weave.Splinter(w, Vector3.new((t - 0.5) * long, thick * 0.5, 0), way * dice:NextNumber(0.3, 1.1), 0.018, GREY * 0.8, 0.7)
		end
	end
	return w
end

-- Boughs that broke off and lie over each other in the moss, some with an end in the air.
function Deadwood.Brush(seed: number, level: number): Weave.Weave
	local w = Weave.New(3, 0, 1024)
	local dice = Dice.new(seed)
	for bough = 1, 11 do
		local angle, long = bough * 2.39996 + dice:NextNumber(-0.8, 0.8), dice:NextNumber(0.6, 1.9)
		local foot = Vector3.new(dice:NextNumber(-0.9, 0.9), dice:NextNumber(0, 0.12), dice:NextNumber(-0.7, 0.7))
		local way = (Flat(angle) + UP * dice:NextNumber(0.02, 0.42)).Unit
		local grey = GREY * dice:NextNumber(0.5, 1.3)
		Weave.Splinter(w, foot, way * long, ({ 0.022, 0.022, 0.03, 0.04 })[level + 1], grey, 0.75)
		for spur = 1, ({ 7, 5, 2, 1 })[level + 1] do
			local out = Flat(angle + (if spur % 2 == 0 then 0.8 else -0.8)) + UP * dice:NextNumber(-0.05, 0.7)
			Weave.Splinter(w, foot + way * (long * (0.15 + 0.11 * spur)), out.Unit * (long * dice:NextNumber(0.2, 0.42)), ({ 0.011, 0.011, 0.018, 0.03 })[level + 1], grey, 0.75)
		end
	end
	return w
end

-- What is caught between the first trunks: boughs that broke off and hang in each other at every angle, and a few thin stems
-- that never reached the light. Some three metres across, and open enough to see the wood through.
function Deadwood.Thicket(seed: number, level: number): Weave.Weave
	local w = Weave.New(3, 0, 4096)
	local dice = Dice.new(seed)
	local stout, thin = ({ 0.018, 0.018, 0.028, 0.036 })[level + 1], ({ 0.013, 0.013, 0.022, 0.03 })[level + 1]
	for bough = 1, 13 do
		local stem = bough % 4 == 0
		local angle, long = dice:NextNumber(0, 6.283), dice:NextNumber(1.1, 2.6) * (if stem then 1.3 else 1)
		local foot = Vector3.new(dice:NextNumber(-1.2, 1.2), if stem then -0.1 else 3.6 * dice:NextNumber() ^ 1.2, dice:NextNumber(-0.8, 0.8))
		local rise = if stem then dice:NextNumber(1.2, 5) else dice:NextNumber(-0.7, 0.5)
		if foot.Y < 0.7 then
			rise = math.abs(rise)
		end
		local way = (Flat(angle) + UP * rise).Unit
		local grey = DEAD * dice:NextNumber(0.5, 1) * Conifers.Sere
		local own = Dice.new(seed * 100 + bough)
		-- It bends once, and goes on thinner from there.
		local knee, bend = own:NextNumber(0.4, 0.75), (Flat(own:NextNumber(0, 6.283)) - UP * own:NextNumber(0, 1.2)) * 0.45
		local bent, on = foot + way * (long * knee), (way + bend).Unit
		Weave.Splinter(w, foot, way * (long * (knee + 0.25)), stout, grey, 0.95)
		Weave.Splinter(w, bent, on * (long * (1 - knee)), stout * 0.75, grey, 0.95)
		for twig = 1, math.round(long * ({ 5.5, 5.5, 3, 1.4 })[level + 1]) do
			local s = own:NextNumber(0.1, 1)
			local from = if s < knee then foot + way * (long * s) else bent + on * (long * (s - knee))
			local out = ((if s < knee then way else on) * 0.55 + Flat(own:NextNumber(0, 6.283)) - UP * own:NextNumber(-0.25, 0.65)).Unit
			local reach = own:NextNumber(0.15, 0.85) * (1.2 - 0.6 * s)
			Weave.Splinter(w, from, out * reach, thin, grey, 0.95)
			if level < 2 and reach > 0.3 then
				local fork = (out + Flat(own:NextNumber(0, 6.283)) * 0.8 - UP * own:NextNumber(-0.1, 0.6)).Unit
				Weave.Splinter(w, from + out * (reach * own:NextNumber(0.3, 0.8)), fork * (reach * 0.55), thin * 0.8, grey, 0.95)
			end
		end
	end
	return w
end

-- What closes the view between the trunks some way into the wood: low spruce boughs and brushwood in the shade, dark all through,
-- with a ragged top. Four metres across and two high.
function Deadwood.Murk(seed: number, level: number): Weave.Weave
	local w = Weave.New(3, 0, 4096)
	local dice = Dice.new(seed)
	for bough = 1, 22 do
		local angle, long = bough * 2.39996 + dice:NextNumber(-0.5, 0.5), dice:NextNumber(0.9, 2)
		local from = Flat(angle + 2) * dice:NextNumber(0, 1.1) + UP * dice:NextNumber(0, 0.9)
		local reach = (Flat(angle) + UP * dice:NextNumber(-0.05, 1.3)).Unit * long
		local shade = MURK * dice:NextNumber(0.6, 1.3)
		Weave.Spray(w, from, reach, 0, -0.1 * long, (UP + Flat(angle) * 0.4 + Flat(angle + 1.57) * dice:NextNumber(-0.8, 0.8)).Unit, if level < 2 then 9 elseif level == 2 then 5 else 3, false, 0.34 + 0.16 * long, 0.5, shade * 0.6, shade, 1, 0.25, 0.6, 0.006, dice:NextNumber(0, 1))
	end
	return w
end

-- What is left in the ground of a tree that broke: a foot of its own bark, torn wood inside, and long splinters round the edge.
-- `Fall` scales it by the stem's radius.
function Deadwood.Broken(seed: number, thick: number, bark: Weave.Bark, level: number): Weave.Weave
	local w = Weave.New(3, 0, 1024)
	local dice = Dice.new(seed)
	local sides = ({ 20, 14, 8, 5 })[level + 1]
	local high = 0.4
	local spine, radii = {}, {}
	for _, row in { { -0.35, 1.55 }, { 0.02, 1.5 }, { 0.12, 1.28 }, { 0.25, 1.12 }, { high, 1.03 } } do
		table.insert(spine, UP * row[1])
		table.insert(radii, thick * row[2])
	end
	Weave.Stem(w, spine, radii, sides, bark, nil, if level < 2 then Barks.Relief(seed, thick, 0.07) else nil)
	-- The torn face: a crooked cone that starts under the edge.
	Weave.Stem(w, { UP * high, UP * (high + 0.03), UP * (high - 0.03), UP * (high + 0.07) }, { thick * 1.03, thick * 0.9, thick * 0.55, 0.01 }, sides, function(turn, along)
		return FRESH:Lerp(TORN, math.clamp(0.5 + 1.4 * math.noise(turn * 9, seed, along * 5), 0, 1)), 0.75
	end)
	for spike = 1, ({ 26, 18, 9, 5 })[level + 1] do
		local out = Flat(spike * 2.39996)
		local from = out * (thick * dice:NextNumber(0.45, 1)) + UP * (high - 0.05)
		local reach = (UP + out * dice:NextNumber(-0.1, 0.3) + Flat(dice:NextNumber(0, 6.283)) * 0.12).Unit * dice:NextNumber(0.08, 0.34)
		Weave.Splinter(w, from, reach, thick * dice:NextNumber(0.1, 0.22), FRESH:Lerp(TORN, dice:NextNumber()), 0.85)
	end
	return w
end

-- The broken end of the stem that fell, over its foot: it points down.
function Deadwood.Torn(seed: number, thick: number, level: number): Weave.Weave
	local w = Weave.New(3, 0, 1024)
	local dice = Dice.new(seed)
	Weave.Stem(w, { UP * -0.33, UP * -0.35, UP * -0.31, UP * -0.44 }, { thick * 1.75, thick * 1.4, thick * 0.8, 0.01 }, ({ 18, 12, 7, 5 })[level + 1], function(turn, along)
		return FRESH:Lerp(TORN, math.clamp(0.5 + 1.4 * math.noise(turn * 9, seed, along * 5), 0, 1)), 0.75
	end)
	for spike = 1, ({ 30, 20, 9, 5 })[level + 1] do
		local out = Flat(spike * 2.39996)
		local from = out * (thick * dice:NextNumber(0.5, 1.6)) - UP * 0.3
		local reach = (out * dice:NextNumber(-0.2, 0.25) - UP).Unit * dice:NextNumber(0.1, 0.42)
		Weave.Splinter(w, from, reach, thick * dice:NextNumber(0.1, 0.24), FRESH:Lerp(TORN, dice:NextNumber()), 0.85)
	end
	return w
end

function Deadwood.Stump(seed: number, thick: number, level: number): Weave.Weave
	local w = Weave.New(3, 0, 1024)
	local bark = Barks.Dead(seed, 2)
	local high = 0.32 + 0.2 * (seed % 3) / 2
	local sides = ({ 18, 12, 7, 5 })[level + 1]
	local spine = { Vector3.yAxis * -0.3, Vector3.yAxis * 0.02, Vector3.yAxis * 0.14, Vector3.yAxis * high, Vector3.yAxis * (high + 0.015), Vector3.yAxis * (high + 0.02) }
	local radii = { thick * 1.75, thick * 1.5, thick * 1.12, thick, thick * 0.93, 0.01 }
	Weave.Stem(w, spine, radii, sides, function(turn, along, at)
		local moss = math.clamp(0.75 - at.Y / high + 1.6 * math.noise(math.cos(turn * 6.283) * 1.7, seed, math.sin(turn * 6.283) * 1.7), 0, 1)
		if along > 0.7 then
			return WOOD:Lerp(GREY, 0.55):Lerp(MOSS, moss), 0.9
		end
		return (bark(turn, 0.2, at) * 0.7):Lerp(MOSS, 0.25 + 0.6 * moss), 0.3 + 0.5 * at.Y / high
	end)
	return w
end

return Deadwood
