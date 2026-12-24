--!strict
-- Puts the pieces of the suit together: one mesh for the figure and a small one for the torch.
-- Built once a session, however many astronauts there are.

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

export type Parts = { Sheet: Sheet.Sheet, Torch: Sheet.Sheet, Morphs: { [string]: Cloth.Morph } }

local SIDES: { Rig.Side } = { "Left", "Right" }

-- The geometry alone, for a test or a tool that looks at it without an engine mesh.
function Figure.Build(): Parts
	local sheet, torch = Sheet.new(), Sheet.new()
	local morphs: { [string]: Cloth.Morph } = {}
	local glove = Sheet.new()
	Glove.Add(glove, Rig.Built[Rig.Index.RightHand])
	Sheet.Copy(sheet, glove)
	Sheet.Mirror(sheet, glove, Rig.Across)
	for _, side in SIDES do
		Cloth.Sleeve(sheet, side, morphs)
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
	return { Sheet = sheet, Torch = torch, Morphs = morphs }
end

local figure: EditableMesh? = nil
local torchMesh: EditableMesh? = nil

-- The engine meshes: the skinned figure and the torch.
function Figure.Meshes(): (EditableMesh, EditableMesh)
	if figure and torchMesh then
		return figure, torchMesh
	end
	local parts = Figure.Build()
	-- Each of these is work for some ticks, and a film that loads in one piece stands still.
	task.wait()
	local body = Sheet.Commit(parts.Sheet, Figure.HALF, Rig.ORIGIN, "AstronautBody")
	task.wait()
	for name, morph in parts.Morphs do
		(body :: any):SetMorphTarget(name, morph.Vertices, morph.Moves)
	end
	local torch = Sheet.Commit(parts.Torch, Figure.TORCH_HALF, Vector3.zero, "AstronautTorch")
	local home = game:GetService("ReplicatedStorage")
	body.Parent = home
	torch.Parent = home
	figure, torchMesh = body, torch
	return body, torch
end

return Figure
