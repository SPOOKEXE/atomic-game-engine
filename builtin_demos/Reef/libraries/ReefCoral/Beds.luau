--!native
--!strict
--!optimize 2
-- All that grows, as the points of one `InstanceGroup` a kind. The engine finds on the graphics card which of them a
-- picture or a shadow has, so tens of thousands of corals are a few draws and no parts.
--
-- Each mesh of a kind is a template: one for every seed and level of detail, with a shadow and without. A point names
-- the one it is. At a cut each kind gets the points of the next shot, which differ in nothing but that name.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Mesh = require(script.Parent.Parent.ReefKit.Mesh)

local Beds = {}

export type Plant = {
	Frame: CFrame,
	Scale: Vector3,
	Colour: Color3,
	Shade: boolean,
	-- The level for every shot, 0 for the finest.
	Levels: { number },
}

type Held = { Plant: Plant, Seed: number, Ladder: { Mesh.Shape } }
type Bed = {
	Name: string,
	Material: Material,
	Plants: { Held },
	Group: InstanceGroup?,
	-- The points of every shot.
	Shots: { buffer },
}

-- Bytes of a point, as the engine's guide to instance groups has them.
local POINT = 48

local beds: { [string]: Bed } = {}
local templates: Folder? = nil
local shown = 0

function Beds.Clear()
	for _, bed in beds do
		if bed.Group then
			bed.Group:Destroy()
		end
	end
	if templates then
		templates:Destroy()
		templates = nil
	end
	table.clear(beds)
	shown = 0
end

-- Puts one down. `ladder` has the meshes of its seed, from the finest.
function Beds.Add(name: string, seed: number, ladder: { Mesh.Shape }, material: Material, plant: Plant)
	local bed: Bed = beds[name] or { Name = name, Material = material, Plants = {}, Group = nil, Shots = {} }
	beds[name] = bed
	table.insert(bed.Plants, { Plant = plant, Seed = seed, Ladder = ladder })
end

-- What a point calls its mesh: from 1, four levels a seed, and those without a shadow after those with one.
local function NameOf(seed: number, level: number, shade: boolean): number
	return (seed - 1) * 8 + level + (if shade then 1 else 5)
end

local function Write(to: buffer, at: number, held: Held, shape: Mesh.Shape)
	local plant = held.Plant
	local grow = plant.Scale
	local frame = plant.Frame * CFrame.new((shape.High + shape.Low) * 0.5 * grow)
	local axis, angle = frame:ToAxisAngle()
	-- The turn is the x, y and z of a quaternion whose w is not below nought, which half a turn at most gives.
	local turn = axis * math.sin(angle * 0.5) * (if math.cos(angle * 0.5) < 0 then -1 else 1)
	for index, value in { frame.X, frame.Y, frame.Z, turn.X, turn.Y, turn.Z, grow.X, grow.Y, grow.Z } do
		buffer.writef32(to, at + index * 4 - 4, value)
	end
	local colour = plant.Colour
	buffer.writeu8(to, at + 36, math.round(colour.R * 255))
	buffer.writeu8(to, at + 37, math.round(colour.G * 255))
	buffer.writeu8(to, at + 38, math.round(colour.B * 255))
	buffer.writeu8(to, at + 39, 255)
end

-- Makes the groups, once everything stands. Gives how many plants there are and of how many kinds.
function Beds.Show(root: Instance, shots: number): (number, number)
	local folder = Instance.new("Folder")
	folder.Name = "ReefCorals"
	folder.Parent = ReplicatedStorage
	templates = folder
	local plants, count = 0, 0
	for _, bed in beds do
		local group = Instance.new("InstanceGroup")
		group.Name = bed.Name
		local made: { [number]: boolean } = {}
		local whole = buffer.create(#bed.Plants * POINT)
		for index, held in bed.Plants do
			Write(whole, (index - 1) * POINT, held, held.Ladder[1])
		end
		for shot = 1, shots do
			local points = buffer.create(buffer.len(whole))
			buffer.copy(points, 0, whole)
			for index, held in bed.Plants do
				local level = held.Plant.Levels[shot]
				local name = NameOf(held.Seed, level, held.Plant.Shade)
				buffer.writeu32(points, (index - 1) * POINT + 40, name)
				if made[name] then
					continue
				end
				made[name] = true
				local shape = held.Ladder[level + 1]
				local part = Mesh.Part(`{bed.Name} {name}`, shape, bed.Material, CFrame.identity)
				part.CastShadow = held.Plant.Shade
				part.Parent = folder
				local mesh = Instance.new("InstanceMesh")
				mesh.Name = part.Name
				mesh.Template = part
				mesh.Index = name
				mesh.Parent = group
			end
			bed.Shots[shot] = points
		end
		group.Parent = root
		bed.Group = group
		plants += #bed.Plants
		count += 1
	end
	Beds.Cut(1)
	return plants, count
end

-- Every kind as this shot wants it.
function Beds.Cut(shot: number)
	if shot == shown then
		return
	end
	shown = shot
	for _, bed in beds do
		if bed.Group and not bed.Group:SetPoints(bed.Shots[shot]) then
			warn(`{bed.Name}: the points were refused`)
		end
	end
end

function Beds.Count(shots: number): { number }
	local triangles = table.create(shots, 0)
	for _, bed in beds do
		for _, held in bed.Plants do
			for shot = 1, shots do
				triangles[shot] += held.Ladder[held.Plant.Levels[shot] + 1].Triangles
			end
		end
	end
	return triangles
end

return Beds
