--!strict
-- What the scenes of several demos are built from: parts with a finish, glowing parts, walls
-- with openings, and flat doorways. Everything is anchored and goes under `parent`.
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local DemoSet = {}
DemoSet.__index = DemoSet

export type Set = typeof(setmetatable({} :: { Parent: Instance, Maps: { [number]: string } }, DemoSet))

local BLACK = Color3.new(0, 0, 0)

function DemoSet.New(parent: Instance): Set
	return setmetatable({ Parent = parent, Maps = {} }, DemoSet)
end

function DemoSet.Block(self: Set, name: string, size: Vector3, frame: CFrame, colour: Color3, material: Material?): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = frame
	part.Color = colour
	part.Anchored = true
	part.MaterialInstance = material
	part.Parent = self.Parent
	return part
end

function DemoSet.Ball(self: Set, name: string, across: number, at: Vector3, colour: Color3, material: Material?): Part
	local part = self:Block(name, Vector3.one * across, CFrame.new(at), colour, material)
	part.Shape = Enum.PartType.Ball
	return part
end

-- A part that is a light by itself. Rays see it as one, a raster frame only draws it bright.
function DemoSet.Neon(self: Set, name: string, size: Vector3, frame: CFrame, colour: Color3, strength: number): Part
	local part = self:Block(name, size, frame, BLACK)
	part.EmissiveTint = colour
	part.EmissiveStrength = strength
	part.CastShadow = false
	return part
end

-- One grey level as a picture, made once.
function DemoSet.FlatMap(self: Set, level: number): string
	local made = self.Maps[level]
	if made ~= nil then
		return made
	end
	local image = Instance.new("EditableImage")
	image.Name = `Flat{level}`
	image.Parent = ReplicatedStorage
	assert(image:Resize(4, 4), "a flat map's size was refused")
	local pixels = buffer.create(4 * 4 * 4)
	for pixel = 0, 15 do
		buffer.writeu32(pixels, pixel * 4, 0xFF000000 + level * 0x010101)
	end
	assert(image:FromBuffer(pixels), "a flat map's buffer was refused")
	self.Maps[level] = image.ContentId
	return image.ContentId
end

-- A plain finish, from 0 to 255 each: a mirror is 0 rough and 255 metal.
function DemoSet.Finish(self: Set, name: string, roughness: number, metalness: number): Material
	local material = Instance.new("Material")
	material.Name = name
	material.RoughnessMap = self:FlatMap(roughness)
	material.MetalnessMap = self:FlatMap(metalness)
	material.Parent = ReplicatedStorage
	return material
end

-- Clear glass that takes its part's colour over `thickness` metres.
function DemoSet.Glass(self: Set, name: string, thickness: number): Material
	local material = self:Finish(name, 0, 0)
	material.TransmissionFactor = 1
	material.IndexOfRefraction = 1.5
	material.Thickness = thickness
	return material
end

-- Where a doorway stands in a wall: `At` metres along the wall's X from its middle.
export type Opening = { At: number, Width: number, Height: number }

-- A wall with openings that start at its foot. The foot's middle is at `foot`, the wall runs along
-- its X and is `depth` thick to both sides.
function DemoSet.Wall(
	self: Set,
	name: string,
	size: Vector2,
	depth: number,
	foot: CFrame,
	colour: Color3,
	openings: { Opening },
	material: Material?
)
	local from = -size.X / 2
	local function piece(low: number, high: number, bottom: number)
		if high - low > 0.001 and size.Y - bottom > 0.001 then
			local middle = foot * CFrame.new((low + high) / 2, (bottom + size.Y) / 2, 0)
			self:Block(name, Vector3.new(high - low, size.Y - bottom, depth), middle, colour, material)
		end
	end
	for _, opening in openings do
		local low, high = opening.At - opening.Width / 2, opening.At + opening.Width / 2
		piece(from, low, 0)
		piece(low, high, opening.Height)
		from = high
	end
	piece(from, size.X / 2, 0)
end

-- A flat square mouth in each of two places. Each frame is in the middle of its opening and looks
-- into the room it opens to, so what goes in at one comes out at the other, going on.
function DemoSet.Mouths(self: Set, name: string, near: CFrame, far: CFrame, width: number, height: number): Wormhole
	local entry = Instance.new("Wormhole")
	entry.Name = name .. "A"
	entry.CFrame = near * CFrame.Angles(0, math.pi, 0)
	entry.Shape = Enum.WormholeShape.Box
	entry.Size = Vector3.new(width / 2, height / 2, 0.05)
	entry.Depth = 0.001
	entry.Softness = 0.001
	entry.Parent = self.Parent
	local exit = Instance.new("Wormhole")
	exit.Name = name .. "B"
	exit.CFrame = far
	exit.Parent = self.Parent
	entry.Destination = exit
	return entry
end

-- The same for doorways that people walk through: each frame stands at the foot of its opening.
function DemoSet.Doorway(self: Set, name: string, near: CFrame, far: CFrame, width: number, height: number): Wormhole
	local up = CFrame.new(0, height / 2, 0)
	return self:Mouths(name, near * up, far * up, width, height)
end

-- A clear film that bends nothing, over an opening `frame` is in the middle of. The eye sees a
-- mouth as a drawn picture, and that has no light that bounced. What it sees through glass rays
-- answer for in a traced frame, and they have it.
function DemoSet.Film(self: Set, frame: CFrame, width: number, height: number)
	local held = ReplicatedStorage:FindFirstChild("Film")
	local material = if held ~= nil then held :: Material else self:Glass("Film", 0.02)
	material.IndexOfRefraction = 1
	local film = self:Block("Film", Vector3.new(width, height, 0.02), frame * CFrame.new(0, 0, -0.08), Color3.new(1, 1, 1), material)
	film.CanCollide = false
	film.CanQuery = false
	film.CanTouch = false
	film.CastShadow = false
end

-- Hangs the camera tour under the script that starts it for each player.
function DemoSet.HandTour(script: LuaSourceContainer, tour: Instance)
	local player = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
	local camera = if player ~= nil then player:FindFirstChild("DemoCamera") else nil
	if camera == nil then
		return
	end
	tour.Parent = camera
	for name, value in script:GetAttributes() do
		camera:SetAttribute(name, value)
	end
end

return DemoSet
