--!strict
-- Read-only scene records for a dataset. Only instances with a DataFactoryId attribute are listed.
local DataSceneService = game:GetService("DataSceneService")

for index = 1, 3 do
	local part = Instance.new("Part")
	part.Name = `Crate{index}`
	part.Anchored = true
	part.Position = Vector3.new(index * 3, 1, 0)
	part:SetAttribute("DataFactoryId", `skill/crate/{index}`)
	part.Parent = workspace
end
local unnamed = Instance.new("Part")
unnamed.Parent = workspace

local snapshot = DataSceneService:GetSceneSnapshot(16)
for _, entity in snapshot.entities do
	print("entity", entity.id)
end
