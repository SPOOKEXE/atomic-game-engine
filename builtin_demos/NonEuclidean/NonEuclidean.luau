--!strict
-- Six impossible spaces: shorter and longer tunnels, four doors to three
-- rooms, a pillar with hidden rooms, an uphill shortcut and an expanded cell.
-- Each opening is one square wormhole doorway with a 1 mm throat, two-way,
-- in a clear physical doorway. A gate's +Z side faces the viewer, and the far
-- gate is turned half a lap so its +Z side faces into its room.

-- The exhibits stand in a row, and what each opens onto is built a long way off
-- - the illusion is that they are adjacent, and building them adjacent would let
-- one exhibit's lighting and geometry arrive at the edges of another.
local STAGE_STEP = 44

-- **A depth lane each, rather than one row of hidden spaces at a single
-- distance.** The exhibits stand 44 studs apart on the plain, but what they open
-- onto is up to 40 studs wide and offset up to 50 studs from its own exhibit, so
-- hidden spaces all built at one depth overlap: exhibit 3's third room stood
-- inside exhibit 4's first chamber, and exhibit 4's second stood inside exhibit
-- 6's first. A hole cannot show that as a mistake - it shows one room with
-- another room's wall standing through it, which reads as the *doorway* being
-- wrong rather than the layout. `away(n)` hands exhibit `n` a depth nothing else
-- uses, so an exhibit may be as wide as its trick needs.
local AWAY = 500
local LANE = 120
local function away(exhibit: number): number
	return AWAY + (exhibit - 1) * LANE
end

-- Clear of a baseplate's top face at y = 0: coplanar surfaces do not flicker in
-- this engine, they resolve stably to whichever one the draw order happens to
-- favour. `scripts/demos/zfight-scan.sh` holds the control for that.
local GROUND_LIFT = 0.01

local WHITE = Color3.new(0.92, 0.92, 0.94)
local FLOOR = Color3.fromRGB(96, 100, 110)
local HALF_TURN = CFrame.Angles(0, math.pi, 0)

local function block(name: string, cframe: CFrame, size: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = cframe
	part.Color = colour

	-- Not casters. Every exhibit is a box with an opening in it, and boxes
	-- shadowing their own interiors is a row of black holes.
	part.CastShadow = false
	part.Parent = workspace
	return part
end

-- Where a gate stands: an invisible, non-colliding marker the camera tour
-- reads its size and place from. The doorway is the wormhole `link` makes.
local function panel(name: string, cframe: CFrame, width: number, height: number): Part
	local marker = block(name, cframe, Vector3.new(width, height, 0.4), WHITE)
	marker.Transparency = 1
	marker.CanCollide = false
	return marker
end

-- The end you look in at: +Z towards the viewer, who is down +Z.
local function mouth(name: string, at: Vector3, width: number, height: number, yaw: number?): Part
	return panel(name, CFrame.new(at) * CFrame.Angles(0, yaw or 0, 0), width, height)
end

-- The end you come out of: +Z into the space, which every hidden space here
-- occupies down -Z from its own gate.
local function throat(name: string, at: Vector3, width: number, height: number): Part
	return panel(name, CFrame.new(at) * HALF_TURN, width, height)
end

local holes = 0
local entrances: { Part } = {}

local function entrance(gate: Part)
	table.insert(entrances, gate)
	gate:SetAttribute("DemoTourEntranceIndex", #entrances)
end

-- One two-way doorway from `from` to `to`: mouth A at `from`, mouth B at `to`
-- turned half a lap, so a walker heading into `from`'s +Z face leaves `to`'s
-- +Z face heading into its room, and walks back out the same way.
local function link(from: Part, to: Part, name: string)
	local near = Instance.new("Wormhole")
	near.Name = name
	near.CFrame = from.CFrame
	near.Shape = Enum.WormholeShape.Box
	near.Size = Vector3.new(from.Size.X / 2, from.Size.Y / 2, 0.05)
	near.Depth = 0.001
	near.Softness = 0.001
	near.Parent = workspace
	local far = Instance.new("Wormhole")
	far.Name = name .. "Return"
	far.CFrame = to.CFrame * HALF_TURN
	far.Parent = workspace
	near.Destination = far
	holes += 1
	entrance(from)
	entrance(to)
end

type DoorOpening = { Across: number, Width: number, Height: number }

-- Solid posts and lintels leave the whole walking aperture clear.
local function wallWithDoors(
	name: string,
	frame: CFrame,
	width: number,
	height: number,
	doors: { DoorOpening }
)
	local left = -width / 2
	for index, door in doors do
		local begin = door.Across - door.Width / 2
		local finish = door.Across + door.Width / 2
		if begin > left then
			block(
				name .. "Post" .. index,
				frame * CFrame.new((left + begin) / 2, 0, 0),
				Vector3.new(begin - left, height, 0.5),
				FLOOR
			)
		end
		if door.Height < height then
			block(
				name .. "Lintel" .. index,
				frame * CFrame.new(door.Across, door.Height / 2, 0),
				Vector3.new(door.Width, height - door.Height, 0.5),
				FLOOR
			)
		end
		left = finish
	end
	if left < width / 2 then
		block(
			name .. "PostEnd",
			frame * CFrame.new((left + width / 2) / 2, 0, 0),
			Vector3.new(width / 2 - left, height, 0.5),
			FLOOR
		)
	end
end

-- A box with its +Z side left out, so a hole can open onto it. Returns the
-- middle of the missing side, which is where that hole's far gate goes.
local function chamber(
	name: string,
	origin: Vector3,
	span: number,
	height: number,
	colour: Color3,
	rearOpening: DoorOpening?
): Vector3
	local half = span / 2
	local mid = Vector3.new(0, height / 2, 0)

	block(
		name .. "Floor",
		CFrame.new(origin + Vector3.new(0, -0.25 + GROUND_LIFT, 0)),
		Vector3.new(span, 0.5, span),
		colour
	)
	block(name .. "Ceiling", CFrame.new(origin + Vector3.new(0, height, 0)), Vector3.new(span, 0.5, span), colour)
	local rear = CFrame.new(origin + mid - Vector3.new(0, 0, half))
	if rearOpening then
		wallWithDoors(name .. "Far", rear, span, height, { rearOpening })
	else
		block(name .. "Far", rear, Vector3.new(span, height, 0.5), WHITE)
	end
	block(name .. "Left", CFrame.new(origin + mid - Vector3.new(half, 0, 0)), Vector3.new(0.5, height, span), WHITE)
	block(name .. "Right", CFrame.new(origin + mid + Vector3.new(half, 0, 0)), Vector3.new(0.5, height, span), WHITE)

	return origin + mid + Vector3.new(0, 0, half)
end

-- Something with a shape in a space, so one is told from another through a hole
-- by more than the colour of its floor.
local function marker(name: string, at: Vector3, colour: Color3): Part
	return block(name, CFrame.new(at + Vector3.new(0, 2.5, 0)), Vector3.new(2, 5, 2), colour)
end

-- The ground the row stands on.
--
-- **Only under the exhibits, not under what they lead to.** A plate that reached
-- the hidden spaces would be a floor stretching between places the scene claims
-- are adjacent, and it would be visible through every hole as a grey band under
-- a room that is supposed to be somewhere else.
block(
	"Baseplate",
	CFrame.new(Vector3.new(STAGE_STEP * 2.5, -0.4, -14)),
	Vector3.new(STAGE_STEP * 6 + 40, 0.5, 70),
	Color3.fromRGB(58, 62, 70)
)

-- A straight passage down -Z with its far end capped. Returns nothing; the gate
-- is the caller's, because only the caller knows which end is which.
local function passage(name: string, from: Vector3, length: number, cap: Color3)
	local middle = from - Vector3.new(0, 0, length / 2)

	block(name .. "Left", CFrame.new(middle + Vector3.new(-3.2, 4, 0)), Vector3.new(0.5, 8, length), WHITE)
	block(name .. "Right", CFrame.new(middle + Vector3.new(3.2, 4, 0)), Vector3.new(0.5, 8, length), WHITE)
	block(name .. "Roof", CFrame.new(middle + Vector3.new(0, 8, 0)), Vector3.new(7, 0.5, length), FLOOR)
	block(
		name .. "Floor",
		CFrame.new(middle + Vector3.new(0, -0.25 + GROUND_LIFT, 0)),
		Vector3.new(7, 0.5, length),
		FLOOR
	)
	block(
		name .. "End",
		CFrame.new(from + Vector3.new(0, 4, -length - 0.2)),
		Vector3.new(7, 8, 0.5),
		cap
	)
end

-- --- 1. Shorter inside than out -------------------------------------------
--
-- **Thirty units of tunnel from the outside and eight from the inside.** The
-- mouth opens onto a short passage built elsewhere, so the far end arrives long
-- before the outside said it would. The shortest path between two points stopped
-- being a straight line.
do
	local at = Vector3.new(0, 0, 0)
	passage("LongShell", at, 30, FLOOR)

	local inside = at + Vector3.new(0, 0, -away(1))
	passage("ShortInside", inside, 8, Color3.fromRGB(210, 120, 90))
	marker("ShortInsideMarker", inside + Vector3.new(0, 0, -6), Color3.fromRGB(240, 180, 90))

	link(
		mouth("LongMouth", at + Vector3.new(0, 4, 0), 6, 8),
		throat("ShortInsideMouth", inside + Vector3.new(0, 4, 0), 6, 8),
		"IntoTheShortTunnel"
	)
end

-- --- 2. Longer inside than out --------------------------------------------
--
-- The same trick with its sign flipped, and the pair is why both are here: one
-- of them alone reads as a modelling mistake, and two of them read as a rule.
do
	local at = Vector3.new(STAGE_STEP, 0, 0)
	passage("ShortShell", at, 8, FLOOR)

	local inside = at + Vector3.new(0, 0, -away(2))
	passage("LongInside", inside, 60, Color3.fromRGB(90, 150, 210))

	-- Posts down its length, because a corridor with nothing in it gives the eye
	-- no way to judge how far the end is - which is the whole claim being made.
	for step = 1, 5 do
		marker(
			"LongInsidePost" .. step,
			inside + Vector3.new(if step % 2 == 0 then 2 else -2, 0, -step * 10),
			Color3.fromRGB(120, 200, 240)
		)
	end

	link(
		mouth("ShortMouth", at + Vector3.new(0, 4, 0), 6, 8),
		throat("LongInsideMouth", inside + Vector3.new(0, 4, 0), 6, 8),
		"IntoTheLongTunnel"
	)
end

-- --- 3. The house with a room that is not there ---------------------------
--
-- **Three rooms behind four doors.** Each door opens onto the next room round
-- and the fourth opens onto the first, so a viewer counting doors counts four
-- rooms and a viewer counting rooms finds three. The demo this is taken from
-- reports that nobody notices unless told, which is the interesting part: the
-- contradiction is in the bookkeeping and there is nothing to see.
do
	local at = Vector3.new(STAGE_STEP * 2, 0, 0)
	local tints = {
		Color3.fromRGB(200, 80, 80),
		Color3.fromRGB(90, 190, 110),
		Color3.fromRGB(90, 130, 220),
	}

	local rooms: { Vector3 } = {}
	for index = 1, 3 do
		local origin = at + Vector3.new((index - 2) * 30, 0, -away(3))
		local opening = chamber("House" .. index, origin, 18, 8, tints[index])
		marker("HouseMarker" .. index, origin, tints[index])
		rooms[index] = opening + Vector3.new(0, 0, 0.3)
	end

	wallWithDoors("HouseFacade", CFrame.new(at + Vector3.new(0, 4, 0)), 30, 8, {
		{ Across = -9.75, Width = 5, Height = 8 },
		{ Across = -3.25, Width = 5, Height = 8 },
		{ Across = 3.25, Width = 5, Height = 8 },
		{ Across = 9.75, Width = 5, Height = 8 },
	})

	for index = 1, 4 do
		-- Doors one and four share a room but have distinct return entrances.
		-- Coincident return mouths would make the exit depend on iteration order.
		local room = ((index - 1) % 3) + 1
		local across = if index == 1 then -4.5 elseif index == 4 then 4.5 else 0
		link(
			mouth("HouseDoor" .. index, at + Vector3.new((index - 2.5) * 6.5, 4, 0.4), 5, 8),
			throat("HouseWay" .. index, rooms[room] + Vector3.new(across, 0, 0), 5, 8),
			"HouseDoor" .. index .. "Way"
		)
	end
end

-- --- 4. The pillar with no end --------------------------------------------
--
-- Each side leads into a different room. Their rear openings connect, so a
-- walk around the shaft includes both hidden rooms on every lap.
do
	local at = Vector3.new(STAGE_STEP * 3, 0, 0)

	block("PillarFloor", CFrame.new(at + Vector3.new(0, -0.25 + GROUND_LIFT, -6)), Vector3.new(24, 0.5, 16), FLOOR)
	block("PillarShaft", CFrame.new(at + Vector3.new(0, 5, -8)), Vector3.new(4, 10, 4), Color3.fromRGB(150, 140, 120))
	wallWithDoors("PillarBack", CFrame.new(at + Vector3.new(0, 4, -13)), 24, 8, {
		{ Across = -6, Width = 6, Height = 8 },
		{ Across = 6, Width = 6, Height = 8 },
	})

	local hues = {Color3.fromRGB(230, 150, 60), Color3.fromRGB(70, 200, 190)}
	local loops: { Part } = {}
	for index = 1, 2 do
		local origin = at + Vector3.new((index - 1.5) * 44, 0, -away(4))
		local opening = chamber(
			"Turn" .. index,
			origin,
			16,
			9,
			hues[index],
			{ Across = 0, Width = 6, Height = 8 }
		)
		marker("TurnMarker" .. index, origin + Vector3.new(4, 0, 0), hues[index])
		loops[index] = mouth("TurnLoop" .. index, origin + Vector3.new(0, 4, -7.7), 6, 8)

		link(
			mouth("PillarWay" .. index, at + Vector3.new((index - 1.5) * 12, 4, -12.6), 6, 8),
			throat("TurnWay" .. index, opening + Vector3.new(0, -0.5, 0.3), 6, 8),
			"AroundThePillar" .. index
		)
	end
	link(loops[1], loops[2], "PillarLoop")
end

-- --- 5. Uphill both ways --------------------------------------------------
--
-- **A slope climbed by going down.** The mouth is at the bottom of the hill and
-- what it opens onto is the top, so the shortest way up is down. There is no
-- gradient in this at all: the two ends of one hole are at different heights,
-- which a rigid map allows and a single space does not.
do
	local at = Vector3.new(STAGE_STEP * 4, 0, 0)

	-- The hill as steps, because a ramp wants a mesh and steps want nothing.
	for step = 1, 8 do
		block(
			"HillStep" .. step,
			CFrame.new(at + Vector3.new(0, step * 0.9 - 0.45, -6 - step * 2)),
			Vector3.new(16, step * 1.8, 2),
			Color3.fromRGB(110, 140, 100)
		)
	end

	wallWithDoors("HillMouthWall", CFrame.new(at + Vector3.new(0, 3, -4)), 16, 6, {
		{ Across = 0, Width = 5, Height = 6 },
	})

	local top = at + Vector3.new(0, 14.4, -away(5))
	block(
		"HillTopFloor",
		CFrame.new(top + Vector3.new(0, -0.25 + GROUND_LIFT, -8)),
		Vector3.new(16, 0.5, 16),
		Color3.fromRGB(110, 140, 100)
	)
	block("HillTopFar", CFrame.new(top + Vector3.new(0, 3, -16.2)), Vector3.new(16, 6, 0.5), WHITE)
	marker("HillTopMarker", top + Vector3.new(0, 0, -10), Color3.fromRGB(240, 230, 140))

	link(
		mouth("HillMouth", at + Vector3.new(0, 3, -3.6), 5, 6),
		throat("HillTopMouth", top + Vector3.new(0, 3, 0), 5, 6),
		"UphillBothWays"
	)
end

-- --- 6. Four times the volume, in one room --------------------------------
--
-- **The case the demo ends on and the one with a use.** A room you can pace out
-- is twenty across; its three built walls open onto three parts of a space four
-- times larger. For room-scale VR that is the whole problem: the play area stays
-- the size of the room and the level does not.
--
-- Three holes rather than one, because a single wall opening onto a bigger room
-- is a window. Several, each showing a different part and each consistent with
-- the wall it is set in, is a room bigger than itself.
do
	local at = Vector3.new(STAGE_STEP * 5, 0, 0)

	block("CellFloor", CFrame.new(at + Vector3.new(0, -0.25 + GROUND_LIFT, -10)), Vector3.new(20, 0.5, 20), FLOOR)

	-- The fourth side is left out to look in through, which is this exhibit's
	-- compromise: somebody who could walk in would have four of them.
	local sides = {
		{Name = "Far", At = Vector3.new(0, 4, -19.8), Wall = Vector3.new(0, 4, -20.2), Yaw = 0},
		{Name = "Left", At = Vector3.new(-9.8, 4, -10), Wall = Vector3.new(-10.2, 4, -10), Yaw = math.pi / 2},
		{Name = "Right", At = Vector3.new(9.8, 4, -10), Wall = Vector3.new(10.2, 4, -10), Yaw = -math.pi / 2},
	}

	local part = 0
	for _, side in sides do
		wallWithDoors(
			"Cell" .. side.Name,
			CFrame.new(at + side.Wall) * CFrame.Angles(0, side.Yaw, 0),
			20,
			8,
			{ { Across = 0, Width = 18, Height = 8 } }
		)
		part += 1

		-- **Turned to face into the room.** A gate's +Z side is the one walked
		-- into, so a gate in the left-hand wall needs a quarter turn to face
		-- the inside.
		local looked = mouth("CellWay" .. side.Name, at + side.At, 18, 8, side.Yaw)

		local origin = at + Vector3.new((part - 2) * 50, 0, -away(6))
		local opening = chamber("Quarter" .. part, origin, 40, 10, Color3.fromRGB(60 + part * 25, 90, 150))
		for post = 1, 4 do
			marker(
				"QuarterPost" .. part .. "x" .. post,
				origin + Vector3.new((post - 2.5) * 9, 0, -6 - (post % 2) * 7),
				Color3.fromRGB(210, 200 - post * 25, 120)
			)
		end

		link(looked, throat("QuarterWay" .. part, opening + Vector3.new(0, -1, 0.3), 18, 8), "Quarter" .. part)
	end
end

-- Where a player stands, on the plate and in front of the row.
--
-- **Without one, `scene::FindSpawn` finds nothing and starts everybody at the
-- origin** - which here is the middle of exhibit 1's tunnel mouth, on
-- `LongMouth`'s own plane with the shell's walls three studs either side. In
-- front of the row rather than in it, because these are exhibits looked *at*:
-- from here the whole plate is ahead and every mouth is a walk away.
block(
	"SpawnLocation",
	CFrame.new(Vector3.new(STAGE_STEP * 2.5, 0.5, 14)),
	Vector3.new(12, 1, 12),
	Color3.fromRGB(40, 110, 200)
)

-- The server authors geometry and copied tour metadata; the companion owns the camera.
local templates = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(templates ~= nil, "the demo camera template folder is missing")
local demoCamera = templates:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "the demo camera companion is missing")
demoCamera:SetAttribute("Name", "Viewer")
demoCamera:SetAttribute("CFrame", CFrame.new(Vector3.new(0, 5, 16)))
demoCamera:SetAttribute("FieldOfView", 70)
demoCamera:SetAttribute("LastStage", STAGE_STEP * 5)
demoCamera:SetAttribute("EntranceCount", #entrances)

print(
	`non-euclidean: 6 exhibits, {holes} holes - shorter inside, longer inside, a room that is not there, a pillar with no end, a hill climbed downwards, and four times the volume in one room`
)

-- A sky, so open ground meets something instead of black, and each mouth's
-- cube shows it where it saw no geometry.
local sky = Instance.new("SkyboxCompute")
sky.Parent = game:GetService("Lighting")
