--!strict
-- The RainYard companion: the station's camera, the splashes and wipes, and
-- the measures. `SurfaceWetness` state is the renderer's, so it is wetted and
-- read here, on the client. `RainYard.luau` publishes the view on this script,
-- and the clock, the rain rate and where the jet and pad touch on the
-- `RainYard` folder.

local RunService = game:GetService("RunService")

local frame = script:GetAttribute("CFrame")
if typeof(frame) ~= "CFrame" then
	return
end

local camera = Instance.new("Camera")
local name = script:GetAttribute("Name")
camera.Name = if type(name) == "string" then name else "Camera"
camera.CFrame = frame
local fieldOfView = script:GetAttribute("FieldOfView")
if type(fieldOfView) == "number" then
	camera.FieldOfView = fieldOfView
end
camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera

local marker = Instance.new("ObjectValue", script)
marker.Name = "PublishedCamera"
marker.Value = camera

local VIEW = script:GetAttribute("View")
local board = workspace:WaitForChild("RainYard")
-- Close-up views run their station: "ball" and "puddle" the yard, "shoe"
-- the sprinkler.
local CLOSE_UPS: { [string]: string } = { ball = "yard", puddle = "yard", shoe = "sprinkler" }
local STATION = CLOSE_UPS[VIEW :: string] or VIEW
local function Shown(station: string): boolean
	return STATION == station or STATION == "overview"
end

local YARD = Vector3.new(0, 0, 0)
local SPRINKLER = Vector3.new(40, 0, 0)
local WIPE = Vector3.new(70, 0, 0)
local MIRROR = Vector3.new(100, 0, 0)

type Reading = { Film: number, Soak: number, Drops: number, Covered: number, Readings: number }

local function WetnessOf(partName: string): SurfaceWetness?
	local part = workspace:FindFirstChild(partName)
	if part == nil then return nil end
	return part:FindFirstChild("Wetness") :: SurfaceWetness?
end

-- Readings are by UV: the stations are built-in shapes, whose meshes the
-- world does not hold for a closest-point search. A sphere's U runs round it
-- from +Z toward +X and its V from the top pole down; a plane's U runs along
-- +X and its V along -Z.
local function Read(partName: string, point: Vector2?): Reading
	local wetness = WetnessOf(partName)
	if wetness == nil then return { Film = 0, Soak = 0, Drops = 0, Covered = 0, Readings = 0 } end
	return wetness:GetWetness(point)
end

local function Format(value: number): string
	return string.format("%.3f", value)
end

local function Number(attribute: string): number
	local value = board:GetAttribute(attribute)
	return if type(value) == "number" then value else 0
end

-- Drops a square metre at a density, as `engine-raindrops.glsl` places them:
-- 0.55 of the 6 mm cells and 0.3 of the 16 mm cells at density 1.
local function DropsPerSquareMetre(density: number): number
	return density * (0.55 / (0.006 * 0.006) + 0.3 / (0.016 * 0.016))
end

-- Lagarde's standing water from the flood level read back and the map's
-- height there (`scene::PuddleWater`).
local function Water(flood: number, height: number): number
	return math.max(math.min(flood, 1 - height), math.clamp((flood - height) / 0.4, 0, 1))
end

local BALL_TOP = Vector2.new(0.5, 0.02)
local BALL_SIDE = Vector2.new(0.25, 0.5)

-- A point of the yard floor (24 by 16, round the yard's centre) in its UVs.
local function FloorUv(x: number, z: number): Vector2
	return Vector2.new(x / 24 + 0.5, 0.5 - z / 16)
end

-- What the yard has seen so far.
local yard = {
	WetAt = nil :: number?,
	StoppedAt = nil :: number?,
	DriedAt = nil :: number?,
	DropsFull = nil :: number?,
	DropsHalf = nil :: number?,
	PuddleFilled = nil :: number?,
	HoleFilled = nil :: number?,
	PuddleDried = nil :: number?,
	HoleDried = nil :: number?,
	ShelteredMax = 0,
}

local function ReportYard(clock: number, rate: number)
	if workspace:FindFirstChild("LeatherBall") == nil then return end
	local top = Read("LeatherBall", BALL_TOP)
	local side = Read("LeatherBall", BALL_SIDE)
	local sheltered = Read("ShelteredBall")
	local under = Read("YardFloor", FloorUv(-6, 2))
	local open = Read("YardFloor", FloorUv(6, -6))
	local hollowUv = board:GetAttribute("HollowUV") :: Vector2
	local holeUv = board:GetAttribute("HoleUV") :: Vector2
	local hollow = Read("YardFloor", hollowUv)
	local hole = Read("YardFloor", holeUv)
	local sheet = Read("CottonSheet")
	local capsule = Read("SkinCapsule")
	print(
		`yard t={math.floor(clock)} rate={rate} ballTop film={Format(top.Film)} drops={Format(top.Drops)} ballSide film={Format(side.Film)} sheltered film={Format(sheltered.Film)} floorUnderRoof film={Format(under.Film)} floorOpen film={Format(open.Film)} sheet film={Format(sheet.Film)} soak={Format(sheet.Soak)} capsule film={Format(capsule.Film)} readings={top.Readings}`
	)
	local hollowWater = Water(hollow.Soak, Number("HollowHeight"))
	local holeWater = Water(hole.Soak, Number("HoleHeight"))
	print(`yard puddle flood={Format(hollow.Soak)} water={Format(hollowWater)} hole flood={Format(hole.Soak)} water={Format(holeWater)}`)
	if top.Readings == 0 then return end
	yard.ShelteredMax = math.max(yard.ShelteredMax, under.Film, sheltered.Film)
	if yard.WetAt == nil and top.Film > 0.9 then yard.WetAt = clock end
	if rate == 0 and yard.StoppedAt == nil then yard.StoppedAt = clock end
	if yard.StoppedAt ~= nil and yard.DriedAt == nil and top.Film < 0.1 then yard.DriedAt = clock end
	if clock > 22 and clock < 30 then yard.DropsFull = top.Drops end
	if clock > 37 and clock < 40 then yard.DropsHalf = top.Drops end
	if yard.PuddleFilled == nil and hollowWater > 0.5 then yard.PuddleFilled = clock end
	if yard.HoleFilled == nil and holeWater > 0.5 then yard.HoleFilled = clock end
	if yard.StoppedAt ~= nil and yard.PuddleFilled ~= nil and yard.PuddleDried == nil and hollowWater < 0.5 then
		yard.PuddleDried = clock
	end
	if yard.StoppedAt ~= nil and yard.HoleFilled ~= nil and yard.HoleDried == nil and holeWater < 0.5 then
		yard.HoleDried = clock
	end
	if yard.DropsFull ~= nil and yard.DropsHalf ~= nil then
		local full, half = DropsPerSquareMetre(yard.DropsFull), DropsPerSquareMetre(yard.DropsHalf)
		print(`yard drops per m2 on the ball's top at 10 mm/h={math.floor(full)} at 5 mm/h={math.floor(half)} ratio={Format(full / math.max(half, 1))} (want 2 within 20%)`)
	end
	print(
		`yard checks: underRoof max film={Format(yard.ShelteredMax)} (want <0.01) ballTop>0.9 at {yard.WetAt or "-"} s (want <=20) stopped {yard.StoppedAt or "-"} dried {yard.DriedAt or "-"} (want within DryTime 120) puddle filled {yard.PuddleFilled or "-"} hole filled {yard.HoleFilled or "-"} puddle dried {yard.PuddleDried or "-"} hole dried {yard.HoleDried or "-"}`
	)
	local weights = {}
	for layer = 0, 3 do
		table.insert(weights, Format(math.clamp((rate / 10 - 0.25 * layer) * 4, 0, 1)))
	end
	print(`yard ripple layer weights at {rate} mm/h: {table.concat(weights, " ")}`)
	-- Which faces run: the projected-gravity share past the bead's threshold
	-- (`scene::RunningDropShare`), for the ball's faces from top to bottom.
	local faces = {}
	for _, degrees in { 0, 30, 45, 60, 75, 90 } do
		local slope = math.sin(math.rad(degrees))
		local threshold = 0.5 + 0.4 * 0.8
		table.insert(faces, `{degrees}deg:{slope > threshold and "runs" or "holds"}`)
	end
	print(`yard leather ball (Bead 0.8) faces: {table.concat(faces, " ")}`)
end

local function ReportSprinkler(clock: number)
	-- The jet runs along the sheet's centre line and over the shoe's top.
	local crossed = Read("SprinklerSheet", Vector2.new(0.5, 0.5))
	local missed = Read("SprinklerSheet", Vector2.new(0.5, 0.04))
	local shoeCrossed = Read("Shoe", BALL_TOP)
	local shoeMissed = Read("Shoe", Vector2.new(0.01, 0.5))
	print(
		`sprinkler t={math.floor(clock)} sheet crossed film={Format(crossed.Film)} soak={Format(crossed.Soak)} missed film={Format(missed.Film)} soak={Format(missed.Soak)} shoe crossed film={Format(shoeCrossed.Film)} drops={Format(shoeCrossed.Drops)} missed film={Format(shoeMissed.Film)} onlyCrossedWets={crossed.Film > 0.2 and missed.Film < 0.05}`
	)
end

local function ReportWipe(clock: number)
	-- The pad wipes over the top along X; beside is 45 degrees toward +Z.
	local band = Read("WipeBall", BALL_TOP)
	local beside = Read("WipeBall", Vector2.new(0.01, 0.25))
	local pad = Read("WipePad")
	print(
		`wipe t={math.floor(clock)} band film={Format(band.Film)} drops={Format(band.Drops)} beside film={Format(beside.Film)} pad film={Format(pad.Film)} soak={Format(pad.Soak)} bandDrier={band.Film < beside.Film * 0.5}`
	)
end

local function ReportMirror(clock: number)
	local floor = Read("MirrorFloor")
	print(`mirror t={math.floor(clock)} floor film={Format(floor.Film)}`)
end

local function ReportStorm(clock: number, rate: number)
	local film, parts = 0, 0
	for _, part in workspace:GetChildren() do
		local wetness = part:FindFirstChild("Wetness") :: SurfaceWetness?
		if wetness ~= nil then
			film += wetness:GetWetness().Film
			parts += 1
		end
	end
	print(`storm t={math.floor(clock)} rate={rate} wet parts={parts} meanFilm={Format(film / math.max(parts, 1))}`)
end

local wetOnce: { [string]: boolean } = {}
local lastReport = -2
RunService.Heartbeat:Connect(function()
	local clock = Number("Clock")
	local rate = Number("Rate")

	-- The jet splashes what it crosses.
	local hit = board:GetAttribute("JetHit")
	if typeof(hit) == "Vector3" then
		for _, partName in { "SprinklerSheet", "Shoe" } do
			local wetness = WetnessOf(partName)
			if wetness ~= nil then wetness:Splash(hit, 0.35, 0.25) end
		end
	end
	-- The wipe ball starts wet all over; the pad wipes it and soaks.
	local wipeBall = WetnessOf("WipeBall")
	if wipeBall ~= nil and not wetOnce.WipeBall then
		wetOnce.WipeBall = true
		wipeBall:Splash(WIPE + Vector3.new(0, 1.4, 0), 2.5, 1)
	end
	local contact = board:GetAttribute("PadContact")
	if wipeBall ~= nil and typeof(contact) == "Vector3" then
		wipeBall:Wipe(contact, 0.22)
		local pad = WetnessOf("WipePad")
		if pad ~= nil then pad:Splash(contact + Vector3.new(0, 0.05, 0), 0.4, 0.03) end
	end
	-- The mirror floor is wet throughout.
	local mirror = WetnessOf("MirrorFloor")
	if mirror ~= nil and not wetOnce.MirrorFloor then
		wetOnce.MirrorFloor = true
		mirror:Splash(MIRROR, 14, 1)
	end

	if clock - lastReport < 2 then return end
	lastReport = clock
	if Shown("yard") then ReportYard(clock, rate) end
	if Shown("sprinkler") then ReportSprinkler(clock) end
	if Shown("wipe") then ReportWipe(clock) end
	if Shown("mirror") then ReportMirror(clock) end
	if STATION == "storm" then ReportStorm(clock, rate) end
end)
