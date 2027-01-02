--!strict
-- What grows on dead wood at the edge: caps of a tan fungus in clumps, and a bare snag. Each is one mesh.

local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Skins = require(script.Parent.Parent.TuftNature.Skins)

local Growth = {}

local Chance = Shapes.Chance

-- The side of a cap from its foot round to its top: X out and Y up, for a cap one metre across.
local CAP = {
	Vector2.new(0.09, -0.3), Vector2.new(0.11, -0.12), Vector2.new(0.3, -0.05), Vector2.new(0.46, -0.03), Vector2.new(0.5, 0.05),
	Vector2.new(0.45, 0.16), Vector2.new(0.33, 0.25), Vector2.new(0.17, 0.3), Vector2.new(0.001, 0.315),
}
local SIDES = 14

-- Clumps of caps. Each place is where the clump sits, +Y out of the wood and a little up; `size` is the
-- width of its largest cap in metres.
function Growth.Caps(name: string, clumps: { { At: CFrame, Size: number, Count: number } }, at: CFrame, parent: Instance)
	local b = Shapes.New(#clumps * 5 * #CAP * (SIDES + 1))
	local index = 0
	for _, clump in clumps do
		for one = 1, clump.Count do
			index += 1
			local size = clump.Size * (if one == 1 then 1 else 0.45 + 0.4 * Chance(41, index, 1))
			local round = (one + Chance(41, index, 2) * 0.6) * 2.4
			local from = if one == 1 then 0 else clump.Size * (0.42 + 0.35 * Chance(41, index, 3))
			local frame = clump.At
				* CFrame.new(math.cos(round) * from, -0.12 * from, math.sin(round) * from)
				* CFrame.Angles((Chance(41, index, 4) - 0.5) * 0.7, round, (Chance(41, index, 5) - 0.5) * 0.7)
			local first = b.Count
			for row, place in CAP do
				for side = 0, SIDES do
					local angle = side % SIDES / SIDES * 2 * math.pi
					local way = Vector3.new(math.cos(angle), 0, math.sin(angle))
					local out = place.X * (1 + 0.22 * math.noise(way.X * 1.3 + index, row * 0.1, way.Z * 1.3))
					local point = Shapes.Point(b, frame:PointToWorldSpace((way * out + Vector3.yAxis * place.Y) * size), frame:VectorToWorldSpace(way), side * 0.05, row * 0.05)
					if side == SIDES then
						Shapes.Weld(b, point, point - SIDES)
					end
				end
			end
			for row = 0, #CAP - 2 do
				for side = 0, SIDES - 1 do
					local a = first + row * (SIDES + 1) + side
					local c = a + SIDES + 1
					Shapes.Triangle(b, a, c, a + 1)
					Shapes.Triangle(b, a + 1, c, c + 1)
				end
			end
		end
	end
	local look = Skins.Make({ Skin = "Canvas", Metres = 0.9, Tint = Color3.new(0.78, 0.47, 0.2), Rough = 0.5, Relief = 0.25 })
	Shapes.Part(name, Shapes.Finish(b, `Valley{name}`, true), look, at, parent)
end

-- A dead tree without bark: a crooked stem and what is left of its branches.
function Growth.Snag(seed: number, tall: number, at: CFrame, parent: Instance)
	local b = Shapes.New(4000)
	local function limb(from: Vector3, way: Vector3, long: number, thick: number, depth: number, salt: number)
		local knots: { Shapes.Knot } = {}
		local place, going = from, way
		local STEPS = 8
		for step = 0, STEPS do
			knots[step + 1] = { At = place, Radius = thick * (1 - 0.82 * step / STEPS) }
			local index = salt * 20 + step
			going = (going + Vector3.new(Chance(seed, index, 1) - 0.5, Chance(seed, index, 2) - 0.42, Chance(seed, index, 3) - 0.5) * 0.55).Unit
			place += going * long / STEPS
		end
		Shapes.Tube(b, knots, { Sides = if depth == 0 then 12 else 7, Close = true })
		if depth >= 2 then
			return
		end
		for branch = 1, if depth == 0 then 5 else 3 do
			local index = salt * 7 + branch
			local on = knots[math.clamp(3 + branch + math.floor(Chance(seed, index, 4) * 2), 2, STEPS)]
			local turn = (branch + Chance(seed, index, 5)) * 2.3
			local side = Vector3.new(math.cos(turn), 0.35 + 0.5 * Chance(seed, index, 6), math.sin(turn)).Unit
			limb(on.At, side, long * (0.36 + 0.22 * Chance(seed, index, 7)), on.Radius * 0.62, depth + 1, salt * 5 + branch)
		end
	end
	limb(Vector3.zero, Vector3.new(0.12, 1, 0.05).Unit, tall, tall * 0.045, 0, 1)
	Shapes.Part("Snag", Shapes.Finish(b, `ValleySnag{seed}`, true), Skins.Make({ Skin = "Oak", Metres = 0.7, Along = true, Moss = 0.35, Relief = 1.1 }), at, parent)
end

return Growth
