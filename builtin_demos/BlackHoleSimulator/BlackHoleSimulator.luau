--!strict
-- A black hole that eats a star, seen from a dock with a door to somewhere green.
--
-- Two independent instances compose the effect: a GravitationalLens bends the finished scene
-- round the event horizon, the star field with it, and a LightEmitter on the
-- horizon adds the photon ring's glow. Either one works without the other.
--
-- The disk is some six hundred blocks that go round as fast as their distance asks. A stream of
-- them is pulled off a companion star, drawn longer the nearer it comes, and joins the disk. The
-- dock, the ship and the planet are lit by the disk. The gate on the dock is a wormhole: a garden
-- under a lamp stands behind it, and its light falls out on the deck.

local RunService = game:GetService("RunService")
local Lighting = game:GetService("Lighting")

local BLACK_HOLE_RADIUS = 5.5
local DISK_INNER_RADIUS = 7.5
local DISK_OUTER_RADIUS = 22
local DISK_RING_COUNT = 10
local DISK_SHARDS_PER_RING = 60
local DISK_SHARD_COUNT = DISK_RING_COUNT * DISK_SHARDS_PER_RING
local STREAM_COUNT = 150
local PHOTON_RING_COUNT = 48
-- The star that is being eaten, and where its stream joins the disk.
local STAR_AT = Vector3.new(-44, 9, -34)
-- Colours change slowly, so each tick sets those of one shard in so many.
local COLOUR_TURNS = 6

-- This scene owns its exposure. Daylight would flatten the silhouette and make
-- a missed star look like a weak lensing effect rather than missing contrast.
Lighting.Brightness = 0
Lighting.Ambient = Color3.fromRGB(22, 22, 34)
Lighting.OutdoorAmbient = Color3.fromRGB(22, 22, 34)

local sky = Instance.new("SkyboxCompute")
sky.Name = "Deep Space"
sky.Shader = Enum.SkyboxComputeShader.Night
sky.ZenithColor = Color3.fromRGB(4, 5, 14)
sky.HorizonColor = Color3.fromRGB(16, 9, 34)
sky.GroundColor = Color3.fromRGB(6, 8, 22)
sky.Parent = Lighting
local starField = Instance.new("StarsEffect")
starField.Density = 0.75
starField.Brightness = 1.3
starField.HorizonFade = 0
starField.Twinkle = 0.3
starField.Parent = Lighting
local bloom = Instance.new("BloomEffect")
bloom.Intensity = 0.16
bloom.Threshold = 1
bloom.Radius = 12
bloom.Parent = Lighting

local function hashed(index: number, salt: number): number
	local value = bit32.bxor(index * 0x9E3779B1, salt * 0x85EBCA77)
	value = bit32.bxor(value, bit32.rshift(value, 15))
	value = (value * 0x2545F491) % 0x100000000
	value = bit32.bxor(value, bit32.rshift(value, 13))
	return (value % 100000) / 100000
end

local function range(index: number, salt: number, low: number, high: number): number
	return low + hashed(index, salt) * (high - low)
end

local function anchoredPart(name: string, size: Vector3, colour: Color3, transparency: number): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Color = colour
	part.Transparency = transparency
	part.CanCollide = false
	part.CastShadow = false
	part.Parent = workspace
	return part
end

type DiskShard = {
	PartIndex: number,
	Radius: number,
	Angle: number,
	AngularVelocity: number,
	Height: number,
	Thickness: number,
}

-- A block of the stream: how far along its way it is, 0 at the star and 1 in the disk.
type Drop = {
	PartIndex: number,
	Along: number,
	Speed: number,
	Side: Vector3,
	Spin: number,
}

type PhotonMarker = {
	PartIndex: number,
	Angle: number,
	AngularVelocity: number,
	Radius: number,
}

local movingParts: { Instance } = {}
local visualParts: { Part } = {}
local placements: { CFrame } = {}
local diskShards: { DiskShard } = {}
local drops: { Drop } = {}
local photonMarkers: { PhotonMarker } = {}

local function addMovingPart(name: string, size: Vector3, colour: Color3, transparency: number): number
	local part = anchoredPart(name, size, colour, transparency)
	table.insert(movingParts, part)
	table.insert(visualParts, part)
	table.insert(placements, CFrame.new())
	return #movingParts
end

local blackHole = Instance.new("MeshPart")
blackHole.Name = "Event Horizon"
blackHole.MeshId = "engine.Sphere"
blackHole.Anchored = true
blackHole.CanCollide = false
blackHole.CastShadow = false
blackHole.Size = Vector3.new(BLACK_HOLE_RADIUS * 2, BLACK_HOLE_RADIUS * 2, BLACK_HOLE_RADIUS * 2)
blackHole.Color = Color3.new(0, 0, 0)
blackHole.Parent = workspace
blackHole.CFrame = CFrame.new(0, 0, 0)

-- The physical scene remains ordinary geometry. GravitationalLens supplies
-- the HDR, depth-aware bend for all background scene colour behind this point.
-- It only bends light; the glow is a separate LightEmitter below.
local lens = Instance.new("GravitationalLens")
lens.Name = "Black Hole Lens"
lens.CFrame = blackHole.CFrame
lens.HorizonRadius = BLACK_HOLE_RADIUS
lens.WarpRadius = DISK_OUTER_RADIUS + 4
lens.Strength = 0.8
lens.Spin = 0.25
lens.Shader = "gravitational-lens"
lens.Parent = workspace

-- The photon ring. A Surface field is brightest on the sphere inscribed in its
-- parent, so it hugs the horizon and fades out to the lens edge. It is drawn
-- after the lens, so the warp never smears it.
local photonGlow = Instance.new("LightEmitter")
photonGlow.Name = "Photon Ring Glow"
photonGlow.Color = Color3.fromRGB(255, 133, 31)
photonGlow.Brightness = 1.44
photonGlow.Range = DISK_OUTER_RADIUS + 4
photonGlow.ShapeStyle = Enum.LightEmitterShapeStyle.Surface
photonGlow.Parent = blackHole

local corona = Instance.new("PointLight")
corona.Name = "Accretion Glow"
corona.Color = Color3.fromRGB(255, 120, 46)
corona.Brightness = 2600
corona.Range = 90
corona.Parent = blackHole

for index = 0, DISK_SHARD_COUNT - 1 do
	local ring = index % DISK_RING_COUNT
	local shard = math.floor(index / DISK_RING_COUNT)
	local radiusAlpha = ring / (DISK_RING_COUNT - 1)
	local radius = DISK_INNER_RADIUS + radiusAlpha * (DISK_OUTER_RADIUS - DISK_INNER_RADIUS)
	radius += range(index, 11, -0.55, 0.55)
	local angle = shard / DISK_SHARDS_PER_RING * math.pi * 2 + range(index, 17, -0.035, 0.035)
	local brightness = 0.5 + (1 - radiusAlpha) * 0.5
	local partIndex = addMovingPart(
		"Accretion Shard",
		Vector3.new(range(index, 23, 0.4, 1.1), range(index, 29, 0.12, 0.3), range(index, 31, 0.9, 2.3)),
		Color3.new(brightness, brightness * 0.23, 0.035),
		0.04 + radiusAlpha * 0.4
	)
	table.insert(diskShards, {
		PartIndex = partIndex,
		Radius = radius,
		Angle = angle,
		AngularVelocity = 2.8 * (DISK_INNER_RADIUS / radius) ^ 1.5,
		Height = range(index, 37, -0.5, 0.5) * radiusAlpha,
		Thickness = range(index, 41, 0.1, 0.4),
	})
	visualParts[partIndex].EmissiveTint = visualParts[partIndex].Color
	visualParts[partIndex].EmissiveStrength = 8
end

-- The companion star: a ball in a coat of blocks, all glowing, with a light of its own.
local star = Instance.new("Part")
star.Name = "Companion Star"
star.Shape = Enum.PartType.Ball
star.Size = Vector3.one * 13
star.Position = STAR_AT
star.Anchored = true
star.CastShadow = false
star.Color = Color3.new(0, 0, 0)
star.EmissiveTint = Color3.fromRGB(120, 180, 255)
star.EmissiveStrength = 1.7
star.Parent = workspace
local starLight = Instance.new("PointLight")
starLight.Color = Color3.fromRGB(140, 190, 255)
starLight.Brightness = 900
starLight.Range = 60
starLight.Parent = star

-- The way of the stream: off the star, once round outside the disk and into its edge.
local function streamAt(along: number): Vector3
	local begins = math.atan2(STAR_AT.Z, STAR_AT.X)
	local far = Vector3.new(STAR_AT.X, 0, STAR_AT.Z).Magnitude - 6
	local radius = far + (DISK_OUTER_RADIUS - 3 - far) * along ^ 0.8
	local angle = begins + 4.4 * along ^ 1.5
	return Vector3.new(math.cos(angle) * radius, STAR_AT.Y * (1 - along) ^ 1.6, math.sin(angle) * radius)
end

for index = 0, STREAM_COUNT - 1 do
	local size = range(index, 53, 0.35, 0.8)
	local partIndex = addMovingPart("Stream Block", Vector3.one * size, Color3.new(0, 0, 0), 0)
	table.insert(drops, {
		PartIndex = partIndex,
		Along = index / STREAM_COUNT,
		Speed = range(index, 59, 0.045, 0.055),
		Side = Vector3.new(range(index, 61, -1, 1), range(index, 67, -1, 1), range(index, 71, -1, 1)),
		Spin = range(index, 73, -2, 2),
	})
end

for index = 0, PHOTON_RING_COUNT - 1 do
	local partIndex = addMovingPart(
		"Photon Ring",
		Vector3.new(0.34, 0.34, 0.2),
		Color3.fromRGB(255, 154, 54),
		0.08
	)
	table.insert(photonMarkers, {
		PartIndex = partIndex,
		Angle = index / PHOTON_RING_COUNT * math.pi * 2,
		AngularVelocity = 1.3 + hashed(index, 79) * 0.6,
		Radius = BLACK_HOLE_RADIUS + range(index, 83, 0.55, 1.15),
	})
	visualParts[partIndex].EmissiveTint = visualParts[partIndex].Color
	visualParts[partIndex].EmissiveStrength = 16
end

local DemoSet = require((script :: any).DemoSet)
DemoSet.HandTour(script, (script :: any).DemoTour)
local moveDock = ((require((script :: any).HoleDock) :: any) :: () -> (number) -> ())()

local elapsedSeconds = 0
local turn = 0

-- The tick advances each independent orbit and the stream, and then submits all changed transforms together. No part is created per frame.
RunService.Heartbeat:Connect(function(deltaTime: number)
	local clampedDelta = math.clamp(deltaTime, 0, 0.1)
	elapsedSeconds += clampedDelta
	turn = (turn + 1) % COLOUR_TURNS
	moveDock(elapsedSeconds)

	for index, shard in diskShards do
		shard.Angle += shard.AngularVelocity * clampedDelta
		local x = math.cos(shard.Angle) * shard.Radius
		local z = math.sin(shard.Angle) * shard.Radius
		local y = shard.Height + math.sin(shard.Angle * 3 + elapsedSeconds * 2) * shard.Thickness
		placements[shard.PartIndex] = CFrame.new(x, y, z) * CFrame.Angles(0, -shard.Angle, 0)

		if index % COLOUR_TURNS ~= turn then
			continue
		end
		-- The approaching edge is hotter and brighter. This is a visual cue for
		-- relativistic beaming, not a claim of a full relativistic fluid solver.
		local approaching = math.max(0, math.cos(shard.Angle))
		local innerHeat = 1 - (shard.Radius - DISK_INNER_RADIUS) / (DISK_OUTER_RADIUS - DISK_INNER_RADIUS)
		local colour = Color3.new(
			0.75 + approaching * 0.25,
			0.05 + innerHeat * 0.3 + approaching * 0.14,
			0.01 + innerHeat ^ 3 * 0.2 + approaching * 0.04
		)
		visualParts[shard.PartIndex].Color = colour
		visualParts[shard.PartIndex].EmissiveTint = colour
		visualParts[shard.PartIndex].EmissiveStrength = 1.1 + innerHeat * 1.4 + approaching * 1.5
	end

	for index, drop in drops do
		drop.Along += drop.Speed * clampedDelta
		if drop.Along >= 1 then
			drop.Along -= 1
		end
		local along = drop.Along
		local at, ahead = streamAt(along), streamAt(math.min(along + 0.01, 1))
		-- The stream is thin where it leaves the star, and wide where it joins the disk.
		at += drop.Side * (0.5 + along * 1.4)
		placements[drop.PartIndex] = if (ahead - at).Magnitude > 0.05
			then CFrame.lookAt(at, at + (ahead - streamAt(along))) * CFrame.Angles(0, 0, drop.Spin * elapsedSeconds)
			else CFrame.new(at)
		if index % COLOUR_TURNS == turn then
			local part = visualParts[drop.PartIndex]
			part.EmissiveTint = Color3.fromRGB(120, 180, 255):Lerp(Color3.fromRGB(255, 110, 30), along ^ 0.7)
			part.EmissiveStrength = 1.8
			local size = part.Size
			part.Size = Vector3.new(size.X, size.Y, size.X * (1 + 5 * along))
		end
	end

	for _, marker in photonMarkers do
		marker.Angle += marker.AngularVelocity * clampedDelta
		local pulse = math.sin(marker.Angle * 4 - elapsedSeconds * 3) * 0.22
		local radius = marker.Radius + pulse
		placements[marker.PartIndex] = CFrame.new(
			math.cos(marker.Angle) * radius,
			math.sin(marker.Angle) * radius,
			-0.15
		)
	end

	workspace:BulkMoveTo(movingParts, placements)
end)
