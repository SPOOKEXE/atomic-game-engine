--!strict
-- Splines, geometry nodes, mesh trackers and IK together.
--
--   an arm     four bones under a rig part; an IKHierarchyBoneController reaches
--              its tip for a ball that circles, bending toward a pole. Small
--              parts sit on each bone's resolved frame so the chain can be seen;
--              the ball turns green while the tip reaches it (GetTargetError)
--   a track    a closed Catmull-Rom Spline through eight posts, swept into a
--              tube by GeometryService, with a cart riding it at a steady speed
--              by arc length and turned along it by FrameAt
--   a tail     a SpringBoneController on a chain of five bones under a part
--              that sways side to side: the chain swings after it, sags and
--              settles, held within 35 degrees of straight at each joint
--   a tracker  a turning torus (a lathed circle) with a MeshTracker and
--              TrackSurface points scattered over it; a marker follows each,
--              riding the surface as the part turns, and a white marker reads
--              vertex 0 straight from GetVertexPosition with no tracked child
--
-- Run with `client --script examples/scripts/Rigging.luau`.

local RunService = game:GetService("RunService")

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(70, 1, 40)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Color = Color3.fromRGB(100, 104, 112)
floor.Parent = workspace

local function Marker(name: string, size: number, color: Color3): MeshPart
	local part = Instance.new("MeshPart")
	part.Name = name
	part.MeshId = "engine.Sphere"
	part.CollisionShape = Enum.ShapeKind.Sphere
	part.Anchored = true
	part.CanCollide = false
	part.Size = Vector3.new(size, size, size)
	part.Color = color
	part.Parent = workspace
	return part
end

-- The arm: a rig part and four bones up +Y, two units apart.
-- A SkinnedMeshPart, because bones resolve in the frame of the Skeleton above
-- them, and a plain Part has none.
local rig = Instance.new("SkinnedMeshPart")
rig.Name = "ArmRig"
rig.Anchored = true
rig.CanCollide = false
rig.Transparency = 1
rig.Position = Vector3.new(-20, 0.5, 0)
rig.Parent = workspace
local bones: { Bone } = {}
local knuckles = {}
local parent: Instance = rig
for i = 1, 4 do
	local bone = Instance.new("Bone")
	bone.Name = `ArmBone{i}`
	bone.RestCFrame = CFrame.new(0, if i == 1 then 0 else 2, 0)
	bone.Parent = parent
	parent = bone
	table.insert(bones, bone)
	table.insert(knuckles, Marker(`Knuckle{i}`, 0.6, Color3.fromRGB(240, 240, 240)))
end
local target = Marker("ArmTarget", 0.8, Color3.fromRGB(230, 60, 60))
local pole = Marker("ArmPole", 0.4, Color3.fromRGB(60, 60, 230))
pole.Position = Vector3.new(-20, 4, -6)
local arm = Instance.new("IKHierarchyBoneController")
arm.Name = "Arm"
arm.RootBone = bones[1]
arm.Target = target
arm.Pole = pole
arm.Solver = Enum.IKSolver.Fabrik
-- Solved by hand below, so the knuckles read the frame just solved.
arm.AutoTick = false
arm.Parent = workspace

-- The tail: five bones up +Y under a swaying rig, swung by a spring.
local tailRig = Instance.new("SkinnedMeshPart")
tailRig.Name = "TailRig"
tailRig.Anchored = true
tailRig.CanCollide = false
tailRig.Transparency = 1
tailRig.Position = Vector3.new(-10, 1, 8)
tailRig.Parent = workspace
local tailBones: { Bone } = {}
local tailMarkers = {}
local tailParent: Instance = tailRig
for i = 1, 5 do
	local bone = Instance.new("Bone")
	bone.Name = `TailBone{i}`
	bone.RestCFrame = CFrame.new(0, if i == 1 then 0 else 1.2, 0)
	bone.Parent = tailParent
	tailParent = bone
	table.insert(tailBones, bone)
	table.insert(tailMarkers, Marker(`TailBead{i}`, 0.45, Color3.fromRGB(120, 220, 160)))
end
local tail = Instance.new("SpringBoneController")
tail.Name = "Tail"
tail.RootBone = tailBones[1]
tail.Stiffness = 0.06
tail.Damping = 0.08
tail.AngleLimit = 35
tail.Parent = workspace

-- The track: a closed spline through eight posts, swept into a tube.
local points = {}
for i = 0, 7 do
	local a = i * math.pi / 4
	table.insert(points, Vector3.new(6 * math.cos(a), 2 + 1.5 * math.sin(a * 2), 6 * math.sin(a)))
end
local track = Spline.new(points, Enum.SplineKind.CatmullRom, true)
local tubeMesh = Instance.new("EditableMesh")
GeometryService:ApplyTo(GeometryService:Tube(track:Sample(96), 0.25, 10, true), tubeMesh)
local tube = Instance.new("MeshPart")
tube.Name = "Track"
tube.Anchored = true
tube.CanCollide = false
tube.MeshId = tubeMesh.ContentId
tube.Size = Vector3.new(12.5, 3.5, 12.5)
tube.Position = Vector3.new(0, 2, 0)
tube.Color = Color3.fromRGB(180, 140, 60)
tube.Parent = workspace
local cart = Instance.new("Part")
cart.Name = "Cart"
cart.Anchored = true
cart.CanCollide = false
cart.Size = Vector3.new(0.8, 0.5, 1.4)
cart.Color = Color3.fromRGB(40, 160, 200)
cart.Parent = workspace

-- The tracker: a torus from a lathed circle, turning, with scattered points.
local ring = {}
for i = 0, 15 do
	local a = i * math.pi / 8
	table.insert(ring, Vector3.new(3 + math.cos(a), math.sin(a), 0))
end
table.insert(ring, ring[1])
local torusMesh = Instance.new("EditableMesh")
GeometryService:ApplyTo(GeometryService:Weld(GeometryService:Lathe(ring, 32), 1e-4), torusMesh)
local torus = Instance.new("MeshPart")
torus.Name = "Torus"
torus.Anchored = true
torus.CanCollide = false
torus.MeshId = torusMesh.ContentId
torus.Size = Vector3.new(8, 2, 8)
torus.Position = Vector3.new(20, 4, 0)
torus.Color = Color3.fromRGB(150, 110, 200)
torus.Parent = workspace
local tracker = Instance.new("MeshTracker")
tracker.Name = "TorusTracker"
tracker.Mesh = torus
tracker.TrackColors = false
tracker.Parent = workspace
local tracked = tracker:TrackSurface(24, 3)
local riders = {}
for i in tracked do
	table.insert(riders, Marker(`Rider{i}`, 0.35, Color3.fromRGB(255, 220, 80)))
end

local vertexMarker = Marker("VertexZero", 0.4, Color3.fromRGB(255, 255, 255))

local elapsed = 0
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt

	target.Position = Vector3.new(-20 + 3.5 * math.cos(elapsed), 4 + 1.5 * math.sin(elapsed * 1.3), 3.5 * math.sin(elapsed))
	arm:Solve()
	local reached = (arm:GetTargetError() or math.huge) <= 0.1
	target.Color = if reached then Color3.fromRGB(60, 220, 90) else Color3.fromRGB(230, 60, 60)
	for i, bone in bones do
		knuckles[i].Position = (bone :: any).TransformedWorldCFrame.Position
	end

	-- Six units a second along the track, whatever its curvature.
	local distance = (elapsed * 6) % track.Length
	local frame = track:FrameAt(track:ParameterAtDistance(distance))
	-- The spline's points are world positions, so its frames are too.
	cart.CFrame = frame * CFrame.new(0, 0.5, 0)

	torus.CFrame = CFrame.new(20, 4, 0) * CFrame.Angles(elapsed * 0.4, elapsed * 0.7, 0)
	tailRig.Position = Vector3.new(-10 + 3 * math.sin(elapsed * 1.7), 1, 8)
	for i, bone in tailBones do
		tailMarkers[i].Position = (bone :: any).TransformedWorldCFrame.Position
	end
	for i, point in tracked do
		riders[i].Position = (point :: any).Position + (point :: any).Normal * 0.2
	end
	vertexMarker.Position = tracker:GetVertexPosition(0) or vertexMarker.Position
end)
