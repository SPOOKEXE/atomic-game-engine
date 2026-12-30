--!strict
-- The camera of Rings.luau. With `Stage` set to false there is no film: a client on its own circles
-- the blocks by itself, and one that joined a server gets a view of them, as its body has no floor
-- to stand on.
local v = Vector3.new

local tour = script:FindFirstChild("DemoTour")
if tour ~= nil then
	(require(tour) :: any).Show(script, {
		{
			Name = "Cyclone",
			Seconds = 14,
			Eye = { v(-5, -4, 17.4), v(7, -2, 17), v(16, 2, 9) },
			Aim = { v(0, 0.5, 0) },
			FieldOfView = 74,
		},
		{
			Name = "Down the well",
			Seconds = 9,
			Eye = { v(5.5, 13, 5.5), v(1.5, 12.5, 1), v(0.7, 9, 0.5) },
			Aim = { v(0, -4, 0), v(0, -20, 0) },
			FieldOfView = 74,
		},
		{
			Name = "The floor",
			Seconds = 9,
			Eye = { v(-15, -6.2, 8), v(-8, -6.4, 14) },
			Aim = { v(0, -3.5, 0) },
			FieldOfView = 62,
		},
	}, { Name = "RingsCamera" })
elseif game:GetService("RunService"):IsReplica() then
	local camera = Instance.new("Camera")
	camera.Name = "RingsCamera"
	camera.CFrame = CFrame.lookAt(v(0, 11, 24), v(0, -1, 0))
	camera.FieldOfView = 60
	camera.CameraSubject = nil
	camera.Parent = workspace
	workspace.CurrentCamera = camera
	camera.CameraType = Enum.CameraType.Scriptable
end
