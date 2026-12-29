--!strict
-- A clip baked in code, with a marker, played over the character's own walking graph.

local CharacterService = game:GetService("CharacterService")
local RunService = game:GetService("RunService")

local model = CharacterService:CreateCharacter({ Name = "Waver" })
local humanoid = model:FindFirstChildWhichIsA("Humanoid") :: Humanoid
local animator = humanoid:FindFirstChildWhichIsA("Animator") :: Animator

-- R6 palette slots count from 0: Root, Torso, Head, LeftShoulder, RightShoulder, LeftHip, RightHip.
local RIGHT_SHOULDER = 4

local clip = Instance.new("AnimationBuffer")
clip.Name = "Wave"
local frames = buffer.create(clip.KeyframeBytes * 3)
local function key(index: number, time: number, angle: number)
	local at = index * clip.KeyframeBytes
	buffer.writeu16(frames, at, RIGHT_SHOULDER)
	buffer.writeu16(frames, at + 2, 0) -- reserved
	buffer.writef32(frames, at + 4, time)
	for offset = 8, 24, 4 do
		buffer.writef32(frames, at + offset, 0) -- position, then quaternion x and y
	end
	buffer.writef32(frames, at + 28, math.sin(angle / 2)) -- quaternion z
	buffer.writef32(frames, at + 32, math.cos(angle / 2)) -- quaternion w
end
key(0, 0, 0)
key(1, 0.25, 2.5)
key(2, 0.5, 0)
assert(clip:BakeAnimation(0.5, frames), "the clip was refused")
assert(clip:SetMarkers({ { Name = "Top", Time = 0.25 } }))
clip.Parent = model

local animation = Instance.new("Animation")
animation.AnimationBuffer = clip
animation.RigId = "R6"
animation.Parent = model

local track = animator:LoadAnimation(animation) :: AnimationTrack
track.Priority = Enum.AnimationPriority.Action
track.Looped = true
track:SetMask({ "Torso" }, true) -- the torso and everything under it
local tops = 0
track:GetMarkerReachedSignal("Top"):Connect(function()
	tops += 1
	print(`top of the wave {tops}, weight {track.WeightCurrent}`)
end)
track:Play(0.1)

local ticks = 0
RunService.Heartbeat:Connect(function()
	ticks += 1
	if ticks == 80 then
		print(`length {track.Length} s, mask {table.concat(track:GetMask(), ",")}, playing {track.IsPlaying}`)
		track:Stop(0.2)
	end
end)
