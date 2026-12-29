--!strict
-- What this world has been told about, against what a store offers.
-- With no store that publishes anything, the published list is empty.

local ContentService = game:GetService("ContentService")

local part = Instance.new("MeshPart")
part.MeshId = "demoassets/IceThrone/mesh/ice/boulder-b__Ice.amesh"
part.Parent = workspace

task.delay(1, function()
	local known = ContentService:GetMeshes()
	print(`{#known} meshes known here, {#ContentService:GetPublishedMeshes()} published by a store`)
	for _, name in known do
		if string.find(name, "demoassets/", 1, true) then
			print(`  {name}: {ContentService:GetTriangleCount(name)} triangles`)
		end
	end
end)
