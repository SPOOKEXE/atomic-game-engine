--!native
--!strict
--!optimize 2
-- The bodies of the crowd as meshes whose shader can move them: each point carries how much it belongs to the back, the
-- head and the arms, and where the joints of that body are. A body comes in four finenesses.

local ContentService = game:GetService("ContentService")

local Mesh = require(script.Parent.Parent.ConcertKit.Mesh)
local Fans = require(script.Parent.Fans)

local Shape = {}

-- One box for all, wide enough for raised arms, so that a person can change their mesh and stay where they are.
Shape.Low, Shape.High = Vector3.new(-0.9, -0.1, -0.9), Vector3.new(0.9, 2.5, 0.9)
-- The side of the cells whose points become one, for each fineness after the first.
local CELLS = { 0.034, 0.07, 0.13 }
Shape.Levels = #CELLS + 1

type Raw = { Place: { Vector3 }, Normal: { Vector3 }, U: { number }, V: { number }, Arms: { { number } }, Order: { number } }

-- What a joint belongs to: back, head, left arm, left forearm, right arm, right forearm. Each has those after it too.
local function parts(name: string): { number }
	local left, right = string.sub(name, -2) == "_l", string.sub(name, -2) == "_r"
	local fore = string.find(name, "lowerarm") or string.find(name, "hand") or string.find(name, "0")
	local neck = name == "neck_01" or name == "head"
	if neck then
		return { 1, 1, 0, 0, 0, 0 }
	elseif string.sub(name, 1, 5) == "spine" or string.sub(name, 1, 8) == "clavicle" then
		return { 1, 0, 0, 0, 0, 0 }
	elseif string.find(name, "thigh") or string.find(name, "calf") or string.find(name, "foot") or string.find(name, "ball") then
		return { 0, 0, 0, 0, 0, 0 }
	elseif name == "Root" or name == "pelvis" then
		return { 0, 0, 0, 0, 0, 0 }
	elseif left then
		return { 1, 0, 1, if fore then 1 else 0, 0, 0 }
	elseif right then
		return { 1, 0, 0, 0, 1, if fore then 1 else 0 }
	end
	return { 1, 0, 0, 0, 0, 0 }
end

-- Where a row of the mesh begins, and how far apart its entries are.
local function field(value: any, apart: number): (number, number)
	if type(value) == "table" then
		return value.Offset, value.Stride or apart
	end
	return value, apart
end

local function read(mesh: any): Raw
	local layout, bytes = mesh.Layout, mesh.Vertices
	local place, placeStep = field(layout.Position, 12)
	local normal, normalStep = field(layout.Normal, 12)
	local picture, pictureStep = field(layout.UV, 8)
	local joints, jointStep = field(layout.Joints, 8)
	local weights, weightStep = field(layout.Weights, 16)
	local belongs = {}
	for index, joint in mesh.Skeleton do
		belongs[index] = parts(joint.Name)
	end
	local raw: Raw = { Place = {}, Normal = {}, U = {}, V = {}, Arms = {}, Order = {} }
	for index = 0, mesh.VertexCount - 1 do
		local at, n, uv = place + index * placeStep, normal + index * normalStep, picture + index * pictureStep
		raw.Place[index + 1] = Vector3.new(buffer.readf32(bytes, at), buffer.readf32(bytes, at + 4), buffer.readf32(bytes, at + 8))
		raw.Normal[index + 1] = Vector3.new(buffer.readf32(bytes, n), buffer.readf32(bytes, n + 4), buffer.readf32(bytes, n + 8))
		raw.U[index + 1], raw.V[index + 1] = buffer.readf32(bytes, uv), buffer.readf32(bytes, uv + 4)
		local arms = { 0, 0, 0, 0, 0, 0 }
		for corner = 0, 3 do
			local joint = buffer.readu16(bytes, joints + index * jointStep + corner * 2)
			local weight = buffer.readf32(bytes, weights + index * weightStep + corner * 4)
			local own = belongs[joint + 1]
			if own and weight > 0 then
				for part = 1, 6 do
					arms[part] += own[part] * weight
				end
			end
		end
		raw.Arms[index + 1] = arms
	end
	for corner = 0, mesh.IndexCount - 1 do
		raw.Order[corner + 1] = buffer.readu32(mesh.Indices, corner * 4) + 1
	end
	return raw
end

-- Fewer points: all in one cell of space and of the picture become one.
local function coarser(raw: Raw, cell: number): Raw
	local out: Raw = { Place = {}, Normal = {}, U = {}, V = {}, Arms = {}, Order = {} }
	local cells: { [number]: number } = {}
	local new, many = table.create(#raw.Place, 0), {}
	for index, place in raw.Place do
		local x, y, z = math.floor(place.X / cell) + 64, math.floor(place.Y / cell), math.floor(place.Z / cell) + 64
		local key = ((x * 128 + y) * 128 + z) * 256 + math.floor(raw.U[index] * 15.99) * 16 + math.floor(raw.V[index] * 15.99)
		local found = cells[key]
		if found then
			out.Place[found] += place
			out.Normal[found] += raw.Normal[index]
			many[found] += 1
		else
			found = #out.Place + 1
			cells[key] = found
			out.Place[found], out.Normal[found] = place, raw.Normal[index]
			out.U[found], out.V[found], out.Arms[found] = raw.U[index], raw.V[index], raw.Arms[index]
			many[found] = 1
		end
		new[index] = found
	end
	for index, count in many do
		out.Place[index] /= count
		local n = out.Normal[index]
		out.Normal[index] = if n.Magnitude > 1e-3 then n.Unit else Vector3.yAxis
	end
	local order, last = raw.Order, 0
	for corner = 1, #order, 3 do
		local a, b, c = new[order[corner]], new[order[corner + 1]], new[order[corner + 2]]
		if a ~= b and b ~= c and a ~= c then
			out.Order[last + 1], out.Order[last + 2], out.Order[last + 3] = a, b, c
			last += 3
		end
	end
	return out
end

local function finish(raw: Raw, fan: Fans.Fan, name: string): Mesh.Shape
	local b = Mesh.New(#raw.Place + 2)
	local shoulder, elbow, neck, back = fan.At.upperarm_l, fan.At.lowerarm_l, fan.At.neck_01, fan.At.spine_01
	for index, place in raw.Place do
		Mesh.Point(b, place, raw.Normal[index], raw.U[index], raw.V[index])
		local arms = raw.Arms[index]
		-- The two arms are never both on a point, so a sign tells which it is.
		local side = if arms[5] > arms[3] then -1 else 1
		Mesh.Row(b, 0, arms[1], arms[2], math.max(arms[3], arms[5]) * side, math.max(arms[4], arms[6]) * side)
		Mesh.Row(b, 1, shoulder.X, shoulder.Y, shoulder.Z, back.Y)
		Mesh.Row(b, 2, elbow.X, elbow.Y, elbow.Z, neck.Y)
	end
	for corner = 1, #raw.Order, 3 do
		Mesh.Triangle(b, raw.Order[corner] - 1, raw.Order[corner + 1] - 1, raw.Order[corner + 2] - 1)
	end
	Mesh.Point(b, Shape.Low, Vector3.yAxis)
	Mesh.Point(b, Shape.High, Vector3.yAxis)
	return Mesh.Finish(b, name)
end

-- The meshes of all bodies, `Levels` of each from the finest, and the triangles each has.
function Shape.Make(parent: Instance, pause: () -> ()): { Mesh.Shape }
	-- A part that names a mesh is what fetches it.
	local asked = {}
	for index = 1, #Fans do
		local part = Instance.new("MeshPart")
		part.MeshId = `demoassets/Concert/mesh/people/fan-{index}.amesh`
		part.Anchored = true
		part.CanCollide = false
		part.CastShadow = false
		part.Position = Vector3.new(0, -60, 0)
		part.Parent = parent
		asked[index] = part
	end
	local out = {}
	for index, part in asked do
		local mesh: any
		for _ = 1, 1200 do
			mesh = ContentService:ReadMesh(part.MeshId)
			if mesh then
				break
			end
			task.wait()
		end
		assert(mesh, `{part.MeshId} did not arrive`)
		local raw = read(mesh)
		table.insert(out, finish(raw, Fans[index], `ConcertFan{index}`))
		for level, cell in CELLS do
			table.insert(out, finish(coarser(raw, cell), Fans[index], `ConcertFan{index}-{level}`))
		end
		part:Destroy()
		pause()
	end
	return out
end

return Shape
