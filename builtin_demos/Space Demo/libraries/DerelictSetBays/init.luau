--!strict
-- The set of shots 8 and 9: the avionics wall over the machine hall, and the cryo bay. Two rooms
-- that do not see each other, 40 m apart along X.
local Avionics = require(script.Avionics)
local Cryo = require(script.Cryo)
local Drone = require(script.Drone)
local Frost = require(script.Frost)
local Hall = require(script.Hall)
local Kit = require(script.Parent.DerelictKit)
local Types = require(script.Parent.DerelictShow.Types)

local v = Vector3.new
local X = Cryo.X
-- Where the hips are while the module is pulled: 0.97 over the catwalk, facing the wall. They give
-- way as it comes, or the hand would end at the chest. Between these two places the arms reach the
-- handle and the brace all the way.
local PULL_FROM, PULL_TO = v(0.34, 0.97, -1.52), v(0.1, 0.97, -1.52)

-- A person whose hips are at `at` and who looks towards `towards`.
local function stand(at: Vector3, towards: Vector3): CFrame
	return CFrame.lookAt(at, at + towards)
end

-- The clips know by themselves where a hand or a light goes; this tells them where this set has
-- those things. A film with the plain grey figure does without, and the module comes out at the
-- same pace.
local pulled = function(seconds: number): number
	return 0.36 * math.clamp((seconds - 1.7) / 3.4, 0, 1) ^ 1.5
end
local function places(origin: CFrame)
	local folder = script.Parent:FindFirstChild("DerelictAstronaut")
	if folder == nil then
		return
	end
	-- A library that does not load costs the film its astronaut, not this set.
	local fine, Astronaut = pcall(require :: any, folder)
	if not fine then
		warn(`Derelict: the bays go without the astronaut's places: {Astronaut}`)
		return
	end
	Astronaut.Places("PullModule", { Handle = origin * Avionics.Handle, Brace = origin * Avionics.Brace })
	Astronaut.Places("TorchWalk", {
		-- The light ends 0.3 lower and 0.35 farther than this, on the sleeper's chest and face plate.
		Pod = CFrame.new(v(0, 0.15, 0.2)) * origin * Cryo.Pod(1, 4) * CFrame.new(0, 1.5, -0.1),
		Door = origin * CFrame.new(Cryo.Door),
	})
	pulled = Astronaut.Pulled
end

local base = CFrame.identity
local drones: { Drone.Drone } = {}

-- The drones hang in the air by small corrections, turned to the work; the near one drifts closer.
local function hover(seconds: number)
	local work = v(0.5, 1.3, -1.6)
	for index, drone in drones do
		local t = seconds + index * 7.3
		local at = (if index == 1 then v(-2.05, 1.72, -4.7):Lerp(v(-1.75, 1.66, -4.1), math.clamp(seconds / 6.7, 0, 1)) else v(-3.7, 0.95, -8.2))
			+ v(math.sin(t * 0.9) * 0.05, math.sin(t * 1.35) * 0.045 + math.sin(t * 3.1) * 0.008, math.cos(t * 0.7) * 0.05)
		local look = CFrame.lookAt(at, work) * CFrame.Angles(0, math.pi, 0)
		Drone.Set(drone, base * look * CFrame.Angles(math.sin(t * 1.1) * 0.03, math.sin(t * 0.6) * 0.09, math.sin(t * 0.9 + 1) * 0.045))
	end
end

-- Lamps and haze of the room that is not in the picture are out: a frame takes 16 lamps at most.
type Glow = { Thing: any, Shot: number }
local glows: { Glow } = {}
-- The shot they are sorted for.
local dressed: number? = nil
local function sort(parent: Instance, origin: CFrame)
	table.clear(glows)
	dressed = nil
	for _, thing in parent:GetDescendants() do
		local at: Vector3? = nil
		if thing:IsA("Light") and thing.Parent ~= nil and thing.Parent:IsA("BasePart") then
			at = (thing.Parent :: BasePart).Position
		elseif thing:IsA("FogVolume") then
			at = (thing :: any).CFrame.Position
		end
		if at ~= nil then
			table.insert(glows, { Thing = thing, Shot = if origin:PointToObjectSpace(at).X > X / 2 then 9 else 8 })
		end
	end
end

-- Paint, lamps and screws throw no shadow anyone would miss, and each part that does is drawn once
-- more for every lamp that reaches it.
local function quiet(parent: Instance)
	local still = { "Ink", "Lamp", "Copper", "Aluminium", "Rubber", "Cloth", "Red", "BaysIce", "RimIce", "Floor" }
	for _, thing in parent:GetDescendants() do
		if thing:IsA("MeshPart") then
			for _, word in still do
				if string.find(thing.Name, word) then
					(thing :: any).CastShadow = false
				end
			end
		end
	end
end

-- The dark under a boot goes with its ankle, which stands 0.115 over the floor, and thins out as it lifts.
local function boot(figure: Types.Figure, side: string): Vector3
	local ankle = figure:At(side).Position
	return v(ankle.X, ankle.Z, 1 - math.clamp((ankle.Y - base.Y - 0.12) / 0.09, 0, 1))
end

local BAYS: Types.SetModule = {
	Name = "Bays",
	Build = function(parent: Instance, origin: CFrame)
		base = origin
		Cryo.Build(parent, origin)
		Avionics.Build(parent, origin)
		drones = Drone.Pair(parent, origin)
		Hall.Build(parent, origin)
		Hall.Light(parent, origin)
		-- One hard warm key from high behind the camera and close to the wall rakes along it, so that
		-- every joint and fitting has a lit and a dark side. Cold light from the hall catches the backs
		-- of things, and a weak warm one from the catwalk opens the shadow under the module.
		Kit.Lamp(parent, origin * CFrame.lookAt(v(0.05, 2.85, 0.7), v(0.75, 1.3, -1.5)), Color3.fromRGB(255, 206, 150), 12, 7, { Angle = 66, Shadows = true })
		Kit.Lamp(parent, origin * CFrame.lookAt(v(-3.2, 2.4, -5.4), v(0.3, 1.1, -1.4)), Color3.fromRGB(135, 175, 240), 6, 9, { Angle = 50 })
		Kit.Lamp(parent, origin * CFrame.new(-0.3, 0.5, -0.8), Color3.fromRGB(255, 190, 130), 0.85, 2.7)
		places(origin)
		hover(0)
		sort(parent, origin)
		quiet(parent)
	end,
	Step = function(shot: number, seconds: number)
		for _, glow in glows do
			if glow.Thing.Enabled ~= (glow.Shot == shot) then
				glow.Thing.Enabled = glow.Shot == shot
			end
		end
		if dressed ~= shot then
			dressed = shot
			if shot ~= 9 then
				-- The lamps that go with the walker stand where that shot begins, whichever shot was
				-- on before, so a frame of this one is the same each time.
				Cryo.Step(0)
			end
		end
		if shot == 9 then
			Cryo.Step(seconds)
		else
			Avionics.Step(seconds, pulled(seconds))
			hover(seconds)
		end
	end,
	Follow = function(shot: number, _seconds: number, figure: Types.Figure)
		if shot == 9 then
			Frost.Tread(boot(figure, "LeftFoot"), boot(figure, "RightFoot"))
		end
	end,
	Shots = {
		{
			Id = 8,
			Seconds = 6.7,
			Look = "Machinery",
			Keys = {
				{ At = 0, Eye = v(-0.02, 1.74, 0.16), Aim = v(0.12, 1.29, -1.75), Fov = 58, Focus = 1.7 },
				{ At = 1, Eye = v(0.26, 1.68, -0.08), Aim = v(0.13, 1.3, -1.75), Fov = 60, Focus = 1.4 },
			},
			Cues = { { At = 0, Clip = "PullModule", From = stand(PULL_FROM, v(1, 0, 0)), To = stand(PULL_TO, v(1, 0, 0)) } },
		},
		{
			Id = 9,
			Seconds = 6.7,
			Look = "Cryo",
			Keys = {
				-- Tilted down enough for the boots to be seen on the floor above the lower bar.
				{ At = 0, Eye = v(X - 0.8, 1.52, 2.15), Aim = v(X + 0.32, 0.7, -4), Fov = 51, Focus = 3 },
				{ At = 0.5, Eye = v(X - 0.71, 1.52, 0.52), Aim = v(X + 0.29, 0.66, -5.45), Fov = 52, Focus = 3.5 },
				{ At = 1, Eye = v(X - 0.59, 1.5, -1.1), Aim = v(X + 0.08, 0.68, -7), Fov = 52, Focus = 5 },
			},
			Cues = { { At = 0, Clip = "TorchWalk", From = stand(Cryo.Walker(0), v(0, 0, -1)), To = stand(Cryo.Walker(6.7), v(0, 0, -1)) } },
		},
	},
}

return BAYS
