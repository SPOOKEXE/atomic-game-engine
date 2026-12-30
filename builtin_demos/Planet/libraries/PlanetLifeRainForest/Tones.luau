--!strict
-- What the coats of this forest share.

local Tones = {}

-- 0 below `low`, 1 above `high` and soft between them. The other way round where `low` is the higher one.
function Tones.Soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

return Tones
