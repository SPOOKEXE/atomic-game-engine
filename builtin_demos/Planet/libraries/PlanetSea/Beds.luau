--!native
--!strict
--!optimize 2
-- Things that stand by the thousand, as points of an `InstanceGroup`. Each cell of the ground takes one slot, a run of so
-- many points, and gives it back when the eye has gone. A group stays where it was put, and points lie round it, so
-- somebody who has gone some kilometres gets another group, and the old one goes with its last cell.

local Beds = {}
Beds.__index = Beds

-- Bytes of a point, as the engine's guide to instance groups has them, and what one names that is not drawn.
Beds.Point = 48
local POINT = 48
local NOBODY = 0xFFFFFFFF
-- Metres from a group's own place from which on new cells go to another one.
local FAR = 3000

-- Steps a second of the clock in a point's `Value`, how many there are before it goes round, and seconds until all is grown.
local STEPS, ROUND, AGE = 20, 1023, 1
-- What a whole `Value` counts to.
local WHOLE = 32767

type Home = { Group: InstanceGroup, Free: { number }, Count: number, Used: number }
export type Slot = { Home: Home, First: number, Gone: boolean? }
type Fields = {
	Name: string,
	-- Parts whose mesh, look and shadow the points have, by the number that a point calls them.
	Templates: { [number]: BasePart },
	Room: number,
	Cull: number,
	Parent: Instance,
	Homes: { Home },
	Empty: buffer,
}
export type Bed = typeof(setmetatable({} :: Fields, Beds))

-- `room` is the most points a cell may lay.
function Beds.new(name: string, templates: { [number]: BasePart }, room: number, cull: number, parent: Instance): Bed
	local empty = buffer.create(room * POINT)
	for index = 0, room - 1 do
		buffer.writeu32(empty, index * POINT + 40, NOBODY)
	end
	return setmetatable({ Name = name, Templates = templates, Room = room, Cull = cull, Parent = parent, Homes = {}, Empty = empty }, Beds)
end

local function Wear(group: InstanceGroup, index: number, part: BasePart)
	local mesh = Instance.new("InstanceMesh")
	mesh.Name = part.Name
	mesh.Template = part
	mesh.Index = index
	mesh.Parent = group
end

-- Adds a template that was made later than the others.
function Beds.Dress(self: Bed, index: number, part: BasePart)
	self.Templates[index] = part
	for _, home in self.Homes do
		Wear(home.Group, index, part)
	end
end

local function Add(self: Bed, at: Vector3): Home
	local group = Instance.new("InstanceGroup")
	group.Name = self.Name
	group.CFrame = CFrame.new(at)
	group.CullDistance = self.Cull
	for index, part in self.Templates do
		Wear(group, index, part)
	end
	group.Parent = self.Parent
	local home: Home = { Group = group, Free = {}, Count = 0, Used = 0 }
	table.insert(self.Homes, home)
	return home
end

-- The group for a cell near `at`, and the place that its points are counted from.
function Beds.HomeAt(self: Bed, at: Vector3): (Home, Vector3)
	for _, home in self.Homes do
		local place = home.Group.CFrame.Position
		if (place - at).Magnitude < FAR then
			return home, place
		end
	end
	return Add(self, at), at
end

-- Slots whose points still grow, with those points and the second at which they have.
local young: { { Bed: Bed, Slot: Slot, Points: buffer, Count: number, Until: number } } = {}
-- And points that grow by being written anew, since a shader that moved them would have the sun's wide maps drawn in every frame.
local rising: { { Slot: Slot, First: number, Points: buffer, Sizes: { number }, Since: number } } = {}

-- Writes the step of the clock at which the points came next to the number that each has of its own, 0 for those that are grown.
local function Date(points: buffer, count: number, step: number)
	for offset = 44, count * POINT - 1, POINT do
		local own = math.round(buffer.readf32(points, offset) * WHOLE) // 1024
		buffer.writef32(points, offset, (own * 1024 + step) / WHOLE)
	end
end

-- Lays the points of a cell: `count` of them from the start of a buffer that has room for `Room`. `grows` is for what may be
-- seen from the first moment on: its shader lets it come up in the next second. The buffer is then the bed's to keep.
function Beds.Lay(self: Bed, home: Home, points: buffer, count: number, grows: boolean?): Slot
	if grows then
		Date(points, count, math.floor(time() * STEPS) % ROUND + 1)
	end
	for index = count, self.Room - 1 do
		buffer.writeu32(points, index * POINT + 40, NOBODY)
	end
	local last = table.remove(home.Free)
	local slot: number = if last ~= nil then last else home.Count
	if last == nil then
		home.Count += 1
	end
	home.Used += 1
	if not home.Group:WritePoints(slot * self.Room, points) then
		warn(`PlanetSea: the points of {self.Name} were refused`)
	end
	local laid: Slot = { Home = home, First = slot }
	if grows then
		table.insert(young, { Bed = self, Slot = laid, Points = points, Count = count, Until = time() + AGE })
	end
	return laid
end

-- Lets the first `count` points of a slot that was just laid come up in the next second. `points` is what it was laid from.
function Beds.Rise(self: Bed, slot: Slot, points: buffer, count: number)
	local own, sizes = buffer.create(count * POINT), table.create(count, 0)
	buffer.copy(own, 0, points, 0, count * POINT)
	for index = 1, count do
		sizes[index] = buffer.readf32(own, index * POINT - 24)
	end
	table.insert(rising, { Slot = slot, First = slot.First * self.Room, Points = own, Sizes = sizes, Since = time() })
end

local function Swell(now: number)
	for index = #rising, 1, -1 do
		local one = rising[index]
		local part = math.clamp((now - one.Since) / AGE, 0, 1)
		local share = math.max(part * part * (3 - 2 * part), 0.01)
		if not one.Slot.Gone then
			for number, size in one.Sizes do
				local offset = number * POINT - 24
				buffer.writef32(one.Points, offset, size * share)
				buffer.writef32(one.Points, offset + 4, size * share)
				buffer.writef32(one.Points, offset + 8, size * share)
			end
			one.Slot.Home.Group:WritePoints(one.First, one.Points)
		end
		if one.Slot.Gone or part >= 1 then
			rising[index] = rising[#rising]
			rising[#rising] = nil
		end
	end
end

-- Once a frame: what has grown is told so, before the clock of `Look.Grown` has gone round.
function Beds.Grow()
	local now = time()
	Swell(now)
	for index = #young, 1, -1 do
		local one = young[index]
		if one.Slot.Gone or now >= one.Until then
			young[index] = young[#young]
			young[#young] = nil
			if not one.Slot.Gone then
				Date(one.Points, one.Count, 0)
				one.Slot.Home.Group:WritePoints(one.Slot.First * one.Bed.Room, one.Points)
			end
		end
	end
end

function Beds.Take(self: Bed, slot: Slot)
	local home = slot.Home
	slot.Gone = true
	home.Used -= 1
	if home.Used == 0 then
		local index = table.find(self.Homes, home)
		if index then
			table.remove(self.Homes, index)
		end
		home.Group:Destroy()
		return
	end
	home.Group:WritePoints(slot.First * self.Room, self.Empty)
	table.insert(home.Free, slot.First)
end

-- Lets go of groups that nothing was laid in, but for the last one.
function Beds.Tidy(self: Bed)
	for index = #self.Homes, 1, -1 do
		if #self.Homes > 1 and self.Homes[index].Used == 0 then
			self.Homes[index].Group:Destroy()
			table.remove(self.Homes, index)
		end
	end
end

-- Writes one point. `up` is the way it stands and `turn` how far it is turned about that, in radians. `value` is a chance of its
-- own, 0 to 1, of which `Look.Grown` keeps 32 steps.
function Beds.Write(to: buffer, index: number, at: Vector3, up: Vector3, turn: number, size: Vector3, colour: Color3, mesh: number, value: number)
	local offset = index * POINT
	buffer.writef32(to, offset, at.X)
	buffer.writef32(to, offset + 4, at.Y)
	buffer.writef32(to, offset + 8, at.Z)
	-- The shortest turn from +Y to `up`, after one about +Y.
	local x, z, w = up.Z, -up.X, 1 + up.Y
	local y = 0
	if w < 1e-4 then
		x, z, w = 1, 0, 0
	end
	local s, c = math.sin(turn * 0.5), math.cos(turn * 0.5)
	x, y, z, w = x * c - z * s, w * s, z * c + x * s, w * c
	local long = (if w < 0 then -1 else 1) / math.sqrt(x * x + y * y + z * z + w * w)
	buffer.writef32(to, offset + 12, x * long)
	buffer.writef32(to, offset + 16, y * long)
	buffer.writef32(to, offset + 20, z * long)
	buffer.writef32(to, offset + 24, size.X)
	buffer.writef32(to, offset + 28, size.Y)
	buffer.writef32(to, offset + 32, size.Z)
	buffer.writeu8(to, offset + 36, math.clamp(colour.R * 255 // 1, 1, 255))
	buffer.writeu8(to, offset + 37, math.clamp(colour.G * 255 // 1, 1, 255))
	buffer.writeu8(to, offset + 38, math.clamp(colour.B * 255 // 1, 1, 255))
	buffer.writeu8(to, offset + 39, 255)
	buffer.writeu32(to, offset + 40, mesh)
	buffer.writef32(to, offset + 44, math.min(value * 32 // 1, 31) * 1024 / WHOLE)
end

return Beds
