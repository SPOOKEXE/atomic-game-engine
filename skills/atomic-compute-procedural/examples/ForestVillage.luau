--!strict
-- Deterministic regional generation into a mesh: configure, generate, publish, override.
local ProceduralService = game:GetService("ProceduralService")

local scope: ProceduralRegion = { X = 0, Z = 0, Cells = 16 }
ProceduralService:ConfigureForestVillage({
	Name = "skill-village",
	Seed = "42",
	Regions = { scope },
	Sources = {
		{ Kind = "Village", Name = "oakstead", X = 8, Z = 8 },
		{ Kind = "Entrance", Name = "west-gate", X = 12, Z = 8, TargetVillage = "oakstead" },
	},
})

local mesh = Instance.new("EditableMesh")
mesh.Parent = workspace
local part = Instance.new("MeshPart")
part.Anchored = true
part.CanCollide = false
part.CanQuery = false
part.MeshId = mesh.ContentId
part.Parent = workspace

local ticket = ProceduralService:Generate(scope, mesh, part)
local progress = ProceduralService:Progress(ticket)
while progress.Status == "Pending" do
	task.wait()
	progress = ProceduralService:Progress(ticket)
end
print(progress.Status, "placements", progress.Placements, "roads", progress.Roads, progress.Diagnostic)
print("published", ProceduralService:Publish({ ticket }))
ProceduralService:Release(ticket)
print("artifact digest", progress.ArtifactDigest)

-- A canceled ticket leaves the published mesh as it was.
local second = ProceduralService:Generate(scope, mesh, part)
ProceduralService:Cancel(second)
print("second", ProceduralService:Progress(second).Status)
ProceduralService:Release(second)
