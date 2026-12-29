--!strict
-- The value types: where things are, how they are turned, colours, ranges and
-- curves over 0 to 1.

local frame = CFrame.lookAt(Vector3.new(0, 5, 0), Vector3.new(0, 5, -10))
local ahead = frame:PointToWorldSpace(Vector3.new(0, 0, -3))
print(`3 ahead of the frame is {ahead}, look {frame.LookVector}`)
local half = frame:Lerp(frame * CFrame.Angles(0, math.rad(90), 0), 0.5)
local _, yaw = half:ToEulerAnglesYXZ()
print(`halfway turn {math.deg(yaw)} degrees`)

-- A Vector3 is Luau's native vector, so type() and typeof() differ.
local v = Vector3.new(3, 4, 0)
print(type(v), typeof(v), v.Magnitude, v.Unit:Dot(Vector3.xAxis))

-- A Ray keeps a unit direction, whatever length it was given.
local ray = Ray.new(Vector3.zero, Vector3.new(0, 0, 10))
print(`ray direction {ray.Direction}, 2 along is {ray:PointAt(2)}`)

local paint = Color3.fromHex("#3366cc")
print(`{paint:ToHex()} to white: {paint:Lerp(Color3.new(1, 1, 1), 0.5):ToHex()}`)

local fade = NumberSequence.new({
	NumberSequenceKeypoint.new(0, 0),
	NumberSequenceKeypoint.new(0.25, 1),
	NumberSequenceKeypoint.new(1, 0),
})
print(`fade at 0.625 is {fade:Evaluate(0.625)}`)
local sweep = ColorSequence.new({
	ColorSequenceKeypoint.new(0, paint),
	ColorSequenceKeypoint.new(1, Color3.new(1, 1, 1)),
})
print(`{#sweep.Keypoints} colour stops, lifetime {NumberRange.new(1, 3).Max}`)

local size = UDim2.new(UDim.new(0.5, 10), UDim.new(0, 40))
local box = Rect.new(Vector2.new(2, 2), Vector2.new(12, 6))
local region = Region3.new(Vector3.new(-2, 0, -2), Vector3.new(2, 4, 2))
print(`{size.X.Scale}+{size.X.Offset}, rect {box.Width}x{box.Height}, region {region.Size}`)
