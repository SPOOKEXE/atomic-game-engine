--!strict
-- All small and middle fish of the reef. A school is one mesh, and its shader puts every fish of it where it is at
-- a second of the film. This module says when a school is there and what it keeps away from.
--
-- In `ReefForms`, `Species` has the outlines, `Body` makes meshes of them, `Swim` is how they move and `Paint` how they
-- look.
-- `Lay` finds each fish a place that is clear of the ground, and `Plan` says which schools there are.

local Library = script.Parent
local Shots = require(Library.ReefShow.Shots)
local Lay = require(script.Lay)
local Plan = require(script.Plan)
local Schools = require(Library.ReefForms.Schools)

local Fish = {}

-- A place and the metres to keep from it.
type Ball = { At: Vector3, Wide: number }

type Live = {
	Part: MeshPart,
	-- The shot it belongs to begins and ends here, or nil if it is always there.
	Start: number?,
	Finish: number,
	-- Where the line of a school on its way ends, from the part.
	To: Vector3,
	-- How far from the eye it keeps, and the big animals it fears, or nil for those of the shot that is on.
	Shy: number,
	Fears: { string }?,
	-- How many places it can keep away from at once.
	Slots: number,
	Shown: boolean,
	Home: CFrame,
	-- For a school that belongs to no shot: the ones it is there in, or nil for all.
	Seen: { [number]: boolean }?,
}

local live: { Live } = {}
-- The names of the shots by their number.
local NAMES: { [number]: string } = {}
local SLOTS = { "fear", "other", "bend" }
local NONE = Rect.new(0, 0, 0, 0)
-- Where a school waits while another shot is on.
local AWAY = CFrame.new(0, -900, 0)

-- Where a big animal is, once the library of those is there.
local animalAt: ((string, number) -> CFrame?)? = nil

local function Add(school: Schools.School, shot: string?, bend: Rect?, to: Vector3?, shy: number, fears: { string }?): Live
	local start, seconds: number? = nil, 0
	if shot then
		local from, long = Shots.Named(shot)
		start, seconds = from, long
	end
	local one: Live = {
		Part = school.Part,
		Start = start,
		Finish = (start or 0) + (seconds or 0),
		To = to or Vector3.zero,
		Shy = shy,
		Fears = fears,
		Slots = if bend then 2 else 3,
		Shown = false,
		Home = school.Part.CFrame,
	}
	school.Part.CFrame = AWAY
	if bend then
		one.Part:SetMaterialParameter("bend", bend)
	end
	table.insert(live, one)
	return one
end

-- Which big animals the fish of a shot keep away from.
local FEARS: { [string]: { string } } = {
	Shark = { "Shark1", "Shark2" },
	Turtle = { "Turtle" },
	Blue = { "Hammer" },
	Manta = { "Manta" },
}

-- The shots whose eye comes as near to a place as this.
local function Within(at: Vector3, metres: number): { [number]: boolean }
	local found: { [number]: boolean } = {}
	for index = 1, Shots.Count do
		local start = Shots.Start(index)
		local finish = if index < Shots.Count then Shots.Start(index + 1) else Shots.Length
		for step = 0, 5 do
			local eye = Shots.View(start + (finish - start) * (step + 0.01) / 5.02).Frame.Position
			if (eye - at).Magnitude < metres then
				found[index] = true
				break
			end
		end
	end
	return found
end

function Fish.Build(stage: any)
	table.clear(live)
	for name in FEARS do
		NAMES[Shots.At((Shots.Named(name)))] = name
	end
	local beasts = Library:FindFirstChild("ReefBeasts")
	local paths = beasts and beasts:FindFirstChild("Paths")
	if paths then
		local taken, found = pcall(function(): any
			return (require :: any)(paths)
		end)
		animalAt = if taken then found.Place else nil
	end
	for index, home in Plan.Homes do
		local close, afar = Lay.Cloud(home, index, stage.Root)
		local shy = if home.Kind == "Sweeper" then 1.15 else 0.7
		local size = home.Half.Magnitude
		local seen, near = Within(home.At, size + 26), Within(home.At, size + 3)
		Add(close, nil, nil, nil, shy).Seen = near
		for number in near do
			seen[number] = nil
		end
		Add(afar, nil, nil, nil, shy).Seen = seen
		stage.Pause()
	end
	for index, travel in Plan.Travels do
		local _, seconds = Shots.Named(travel.Shot)
		local school, line = Lay.Stream(travel, seconds, index + 40, stage.Root)
		Add(
			school,
			travel.Shot,
			Rect.new(line.Bend.X, line.Bend.Y, line.Bend.Z, line.Lead),
			line.Finish,
			0.45
		)
		stage.Pause()
	end
	Add(Lay.Mill(Plan.Ball, 90, stage.Root), "Blue", nil, nil, 0, { "Grey1", "Grey2", "Grey3" })
	for index, one in Plan.Lone do
		local fish = { Lay.One(Vector3.zero, one.Size, 0.3 + index * 0.17, one.Dart, one.Every, one.Facing, 0.6, 0) }
		Add(Schools.New(`{one.Kind} {index}`, one.Kind, "Hero", fish, CFrame.new(Lay.Free(one.At, one.Size + 0.1)), 1.5, stage.Root), nil, nil, nil, 0.4)
	end
	-- Clownfish in the arms of their anemone: a big one, her mate and the young.
	local bed = stage.Root:GetAttribute("Anemone")
	local crown = if typeof(bed) == "CFrame" then bed else CFrame.new(5.8, -11.45, 1.25)
	local at = Lay.One
	Add(
		Schools.New("Clownfish", "Clown", "Hero", {
			at(Vector3.new(-0.08, 0.07, 0.17), 0.185, 0.21, 0.09, 3.6, -1.0, 1.2, 1),
			at(Vector3.new(0.17, 0.05, 0.10), 0.145, 0.47, 0.10, 2.8, 0.9, 1.2, 1),
			at(Vector3.new(0.05, 0.13, -0.10), 0.115, 0.83, 0.11, 2.4, -2.0, 1.5, 1),
			at(Vector3.new(-0.25, 0.03, 0.04), 0.09, 0.64, 0.08, 2, 0.4, 1.5, 1),
			at(Vector3.new(0.27, 0.02, -0.08), 0.075, 0.09, 0.08, 1.8, 2.2, 1.5, 1),
			at(Vector3.new(-0.05, 0.02, 0.29), 0.065, 0.37, 0.07, 1.7, 1.3, 1.5, 1),
		}, CFrame.new(crown.Position), 1, stage.Root),
		nil,
		nil,
		nil,
		0
	)
end

-- An animal and the metres that fish keep from its middle, as a vec4.
local function Fear(name: string, clock: number): Rect
	local place = animalAt and animalAt(name, clock)
	if not place then
		return NONE
	end
	local at = place.Position
	return Rect.new(at.X, at.Y, at.Z, if name == "Manta" then 1.9 elseif name == "Turtle" then 1 else 1.5)
end

function Fish.Step(clock: number, eye: CFrame)
	local fears: { [string]: Rect } = {}
	local shot = Shots.At(clock)
	local here = FEARS[NAMES[shot]] or {}
	local function of(name: string): Rect
		local known = fears[name] or Fear(name, clock)
		fears[name] = known
		return known
	end
	for _, one in live do
		local start = one.Start
		local shown = if start then clock >= start and clock < one.Finish else one.Seen == nil or one.Seen[shot] == true
		if shown ~= one.Shown then
			one.Shown = shown
			one.Part.CFrame = if shown then one.Home else AWAY
		end
		if not shown then
			continue
		end
		local part, to = one.Part, one.To
		part:SetMaterialParameter("finish", Rect.new(to.X, to.Y, to.Z, clock - (start or 0)))
		-- The big animals come first, then the eye. A school on its way has room for two in all, others for three.
		local slot = 1
		for _, name in one.Fears or here do
			if slot <= one.Slots then
				part:SetMaterialParameter(SLOTS[slot], of(name))
				slot += 1
			end
		end
		if slot <= one.Slots then
			part:SetMaterialParameter(SLOTS[slot], Rect.new(eye.X, eye.Y, eye.Z, one.Shy))
			slot += 1
		end
		for rest = slot, one.Slots do
			part:SetMaterialParameter(SLOTS[rest], NONE)
		end
	end
end

return Fish
