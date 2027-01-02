--!strict
-- Puts the pieces of the suit together: one mesh for the figure, the same with a fine left sleeve for
-- a lens close to it, and a small one for the torch. Each is built once a session, however many
-- astronauts there are, and the near one only when it is asked for.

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
export type Form = { Sheet: Sheet.Sheet, Morphs: Morphs }
-- `Trunk` and `TrunkIndices` are how many vertices and indices come before the left sleeve.
export type Parts = { Body: Form, Torch: Sheet.Sheet, Trunk: number, TrunkIndices: number }

local SIDES: { Rig.Side } = { "Left", "Right" }

-- Sews the left sleeve on. It goes last, so that all before it is the same in both figures.
local function Sleeve(form: Form, solids: Sheet.Sheet, near: boolean)
	local sleeve = Sheet.new()
	sleeve.Solids = solids.Solids
	Cloth.Sleeve(sleeve, "Left", form.Morphs, near)
	Sheet.Bury(sleeve)
	local morph, first = form.Morphs.LeftElbow, form.Sheet.Count
	for index, vertex in morph.Vertices do
		morph.Vertices[index] = first + vertex
	end
	Sheet.Copy(form.Sheet, sleeve)
end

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
	local trunk, indices = sheet.Count, #sheet.Indices
	local body: Form = { Sheet = sheet, Morphs = morphs }
	Sleeve(body, sheet, false)
	return { Body = body, Torch = torch, Trunk = trunk, TrunkIndices = indices }
end

-- The figure of `parts` with the fine left sleeve in place of the plain one.
function Figure.Near(parts: Parts): Form
	local form: Form = { Sheet = Sheet.new(), Morphs = table.clone(parts.Body.Morphs) }
	Sheet.Copy(form.Sheet, parts.Body.Sheet, parts.Trunk, parts.TrunkIndices)
	-- A script has only so much of a tick, also where nobody paces it.
	task.wait()
	Sleeve(form, parts.Body.Sheet, true)
	return form
end

local home = game:GetService("ReplicatedStorage")

local function Skinned(form: Form, name: string): EditableMesh
	local mesh = Sheet.Commit(form.Sheet, Figure.HALF, Rig.ORIGIN, name)
	task.wait()
	for joint, morph in form.Morphs do
		(mesh :: any):SetMorphTarget(joint, morph.Vertices, morph.Moves)
		-- Each is a list of some thousand moves for the engine to read.
		Sheet.Breathe(#morph.Vertices)
	end
	mesh.Parent = home
	return mesh
end

export type Meshes = { Body: EditableMesh, Torch: EditableMesh }
local meshes: Meshes? = nil
local near: EditableMesh? = nil
-- What the near figure is made of, until it is.
local sewn: Parts? = nil

-- The engine meshes of the skinned figure and of the torch.
function Figure.Meshes(): Meshes
	if meshes then
		return meshes
	end
	local parts = Figure.Build()
	-- Each of these is work for some ticks, and a film that loads in one piece stands still.
	task.wait()
	local body = Skinned(parts.Body, "AstronautBody")
	task.wait()
	local torch = Sheet.Commit(parts.Torch, Figure.TORCH_HALF, Vector3.zero, "AstronautTorch")
	torch.Parent = home
	sewn = parts
	local made: Meshes = { Body = body, Torch = torch }
	meshes = made
	return made
end

-- The engine mesh with the fine left sleeve, made on first use. `breathe` is called with the points
-- of all work it takes and may wait, for a film that plays meanwhile.
function Figure.NearMesh(breathe: (points: number) -> ()): EditableMesh
	if near then
		return near
	end
	Figure.Meshes()
	local parts = assert(sewn, "the near figure is being made already")
	sewn = nil
	Sheet.Breathe = breathe
	local fine, made = pcall(function()
		local form = Figure.Near(parts)
		task.wait()
		return Skinned(form, "AstronautNear")
	end)
	Sheet.Breathe = Sheet.Rush
	if not fine then
		error(made, 0)
	end
	near = made
	return made
end

return Figure
