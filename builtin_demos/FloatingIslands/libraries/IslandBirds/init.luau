--!strict
--!native
-- Flocks of dark birds that wheel round a place. They tell how large the rocks are. For a client script.
--
--   IslandBirds.Fly({ { Middle = Vector3.new(0, 120, 0), Far = 40, Count = 24, Round = 50 } })
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local IslandBirds = {}

export type Flock = {
	Middle: Vector3,
	-- Metres from there, more or less.
	Far: number,
	Count: number,
	-- Seconds for a round, less than nothing the other way.
	Round: number,
}

-- Some strokes, then a glide, each bird at its own time.
local FLAP = [[
void Vertex(inout VertexInput v) {
	float side = abs(v.Local.x) * 2.0, clock = v.Time * (0.85 + 0.3 * v.Random) + v.Random * 40.0;
	float works = smoothstep(-0.35, 0.25, sin(clock * 1.1));
	float beat = sin(clock * 21.0 - side * 1.1);
	MoveLocal(v, vec3(0.0, side * side * (0.10 + 0.34 * works * beat), 0.0));
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	o.Albedo = vec3(0.022, 0.023, 0.026);
	o.Roughness = 0.7;
}
]]

-- Metres from wing tip to wing tip.
local SPAN = 1.5
-- Bytes of a point: position, turn, scale, colour, mesh and value.
local POINT = 48

-- A body and two swept wings, seen from both sides, that looks along -Z.
local function shape(): string
	local corners: { Vector3 } = {
		Vector3.new(0, 0, -0.34), Vector3.new(0.055, 0, -0.16), Vector3.new(0.05, 0, 0.12), Vector3.new(0.1, 0, 0.36), Vector3.new(-0.1, 0, 0.36), Vector3.new(-0.05, 0, 0.12), Vector3.new(-0.055, 0, -0.16),
		Vector3.new(0.34, 0, -0.2), Vector3.new(0.36, 0, 0.03), Vector3.new(0.75, 0, 0.08),
		Vector3.new(-0.34, 0, -0.2), Vector3.new(-0.36, 0, 0.03), Vector3.new(-0.75, 0, 0.08),
	}
	local faces = {
		{ 0, 1, 6 }, { 6, 1, 2 }, { 6, 2, 5 }, { 5, 2, 3 }, { 5, 3, 4 },
		{ 1, 7, 8 }, { 1, 8, 2 }, { 7, 9, 8 },
		{ 6, 11, 10 }, { 6, 5, 11 }, { 10, 11, 12 },
	}
	local count = #corners * 2
	local bytes, order = buffer.create(count * 32), buffer.create(#faces * 6 * 4)
	for index = 0, count - 1 do
		local at, up = corners[index % #corners + 1] * SPAN / 1.5, if index < #corners then 1 else -1
		for place, value in { at.X, at.Y + up * 0.004, at.Z, 0, up, 0, 0, 0 } do
			buffer.writef32(bytes, index * 32 + (place - 1) * 4, value)
		end
	end
	for index, face in faces do
		local o = (index - 1) * 24
		for corner = 1, 3 do
			buffer.writeu32(order, o + (corner - 1) * 4, face[4 - corner])
			buffer.writeu32(order, o + 12 + (corner - 1) * 4, face[corner] + #corners)
		end
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = "IslandBird"
	mesh.Parent = ReplicatedStorage
	assert(mesh:SetGeometryFromBuffer({ VertexCount = count, IndexFormat = "u32", Stride = 32, Position = 0, Normal = 12, UV = 24 }, bytes, order), "the bird was refused")
	return mesh.ContentId
end

function IslandBirds.Fly(flocks: { Flock })
	local shader = Instance.new("ShaderScript")
	shader.Name = "IslandBird"
	shader.Source = FLAP
	shader.Parent = ReplicatedStorage
	local bird = Instance.new("MeshPart")
	bird.Name = "Bird"
	bird.MeshId = shape()
	bird.Size = Vector3.new(1, 0.0054, 0.4667) * SPAN
	bird.CastShadow = false
	local skin = Instance.new("Material")
	skin.Shader = shader.Name
	skin.Parent = bird
	bird.Parent = ReplicatedStorage
	local group = Instance.new("InstanceGroup")
	group.Name = "Birds"
	local mesh = Instance.new("InstanceMesh")
	mesh.Template = bird
	mesh.Index = 1
	mesh.Parent = group

	local random = Random.new(8)
	local all: { { Flock: Flock, Late: number, Out: number, Up: number, Wave: number, Size: number } } = {}
	for _, flock in flocks do
		for _ = 1, flock.Count do
			table.insert(all, {
				Flock = flock,
				-- Behind the first one, in loose bunches.
				Late = random:NextNumber() ^ 1.6 * 1.7, Out = random:NextNumber(0.7, 1.25), Up = random:NextNumber(-7, 9), Wave = random:NextNumber(0, 6.28), Size = random:NextNumber(0.8, 1.2),
			})
		end
	end
	local points = buffer.create(#all * POINT)
	local clock = 100
	local function step(seconds: number)
		clock += seconds
		for index, one in all do
			local flock, o = one.Flock, (index - 1) * POINT
			local way = math.sign(flock.Round)
			local function at(time: number): Vector3
				local angle = time / flock.Round * 2 * math.pi - one.Late * way
				local far = flock.Far * (one.Out + 0.18 * math.sin(time * 0.23 + one.Wave))
				return flock.Middle + Vector3.new(math.cos(angle) * far * 1.25, one.Up + 2.5 * math.sin(time * 0.31 + one.Wave), math.sin(angle) * far)
			end
			local here = at(clock)
			-- Banked into its turn.
			local frame = CFrame.lookAt(here, at(clock + 0.4)) * CFrame.Angles(0, 0, -0.4 * way)
			local axis, angle = frame:ToAxisAngle()
			local w = math.cos(angle / 2)
			local turn = axis * math.sin(angle / 2) * (if w < 0 then -1 else 1)
			for place, value in { here.X, here.Y, here.Z, turn.X, turn.Y, turn.Z, one.Size, one.Size, one.Size } do
				buffer.writef32(points, o + (place - 1) * 4, value)
			end
			buffer.writeu32(points, o + 36, 0xFFFFFFFF)
			buffer.writeu32(points, o + 40, 1)
		end
		group:SetPoints(points)
	end
	step(0)
	group.Parent = workspace
	RunService.Heartbeat:Connect(step)
end

return IslandBirds
