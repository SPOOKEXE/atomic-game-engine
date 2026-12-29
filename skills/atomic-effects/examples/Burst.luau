--!strict
-- A looping VisualEffect: a flash, a burst of stones and dust where they die.

local host = Instance.new("Part")
host.Anchored = true
host.Position = Vector3.new(0, 1, -10)
host.Parent = workspace

local effect = Instance.new("VisualEffect")
effect.Parent = host

local flash = Instance.new("PointLight")
flash.Enabled = false
flash.Parent = effect

local stones = Instance.new("ParticleEmitter")
stones.Enabled = false
stones.Mesh = "engine.Cube"
stones.Size = NumberSequence.new(0.2)
stones.Lifetime = NumberRange.new(0.5, 0.8)
stones.Parent = effect

local dust = Instance.new("ParticleEmitter")
dust.Enabled = false
dust.Parent = effect

local light = Instance.new("EffectEvent")
light.Target = flash
light.Duration = 0.06
light.FadeTime = 0.4
light.Parent = effect

local throw = Instance.new("EffectEvent")
throw.Target = stones
throw.Time = 0.02
throw.Count = 18
throw.Parent = effect

local land = Instance.new("EffectEvent")
land.Trigger = Enum.EffectTrigger.ParticleDied
land.Source = stones
land.Target = dust
land.Count = 3
land.Parent = effect

effect.Looped = true
effect:Play()
task.wait(0.3)
print(`playing {effect.Playing}, at {effect.TimePosition} of {effect.TimeLength} s`)
