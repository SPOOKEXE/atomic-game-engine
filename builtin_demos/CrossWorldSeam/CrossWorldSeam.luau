--!strict
-- Two coloured worlds share one two-way wormhole doorway, with a mirror beside it.
--
-- Run `client --worlds 2 --view-spacing 0 --script CrossWorldSeam.luau`, or add it from
-- Studio's Demos menu, which makes both worlds as `seam.one` and `seam.two`.
-- Both worlds share one coordinate frame; view spacing would separate their
-- geometry and move each stand-in away from the other world's real mouth.
--
-- Each world builds its own real mouth (the first at x = -3, the second at
-- x = +3) and a stand-in where the other world's mouth is. The default camera
-- stands at positive Z, on the spawn-pad side, and through the doorway sees
-- the other world's floor and FarMarker. The first world is orange and the
-- second blue, so the opening must change palette while the neighbouring
-- mirror keeps this world's colours.

local workspace = game:GetService("Workspace")

local THIS_WORLD = game.JobId
local IN_CLIENT = string.sub(THIS_WORLD, 1, #"client.world") == "client.world"
local FIRST = if IN_CLIENT then "client.world" else "seam.one"
local SECOND = if IN_CLIENT then "client.world.1" else "seam.two"
local IS_SECOND = THIS_WORLD == SECOND

local DESTINATION = if IS_SECOND then FIRST else SECOND

-- Warm for the first, cool for the second, and every part in a world takes its
-- own shade of it. A still is read by colour here rather than by position.
local TONE = if IS_SECOND then Color3.fromRGB(60, 140, 255) else Color3.fromRGB(255, 140, 40)
local FLOOR_TONE = if IS_SECOND then Color3.fromRGB(24, 34, 58) else Color3.fromRGB(58, 40, 24)

local BLOCK_SIZE = Vector3.new(10, 8, 0.4)
local BLOCK_AT = Vector3.new(0, 4, 0)

local function block(name: string, size: Vector3, at: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = at
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

-- Clear of a baseplate's top face at y = 0: coplanar surfaces do not flicker in
-- this engine, they resolve stably to whichever one the draw order happens to
-- favour. `scripts/demos/zfight-scan.sh` holds the control for that.
local GROUND_LIFT = 0.01

block("Floor", Vector3.new(80, 2, 80), CFrame.new(0, -1 + GROUND_LIFT, 0), FLOOR_TONE)

-- The spawn pad sits on the positive-Z side near the default camera.
-- It appears through the opening from negative Z, along with the high NearMarker.
block("SpawnLocation", Vector3.new(12, 1, 12), CFrame.new(0, 0.5, 14), TONE)

-- **Two markers, one each side of the block, at different heights**, so a still
-- says *which half* of the far world is in the glass rather than only that
-- something is. Near is high and behind the pad; far is low and behind the
-- doorway.
block("NearMarker", Vector3.new(3, 3, 3), CFrame.new(0, 9, 7), TONE)
block("FarMarker", Vector3.new(3, 3, 3), CFrame.new(0, 2, -7), TONE)

-- --- the doorway -------------------------------------------------------------

-- A square doorway 10 wide and 8 high, standing on the floor, with a 1 mm
-- throat. This world's real mouth names the stand-in and the other world.
local HERE = BLOCK_AT + Vector3.new(if IS_SECOND then 3 else -3, 0, 0)
local THERE = BLOCK_AT + Vector3.new(if IS_SECOND then -3 else 3, 0, 0)
local standIn = Instance.new("Wormhole")
standIn.Name = "Beyond"
standIn.CFrame = CFrame.new(THERE)
standIn.Parent = workspace
local mouth = Instance.new("Wormhole")
mouth.Name = "Hole"
mouth.CFrame = CFrame.new(HERE)
mouth.Shape = Enum.WormholeShape.Box
mouth.Size = Vector3.new(BLOCK_SIZE.X / 2, BLOCK_SIZE.Y / 2, 0.05)
mouth.Depth = 0.001
mouth.Softness = 0.001
mouth.DestinationWorld = DESTINATION
mouth.Destination = standIn
mouth.Parent = workspace

-- The neighbouring mirror shows this world's palette.
if not IS_SECOND then
	local glass = block("MirrorPane", BLOCK_SIZE, CFrame.new(Vector3.new(-17, 4, 0)), Color3.new(0.8, 0.8, 0.85))
	glass.CanCollide = false

	local mirror = Instance.new("SurfaceCamera")
	mirror.Name = "Glass"
	mirror.Face = Enum.NormalId.Front
	mirror.SurfaceSize = Vector3.new(1024, 512)
	mirror.ImageTransparency = 0
	mirror.Parent = glass
end

-- --- where you stand ---------------------------------------------------------
--
-- **On the pad, looking at the doorway**, which is where a player spawns and the
-- one viewpoint the report is about. Only the first world gets a camera: the
-- client renders the world it was given first and the second exists to be looked
-- into.
if not IS_SECOND then
	local view = assert(
		assert(game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")):FindFirstChild("DemoCamera"),
		"the demo camera companion is missing"
	)
	view:SetAttribute("Name", "Viewer")
	view:SetAttribute("FieldOfView", 70)
	view:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 5, 16), Vector3.new(0, 4, 0)))
end

print("cross-world doorway: this is '" .. THIS_WORLD .. "', the doorway leads to '" .. DESTINATION .. "'")
