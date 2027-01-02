--!strict
-- A looping video on the back face of a part.

local wall = Instance.new("Part")
wall.Name = "VideoWall"
wall.Anchored = true
wall.Size = Vector3.new(8, 4.5, 0.25)
wall.Position = Vector3.new(0, 3, 0)
wall.Parent = workspace

local surface = Instance.new("SurfaceGui")
surface.Adornee = wall
surface.Face = Enum.NormalId.Back
surface.Parent = wall

local video = Instance.new("VideoFrame")
video.Size = UDim2.new(1, 0, 1, 0)
video.Video = "demoassets/Assets/video/test-card.mpg"
video.Looped = true
video.Volume = 0.2
video.Parent = surface
video:Play()
