--!strict
-- What hangs from her and swings: hair, side locks, train and shawl. Each chain is a rope of points in the world, in
-- metres at scale 1, drawn to where the clip has its joints. A point keeps its own speed, so a chain trails behind her.

local Skeleton = require(script.Parent.Skeleton)

local Springs = {}

-- `Pull` is how fast a point goes to its place in the clip, a second, at the chain's root and at its end. `Drag` is the
-- share of its speed it loses a second. `Fall` is the weight that shows. `Reach` keeps the hair out of her back.
type Kind = { Pull: { number }, Drag: number, Fall: number, Reach: number, Floor: number }
export type Chain = { Slots: { number }, Beside: { { number } }, Kind: Kind, At: { Vector3 }, Was: { Vector3 }, Tip: Vector3 }

local STEP = 1 / 60
local LIES = 3 -- the first joint of the train that lies on the floor
local KINDS: { [string]: Kind } = {
	Hair = { Pull = { 13, 5 }, Drag = 3.2, Fall = 0.5, Reach = 0.115, Floor = 0.02 },
	Lock = { Pull = { 15, 7 }, Drag = 2.6, Fall = 0.4, Reach = 0.1, Floor = 0.02 },
	Train = { Pull = { 16, 3.2 }, Drag = 6, Fall = 0.6, Reach = 0, Floor = 0.012 },
	Swag = { Pull = { 9, 5 }, Drag = 2.4, Fall = 0.5, Reach = 0.12, Floor = 0.03 },
	Shawl = { Pull = { 11, 4 }, Drag = 2.2, Fall = 0.5, Reach = 0, Floor = 0.01 },
}

local NAMES = {
	"HairLeft", "HairMiddle", "HairRight", "LockLeft", "LockRight", "TrainMiddle",
	"SwagLeft", "SwagRight", "ShawlLeft", "ShawlRight",
}

-- The train is one cloth: its sides go where its middle goes. Three ropes that swing by themselves tear its broad hem.
local BESIDE: { [string]: { string } } = { TrainMiddle = { "TrainLeft", "TrainRight" } }

local slotOf: { [string]: number } = {}
for index, joint in Skeleton.Joints do
	slotOf[joint.Name] = index
end

-- How far behind her middle the long hair hangs at rest, from its top down: heights and distances, metres at scale 1.
local BEHIND: { Vector2 } = {}
local rests: { CFrame } = {} -- of each joint, in the model's space
do
	for index, joint in Skeleton.Joints do
		rests[index] = if joint.Parent > 0 then rests[joint.Parent] * joint.Rest else joint.Rest
	end
	local hips, neck = rests[slotOf.Hips].Position, rests[slotOf.Neck].Position
	local index = 1
	while slotOf[`HairMiddle{index}`] do
		local place = rests[slotOf[`HairMiddle{index}`]].Position
		local share = math.clamp((place.Y - hips.Y) / (neck.Y - hips.Y), 0, 1)
		table.insert(BEHIND, Vector2.new(place.Y, hips.Z + (neck.Z - hips.Z) * share - place.Z))
		index += 1
	end
end
local BREADTH = 0.2 -- half of her, from side to side

-- Hair never comes through her: a point behind her stays there. `point` is in the model's space, as are hips and neck.
local function StayBehind(point: Vector3, hips: Vector3, neck: Vector3): Vector3
	local share = math.clamp((point.Y - hips.Y) / (neck.Y - hips.Y), 0, 1)
	local middle = hips:Lerp(neck, share)
	local aside = (point.X - middle.X) / BREADTH
	if point.Y > neck.Y or math.abs(aside) >= 1 then
		return point
	end
	local off = BEHIND[#BEHIND].Y
	for index = 1, #BEHIND - 1 do
		local above, below = BEHIND[index], BEHIND[index + 1]
		if point.Y >= below.X then
			off = below.Y + (above.Y - below.Y) * math.clamp((point.Y - below.X) / (above.X - below.X), 0, 1)
			break
		end
	end
	local limit = middle.Z - 0.8 * off * math.sqrt(1 - aside * aside)
	return if point.Z > limit then Vector3.new(point.X, point.Y, limit) else point
end

-- The chains, their points laid where `frames` has the joints. `origin` is the model's frame, metres at scale 1.
function Springs.Hang(frames: { CFrame }, origin: CFrame): { Chain }
	local chains: { Chain } = {}
	for _, name in NAMES do
		local kind = assert(KINDS[string.match(name, "^%u%l+") :: string])
		local slots: { number } = {}
		local at: { Vector3 } = {}
		local slot: number? = slotOf[name .. "1"]
		while slot do
			table.insert(slots, slot)
			table.insert(at, origin:PointToWorldSpace(frames[slot].Position))
			slot = slotOf[name .. tostring(#slots + 1)]
		end
		-- One more point past the last joint, so that joint can turn too.
		local last = Skeleton.Joints[slots[#slots]].Rest.Position
		local tip = last
		table.insert(at, origin:PointToWorldSpace(frames[slots[#slots]]:PointToWorldSpace(tip)))
		local beside: { { number } } = {}
		for _, other in BESIDE[name] or {} do
			local row: { number } = {}
			for index = 1, #slots do
				row[index] = slotOf[other .. tostring(index)]
			end
			table.insert(beside, row)
		end
		table.insert(chains, { Slots = slots, Beside = beside, Kind = kind, At = at, Was = table.clone(at), Tip = tip })
	end
	return chains
end

-- One step of one chain. `spine` is the line of her back, from hips to neck.
local function Move(chain: Chain, frames: { CFrame }, origin: CFrame, low: Vector3, high: Vector3, ground: number, push: Vector3, behind: boolean)
	local kind, at, was = chain.Kind, chain.At, chain.Was
	local count = #at
	local keep = math.exp(-kind.Drag * STEP)
	at[1] = origin:PointToWorldSpace(frames[chain.Slots[1]].Position)
	was[1] = at[1]
	-- The rope is as long as the clip has it now: seated, the skirt's back is folded short, and standing it hangs its full length.
	local lengths: { number } = {}
	local goals: { Vector3 } = {}
	local last = at[1]
	for index = 2, count do
		local goal = if index == count
			then origin:PointToWorldSpace(frames[chain.Slots[count - 1]]:PointToWorldSpace(chain.Tip))
			else origin:PointToWorldSpace(frames[chain.Slots[index]].Position)
		lengths[index - 1] = (goal - last).Magnitude
		last = goal
		goals[index] = goal
		local share = (index - 2) / (count - 2)
		local pull = kind.Pull[1] + (kind.Pull[2] - kind.Pull[1]) * share
		local now = at[index]
		-- The goal already hangs as the clip wants it, so its own weight is only added where the point is off its place.
		local force = (goal - now) * (pull * pull) + push * (0.4 + 0.6 * share)
		local fresh = now + (now - was[index]) * keep + force * (STEP * STEP)
		was[index] = now
		if fresh.Y > now.Y then
			fresh -= Vector3.new(0, (fresh.Y - now.Y) * kind.Fall * 0.2, 0)
		end
		at[index] = fresh
	end
	for _ = 1, 3 do
		for index = 2, count do
			local away = at[index] - at[index - 1]
			local long = math.max(away.Magnitude, 1e-4)
			local slack = lengths[index - 1] / long
			if slack < 1 then
				at[index] = at[index - 1] + away * slack
			end
		end
	end
	local line = high - low
	for index = 2, count do
		local point = at[index]
		if kind.Reach > 0 then
			local along = math.clamp((point - low):Dot(line) / line:Dot(line), 0, 1)
			local out = point - (low + line * along)
			local far = out.Magnitude
			if far < kind.Reach and far > 1e-4 then
				point = point + out * ((kind.Reach - far) / far)
			end
		end
		if behind then
			local hips, neck = frames[slotOf.Hips].Position, frames[slotOf.Neck].Position
			local drawn = origin:PointToObjectSpace(goals[index])
			local share = math.clamp((drawn.Y - hips.Y) / (neck.Y - hips.Y), 0, 1)
			-- Where the clip itself brings the hair round her, as over the seat, it may come forward.
			if drawn.Z < hips.Z + (neck.Z - hips.Z) * share - kind.Reach * 0.5 then
				point = origin:PointToWorldSpace(StayBehind(origin:PointToObjectSpace(point), hips, neck))
			end
		end
		if point.Y < ground + kind.Floor then
			point = Vector3.new(point.X, ground + kind.Floor, point.Z)
			-- The floor holds what lies on it.
			was[index] = was[index]:Lerp(point, 0.25)
		end
		at[index] = point
	end
end

-- The turn about the vertical that takes -Z to a direction, radians.
local function Heading(way: Vector3): number
	return math.atan2(-way.X, -way.Z)
end

-- Steps the chains through `seconds` and writes their joints into `frames`. `push` is a wind, metres a second squared.
function Springs.Step(chains: { Chain }, frames: { CFrame }, origin: CFrame, seconds: number, push: Vector3)
	local low = origin:PointToWorldSpace(frames[slotOf.Hips].Position)
	local high = origin:PointToWorldSpace(frames[slotOf.Neck].Position)
	local steps = math.clamp(math.round(seconds / STEP), 1, 4)
	for _, chain in chains do
		local behind = chain.Kind == KINDS.Hair
		for _ = 1, steps do
			Move(chain, frames, origin, low, high, origin.Position.Y, push, behind)
		end
	end
	local home = origin:Inverse()
	for _, chain in chains do
		local slots, at = chain.Slots, chain.At
		local count = #slots
		local places: { CFrame } = {}
		for index, slot in slots do
			local clip = frames[slot]
			local from, to = home:PointToWorldSpace(at[index]), home:PointToWorldSpace(at[index + 1])
			if index >= LIES and #chain.Beside > 0 then
				-- Cloth on the floor lies level at the height it was made at, for a breath tilts the joint above and two metres on
				-- the hem would be under the ice. It heads as the clip lays it, turned as far as the rope has swung from the clip:
				-- the clip rounds the bend behind her heels, and the bare line from point to point would twist the hem there.
				local laid = if index < count then frames[slots[index + 1]].Position else clip:PointToWorldSpace(chain.Tip)
				local swung = Heading(to - from) - Heading(laid - clip.Position)
				local start = Vector3.new(from.X, rests[slot].Position.Y, from.Z)
				places[index] = CFrame.new(start) * CFrame.Angles(0, Heading(clip.LookVector) + swung, 0)
				continue
			end
			local aim = if index < count then frames[slots[index + 1]].Position - clip.Position else clip:VectorToWorldSpace(chain.Tip)
			local turn = CFrame.fromRotationBetweenVectors(aim.Unit, (to - from).Unit)
			places[index] = CFrame.new(from) * turn * clip.Rotation
		end
		for index, slot in slots do
			local moved = places[index] * frames[slot]:Inverse()
			for _, row in chain.Beside do
				local side = row[index]
				if index >= LIES then
					-- As far to the side as the clip draws it, but level: only the height of its rest counts.
					local off = frames[slot]:PointToObjectSpace(frames[side].Position)
					frames[side] = places[index] * CFrame.new(off.X, rests[side].Position.Y - rests[slot].Position.Y, off.Z)
				else
					frames[side] = moved * frames[side]
				end
			end
			frames[slot] = places[index]
		end
	end
end

return Springs
