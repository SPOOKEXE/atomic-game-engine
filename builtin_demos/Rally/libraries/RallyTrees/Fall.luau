--!strict
-- Trees that a car breaks. The standing plant is taken out of its field of the wood and the same plant is put into one of a few
-- spare fields, which turns and moves as a whole: the engine sends nothing to the card again for that. It snaps off a
-- splintered stump, is shoved out of the car's way, tips as a stem of its length does, bounces once and lies on the
-- ground. All stand again after `Fall.Mend`.

local RunService = game:GetService("RunService")

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Shed = require(script.Parent.Shed)
local Vehicle = require(script.Parent.Parent.RallyDrive.Vehicle)

local Fall = {}

-- One that can break: its plant as the wood has it, and what that is.
export type Tree = {
	Field: FoliageField,
	Species: string,
	Plant: buffer, -- `PLANT_BYTES` long
	At: Vector3, -- its foot, some centimetres in the ground
	Radius: number, -- of the stem
	Tall: number,
	Bare: number, -- metres of the stem below its boughs
	Reach: number, -- of its longest boughs, 0 for one without
	Breaks: number, -- as `Vehicle.Thing` has them
	Costs: number,
	Stump: string,
	Leaves: boolean,
}
export type Hit = { At: Vector3, Way: Vector3, Speed: number }

local PLANT_BYTES = 32
-- The radius that the meshes of stumps and broken ends are made with.
local STUMP_RADIUS = 0.2
Fall.StumpRadius = STUMP_RADIUS

-- How many lie at once. The oldest that nobody sees makes room, and its stump stays.
local MOST = 24
-- Metres from the car, behind it and on any side, from which one may go unseen.
local BEHIND, FAR = 40, 260

local GRAVITY = 9.81
-- Below this radius a stem is flung and lies at once.
local THIN = 0.08
-- Radians between the car's way and the ways it may fall, off to the side it was hit on, and how far each may vary. A hit
-- within `STRAIGHT` metres of the car's middle leaves both sides open. It falls where the fewest trees stand and not onto
-- the road, if there is such a way.
local ASIDE, VARIES = { math.rad(29), math.rad(42), math.rad(56) }, math.rad(4)
local STRAIGHT = 0.25
-- Metres round its way in which a tree stands in it, and the side of the squares that trees are looked up by.
local BESIDE, SQUARE = 3.5, 16
-- A second: how fast a stem that slides on the ground stops, and the share of its speed that air and boughs take for each
-- radian that it turns.
local RUBS, AIR = 4.5, 0.2
local BOUNCE = 0.24 -- the share of its turning that it comes up again with
local PROP = 0.45 -- metres that broken boughs hold a lying stem over the ground
-- Metres a second at which it leaves the car's front to the side, at least.
local SLIPS = 6.5
-- Radians a second that it turns with after the hit: at least, for each metre a second of the car, and at most.
local TIPS, TIPS_BY_SPEED, TIPS_MOST = 0.05, 0.042, 0.95
local TIPS_THIN, TIPS_THIN_BY_SPEED = 0.55, 0.035
-- How high the foot jumps off its stump, and in how many seconds it is down again.
local JUMP, JUMPS_FOR = 0.55, 0.5
-- A lying stem of this radius stops the car, from its foot to this share of its length. A thinner one and all crowns do not:
-- the car shoves them aside.
local SOLID, SOLID_SHARE = 0.15, 0.45
-- Metres above the car's floor that its body reaches, and what is kept between it and a stem.
local ROOF, ROOM = 1.45, 0.06
-- Boughs may hang over the bonnet and not into the cabin: metres that it reaches to each side, ahead and back of the car's
-- middle. They shove the tree off, faster the deeper they are in it, up to a speed that lets a quick car drive through.
local CABIN, CABIN_FRONT, CABIN_BACK = 0.8, 0.9, 1.5
local SHOVES, SHOVES_MOST = 5, 7
local SPRINGY = 0.85 -- the share of its reach that a bough keeps against the glass

type Slot = {
	Field: FoliageField,
	Tree: Tree?,
	Foot: Vector3,
	Way: Vector3, -- to which it falls, level
	Slide: Vector3, -- metres a second of its foot
	Side: number, -- of the car, right is 1
	Angle: number, -- from upright
	Spin: number,
	Rest: number, -- the angle at which it meets the ground
	Rolled: number, -- radians round its own length
	Landed: boolean,
	Still: boolean,
	Age: number,
	Lies: Vehicle.Thing?, -- what the car meets of a thick one
	Thrown: boolean, -- it was hit again where it lay, and stops nothing any more
	Before: CFrame, -- a tick ago
	Now: CFrame,
}

local slots: { Slot } = {}
local stumps: FoliageField? = nil
local down: { Tree } = {}
local squares: { [number]: { Vector3 } } = {}
local fresh: { Vehicle.Collider } = {}
local since, tick = 0, 1 / 60
local UP = Vector3.yAxis

local function Pose(slot: Slot): CFrame
	return CFrame.new(slot.Foot) * CFrame.fromAxisAngle(UP:Cross(slot.Way), slot.Angle) * CFrame.Angles(0, slot.Rolled, 0)
end

-- How far it can tip before it lies on the ground, bumps on the way included.
local function RestAt(slot: Slot, tree: Tree): number
	local foot, way = slot.Foot, slot.Way
	local base = Path.Height(foot.X, foot.Z) + tree.Radius
	local steepest = -math.huge
	for step = 1, 8 do
		local out = tree.Tall * step / 8
		local at = foot + way * out
		local prop = tree.Radius * (1 - step / 9) + PROP * math.min(1, tree.Radius / 0.15) * math.min(1, step / 3)
		steepest = math.max(steepest, (Path.Height(at.X, at.Z) + prop - base) / out)
	end
	return math.pi / 2 - math.atan(steepest)
end

local function SquareOf(x: number, z: number): number
	return math.floor(x / SQUARE) * 65536 + math.floor(z / SQUARE)
end

-- Tells of a tree that stands, before any falls: none is laid over it if there is another way.
function Fall.Stands(x: number, z: number, radius: number)
	local square = SquareOf(x, z)
	local held = squares[square]
	if held == nil then
		held = {}
		squares[square] = held
	end
	table.insert(held, Vector3.new(x, radius, z))
end

-- How much is in the way of a stem that falls there: trees, and most of all the road.
local function InTheWay(tree: Tree, way: Vector3): number
	local at, tall = tree.At, tree.Tall
	local cost = 0
	for _, share in { 0.4, 0.75, 1 } do
		local tip = at + way * (tall * share)
		local _, aside = Path.Nearest(tip.X, tip.Z)
		if math.abs(aside) < Path.HalfWidth + 1 then
			cost += 100
		end
	end
	local middle = at + way * (tall / 2)
	for across = -1, 1 do
		for along = -1, 1 do
			for _, other in squares[SquareOf(middle.X + across * SQUARE, middle.Z + along * SQUARE)] or {} do
				local off = Vector3.new(other.X - at.X, 0, other.Z - at.Z)
				local out = off:Dot(way)
				if out > 1 and out < tall and (off - way * out).Magnitude < BESIDE then
					cost += 1 + 6 * other.Y
				end
			end
		end
	end
	return cost
end

-- Gets the boughs out of the cabin, the shorter way of ahead and aside.
local function Shove(slot: Slot, tree: Tree, frame: CFrame)
	if tree.Reach == 0 or (slot.Foot - frame.Position).Magnitude > tree.Tall + 4 then
		return
	end
	local leans, tips = math.sin(slot.Angle), math.cos(slot.Angle)
	local stem = UP * tips + slot.Way * leans
	local ahead: number, aside: number = 0, 0
	for along = tree.Bare, tree.Tall, 0.5 do
		local reach = tree.Reach * SPRINGY * math.min(1, 1.4 * (tree.Tall - along) / (tree.Tall - tree.Bare))
		local at = frame:PointToObjectSpace(slot.Foot + stem * along)
		if at.Y > ROOF + reach * leans or at.Y < -1 then
			continue
		end
		local front: number, side: number = at.Z + CABIN_FRONT + reach, CABIN + reach - at.X * slot.Side
		if front > 0 and side > 0 and at.Z < CABIN_BACK + reach and side < 2 * (CABIN + reach) then
			ahead, aside = math.max(ahead, front), math.max(aside, side)
		end
	end
	if ahead == 0 then
		return
	end
	local way = (frame.LookVector * Vector3.new(1, 0, 1)).Unit
	if aside < ahead then
		way = Vector3.new(-way.Z, 0, way.X) * slot.Side
	end
	local pace = slot.Slide:Dot(way)
	slot.Slide += way * math.max(0, math.min(math.min(aside, ahead) * SHOVES, SHOVES_MOST) - pace)
	slot.Still = false
	-- Where it stopped the car it is no longer. It does again where it comes to rest.
	if slot.Lies ~= nil and not slot.Thrown then
		slot.Lies.Down = true
		slot.Lies = nil
	end
end

-- Keeps a stem out of the car: it goes before the car's front and off to its side. `frame` stands on the ground.
local function Clear(slot: Slot, tree: Tree, frame: CFrame)
	local lying = slot.Lies
	if lying ~= nil and not lying.Down then
		return
	end
	local lies = slot.Angle > 1
	local reach = if lies then tree.Tall * 0.8 else 2
	if (slot.Foot - frame.Position).Magnitude > reach + 4 then
		return
	end
	local stem = (UP * math.cos(slot.Angle) + slot.Way * math.sin(slot.Angle)).Unit
	local wide, long = Vehicle.HalfWidth + tree.Radius + ROOM, Vehicle.HalfLength + tree.Radius + ROOM
	local ahead, aside, touch = 0, 0, 0
	for along = 0, reach, 0.5 do
		local at = frame:PointToObjectSpace(slot.Foot + stem * along)
		if at.Y > ROOF or at.Y < -0.6 then
			continue
		end
		local front, side = at.Z + long, wide - at.X * slot.Side
		if front <= 0 or at.Z > long or side <= 0 or side > 2 * wide then
			continue
		end
		if front < side then
			if front > ahead then
				ahead, touch = front, along
			end
		else
			aside = math.max(aside, side)
		end
	end
	if ahead == 0 and aside == 0 then
		return
	end
	local way = (frame.LookVector * Vector3.new(1, 0, 1)).Unit
	local right = Vector3.new(-way.Z, 0, way.X) * slot.Side
	if lies then
		-- A rod that is pushed beside its middle swings round, and so its short end lets the car by.
		local centre = tree.Tall * 0.4
		local lever = touch - centre
		local stiff = tree.Tall * tree.Tall / 12
		local held = stiff + lever * lever
		local middle = slot.Foot + slot.Way * centre + way * (ahead * stiff / held)
		slot.Way = CFrame.Angles(0, (slot.Way * lever):Cross(way * ahead).Y / held, 0):VectorToWorldSpace(slot.Way)
		slot.Foot = middle - slot.Way * centre + right * aside
		slot.Rest = RestAt(slot, tree)
	else
		slot.Foot += way * ahead + right * aside
	end
	-- It keeps the car's pace for a moment and slips off to the side.
	local off = slot.Slide:Dot(right)
	slot.Slide = right * math.max(off, SLIPS) + way * math.max(slot.Slide:Dot(way), ahead / tick * 0.5)
	if slot.Still then
		slot.Still, slot.Landed = false, true
	end
end

-- Lets a thick one that lies stop the car, as long as the car does not stand at it. Hit as hard as when it stood, it is thrown aside.
local function Settle(slot: Slot, tree: Tree)
	if tree.Radius < SOLID or slot.Lies ~= nil then
		return
	end
	local thing: Vehicle.Thing = {
		Breaks = tree.Breaks,
		Costs = tree.Costs * 0.6,
		Sound = "Wood",
		Size = math.clamp(tree.Radius / 0.25, 0.1, 1),
		Down = true,
		Break = function()
			slot.Still, slot.Slide, slot.Thrown = false, Vector3.zero, true
		end,
		Mend = function() end,
	}
	-- The car takes `Down` back before it calls this, but the stem is gone by then.
	thing.Mend = function()
		thing.Down = true
	end
	slot.Lies = thing
	for out = 0, tree.Tall * SOLID_SHARE, 0.8 do
		local at = slot.Foot + slot.Way * out
		table.insert(fresh, { X = at.X, Z = at.Z, Radius = tree.Radius, Thing = thing })
	end
end

local function Move(slot: Slot, tree: Tree, frame: CFrame, seconds: number)
	slot.Age += seconds
	slot.Before = slot.Now
	if not slot.Still then
		slot.Foot += slot.Slide * seconds
		slot.Slide *= math.exp(-RUBS * seconds)
	end
	if slot.Landed then
		-- The car may come back from any side: it goes to the side that most of it lies on.
		local middle = frame:PointToObjectSpace(slot.Foot + slot.Way * (tree.Tall * 0.4))
		if math.abs(middle.X) > 1.5 then
			slot.Side = math.sign(middle.X)
		end
	end
	Clear(slot, tree, frame)
	Shove(slot, tree, frame)
	if slot.Still then
		local lying = slot.Lies
		if lying ~= nil and lying.Down and not slot.Thrown and (slot.Foot + slot.Way * (tree.Tall / 4) - frame.Position).Magnitude > tree.Tall / 4 + 4 then
			lying.Down = false
		end
		return
	end
	-- The foot comes out of the ground as the stem leaves its stump, and lies on it at the end.
	local ground = Path.Height(slot.Foot.X, slot.Foot.Z)
	local lies = math.sin(math.min(slot.Angle, math.pi / 2))
	local jumps = math.min(slot.Age / JUMPS_FOR, 1)
	local goal = ground - 0.06 + (tree.Radius + 0.06) * lies + JUMP * 4 * jumps * (1 - jumps) + 0.25 * jumps * (1 - lies)
	if slot.Landed and slot.Slide.Magnitude > 0.5 then
		slot.Rest = RestAt(slot, tree)
	end
	slot.Foot = Vector3.new(slot.Foot.X, slot.Foot.Y + (goal - slot.Foot.Y) * math.min(1, seconds * 24), slot.Foot.Z)
	-- A stem of even weight that turns about its foot.
	local pulls = 1.5 * GRAVITY / math.max(tree.Tall, 2)
	slot.Spin += (pulls * math.sin(slot.Angle) - AIR * slot.Spin * math.abs(slot.Spin)) * seconds
	slot.Angle += slot.Spin * seconds
	if slot.Angle >= slot.Rest then
		slot.Angle = slot.Rest
		if not slot.Landed then
			slot.Landed = true
			slot.Rest = RestAt(slot, tree)
			slot.Angle = math.min(slot.Angle, slot.Rest)
			Shed.Land(slot.Foot, slot.Way, tree.Tall, tree.Radius, tree.Leaves)
		end
		slot.Spin = if slot.Spin > 0.25 then -BOUNCE * slot.Spin else 0
		if slot.Spin == 0 and slot.Slide.Magnitude < 0.05 then
			slot.Still = true
			Settle(slot, tree)
		end
	end
	slot.Now = Pose(slot)
end

-- Plants one of each kind deep in the ground, so that the engine has read its meshes before the drive wants them: the stumps
-- and broken ends for the first tree that breaks, and trees that grow only further on.
function Fall.Show(kinds: { string })
	local start = Path.Point(Path.StartAlong, 0) - UP * 40
	for _, kind in kinds do
		assert(stumps, "Fall.Build comes first"):AddPlants(kind, Fall.Plant(start, 1))
	end
end

-- Makes the spare fields. `parent` is the folder that holds the species.
function Fall.Build(parent: Instance)
	table.clear(slots)
	table.clear(down)
	table.clear(squares)
	table.clear(fresh)
	Shed.Build(parent)
	local field = Instance.new("FoliageField")
	field.Name = "RallyStumps"
	field.Parent = parent
	stumps = field
	for index = 1, MOST do
		local spare = Instance.new("FoliageField")
		spare.Name = `RallyFalling{index}`
		spare.Parent = parent
		slots[index] = {
			Field = spare, Tree = nil :: Tree?, Foot = Vector3.zero, Way = Vector3.xAxis, Slide = Vector3.zero, Side = 1, Angle = 0, Spin = 0, Rest = 0,
			Rolled = 0, Landed = false, Still = true, Age = 0, Lies = nil :: Vehicle.Thing?, Thrown = false, Before = CFrame.identity, Now = CFrame.identity,
		}
	end
	-- The wood moves with the ticks, and a picture between two of them shows a place between two.
	RunService.RenderStepped:Connect(function(seconds: number)
		since += seconds
		local share = math.min(since / tick, 1)
		for _, slot in slots do
			if slot.Tree ~= nil and slot.Before ~= slot.Now then
				slot.Field.CFrame = slot.Before:Lerp(slot.Now, share)
			end
		end
	end)
end

-- A plant as a field takes it, upright and in its own colours.
function Fall.Plant(at: Vector3, scale: number, turn: number?): buffer
	local plant = buffer.create(PLANT_BYTES)
	buffer.writef32(plant, 0, at.X)
	buffer.writef32(plant, 4, at.Y)
	buffer.writef32(plant, 8, at.Z)
	buffer.writef32(plant, 12, scale)
	buffer.writei16(plant, 18, math.round(32767 * math.sin((turn or 0) / 2)))
	buffer.writei16(plant, 22, math.round(32767 * math.cos((turn or 0) / 2)))
	buffer.writeu32(plant, 24, 0xFFFFFFFF)
	return plant
end

local function Free(slot: Slot)
	slot.Field:ErasePlants(slot.Field.CFrame.Position, 1)
	if slot.Lies ~= nil then
		slot.Lies.Down = true
	end
	slot.Tree, slot.Lies, slot.Before = nil, nil, slot.Now
end

-- An empty spare field, or that of the oldest one that nobody sees, or of the oldest.
local function Spare(from: Vector3, ahead: Vector3): Slot
	local oldest, unseen: Slot? = slots[1], nil
	for _, slot in slots do
		if slot.Tree == nil then
			return slot
		end
		if slot.Age > oldest.Age then
			oldest = slot
		end
		local off = slot.Foot - from
		local hidden = off.Magnitude > FAR or (off.Magnitude > BEHIND and off:Dot(ahead) < 0)
		if hidden and (unseen == nil or slot.Age > unseen.Age) then
			unseen = slot
		end
	end
	local freed = unseen or oldest
	Free(freed)
	return freed
end

function Fall.Break(tree: Tree, hit: Hit)
	if tree.Field:ErasePlants(tree.At, 0.02, tree.Species) == 0 then
		return
	end
	table.insert(down, tree)
	local way = hit.Way
	local right = Vector3.new(-way.Z, 0, way.X)
	local across = (tree.At - hit.At):Dot(right)
	local slot = Spare(hit.At, way)
	local dice = Random.new(math.floor(tree.At.X * 100) * 7919 + math.floor(tree.At.Z * 100))
	local side, off, least = 1, 0, math.huge
	for _, hand in { -1, 1 } do
		if hand * across < -STRAIGHT then
			continue
		end
		for _, angle in ASIDE do
			local turned = hand * (angle + dice:NextNumber(-VARIES, VARIES))
			local cost = InTheWay(tree, way * math.cos(turned) + right * math.sin(turned)) + dice:NextNumber()
			if cost < least then
				side, off, least = hand, turned, cost
			end
		end
	end
	local thin = tree.Radius < THIN
	slot.Tree, slot.Side = tree, side
	slot.Foot = tree.At
	slot.Way = way * math.cos(off) + right * math.sin(off)
	slot.Slide = way * (hit.Speed * (if thin then 0.75 else 0.5)) + right * side * (if thin then 3.5 else 3)
	slot.Angle = 0
	slot.Spin = if thin then TIPS_THIN + TIPS_THIN_BY_SPEED * hit.Speed else math.min(TIPS + TIPS_BY_SPEED * hit.Speed, TIPS_MOST)
	slot.Rolled, slot.Landed, slot.Still, slot.Thrown, slot.Age = 0, false, false, false, 0
	slot.Rest = RestAt(slot, tree)
	slot.Now = Pose(slot)
	slot.Before = slot.Now

	local plant = buffer.create(PLANT_BYTES)
	buffer.copy(plant, 0, tree.Plant)
	for axis = 0, 2 do
		buffer.writef32(plant, axis * 4, 0)
	end
	slot.Field.CFrame = slot.Now
	slot.Field:AddPlants(tree.Species, plant)
	slot.Field:AddPlants("RallyTorn1", Fall.Plant(Vector3.zero, tree.Radius / STUMP_RADIUS))
	if stumps ~= nil then
		stumps:AddPlants(tree.Stump, Fall.Plant(tree.At, tree.Radius / STUMP_RADIUS, dice:NextNumber(0, 6)))
	end
	Shed.Snap(tree.At, way, hit.Speed, tree.Tall, tree.Radius, tree.Leaves)
end

-- One tick, after the car's.
function Fall.Step(frame: CFrame, seconds: number)
	since, tick = 0, seconds
	for _, slot in slots do
		local tree = slot.Tree
		if tree ~= nil then
			Move(slot, tree, frame, seconds)
		end
	end
end

-- Circles of stems that came to lie since the last call, for the car.
function Fall.Fresh(): { Vehicle.Collider }?
	if #fresh == 0 then
		return nil
	end
	local list = fresh
	fresh = {}
	return list
end

-- Puts one back as it stood.
function Fall.Mend(tree: Tree)
	local at = table.find(down, tree)
	if at == nil then
		return
	end
	table.remove(down, at)
	tree.Field:AddPlants(tree.Species, tree.Plant)
	if stumps ~= nil then
		stumps:ErasePlants(tree.At, 0.02, tree.Stump)
	end
	for _, slot in slots do
		if slot.Tree == tree then
			Free(slot)
		end
	end
end

-- How the tree that stood at a place falls, for tests.
function Fall.Look(x: number, z: number): (Slot?, Tree?)
	for _, slot in slots do
		local tree = slot.Tree
		if tree ~= nil and math.abs(tree.At.X - x) < 0.02 and math.abs(tree.At.Z - z) < 0.02 then
			return slot, tree
		end
	end
	return nil, nil
end

return Fall
