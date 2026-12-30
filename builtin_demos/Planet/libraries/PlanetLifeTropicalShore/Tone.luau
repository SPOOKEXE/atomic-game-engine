--!strict
-- What the coats of these animals share.

local Tone = {}

-- 0 at `low`, 1 at `high`, and soft between them. `low` may be the larger one.
function Tone.Soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

return Tone
