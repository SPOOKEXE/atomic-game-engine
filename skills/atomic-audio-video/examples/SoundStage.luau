--!strict
-- A bell that rings from where it stands, in a group a settings menu could turn down.

local SoundService = game:GetService("SoundService")

local bell = Instance.new("Part")
bell.Name = "Bell"
bell.Anchored = true
bell.Position = Vector3.new(0, 4, -20)
bell.Parent = workspace

local effects = Instance.new("SoundGroup")
effects.Name = "Effects"
effects.Volume = 0.8
effects.Parent = SoundService

local ring = Instance.new("Sound")
ring.SoundId = "demoassets/Fireworks/audio/burst.wav"
ring.SoundGroup = effects
ring.Looped = true
ring.RollOffMinDistance = 5
ring.RollOffMaxDistance = 80
ring.Parent = bell -- the parent decides where it is heard from

ring.Loaded:Connect(function()
	print(`bell loaded, {ring.TimeLength} s`)
end)
ring.DidLoop:Connect(function(_, loops: number)
	print(`bell rang {loops} times`)
end)
ring:Play()

-- Hear the world from a part, not from the camera.
local ear = Instance.new("Part")
ear.Name = "Ear"
ear.Anchored = true
ear.Transparency = 1
ear.Parent = workspace
SoundService:SetListener(Enum.ListenerType.ObjectPosition, ear)
