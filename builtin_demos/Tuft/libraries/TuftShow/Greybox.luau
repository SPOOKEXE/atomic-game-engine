--!strict
-- The plainest set there can be: what the film shows while no other set is there, and a pattern to start
-- a new one from. Copy it to `libraries/TuftSet<Name>/init.luau` and change the paths of the requires to
-- `script.Parent.TuftShow`.

local Types = require(script.Parent.Types)

local GREEN, GREY, BROWN = Color3.fromRGB(86, 116, 62), Color3.fromRGB(132, 134, 130), Color3.fromRGB(110, 84, 58)

-- Boxes that swing, kept for `Step`.
local swinging: { { Part: BasePart, Rest: CFrame } } = {}

local function build(parent: Instance, origin: CFrame)
	local function box(name: string, size: Vector3, at: CFrame, color: Color3): BasePart
		local part = Instance.new("Part")
		part.Name = name
		part.Size = size
		part.CFrame = origin * at
		part.Color = color
		part.Anchored = true
		part.CanCollide = false
		part.Parent = parent
		return part
	end
	box("Ground", Vector3.new(80, 1, 80), CFrame.new(0, -0.5, 0), GREEN)
	box("Step", Vector3.new(3, 0.8, 3), CFrame.new(2.5, 0.4, -14), GREY)
	for index = 1, 14 do
		local round = index * 2.399
		local away = 8 + index * 1.7
		box(`Tree {index}`, Vector3.new(0.9, 12, 0.9), CFrame.new(math.cos(round) * away, 6, -8 + math.sin(round) * away), BROWN)
	end
	for index = 0, 3 do
		local rest = origin * CFrame.new(-3 + index * 2, 3.4, -11)
		table.insert(swinging, { Part = box("Lantern", Vector3.new(0.3, 0.4, 0.3), CFrame.new(-3 + index * 2, 3.4, -11), GREY), Rest = rest })
	end
end

local function step(_shot: number, seconds: number)
	for index, one in swinging do
		one.Part.CFrame = one.Rest * CFrame.Angles(0, 0, 0.3 * math.sin(seconds * 2 + index))
	end
end

local shots: { Types.Shot } = {
	-- A chase from behind that comes closer, then over the step.
	{
		Id = 1, Seconds = 4, Look = "Plain", Follow = 0.85, Wear = { "Backpack" },
		Keys = {
			{ At = 0, Eye = Vector3.new(1.2, 1.5, 7), Aim = Vector3.new(0, 0.7, 2), Fov = 46, Focus = 4 },
			{ At = 0.6, Eye = Vector3.new(-0.6, 1.1, 6), Aim = Vector3.new(0.3, 0.7, 1.5), Fov = 42, Focus = 3.4 },
			{ At = 1, Eye = Vector3.new(-1.6, 1.3, 5.6), Aim = Vector3.new(0.5, 0.9, 1), Fov = 40, Focus = 3.8 },
		},
		Cues = {
			{ At = 0, Clip = "Run", Seconds = 3.1, Path = { CFrame.new(0, 0, 3), CFrame.new(-0.8, 0, -2), CFrame.new(0.6, 0, -8), CFrame.new(2.2, 0, -11.6) } },
			{ At = 3.1, Clip = "Jump", Seconds = 0.55, Path = { CFrame.new(2.2, 0, -11.6), CFrame.new(2.35, 1.35, -12.8), CFrame.new(2.5, 0.8, -14) } },
			{ At = 3.65, Clip = "Land", Seconds = 0.35, Path = { CFrame.new(2.5, 0.8, -14) } },
		},
	},
	-- From the front, half round.
	{
		Id = 2, Seconds = 3, Look = "Plain", Wear = { "Backpack" },
		Keys = {
			{ At = 0, Eye = Vector3.new(4.2, 1.5, -17), Aim = Vector3.new(2.5, 1.4, -14), Fov = 38, Focus = 3.4 },
			{ At = 1, Eye = Vector3.new(1.2, 1.7, -16.8), Aim = Vector3.new(2.5, 1.4, -14), Fov = 32, Focus = 3.1 },
		},
		Cues = {
			{ At = 0, Clip = "Idle", Seconds = 1, Path = { CFrame.new(2.5, 0.8, -14) } },
			{ At = 1, Clip = "Wave", Seconds = 2, Path = { CFrame.new(2.5, 0.8, -14) }, Face = "Happy", LookAt = "Camera" },
		},
	},
	-- The name and the end.
	{
		Id = 18, Seconds = 6, Look = "ValleySunset", Title = 1.2, Wear = { "Backpack" },
		Keys = {
			{ At = 0, Eye = Vector3.new(2.5, 1.9, -9.5), Aim = Vector3.new(2.5, 1.9, -14), Fov = 40, Focus = 4.6 },
			{ At = 1, Eye = Vector3.new(2, 2.1, -9), Aim = Vector3.new(2.5, 2, -14), Fov = 40, Focus = 5 },
		},
		Cues = { { At = 0, Clip = "Sit", Seconds = 6, Path = { CFrame.new(2.5, 0.8, -14) } } },
	},
}

return { Name = "Greybox", Build = build, Shots = shots, Step = step } :: Types.SetModule
