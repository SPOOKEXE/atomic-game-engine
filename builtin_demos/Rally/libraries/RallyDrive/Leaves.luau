--!strict
-- Leaves that can stand between the chase camera and the car: young trees, low boughs and tall bushes. None of them stops the
-- view's arm as a trunk does. Each counts as a round crown, as wide at its top as below: a young birch is.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Vehicle = require(script.Parent.Vehicle)

local Leaves = {}
Leaves.__index = Leaves

-- A bush by its foot, its height and how far it reaches from its middle, all in metres.
export type Bush = { At: Vector3, Tall: number, Reach: number }
export type Crown = { Middle: Vector3, Reach: number, Half: number }

-- What `RallyTrees` tells of a tree beside its circle: the stem's radius, the height, the metres below the boughs and how far
-- these reach, all of a tree of scale one.
type Kind = { Trunk: number, Tall: number?, Crown: { number }? }

local CELL = 8
-- Metres over a tree's foot: boughs that begin higher than this are over the camera.
local HIGH = 3
-- What the verge takes away under the car: metres ahead of its middle, and how far round there.
local TRODDEN, TRODDEN_REACH = { 1.65, 0, -1.65 }, 2
-- Places on the car that should be seen from behind, in its own frame: the tail's corners, the roof's and its middle.
local SEEN = {
	Vector3.new(-0.7, 0.75, 2),
	Vector3.new(0.7, 0.75, 2),
	Vector3.new(-0.5, 1.25, 1.2),
	Vector3.new(0.5, 1.25, 1.2),
	Vector3.new(0, 1.35, 0),
}

-- The rim of a crown is thin: it hides all from this share of its reach on, and from so many metres under its top. Its last
-- twigs stand so many metres over what is told as its height.
local RIM, TOP, TWIGS = 0.4, 0.35, 0.25

export type Leaves = typeof(setmetatable(
	{} :: {
		Bushes: { [number]: { Crown } },
		Trees: { [any]: Crown | false }, -- by collider, made when the car first comes near
	},
	Leaves
))

local function CellOf(x: number, z: number): number
	return math.floor(x / CELL) * 65536 + math.floor(z / CELL)
end

local function CrownOf(foot: Vector3, low: number, high: number, reach: number): Crown
	return { Middle = foot + Vector3.new(0, (low + high) / 2, 0), Reach = reach, Half = (high - low) / 2 }
end

function Leaves.new(): Leaves
	return setmetatable({ Bushes = {}, Trees = {} }, Leaves)
end

function Leaves.Learn(self: Leaves, bushes: { Bush })
	for _, bush in bushes do
		local cell = CellOf(bush.At.X, bush.At.Z)
		local held = self.Bushes[cell]
		if held == nil then
			held = {}
			self.Bushes[cell] = held
		end
		table.insert(held, CrownOf(bush.At, 0.1 * bush.Tall, bush.Tall, bush.Reach))
	end
end

-- Forgets the bushes that the car drives down. Call it for each frame of the car off the road.
function Leaves.Tread(self: Leaves, frame: CFrame)
	for _, ahead in TRODDEN do
		local at = frame:PointToWorldSpace(Vector3.new(0, 0, -ahead))
		for across = -1, 1 do
			for along = -1, 1 do
				local held = self.Bushes[CellOf(at.X + across * TRODDEN_REACH, at.Z + along * TRODDEN_REACH)]
				if held == nil then
					continue
				end
				for index = #held, 1, -1 do
					local off = held[index].Middle - at
					if off.X * off.X + off.Z * off.Z < TRODDEN_REACH * TRODDEN_REACH then
						held[index] = held[#held]
						held[#held] = nil
					end
				end
			end
		end
	end
end

local function TreeOf(self: Leaves, collider: Vehicle.Collider): Crown?
	local known = self.Trees[collider]
	if known ~= nil then
		return known or nil
	end
	local crown: Crown? = nil
	local kind: Kind? = (collider :: any).Kind
	local boughs = if kind ~= nil then kind.Crown else nil
	if kind ~= nil and boughs ~= nil and kind.Tall ~= nil then
		local scale = collider.Radius / kind.Trunk
		if boughs[1] * scale < HIGH then
			local foot = Vector3.new(collider.X, Path.Height(collider.X, collider.Z), collider.Z)
			crown = CrownOf(foot, boughs[1] * scale, kind.Tall * scale, boughs[2] * scale)
		end
	end
	self.Trees[collider] = crown or false
	return crown
end

-- What stands beside the way from one place to another, no longer than a square of the table.
function Leaves.Beside(self: Leaves, car: Vehicle.Vehicle, from: Vector3, to: Vector3): { Crown }
	local found: { Crown } = {}
	local wayX, wayZ = to.X - from.X, to.Z - from.Z
	local long = math.max(wayX * wayX + wayZ * wayZ, 1e-6)
	local function Meet(crown: Crown)
		local offX, offZ = crown.Middle.X - from.X, crown.Middle.Z - from.Z
		local share = math.clamp((offX * wayX + offZ * wayZ) / long, 0, 1)
		offX, offZ = offX - share * wayX, offZ - share * wayZ
		-- The car is wider than a line.
		local reach = crown.Reach + 1
		if offX * offX + offZ * offZ < reach * reach then
			table.insert(found, crown)
		end
	end
	local here = CellOf((from.X + to.X) / 2, (from.Z + to.Z) / 2)
	for across = -1, 1 do
		for along = -1, 1 do
			local cell = here + across * 65536 + along
			for _, collider in car.Colliders[cell] or {} do
				local crown = TreeOf(self, collider)
				if crown ~= nil and not (collider.Thing ~= nil and collider.Thing.Down) then
					Meet(crown)
				end
			end
			for _, crown in self.Bushes[cell] or {} do
				Meet(crown)
			end
		end
	end
	return found
end

-- How much of the car they hide from an eye, 0 to 1. A look through the thin rim of a crown counts for less.
function Leaves.Hide(crowns: { Crown }, eye: Vector3, frame: CFrame): number
	local hidden = 0
	for _, place in SEEN do
		local way = frame:PointToWorldSpace(place) - eye
		local flat = math.max(way.X * way.X + way.Z * way.Z, 1e-6)
		local most = 0
		for _, crown in crowns do
			-- Where the look passes nearest to the stem: how far inside the crown that is, from the side and from its ends.
			local off = crown.Middle - eye
			local share = math.clamp((off.X * way.X + off.Z * way.Z) / flat, 0, 1)
			local asideX, asideZ = off.X - share * way.X, off.Z - share * way.Z
			local across = (1 - math.sqrt(asideX * asideX + asideZ * asideZ) / crown.Reach) / RIM
			local below = (crown.Half + TWIGS - math.abs(off.Y - share * way.Y)) / TOP
			most = math.max(most, math.min(across, below))
		end
		hidden += math.min(most, 1)
	end
	return hidden / #SEEN
end

return Leaves
