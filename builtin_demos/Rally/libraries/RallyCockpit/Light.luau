--!strict
-- What every vertex of the cabin sees of the light: how much of the windscreen, the left and the right window gets past
-- all that stands between, against what the bare opening would give, and how open it lies to its near surroundings.
-- Worked out beforehand, with the driver at the wheel, by builtin_demos/Rally/source/cockpit/light.py. Run that again after
-- any change of a shape: marks of another count of vertices are not used.

local LightMarks = require(script.Parent.LightMarks)

local Light = {}

-- The first of the 64 letters that stand for a number, the one that is left out of them, and the one before a letter
-- that says how often the last vertex comes again.
local FIRST, LEFT_OUT, AGAIN = 35, 92, 126
-- What the highest letter stands for. The letters run with the square root, as the eye sees the dark ones apart.
local MOST = { 1.9, 1.9, 1.9, 1 }

-- Four floats to a vertex, or nothing if the marks belong to another shape. Vertices past the marked ones see all.
function Light.Of(name: string, count: number): buffer?
	local marks = LightMarks[name]
	if marks == nil or marks.Count ~= count then
		return nil
	end
	local worth = table.create(4 * 128, 0)
	for code = FIRST, FIRST + 64 do
		local step = if code > LEFT_OUT then code - FIRST - 1 else code - FIRST
		for place = 1, 4 do
			worth[(place - 1) * 128 + code + 1] = (step / 63) ^ 2 * MOST[place]
		end
	end
	local text = buffer.fromstring(marks.Text)
	local out = buffer.create(count * 16)
	local from, to = 0, 0
	while from < buffer.len(text) do
		local code = buffer.readu8(text, from)
		if code == AGAIN then
			local step = buffer.readu8(text, from + 1)
			for _ = 1, if step > LEFT_OUT then step - FIRST - 1 else step - FIRST do
				buffer.copy(out, to, out, to - 16, 16)
				to += 16
			end
			from += 2
		else
			for place = 0, 3 do
				buffer.writef32(out, to + place * 4, worth[place * 128 + buffer.readu8(text, from + place) + 1])
			end
			from += 4
			to += 16
		end
	end
	return out
end

return Light
