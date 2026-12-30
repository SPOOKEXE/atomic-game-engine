--!strict
-- What the coats of the dry tropical forest share: soft edges, and fur that is nowhere of one tone.

local Tones = {}

-- 0 up to `low`, 1 from `high` on, and smooth in between. `low` may be the larger one.
function Tones.Soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- 0 to 1, uneven over patches of `size` metres.
function Tones.Uneven(p: Vector3, size: number): number
	return math.clamp(0.5 + math.noise(p.X / size + 3.1, p.Y / size + 7.7, p.Z / size + 1.3) * 0.9, 0, 1)
end

function Tones.Times(colour: Color3, by: number): Color3
	return Color3.new(colour.R * by, colour.G * by, colour.B * by)
end

-- How far a place is from a place on the right side and its twin on the left.
function Tones.Far(p: Vector3, x: number, y: number, z: number): number
	return (Vector3.new(math.abs(p.X), p.Y, p.Z) - Vector3.new(x, y, z)).Magnitude
end

return Tones
