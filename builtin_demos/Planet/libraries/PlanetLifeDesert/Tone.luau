--!strict
-- What the coats of the desert share.

local Tone = {}

-- 0 below `low`, 1 above `high`, and soft between. `low` may be the larger one.
function Tone.Soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- A coat is never of one tone: wide clouds of lighter and darker hair, `size` metres from one to the next.
function Tone.Uneven(colour: Color3, place: Vector3, size: number, strong: number): Color3
	local cloud = math.noise(place.X / size + 3.1, place.Y / size + 7.7, place.Z / size + 1.3)
	local much = 1 + strong * math.clamp(cloud * 1.6, -1, 1)
	return Color3.new(colour.R * much, colour.G * much, colour.B * much)
end

-- How a young one differs from the grown animal: a slighter trunk and a shorter neck on the same long legs. `Rows` turns
-- the rows of a grown spine into its own, `Place` moves what is fixed to head and neck along, and `Grown` says which
-- place of the grown animal a place on the young one is, for the paint. The neck begins at `z` and `y`.
function Tone.Young(z: number, y: number, slight: number, short: number)
	local young = {}
	function young.Place(at: Vector3): Vector3
		return if at.Z < z then Vector3.new(at.X, y + (at.Y - y) * short, z + (at.Z - z) * short) else at
	end
	function young.Grown(at: Vector3): Vector3
		return if at.Z < z then Vector3.new(at.X, y + (at.Y - y) / short, z + (at.Z - z) / short) else at
	end
	function young.Rows(rows: { { number } }): { { number } }
		local own: { { number } } = {}
		for index, row in rows do
			local at = young.Place(Vector3.new(0, row[2], row[1]))
			-- The head stays as large as it is: young ones have big heads.
			local much = if row[1] < z * 1.9 then 0.96 else slight
			own[index] = { at.Z, at.Y, row[3] * much, row[4] * much, row[5] * much }
		end
		return own
	end
	return young
end

return Tone
