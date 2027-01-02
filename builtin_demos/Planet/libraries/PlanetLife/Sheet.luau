--!strict
-- One kind of animal on flat light, for whoever makes it: no planet, a grey room, and every pose side by side.
--
-- From the top: the side, three quarters, the front, the back and each other look; then feeding, lying and looking up,
-- the meshes for further off at the same size, and a bird from above; then six steps of a walk; six of a trot; six of
-- a gallop. Those of a low animal are seen from above. Lines on the floor are 0.5 m apart, thick ones 1 m.

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local Body = require(script.Parent.Body)
local Coat = require(script.Parent.Coat)
local Kinds = require(script.Parent.Kinds)
local PlanetLife = require(script.Parent) :: any
local Rig = require(script.Parent.Rig)

local Sheet = {}

type One = { X: number, Row: number, Yaw: number, Gait: number, Turn: number, Level: number, Look: number, Above: boolean? }

-- Shows a kind and fits the camera round it. `wide` is the picture's width over its height.
function Sheet.Show(species: Kinds.Species, wide: number)
	local looks = if species.Variants ~= nil then #species.Variants else 1
	local flies = species.Air ~= nil and species.Rig == "Bird"
	local all: { One } = {}
	local low, high = Vector3.one * math.huge, Vector3.one * -math.huge

	Lighting.Ambient = Color3.new(0.2, 0.2, 0.2)
	Lighting.OutdoorAmbient = Color3.new(0.62, 0.62, 0.62)
	Lighting.Brightness = 1.7
	local material = Coat.Material(species)
	material:SetMaterialParameter("sky", Rect.new(0, 1, 0, 100000))
	local group = Instance.new("InstanceGroup")
	group.Name = species.Name
	local spans = Vector3.zero
	for look = 1, looks do
		for level = 1, 3 do
			local built = Body.Make(species, level, look)
			local part = PlanetLife.Part(`{species.Name} {look}.{level}`, built, material)
			local mesh = Instance.new("InstanceMesh")
			mesh.Template = part
			mesh.Index = (look - 1) * 3 + level
			mesh.Parent = group
			local margin = Vector3.one * species.Length * 0.25
			low, high = low:Min(built.Low + margin), high:Max(built.High - margin)
			spans = spans:Max(built.High - margin)
			print(`Sheet: {species.Name}, look {look}, level {level}: {(built.Corners // 3)} triangles`)
		end
	end
	-- An animal at rest is drawn at a scale of its length, and a bird's wings take more room.
	local long = math.max(species.Length * 1.25, spans.Z * 1.3)
	local tall = math.max(spans.Y * 1.25, species.Length * 0.4)

	local function add(row: number, x: number, yaw: number, gait: number, turn: number, level: number?, look: number?)
		table.insert(all, { X = x, Row = row, Yaw = yaw, Gait = gait, Turn = turn, Level = level or 1, Look = look or 1 })
	end
	-- A bird on its wings from above, and in its own place among those that stand.
	local function above(row: number, x: number)
		table.insert(all, { X = x, Row = row, Yaw = 180, Gait = Rig.Glides, Turn = 0, Level = 1, Look = 1, Above = true })
	end
	local stands = if species.Rig == "Legs" or species.Rig == "Bird" then Rig.Stands else Rig.Walks
	add(1, 1, 90, stands, 0)
	add(1, 2, 135, stands, 0)
	add(1, 3, 180, stands, 0)
	add(1, 4, 40, stands, 0)
	add(1, 5, 90, stands, 0, 1, math.min(2, looks))
	add(1, 6, if looks > 1 then 90 else 0, stands, 0, 1, math.min(3, looks))
	if species.Rig == "Legs" or species.Rig == "Bird" then
		add(2, 1, 90, Rig.Feeds, 0)
		add(2, 2, 135, Rig.Feeds, 0)
		add(2, 3, 90, Rig.Lies, 0)
	else
		for index = 1, 3 do
			add(2, index, 90, stands, index / 3)
		end
	end
	add(2, 4, 90, stands, 0, 2)
	add(2, 5, 90, stands, 0, 3)
	if flies then
		above(2, 6)
	else
		add(2, 6, 135, stands, 0, 3)
	end
	for step = 0, 5 do
		add(3, step + 1, 90, Rig.Walks, step / 6)
		add(4, step + 1, if flies then 150 else 90, Rig.Trots, step / 6)
		add(5, step + 1, if flies then 90 else 90, if flies and step > 2 then Rig.Glides else if flies then Rig.Trots else Rig.Runs, step / 6)
	end

	-- What is long and low swings to the sides, so its steps are shown from above.
	local flat = tall < long * 0.42 and species.Rig ~= "Whale"
	local cellX = if flies then math.max(long, spans.X * 1.7) else long * 1.05
	local cellY = if flat then long * 0.4 else tall * (if flies then 1.12 else 0.98)
	local points = buffer.create(#all * 48)
	for index, one in all do
		local offset = (index - 1) * 48
		buffer.writef32(points, offset, (one.X - 3.5) * cellX)
		buffer.writef32(points, offset + 4, -(one.Row - 1) * cellY)
		local size = if species.Variants ~= nil then species.Variants[one.Look].Size or 1 else 1
		for axis = 24, 32, 4 do
			buffer.writef32(points, offset + axis, size)
		end
		if flat and one.Row > 2 then
			-- Turned to the side and tipped by 60 degrees, one after the other.
			local yaw, tip = math.rad(-one.Yaw) / 2, math.rad(60) / 2
			buffer.writef32(points, offset + 4, (0.2 - (one.Row - 1)) * cellY)
			buffer.writef32(points, offset + 12, math.cos(yaw) * math.sin(tip))
			buffer.writef32(points, offset + 16, math.sin(yaw) * math.cos(tip))
			buffer.writef32(points, offset + 20, math.sin(yaw) * math.sin(tip))
		elseif one.Above then
			-- Tipped up to show its back.
			buffer.writef32(points, offset + 4, (0.42 - (one.Row - 1)) * cellY)
			buffer.writef32(points, offset + 12, math.sin(math.rad(90) / 2))
		else
			buffer.writef32(points, offset + 16, math.sin(math.rad(-one.Yaw) / 2))
		end
		buffer.writeu32(points, offset + 40, (one.Look - 1) * 3 + one.Level)
		buffer.writef32(points, offset + 44, Rig.Pack(one.Gait, one.Turn))
	end
	group:SetPoints(points)
	group.Parent = workspace

	-- A board under the feet of each row, with a mark every half metre.
	local function board(place: Vector3, size: Vector3, colour: number)
		local part = Instance.new("Part")
		part.Anchored = true
		part.Size, part.Position = size, place
		part.Color = Color3.new(colour, colour, colour)
		part.CastShadow = false
		part.Parent = workspace
	end
	local mark = if species.Length > 0.45 then 0.5 else 0.1
	for row = 0, if flat then 1 else 4 do
		local y = -row * cellY
		board(Vector3.new(0, y - 0.01 * tall, -0.6 * cellX), Vector3.new(cellX * 6.6, 0.02 * tall, cellX * 1.6), 0.24)
		for index = -20, 20 do
			local x = index * mark
			if math.abs(x) < cellX * 3.3 then
				board(Vector3.new(x, y - 0.01 * tall, cellX * 0.21), Vector3.new(mark * (if index % 2 == 0 then 0.06 else 0.02), 0.022 * tall, 0.02), 0.02)
			end
		end
	end
	-- Far behind, where no shadow falls on it.
	board(Vector3.new(0, 0, -60 * cellX), Vector3.new(cellX * 90, cellY * 90, 0.1), 0.42)

	-- From far off with a narrow field, so that nothing is drawn askew.
	local width, height = cellX * 6.5, cellY * 5.1
	local need = math.max(height, width / wide)
	local camera = Instance.new("Camera")
	camera.CameraType = Enum.CameraType.Scriptable
	camera.FieldOfView = 5
	camera.NearPlaneZ, camera.FarPlaneZ = need, need * 40
	local far = need / 2 / math.tan(math.rad(2.5))
	local middle = Vector3.new(0, -2 * cellY + (if flat then cellY * 0.3 else tall * 0.42), 0)
	camera.CFrame = CFrame.lookAt(middle + Vector3.new(0, far * 0.05, far), middle)
	camera.Parent = workspace
	workspace.CurrentCamera = camera
	RunService.Heartbeat:Once(function()
		print(`Sheet: {species.Name} is up`)
	end)
end

return Sheet
