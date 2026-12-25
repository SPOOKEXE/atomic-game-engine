--!strict
-- A plain figure of Tuft's size with the same functions as `TuftCritter`, for work on a set or a camera
-- before the real one is there. A few balls: it hops, leans and shows which way it looks.

local Types = require(script.Parent.Types)

local StandIn = {}

local WHITE, BLACK = Color3.fromRGB(236, 234, 228), Color3.fromRGB(22, 20, 22)

function StandIn.new(parent: Instance): Types.Critter
	local model = Instance.new("Model")
	model.Name = "TuftStandIn"
	local parts: { { Part: BasePart, Rest: CFrame } } = {}
	local function ball(name: string, size: Vector3, at: CFrame, color: Color3)
		local part = Instance.new("Part")
		part.Name = name
		part.Shape = Enum.PartType.Ball
		part.Size = size
		part.Color = color
		part.Anchored = true
		part.CanCollide = false
		part.Parent = model
		table.insert(parts, { Part = part, Rest = at })
	end
	ball("Body", Vector3.new(0.46, 0.5, 0.42), CFrame.new(0, 0.34, 0), WHITE)
	ball("Head", Vector3.new(0.42, 0.38, 0.38), CFrame.new(0, 0.64, 0), WHITE)
	for _, side in { -1, 1 } do
		ball("Horn", Vector3.new(0.05, 0.2, 0.05), CFrame.new(0.13 * side, 0.86, 0) * CFrame.Angles(0, 0, -0.25 * side), BLACK)
		ball("Eye", Vector3.new(0.07, 0.09, 0.05), CFrame.new(0.09 * side, 0.67, -0.175), BLACK)
		ball("Hand", Vector3.new(0.1, 0.1, 0.1), CFrame.new(0.25 * side, 0.36, -0.05), BLACK)
		ball("Foot", Vector3.new(0.13, 0.1, 0.18), CFrame.new(0.1 * side, 0.05, -0.02), BLACK)
	end
	ball("Nose", Vector3.new(0.05, 0.04, 0.04), CFrame.new(0, 0.6, -0.195), BLACK)
	ball("Tail", Vector3.new(0.12, 0.12, 0.14), CFrame.new(0, 0.2, 0.24), BLACK)
	model.Parent = parent

	local function pose(clip: string, seconds: number, feet: CFrame)
		local running = clip == "Run" or clip == "Sprint" or clip == "ArmsOut" or clip == "Wade"
		local hop = if running then math.abs(math.sin(seconds * 11)) * 0.06 else math.sin(seconds * 2) * 0.01
		local flat = clip == "Swim" or clip == "Dive"
		local lean = if flat then -1.2 elseif running then -0.18 else 0
		local place = feet * CFrame.new(0, hop, 0) * CFrame.Angles(lean, 0, 0)
		for _, one in parts do
			one.Part.CFrame = place * one.Rest
		end
	end
	pose("Idle", 0, CFrame.identity)

	return {
		Model = model,
		Pose = pose,
		Face = function(_expression: string, _amount: number) end,
		Look = function(_at: Vector3?) end,
		Wear = function(_item: string, _on: boolean) end,
	}
end

return StandIn
