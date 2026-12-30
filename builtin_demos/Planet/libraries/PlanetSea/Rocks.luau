--!native
--!strict
--!optimize 2
-- The heads of a coral reef: rocks that corals have built, steep at their sides and uneven on top. Their height is a
-- formula, so whoever stands corals on one need not ask the ground.

local Mesh = require(script.Parent.Parent.ReefKit.Mesh)

local Rocks = {}

-- Metres to the side of one of size 1, and how many forms there are.
Rocks.Wide = 4
Rocks.Forms = 4

-- Metres over the ground at `x` and `z` metres from the middle, below zero outside.
function Rocks.Height(form: number, x: number, z: number): number
	local turn, far = math.atan2(z, x), math.sqrt(x * x + z * z)
	local side = Rocks.Wide * (0.8 + 0.15 * math.sin(turn * 2 + form * 1.9) + 0.08 * math.sin(turn * 5 + form * 4.1) + 0.03 * math.sin(turn * 9 + form))
	local q = far / side
	if q >= 1 then
		return (1 - q) * 5
	end
	local dome = (1 - q ^ 4) ^ 0.62 * (1.75 + 0.35 * math.sin(form * 2.3) - 0.45 * q)
	local humps = math.sin(x * 1.25 + form * 3) * math.sin(z * 1.1 + form * 5) * 0.34 + math.sin(x * 2.9 + form) * math.sin(z * 2.6 + form * 2) * 0.14
	return dome + humps * (1 - q * q)
end

function Rocks.Normal(form: number, x: number, z: number): Vector3
	local e = 0.12
	return Vector3.new(
		Rocks.Height(form, x - e, z) - Rocks.Height(form, x + e, z),
		2 * e,
		Rocks.Height(form, x, z - e) - Rocks.Height(form, x, z + e)
	).Unit
end

-- Free row 0: how open, metres over the ground, a number of its own, 0.
function Rocks.Make(form: number, level: number): Mesh.Builder
	local around = if level == 0 then 40 elseif level == 1 then 22 else 12
	local rings = if level == 0 then 14 elseif level == 1 then 8 else 5
	local b = Mesh.New((around + 1) * (rings + 1))
	for ring = 0, rings do
		-- Closer together where it falls off.
		local q = (1 - (1 - ring / rings) ^ 1.8) * 1.12
		for index = 0, around do
			local turn = index % around / around * math.pi * 2
			local side = Rocks.Wide * (0.8 + 0.15 * math.sin(turn * 2 + form * 1.9) + 0.08 * math.sin(turn * 5 + form * 4.1) + 0.03 * math.sin(turn * 9 + form))
			local x, z = math.cos(turn) * side * q, math.sin(turn) * side * q
			local high = Rocks.Height(form, x, z)
			local point = Mesh.Point(b, Vector3.new(x, high, z), Vector3.yAxis, index / around, q)
			Mesh.Row(b, 0, math.clamp(0.35 + high * 0.45, 0.2, 1), high, form / Rocks.Forms, 0)
			if ring == 0 then
				Mesh.Weld(b, point, 0)
			elseif index == around then
				Mesh.Weld(b, point, point - around)
			end
		end
	end
	Mesh.Grid(b, 0, around + 1, rings + 1)
	return b
end

return Rocks
