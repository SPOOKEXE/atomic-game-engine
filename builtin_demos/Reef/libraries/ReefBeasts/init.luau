--!strict
-- The big animals of the reef: sharks, a hammerhead, a turtle, a manta and a ray.

local Shots = require(script.Parent.ReefShow.Shots)
local Loft = require(script.Parent.ReefForms.Loft)
local Manta = require(script.Parent.ReefForms.Manta)
local Paths = require(script.Paths)
local Shark = require(script.Parent.ReefForms.Shark)
local Turtle = require(script.Parent.ReefForms.Turtle)

local Beasts = {}

-- Where an animal is at a second of the film, looking along -Z, or nil when it is not in it then. The names are
-- those in `Paths`: `Far`, `Shark1` to `Shark3`, `Grey1` to `Grey3`, `Hammer`, `Turtle`,
-- `Manta` and `Ray`.
function Beasts.Place(name: string, clock: number): CFrame?
	return (Paths.Place(name, clock))
end

-- Out of everything's sight, for an animal that is not in this shot.
local AWAY = CFrame.new(0, 2000, 0)

type One = {
	Way: Paths.Way,
	Part: MeshPart,
	Middle: CFrame,
	Shown: boolean,
	Swim: (one: One, clock: number, turn: number, climb: number) -> CFrame?,
}
local all: { One } = {}

-- Each kind moves its own body. What it returns is laid on its place: a dip of the nose, a push forward.
local function SharkSwims(one: One, clock: number, turn: number, climb: number): CFrame?
	Shark.Swim(one.Part, one.Way, clock, Paths.Metres(one.Way.Name, clock), turn, climb)
	return nil
end

local function TurtleSwims(one: One, clock: number, turn: number, _climb: number): CFrame?
	-- It looks about, and now and then across at whoever swims beside it.
	local glance = math.clamp(math.sin(clock * 0.8 + 0.4) * 2 - 0.6, 0, 1)
	Turtle.Swim(one.Part, clock, turn * 0.5 + 0.55 * glance, 0.10 * math.sin(clock * 0.53) + 0.1)
	return Turtle.Heave(clock, one.Way.Size)
end

local function MantaSwims(one: One, clock: number, turn: number, _climb: number): CFrame?
	-- It works on its way in and glides over the eye.
	local start = Shots.Named(one.Way.Shot)
	local since = clock - start
	local glide = Loft.Smooth(3.4, 5, since) * (1 - Loft.Smooth(6.8, 8.4, since))
	Manta.Swim(one.Part, "Manta", clock, 1 - 0.6 * glide, turn * one.Way.Size)
	return nil
end

local function RaySwims(one: One, clock: number, turn: number, _climb: number): CFrame?
	local gone = math.clamp(Paths.Metres(one.Way.Name, clock) / 0.25, 0, 1)
	Manta.Swim(one.Part, "Ray", clock, 0.04 + 0.96 * gone, turn)
	return nil
end

type Kind = {
	Make: (name: string, kind: string, size: number, seed: number, parent: Instance) -> MeshPart,
	Swim: (one: One, clock: number, turn: number, climb: number) -> CFrame?,
}
local KINDS: { [string]: Kind } = {
	Reef = { Make = Shark.New, Swim = SharkSwims },
	Far = { Make = Shark.New, Swim = SharkSwims },
	Blacktip = { Make = Shark.New, Swim = SharkSwims },
	Hammer = { Make = Shark.New, Swim = SharkSwims },
	Turtle = { Make = Turtle.New, Swim = TurtleSwims },
	Manta = { Make = Manta.New, Swim = MantaSwims },
	Ray = { Make = Manta.New, Swim = RaySwims },
}

function Beasts.Build(stage: any)
	for index, way in Paths.Ways do
		local kind = KINDS[way.Kind]
		local part = kind.Make(way.Name, way.Kind, way.Size, index, stage.Root)
		part.CFrame = AWAY
		local middle = CFrame.new(part:GetAttribute("Middle") :: Vector3)
		table.insert(all, { Way = way, Part = part, Middle = middle, Shown = false, Swim = kind.Swim })
		stage.Pause()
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
		local own = one.Swim(one, clock, turn, climb)
		one.Part.CFrame = (if own then frame * own else frame) * one.Middle
	end
end

return Beasts
