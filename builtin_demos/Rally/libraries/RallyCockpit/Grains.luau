--!strict
-- Works out the grain of the cabin's materials in one loop.
--
-- A driver pastes a function in at every call, and the cabin's shader asks for noise some two hundred times: that took it
-- six seconds to compile. Most of those calls differ in two numbers alone, `Fine(rest * 190.0 + 5.0)`. So they stay in the
-- source as they read best, and `Gather` turns them into rows of a table that one loop goes through before the materials
-- are told apart. A material finds its share in `grains`. What it draws stays the same.

local Grains = {}

-- The start of a material in `Surface`: the first one, and each after it.
local FIRST, NEXT = "\n\tif %(kind == (%d+)%) {", "\n\t} else if %(kind == (%d+)%) {"
local END = "\n\t}\n"
local NUMBER = "([%d.]+)"
local THREE = `^vec3%({NUMBER}, {NUMBER}, {NUMBER}%)$`

type Row = { number } -- how much finer along x, y and z, and how far it is shifted

-- The numbers of `rest * fine + shift`, or nil if it is anything else.
local function RowOf(place: string): Row?
	local fine, shift = string.match(place, "^rest %* (.-) %+ ([%d.]+)$")
	if fine == nil then
		fine, shift = string.match(place, "^rest %* (.+)$"), "0"
	end
	if fine == nil then
		return nil
	end
	local x, y, z = string.match(fine, THREE)
	if x == nil then
		x, y, z = fine, fine, fine
	end
	local a, b, c, d = tonumber(x), tonumber(y), tonumber(z), tonumber(shift)
	return if a ~= nil and b ~= nil and c ~= nil and d ~= nil then { a, b, c, d } else nil
end

-- Moves the grain of each `kind` in `surface` into the loop. `surface` is the source from the shader's own functions, `Fine`
-- among them, to the end of `Surface`.
function Grains.Gather(surface: string): string
	local rows: { string } = {}
	local shares: { [number]: string } = {}
	local last, most = 0, 0

	-- One material's part of the source with its grain taken out of the table.
	local function Share(kind: number, body: string): string
		local first = #rows
		local known: { [string]: number } = {}
		local function Slot(row: Row): string
			local text = string.format("vec4(%.7g, %.7g, %.7g, %.7g)", row[1], row[2], row[3], row[4])
			local slot = known[text]
			if slot == nil then
				slot = #rows - first
				known[text] = slot
				table.insert(rows, text)
			end
			return `grains[{slot}]`
		end
		local gathered = string.gsub(body, "%f[%w_]Fine(%b())", function(inside: string): string?
			local row = RowOf(string.sub(inside, 2, -2))
			return if row ~= nil then Slot(row) else nil
		end)
		gathered = string.gsub(gathered, "%f[%w_]Hide(%b())", function(inside: string): string?
			local row = RowOf(string.sub(inside, 2, -2))
			if row == nil then
				return nil
			end
			-- The two places that `Hide` looks at.
			return `Cushion({Slot(row)}, {Slot({ row[1] * 1.7, row[2] * 1.7, row[3] * 1.7, row[4] * 1.7 + 11 })})`
		end)
		shares[kind] = `ivec2({first}, {#rows - first})`
		last, most = math.max(last, kind), math.max(most, #rows - first)
		return gathered
	end

	local start = assert(string.find(surface, "\nvoid Surface(", 1, true), "the cabin has no surface")
	local from, to, kind = string.find(surface, FIRST, start)
	assert(from ~= nil and to ~= nil, "the cabin has no materials")
	local before = string.sub(surface, start, from)
	local parts: { string } = {}
	local at = from + 1
	while true do
		local ahead, over, following = string.find(surface, NEXT, to)
		local stop = ahead or assert(string.find(surface, END, to, true), "the last material has no end")
		table.insert(parts, Share(assert(tonumber(kind)), string.sub(surface, at, stop - 1)))
		at = stop
		if ahead == nil then
			break
		end
		to, kind = over, following
	end
	local after = string.sub(surface, at)

	local list = table.create(last + 1, "ivec2(0)")
	for which, share in shares do
		list[which + 1] = share
	end
	return table.concat({
		string.sub(surface, 1, start),
		`const vec4 GRAINS[{#rows}] = vec4[{#rows}]({table.concat(rows, ", ")});\n`,
		`const ivec2 GRAINS_OF[{last + 1}] = ivec2[{last + 1}]({table.concat(list, ", ")});\n`,
		before,
		`	float grains[{most}];\n	ivec2 share_ = GRAINS_OF[clamp(kind, 0, {last})];\n`,
		"	for (int k = 0; k < share_.y; k++) grains[k] = Fine(rest * GRAINS[share_.x + k].xyz + GRAINS[share_.x + k].w);\n",
		table.concat(parts),
		after,
	})
end

return Grains
