--!strict
-- What the car does to the verge. A plant under it would grow up through its floor, so it goes, and pressed grass and
-- ruts lie there from then on. What stands beside the car gives way to it and rises again behind it.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Types = require(script.Parent.Parent.RallyShared.Types)
local Strew = require(script.Parent.Strew)

local Tread = {}
Tread.__index = Tread

-- Rounds under the car in which plants are taken away: metres ahead of its middle, and how far each reaches. The car is
-- 4.1 m long and 1.8 m wide, blades lean in from beside it, and a crown is wider than its stems.
local ROUNDS = { 1.65, 0.55, -0.55, -1.65 }
local REACH: { [string]: number } = { Herb = 1.4, Wood = 2.05 }
-- A round is taken away once for each square of this side, in metres.
local CELL = 0.5
-- Metres past the shoulder at which such a round first meets a plant.
local FIRST = -2.9
-- Metres of road between the car's middle and the asphalt's edge at which nothing here has work.
local CLEAR = 1.6
-- Metres between two pieces of a rut.
local PIECE = 0.5
-- Places, ahead of the car's middle, that push plants aside, and the size of the part that says how far.
local PUSH, PUSH_SIZE = 1.15, 2.4

-- The plants of one stretch of land, by what the car does to them.
export type Fields = { [string]: FoliageField }

export type Tread = typeof(setmetatable(
	{} :: {
		Fields: { [number]: Fields },
		Parent: Instance,
		Random: Random,
		Trodden: { [number]: boolean }, -- squares whose round is done
		Rutted: { [number]: boolean }, -- squares with a piece of rut
		Last: { Vector3? }, -- where each wheel last left one
		Pushers: { Part },
		Pushing: boolean,
		Resets: number,
	},
	Tread
))

-- The engine bends plants away from whoever has a Humanoid. One that is not enabled does nothing else.
local function Pusher(parent: Instance): Part
	local part = Instance.new("Part")
	part.Name = "VergePusher"
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
	part.CastShadow = false
	part.Transparency = 1
	part.Size = Vector3.new(PUSH_SIZE, 0.1, PUSH_SIZE)
	part.Position = Vector3.new(0, -500, 0)
	part.Parent = parent
	local body = Instance.new("Humanoid")
	body.Enabled = false
	body.Parent = part
	body.RootPart = part
	return part
end

function Tread.new(parent: Instance, fields: { [number]: Fields }): Tread
	return setmetatable({
		Fields = fields,
		Parent = parent,
		Random = Random.new(613),
		Trodden = {},
		Rutted = {},
		Last = {},
		Pushers = { Pusher(parent), Pusher(parent) },
		Pushing = false,
		Resets = -1,
	}, Tread)
end

local function CellOf(x: number, z: number): number
	return x // CELL * 65536 + z // CELL
end

-- Where a place is along the road, on which hand of it, and how far past the shoulder.
local function Place(x: number, z: number): (number, number, number)
	local along, aside = Path.Nearest(x, z)
	return along, if aside < 0 then 1 else 2, math.abs(aside) - Strew.Rim
end

-- Takes the plants of one layer away round a place, and says how many went.
local function Take(self: Tread, layer: string, at: Vector3): number
	local reach = REACH[layer]
	local gone = 0
	local asked: { [number]: boolean } = {}
	-- A round may lie over the corner of up to four stretches.
	for side = -1, 1, 2 do
		for ahead = -1, 1, 2 do
			local stretch = Strew.Stretch(at.X + side * reach, at.Z + ahead * reach)
			local field = if asked[stretch] or self.Fields[stretch] == nil then nil else self.Fields[stretch][layer]
			asked[stretch] = true
			if field ~= nil then
				gone += field:ErasePlants(at, reach)
			end
		end
	end
	return gone
end

-- Clears one round and lays pressed grass there. `heading` is the way the car goes, as `Strew.Plant` has it.
local function Press(self: Tread, x: number, z: number, heading: number)
	-- By the middle of its square, so that the squares together leave no gap.
	x, z = (x // CELL + 0.5) * CELL, (z // CELL + 0.5) * CELL
	local along, hand, past = Place(x, z)
	if past < FIRST then
		return
	end
	local _, high = Strew.Ground(along, hand, past)
	local at = Vector3.new(x, high, z)
	local random = self.Random
	if Take(self, "Herb", at) > 0 then
		local spruce = Strew.Stand(along, hand)
		-- Under dark trees there is more moss than grass to lie down.
		local grass = 1 - 0.6 * spruce * math.clamp((past - 2.5) / 3.5, 0, 1)
		for side = -1, 1 do
			local own = past + side * 0.9 + 0.4 * (random:NextNumber() - 0.5)
			local place = along + 0.4 * (random:NextNumber() - 0.5)
			if own > Strew.Edge(place, hand) - 0.2 and random:NextNumber() < grass then
				local kind = if own < 0.25 then "Pressed1" else "Pressed2"
				Strew.Plant(kind, place, hand, own, 0.85 + 0.35 * random:NextNumber(), 1, 0.95, random:NextNumber(), nil, heading + 0.5 * (random:NextNumber() - 0.5))
			end
		end
	end
	-- Of a bush broken wood and its leaves stay.
	for _ = 1, math.min(Take(self, "Wood", at), 2) do
		Strew.Plant("Sticks", along, hand, past + random:NextNumber() - 0.5, 1 + 0.6 * random:NextNumber(), 1, 1, 0.5)
		Strew.Plant("Fallen", along, hand, past + random:NextNumber() - 0.5, 1.1, 1, 0.9, 0.5)
	end
end

-- A wheel in soft ground leaves a piece of rut every so often, deeper mud where it slides.
local function Rut(self: Tread, index: number, wheel: Types.Wheel)
	local at = wheel.Contact
	if not wheel.Grounded or wheel.Surface ~= "Grass" then
		self.Last[index] = nil
		return
	end
	local last = self.Last[index]
	if last == nil then
		self.Last[index] = at
		return
	end
	local way = at - last
	if way.X * way.X + way.Z * way.Z < PIECE * PIECE then
		return
	end
	self.Last[index] = at
	local middle = (at + last) * 0.5
	local cell = CellOf(middle.X, middle.Z)
	if self.Rutted[cell] then
		return
	end
	self.Rutted[cell] = true
	local along, hand, past = Place(middle.X, middle.Z)
	local size = 0.92 + 0.12 * self.Random:NextNumber() + 0.25 * math.min(wheel.Slip, 1)
	Strew.Plant(if self.Random:NextNumber() < 0.5 then "Rut1" else "Rut2", along, hand, past, size, 1, 1, 0.5, nil, math.atan2(-way.Z, way.X))
end

-- Hands over what this tick has laid.
local function Lay(self: Tread)
	for stretch, kinds in Strew.Take() do
		local fields = self.Fields[stretch]
		if fields == nil then
			fields = {}
			self.Fields[stretch] = fields
		end
		local field = fields.Track
		if field == nil then
			field = Instance.new("FoliageField")
			field.Name = "Tracks"
			field.Parent = self.Parent
			fields.Track = field
		end
		for kind, bytes in kinds do
			field:AddPlants(`Verge{kind}`, bytes)
		end
	end
end

-- One tick, after the car has moved.
function Tread.Step(self: Tread, state: Types.CarState)
	if state.Resets ~= self.Resets then
		self.Resets = state.Resets
		table.clear(self.Last)
	end
	local near = math.abs(state.Aside) > Path.HalfWidth - CLEAR
	local frame = state.Frame
	if near then
		for index, pusher in self.Pushers do
			pusher.Position = (frame * CFrame.new(0, 0, PUSH * (index * 2 - 3))).Position
		end
	elseif self.Pushing then
		-- On the road nobody pushes, and the card has nothing to work out.
		for _, pusher in self.Pushers do
			pusher.Position = Vector3.new(0, -500, 0)
		end
	end
	self.Pushing = near
	if not near then
		return
	end
	debug.profilebegin("Rally.Tread")
	local way = if state.Velocity.Magnitude > 1 then state.Velocity else frame.LookVector
	local heading = math.atan2(-way.Z, way.X)
	for _, ahead in ROUNDS do
		local at = (frame * CFrame.new(0, 0, -ahead)).Position
		local cell = CellOf(at.X, at.Z)
		if not self.Trodden[cell] then
			self.Trodden[cell] = true
			Press(self, at.X, at.Z, heading)
		end
	end
	for index, wheel in state.Wheels do
		Rut(self, index, wheel)
	end
	Lay(self)
	debug.profileend()
end

return Tread
