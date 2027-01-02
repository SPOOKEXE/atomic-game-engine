--!strict
-- Named viewport cameras and the optional capture eye belong to this viewer.
local function frameAttribute(name: string): CFrame
	local value = script:GetAttribute(name)
	assert(typeof(value) == "CFrame", "camera attribute must be a CFrame: " .. name)
	return value :: CFrame
end

local function makeCamera(name: string, frame: CFrame): Camera
	local camera = Instance.new("Camera", workspace)
	camera.Name = name
	camera.FieldOfView = 70
	camera.CFrame = frame
	camera.CameraSubject = nil
	local owned = Instance.new("ObjectValue", script)
	owned.Name = "PublishedCamera"
	owned.Value = camera
	return camera
end

local cameras: { [string]: Camera } = {}
if script:GetAttribute("NamedCameras") then
	for _, name in { "long-north", "long-south", "short-north", "short-south" } do
		cameras[name] = makeCamera(name, frameAttribute(name))
	end
end

local frame = script:GetAttribute("InitialFrame")
if frame ~= nil then
	assert(typeof(frame) == "CFrame", "tunnel view must be a CFrame")
	local which = script:GetAttribute("View")
	assert(type(which) == "string", "tunnel view name must be a string")
	local view = cameras[which]
	if view == nil then
		view = makeCamera("Viewer", frame :: CFrame)
	end
	workspace.CurrentCamera = view
	view.CameraType = Enum.CameraType.Scriptable
end

-- The film, for whoever asks for it. Shots that end at a doorway are followed by one that begins
-- behind it, so the camera walks through each tunnel as somebody on foot would.
local tour = script:FindFirstChild("DemoTour")
if frame == nil and tour ~= nil then
	local v = Vector3.new
	local function walk(name: string, x: number, y: number, from: number, to: number)
		return { Name = name, Seconds = math.abs(to - from) / 5, Eye = { v(x, y, from), v(x, y, to) }, Aim = { v(x, y - 1.2, -90) }, FieldOfView = 74 }
	end
	(require(tour) :: any).Show(script, {
		{
			Name = "Two tunnels",
			Seconds = 12,
			Eye = { v(-14, 13, 40), v(8, 10, 36), v(24, 8, 25) },
			Aim = { v(-14, 3, 0), v(4, 3, 0), v(14, 3, 0) },
			FieldOfView = 66,
		},
		walk("Into the long one", -20, 5.6, 29, 14.06),
		walk("Out of it", -20, 5.6, -14.06, -25),
		walk("Into the short one", 20, 5.6, 16, 1.06),
		walk("Inside it", 0, -34.4, 12.94, -12.94),
		walk("Out again", 20, 5.6, -1.06, -13),
	}, { Name = "TunnelsFilm", FarPlaneZ = 1000, Waits = true })
end
