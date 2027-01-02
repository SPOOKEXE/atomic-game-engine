--!strict
-- A highlight, a selection box and two handle adornments on one part.

local crate = Instance.new("Part")
crate.Anchored = true
crate.Size = Vector3.new(4, 4, 4)
crate.Position = Vector3.new(0, 2, -12)
crate.Parent = workspace

local glow = Instance.new("Highlight")
glow.Adornee = crate
glow.FillColor = Color3.fromRGB(90, 200, 255)
glow.FillTransparency = 0.7
glow.DepthMode = Enum.HighlightDepthMode.Occluded
glow.Parent = crate

local box = Instance.new("SelectionBox")
box.Adornee = crate
box.LineThickness = 0.08
box.Parent = crate

local reach = Instance.new("SphereHandleAdornment")
reach.Adornee = crate
reach.Radius = 5
reach.Transparency = 0.8
reach.Parent = crate

local arrows = Instance.new("Handles")
arrows.Adornee = crate
arrows.Faces = 63
arrows.Parent = crate

print(`highlight {glow.DepthMode.Name}, box line {box.LineThickness}, radius {reach.Radius}, faces {arrows.Faces}`)
