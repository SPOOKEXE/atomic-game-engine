--!strict
-- The big animals of the reef: sharks, a hammerhead, a turtle, a manta and a ray.

local Paths = require(script.Paths)
local Shark = require(script.Shark)

local Beasts = {}

-- Where an animal is at a second of the film, looking along -Z, or nil when it is not in it then. The names are
-- those in `Paths`: `Shark1` to `Shark3`, `Grey1` to `Grey3`, `Hammer`, `Turtle` and `Manta`.
function Beasts.Place(name: string, clock: number): CFrame?
	return (Paths.Place(name, clock))
end

-- Out of everything's sight, for an animal that is not in this shot.
local AWAY = CFrame.new(0, 2000, 0)

type One = { Way: Paths.Way, Part: MeshPart, Middle: Vector3, Shown: boolean }
local all: { One } = {}

function Beasts.Build(stage: any)
	for index, way in Paths.Ways do
		if way.Kind == "Reef" or way.Kind == "Blacktip" then
			local part = Shark.New(way.Name, way.Kind, way.Size, index, stage.Root)
			part.CFrame = AWAY
			table.insert(all, { Way = way, Part = part, Middle = part:GetAttribute("Middle") :: Vector3, Shown = false })
			stage.Pause()
		end
	end
end

function Beasts.Step(clock: number, _eye: CFrame)
	for _, one in all do
		local frame, turn, climb = Paths.Place(one.Way.Name, clock)
		if frame == nil then
			if one.Shown then
				one.Shown = false
				one.Part.CFrame = AWAY
			end
			continue
		end
		one.Shown = true
		one.Part.CFrame = frame * CFrame.new(one.Middle)
		Shark.Swim(one.Part, one.Way, clock, Paths.Metres(one.Way.Name, clock), turn, climb)
	end
end

return Beasts
