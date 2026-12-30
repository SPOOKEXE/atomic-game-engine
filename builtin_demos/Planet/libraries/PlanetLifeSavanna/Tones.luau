--!strict
-- What the coats of all kinds of the savanna share: soft edges, and fur that is nowhere of one tone.

local Tones = {}

-- 0 up to `low`, 1 from `high` on, and an even way between. `low` may be the higher one.
function Tones.Soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- The colour as dust, sun and the lie of the hair leave it: patches some `size` metres wide, up to `strength` lighter or
-- darker. The hairs of the shader go out twenty metres off, and this is what is left there.
function Tones.Worn(colour: Color3, place: Vector3, size: number, strength: number): Color3
	local p = place / size
	local wide = math.noise(p.X + 3.1, p.Y * 1.3 + 7.7, p.Z * 0.8 + 1.9)
	local fine = math.noise(p.X * 2.7 + 9.4, p.Y * 2.7 + 2.3, p.Z * 2.1 + 5.6)
	local much = 1 + strength * math.clamp(wide * 1.5 + fine * 0.7, -1, 1)
	-- The lighter places are drier and yellower.
	return Color3.new(colour.R * much, colour.G * much * (1 + (much - 1) * 0.15), colour.B * much)
end

return Tones
