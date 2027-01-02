--!strict
-- Puts meshes and plain parts into the world, dressed in their looks.

local Looks = require(script.Parent.Looks)
local Manifest = require(script.Parent.Manifest)

local Shapes = {}

local function Still(part: BasePart)
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
end

-- The parts of a mesh, with the place each has in it.
export type Placed = { { Part: MeshPart, Middle: CFrame, Size: Vector3, Rest: Vector3 } }

function Shapes.Mesh(name: string, frame: CFrame, parent: Instance, scale: any?, look: string?, own: boolean?): Placed
	local placed: Placed = {}
	-- One number for all three ways, or a Vector3.
	local by: Vector3 = if typeof(scale) == "Vector3" then scale else Vector3.one * (scale or 1)
	for _, piece in assert(Manifest[name], `no mesh named {name}`) do
		local part = Instance.new("MeshPart")
		part.Name = `{name}{piece.Look}`
		part.MeshId = piece.Mesh
		part.Size = piece.Size * by
		Still(part)
		Looks.Apply(part, look or piece.Look, own)
		local off = piece.Middle * by
		local middle = CFrame.new(off.X, off.Y, off.Z)
		part.CFrame = frame * middle
		part.Parent = parent
		table.insert(placed, { Part = part, Middle = middle, Size = piece.Size, Rest = piece.Middle })
	end
	return placed
end

-- Moves a mesh as one, and gives it another size: a number, or a Vector3 for each way.
function Shapes.Move(placed: Placed, frame: CFrame, scale: any?)
	for _, piece in placed do
		if scale then
			local by: Vector3 = if typeof(scale) == "Vector3" then scale else Vector3.one * scale
			local off = piece.Rest * by
			piece.Part.Size = piece.Size * by
			piece.Part.CFrame = frame * CFrame.new(off.X, off.Y, off.Z)
		else
			piece.Part.CFrame = frame * piece.Middle
		end
	end
end

-- A ball is a mesh with many sides, as a blast wave grows until its corners show.
function Shapes.Part(shape: "Block" | "Ball" | "Cylinder", size: Vector3, frame: CFrame, look: string, parent: Instance, own: boolean?): BasePart
	local part: BasePart
	if shape == "Ball" then
		local ball = Instance.new("MeshPart")
		ball.MeshId = Manifest.orb[1].Mesh
		ball.AutoLodEnabled = false
		part = ball
	else
		local plain = Instance.new("Part")
		plain.Shape = (Enum.PartType :: any)[shape]
		part = plain
	end
	part.Size = size
	part.CFrame = frame
	Still(part)
	Looks.Apply(part, look, own)
	part.Parent = parent
	return part
end

-- A flat round disc that lies on its face, `radius` wide.
function Shapes.Disc(radius: number, thick: number, at: Vector3, look: string, parent: Instance, own: boolean?): BasePart
	return Shapes.Part("Cylinder", Vector3.new(thick, radius * 2, radius * 2), CFrame.new(at) * CFrame.Angles(0, 0, math.pi / 2), look, parent, own)
end

-- A point in the world that lights, emitters and beams hang from.
function Shapes.Mount(at: CFrame, parent: Instance): Part
	local part = Instance.new("Part")
	part.Name = "Mount"
	part.Size = Vector3.one * 0.05
	part.Transparency = 1
	part.CastShadow = false
	part.CFrame = at
	Still(part)
	part.Parent = parent
	return part
end

return Shapes
