--!strict
-- The ground as the tyres feel it, read from the road's own numbers and not from any mesh.

local Path = require(script.Parent.Parent.RallyTrack.Path)

local REACH = 0.4
local GRAVEL_EDGE = Path.HalfWidth + Path.Shoulder

-- Height, the way up and what it is made of. Four looks at the road, some 13 microseconds.
return function(x: number, z: number): (number, Vector3, string)
	local height = Path.Height(x, z)
	local normal = Vector3.new(height - Path.Height(x + REACH, z), REACH, height - Path.Height(x, z + REACH)).Unit
	local _, aside = Path.Nearest(x, z)
	local off = math.abs(aside)
	return height, normal, if off <= Path.HalfWidth then "Asphalt" elseif off <= GRAVEL_EDGE then "Gravel" else "Grass"
end
