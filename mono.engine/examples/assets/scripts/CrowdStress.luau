--!strict
-- A plaza crowd: a few hundred R6 characters walking between waypoints under
-- bot leases, animated by the default `Animate`, colliding as capsules, and
-- tiered by distance from the nearest viewer (a player's character, or the
-- camera where nobody possesses one).
--
-- What it builds:
--   plaza      a 200 m floor with a fountain and four planters to walk round,
--              and a spawn at its south edge
--   crowd      `CrowdCount` characters (default 300) from
--              `CharacterService:CreateCharacter`, cycling through every
--              outfit preset, each driven by a `Bot` lease
--   skinned    every second character wears one shared skinned body: an
--              `EditableMesh` built here, skinned to the seven R6 bones, on a
--              `SkinnedMeshPart` worn as an accessory, with the rigid limbs
--              hidden. Its palette comes from the same tracks the limbs follow.
--
-- Each bot heads for a waypoint, picks another on arrival, and steers away
-- from neighbours closer than `SEPARATION` metres. Steering is refreshed for a
-- sixth of the crowd each heartbeat. The tier distances are set below; near
-- characters step every tick, far ones every second, fourth or (dormant)
-- eighth tick, and the client samples their poses at the same cadence.
--
-- Counts (characters, each tier, characters stepped and the last
-- `character.step` wall time) are shown on screen, printed every two seconds
-- and published as `Crowd*` workspace attributes.
--
-- Run it:
--
--     client --script CrowdStress.luau
--     just crowd-stress

local RunService = game:GetService("RunService")
if RunService:IsReplica() then
	return
end

local CharacterService = game:GetService("CharacterService")
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local StarterGui = game:GetService("StarterGui")

local authored = workspace:GetAttribute("CrowdCount")
local COUNT = if typeof(authored) == "number" and authored >= 0 then math.floor(authored) else 300
local PLAZA_HALF = 100
local SEPARATION = 3
local CELL = 4
local ARRIVAL = 3
local STEER_SLICES = 6
local VIEW = CFrame.lookAt(Vector3.new(0, 25, -70), Vector3.new(0, 0, 10))

CharacterService:SetFidelitySettings({ ReducedDistance = 40, CoarseDistance = 70, DormantDistance = 120 })

-- --- plaza ---------------------------------------------------------------------

local function block(name: string, size: Vector3, position: Vector3, colour: Color3): Part
	local object = Instance.new("Part")
	object.Name = name
	object.Size = size
	object.Position = position
	object.Color = colour
	object.Anchored = true
	object.Parent = workspace
	return object
end

block("Plaza", Vector3.new(PLAZA_HALF * 2 + 20, 1, PLAZA_HALF * 2 + 20), Vector3.new(0, -0.5, 0), Color3.fromRGB(150, 140, 125))
-- A joining player stands at the south edge, so the crowd spans every tier.
block("SpawnLocation", Vector3.new(6, 0.2, 6), Vector3.new(0, 0.1, -60), Color3.fromRGB(200, 190, 120))
block("Fountain", Vector3.new(10, 2, 10), Vector3.new(0, 1, 0), Color3.fromRGB(110, 130, 150))
local PLANTER_CORNERS: { Vector3 } = { Vector3.new(1, 0, 1), Vector3.new(-1, 0, 1), Vector3.new(1, 0, -1), Vector3.new(-1, 0, -1) }
for index, corner in PLANTER_CORNERS do
	block(`Planter {index}`, Vector3.new(6, 1.5, 6), corner * 45 + Vector3.new(0, 0.75, 0), Color3.fromRGB(90, 120, 70))
end

local random = Random.new(26)
local waypoints: { Vector3 } = {}
for _ = 1, 24 do
	table.insert(
		waypoints,
		Vector3.new(random:NextNumber(-PLAZA_HALF + 8, PLAZA_HALF - 8), 0, random:NextNumber(-PLAZA_HALF + 8, PLAZA_HALF - 8))
	)
end

-- --- the skinned body ----------------------------------------------------------

-- Palette slots follow the R6 bone order.
local BONES = { "Root", "Torso", "Head", "LeftShoulder", "RightShoulder", "LeftHip", "RightHip" }
local TORSO, HEAD, LEFT_SHOULDER, RIGHT_SHOULDER, LEFT_HIP, RIGHT_HIP = 1, 2, 3, 4, 5, 6

local SKIN = Color3.fromRGB(225, 190, 160)
local CLOTH = Color3.fromRGB(70, 110, 160)
local TROUSERS = Color3.fromRGB(60, 60, 70)

-- One rounded prism per segment, in the root's frame (feet at -2.5): its
-- centre, half size, the bone it follows, and the bone its top ring shares
-- half its weight with, so shoulders and hips bend smoothly.
type Segment = { Centre: Vector3, Half: Vector3, Bone: number, Blend: number?, Colour: Color3 }
local SEGMENTS: { Segment } = {
	{ Centre = Vector3.new(0, 2.05, 0), Half = Vector3.new(0.65, 0.5, 0.65), Bone = HEAD, Colour = SKIN },
	{ Centre = Vector3.new(0, 0.5, 0), Half = Vector3.new(0.95, 1, 0.5), Bone = TORSO, Colour = CLOTH },
	{ Centre = Vector3.new(-1.45, 0.5, 0), Half = Vector3.new(0.42, 1, 0.42), Bone = LEFT_SHOULDER, Blend = TORSO, Colour = SKIN },
	{ Centre = Vector3.new(1.45, 0.5, 0), Half = Vector3.new(0.42, 1, 0.42), Bone = RIGHT_SHOULDER, Blend = TORSO, Colour = SKIN },
	{ Centre = Vector3.new(-0.48, -1.5, 0), Half = Vector3.new(0.46, 1, 0.46), Bone = LEFT_HIP, Blend = TORSO, Colour = TROUSERS },
	{ Centre = Vector3.new(0.48, -1.5, 0), Half = Vector3.new(0.46, 1, 0.46), Bone = RIGHT_HIP, Blend = TORSO, Colour = TROUSERS },
}
local SIDES = 8

local function buildBody(): EditableMesh
	local vertices = {}
	local indices = {}
	local function vertex(position: Vector3, normal: Vector3, colour: Color3, bone: number, blend: number?, share: number)
		table.insert(vertices, {
			Position = position,
			Normal = normal,
			Color = colour,
			Joints = { bone, blend or bone, 0, 0 },
			Weights = { 1 - share, share, 0, 0 },
		})
		return #vertices - 1
	end
	for _, segment in SEGMENTS do
		local rings = {}
		-- Bottom ring, middle ring, top ring; only the top one blends.
		for ring, height in { -1, 0, 1 } do
			local share = if ring == 3 and segment.Blend ~= nil then 0.5 else 0
			local indicesOfRing = {}
			for side = 0, SIDES - 1 do
				local angle = side / SIDES * math.pi * 2
				local radial = Vector3.new(math.cos(angle), 0, math.sin(angle))
				-- Slightly narrower at the ends, so a limb reads as rounded.
				local taper = if ring == 2 then 1 else 0.88
				local offset = Vector3.new(radial.X * segment.Half.X * taper, height * segment.Half.Y, radial.Z * segment.Half.Z * taper)
				table.insert(indicesOfRing, vertex(segment.Centre + offset, radial, segment.Colour, segment.Bone, segment.Blend, share))
			end
			rings[ring] = indicesOfRing
		end
		for ring = 1, 2 do
			for side = 1, SIDES do
				local next = side % SIDES + 1
				local a, b = rings[ring][side], rings[ring][next]
				local c, d = rings[ring + 1][side], rings[ring + 1][next]
				table.insert(indices, a)
				table.insert(indices, c)
				table.insert(indices, b)
				table.insert(indices, b)
				table.insert(indices, c)
				table.insert(indices, d)
			end
		end
		-- Caps: a fan round a centre vertex at each end.
		for _, cap in { { Ring = 1, Height = -1 }, { Ring = 3, Height = 1 } } do
			local share = if cap.Ring == 3 and segment.Blend ~= nil then 0.5 else 0
			local normal = Vector3.new(0, cap.Height, 0)
			local centre = vertex(segment.Centre + normal * segment.Half.Y, normal, segment.Colour, segment.Bone, segment.Blend, share)
			for side = 1, SIDES do
				local next = side % SIDES + 1
				table.insert(indices, centre)
				if cap.Height > 0 then
					table.insert(indices, rings[cap.Ring][next])
					table.insert(indices, rings[cap.Ring][side])
				else
					table.insert(indices, rings[cap.Ring][side])
					table.insert(indices, rings[cap.Ring][next])
				end
			end
		end
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = "Crowd Body"
	mesh.Parent = ReplicatedStorage
	assert(mesh:SetGeometry(vertices, indices), "the crowd body mesh was refused")
	return mesh
end

local bodyMesh = buildBody()
-- Washes over the body's own colours, so skinned walkers are told apart.
local TINTS = {
	Color3.new(1, 1, 1),
	Color3.new(1, 0.85, 0.8),
	Color3.new(0.8, 0.9, 1),
	Color3.new(0.85, 1, 0.85),
	Color3.new(1, 0.95, 0.75),
}
local LIMBS = { "Head", "Torso", "Left Arm", "Right Arm", "Left Leg", "Right Leg" }

-- Moves the R6 bones under a skinned body worn on the root, so the one
-- skeleton the animator poses is the one the palette reads.
local function wearSkinnedBody(model: Model, tint: Color3)
	local root = model:FindFirstChild("HumanoidRootPart") :: BasePart
	local humanoid = model:FindFirstChildWhichIsA("Humanoid") :: Humanoid
	local animator = humanoid:FindFirstChildWhichIsA("Animator") :: Animator

	local accessory = Instance.new("Accessory")
	accessory.Name = "Skinned Body"
	local body = Instance.new("SkinnedMeshPart")
	body.Name = "Handle"
	body.MeshId = bodyMesh.ContentId
	body.RigId = "R6"
	-- The mesh's own bounds, so it is drawn at the size it was built.
	body.Size = Vector3.new(4, 5, 1.5)
	body.Color = tint
	body.Anchored = true
	body.CanCollide = false
	body.CanQuery = false
	body.CanTouch = false
	body.CFrame = root.CFrame
	body.Parent = accessory
	local handlePoint = Instance.new("Attachment")
	handlePoint.Name = "BodyAttachment"
	handlePoint.Parent = body
	local rootPoint = Instance.new("Attachment")
	rootPoint.Name = "BodyAttachment"
	rootPoint.Parent = root

	local rootBone = root:FindFirstChild("Root") :: Bone
	rootBone.Parent = body
	local torso = rootBone:FindFirstChild("Torso") :: Bone
	local bones: { Instance } = { rootBone, torso }
	for slot = HEAD + 1, #BONES do
		table.insert(bones, torso:FindFirstChild(BONES[slot]) :: Bone)
	end
	body:SetBones(bones)
	animator.Rig = body
	assert(humanoid:AddAccessory(accessory), "the skinned body did not fit")
	for _, name in LIMBS do
		(model:FindFirstChild(name) :: BasePart).Transparency = 1
	end
end

-- --- the crowd -----------------------------------------------------------------

type Walker = { Model: Model, Root: BasePart, Token: number, Target: Vector3 }
local walkers: { Walker } = {}
local outfits = CharacterService:GetOutfits()
local side = math.ceil(math.sqrt(COUNT))
local spacing = (PLAZA_HALF * 2 - 20) / math.max(side, 1)
local skinned = 0
for index = 1, COUNT do
	local column = (index - 1) % side
	local row = (index - 1) // side
	local at = Vector3.new(
		-PLAZA_HALF + 10 + (column + 0.5) * spacing,
		0,
		-PLAZA_HALF + 10 + (row + 0.5) * spacing
	)
	-- Keep the fountain clear.
	if at.Magnitude < 8 then
		at += Vector3.new(10, 0, 0)
	end
	local model = CharacterService:CreateCharacter({
		Name = `Walker {index}`,
		Outfit = outfits[(index - 1) % #outfits + 1],
		CFrame = CFrame.new(at),
	})
	local humanoid = model:FindFirstChildWhichIsA("Humanoid") :: Humanoid
	humanoid.WalkSpeed = random:NextNumber(4, 7)
	if index % 2 == 0 then
		wearSkinnedBody(model, TINTS[(index // 2) % #TINTS + 1])
		skinned += 1
	end
	local token = CharacterService:AcquireDriver(model, "Bot")
	assert(token ~= nil, "a fresh character takes a bot lease")
	table.insert(walkers, {
		Model = model,
		Root = model:FindFirstChild("HumanoidRootPart") :: BasePart,
		Token = token,
		Target = waypoints[random:NextInteger(1, #waypoints)],
	})
end

-- --- steering ------------------------------------------------------------------

local positions: { Vector3 } = {}
local grid: { [number]: { number } } = {}
local function cellKey(x: number, z: number): number
	return (x + 1024) * 4096 + (z + 1024)
end

local function rebuildGrid()
	table.clear(grid)
	for index, walker in walkers do
		local position = walker.Root.Position
		positions[index] = position
		local key = cellKey(position.X // CELL, position.Z // CELL)
		local cell = grid[key]
		if cell == nil then
			cell = {}
			grid[key] = cell
		end
		table.insert(cell, index)
	end
end

local function steer(index: number)
	local walker = walkers[index]
	local position = positions[index]
	local toward = Vector3.new(walker.Target.X - position.X, 0, walker.Target.Z - position.Z)
	if toward.Magnitude < ARRIVAL then
		walker.Target = waypoints[random:NextInteger(1, #waypoints)]
		toward = Vector3.new(walker.Target.X - position.X, 0, walker.Target.Z - position.Z)
	end
	local push = Vector3.zero
	local cx, cz = position.X // CELL, position.Z // CELL
	for dx = -1, 1 do
		for dz = -1, 1 do
			local cell = grid[cellKey(cx + dx, cz + dz)]
			if cell ~= nil then
				for _, other in cell do
					if other ~= index then
						local away = position - positions[other]
						away = Vector3.new(away.X, 0, away.Z)
						local distance = away.Magnitude
						if distance > 1e-3 and distance < SEPARATION then
							push += away.Unit * (1 - distance / SEPARATION)
						end
					end
				end
			end
		end
	end
	local direction = (if toward.Magnitude > 1e-3 then toward.Unit else Vector3.zero) + push * 1.5
	if direction.Magnitude > 1 then
		direction = direction.Unit
	end
	CharacterService:SetIntent(walker.Model, walker.Token, direction, false)
end

-- --- counts --------------------------------------------------------------------

local screen = Instance.new("ScreenGui")
screen.Name = "Crowd Counts"
local localPlayer = Players.LocalPlayer
local playerGui = if localPlayer then localPlayer:FindFirstChild("PlayerGui") else nil
screen.Parent = if playerGui then playerGui else StarterGui

local label = Instance.new("TextLabel")
label.Name = "Counts"
label.BackgroundColor3 = Color3.new(0, 0, 0)
label.BackgroundTransparency = 0
label.Position = UDim2.new(0, 12, 0, 12)
label.Size = UDim2.new(0, 560, 0, 24)
label.TextColor3 = Color3.new(1, 1, 1)
label.TextSize = 14
label.Parent = screen

local function refresh(log: boolean)
	local stats = CharacterService:GetStatistics()
	workspace:SetAttribute("CrowdCharacters", #walkers)
	workspace:SetAttribute("CrowdFull", stats.Full)
	workspace:SetAttribute("CrowdReduced", stats.Reduced)
	workspace:SetAttribute("CrowdCoarse", stats.Coarse)
	workspace:SetAttribute("CrowdDormant", stats.Dormant)
	local counts = `characters {#walkers} ({skinned} skinned)  full {stats.Full}  reduced {stats.Reduced}  coarse {stats.Coarse}  dormant {stats.Dormant}  stepped {stats.Stepped}`
	local timed = `{counts}  step {string.format("%.0f", stats.StepMicroseconds)} us`
	-- A server's label is world state, which a replay has to reproduce, so this
	-- machine's timing stays out of it.
	label.Text = if localPlayer then timed else counts
	if log then
		print(`crowd: {timed}`)
	end
end

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local eye = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if eye then
	eye:SetAttribute("Name", "CrowdCamera")
	eye:SetAttribute("FieldOfView", 60)
	eye:SetAttribute("CFrame", VIEW)
end
-- The camera is a viewer too, where the world has a local player.
-- Scriptable holds it there rather than orbiting.
local camera = workspace.CurrentCamera :: Camera?
if camera then
	camera.CameraType = Enum.CameraType.Scriptable
	camera.CFrame = VIEW
end

print(`crowd: {#walkers} characters on a {PLAZA_HALF * 2} m plaza, {skinned} wearing the skinned body`)

local slice = 0
local sinceRefresh = 0
local refreshes = 0
RunService.Heartbeat:Connect(function(delta: number)
	rebuildGrid()
	slice = (slice + 1) % STEER_SLICES
	for index = slice + 1, #walkers, STEER_SLICES do
		steer(index)
	end
	sinceRefresh += delta
	if sinceRefresh >= 1 then
		sinceRefresh = 0
		refreshes += 1
		refresh(refreshes % 2 == 0)
	end
end)
