--!strict
-- The ground as the tyres feel it, read from the road's own numbers and not from any mesh.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Puddle = require(script.Parent.Parent.RallyTrack.Puddle)

local REACH = 0.4
local GRAVEL_EDGE = Path.HalfWidth + Path.Shoulder

-- Height, the way up, what it is made of and how much water stands there. Four looks at the road, some 13 microseconds.
return function(x: number, z: number): (number, Vector3, string, number)
	local height = Path.Height(x, z)
	local normal = Vector3.new(height - Path.Height(x + REACH, z), REACH, height - Path.Height(x, z + REACH)).Unit
	local along, aside = Path.Nearest(x, z)
	local off = math.abs(aside)
	if off <= Path.HalfWidth then
		return height, normal, "Asphalt", Puddle.At(along, aside)
	end
	return height, normal, if off <= GRAVEL_EDGE then "Gravel" else "Grass", 0
end
