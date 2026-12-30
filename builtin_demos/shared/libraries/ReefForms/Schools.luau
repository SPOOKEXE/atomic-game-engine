--!native
--!strict
--!optimize 2
-- Makes schools: one mesh of so many fish of a kind, and the part that swims with it.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Kit = script.Parent.Parent.ReefKit
local Look = require(Kit.Look)
local Mesh = require(Kit.Mesh)
local Body = require(script.Parent.Body)
local Paint = require(script.Parent.Paint)
local Species = require(script.Parent.Species)
local Swim = require(script.Parent.Swim)

local Schools = {}

-- The three free rows of one fish, as `Swim` tells them.
export type One = {
	Place: Vector3,
	Seed: number,
	Size: number,
	Pace: number,
	Mode: number,
	Set: { number },
}

export type School = {
	Part: MeshPart,
	Name: string,
	Count: number,
	Triangles: number,
}

local materials: { [boolean]: Material } = {}

-- What all fish wear. `round` is for schools on a ball, as `Swim.Round` has them, and `coats` is what `Paint.Coats` gives
-- for kinds that were added. The first call says it for all.
function Schools.Dress(round: boolean, coats: string?): Material
	local material = materials[round]
	if material == nil then
		local swim, paint = if round then Swim.Round else Swim.Vertex, if round then Paint.Round else Paint.Surface
		local name = if round then "ReefFishRound" else "ReefFish"
		material = Look.Material(name, Look.Shader(`{name}Look`, swim .. "\n" .. Species.Constants() .. (if round then coats or Paint.Plain else "") .. paint), { Pictures = { lines = "stripes" } })
		materials[round] = material
	end
	return material
end

local bodies: { [string]: Mesh.Builder } = {}

local function BodyOf(kind: string, detail: string): Mesh.Builder
	local key = kind .. detail
	if bodies[key] == nil then
		bodies[key] = Body.Make(Species.Kinds[kind], (Body :: any)[detail])
	end
	return bodies[key]
end

-- The mesh of a school of a kind. `detail` is `Speck`, `Far`, `Near` or `Hero`, `reach` the metres that a fish may be
-- from its middle.
function Schools.Shape(name: string, kind: string, detail: string, fish: { One }, reach: number): Mesh.Shape
	local index = Species.Kinds[kind].Index
	local whole = Mesh.Repeat(BodyOf(kind, detail), #fish, function(copy: number, rows: buffer)
		local one = fish[copy + 1]
		local place, set = one.Place, one.Set
		buffer.writef32(rows, 0, place.X)
		buffer.writef32(rows, 4, place.Y)
		buffer.writef32(rows, 8, place.Z)
		buffer.writef32(rows, 12, one.Seed)
		buffer.writef32(rows, 16, one.Size)
		buffer.writef32(rows, 20, one.Pace)
		buffer.writef32(rows, 24, index)
		buffer.writef32(rows, 28, one.Mode)
		for number = 1, 4 do
			buffer.writef32(rows, 28 + number * 4, set[number] or 0)
		end
	end)
	-- The shader takes the part's place for the zero of the school, so the middle of the bounds has to be there.
	local half = whole.High:Max(-whole.Low)
	whole.Low, whole.High = -half, half
	return Mesh.Finish(whole, `ReefFish {name}`, false, reach)
end

-- A school with a part of its own at `at`.
function Schools.New(name: string, kind: string, detail: string, fish: { One }, at: CFrame, reach: number, parent: Instance): School
	local shape = Schools.Shape(name, kind, detail, fish, reach)
	local part = Mesh.Part(name, shape, Schools.Dress(false), at, parent)
	part:SetAttribute("OnCut", true)
	-- What is far off or tiny costs the shadow maps more than its shadow is worth.
	part.CastShadow = detail == "Near" or detail == "Hero"
	return { Part = part, Name = name, Count = #fish, Triangles = shape.Triangles }
end

return Schools
