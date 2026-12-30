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

-- Locks of hair that stand off the trunk and break its smooth outline, one triangle each. `rows` are those of the
-- `Spine`, and the locks lie between `from` and `to` along Z, `long` metres each, back and down as hair does.
-- They are painted as the part "Lock". Only near by: call it for level 1.
function Tools.Fur(body: any, rows: { { number } }, from: number, to: number, count: number, long: number)
	-- The skin at a place along the trunk and an angle round it, and the way out of it there.
	local function skin(z: number, angle: number): (Vector3, Vector3)
		local row = 1
		while row < #rows - 1 and rows[row + 1][1] < z do
			row += 1
		end
		local a, b = rows[row], rows[row + 1]
		local t = math.clamp((z - a[1]) / (b[1] - a[1]), 0, 1)
		local x, y = math.cos(angle), math.sin(angle)
		local column = if y > 0 then 4 else 5
		local wide, tall = a[3] + (b[3] - a[3]) * t, a[column] + (b[column] - a[column]) * t
		return Vector3.new(x * wide, a[2] + (b[2] - a[2]) * t + y * tall, z), Vector3.new(x / wide, y / tall, 0).Unit
	end
	for index = 1, count do
		-- Round the trunk by the golden angle, so that no two rows of locks line up.
		local angle = index * 2.39996
		local size = long * (0.7 + 0.6 * (index * 0.61803 % 1))
		local place, out = skin(from + (to - from) * (index - 0.5) / count, angle)
		-- Hair lies along the skin to the back, falls to the ground on the flanks, and its end stands off a little.
		local fall = math.cos(angle) * (if math.cos(angle) > 0 then -0.4 else 0.4) * size
		local over, off = skin(place.Z + size, angle + fall / math.max(math.abs(place.X), 0.05) * math.sign(math.cos(angle)))
		local tip = over + off * size * 0.14
		local way = (tip - place).Unit
		out = (out - way * out:Dot(way)).Unit
		local across = way:Cross(out) * size * 0.15
		local root = place - out * long * 0.04
		local one = body.Point(root + across, (out + across.Unit * 0.35).Unit, "Lock")
		local two = body.Point(root - across, (out - across.Unit * 0.35).Unit, "Lock")
		body.Triangle(two, one, body.Point(tip, (out + way * 0.3).Unit, "Lock"))
	end
end

return Tools
