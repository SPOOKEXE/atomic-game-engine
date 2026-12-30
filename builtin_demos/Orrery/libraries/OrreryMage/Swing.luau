--!strict
--!native
-- What hangs from her and swings: the skirts of her coat, the scarf's ends and her hair. Every chain is a rope of points
-- in the world that is drawn to where her pose has it, falls, is blown about, and stays out of her legs and back.

local Skeleton = require(script.Parent.Skeleton)

local Swing = {}

-- `Pull`: how fast a point goes back to its place in the pose, at the root and at the end. `Drag`: the share of its speed
-- it loses in a second. `Fall`: the weight that shows. `Wind`: how much of the wind it takes.
type Kind = { Pull: { number }, Drag: number, Fall: number, Wind: number, Legs: boolean }
type Chain = { Slots: { number }, Kind: Kind, Tip: Vector3, At: { Vector3 }, Was: { Vector3 }, Long: { number } }
export type Capsule = { From: Vector3, To: Vector3, Wide: number }

local COAT: Kind = { Pull = { 15, 6 }, Drag = 3.4, Fall = 0.5, Wind = 0.8, Legs = true }
local SCARF: Kind = { Pull = { 7, 1.6 }, Drag = 1.6, Fall = 1.4, Wind = 1.5, Legs = false }
local HAIR: Kind = { Pull = { 13, 3.6 }, Drag = 2.6, Fall = 0.8, Wind = 1, Legs = false }
local KINDS: { [string]: Kind } = {
	CoatFrontLeft = COAT, CoatSideLeft = COAT, CoatBackLeft = COAT, CoatBack = COAT, CoatBackRight = COAT, CoatSideRight = COAT, CoatFrontRight = COAT,
	ScarfLeft = SCARF, ScarfRight = SCARF, HairLeft = HAIR, HairMiddle = HAIR, HairRight = HAIR,
}
local STEP = 1 / 60

local slotOf: { [string]: number } = {}
for index, joint in Skeleton.Joints do
	slotOf[joint.Name] = index
end

export type Chains = { Chain }

-- The chains, laid where `frames` has her joints. `origin` is her frame in the world.
function Swing.Hang(frames: { CFrame }, origin: CFrame): Chains
	local chains: Chains = {}
	for name, kind in KINDS do
		local slots: { number } = {}
		while slotOf[name .. tostring(#slots + 1)] do
			table.insert(slots, slotOf[name .. tostring(#slots + 1)])
		end
		local at: { Vector3 } = {}
		for index, slot in slots do
			at[index] = origin:PointToWorldSpace(frames[slot].Position)
		end
		-- One point past the last joint, so that joint can turn too.
		local tip = Skeleton.Joints[slots[#slots]].Rest.Position
		table.insert(at, origin:PointToWorldSpace(frames[slots[#slots]]:PointToWorldSpace(tip)))
		local long: { number } = {}
		for index = 1, #slots do
			long[index] = (at[index + 1] - at[index]).Magnitude
		end
		table.insert(chains, { Slots = slots, Kind = kind, Tip = tip, At = at, Was = table.clone(at), Long = long })
	end
	return chains
end

local function Outside(point: Vector3, body: Capsule): Vector3
	local along = body.To - body.From
	local share = math.clamp((point - body.From):Dot(along) / along:Dot(along), 0, 1)
	local off = point - (body.From + along * share)
	local far = off.Magnitude
	return if far < body.Wide and far > 1e-4 then point + off * (body.Wide / far - 1) else point
end

-- Moves every chain on by `seconds` and writes the joints into `frames`. `bodies` are in the world: her legs first, then
-- what hair must not enter.
function Swing.Step(chains: Chains, frames: { CFrame }, origin: CFrame, seconds: number, wind: Vector3, legs: { Capsule }, back: { Capsule })
	local steps = if seconds > 0 then math.clamp(math.round(seconds / STEP), 1, 4) else 0
	local home = origin:Inverse()
	for _, chain in chains do
		local kind, at, was, slots = chain.Kind, chain.At, chain.Was, chain.Slots
		local count = #at
		local goals: { Vector3 } = {}
		for index, slot in slots do
			goals[index] = origin:PointToWorldSpace(frames[slot].Position)
		end
		goals[count] = origin:PointToWorldSpace(frames[slots[#slots]]:PointToWorldSpace(chain.Tip))
		local keep = math.exp(-kind.Drag * STEP)
		local push = (Vector3.new(0, -9.8 * kind.Fall, 0) + wind * kind.Wind) * STEP * STEP
		local bodies = if kind.Legs then legs else back
		for _ = 1, steps do
			at[1] = goals[1]
			was[1] = goals[1]
			for index = 2, count do
				local share = (index - 2) / math.max(count - 2, 1)
				local pull = 1 - math.exp(-(kind.Pull[1] + (kind.Pull[2] - kind.Pull[1]) * share) * STEP)
				local now = at[index]
				local moved = now + (now - was[index]) * keep + push
				was[index] = now
				moved += (goals[index] - moved) * pull * 0.5
				-- A rope keeps its length.
				local above = at[index - 1]
				local off = moved - above
				moved = above + off * (chain.Long[index - 1] / math.max(off.Magnitude, 1e-4))
				for _, body in bodies do
					moved = Outside(moved, body)
				end
				at[index] = moved
			end
		end
		local placed: { CFrame } = {}
		for index, slot in slots do
			local posed = frames[slot]
			local from, to = home:PointToWorldSpace(at[index]), home:PointToWorldSpace(at[index + 1])
			local aim = if index < #slots then frames[slots[index + 1]].Position - posed.Position else posed:VectorToWorldSpace(chain.Tip)
			placed[index] = CFrame.new(from) * CFrame.fromRotationBetweenVectors(aim.Unit, (to - from).Unit) * posed.Rotation
		end
		for index, slot in slots do
			frames[slot] = placed[index]
		end
	end
end

return Swing
