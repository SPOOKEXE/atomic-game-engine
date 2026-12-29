--!strict
-- A part flown along a spline, a tween with its own easing, and a seeded
-- random stream.

local RunService = game:GetService("RunService")
local TweenService = game:GetService("TweenService")

local path = Spline.new({
	Vector3.new(0, 4, -10),
	Vector3.new(8, 6, -18),
	Vector3.new(0, 8, -26),
	Vector3.new(-8, 6, -18),
}, Enum.SplineKind.CatmullRom, true)
print(`loop is {path.Length} long, {path.SegmentCount} segments`)

local rider = Instance.new("Part")
rider.Anchored = true
rider.Parent = workspace

local travelled = 0
RunService.Heartbeat:Connect(function(delta: number)
	-- By distance, not by t, so the speed is the same on every segment.
	travelled = (travelled + 30 * delta) % path.Length
	rider.CFrame = path:FrameAt(path:ParameterAtDistance(travelled))
end)

local lamp = Instance.new("Part")
lamp.Anchored = true
lamp.Position = Vector3.new(0, 1, -8)
lamp.Parent = workspace

local info = TweenInfo.new(0.5, Enum.EasingStyle.Back, Enum.EasingDirection.Out)
print(`Quad Out at half: {TweenService:GetValue(0.5, Enum.EasingStyle.Quad, Enum.EasingDirection.Out)}`)
print(`Back at 0.25 s: {info:Evaluate(0.25)}`)
local tween: Tween = TweenService:Create(lamp, info, { Position = Vector3.new(0, 6, -8), Transparency = 0.5 })
tween.Completed:Connect(function()
	print(`tween done, lamp at {lamp.Position}, rider at {rider.Position}`)
end)
tween:Play()

local a, b = Random.new(7), Random.new(7)
print(`same seed, same draw: {a:NextInteger(1, 100) == b:NextInteger(1, 100)}`)
print(`direction {a:NextUnitVector3()}, 4 floats take {buffer.len(a:NextNumbers(4))} bytes`)
