--!strict
-- Puts the pieces of the suit together: one mesh for the figure, the same with a fine left sleeve for
-- a lens close to it, and a small one for the torch. Built once a session, however many astronauts
-- there are.

local Cloth = require(script.Parent.Cloth)
local Gear = require(script.Parent.Gear)
local Glove = require(script.Parent.Glove)
local Rig = require(script.Parent.Rig)
local Sheet = require(script.Parent.Sheet)

local Figure = {}

-- Half the edge of the cube round the figure as built.
Figure.HALF = 1.3
Figure.TORCH_HALF = 0.2
-- The bend of an elbow or knee, in radians, at which its folds are all there.
Figure.FULL_BEND = 1.9

export type Morphs = { [string]: Cloth.Morph }
export type Parts = { Sheet: Sheet.Sheet, Morphs: Morphs, Near: Sheet.Sheet, NearMorphs: Morphs, Torch: Sheet.Sheet }

local SIDES: { Rig.Side } = { "Left", "Right" }

-- The geometry alone, for a test or a tool that looks at it without an engine mesh.
function Figure.Build(): Parts
	local sheet, torch = Sheet.new(), Sheet.new()
	local morphs: Morphs = {}
	local glove = Sheet.new()
	Glove.Add(glove, Rig.Built[Rig.Index.RightHand])
	Sheet.Copy(sheet, glove)
	Sheet.Mirror(sheet, glove, Rig.Across)
	Cloth.Sleeve(sheet, "Right", morphs)
	for _, side in SIDES do
		Gear.Wrist(sheet, side)
	end
	task.wait()
	Gear.WristUnit(sheet)
	Cloth.Body(sheet)
	task.wait()
	for _, side in SIDES do
		Cloth.Leg(sheet, side, morphs)
		Gear.Leg(sheet, side)
		Gear.Boot(sheet, side)
	end
	task.wait()
	Gear.Helmet(sheet)
	Gear.Chest(sheet)
	Gear.Backpack(sheet)
	Gear.Torch(torch)
	Sheet.Bury(sheet)
	task.wait()
	-- The left sleeve goes last, so that all before it is the same in both figures.
	local near, nearMorphs = Sheet.new(), table.clone(morphs)
	Sheet.Copy(near, sheet)
	for _, one in { { Sheet = sheet, Morphs = morphs, Near = false }, { Sheet = near, Morphs = nearMorphs, Near = true } } do
		local sleeve = Sheet.new()
		sleeve.Solids = sheet.Solids
		Cloth.Sleeve(sleeve, "Left", one.Morphs, one.Near)
		Sheet.Bury(sleeve)
		local morph, first = one.Morphs.LeftElbow, one.Sheet.Count
		for index, vertex in morph.Vertices do
			morph.Vertices[index] = first + vertex
		end
		Sheet.Copy(one.Sheet, sleeve)
		task.wait()
	end
	return { Sheet = sheet, Morphs = morphs, Near = near, NearMorphs = nearMorphs, Torch = torch }
end

export type Meshes = { Body: EditableMesh, Near: EditableMesh, Torch: EditableMesh }
local meshes: Meshes? = nil

-- The engine meshes: the skinned figure, the same with the fine left sleeve, and the torch.
function Figure.Meshes(): Meshes
	if meshes then
		return meshes
	end
	local parts = Figure.Build()
	-- Each of these is work for some ticks, and a film that loads in one piece stands still.
	task.wait()
	local function Skinned(sheet: Sheet.Sheet, morphs: Morphs, name: string): EditableMesh
		local mesh = Sheet.Commit(sheet, Figure.HALF, Rig.ORIGIN, name)
		task.wait()
		for joint, morph in morphs do
			(mesh :: any):SetMorphTarget(joint, morph.Vertices, morph.Moves)
		end
		task.wait()
		return mesh
	end
	local body = Skinned(parts.Sheet, parts.Morphs, "AstronautBody")
	local near = Skinned(parts.Near, parts.NearMorphs, "AstronautNear")
	local torch = Sheet.Commit(parts.Torch, Figure.TORCH_HALF, Vector3.zero, "AstronautTorch")
	local home = game:GetService("ReplicatedStorage")
	local made: Meshes = { Body = body, Near = near, Torch = torch }
	for _, mesh in made :: { [string]: EditableMesh } do
		mesh.Parent = home
	end
	meshes = made
	return made
end

return Figure
