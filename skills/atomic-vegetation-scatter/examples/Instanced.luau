--!strict
-- A field of instanced plants written straight into a buffer.

local field = Instance.new("FoliageField")

local tuft = Instance.new("FoliageSpecies")
tuft.Name = "Tuft"
tuft.MeshId = "engine.Cube"
tuft.CullDistance = 80
tuft.BendStrength = 1
tuft.Parent = field
field.Parent = workspace

local SIDE = 20
local plants = buffer.create(32 * SIDE * SIDE)
for index = 0, SIDE * SIDE - 1 do
	local at = index * 32
	buffer.writef32(plants, at, index % SIDE - SIDE / 2) -- metres in the field's frame
	buffer.writef32(plants, at + 4, 0)
	buffer.writef32(plants, at + 8, index // SIDE - SIDE / 2)
	buffer.writef32(plants, at + 12, 0.3) -- scale
	buffer.writei16(plants, at + 22, 32767) -- w of the rotation
	buffer.writeu32(plants, at + 24, 0xFF40C040) -- red is the lowest byte
	buffer.writeu16(plants, at + 28, 65535)
end

local added = field:AddPlants("Tuft", plants)
print(`added {added}, {field:GetPlantCount()} plants`)
local erased = field:ErasePlants(Vector3.zero, 3, "Tuft")
print(`erased {erased}, {field:GetPlantCount()} left`)
