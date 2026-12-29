--!strict
-- The big animals of the reef: sharks, a hammerhead, a turtle, a manta and a ray.

local Paths = require(script.Paths)

local Beasts = {}

-- Where an animal is at a second of the film, looking along -Z, or nil when it is not in it then. The names are
-- those in `Paths`: `Shark1` to `Shark3`, `Grey1` to `Grey3`, `Hammer`, `Turtle` and `Manta`.
function Beasts.Place(name: string, clock: number): CFrame?
	return (Paths.Place(name, clock))
end

function Beasts.Build(_stage: any) end

return Beasts
