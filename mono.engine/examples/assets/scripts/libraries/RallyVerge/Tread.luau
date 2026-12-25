--!strict
-- What the car does to the verge. A plant under it would grow up through its floor, so it goes, and pressed grass and
-- ruts lie there from then on. What stands beside the car gives way to it and rises again behind it.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Types = require(script.Parent.Parent.RallyShared.Types)
local Plants = require(script.Parent.Plants)
local Strew = require(script.Parent.Strew)

local Tread = {}
Tread.__index = Tread

-- Rounds under the car in which plants are taken away: metres ahead of its middle, to each side of it, and how far each
-- reaches. The car is 4.1 m long and 1.8 m wide. Grass stands as near to it as its blades allow, so two small rounds side by
-- side go for it, and one large for bushes, whose crowns are wider than their stems.
type Round = { Ahead: { number }, Aside: { number }, Reach: number, Cell: number }
local ROUNDS: { [string]: Round } = {
	Herb = { Ahead = { 1.65, 0.75, -0.2, -1.15, -1.75 }, Aside = { -0.5, 0.5 }, Reach = 0.95, Cell = 0.3 },
	Wood = { Ahead = { 1.65, 0.55, -0.55, -1.65 }, Aside = { 0 }, Reach = 2.05, Cell = 0.5 },
	Swept = { Ahead = { 1.7, 0.9, 0.1, -0.7, -1.4 }, Aside = { -0.45, 0.45 }, Reach = 0.72, Cell = 0 },
}
-- Metres past the shoulder at which such a round first meets a plant.
local FIRST = -2.9
-- Metres of road between the car's middle and the asphalt's edge at which nothing here has work.
local CLEAR = 1.6
-- Metres between two pieces of a rut, and between two bunches of the grass that the car sweeps.
local PIECE = 0.5
-- From the car's middle to the bunches beside its sill.
local SILL = 1.34
-- Places, ahead of the car's middle, that push plants aside, and the size of the part that says how far.
local PUSH, PUSH_SIZE = 1.15, 2.4

-- The plants of one stretch of land, by what the car does to them.
export type Fields = { [string]: FoliageField }

export type Tread = typeof(setmetatable(
	{} :: {
		Fields: { [number]: Fields },
		Parent: Instance,
		Random: Random,
		Trodden: { [string]: { [number]: boolean } }, -- by layer, squares whose round is done
		Rutted: { [number]: boolean }, -- squares with a piece of rut
		Pressed: { [number]: boolean }, -- squares with grass pressed flat
		Last: { Vector3? }, -- where each wheel last left one
		Swept: Vector3?, -- where the car last swept grass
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
		Trodden = { Herb = {}, Wood = {} } :: { [string]: { [number]: boolean } },
		Rutted = {},
		Pressed = {},
		Last = {},
		Swept = nil :: Vector3?,
		Pushers = { Pusher(parent), Pusher(parent) },
		Pushing = false,
		Resets = -1,
	}, Tread)
end

local LAYERS: { [string]: string } = {}
for _, kind in Plants.Kinds do
	LAYERS[kind.Name] = kind.Layer
end

local function CellOf(x: number, z: number, side: number): number
	return x // side * 65536 + z // side
end

-- Where a place is along the road, on which hand of it, and how far past the shoulder.
local function Place(x: number, z: number): (number, number, number)
	local along, aside = Path.Nearest(x, z)
	return along, if aside < 0 then 1 else 2, math.abs(aside) - Strew.Rim
end

-- Takes the plants of one layer away round a place, and says how many went.
local function Take(self: Tread, layer: string, at: Vector3): number
	local reach = ROUNDS[layer].Reach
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

-- Whether there is grass at a place to lie down. Under dark trees there is more moss.
local function Grows(self: Tread, along: number, hand: number, past: number): boolean
	return past > Strew.Edge(along, hand) - 0.1
		and self.Random:NextNumber() < 1 - 0.6 * Strew.Stand(along, hand) * math.clamp((past - 2.5) / 3.5, 0, 1)
end

-- Takes away what stands where the car is. The first round to come to a square of a layer does it for good: a layer whose
-- squares have no size is asked each time.
local function Clear(self: Tread, layer: string, frame: CFrame)
	local round = ROUNDS[layer]
	local side = round.Cell
	for _, ahead in round.Ahead do
		for _, aside in round.Aside do
			local at = (frame * CFrame.new(aside, 0, -ahead)).Position
			if side > 0 then
				local cell = CellOf(at.X, at.Z, side)
				if self.Trodden[layer][cell] then
					continue
				end
				self.Trodden[layer][cell] = true
				-- By the middle of its square, so that the squares together leave no gap.
				at = Vector3.new((at.X // side + 0.5) * side, at.Y, (at.Z // side + 0.5) * side)
			end
			local along, hand, past = Place(at.X, at.Z)
			if past < FIRST then
				continue
			end
			local _, high = Strew.Ground(along, hand, past)
			local gone = Take(self, layer, Vector3.new(at.X, high, at.Z))
			if layer == "Wood" then
				-- Broken wood and its leaves stay.
				for _ = 1, math.min(gone, 2) do
					Strew.Plant("Sticks", along, hand, past + self.Random:NextNumber() - 0.5, 1 + 0.6 * self.Random:NextNumber(), 1, 1, 0.5)
					Strew.Plant("Fallen", along, hand, past + self.Random:NextNumber() - 0.5, 1.1, 1, 0.9, 0.5)
				end
			end
		end
	end
end

-- Every half metre: grass pressed flat under the whole car, bunches that bow out from its sills, and behind it what the floor
-- has only stroked down, between the wheels.
local function Sweep(self: Tread, frame: CFrame, way: Vector3)
	local at = frame.Position
	local last = self.Swept
	if last and (at - last).Magnitude < PIECE then
		return
	end
	self.Swept = at
	local random = self.Random
	local ahead = if way:Dot(frame.LookVector) < 0 then -1 else 1
	-- `once` is for what stays: it lies there already when the car comes back.
	local function Leave(kind: string, aside: number, front: number, size: number, lean: Vector3, once: boolean)
		local spot = (frame * CFrame.new(aside, 0, -front * ahead)).Position
		local along, hand, past = Place(spot.X, spot.Z)
		if once then
			local cell = CellOf(spot.X, spot.Z, 0.35)
			if self.Pressed[cell] then
				return
			end
			self.Pressed[cell] = true
		end
		if Grows(self, along, hand, past) then
			local heading = math.atan2(-lean.Z, lean.X) + 0.6 * (random:NextNumber() - 0.5)
			-- The first pressed one is for gravel, the second for soft ground.
			local variant = if once then (if past < 0.25 then 1 else 2) else random:NextInteger(1, 2)
			Strew.Plant(`{kind}{variant}`, along, hand, past, size, if once then 1 else 0.8, 0.95, random:NextNumber(), nil, heading)
		end
	end
	for side = -1, 1, 2 do
		local out = frame.RightVector * side
		for _ = 1, 2 do
			Leave("Bowed", side * (SILL + 0.22 * random:NextNumber()), 1.9 - 0.5 * random:NextNumber(), 0.75 + 0.4 * random:NextNumber(), out + way.Unit * 0.5, false)
		end
		Leave("Stroked", side * (0.12 + 0.24 * random:NextNumber()), -2.45 - 0.3 * random:NextNumber(), 0.75 + 0.35 * random:NextNumber(), way, false)
	end
	for index = -1.5, 1.5 do
		Leave("Pressed", index * 0.78 + 0.3 * (random:NextNumber() - 0.5), 0.3 * random:NextNumber(), 0.85 + 0.35 * random:NextNumber(), way, true)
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
	local cell = CellOf(middle.X, middle.Z, PIECE)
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
		for kind, bytes in kinds do
			-- What it breaks off a bush lies there like its tracks.
			local layer = if LAYERS[kind] == "Swept" then "Swept" else "Track"
			local field = fields[layer]
			if field == nil then
				field = Instance.new("FoliageField")
				field.Name = "Tracks"
				field.Parent = self.Parent
				fields[layer] = field
			end
			field:AddPlants(`Verge{kind}`, bytes)
		end
	end
end

-- One tick, after the car has moved.
function Tread.Step(self: Tread, state: Types.CarState)
	if state.Resets ~= self.Resets then
		self.Resets = state.Resets
		table.clear(self.Last)
		self.Swept = nil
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
	Clear(self, "Herb", frame)
	Clear(self, "Wood", frame)
	Clear(self, "Swept", frame)
	Sweep(self, frame, way)
	for index, wheel in state.Wheels do
		Rut(self, index, wheel)
	end
	Lay(self)
	debug.profileend()
end

return Tread
