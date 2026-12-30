--!native
--!strict
--!optimize 2
-- Makes schools: one mesh of so many fish of a kind, and the part that swims with it.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Kit = script.Parent.Parent.ReefKit
local Look = require(Kit.Look)
local Mesh = require(Kit.Mesh)
local Body = require(script.Parent.Parent.ReefForms.Body)
local Paint = require(script.Parent.Parent.ReefForms.Paint)
local Species = require(script.Parent.Parent.ReefForms.Species)
local Swim = require(script.Parent.Parent.ReefForms.Swim)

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

local material: Material? = nil

local function Dress(): Material
	if material == nil then
		local source = Swim.Vertex .. "\n" .. Species.Constants() .. Paint.Surface
		material = Look.Material("ReefFish", Look.Shader("ReefFishLook", source), { Pictures = { lines = "stripes" } })
	end
	return material :: Material
end

local bodies: { [string]: Mesh.Builder } = {}

local function BodyOf(kind: string, detail: string): Mesh.Builder
	local key = kind .. detail
	if bodies[key] == nil then
		bodies[key] = Body.Make(Species.Kinds[kind], (Body :: any)[detail])
	end
	return bodies[key]
end

-- A school of a kind. `detail` is `Speck`, `Far`, `Near` or `Hero`, `reach` the metres that a fish may be from `at`.
function Schools.New(name: string, kind: string, detail: string, fish: { One }, at: CFrame, reach: number, parent: Instance): School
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
	local shape = Mesh.Finish(whole, `ReefFish {name}`, false, reach)
	local part = Mesh.Part(name, shape, Dress(), at, parent)
	part:SetAttribute("OnCut", true)
	-- What is far off or tiny costs the shadow maps more than its shadow is worth.
	part.CastShadow = detail == "Near" or detail == "Hero"
	return { Part = part, Name = name, Count = #fish, Triangles = shape.Triangles }
end

return Schools
