--!strict
--!native
-- Draws lines of light in the world, each as wide as one says and turned to the camera. All lines
-- of a pen are one mesh that is made anew by `Finish`, which is what a show standing still needs:
-- particles cannot be held or put to a second, and lines can.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

export type Pen = {
	-- Forgets all lines. `eye` is where they are seen from.
	Begin: (eye: Vector3) -> (),
	Line: (from: Vector3, to: Vector3, wide: number, tint: Color3, wideEnd: number?) -> (),
	Finish: () -> (),
	Count: () -> number,
}

local Pen = {}

-- Half of the box everything drawn lies in. It never changes, as a part is as large as its mesh.
local HALF = Vector3.new(600, 400, 600)
local MIDDLE = Vector3.new(0, 300, 0)
local STRIDE = 20
-- Colours are cells of a small picture, five bits each of red, green and blue. Dark steps are finer
-- than bright ones, and the picture itself holds light.
local SIDE = 192

local function Light(step: number): number
	return math.round((step / 31) ^ 2.2 * 255)
end
local palette: string? = nil
local function Palette(): string
	if palette ~= nil then
		return palette :: string
	end
	local image = Instance.new("EditableImage")
	image.Name = "PenPalette"
	image.Parent = ReplicatedStorage
	assert(image:Resize(SIDE, SIDE), "the palette's size was refused")
	local pixels = buffer.create(SIDE * SIDE * 4)
	for index = 0, 32768 - 1 do
		local red, green, blue = index // 1024, index // 32 % 32, index % 32
		buffer.writeu32(pixels, index * 4, 0xFF000000 + Light(blue) * 65536 + Light(green) * 256 + Light(red))
	end
	assert(image:FromBuffer(pixels), "the palette's pixels were refused")
	palette = image.ContentId
	return image.ContentId
end

local function Step(light: number): number
	return math.round(math.clamp(light, 0, 1) ^ 0.4545 * 31)
end

-- `light` is how many times brighter than white its white is.
function Pen.New(name: string, light: number): Pen
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = ReplicatedStorage
	local part = Instance.new("MeshPart")
	part.Name = name
	part.MeshId = mesh.ContentId
	part.Anchored, part.CanCollide, part.CanQuery, part.CanTouch, part.CastShadow = true, false, false, false, false
	part.Color = Color3.new()
	part.EmissiveStrength = light
	part.Size = HALF * 2
	part.CFrame = CFrame.new(MIDDLE)
	local paint = Instance.new("Material")
	paint.EmissiveMap = Palette()
	paint.Parent = part

	local points, count, room = buffer.create(256 * 4 * STRIDE), 0, 256
	local eye = Vector3.zero
	local self = {} :: Pen

	local function Corner(at: number, place: Vector3, u: number, v: number)
		buffer.writef32(points, at, place.X)
		buffer.writef32(points, at + 4, place.Y)
		buffer.writef32(points, at + 8, place.Z)
		buffer.writef32(points, at + 12, u)
		buffer.writef32(points, at + 16, v)
	end
	function self.Begin(from: Vector3)
		count, eye = 0, from - MIDDLE
	end
	function self.Line(from: Vector3, to: Vector3, wide: number, tint: Color3, wideEnd: number?)
		if count >= room then
			local more = buffer.create(room * 8 * STRIDE)
			buffer.copy(more, 0, points, 0, count * 4 * STRIDE)
			points = more
			room *= 2
		end
		local a, b = from - MIDDLE, to - MIDDLE
		local side = (b - a):Cross(a - eye)
		if side.Magnitude < 1e-5 then
			side = Vector3.xAxis
		end
		local out = side.Unit
		local near, far = out * (wide / 2), out * ((wideEnd or wide) / 2)
		local index = Step(tint.R) * 1024 + Step(tint.G) * 32 + Step(tint.B)
		local u, v = (index % SIDE + 0.5) / SIDE, (index // SIDE + 0.5) / SIDE
		local at = count * 4 * STRIDE
		Corner(at, a - near, u, v)
		Corner(at + STRIDE, a + near, u, v)
		Corner(at + 2 * STRIDE, b - far, u, v)
		Corner(at + 3 * STRIDE, b + far, u, v)
		count += 1
	end
	function self.Finish()
		if count == 0 then
			(part :: any).Parent = nil
			return
		end
		-- Two corners more than the lines have hold the box to its size.
		local vertices = count * 4 + 3
		local given = buffer.create(vertices * STRIDE)
		buffer.copy(given, 0, points, 0, count * 4 * STRIDE)
		for index, corner in { -HALF, HALF, HALF } do
			for axis, value in { corner.X, corner.Y, corner.Z } do
				buffer.writef32(given, (count * 4 + index - 1) * STRIDE + (axis - 1) * 4, value)
			end
		end
		local order = buffer.create((count * 12 + 3) * 4)
		for line = 0, count - 1 do
			local first, at = line * 4, line * 48
			-- Both faces, as nobody sees which way it was drawn.
			for index, corner in { 0, 1, 2, 2, 1, 3, 2, 1, 0, 3, 1, 2 } do
				buffer.writeu32(order, at + (index - 1) * 4, first + corner)
			end
		end
		for index = 0, 2 do
			buffer.writeu32(order, count * 48 + index * 4, count * 4 + index)
		end
		mesh:SetGeometryFromBuffer({ VertexCount = vertices, IndexFormat = "u32", Stride = STRIDE, Position = 0, UV = 12 }, given, order)
		part.Parent = workspace
	end
	function self.Count(): number
		return count
	end
	return self
end

return Pen
