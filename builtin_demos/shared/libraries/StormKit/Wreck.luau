--!strict
-- What the wind does to the town: it tears off what it is strong enough for, carries it, and drops it
-- where it dies down. What has come to rest stands still again, so a wrecked town costs no more than a
-- whole one, until the next storm picks it up.
local PhysicsService = game:GetService("PhysicsService")
local Town = require(script.Parent.Town)

local Wreck = {}

-- Pieces that may fly at once, pieces let go in one step, and steps between two looks at one structure
-- or one flying piece.
local FLYING, EACH_STEP, STRIDE = 160, 6, 6
-- Pieces with a face smaller than this, in square metres, hit nothing. They lie where they come down.
local SMALL = 9
-- The world's pull, in metres a second squared.
local GRAVITY = 9.81
-- A wind that carries a thing of each kind against gravity, in metres a second. Light, flat things
-- need little.
local FLOATS: { [string]: number } = {
	Shingle = 24, Tin = 22, Glass = 30, Trim = 24, Fence = 25, Awning = 24, Sign = 26, Wire = 26, Pole = 40,
	Gable = 29, Wall = 32, Inside = 34, Brick = 44, Tank = 42, Steel = 40,
}
-- Metres a second at which a whole house lets go of its foundation, how many may be up at once, the
-- wind that keeps one up, and the pieces a structure has for it to count as a house.
local UPROOT, HOUSES, HOUSE_FLOATS, HOUSE_PIECES = 66, 3, 38, 40
-- Metres a second under which a piece on the ground is at rest, and the seconds it has to be.
local STILL, SETTLE = 0.7, 0.8

-- `Holds` is the wind that takes it up again once it lies. `Rest` counts how long it has been still.
-- `Left` is the seconds until the wind lets go of it: no piece goes round for ever.
-- `Born` is the step it was let go in: it is a body only from the next one on.
type Flier = { Born: number, Left: number, Part: BasePart, All: { BasePart }, Floats: number, Holds: number, Rest: number, Lies: boolean, Pushed: boolean }

-- A house in the air. It is one lump that `Body` is a piece of, and it sheds pieces as it goes.
type House = { Group: BreakGroup, Body: BasePart, Pieces: { Town.Piece }, Mass: number, Age: number, Fell: number }

local town: Town.Built
local houses: { House } = {}
local fliers: { Flier } = {}
local cursor, step, clock = 0, 0, 0
-- How long each piece has borne more than it can, in seconds.
local worn: { [BasePart]: number } = {}
local random = Random.new(77)

-- Counts for the panel and for tests, since the last reset.
Wreck.Torn = 0
Wreck.Lifted = 0
Wreck.Flying = 0

-- Starts over with a fresh town.
function Wreck.Begin(fresh: Town.Built)
	town = fresh
	table.clear(fliers)
	table.clear(houses)
	table.clear(worn)
	Wreck.Torn, Wreck.Lifted, Wreck.Flying = 0, 0, 0
	PhysicsService:SetDestructionLimits({ PiecesPerTick = 200, FallenPieces = 4096 })
end

local function fly(part: BasePart, all: { BasePart }, floats: number, holds: number)
	for _, each in all do
		each.CollisionGroup = Town.FLYING
		-- A sweep of everything the wind carries costs more than a piece that slips through a wall.
		each.CollisionDetection = Enum.CollisionDetection.Discrete
	end
	table.insert(fliers, { Born = step, Left = random:NextNumber(4, 11), Part = part, All = all, Floats = floats, Holds = holds, Rest = 0, Lies = false, Pushed = false })
	Wreck.Flying += 1
end

-- Gives the wind a thing from outside the town, such as a tree. `all` are the parts that go with `body`.
Wreck.Throw = fly

-- Sends one piece off by itself.
local function shed(piece: Town.Piece)
	local part = piece.Part
	local size = part.Size
	if size.X * size.Y * size.Z / math.min(size.X, size.Y, size.Z) < SMALL then
		part.CanCollide = false
	end
	fly(part, { part }, FLOATS[piece.Kind], piece.Holds)
	Wreck.Torn += 1
end

-- Takes what has come loose of a structure into the air. What still stands stays.
local function release(structure: Town.Structure)
	for index = #structure.Pieces, 1, -1 do
		local piece = structure.Pieces[index]
		local part = piece.Part
		if part.Parent == nil then
			table.remove(structure.Pieces, index)
		elseif not part.Anchored then
			table.remove(structure.Pieces, index)
			worn[part] = nil
			shed(piece)
		end
	end
end

-- The push of a wind on a part of `mass`, for it to float where the wind blows up at `floats`.
local function blow(part: BasePart, mass: number, wind: Vector3, floats: number): Vector3
	local past = wind - part:GetLinearVelocity()
	local speed = math.min(past.Magnitude, 120)
	return if speed < 0.1 then Vector3.zero else past.Unit * (mass * GRAVITY * (speed / floats) ^ 2)
end

-- Presses on a part. What broke off is a body of the physics some steps later, when many things break
-- at once, and refuses a force until then. The next look presses again.
local function press(part: BasePart, force: Vector3): boolean
	return (pcall(part.SetAppliedForce, part, force))
end

-- Lets a whole house go: it leaves the ground in one lump.
local function uproot(structure: Town.Structure)
	structure.Group:Break()
	local house: House = { Group = structure.Group, Body = structure.Pieces[1].Part, Pieces = {}, Mass = 0, Age = 0, Fell = 0 }
	local nearest = math.huge
	local middle = structure.Middle + Vector3.new(0, 7, 0)
	for _, piece in structure.Pieces do
		local part = piece.Part
		if part.Parent ~= nil then
			worn[part] = nil
			part.CollisionGroup = Town.FLYING
			part.CollisionDetection = Enum.CollisionDetection.Discrete
			table.insert(house.Pieces, piece)
			house.Mass += part.Mass
			local far = (part.Position - middle).Magnitude
			if far < nearest then
				house.Body, nearest = part, far
			end
		end
	end
	table.clear(structure.Pieces)
	table.insert(houses, house)
	Wreck.Lifted += 1
end

-- Carries a house for one look. It sheds pieces as it goes, and what falls from high up goes to
-- bits. False once nothing holds together.
local function haul(house: House, since: number, windAt: (at: Vector3) -> Vector3): boolean
	house.Age += since
	-- Its pieces are bodies only from the next tick on.
	if house.Age <= since then
		return true
	end
	local body = house.Body
	if body.Parent == nil then
		return false
	end
	local at, velocity = body.Position, body:GetLinearVelocity()
	-- A hard stop is a landing.
	local struck = house.Fell < -9 and velocity.Y > house.Fell * 0.4 or house.Age > 1.5 and velocity.Magnitude < 2
	house.Fell = velocity.Y
	local loose = if struck then 24 elseif house.Age > 1.2 then 1 else 0
	for _ = 1, loose do
		if #house.Pieces == 0 or Wreck.Flying >= FLYING + 40 then
			break
		end
		local index = random:NextInteger(1, #house.Pieces)
		local piece = house.Pieces[index]
		if piece.Part == body and #house.Pieces > 1 then
			continue
		end
		house.Pieces[index] = house.Pieces[#house.Pieces]
		house.Pieces[#house.Pieces] = nil
		if piece.Part.Parent ~= nil then
			house.Mass -= piece.Part.Mass
			house.Group:BreakPiece(piece.Part)
			shed(piece)
		end
	end
	if #house.Pieces == 0 then
		return false
	end
	local wind = windAt(at)
	-- The first push is straight up, or it would only slide.
	local push = blow(body, house.Mass, wind, HOUSE_FLOATS)
	if house.Age < 1.6 and wind.Magnitude > UPROOT * 0.7 then
		push += Vector3.new(0, house.Mass * GRAVITY * 1.9, 0)
	end
	press(body, push)
	return true
end

-- Looks at one structure and lets go of what the wind there is too strong for. Returns how much it let go.
local function tear(structure: Town.Structure, since: number, room: number, windAt: (at: Vector3) -> Vector3): number
	-- The middle of a storm is calm, so the rim of a structure is asked too.
	local middle, reach = structure.Middle + Vector3.new(0, 8, 0), structure.Reach
	local inside = windAt(middle).Magnitude
	local most = inside
	for _, offset in { Vector3.new(reach, 0, 0), Vector3.new(-reach, 0, 0), Vector3.new(0, 0, reach), Vector3.new(0, 0, -reach) } do
		most = math.max(most, windAt(middle + offset).Magnitude)
	end
	if most * 1.3 < structure.Weakest then
		return 0
	end
	local before = #structure.Pieces
	if inside > UPROOT and before > HOUSE_PIECES and #houses < HOUSES then
		uproot(structure)
		return 0
	end
	if Wreck.Flying >= FLYING then
		return 0
	end
	local gone = 0
	for _, piece in structure.Pieces do
		local part = piece.Part
		local at = part.Position
		-- Gusts run through the town, so no roof goes all at once.
		local gust = 1 + 0.26 * math.noise(at.X * 0.03 - clock * 0.7, clock * 0.9, at.Z * 0.03)
		local speed = windAt(at).Magnitude * gust
		if speed > piece.Holds then
			local bore = (worn[part] or 0) + since * (speed / piece.Holds) ^ 3
			worn[part] = bore
			if bore > 0.5 + random:NextNumber() then
				structure.Group:BreakPiece(part)
				gone += 1
				if gone >= room then
					break
				end
			end
		end
	end
	if gone > 0 then
		release(structure)
	end
	return before - #structure.Pieces
end

-- Looks at one loose thing: pushes it, lays it to rest or takes it up again. False once it is gone.
local function carry(flier: Flier, since: number, windAt: (at: Vector3) -> Vector3): boolean
	local part = flier.Part
	if part.Parent == nil then
		return false
	end
	if flier.Born == step then
		return true
	end
	local at = part.Position
	if at.Y < -3 then
		for _, each in flier.All do
			each:Destroy()
		end
		return false
	end
	local wind = windAt(at)
	local speed = wind.Magnitude
	if flier.Lies then
		if speed > flier.Holds and Wreck.Flying < FLYING then
			flier.Lies, flier.Rest, flier.Left, flier.Born = false, 0, random:NextNumber(4, 9), step
			Wreck.Flying += 1
			for _, each in flier.All do
				each.Anchored = false
				each.CollisionGroup = Town.FLYING
			end
		end
		return true
	end
	-- What rolls on the ground soon catches on something.
	flier.Left -= if at.Y < 7 then since * 3 elseif at.Y > 110 then since * 2 else since
	if speed > 8 and flier.Left > 0 then
		local push = blow(part, part.Mass, wind, flier.Floats)
		-- Wind gets under the edge of what lies flat and lifts it.
		if at.Y < 6 then
			push += Vector3.new(0, push.Magnitude * 0.3, 0)
		end
		flier.Pushed = press(part, push)
	elseif flier.Pushed then
		press(part, Vector3.zero)
		flier.Pushed = false
	end
	local down = not part.CanCollide and at.Y < 1.2 and flier.Left <= 0
	if down or at.Y < 40 and part:GetLinearVelocity().Magnitude < STILL then
		flier.Rest += since
		if down or flier.Rest > SETTLE then
			flier.Lies = true
			Wreck.Flying -= 1
			for _, each in flier.All do
				each.Anchored = true
				each.CollisionGroup = Town.STANDING
			end
		end
	else
		flier.Rest = 0
	end
	return true
end

-- One step of the wind's work. `windAt` tells the wind at a place.
--
-- @param strongest The strongest wind anywhere, so a calm day costs nothing.
function Wreck.Step(delta: number, strongest: number, windAt: (at: Vector3) -> Vector3)
	if town == nil then
		return
	end
	step += 1
	clock += delta
	local since = delta * STRIDE
	if strongest > 16 then
		local left = EACH_STEP
		for index = 1 + step % STRIDE, #town.Structures, STRIDE do
			if left > 0 and #town.Structures[index].Pieces > 0 then
				left -= tear(town.Structures[index], since, left, windAt)
			end
		end
		for index = #town.Loose - step % STRIDE, 1, -STRIDE do
			local thing = town.Loose[index]
			if windAt(thing.Body.Position + Vector3.new(0, 2, 0)).Magnitude > thing.Holds then
				table.remove(town.Loose, index)
				for _, part in thing.All do
					part.Anchored = false
				end
				fly(thing.Body, thing.All, thing.Holds * 0.95, thing.Holds)
			end
		end
	end
	if step % STRIDE == 0 then
		for index = #houses, 1, -1 do
			if not haul(houses[index], since, windAt) then
				table.remove(houses, index)
			end
		end
	end
	for _ = 1, math.ceil(#fliers / STRIDE) do
		cursor = cursor % #fliers + 1
		if not carry(fliers[cursor], since, windAt) then
			if not fliers[cursor].Lies then
				Wreck.Flying -= 1
			end
			fliers[cursor] = fliers[#fliers]
			fliers[#fliers] = nil
			if #fliers == 0 then
				break
			end
		end
	end
end

return Wreck
