--!strict
-- The set of shots 8 and 9: the avionics wall over the machine hall, and the cryo bay. Two rooms
-- that do not see each other, 40 m apart along X.
local Cryo = require(script.Cryo)
local Types = require(script.Parent.DerelictShow.Types)

local v = Vector3.new
local X = Cryo.X

-- A person whose hips are at `at` and who looks towards `towards`.
local function stand(at: Vector3, towards: Vector3): CFrame
	return CFrame.lookAt(at, at + towards)
end

-- The clips know by themselves where a hand or a light goes; this tells them where this set has
-- those things. A film with the plain grey figure does without.
local function places(origin: CFrame)
	local folder = script.Parent:FindFirstChild("DerelictAstronaut")
	if folder == nil then
		return
	end
	local Astronaut = (require :: any)(folder)
	Astronaut.Places("TorchWalk", {
		Pod = origin * Cryo.Pod(1, 4) * CFrame.new(0, 1.25, 0.05),
		Door = origin * CFrame.new(X + 0.1, 1.2, -10.4),
	})
end

local BAYS: Types.SetModule = {
	Name = "Bays",
	Build = function(parent: Instance, origin: CFrame)
		Cryo.Build(parent, origin)
		places(origin)
	end,
	Step = function(shot: number, seconds: number)
		if shot == 9 then
			Cryo.Step(seconds)
		end
	end,
	Shots = {
		{
			Id = 9,
			Seconds = 6.7,
			Look = "Cryo",
			Keys = {
				{ At = 0, Eye = v(X - 0.55, 1.5, 2.3), Aim = v(X + 0.15, 1.12, -4), Fov = 52, Focus = 4 },
				{ At = 1, Eye = v(X - 0.5, 1.46, 0.5), Aim = v(X + 0.1, 1.12, -6), Fov = 52, Focus = 5 },
			},
			Cues = { { At = 0, Clip = "TorchWalk", From = stand(v(X + 0.05, 0.97, -0.6), v(0, 0, -1)), To = stand(v(X + 0.05, 0.97, -0.6 - 0.54 * 6.7), v(0, 0, -1)) } },
		},
	},
}

return BAYS
