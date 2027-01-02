--!strict
-- Plain stand-ins for a road, a car and its inside, so that the demo drives while a part of it is missing or failed.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Types = require(script.Parent.Parent.RallyShared.Types)

local Greybox = {}

local function Mesh(parent: Instance, name: string, corners: { Vector3 }, order: { number }, colour: Color3)
	local low, high = Vector3.one * math.huge, Vector3.one * -math.huge
	for _, corner in corners do
		low, high = low:Min(corner), high:Max(corner)
	end
	local middle = (low + high) / 2
	local placed: { { Position: Vector3 } } = {}
	for index, corner in corners do
		placed[index] = { Position = corner - middle }
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = parent
	assert(mesh:SetGeometry(placed :: any, order), `{name}: the geometry was refused`)
	local part = Instance.new("MeshPart")
	part.Name = name
	part.MeshId = mesh.ContentId
	part.Size = high - low
	part.Position = middle
	part.Anchored = true
	part.CanCollide = false
	part.Color = colour
	part.Parent = parent
end

-- A strip of the loop between two distances from its middle, on the road's surface or on the ground beside it.
local function Strip(parent: Instance, name: string, offsets: { number }, colour: Color3, lift: number, step: number)
	local PIECE = 240
	for from = 0, Path.Length - 1, PIECE do
		local corners: { Vector3 }, order: { number } = {}, {}
		local rows = math.ceil(math.min(PIECE, Path.Length - from) / step)
		local wide = #offsets
		for row = 0, rows do
			local along = from + math.min(row * step, Path.Length - from)
			for _, aside in offsets do
				local at = Path.Point(along, aside)
				if math.abs(aside) > Path.HalfWidth + Path.Shoulder then
					at = Vector3.new(at.X, Path.Height(at.X, at.Z), at.Z)
				end
				table.insert(corners, at + Vector3.new(0, lift, 0))
			end
			if row > 0 then
				for column = 1, wide - 1 do
					local a = (row - 1) * wide + column
					local b = a + wide
					for _, corner in { a, a + 1, b, a + 1, b + 1, b } do
						table.insert(order, corner - 1)
					end
				end
			end
		end
		Mesh(parent, name, corners, order, colour)
	end
end

function Greybox.Road(parent: Instance)
	local folder = Instance.new("Folder")
	folder.Name = "GreyRoad"
	folder.Parent = parent
	local edge, rim = Path.HalfWidth, Path.HalfWidth + Path.Shoulder
	Strip(folder, "Asphalt", { -edge, -edge / 2, 0, edge / 2, edge }, Color3.fromRGB(62, 64, 67), 0, 4)
	Strip(folder, "GravelLeft", { -rim, -edge }, Color3.fromRGB(96, 90, 80), 0, 4)
	Strip(folder, "GravelRight", { edge, rim }, Color3.fromRGB(96, 90, 80), 0, 4)
	Strip(folder, "GrassLeft", { -70, -45, -28, -18, -13, -rim }, Color3.fromRGB(70, 82, 48), 0, 6)
	Strip(folder, "GrassRight", { rim, 13, 18, 28, 45, 70 }, Color3.fromRGB(70, 82, 48), 0, 6)
	for _, line in { -0.18, 0.18 } do
		Strip(folder, "Middle", { line - 0.06, line + 0.06 }, Color3.fromRGB(200, 200, 196), 0.012, 4)
	end
	for _, side in { -1, 1 } do
		Strip(folder, "Edge", { side * 6.6 - 0.07, side * 6.6 + 0.07 }, Color3.fromRGB(200, 200, 196), 0.012, 4)
		Strip(folder, "Lane", { side * 3.3 - 0.05, side * 3.3 + 0.05 }, Color3.fromRGB(150, 150, 146), 0.012, 4)
	end
end

type Box = { Part: Part, Offset: CFrame, Wheel: number?, Spins: boolean? }

local function Boxes(parent: Instance, list: { { any } }): { Box }
	local boxes: { Box } = {}
	for _, row in list do
		local name, size, offset, colour, wheel = row[1], row[2], row[3], row[4], row[5]
		local part = Instance.new("Part")
		part.Name = name
		part.Size = size
		part.Color = colour
		part.Anchored = true
		part.CanCollide = false
		if wheel ~= nil then
			part.Shape = Enum.PartType.Cylinder
		end
		part.Parent = parent
		table.insert(boxes, { Part = part, Offset = offset, Wheel = wheel })
	end
	return boxes
end

local function Placer(boxes: { Box })
	return {
		Step = function(_: any, state: Types.CarState, _: number)
			for _, box in boxes do
				if box.Wheel ~= nil then
					local wheel = state.Wheels[box.Wheel]
					box.Part.CFrame = wheel.Frame * CFrame.Angles(-wheel.Spin, 0, 0) * box.Offset
				else
					box.Part.CFrame = state.Frame * box.Offset
				end
			end
		end,
	}
end

function Greybox.Body(parent: Instance)
	local blue, dark = Color3.fromRGB(150, 156, 164), Color3.fromRGB(24, 24, 26)
	local list: { { any } } = {
		{ "Nose", Vector3.new(1.74, 0.42, 1.2), CFrame.new(0, 0.62, -1.42), blue },
		{ "Sill", Vector3.new(1.74, 0.3, 1.7), CFrame.new(0, 0.42, 0), blue },
		{ "Tail", Vector3.new(1.74, 0.6, 1.1), CFrame.new(0, 0.66, 1.46), blue },
		{ "Roof", Vector3.new(1.24, 0.05, 1.5), CFrame.new(0, 1.38, 0.62), blue },
		{ "Wing", Vector3.new(1.4, 0.04, 0.3), CFrame.new(0, 1.36, 1.9), dark },
	}
	for index = 1, 4 do
		-- A cylinder stands on its Y axis, so a wheel lies on its side.
		local side = CFrame.Angles(0, 0, math.pi / 2)
		table.insert(list, { "Wheel", Vector3.new(0.63, 0.215, 0.63), side, dark, index })
		table.insert(list, { "Rim", Vector3.new(0.4, 0.22, 0.4), side, Color3.fromRGB(200, 200, 200), index })
	end
	return Placer(Boxes(parent, list))
end

function Greybox.Cockpit(parent: Instance)
	local dark = Color3.fromRGB(20, 20, 22)
	return Placer(Boxes(parent, {
		{ "Dash", Vector3.new(1.4, 0.3, 0.4), CFrame.new(0, 0.76, -0.68), dark },
		{ "PillarLeft", Vector3.new(0.06, 0.9, 0.06), CFrame.new(-0.67, 1.1, -0.5) * CFrame.Angles(math.rad(62), 0, 0), dark },
		{ "PillarRight", Vector3.new(0.06, 0.9, 0.06), CFrame.new(0.67, 1.1, -0.5) * CFrame.Angles(math.rad(62), 0, 0), dark },
	}))
end

return Greybox
