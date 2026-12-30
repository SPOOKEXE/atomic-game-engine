--!strict
-- How far `x` is on the way from `low` to `high`, 0 to 1 with soft ends. `low` may be the larger one.
return function(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end
