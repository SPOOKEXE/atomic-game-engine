--!strict
-- The valley's forest from afar. The plant kit's spruce is made of single needles for close by, and those are
-- thinner than a pixel from the rim, so a hillside of them goes bare. This one is the engine's own spruce, whose
-- far levels keep their crown closed.

local VegetationService = game:GetService("VegetationService")

local Plants = require(script.Parent.Parent.TuftNature.Plants)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Woods = {}

local KIND, RECIPE = "ValleySpruce", "TuftValleySpruce"
Woods.Kind = KIND
Woods.TALL = 18

local recipe = false
-- The finest of the engine's levels is left out: the glider never comes near enough to a tree to need it, and
-- each mesh is grown anew.
local grown: { [number]: string } = {}
local function make(seed: number, level: number): string
	local known = grown[seed * 10 + level]
	if known then
		return known
	end
	if not recipe then
		recipe = true
		local wish: any = VegetationService:GetRecipe("Spruce")
		wish.Name = nil
		VegetationService:SetRecipe(RECIPE, wish)
	end
	local mesh = VegetationService:CreatePlantMesh(RECIPE, { Seed = seed, Age = 1, Season = 0.4, Level = level + 1 })
	mesh.Name = `{RECIPE}{seed}L{level}`
	mesh.Parent = game:GetService("ReplicatedStorage")
	grown[seed * 10 + level] = mesh.ContentId
	return mesh.ContentId
end

local kinds = Plants.Kinds :: any
kinds[KIND] = {
	Name = KIND, Variants = 2, Levels = 3, Far = { 45, 90 }, Cull = 3000, Impostor = 120, Low = 0.75, High = 1.3, Shadow = true, CrownShade = 0.6,
	Make = make,
	Dark = Vector3.new(0.75, 0.8, 0.85), Light = Vector3.new(1.1, 1.1, 1),
}

-- The same tree, the same meshes, without a shadow of its own.
local bright = table.clone(kinds[KIND])
bright.Name, bright.Shadow = "ValleySpruceBright", false
kinds.ValleySpruceBright = bright

-- The kit's fine spruce for trees that rush past the glider. One shape, turned each time: each is dear to make.
local near = table.clone(kinds.Spruce)
-- Its shade would lie on the lake as a black stripe.
near.Name, near.Variants, near.Shadow = "ValleyNear", 1, false
kinds.ValleyNear = near
Woods.Near = "ValleyNear"

-- Trees at `places`, about `size` metres high. `shadeless` ones throw no shadow.
function Woods.Forest(seed: number, places: { Vector3 }, frame: CFrame, parent: Instance, size: number, shadeless: boolean?)
	if #places == 0 then
		return
	end
	local bed = Plants.Bed(parent, frame, "Forest")
	for index, place in places do
		Plants.Put(bed, if shadeless then "ValleySpruceBright" else KIND, seed * 131 + index, CFrame.new(place) * CFrame.Angles(0, Shapes.Chance(seed, index, 95) * 2 * math.pi, 0), size / Woods.TALL)
	end
	Plants.Flush(bed)
end

return Woods
