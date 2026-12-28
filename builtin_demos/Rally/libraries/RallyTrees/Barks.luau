--!strict
-- What stems look like, as a colour for a place on them. Everything is wet, so everything is dark.

local Weave = require(script.Parent.Weave)

local Barks = {}

-- Birches are grey and wet, with more black on them. Without it they are nearly white.
local DARK_BIRCH = true
local MOSS = Vector3.new(0.045, 0.062, 0.016)
local LICHEN = Vector3.new(0.15, 0.17, 0.14)

-- The shape of a stem's surface: roots that spread at the foot, and ridges of bark `deep` of its girth.
function Barks.Relief(seed: number, thick: number, deep: number): Weave.Relief
	local roots = 4 + seed % 3
	-- Ridges as wide as a hand on every stem, not wider on a thicker one.
	local fine = math.clamp(thick * 34, 2.5, 7)
	return function(turn: number, up: number): number
		local round = turn * 2 * math.pi
		local low = math.exp(-math.max(up + 0.05, 0) / 0.3)
		local x, z = math.cos(round) * fine, math.sin(round) * fine
		local ridge = 1 - 2 * math.abs(math.noise(x, up * 1.6 + seed, z))
		local plate = math.noise(x * 1.7, up * 4.5, z * 1.7 + seed)
		return 1 + low * (0.35 + 0.4 * math.cos(roots * round + 1.3 * math.sin(round + seed))) + deep * (ridge - 0.6 + 0.5 * plate)
	end
end

-- Rough bark in plates, with moss at the foot. A stem that enters its crown `foot` metres up is in the dark there.
local function Plated(dark: Vector3, pale: Vector3, seed: number, height: number, high: Vector3?, foot: number?): Weave.Bark
	return function(turn: number, along: number, at: Vector3): (Vector3, number)
		local round = turn * 2 * math.pi
		local plates = math.noise(math.cos(round) * 2.2, at.Y * 1.7 + seed, math.sin(round) * 2.2)
		local cracks = math.noise(math.cos(round) * 7, at.Y * 3.3, math.sin(round) * 7 + seed)
		local colour = dark:Lerp(pale, math.clamp(0.42 + 0.8 * plates + 1.1 * cracks, 0, 1))
		if high ~= nil then
			colour = colour:Lerp(high * (0.8 + 0.5 * plates), math.clamp((along - 0.3) * 3.2 + plates * 0.6, 0, 1))
		end
		local spots = math.noise(math.cos(round) * 4.3 + seed, at.Y * 6.1, math.sin(round) * 4.3)
		colour = colour:Lerp(LICHEN, math.clamp((spots - 0.12) * 2.6, 0, 0.6) * math.clamp(1.4 - along * 2.2, 0, 1))
		local moss = math.clamp(1.1 - at.Y / (0.06 * height + 0.5) + 0.8 * math.cos(round + seed) + plates, 0, 1)
		local open = 0.34 + 0.4 * along
		if foot ~= nil then
			open *= 1 - 0.72 * math.clamp((at.Y - foot) * 0.6 + 0.3, 0, 1) * (1 - along)
		end
		return colour:Lerp(MOSS, moss * 0.65), open
	end
end

function Barks.Spruce(seed: number, height: number, foot: number): Weave.Bark
	return Plated(Vector3.new(0.02, 0.016, 0.013), Vector3.new(0.105, 0.09, 0.078), seed, height, nil, foot)
end

function Barks.Pine(seed: number, height: number): Weave.Bark
	return Plated(Vector3.new(0.024, 0.017, 0.013), Vector3.new(0.12, 0.085, 0.065), seed, height, Vector3.new(0.21, 0.092, 0.04))
end

function Barks.Rowan(seed: number, height: number): Weave.Bark
	return Plated(Vector3.new(0.04, 0.037, 0.032), Vector3.new(0.11, 0.105, 0.092), seed, height)
end

function Barks.Aspen(seed: number, height: number): Weave.Bark
	return Plated(Vector3.new(0.055, 0.056, 0.042), Vector3.new(0.17, 0.175, 0.125), seed, height)
end

-- Wood that lost its bark and stood in the rain for years.
function Barks.Dead(seed: number, height: number): Weave.Bark
	return Plated(Vector3.new(0.04, 0.035, 0.03), Vector3.new(0.16, 0.148, 0.132), seed, height)
end

-- White with dark rings, black and cracked at the foot, brown where it gets thin.
function Barks.Birch(seed: number, height: number): Weave.Bark
	return function(turn: number, along: number, at: Vector3): (Vector3, number)
		local round = turn * 2 * math.pi
		local blot = math.noise(math.cos(round) * 1.3, at.Y * 2.3 + seed, math.sin(round) * 1.3)
		local rings = math.noise(math.cos(round) * 0.9 + seed, at.Y * 14, math.sin(round) * 0.9)
		local white = (if DARK_BIRCH then Vector3.new(0.29, 0.28, 0.255) else Vector3.new(0.43, 0.41, 0.37)) * (0.82 + 0.35 * blot)
		local foot = math.clamp(1.15 - at.Y / 1.5 + 1.4 * blot, 0, 1)
		local black = math.max(foot, math.clamp((rings - (if DARK_BIRCH then 0.12 else 0.22)) * 5, 0, 0.75))
		local colour = white:Lerp(Vector3.new(0.028, 0.024, 0.021), black)
		return colour:Lerp(Vector3.new(0.06, 0.032, 0.024), math.clamp((along - 0.62) * 4, 0, 1)), 0.45 + 0.4 * along
	end
end

return Barks
