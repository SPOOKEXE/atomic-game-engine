--!strict
-- MeshCloth: any part's mesh hung as cloth.
--
--   a flag    the built-in plane split four times, held along one edge to a
--             pole by ClothPins and blown by a gusting wind
--   a sheet   a plane dropped over a ball; MeshCloth.Body names the ball so
--             the sheet stays outside its surface, and Friction 1 keeps it
--             from sliding off. Every six seconds a hand grabs the vertex
--             nearest a corner (FindNearestVertex, PinVertex), drags it up
--             and round with PlaceVertex for two seconds, then lets go
--   a sleeve  a tube from GeometryService drawn as its own EditableMesh and
--             deformed in place, pinned round one end to a hoop, the free
--             end lifted and flapped by a side wind
--
-- Run with `client --script examples/scripts/MeshCloths.luau`.

local RunService = game:GetService("RunService")

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(60, 1, 30)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Color = Color3.fromRGB(105, 110, 120)
floor.Parent = workspace

local function Post(name: string, position: Vector3, size: Vector3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = position
	part.Color = Color3.fromRGB(70, 70, 75)
	part.Parent = workspace
	return part
end

-- The flag: a 6 by 4 plane stood upright beside its pole.
local FLAG = Vector3.new(-14, 8, 0)
Post("Pole", Vector3.new(-17.2, 5, 0), Vector3.new(0.4, 10, 0.4))
local flag = Instance.new("MeshPart")
flag.Name = "Flag"
flag.MeshId = "engine.Plane"
flag.Anchored = true
flag.CanCollide = false
flag.Size = Vector3.new(6, 0.1, 4)
flag.CFrame = CFrame.new(FLAG) * CFrame.Angles(math.pi / 2, 0, 0)
flag.Color = Color3.fromRGB(40, 90, 200)
flag.Parent = workspace
local flagCloth = Instance.new("MeshCloth")
flagCloth.Name = "FlagCloth"
flagCloth.Resolution = 4
flagCloth.Rigidity = 0.1
flagCloth.WindDrag = 0.6
flagCloth.Parent = flag
-- Pins down the plane's -X edge, in the part's frame and studs.
for k = 0, 8 do
	local pin = Instance.new("ClothPin")
	pin.Name = `FlagPin{k}`
	pin.Center = Vector3.new(-3, 0, -2 + k / 2)
	pin.Radius = 0.35
	pin.Parent = flagCloth
end

-- The sheet over the ball.
local ball = Instance.new("MeshPart")
ball.Name = "Ball"
ball.MeshId = "engine.Sphere"
ball.CollisionShape = Enum.ShapeKind.Sphere
ball.Anchored = true
ball.Size = Vector3.new(4, 4, 4)
ball.Position = Vector3.new(0, 2, 0)
ball.Color = Color3.fromRGB(230, 200, 90)
ball.Parent = workspace
local sheet = Instance.new("MeshPart")
sheet.Name = "Sheet"
sheet.MeshId = "engine.Plane"
sheet.Anchored = true
sheet.CanCollide = false
sheet.Size = Vector3.new(7, 0.1, 7)
sheet.Position = Vector3.new(0, 4.4, 0)
sheet.Color = Color3.fromRGB(235, 235, 245)
sheet.Parent = workspace
local sheetCloth = Instance.new("MeshCloth")
sheetCloth.Name = "SheetCloth"
sheetCloth.Resolution = 4
sheetCloth.Body = ball
sheetCloth.Friction = 1
sheetCloth.Thickness = 0.05
sheetCloth.Parent = sheet

-- The sleeve: a tube along X, pinned round its -X end to a hoop.
local SLEEVE = Vector3.new(14, 6, 0)
local path = {}
for i = 0, 10 do
	table.insert(path, Vector3.new(-2.5 + i / 2, 0, 0))
end
local sleeveMesh = Instance.new("EditableMesh")
sleeveMesh.Name = "SleeveMesh"
GeometryService:ApplyTo(GeometryService:Tube(path, 0.8, 12), sleeveMesh)
local sleeve = Instance.new("MeshPart")
sleeve.Name = "Sleeve"
sleeve.Anchored = true
sleeve.CanCollide = false
sleeve.MeshId = sleeveMesh.ContentId
sleeve.Size = Vector3.new(5, 1.6, 1.6)
sleeve.Position = SLEEVE
sleeve.Color = Color3.fromRGB(200, 70, 90)
sleeve.Parent = workspace
sleeveMesh.Parent = sleeve
local sleeveCloth = Instance.new("MeshCloth")
sleeveCloth.Name = "SleeveCloth"
sleeveCloth.Rigidity = 0.3
sleeveCloth.WindDrag = 0.8
sleeveCloth.Parent = sleeve
local cuff = Instance.new("ClothPin")
cuff.Name = "Cuff"
cuff.Center = Vector3.new(-2.5, 0, 0)
cuff.Radius = 0.9
cuff.Parent = sleeveCloth
Post("Hoop", SLEEVE - Vector3.new(2.7, 0, 0), Vector3.new(0.2, 2, 2))
Post("HoopStand", Vector3.new(SLEEVE.X - 2.7, 2.5, 0), Vector3.new(0.3, 5, 0.3))

-- The hand that grabs the sheet.
local hand = Instance.new("MeshPart")
hand.Name = "Hand"
hand.MeshId = "engine.Sphere"
hand.Anchored = true
hand.CanCollide = false
hand.Size = Vector3.new(0.6, 0.6, 0.6)
hand.Position = Vector3.new(0, 10, 0)
hand.Color = Color3.fromRGB(200, 150, 120)
hand.Parent = workspace

local elapsed = 0
local held: number? = nil
local grabbedAt, grabStart = 0, Vector3.zero
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt
	-- Gusts on the flag, and a side wind that swells on the sleeve.
	flagCloth.Wind = Vector3.new(18 + 12 * math.sin(elapsed * 0.8), 0, 6 * math.sin(elapsed * 1.7))
	sleeveCloth.Wind = Vector3.new(30, 120 + 60 * math.sin(elapsed * 1.1), 40 * math.sin(elapsed * 2.3))

	local phase = elapsed % 6
	if held == nil and phase >= 3 and phase < 5 then
		local nearest = sheetCloth:FindNearestVertex(Vector3.new(3.5, 0, 3.5))
		if nearest then
			held = nearest.Vertex
			grabbedAt = elapsed
			-- Vertex ids count from 0; the deformed list from 1.
			grabStart = sheetCloth:GetDeformedVertices()[nearest.Vertex + 1] or Vector3.new(3.5, 1, 3.5)
			sheetCloth:PinVertex(nearest.Vertex, true)
		end
	end
	local vertex = held
	if vertex ~= nil then
		local t = elapsed - grabbedAt
		if t < 2 then
			-- Up four studs and a quarter turn round the ball.
			local a = t * math.pi / 4
			local r = Vector3.new(grabStart.X, 0, grabStart.Z)
			local turned = Vector3.new(r.X * math.cos(a) - r.Z * math.sin(a), 0, r.X * math.sin(a) + r.Z * math.cos(a))
			local at = turned + Vector3.new(0, grabStart.Y + 2 * t, 0)
			sheetCloth:PlaceVertex(vertex, at)
			hand.Position = at + Vector3.new(0, 0.4, 0)
		else
			sheetCloth:PinVertex(vertex, false)
			held = nil
			hand.Position = Vector3.new(0, 10, 0)
		end
	end
end)
