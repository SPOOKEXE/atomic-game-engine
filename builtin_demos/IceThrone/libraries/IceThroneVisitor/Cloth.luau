--!strict
-- Made by builtin_demos/IceThrone/source/queen/regalia_visitor.py. Do not edit.
--
-- The joints of `visitor-cloak` in parent order, metres of the palace about the visitor's root; `Around` is 0 behind
-- them and 1 at the right front edge. `Parts` lists the joints of each mesh. `Hinges` and `SkirtParts` are the same for
-- `visitor-skirt`: the belt first, then the ring under it, and the way each hinge leans.

export type Joint = { Name: string, Parent: number, At: Vector3, Around: number, Row: number }
export type Hinge = { Name: string, At: Vector3, Out: Vector3 }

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

Cloth.Hinges = {
	{ Name = "Belt", At = Vector3.new(0, 0, 0), Out = Vector3.new(0, 0, 0) },
	{ Name = "Hinge1", At = Vector3.new(1.2176e-17, -0.036364, -0.13704), Out = Vector3.new(6.1232e-17, 0, -1) },
	{ Name = "Hinge2", At = Vector3.new(0.15233, -0.036364, -0.088087), Out = Vector3.new(0.76604, 0, -0.64279) },
	{ Name = "Hinge3", At = Vector3.new(0.19886, -0.036364, 0), Out = Vector3.new(1, 0, 0) },
	{ Name = "Hinge4", At = Vector3.new(0.12782, -0.036364, 0.091105), Out = Vector3.new(0.64279, 0, 0.76604) },
	{ Name = "Hinge5", At = Vector3.new(1.2176e-17, -0.036364, 0.11893), Out = Vector3.new(6.1232e-17, 0, 1) },
	{ Name = "Hinge6", At = Vector3.new(-0.12782, -0.036364, 0.091105), Out = Vector3.new(-0.64279, 0, 0.76604) },
	{ Name = "Hinge7", At = Vector3.new(-0.19886, -0.036364, -1.6782e-17), Out = Vector3.new(-1, 0, -1.2246e-16) },
	{ Name = "Hinge8", At = Vector3.new(-0.15233, -0.036364, -0.088087), Out = Vector3.new(-0.76604, 0, -0.64279) },
} :: { Hinge }

Cloth.SkirtParts = {
	Carpet = { 1, 2, 3, 4, 5, 6, 7, 8, 9 },
	Frost = { 2, 3, 4, 5, 6, 7, 8, 9 },
} :: { [string]: { number } }

return Cloth
