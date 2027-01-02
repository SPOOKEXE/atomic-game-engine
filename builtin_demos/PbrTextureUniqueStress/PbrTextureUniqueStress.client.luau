--!strict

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

local nearPlaneZ = script:GetAttribute("NearPlaneZ")
if type(nearPlaneZ) == "number" then
	camera.NearPlaneZ = nearPlaneZ
end

local farPlaneZ = script:GetAttribute("FarPlaneZ")
if type(farPlaneZ) == "number" then
	camera.FarPlaneZ = farPlaneZ
end

local imageWidth = script:GetAttribute("ImageWidth")
if type(imageWidth) == "number" then
	camera.ImageWidth = imageWidth
end

local imageHeight = script:GetAttribute("ImageHeight")
if type(imageHeight) == "number" then
	camera.ImageHeight = imageHeight
end

camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera

local marker = Instance.new("ObjectValue", script)
marker.Name = "PublishedCamera"
marker.Value = camera

local TEXTURE_SIZE = 4096

local function NewTexture(index: number): EditableImage
	local image = Instance.new("EditableImage")
	image.Name = `UniquePbr4K_{index}`
	assert(image:Resize(TEXTURE_SIZE, TEXTURE_SIZE), `{image.Name} resize was refused`)

	-- A solid field is enough to make each content id and resident allocation
	-- unique. DrawRectangle keeps the benchmark's startup work in the engine's
	-- image path instead of spending the run in a Luau pixel loop.
	local red = 32 + (index * 47) % 192
	local green = 32 + (index * 83) % 192
	local blue = 32 + (index * 131) % 192
	assert(
		image:DrawRectangle(
			Vector2.new(0, 0),
			Vector2.new(TEXTURE_SIZE, TEXTURE_SIZE),
			Color3.fromRGB(red, green, blue)
		),
		`{image.Name} paint was refused`
	)
	return image
end

-- A Material with no shader leaves the part on the deferred PBR path, matching
-- the main PBR demo while making the colour map the only per-sphere variable.
local sphereCount = script:GetAttribute("SphereCount")
assert(type(sphereCount) == "number", "the scene did not say how many spheres it has")
for index = 1, sphereCount do
	local sphere = assert(workspace:WaitForChild(`UniquePbrSphere_{index}`, 30), "a sphere did not come")
	local material = Instance.new("Material")
	material.ColorMap = NewTexture(index).ContentId
	material.Parent = sphere
end

print(`pbr unique texture stress: {sphereCount} {TEXTURE_SIZE}x{TEXTURE_SIZE} images ready`)
