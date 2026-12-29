--!strict
-- Lamps, haze, a fog volume and the post effects of a world.

local Lighting = game:GetService("Lighting")
Lighting.ClockTime = 19
Lighting.Brightness = 0.5

local post = Instance.new("Part")
post.Name = "Post"
post.Anchored = true
post.Position = Vector3.new(0, 4, -12)
post.Parent = workspace

local lamp = Instance.new("SpotLight")
lamp.Face = Enum.NormalId.Bottom
lamp.Angle = 60
lamp.Range = 20
lamp.Brightness = 3
lamp.Shadows = true
lamp.Parent = post

local haze = Instance.new("FogEffect")
haze.Color = Color3.fromRGB(120, 110, 130)
haze.HazeDistance = 800
haze.Parent = Lighting

local mist = Instance.new("FogVolume")
mist.Shape = Enum.VolumeShape.Ellipsoid
mist.Bounds = Vector3.new(16, 4, 16)
mist.Density = 0.2
mist.Scattering = 0.6
mist.CFrame = CFrame.new(0, 2, -12)
mist.Parent = workspace

local bloom = Instance.new("BloomEffect")
bloom.Intensity = 0.6
bloom.Threshold = 1
bloom.Parent = Lighting

local focus = Instance.new("DepthOfFieldEffect")
focus.FocusDistance = 12
focus.FocusRange = 6
focus.Parent = Lighting

print(`lamp {lamp.Range} m, haze {haze.HazeDistance} m, mist {mist.Shape.Name} {mist.Bounds}`)
print(`bloom {bloom.Intensity}, focus at {focus.FocusDistance} m`)
