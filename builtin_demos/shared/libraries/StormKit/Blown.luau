--!strict
-- What the wind does to people. A gale pushes them along, a storm knocks them over, and a tornado
-- takes them up. They get up by themselves once they lie still.
local Players = game:GetService("Players")

local Blown = {}

-- Metres a second that begin to push, and that knock somebody over.
local PUSHES, FELLS = 14, 40
-- The share of the wind, past PUSHES, that one is carried along with on foot.
local DRIFT = 0.3
-- A wind that blows up this fast carries a person.
local FLOATS = 36
local GRAVITY = 9.81
-- Above this height the wind lifts nobody further, so whoever goes up comes down in sight of the town.
local CEILING = 85
-- The wind carries somebody this many seconds above FLIES metres, then loses its hold over LETS_GO
-- seconds until they stand again. Without an end a wide tornado would keep them for good.
local CARRIES, FLIES, LETS_GO = 9, 8, 2
-- What is left of a push on somebody on foot after a second is a tenth, so this keeps one up.
local KEEP = 2.3

-- `Up` is the time on foot and `Flown` the time in the air since then, in seconds.
type Person = { Ragdoll: RagdollController, Up: number, Flown: number }
local people: { [Model]: Person } = {}
-- Off for whoever wants to watch in peace.
Blown.Enabled = true

-- A character that is there when its player joins is told of twice, so it is taken on once.
local function join(character: Model)
	if people[character] ~= nil then
		return
	end
	local ragdoll = Instance.new("RagdollController")
	ragdoll.Name = "Ragdoll"
	ragdoll.MinimumTime = 2.2
	ragdoll.Parent = character
	people[character] = { Ragdoll = ragdoll, Up = 0, Flown = 0 }
end

function Blown.Begin()
	local function add(joined: Instance)
		local player = joined :: Player
		player.CharacterAdded:Connect(function(character)
			join(character :: Model)
		end)
		if player.Character ~= nil then
			join(player.Character :: Model)
		end
	end
	Players.PlayerAdded:Connect(add)
	for _, player in Players:GetPlayers() do
		add(player)
	end
end

-- One step. `windAt` tells the wind at a place.
function Blown.Step(delta: number, windAt: (at: Vector3) -> Vector3)
	for character, person in people do
		local root = character:FindFirstChild("HumanoidRootPart") :: BasePart?
		if character.Parent == nil or root == nil then
			people[character] = nil
			continue
		end
		if not Blown.Enabled then
			continue
		end
		local wind = windAt(root.Position + Vector3.new(0, 1.5, 0))
		local speed = wind.Magnitude
		if person.Ragdoll.Limp then
			if root.Position.Y > CEILING then
				wind = Vector3.new(wind.X, math.min(wind.Y, 0), wind.Z)
			end
			if root.Position.Y > FLIES then
				person.Flown += delta
			end
			wind *= 1 - math.clamp((person.Flown - CARRIES) / LETS_GO, 0, 1)
			-- Each limb feels the wind where it is, so a body tumbles.
			for _, limb in character:GetDescendants() do
				if limb:IsA("BasePart") and not limb.Anchored and limb ~= root then
					local past = wind - limb:GetLinearVelocity()
					local push = past * (limb.Mass * GRAVITY * past.Magnitude / FLOATS ^ 2 * delta)
					pcall(limb.ApplyImpulse, limb, push)
				end
			end
		else
			person.Up += delta
			person.Flown = 0
			if speed > FELLS and person.Up > 0.8 then
				person.Up = 0
				person.Ragdoll.Active = true
			elseif speed > PUSHES then
				local along = Vector3.new(wind.X, 0, wind.Z).Unit * (speed - PUSHES) * DRIFT
				root:ApplyImpulse(along * (root.Mass * KEEP * delta))
			end
		end
	end
end

-- Where the first person is, or nil when nobody plays.
function Blown.Someone(): Vector3?
	for character in people do
		local root = character:FindFirstChild("HumanoidRootPart") :: BasePart?
		if root ~= nil then
			return root.Position
		end
	end
	return nil
end

return Blown
