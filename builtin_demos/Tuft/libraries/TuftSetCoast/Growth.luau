--!strict
-- What grows on the cliffs: on every tread some grass, fern, ivy or a bush, and spruces on the land behind the edge.

local Cliffs = require(script.Parent.Cliffs)
local Fracture = require(script.Parent.Fracture)
local Pace = require(script.Parent.Parent.TuftShow.Pace)
local Nature = require(script.Parent.Parent.TuftNature)

local Growth = {}

local chance = Fracture.Chance

export type Sort = {
	Kind: string,
	-- To a square metre.
	Density: number,
	Scale: number?,
	-- How much of that grows at a place, 0 to 1.
	Keep: ((place: Vector3) -> number)?,
}

-- Puts plants on treads. Everything is one field.
function Growth.Plant(name: string, seed: number, treads: { Cliffs.Tread }, sorts: { Sort }, at: CFrame, parent: Instance)
	local bed = Nature.Bed(parent, at, name)
	for number, sort in sorts do
		for index, tread in treads do
			if index % 256 == 0 then
				Pace.Work(256)
			end
			-- Drifts: thick in one place and bare in the next.
			local drift = math.clamp(math.noise(tread.At.X * 0.23 + number * 5, tread.At.Z * 0.23, tread.At.Y * 0.2 + seed) * 2.6 + 0.55, 0, 1.4)
			local keep = if sort.Keep then sort.Keep(tread.At) else 1
			local wanted = tread.Area * sort.Density * drift * keep + chance(index, number, seed)
			for one = 1, math.min(math.floor(wanted), 60) do
				local own = index * 61 + one
				local place = tread.At + tread.Along * chance(own, number, seed + 1) + tread.Over * chance(own, number, seed + 2)
				local turn = CFrame.Angles((chance(own, number, seed + 3) - 0.5) * 0.3, chance(own, number, seed + 4) * 2 * math.pi, (chance(own, number, seed + 5) - 0.5) * 0.3)
				Nature.Put(bed, sort.Kind, own + number * 977, CFrame.new(place - Vector3.yAxis * 0.03) * turn, sort.Scale)
			end
		end
	end
	Nature.Flush(bed)
end

return Growth
