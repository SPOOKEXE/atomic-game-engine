--!strict
-- What fell or died: standing dead stems, logs in the moss, stumps.

local Barks = require(script.Parent.Barks)
local Conifers = require(script.Parent.Conifers)
local Weave = require(script.Parent.Weave)

local Deadwood = {}

local UP = Vector3.yAxis
local GREY = Vector3.new(0.12, 0.112, 0.1)
local MOSS = Vector3.new(0.058, 0.082, 0.02)
local WOOD = Vector3.new(0.21, 0.15, 0.09)

local function Flat(angle: number): Vector3
	return Vector3.new(math.cos(angle), 0, math.sin(angle))
end

-- A stem that lost its needles and its top.
function Deadwood.Snag(seed: number, height: number, level: number): Weave.Weave
	local w = Weave.New(height, 0.006 * height, 4096)
	local dice = Random.new(seed)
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
	local dice = Random.new(seed)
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
	local dice = Random.new(seed)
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
