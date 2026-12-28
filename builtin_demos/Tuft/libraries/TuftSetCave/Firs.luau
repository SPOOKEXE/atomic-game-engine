--!strict
-- Firs for close by, placed by their tops: a stem, and boughs all the way down, each crown as wide as it is deep there.
-- The plant kit's spruce is made to be seen from further off: against a bright sky its few boughs are hooks on a pole.

local Nature = require(script.Parent.Parent.TuftNature)
local Plants = require(script.Parent.Parent.TuftNature.Plants)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Chance = Shapes.Chance

-- The angle from one bough to the next, which never puts two over each other.
local GOLDEN = 2.39996

local Firs = {}

-- Where the tip of a fir is, in the frame it is planted in, and how high the fir is.
export type Fir = { Top: Vector3, Tall: number }

local function smooth(from: number, till: number, x: number): number
	local t = math.clamp((x - from) / (till - from), 0, 1)
	return t * t * (3 - 2 * t)
end

-- Plants them all in one bed. `name` also names the mesh of their stems.
function Firs.Plant(name: string, seed: number, firs: { Fir }, at: CFrame, parent: Instance)
	local bed = Nature.Bed(parent, at, name)
	local b = Shapes.New(#firs * 90)
	local plan = Plants.Kinds.Bough
	for tree, fir in firs do
		local top, tall = fir.Top, fir.Tall
		local function down(deep: number): Vector3
			return top - Vector3.yAxis * deep
		end
		Shapes.Tube(b, {
			{ At = down(tall), Radius = tall * 0.021 }, { At = down(tall * 0.5), Radius = tall * 0.012 },
			{ At = down(tall * 0.12), Radius = tall * 0.004 }, { At = down(-0.08), Radius = 0.006 },
		}, { Sides = 8 })
		local count = math.round(36 + tall * 13)
		for index = 1, count do
			local own = seed + tree * 211 + index
			local deep = 0.12 + (tall * 0.94 - 0.12) * ((index - 0.5 * Chance(own, 1, 1)) / count) ^ 0.72
			local reach = (0.2 + 0.46 * deep ^ 0.86) * (0.78 + 0.36 * Chance(own, 2, 1))
			-- The young ones on top point up, the old ones hang.
			local lift = 0.75 - 0.95 * smooth(0, tall * 0.55, deep) + 0.24 * (Chance(own, 3, 1) - 0.5)
			-- `Put` gives each plant a size of its own; this takes it out again.
			local grown = plan.Low + (plan.High - plan.Low) * Chance(own, 1, 61)
			local turned = CFrame.Angles(0, index * GOLDEN + tree, 0) * CFrame.Angles((Chance(own, 4, 1) - 0.5) * 0.6, 0, lift)
			Nature.Put(bed, "Bough", own, CFrame.new(down(deep)) * turned, reach / 2.2 / grown)
		end
	end
	Nature.Flush(bed)
	Shapes.Part(`{name}Stems`, Shapes.Finish(b, `Cave{name}Stems`, true), Nature.Material("BarkOak", { Metres = 0.9 }), at, parent)
end

return Firs
