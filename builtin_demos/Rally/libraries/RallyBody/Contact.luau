--!strict
-- What the car does to the ground it stands on: the sky it takes from it and the soft ground pressed under the tyres. All of
-- it is painted onto the ground, so it costs no ray. The tail's mirror in the wet road is drawn by the road, see `Track.Tail`.

local Shape = require(script.Parent.Shape)
local Types = require(script.Parent.Parent.RallyShared.Types)

local Contact = {}
Contact.__index = Contact

export type Contact = typeof(setmetatable(
	{} :: {
		Under: ProjectedDecal,
		Patches: { ProjectedDecal },
		Cores: { ProjectedDecal },
	},
	Contact
))

local PATCH = Vector3.new(0.46, 0.95, 0.24)

-- Black where each tyre stands, 0 to 1, and its size: across, along, deep. 0 leaves it out.
local CORE, CORE_SIZE = 0.99, Vector3.new(0.9, 1.45, 0.24)
-- The shade lies on the plane that the wheels stand on. Without this it leans with the body.
local LEVEL = true
-- The shade beside the car has two parts: dark close by, and faint further out, where the flank hides little of the sky.
-- Each is how dark, 0 to 1, and in how many metres it falls to a third.
local CLOSE, CLOSE_WIDE, FAINT, FAINT_WIDE = 0.96, 0.32, 0.385, 0.88

-- A picture for a decal: `paint` gives a tone and how much of it covers, both 0 to 1. x runs across, -0.5 to 0.5, and y
-- from the end that points ahead to the one behind, 0 to 1.
local function Picture(model: Model, name: string, wide: number, long: number, paint: (x: number, y: number) -> (number, number)): string
	local pixels = buffer.create(wide * long * 4)
	for row = 0, long - 1 do
		for column = 0, wide - 1 do
			local tone, cover = paint((column + 0.5) / wide - 0.5, (row + 0.5) / long)
			local base, level = (row * wide + column) * 4, math.round(math.clamp(tone, 0, 1) * 255)
			buffer.writeu8(pixels, base, level)
			buffer.writeu8(pixels, base + 1, level)
			buffer.writeu8(pixels, base + 2, level)
			buffer.writeu8(pixels, base + 3, math.round(math.clamp(cover, 0, 1) * 255))
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = name
	image:Resize(wide, long)
	assert(image:FromBuffer(pixels), `the picture {name} was refused`)
	image.Parent = model
	return image.ContentId
end

local function Decal(holder: Part, tag: string, name: string, size: Vector3, picture: string): ProjectedDecal
	local decal = Instance.new("ProjectedDecal")
	decal.Name = name
	decal.Size = size
	decal.ColorMap = picture
	decal.NormalWeight = 0
	decal.FadeDistance = 90
	-- Blades of grass stand upright and must take it all the same.
	decal.AngleFadeStart = 95
	decal.AngleFadeEnd = 130
	decal.IgnoreTag = tag
	decal.Parent = holder
	return decal
end

-- Lays a decal on the ground at `at` in the car's space, with its picture's upper end pointing `ahead`.
local function Lay(decal: ProjectedDecal, at: Vector3, ahead: Vector3)
	decal.CFrame = CFrame.lookAt(at, at + Vector3.yAxis, ahead)
end

-- The raster picture has no other shadow from a white sky. Under the car it is all but black. Beside it the flank hides half
-- of the sky at first, and little a stride further out.
local function Shade(model: Model, holder: Part, tag: string): ProjectedDecal
	local size = Vector3.new(5.6, 8, 0.8)
	local picture = Picture(model, "Under", 112, 160, function(across, along)
		local x, y = math.abs(across) * size.X, math.abs(along - 0.5) * size.Y
		local down = (along - 0.5) * size.Y
		-- Behind the tail the sky comes in under the bumper little by little, further at some places than at others.
		local ragged = 0.3 * math.noise(across * size.X * 2.3, 1.5, 0.5) + 0.22 * math.noise(across * size.X * 5.9, down * 1.7, 4.5)
		local leaves = Shape.Smooth(1.5, 2.75, down + ragged)
		local floor = Shape.Smooth(1, 0.72, x) * (if down > 0 then (1 - leaves) ^ 1.5 else Shape.Smooth(2.35, 1.8, y))
		local off = math.sqrt(math.max(x - 0.82, 0) ^ 2 + math.max(y - 1.95, 0) ^ 2)
		-- Behind the tail it ends soon: there the wet road mirrors bumper, plate and lamps, and the shade would hide them.
		local astern = Shape.Smooth(1.9, 2.3, down) * Shape.Smooth(1.15, 0.8, x)
		local open = 1 - Shape.Smooth(1.2, 0.8, x) * (if down > 0 then leaves else 0)
		local close = CLOSE * math.exp(-(off / CLOSE_WIDE) ^ 1.3) * (1 - Shape.Smooth(1.2, 0.8, x) * Shape.Smooth(1.3, 1.7, down + ragged))
		local faint = FAINT * math.exp(-(off / (FAINT_WIDE - 0.45 * astern)) ^ 1.6) * Shape.Smooth(2, 1.3, off) * open
		-- Behind a tyre the road stays dark a little longer: there it is pressed dry.
		local past = down - (if down < 0 then -1 else 1) * Shape.WheelBase / 2
		local tyre = Shape.Smooth(0.22, 0.11, math.abs(x - Shape.Track / 2))
			* Shape.Smooth(if past > 0 then 0.8 else 0.5, 0.12, math.abs(past))
		return 0, 0.985 * (1 - (1 - 0.95 * floor) * (1 - close) * (1 - faint) * (1 - 0.9 * tyre))
	end)
	local decal = Decal(holder, tag, "Contact", size, picture)
	decal.Color = Color3.new(0, 0, 0)
	decal.ColorWeight = 1
	-- A puddle under the car mirrors less of the sky.
	decal.SurfaceWeight = 0.85
	decal.Roughness = 1
	Lay(decal, Vector3.zero, -Vector3.zAxis)
	return decal
end

-- Under each tyre no light gets in at all. It is black as wide as the tread and soft round it, and drawn out behind. The
-- water beside it is left to the wheels' mist: drawn on the road it reads as torn paper.
local function Cores(model: Model, holder: Part, tag: string): { ProjectedDecal }
	local cores = {}
	if CORE <= 0 then
		return cores
	end
	local picture = Picture(model, "Core", 64, 96, function(across, along)
		local x, y = math.abs(across) * CORE_SIZE.X, (along - 0.45) * CORE_SIZE.Y
		return 0, CORE * Shape.Smooth(0.44, 0.13, x) * Shape.Smooth(if y > 0 then 0.84 else 0.6, 0.22, math.abs(y))
	end)
	for index = 1, 4 do
		local decal = Decal(holder, tag, "Core", CORE_SIZE, picture)
		decal.ColorWeight = 1
		decal.SurfaceWeight = 1
		decal.Roughness = 1
		decal.SortOrder = 1
		cores[index] = decal
	end
	return cores
end

-- Soft ground under a tyre: wet and dark, ragged at its rim, longer than wide.
local function Patches(model: Model, holder: Part, tag: string): { ProjectedDecal }
	local picture = Picture(model, "Pressed", 32, 64, function(across, along)
		local x, y = across * 2, along * 2 - 1
		local ragged = 0.3 * math.noise(x * 3.1, y * 5.7, 0.5) + 0.2 * math.noise(x * 7.3, y * 13.1, 4.5)
		local reach = math.sqrt(math.abs(x) ^ 3 + math.abs(y) ^ 2.4) + ragged
		return 0.78 + 0.22 * math.clamp(ragged * 2, -1, 1), 0.92 * Shape.Smooth(0.95, 0.5, reach)
	end)
	local patches = {}
	for index = 1, 4 do
		local decal = Decal(holder, tag, "Pressed", PATCH, picture)
		decal.Color = Color3.fromRGB(52, 43, 33)
		decal.ColorWeight = 0.92
		decal.Roughness = 0.45
		decal.SurfaceWeight = 0.7
		-- The car's shadow lies over it.
		decal.SortOrder = -1
		decal.Enabled = false
		patches[index] = decal
	end
	return patches
end

-- `holder` is a part at the car's origin on the ground, and `tag` what the car's own parts wear, which take none of it.
function Contact.new(model: Model, holder: Part, tag: string): Contact
	return setmetatable({
		Under = Shade(model, holder, tag),
		Cores = Cores(model, holder, tag),
		Patches = Patches(model, holder, tag),
	}, Contact)
end

-- A write reaches the renderer, so only what differs is written.
local function Show(decal: ProjectedDecal, share: number)
	local clear = 1 - math.round(share * 25) / 25
	if decal.Enabled ~= (clear < 1) then
		decal.Enabled = clear < 1
	end
	if clear < 1 and math.abs(decal.Transparency - clear) > 0.001 then
		decal.Transparency = clear
	end
end

-- Each tick. `sinks` is how soft the ground is under each wheel, 0 to 1.
function Contact.Step(self: Contact, state: Types.CarState, sinks: { number })
	local wheels, frame = state.Wheels, state.Frame
	-- Up from the ground under all four, for the body's own up leans.
	local across = wheels[2].Contact + wheels[4].Contact - wheels[1].Contact - wheels[3].Contact
	local ahead = wheels[1].Contact + wheels[2].Contact - wheels[3].Contact - wheels[4].Contact
	local up = across:Cross(ahead)
	local stands = wheels[1].Grounded and wheels[2].Grounded and wheels[3].Grounded and wheels[4].Grounded and up.Magnitude > 1
	up = if stands then up.Unit else frame.UpVector
	if LEVEL then
		local middle = if stands
			then (wheels[1].Contact + wheels[2].Contact + wheels[3].Contact + wheels[4].Contact) / 4
			else frame.Position
		self.Under.CFrame = frame:ToObjectSpace(CFrame.lookAt(middle, middle + up, frame.LookVector))
	end
	for index, core in self.Cores do
		local wheel = wheels[index]
		if core.Enabled ~= wheel.Grounded then
			core.Enabled = wheel.Grounded
		end
		if wheel.Grounded then
			core.CFrame = frame:ToObjectSpace(CFrame.lookAt(wheel.Contact, wheel.Contact + up, wheel.Frame.LookVector))
		end
	end
	for index, patch in self.Patches do
		local sink, wheel = sinks[index], state.Wheels[index]
		Show(patch, if sink > 0 then 0.5 + 0.5 * sink else 0)
		if sink > 0 then
			-- Long the way the wheel points, and out of the ground it stands on.
			local up, ahead = state.Frame.UpVector, wheel.Frame.LookVector
			patch.CFrame = state.Frame:ToObjectSpace(CFrame.lookAt(wheel.Contact, wheel.Contact + up, ahead))
		end
	end
end

return Contact
