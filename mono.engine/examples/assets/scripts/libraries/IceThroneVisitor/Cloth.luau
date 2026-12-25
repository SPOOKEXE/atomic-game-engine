--!strict
-- Made by DemoAssets/queen/source/regalia_visitor.py. Do not edit.
--
-- The joints of `visitor-cloak` in parent order, metres of the palace about the visitor's root; `Around` is 0 behind
-- them and 1 at the right front edge. `Parts` lists the joints of each mesh.

export type Joint = { Name: string, Parent: number, At: Vector3, Around: number, Row: number }

local Cloth = {}

Cloth.Joints = {
	{ Name = "Shoulders", Parent = 0, At = Vector3.new(0, 0, 0), Around = 0, Row = 0 },
	{ Name = "Cloth11", Parent = 1, At = Vector3.new(-0.27801, 0.31407, -0.15832), Around = -0.92, Row = 1 },
	{ Name = "Cloth12", Parent = 2, At = Vector3.new(-0.33477, -0.020534, -0.15621), Around = -0.92, Row = 2 },
	{ Name = "Cloth13", Parent = 3, At = Vector3.new(-0.396, -0.38813, -0.15524), Around = -0.92, Row = 3 },
	{ Name = "Cloth21", Parent = 1, At = Vector3.new(-0.37513, 0.31407, 0.072931), Around = -0.48, Row = 1 },
	{ Name = "Cloth22", Parent = 5, At = Vector3.new(-0.39654, -0.020534, 0.10837), Around = -0.48, Row = 2 },
	{ Name = "Cloth23", Parent = 6, At = Vector3.new(-0.43017, -0.38813, 0.15394), Around = -0.48, Row = 3 },
	{ Name = "Cloth31", Parent = 1, At = Vector3.new(0, 0.31407, 0.23507), Around = 0, Row = 1 },
	{ Name = "Cloth32", Parent = 8, At = Vector3.new(0, -0.020534, 0.28966), Around = 0, Row = 2 },
	{ Name = "Cloth33", Parent = 9, At = Vector3.new(0, -0.38813, 0.36434), Around = 0, Row = 3 },
	{ Name = "Cloth41", Parent = 1, At = Vector3.new(0.37513, 0.31407, 0.072931), Around = 0.48, Row = 1 },
	{ Name = "Cloth42", Parent = 11, At = Vector3.new(0.39654, -0.020534, 0.10837), Around = 0.48, Row = 2 },
	{ Name = "Cloth43", Parent = 12, At = Vector3.new(0.43017, -0.38813, 0.15394), Around = 0.48, Row = 3 },
	{ Name = "Cloth51", Parent = 1, At = Vector3.new(0.27801, 0.31407, -0.15832), Around = 0.92, Row = 1 },
	{ Name = "Cloth52", Parent = 14, At = Vector3.new(0.33477, -0.020534, -0.15621), Around = 0.92, Row = 2 },
	{ Name = "Cloth53", Parent = 15, At = Vector3.new(0.396, -0.38813, -0.15524), Around = 0.92, Row = 3 },
} :: { Joint }

Cloth.Parts = {
	Carpet = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 },
	Frost = { 1, 2, 3, 4, 7, 10, 13, 14, 15, 16 },
	Silver = { 1, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 16 },
} :: { [string]: { number } }

return Cloth
