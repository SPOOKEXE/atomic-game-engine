--!strict
-- Small helpers that the coats and bodies of the boreal animals share.

local Tools = {}

-- 0 up to `low`, 1 from `high` on, and smooth in between. `low` may be the larger one.
function Tools.Soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- Uneven tone along the coat: light and dark locks some `size` metres long. Multiplies a colour.
function Tools.Locks(colour: Color3, p: Vector3, size: number, strong: number): Color3
	local k = 1 + strong * (math.noise(p.X / size + 7.3, p.Y / size + 1.7, p.Z / size * 0.6) + 0.5 * math.noise(p.X / size * 2.3, p.Y / size * 2.1 + 4.1, p.Z / size * 1.4))
	return Color3.new(colour.R * k, colour.G * k, colour.B * k)
end

-- A flat plate seen from both sides, such as the palm of an antler: a fan from `middle` over `rim`, thickest in the
-- middle. `body` is what `Build` gets.
function Tools.Plate(body: any, middle: Vector3, rim: { Vector3 }, thick: number)
	-- The way the whole plate looks.
	local out = Vector3.zero
	for index = 1, #rim - 1 do
		out += (rim[index] - middle):Cross(rim[index + 1] - middle)
	end
	out = if out.Y < 0 then -out.Unit else out.Unit
	for face = 1, -1, -2 do
		local up = out * face
		local centre = body.Point(middle + up * thick, up, "Horn", 1)
		local points: { number } = {}
		for index, at in rim do
			points[index] = body.Point(at, up, "Horn", 1)
		end
		for index = 1, #rim - 1 do
			local a, b = rim[index], rim[index + 1]
			-- Counter-clockwise from the side that this face looks to.
			if (a - middle):Cross(b - middle):Dot(up) > 0 then
				body.Triangle(centre, points[index], points[index + 1])
			else
				body.Triangle(centre, points[index + 1], points[index])
			end
		end
	end
end

return Tools
