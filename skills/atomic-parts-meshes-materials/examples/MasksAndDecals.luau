--!strict
-- Paint "Moss" on a slab, scatter points on the paint, then stamp a projected decal on a hit.
-- Painting runs on the server side of the game.

local MaskService = game:GetService("MaskService")

local slab = Instance.new("Part")
slab.Anchored = true
slab.Size = Vector3.new(24, 1, 24)
slab.Parent = workspace

MaskService:Paint(slab, Vector3.new(0, 0.5, 0), 8, 1, "Moss", { Hardness = 0.8 })
local points = MaskService:Scatter("Moss", { Spacing = 2, Seed = 7 })
print(`painted {MaskService:GetArea(slab, "Moss")} square metres, {#points} points`)
print(`weight at the middle {MaskService:Sample(slab, "Moss", Vector3.new(0, 0.5, 0))}`)

local mark = Instance.new("ProjectedDecal")
mark.Size = Vector3.new(2, 2, 1)
mark.Color = Color3.fromRGB(20, 20, 20)
mark.MaxStamps = 16
mark.Enabled = false -- kept only to stamp from
mark.Parent = workspace

task.delay(0.2, function()
	local hit = workspace:Raycast(Vector3.new(3, 10, 3), Vector3.new(0, -20, 0))
	assert(hit, "the ray missed")
	local placed = mark:Stamp(CFrame.lookAt(hit.Position, hit.Position + hit.Normal), hit.Instance)
	print(`stamped {placed} on {hit.Instance.Name}`)
end)
