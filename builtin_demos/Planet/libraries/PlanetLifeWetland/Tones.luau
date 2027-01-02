--!strict
-- What the coats of all kinds of the wetland share: soft edges, and fur or plumage that is nowhere of one tone.

local Tones = {}

-- 0 up to `low`, 1 from `high` on, and an even way between. `low` may be the higher one.
function Tones.Soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- The colour in patches some `size` metres wide, up to `strength` lighter or darker. The hairs of the shader go out some
-- metres off, and this is what is left there.
function Tones.Worn(colour: Color3, place: Vector3, size: number, strength: number): Color3
	local p = place / size
	local wide = math.noise(p.X + 5.3, p.Y * 1.2 + 1.7, p.Z * 0.7 + 8.1)
	local fine = math.noise(p.X * 2.9 + 2.2, p.Y * 2.9 + 6.4, p.Z * 2.1 + 3.8)
	local much = 1 + strength * math.clamp(wide * 1.5 + fine * 0.7, -1, 1)
	return Color3.new(colour.R * much, colour.G * much, colour.B * much)
end

return Tones
