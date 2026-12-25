--!strict
-- The ruts that tyres press into the soft ground beside the road: a dark wet groove and, to both sides of it, grass that is
-- pushed down and soiled. Without them a car on the grass seems to float over it. On the asphalt the road's own shader
-- draws the tracks, see `Wake.luau`.
--
-- Each rut is a row of stamps of one decal, so it costs no part and goes by itself.

local Types = require(script.Parent.Parent.RallyShared.Types)

local Ruts = {}

-- Metres of one stamp: across the rut, along it, and how deep it reaches through the foot of the grass.
local SIZE = Vector3.new(0.78, 1.7, 0.5)
-- Metres between two stamps of a rut. They overlap, for their ends are faded.
local SPACE = 0.85
-- A world holds 1024 stamps for all its decals together, and the skid marks take 440 of them. At full speed this many are
-- some 55 m of the car's track.
local MOST = 260
local SECONDS = 9
-- Metres between two ticks past which the car was put somewhere else.
local JUMP = 6

export type Ruts = {
	Decal: ProjectedDecal,
	Last: { [number]: Vector3 }, -- where each wheel left its last stamp
	Resets: number,
}

-- White, with how much of the ground it covers in alpha: x runs across the rut and y along it, both -1 to 1.
local function Picture(parent: Instance): string
	local wide, long = 48, 96
	local pixels = buffer.create(wide * long * 4)
	for row = 0, long - 1 do
		for column = 0, wide - 1 do
			local x, y = (column + 0.5) / wide * 2 - 1, (row + 0.5) / long * 2 - 1
			local torn = 0.16 * math.noise(x * 3.7, y * 5.3, 1.5) + 0.10 * math.noise(x * 11.3, y * 9.1, 7.5)
			local from = math.abs(x) + torn
			-- The groove is as wide as the tyre, 0.215 m.
			local groove = math.clamp((0.36 - from) / 0.10, 0, 1)
			local beside = math.clamp((0.92 - from) / 0.55, 0, 1)
			local ends = math.clamp((1 - math.abs(y)) * 2, 0, 1)
			local cover = math.max(0.88 * groove, 0.42 * beside) * ends
			local at = (row * wide + column) * 4
			buffer.writeu32(pixels, at, 0xFFFFFF)
			buffer.writeu8(pixels, at + 3, math.round(255 * cover))
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "RallyRut"
	image:Resize(wide, long)
	assert(image:FromBuffer(pixels), "the rut's picture was refused")
	image.Parent = parent
	return image.ContentId
end

function Ruts.new(parent: Instance): Ruts
	local holder = Instance.new("Part")
	holder.Name = "RallyRuts"
	holder.Anchored = true
	holder.CanCollide = false
	holder.CanQuery = false
	holder.Transparency = 1
	holder.Size = Vector3.new(0.1, 0.1, 0.1)
	holder.Parent = parent

	local decal = Instance.new("ProjectedDecal")
	decal.Name = "RallyRut"
	decal.ColorMap = Picture(holder)
	decal.Color = Color3.fromRGB(24, 22, 17)
	decal.ColorWeight = 0.9
	decal.NormalWeight = 0
	decal.Flatness = 0.4
	-- Pressed ground is wet, but it shines far less than a pool.
	decal.Roughness = 0.42
	decal.SurfaceWeight = 0.7
	decal.Size = SIZE
	decal.DepthFade = 0.6
	-- Blades of grass stand upright and must take it all the same.
	decal.AngleFadeStart = 95
	decal.AngleFadeEnd = 130
	decal.MaxStamps = MOST
	decal.Lifetime = SECONDS
	decal.FadeOutTime = 4
	decal.FadeDistance = 60
	decal.IgnoreTag = "RallyCar"
	-- The car's own shade lies over it.
	decal.SortOrder = -2
	decal.Enabled = false
	decal.Parent = holder
	return { Decal = decal, Last = {}, Resets = -1 }
end

-- Call it once a tick.
function Ruts.Step(ruts: Ruts, state: Types.CarState)
	local last = ruts.Last
	if state.Resets ~= ruts.Resets then
		ruts.Resets = state.Resets
		ruts.Decal:Clear()
		table.clear(last)
	end
	for index, wheel in state.Wheels do
		if not wheel.Grounded or wheel.Surface == "Asphalt" then
			last[index] = nil
			continue
		end
		local at, from = wheel.Contact, last[index]
		local moved = if from then at - from else Vector3.zero
		local length = moved.Magnitude
		if from == nil or length > JUMP then
			last[index] = at
		elseif length >= SPACE then
			last[index] = at
			local ahead = moved / length
			local up = ahead:Cross(Vector3.yAxis).Unit:Cross(ahead)
			local steps = math.max(math.round(length / SPACE), 1)
			for step = 1, steps do
				-- Half a stamp back, so that none lies before its tyre.
				local place = from + moved * (step / steps) - ahead * (SIZE.Y / 2)
				ruts.Decal:Stamp(CFrame.lookAt(place, place + up, ahead))
			end
		end
	end
end

return Ruts
