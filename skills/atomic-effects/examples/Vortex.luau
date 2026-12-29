--!strict
-- An emitter swirled by a vector field, beside a beam and a trail on a moving part.

local RunService = game:GetService("RunService")

local swirl = Instance.new("VectorField3D")
swirl.Bounds = Vector3.new(8, 8, 8) -- half size in metres
swirl.Tangential = 6
swirl.Falloff = 0.3
swirl.Parent = workspace

local smoke = Instance.new("ParticleEmitter")
smoke.Rate = 40
smoke.Lifetime = NumberRange.new(2, 3)
smoke.Speed = NumberRange.new(1, 2)
smoke.LightInfluence = 1
smoke.DepthFade = 1
smoke.Parent = swirl -- emitters take the nearest vector field above them

local mover = Instance.new("Part")
mover.Anchored = true
mover.Position = Vector3.new(4, 3, 0)
mover.Parent = workspace

local top = Instance.new("Attachment")
top.Position = Vector3.new(0, 0.5, 0)
top.Parent = mover
local bottom = Instance.new("Attachment")
bottom.Position = Vector3.new(0, -0.5, 0)
bottom.Parent = mover

local trail = Instance.new("Trail")
trail.Attachment0 = top
trail.Attachment1 = bottom
trail.Lifetime = 0.5
trail.Additive = true
trail.Parent = mover

local beam = Instance.new("Beam")
beam.Attachment0 = top
beam.Attachment1 = bottom
beam.Width0 = 0.3
beam.Width1 = 0.3
beam.CurveSize0 = 1
beam.FaceCamera = true
beam.Parent = mover

local turned = 0
RunService.Heartbeat:Connect(function(delta: number)
	turned += delta * 3
	mover.Position = Vector3.new(4 * math.cos(turned), 3, 4 * math.sin(turned))
end)
task.wait(1)
print(`swirl {swirl.Tangential}, mover turned {turned} rad, trail holds {trail.Lifetime} s`)
