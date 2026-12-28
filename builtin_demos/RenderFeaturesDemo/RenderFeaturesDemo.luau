--!strict

-- Pair this scene with examples/RenderFeaturesDemo/RenderFeatures.pipeline. The scene
-- authors all three feature-policy layers, both LOD sources, and the names of
-- the lazy shader nodes in that graph.
--
-- The place: a stone render courtyard on a sunny early afternoon. The LOD
-- block stands on a plinth in the middle, the inherited sphere beside it, an
-- arch with a mirror in it stands behind them, low walls ring the floor, and
-- four lanterns glow at the corners.
--
-- Features in one frame from the demo camera:
-- - feature policy at all three layers. Lighting refuses Reflections and
--   ComputeEffects; the camera asks for Reflections, so the mirror shows the
--   courtyard; the LOD block asks for ComputeEffects, so its node darkens the
--   corners of the picture; and the sphere refuses Emission, so it does not
--   glow though it is set up as the lanterns are
-- - custom and automatic mesh LOD sources with a fallback level
-- - the lazy `demo-compute` and `demo-post` effect nodes on the LOD block
-- - shadows from the walls, lanterns and props; emission on the lanterns
-- - SkyboxCompute, AtmosphereProcedural and CloudCompute drifting on Heartbeat
--
-- Run it with its pipeline:
--
--     client --script RenderFeaturesDemo.luau --render-pipeline RenderFeatures.pipeline

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local Feature = {
	Emission = 4,
	Reflections = 8,
	ComputeEffects = 1024,
}

Lighting.Ambient = Color3.fromRGB(16, 20, 30)
Lighting.OutdoorAmbient = Color3.fromRGB(48, 62, 88)
Lighting.Brightness = 2.2
Lighting.ClockTime = 13.5
-- Every feature is on unless somebody refuses it.
Lighting.RenderFeatureDisableMask = Feature.Reflections + Feature.ComputeEffects

-- Sky and air. The first provider of each kind under Lighting is drawn.
local sky = Instance.new("SkyboxCompute")
sky.Name = "CourtyardSky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.SunSize = 0.04
sky.Seed = 13
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "CourtyardAir"
atmosphere.Shader = Enum.AtmosphereProceduralShader.Earth
atmosphere.Density = 0.16
atmosphere.Haze = 0.4
atmosphere.Samples = 12
atmosphere.Parent = Lighting

local clouds = Instance.new("CloudCompute")
clouds.Name = "CourtyardClouds"
clouds.Shader = Enum.CloudComputeShader.Cumulus
clouds.Cover = 0.35
clouds.Density = 0.6
clouds.WindSpeed = 5
clouds.Seed = 29
clouds.Parent = Lighting

local function block(name: string, size: Vector3, position: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.Position = position
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

-- The lawn around the courtyard, a little below the floor so the two tops
-- never share a plane.
block("Lawn", Vector3.new(800, 1, 800), Vector3.new(0, -0.8, 0), Color3.fromRGB(70, 104, 56))

local floor = Instance.new("Part")
floor.Name = "RenderFeatureFloor"
floor.Size = Vector3.new(28, 1, 28)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Color = Color3.fromRGB(52, 58, 70)
floor.Anchored = true
floor.Parent = workspace

local lod = Instance.new("MeshPart")
lod.Name = "RenderFeatureLodMesh"
lod.MeshId = "engine.Cube"
lod.Size = Vector3.new(5, 5, 5)
lod.Position = Vector3.new(0, 3, 0)
lod.Color = Color3.fromRGB(80, 180, 255)
lod.Anchored = true

-- These names stand in for artifacts published by the automatic bake path.
lod.AutoLodStrategy = Enum.AutoMeshLODStrategy.Decimated
lod.AutoLodLevels = 4
lod.AutoLod1MeshId = "engine.Sphere"
lod.AutoLod2MeshId = "engine.Cylinder"
lod.AutoLod3MeshId = "engine.Wedge"
lod.AutoLod1Ratio = 0.55
lod.AutoLod2Ratio = 0.24
lod.AutoLod3Ratio = 0.09
lod.AutoLodTargetQuadArea = 3

-- Custom level one wins. The empty level two is nil in the component and
-- falls back to engine.Cylinder from AutoMeshLOD.
lod.CustomLodLevels = 4
lod.CustomLod1MeshId = "engine.Plane"
lod.CustomLod2MeshId = nil
lod.CustomLod3MeshId = "engine.CornerWedge"
lod.CustomLod1Ratio = 0.6
lod.CustomLod3Ratio = 0.08

-- A part's word goes over the camera's and the world's.
lod.RenderFeatureEnableMask = Feature.ComputeEffects
lod.ComputeEffectNode = "demo-compute"
lod.PostProcessEffectNode = "demo-post"
lod.Parent = workspace

local inherited = Instance.new("MeshPart")
inherited.Name = "RenderFeatureInheritedMesh"
inherited.MeshId = "engine.Sphere"
inherited.Size = Vector3.new(3, 3, 3)
inherited.Position = Vector3.new(7, 2, 0)
inherited.Color = Color3.fromRGB(255, 128, 80)
inherited.Anchored = true
inherited.EmissiveTint = Color3.fromRGB(255, 180, 90)
inherited.EmissiveStrength = 2.5
inherited.RenderFeatureDisableMask = Feature.Emission
inherited.Parent = workspace

-- The arch behind the block.
local STONE = Color3.fromRGB(150, 140, 126)
block("ArchLeft", Vector3.new(1.6, 9, 1.6), Vector3.new(-5, 4.5, -9), STONE)
block("ArchRight", Vector3.new(1.6, 9, 1.6), Vector3.new(5, 4.5, -9), STONE)
block("ArchLintel", Vector3.new(12, 1.6, 1.8), Vector3.new(0, 9.8, -9), STONE)

-- The mirror in the arch, which looks at the courtyard.
local mirror = block("ArchMirror", Vector3.new(8.4, 8.9, 0.2), Vector3.new(0, 4.5, -9), Color3.new(1, 1, 1))
mirror.CastShadow = false
local reflection = Instance.new("SurfaceCamera")
reflection.Name = "Reflection"
reflection.Face = Enum.NormalId.Back
reflection.SurfaceSize = Vector3.new(512, 542, 0)
reflection.Parent = mirror

-- The plinth under the LOD block, and the low walls round the floor.
block("Plinth", Vector3.new(7, 0.5, 7), Vector3.new(0, 0.25, 0), Color3.fromRGB(96, 100, 112))
for _, side in { -1, 1 } do
	block(`WallX{side}`, Vector3.new(28, 1.2, 0.8), Vector3.new(0, 0.6, side * 14.4), STONE)
	block(`WallZ{side}`, Vector3.new(0.8, 1.2, 28), Vector3.new(side * 14.4, 0.6, 0), STONE)
end

-- Lanterns at the corners: a post and an emissive globe each.
local lanterns: { Part } = {}
for index, corner in { Vector2.new(-1, -1), Vector2.new(1, -1), Vector2.new(-1, 1), Vector2.new(1, 1) } do
	local at = Vector3.new(corner.X * 12, 0, corner.Y * 12)
	block(`LanternPost{index}`, Vector3.new(0.5, 4, 0.5), at + Vector3.new(0, 2, 0), Color3.fromRGB(60, 56, 52))
	local globe = block(`Lantern{index}`, Vector3.new(1.4, 1.4, 1.4), at + Vector3.new(0, 4.6, 0), Color3.fromRGB(255, 214, 150))
	globe.Shape = Enum.PartType.Ball
	globe.EmissiveTint = Color3.fromRGB(255, 180, 90)
	globe.EmissiveStrength = 2.5
	table.insert(lanterns, globe)
end

local starterPlayerScripts = game:GetService('StarterPlayer'):FindFirstChild('StarterPlayerScripts')
assert(starterPlayerScripts ~= nil, 'StarterPlayerScripts is missing')
local demoCamera = starterPlayerScripts:FindFirstChild('DemoCamera')
assert(demoCamera ~= nil, 'DemoCamera is missing')
demoCamera:SetAttribute('Name', 'RenderFeaturesCamera')
demoCamera:SetAttribute('CFrame', CFrame.lookAt(Vector3.new(15, 10, 20), Vector3.new(0, 3, -2)))
demoCamera:SetAttribute('FarPlaneZ', 1000)
demoCamera:SetAttribute('FieldOfView', 58)
demoCamera:SetAttribute('RenderFeatureEnableMask', Feature.Reflections)

print("render features demo pipeline: RenderFeatures.pipeline")
print(
	"lod custom/auto/fallback:",
	lod.CustomLod1MeshId,
	lod.AutoLod1MeshId,
	lod.CustomLod2MeshId,
	lod.AutoLod2MeshId
)
print("effects:", lod.ComputeEffectNode, lod.PostProcessEffectNode)

-- Heartbeat: the clouds' wind veers and the lanterns breathe, so the effect
-- nodes always have a changing frame to work on.
local elapsed = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += math.clamp(deltaTime, 0, 0.1)
	clouds.WindDirection = Vector2.new(math.cos(elapsed * 0.05), math.sin(elapsed * 0.05))
	local glow = 2.5 + math.sin(elapsed * 1.4) * 0.6
	for _, lantern in lanterns do
		lantern.EmissiveStrength = glow
	end
end)
