--!strict
-- All of the car's meshes as plain numbers, before any of it is an instance. Runs outside the engine too.

local Fittings = require(script.Parent.Fittings)
local Lettering = require(script.Parent.Lettering)
local Mesher = require(script.Parent.Mesher)
local Shades = require(script.Parent.Shades)
local Shell = require(script.Parent.Shell)

local Build = {}

type Shade = { Count: number, Extent: number, Text: string }

-- Reads the shade that Blender cast for a mesh: one letter a vertex, 64 steps, the root of the free share. Letters start
-- at 35 and leave out 92. A shade cast from another shape than this one would lie in the wrong places, so it is not used.
local function Shaded(name: string, mesh: Mesher.Mesher, shade: Shade?)
	if shade == nil then
		return
	end
	local extent = 0
	for _, at in mesh.Positions do
		extent += math.abs(at.x) + math.abs(at.y) + math.abs(at.z)
	end
	if shade.Count ~= #mesh.Positions or math.abs(shade.Extent - extent) > 1 then
		warn(`RallyBody: the baked shade of {name} is older than its shape, run builtin_demos/Rally/source/body/shade.py`)
		return
	end
	local free = table.create(shade.Count, 1)
	for index = 1, shade.Count do
		local letter = string.byte(shade.Text, index)
		local root = (letter - (if letter > 92 then 36 else 35)) / 63
		-- Steeper than the share itself: the frame lights a gap from all sides, and dark wet paint passes little on.
		free[index] = root * root * root
	end
	mesh.Free = free
end

-- `Paint` holds the painted panels, `Trim` what is dark, `Bright` metal and lamp dishes, `Glass` what is seen through.
function Build.Meshes(): Shell.Parts
	local parts: Shell.Parts = { Paint = Mesher.new(), Trim = Mesher.new(), Bright = Mesher.new(), Glass = Mesher.new() }
	Shell.Build(parts)
	Fittings.Build(parts)
	Lettering.Build(parts)
	Shaded("Paint", parts.Paint, Shades.Paint)
	Shaded("Trim", parts.Trim, Shades.Trim)
	Shaded("Bright", parts.Bright, Shades.Bright)
	return parts
end

return Build
