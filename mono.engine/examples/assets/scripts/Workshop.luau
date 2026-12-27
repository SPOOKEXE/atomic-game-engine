--!strict
-- A maker's workshop in the late afternoon: script-made meshes and pictures
-- on a timber deck, all built in Luau and none read from disk.
--
-- What it exercises, all in one frame and all moving:
-- - EditableMesh built live: a vase turned on a potter's wheel gains one
--   vertex per step (`AddVertex`/`AddTriangle`), then a colour band sweeps up
--   it (`SetVertexColor`) before it is cleared and turned again (`Clear`).
-- - EditableMesh edited live: a pyramid with per-vertex colours whose apex
--   rises and falls through `SetVertexPosition`.
-- - EditableImage painted live: a target redrawn every frame with
--   `DrawCircle` rings and a sweeping `DrawLine` crosshair on an easel
--   (`Material.ColorMap`).
-- - Bounded image imports: raw RGBA8 (`ToBase64`/`FromBase64`), PNG and JPEG
--   from Base64 and from an encoded buffer, shown in a GUI gallery and on
--   each texture consumer: `Material.ColorMap` (PNG), a `Texture` face
--   (raw RGBA8) and a `ParticleEmitter` (JPEG).
-- - Automatic mesh LOD: a built-in `engine.Sphere` globe and an EditableMesh
--   relief both request generated decimated levels; the camera companion
--   switches to a far observer camera every four seconds so the coarse
--   levels draw.
--
-- Encoded imports keep their inferred size and sRGB tag. Raw RGBA8 uses the
-- current size, so resize before importing its exact pixel payload. Imports
-- cap at 1920x1080 (8,294,400 raw bytes) and 11,059,200 Base64 chars.
--
-- ## Run it
--
--     client --script Workshop.luau

local Lighting = game:GetService("Lighting")
-- Content a script makes reaches a client only from a place that is sent to it.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

-- Sky and sun ---------------------------------------------------------------

Lighting.ClockTime = 15.5
Lighting.GeographicLatitude = 38
Lighting.Brightness = 2
Lighting.Ambient = Color3.fromRGB(34, 30, 28)
Lighting.OutdoorAmbient = Color3.fromRGB(92, 96, 112)

local sky = Instance.new("SkyboxCompute")
sky.Name = "WorkshopSky"
sky.SunSize = 0.06
sky.Seed = 47
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "WorkshopAtmosphere"
atmosphere.Density = 0.16
atmosphere.Haze = 0.6
atmosphere.Glare = 0.4
atmosphere.Samples = 12
atmosphere.Parent = Lighting

local clouds = Instance.new("CloudCompute")
clouds.Name = "WorkshopClouds"
clouds.Cover = 0.4
clouds.Density = 0.6
clouds.WindSpeed = 6
clouds.Parent = Lighting

-- Ground and deck -----------------------------------------------------------

-- Each surface sits clear of the one below it: coplanar faces resolve to a
-- stable but arbitrary winner here. `scripts/demos/zfight-scan.sh` holds the
-- control for that.
local DECK = 0.3

local function block(name: string, size: Vector3, position: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = position
	part.Color = colour
	part.Parent = workspace
	return part
end

block("Ground", Vector3.new(400, 1, 400), Vector3.new(0, -0.5, 0), Color3.fromRGB(78, 98, 58))
block("Deck", Vector3.new(36, DECK, 26), Vector3.new(0, DECK * 0.5, -2), Color3.fromRGB(92, 64, 42))
block("BackWall", Vector3.new(36, 3, 0.6), Vector3.new(0, DECK + 1.5, -15), Color3.fromRGB(150, 112, 78))
block("LeftWall", Vector3.new(0.6, 3, 26), Vector3.new(-18, DECK + 1.5, -2), Color3.fromRGB(140, 104, 72))

-- The workbench holds the potter's wheel and the pyramid.
local BENCH_TOP = DECK + 2.4
local BENCH_Z = 5
block("BenchTop", Vector3.new(7, 0.3, 2.6), Vector3.new(0, BENCH_TOP - 0.15, BENCH_Z), Color3.fromRGB(96, 66, 42))
for _, corner in { Vector2.new(-3.2, -1.1), Vector2.new(3.2, -1.1), Vector2.new(-3.2, 1.1), Vector2.new(3.2, 1.1) } do
	block(
		"BenchLeg",
		Vector3.new(0.3, BENCH_TOP - DECK - 0.3, 0.3),
		Vector3.new(corner.X, DECK + (BENCH_TOP - DECK - 0.3) * 0.5, BENCH_Z + corner.Y),
		Color3.fromRGB(80, 54, 34)
	)
end

-- Pyramid: an EditableMesh edited live --------------------------------------

-- The base square runs counter-clockwise from above and each side winds
-- `(next, current, apex)`, so every face points outward under the render
-- module's winding rule.
local PYRAMID_HALF = 1
local APEX_HEIGHT = 1.8
local APEX_SWING = 0.5

local pyramidMesh = Instance.new("EditableMesh")
pyramidMesh.Name = "PyramidMesh"
pyramidMesh.Parent = ReplicatedStorage

local v0 = pyramidMesh:AddVertex(Vector3.new(-PYRAMID_HALF, 0, -PYRAMID_HALF)) :: number
local v1 = pyramidMesh:AddVertex(Vector3.new(PYRAMID_HALF, 0, -PYRAMID_HALF)) :: number
local v2 = pyramidMesh:AddVertex(Vector3.new(PYRAMID_HALF, 0, PYRAMID_HALF)) :: number
local v3 = pyramidMesh:AddVertex(Vector3.new(-PYRAMID_HALF, 0, PYRAMID_HALF)) :: number
local apex = pyramidMesh:AddVertex(Vector3.new(0, APEX_HEIGHT, 0)) :: number
-- An unused vertex at the apex's highest point fixes the mesh bounds, so
-- `Size` does not rescale the apex's motion away.
pyramidMesh:AddVertex(Vector3.new(0, APEX_HEIGHT + APEX_SWING, 0))

pyramidMesh:AddTriangle(v0, v1, v2)
pyramidMesh:AddTriangle(v0, v2, v3)
pyramidMesh:AddTriangle(v1, v0, apex)
pyramidMesh:AddTriangle(v2, v1, apex)
pyramidMesh:AddTriangle(v3, v2, apex)
pyramidMesh:AddTriangle(v0, v3, apex)

-- The renderer averages each triangle's corner colours into its own run, so
-- the four sides come out as four shades.
pyramidMesh:SetVertexColor(v0, Color3.fromRGB(214, 158, 74))
pyramidMesh:SetVertexColor(v1, Color3.fromRGB(196, 84, 72))
pyramidMesh:SetVertexColor(v2, Color3.fromRGB(214, 158, 74))
pyramidMesh:SetVertexColor(v3, Color3.fromRGB(196, 84, 72))
pyramidMesh:SetVertexColor(apex, Color3.fromRGB(255, 214, 130))

local pyramid = Instance.new("MeshPart")
pyramid.Name = "Pyramid"
pyramid.Anchored = true
pyramid.Size = Vector3.new(PYRAMID_HALF * 2, APEX_HEIGHT + APEX_SWING, PYRAMID_HALF * 2)
pyramid.Position = Vector3.new(-1.9, BENCH_TOP + (APEX_HEIGHT + APEX_SWING) * 0.5, BENCH_Z)
pyramid.MeshId = pyramidMesh.ContentId
pyramid.Parent = workspace

-- Vase: an EditableMesh built one vertex at a time --------------------------

-- A lathe profile of `VASE_RINGS` rings of `VASE_SEGMENTS` vertices. Each step
-- adds one vertex and the triangles it closes; the last step adds the lid's
-- centre. Two unused corner vertices are added first so the bounds are the
-- finished vase's from the start and `Size` never stretches a half-built one.
local VASE_SEGMENTS = 16
local VASE_RINGS = 9
local VASE_HEIGHT = 2.4
local VASE_RADIUS = 0.9
local VASE_STEP_SECONDS = 0.025
local VASE_HOLD_SECONDS = 2.5
local VASE_VERTICES = 3 + VASE_RINGS * VASE_SEGMENTS + 1

local function vaseRadius(ring: number): number
	local t = ring / (VASE_RINGS - 1)
	return VASE_RADIUS * (0.55 + 0.45 * math.sin(t * math.pi * 1.15 + 0.2))
end

local function vasePoint(ring: number, segment: number): Vector3
	local angle = segment / VASE_SEGMENTS * math.pi * 2
	local radius = vaseRadius(ring)
	return Vector3.new(math.cos(angle) * radius, ring / (VASE_RINGS - 1) * (VASE_HEIGHT - 0.1), math.sin(angle) * radius)
end

local CLAY = Color3.fromRGB(188, 106, 70)
local GLAZE = Color3.fromRGB(70, 150, 190)

local vaseMesh = Instance.new("EditableMesh")
vaseMesh.Name = "VaseMesh"
vaseMesh.Parent = ReplicatedStorage
local vaseIds: { number } = {}
local vaseBase = 0
local vaseStep = 0

-- Restarts the vase from its two bounds corners and its base centre.
local function startVase()
	vaseMesh:Clear()
	table.clear(vaseIds)
	vaseMesh:AddVertex(Vector3.new(-VASE_RADIUS, 0, -VASE_RADIUS))
	vaseMesh:AddVertex(Vector3.new(VASE_RADIUS, VASE_HEIGHT, VASE_RADIUS))
	vaseBase = vaseMesh:AddVertex(Vector3.new(0, 0, 0)) :: number
	vaseMesh:SetVertexColor(vaseBase, CLAY)
	vaseStep = 0
end

-- Adds the next vertex of the vase and every triangle it completes.
local function turnVase()
	local index = vaseStep
	vaseStep += 1
	if index == VASE_RINGS * VASE_SEGMENTS then
		local lid = vaseMesh:AddVertex(Vector3.new(0, VASE_HEIGHT - 0.1, 0)) :: number
		vaseMesh:SetVertexColor(lid, CLAY)
		local top = (VASE_RINGS - 1) * VASE_SEGMENTS
		for segment = 0, VASE_SEGMENTS - 1 do
			local current = vaseIds[top + segment + 1]
			local following = vaseIds[top + (segment + 1) % VASE_SEGMENTS + 1]
			vaseMesh:AddTriangle(following, current, lid)
		end
		return
	end

	local ring = index // VASE_SEGMENTS
	local segment = index % VASE_SEGMENTS
	local id = vaseMesh:AddVertex(vasePoint(ring, segment)) :: number
	vaseMesh:SetVertexColor(id, CLAY)
	vaseIds[index + 1] = id

	-- Faces behind this vertex, then the seam back to segment zero.
	local function close(at: number, before: number)
		if ring == 0 then
			vaseMesh:AddTriangle(vaseBase, vaseIds[before + 1], vaseIds[at + 1])
			return
		end
		local below = vaseIds[at - VASE_SEGMENTS + 1]
		local belowBefore = vaseIds[before - VASE_SEGMENTS + 1]
		vaseMesh:AddTriangle(belowBefore, vaseIds[before + 1], below)
		vaseMesh:AddTriangle(below, vaseIds[before + 1], vaseIds[at + 1])
	end
	if segment > 0 then
		close(index, index - 1)
	end
	if segment == VASE_SEGMENTS - 1 then
		close(ring * VASE_SEGMENTS, index)
	end
end

-- Paints a glaze band at `height` (0 to 1) over the finished vase.
local function glazeVase(height: number)
	for ring = 0, VASE_RINGS - 1 do
		local inBand = math.abs(ring / (VASE_RINGS - 1) - height) < 0.12
		for segment = 0, VASE_SEGMENTS - 1 do
			vaseMesh:SetVertexColor(vaseIds[ring * VASE_SEGMENTS + segment + 1], if inBand then GLAZE else CLAY)
		end
	end
end

startVase()
-- Three rings already turned, so the first frame shows a vase in progress.
for _ = 1, VASE_SEGMENTS * 3 do
	turnVase()
end

local wheelCentre = Vector3.new(1.9, BENCH_TOP, BENCH_Z)
local wheel = Instance.new("Part")
wheel.Name = "PottersWheel"
wheel.Shape = Enum.PartType.Cylinder
wheel.Anchored = true
wheel.Size = Vector3.new(0.2, 2, 2)
wheel.CFrame = CFrame.new(wheelCentre + Vector3.new(0, 0.1, 0)) * CFrame.Angles(0, 0, math.pi / 2)
wheel.Color = Color3.fromRGB(70, 70, 76)
wheel.Parent = workspace

local vase = Instance.new("MeshPart")
vase.Name = "Vase"
vase.Anchored = true
vase.Size = Vector3.new(VASE_RADIUS * 2, VASE_HEIGHT, VASE_RADIUS * 2)
vase.Position = wheelCentre + Vector3.new(0, 0.2 + VASE_HEIGHT * 0.5, 0)
vase.MeshId = vaseMesh.ContentId
vase.Parent = workspace

-- Easel: an EditableImage painted every frame --------------------------------

local target = Instance.new("EditableImage")
target.Name = "TargetImage"
target.Parent = ReplicatedStorage
target:Resize(128, 128)

local RING_COLOURS = {
	Color3.fromRGB(200, 40, 40),
	Color3.new(1, 1, 1),
	Color3.fromRGB(200, 40, 40),
	Color3.new(1, 1, 1),
}
local TARGET_CENTRE = Vector2.new(64, 64)

-- `DrawCircle` fills a disc, so each smaller ring covers the middle of the last.
local function paintRings()
	for index, colour in RING_COLOURS do
		target:DrawCircle(TARGET_CENTRE, 60 - (index - 1) * 14, colour)
	end
end
paintRings()

local EASEL_X = -6.5
block("EaselLegLeft", Vector3.new(0.2, 4.6, 0.2), Vector3.new(EASEL_X - 1.4, DECK + 2.3, BENCH_Z - 0.3), Color3.fromRGB(90, 62, 40))
block("EaselLegRight", Vector3.new(0.2, 4.6, 0.2), Vector3.new(EASEL_X + 1.4, DECK + 2.3, BENCH_Z - 0.3), Color3.fromRGB(90, 62, 40))
block("EaselShelf", Vector3.new(3.4, 0.2, 0.6), Vector3.new(EASEL_X, DECK + 1.3, BENCH_Z - 0.1), Color3.fromRGB(90, 62, 40))

-- A `Material` covers the whole part. The raw RGBA8 panel below uses a
-- `Texture` child instead, which covers one face.
local canvas = Instance.new("MeshPart")
canvas.Name = "Target"
canvas.Anchored = true
canvas.Size = Vector3.new(3, 3, 0.2)
canvas.Position = Vector3.new(EASEL_X, DECK + 2.9, BENCH_Z)
canvas.Parent = workspace
local canvasMaterial = Instance.new("Material")
canvasMaterial.ColorMap = target.ContentId
canvasMaterial.Parent = canvas

-- Image imports on every texture consumer ------------------------------------

local PNG =
	"iVBORw0KGgoAAAANSUhEUgAAAAIAAAABCAYAAAD0In+KAAAAEUlEQVR4nGNocFCo/8/A8B8ADf8DXk5zibEAAAAASUVORK5CYII="
local JPEG =
	"/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAIBAQEBAQIBAQECAgICAgQDAgICAgUEBAMEBgUGBgYFBgYGBwkIBgcJBwYGCAsICQoKCgoKBggLDAsKDAkKCgr/wAALCAAQABABAREA/8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/9oACAEBAAA/APi+v0or8G6/sUr/2Q=="
local BASE64_ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

local function base64Value(character: string): number
	local value = string.find(BASE64_ALPHABET, character, 1, true)
	assert(value, "invalid base64 fixture")
	return value - 1
end

-- Decodes a Base64 fixture into a buffer, for the encoded-buffer imports.
local function decodeFixture(encoded: string): buffer
	local byteCount = math.floor(#encoded * 3 / 4)
	if string.sub(encoded, -2) == "==" then
		byteCount -= 2
	elseif string.sub(encoded, -1) == "=" then
		byteCount -= 1
	end
	local output = buffer.create(byteCount)
	local writeOffset = 0
	for offset = 1, #encoded, 4 do
		local thirdCharacter = string.sub(encoded, offset + 2, offset + 2)
		local fourthCharacter = string.sub(encoded, offset + 3, offset + 3)
		local third = if thirdCharacter == "=" then 0 else base64Value(thirdCharacter)
		local fourth = if fourthCharacter == "=" then 0 else base64Value(fourthCharacter)
		local packed = bit32.bor(
			bit32.lshift(base64Value(string.sub(encoded, offset, offset)), 18),
			bit32.lshift(base64Value(string.sub(encoded, offset + 1, offset + 1)), 12),
			bit32.lshift(third, 6),
			fourth
		)
		for shift = 16, 0, -8 do
			if writeOffset < byteCount then
				buffer.writeu8(output, writeOffset, bit32.band(bit32.rshift(packed, shift), 0xFF))
				writeOffset += 1
			end
		end
	end
	return output
end

local function newImage(name: string): EditableImage
	local image = Instance.new("EditableImage")
	image.Name = name
	image.Parent = ReplicatedStorage
	return image
end

local rawSource = newImage("RawSource")
rawSource:Resize(64, 64)
rawSource.ColorSpace = "srgb"
assert(
	rawSource:DrawRectangle(Vector2.new(0, 0), Vector2.new(64, 64), Color3.fromRGB(28, 54, 88)),
	"raw source fill failed"
)
assert(rawSource:DrawCircle(Vector2.new(32, 32), 22, Color3.fromRGB(240, 160, 64)), "raw source mark failed")

local rawBuffer = newImage("RawBuffer")
rawBuffer:Resize(64, 64)
rawBuffer.ColorSpace = rawSource.ColorSpace
assert(rawBuffer:FromBase64(rawSource:ToBase64(), "rgba8"), "raw RGBA8 export round-trip failed")

local pngBase64 = newImage("PngBase64")
assert(pngBase64:FromBase64(PNG, "png"), "PNG Base64 import failed")

local pngBuffer = newImage("PngBuffer")
assert(pngBuffer:FromEncodedBuffer(decodeFixture(PNG), "png"), "PNG buffer import failed")

local jpegBase64 = newImage("JpegBase64")
assert(jpegBase64:FromBase64(JPEG, "jpeg"), "JPEG Base64 import failed")

local jpegBuffer = newImage("JpegBuffer")
assert(jpegBuffer:FromEncodedBuffer(decodeFixture(JPEG), "jpeg"), "JPEG buffer import failed")

-- A shelf of sample tiles to the right of the bench, one per consumer.
local SHELF_X = 7
block("SampleShelf", Vector3.new(7.5, 0.3, 2), Vector3.new(SHELF_X, DECK + 1.2, BENCH_Z), Color3.fromRGB(96, 66, 42))
block("SampleShelfBase", Vector3.new(7.5, 1.05, 1.6), Vector3.new(SHELF_X, DECK + 0.525, BENCH_Z), Color3.fromRGB(80, 54, 34))
local SHELF_TOP = DECK + 1.35

local pngTile = Instance.new("MeshPart")
pngTile.Name = "PngMeshPart"
pngTile.MeshId = "engine.Cube"
pngTile.Anchored = true
pngTile.Size = Vector3.new(1.8, 1.8, 0.3)
pngTile.Position = Vector3.new(SHELF_X - 2.4, SHELF_TOP + 0.9, BENCH_Z)
pngTile.Parent = workspace
local pngMaterial = Instance.new("Material")
pngMaterial.ColorMap = pngBuffer.ContentId
pngMaterial.Parent = pngTile

local rawTile = block(
	"RawTexturePart",
	Vector3.new(1.8, 1.8, 0.3),
	Vector3.new(SHELF_X, SHELF_TOP + 0.9, BENCH_Z),
	Color3.fromRGB(255, 255, 255)
)
-- `Back` is the +Z face, the one turned towards the camera.
local rawTexture = Instance.new("Texture")
rawTexture.Name = "RawRGBA"
rawTexture.Face = Enum.NormalId.Back
rawTexture.Texture = rawBuffer.ContentId
rawTexture.Parent = rawTile

local kiln = block(
	"JpegParticleHost",
	Vector3.new(1.8, 0.8, 1.8),
	Vector3.new(SHELF_X + 2.4, SHELF_TOP + 0.4, BENCH_Z),
	Color3.fromRGB(60, 56, 54)
)
local sparks = Instance.new("ParticleEmitter")
sparks.Name = "JpegParticles"
sparks.Texture = jpegBuffer.ContentId
sparks.Rate = 8
sparks.Lifetime = NumberRange.new(2, 3)
sparks.Speed = NumberRange.new(1, 2)
sparks.SpreadAngle = Vector2.new(25, 25)
sparks.Size = NumberSequence.new(0.5)
sparks.Parent = kiln

-- The same five imports as GUI images, in a strip along the top of the view.
local variants = {
	{ Name = "RGBA export", Image = rawBuffer },
	{ Name = "PNG Base64", Image = pngBase64 },
	{ Name = "PNG buffer", Image = pngBuffer },
	{ Name = "JPEG Base64", Image = jpegBase64 },
	{ Name = "JPEG buffer", Image = jpegBuffer },
}

local screen = Instance.new("ScreenGui")
screen.Name = "WorkshopImports"
local localPlayer = game:GetService("Players").LocalPlayer
if localPlayer then
	local playerGui = localPlayer:FindFirstChild("PlayerGui")
	assert(playerGui, "the local player has no PlayerGui")
	screen.Parent = playerGui
else
	screen.Parent = game:GetService("StarterGui")
end

local TILE = 52
local strip = Instance.new("Frame")
strip.Name = "ImageBufferGallery"
strip.Position = UDim2.new(0, 8, 0, 8)
strip.Size = UDim2.new(0, 8 + #variants * (TILE + 8), 0, TILE + 24)
strip.BackgroundColor3 = Color3.new(0, 0, 0)
strip.BackgroundTransparency = 0.25
strip.Parent = screen

for index, variant in variants do
	local left = 8 + (index - 1) * (TILE + 8)
	local imageLabel = Instance.new("ImageLabel")
	imageLabel.Name = variant.Name
	imageLabel.Position = UDim2.new(0, left, 0, 6)
	imageLabel.Size = UDim2.new(0, TILE, 0, TILE)
	imageLabel.BackgroundColor3 = Color3.fromRGB(24, 24, 24)
	imageLabel.ScaleType = Enum.ScaleType.Fit
	imageLabel.Image = variant.Image.ContentId
	imageLabel.Parent = strip

	local caption = Instance.new("TextLabel")
	caption.Position = UDim2.new(0, left - 4, 0, TILE + 8)
	caption.Size = UDim2.new(0, TILE + 8, 0, 14)
	caption.BackgroundTransparency = 1
	caption.Text = variant.Name
	caption.TextColor3 = Color3.new(1, 1, 1)
	caption.TextSize = 8
	caption.Parent = strip
end

-- Automatic LOD: a built-in mesh and an EditableMesh source -------------------

-- Both parts leave their generated levels unnamed, so the renderer builds the
-- decimated meshes itself. At the observer view each source covers only a few
-- pixels per base triangle; eight pixels per triangle keeps the main view on
-- the detailed level and sends the observer to a generated coarse one.
local function configureDecimation(part: MeshPart)
	part.AutoLodStrategy = Enum.AutoMeshLODStrategy.Decimated
	part.AutoLodLevels = 3
	part.AutoLod1Ratio = 0.35
	part.AutoLod2Ratio = 0.12
	part.AutoLodTargetQuadArea = 8
end

block("GlobePlinth", Vector3.new(4, 1.2, 4), Vector3.new(-12, DECK + 0.6, -9), Color3.fromRGB(170, 164, 156))

-- `engine.Sphere` is generated in process, so no content store is needed.
local globe = Instance.new("MeshPart")
globe.Name = "NormalMeshLodSource"
globe.Anchored = true
globe.MeshId = "engine.Sphere"
globe.Size = Vector3.new(9, 9, 9)
globe.Position = Vector3.new(-12, DECK + 1.2 + 4.5, -9)
globe.Color = Color3.fromRGB(72, 164, 255)
configureDecimation(globe)
globe.Parent = workspace

-- A shared-vertex curved relief leaves the decimator many valid edge
-- collapses. One part colour keeps every triangle in one material run, so a
-- material seam cannot hide a failed reduction.
local GRID_CELLS = 24
local GRID_SPACING = 0.5
local GRID_HALF = GRID_CELLS * GRID_SPACING * 0.5

local relief = Instance.new("EditableMesh")
relief.Name = "ReliefMesh"
relief.Parent = ReplicatedStorage
local reliefIds: { number } = {}

for row = 0, GRID_CELLS do
	for column = 0, GRID_CELLS do
		local x = column * GRID_SPACING - GRID_HALF
		local z = row * GRID_SPACING - GRID_HALF
		local y = math.sin(x * 0.8) * math.cos(z * 0.8) * 1.3
		reliefIds[row * (GRID_CELLS + 1) + column + 1] = relief:AddVertex(Vector3.new(x, y, z)) :: number
	end
end

for row = 0, GRID_CELLS - 1 do
	for column = 0, GRID_CELLS - 1 do
		local topLeft = reliefIds[row * (GRID_CELLS + 1) + column + 1]
		local topRight = reliefIds[row * (GRID_CELLS + 1) + column + 2]
		local bottomLeft = reliefIds[(row + 1) * (GRID_CELLS + 1) + column + 1]
		local bottomRight = reliefIds[(row + 1) * (GRID_CELLS + 1) + column + 2]
		relief:AddTriangle(topLeft, bottomLeft, topRight)
		relief:AddTriangle(topRight, bottomLeft, bottomRight)
	end
end
assert(relief.TriangleCount == GRID_CELLS * GRID_CELLS * 2, "editable LOD source is incomplete")

-- `Size` fits the authored bounds; the relief keeps its twelve stud width so
-- the projected-area budget above means the same thing at both cameras.
local reliefPart = Instance.new("MeshPart")
reliefPart.Name = "EditableMeshLodSource"
reliefPart.Anchored = true
reliefPart.MeshId = relief.ContentId
reliefPart.Size = Vector3.new(GRID_CELLS * GRID_SPACING, 3, GRID_CELLS * GRID_SPACING)
reliefPart.Position = Vector3.new(9, DECK + 1.6, -7)
reliefPart.Color = Color3.fromRGB(255, 154, 74)
configureDecimation(reliefPart)
reliefPart.Parent = workspace

-- Cameras --------------------------------------------------------------------

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local cameraScript = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
cameraScript:SetAttribute("MainFrame", CFrame.lookAt(Vector3.new(0, 6.5, 21), Vector3.new(0, 4, -4)))
cameraScript:SetAttribute("ObserverFrame", CFrame.lookAt(Vector3.new(0, 70, 110), Vector3.new(0, 3.5, 0)))
cameraScript:SetAttribute("MainFieldOfView", 60)
cameraScript:SetAttribute("ObserverFieldOfView", 70)
cameraScript:SetAttribute("FarPlaneZ", 400)
cameraScript:SetAttribute("ObserverPeriodSeconds", 4)

-- Live edits -----------------------------------------------------------------

local vaseClock = 0
local vaseHeld = 0

RunService.Heartbeat:Connect(function(deltaTime: number)
	local now = elapsedTime()

	-- The pyramid's apex, through the same call an author makes once.
	pyramidMesh:SetVertexPosition(apex, Vector3.new(0, APEX_HEIGHT + math.sin(now * 2) * APEX_SWING, 0))

	-- The target: rings repainted, then a crosshair sweeping across them.
	paintRings()
	local offset = Vector2.new(math.cos(now * 1.5), math.sin(now * 1.5)) * 60
	target:DrawLine(TARGET_CENTRE - offset, TARGET_CENTRE + offset, Color3.new(0, 0, 0))

	-- The vase: one vertex per step while turning, a glaze sweep once whole.
	vaseClock += deltaTime
	while vaseClock >= VASE_STEP_SECONDS do
		vaseClock -= VASE_STEP_SECONDS
		if vaseMesh.VertexCount < VASE_VERTICES then
			turnVase()
		else
			vaseHeld += VASE_STEP_SECONDS
			if vaseHeld >= VASE_HOLD_SECONDS then
				vaseHeld = 0
				startVase()
			end
		end
	end
	if vaseMesh.VertexCount == VASE_VERTICES then
		glazeVase(vaseHeld / VASE_HOLD_SECONDS)
	end
	vase.CFrame = CFrame.new(vase.Position) * CFrame.Angles(0, now * 1.2, 0)
end)
