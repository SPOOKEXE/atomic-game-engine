--!strict
-- The server's half of the storm demos: the country with its town, the air over it, up to three
-- tornadoes, and what all that does to people. A demo tells it what its buttons mean; the panel, the
-- sounds and the lightning are drawn by `View` on each player's own machine from what this publishes.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local StarterPlayer = game:GetService("StarterPlayer")

local Air = require(script.Parent.Air)
local Blown = require(script.Parent.Blown)
local Country = require(script.Parent.Country)
local Grove = require(script.Parent.Grove)
local Names = require(script.Parent.StormView.Names)
local Town = require(script.Parent.Town)
local Twister = require(script.Parent.Twister)
local Wreck = require(script.Parent.Wreck)

local Stage = {}

-- The most tornadoes at once: the weather holds four vortices.
Stage.MOST = 3
-- Seconds a tornado takes to come down, to get thin when it is over, and to lift off then.
local GROW, THIN, FADE = 20, 9, 8
-- How far out a tornado turns round, so it stays in the country that is built.
local FAR = 620
-- The numbers of the weather a slider may set, as `Set` and the name.
local DIALS = { "Wind", "Rain", "Hail", "Cover", "Sight", "Strikes", "Dust" }
-- Seconds between two publishings.
local TELL = 0.1
-- How bright a street lamp is at night: its light has the whole height of the post to fall.
local LAMP = 2400

export type Storm = {
	Twister: Twister.Storm,
	-- Where it is going: a direction on the ground, or nil to wander.
	Way: Vector3,
	Pace: number,
	Goal: number,
	Wanders: boolean,
	Steered: Vector3,
}

local built: Town.Built
local weather: WeatherCompute
local state: Folder
local strike: RemoteEvent
local storms: { Storm } = {}
local handlers: { [string]: (value: any, extra: any) -> () } = {}
local clock, told, turned, nextStrike = 0, 0, 0, 0
local random = Random.new(5)
Stage.Paused = false
Stage.Storms = storms

-- Tells the panel something: it shows `value` for `key`.
function Stage.Tell(key: string, value: any)
	state:SetAttribute(key, value)
end

-- Has `run` do what a button or a slider asks for.
function Stage.On(action: string, run: (value: any, extra: any) -> ())
	handlers[action] = run
end

-- The wind at a place: the weather's own, and that of each tornado on top.
local function windAt(at: Vector3): Vector3
	-- The ground holds the wind back.
	local wind = Air.Wind * math.clamp(0.55 + at.Y * 0.012, 0.55, 1.2)
	for _, storm in storms do
		local sample = storm.Twister.Vortex:SampleVortex(at)
		if sample ~= nil then
			wind = wind * (1 - sample.Influence) + sample.WindMetresPerSecond
		end
	end
	return wind
end

-- Lets a tornado down at `at`. It takes `GROW` seconds to form.
function Stage.Drop(size: Twister.Size, shape: Twister.Shape, at: Vector3, way: Vector3, wanders: boolean?): Storm
	while #storms >= Stage.MOST do
		Twister.Remove((table.remove(storms, 1) :: Storm).Twister)
	end
	local twister = Twister.New(weather, size, shape, Vector3.new(at.X, 0, at.Z))
	local storm: Storm = {
		Twister = twister,
		Way = if way.Magnitude > 0.01 then way.Unit else Vector3.new(1, 0, 0),
		Pace = size.Pace,
		Goal = 1,
		Wanders = wanders ~= false,
		Steered = Vector3.zero,
	}
	table.insert(storms, storm)
	return storm
end

-- Has every tornado rope out and lift off.
function Stage.Lift()
	for _, storm in storms do
		storm.Goal = 0
	end
end

local function stepStorms(delta: number)
	for index = #storms, 1, -1 do
		local storm = storms[index]
		local twister = storm.Twister
		local life, age = twister.Life, twister.Age
		if storm.Goal == 0 then
			-- One that never got strong has nothing to get thin.
			age = math.min(age + delta / THIN, 1)
			if age >= 1 or life < 0.3 then
				life -= delta / FADE
			end
			if life <= 0.01 then
				Twister.Remove(twister)
				table.remove(storms, index)
				continue
			end
		else
			life = math.min(life + delta / GROW, storm.Goal)
		end
		Twister.Bend(twister, delta)
		Twister.SetLife(twister, life, age)
		local foot = Twister.Foot(twister)
		if foot == nil then
			continue
		end
		if storm.Wanders then
			local turn = 0.35 * math.noise(clock * 0.13, index * 7.3, 0.5) * delta
			storm.Way = CFrame.Angles(0, turn, 0):VectorToWorldSpace(storm.Way)
		end
		-- Out at the rim it comes back over the town.
		if foot.Magnitude > FAR and foot:Dot(storm.Way) > 0 then
			storm.Way = (Vector3.new(random:NextNumber(-120, 120), 0, random:NextNumber(-60, 60)) - foot).Unit
		end
		-- It hardly travels until it is grown.
		local velocity = storm.Way * storm.Pace * (0.2 + 0.8 * twister.Life)
		if (velocity - storm.Steered).Magnitude > 0.25 then
			storm.Steered = velocity
			Twister.Steer(twister, velocity)
		end
		Grove.Step(delta, if twister.Life > 0.3 then foot else nil, twister.Size.Core * twister.Shape.Wide, windAt)
	end
end

-- Lightning that comes down near the town. Tall things draw it.
local TALL = { Vector3.new(172, 62, -76), Vector3.new(-236, 50, 62), Vector3.new(204, 42, 92), Vector3.new(128, 40, 60), Vector3.new(98, 31, 40) }
function Stage.Strike(at: Vector3?)
	local to = at
	if to == nil then
		if random:NextNumber() < 0.3 then
			to = TALL[random:NextInteger(1, #TALL)]
		else
			local about = Blown.Someone() or Vector3.zero
			local turn, far = random:NextNumber(0, 2 * math.pi), 70 + 700 * random:NextNumber() ^ 1.6
			local x, z = about.X + math.cos(turn) * far, about.Z + math.sin(turn) * far
			to = Vector3.new(x, Country.Height(x, z), z)
		end
	end
	strike:FireAllClients(to :: Vector3, random:NextInteger(1, 1000000))
	Stage.Tell("Strikes", (state:GetAttribute("Strikes") :: number? or 0) + 1)
end

local turnedBy = 0
local lampsOn = -1
-- The wind pump, the flags and the lamps.
local function stepThings(delta: number)
	if built.Rotor ~= nil and built.Rotor.Parent ~= nil and built.Rotor.Anchored then
		local speed = windAt(built.RotorAt.Position).Magnitude
		turnedBy = (turnedBy + delta * math.min(speed, 40) * 0.32) % (2 * math.pi)
		built.Rotor.CFrame = built.RotorAt * CFrame.Angles(0, 0, turnedBy)
	end
	if clock - turned > 0.12 then
		turned = clock
		for _, flag in built.Flags do
			flag.Wind = windAt(Vector3.new(98, 27, 40))
		end
		local on = 1 - Air.Lit()
		if math.abs(on - lampsOn) > 0.03 then
			lampsOn = on
			for _, lamp in built.Lamps do
				if lamp.Parent ~= nil then
					lamp.Brightness = LAMP * on
				end
			end
		end
	end
end

local function publish()
	local someone = Blown.Someone() or Vector3.new(0, 4, 0)
	local here = windAt(someone + Vector3.new(0, 3, 0))
	local look = Air.Now
	for key, value in {
		Wind = here,
		Rain = look.Rain * (1 - look.Snow),
		Snow = look.Rain * look.Snow,
		Hail = look.Hail,
		Degrees = look.Degrees,
		Hour = Air.Hour(),
		Torn = Wreck.Torn,
		Lifted = Wreck.Lifted,
		Pulled = Grove.Pulled,
	} :: { [string]: any } do
		if state:GetAttribute(key) ~= value then
			state:SetAttribute(key, value)
		end
	end
	for _, key in DIALS do
		Stage.Tell(`Set{key}`, (look :: any)[key])
	end
	for index = 1, Stage.MOST do
		local storm = storms[index]
		local foot = if storm ~= nil then Twister.Foot(storm.Twister) else nil
		state:SetAttribute(`Foot{index}`, foot)
		state:SetAttribute(`Force{index}`, if storm ~= nil then Twister.Force(storm.Twister) else nil)
		state:SetAttribute(`Core{index}`, if storm ~= nil then storm.Twister.Size.Core * storm.Twister.Shape.Wide else nil)
	end
end

-- Puts the country back as it was: the town whole, the trees in the ground, no tornado, dry ground.
function Stage.Reset()
	for _, storm in storms do
		Twister.Remove(storm.Twister)
	end
	table.clear(storms)
	built = Town.Build()
	lampsOn = -1
	Wreck.Begin(built)
	Grove.Restore()
	Air.Dry()
	Stage.Tell("Resets", (state:GetAttribute("Resets") :: number? or 0) + 1)
	for _, player in Players:GetPlayers() do
		if player.Character ~= nil then
			player:LoadCharacter()
		end
	end
end

-- Builds everything and starts it. `start` is the first weather, and `step` runs with every tick.
function Stage.Start(start: Air.Look, hour: number, spawnAt: CFrame, step: ((delta: number) -> ())?)
	state = Instance.new("Folder")
	state.Name = Names.STATE
	strike = Instance.new("RemoteEvent")
	strike.Name = Names.STRIKE
	strike.Parent = ReplicatedStorage
	local control = Instance.new("RemoteEvent")
	control.Name = Names.CONTROL
	control.Parent = ReplicatedStorage

	Country.Land()
	Country.Start(spawnAt)
	built = Town.Build()
	Wreck.Begin(built)
	Grove.Plant()
	Air.OnSnow = Grove.Winter
	weather = Air.Make(start, hour)
	Blown.Begin()
	state:SetAttribute("Built", true)
	state.Parent = ReplicatedStorage

	-- A player's script may ask a few times a second and no more.
	local asked: { [any]: number } = {}
	control.OnServerEvent:Connect(function(sender: Player?, action: any, value: any, extra: any)
		local who: any = sender or "alone"
		local run = if type(action) == "string" then handlers[action] else nil
		if run == nil or (asked[who] or 0) > 40 then
			return
		end
		asked[who] = (asked[who] or 0) + 1
		run(value, extra)
	end)
	Players.PlayerRemoving:Connect(function(player: Instance)
		asked[player] = nil
	end)
	Stage.On("Reset", Stage.Reset)
	Stage.On("Strike", function()
		Stage.Strike(nil)
	end)
	Stage.On("Pause", function(value)
		Stage.Paused = value == true
		weather.Paused = Stage.Paused
		Stage.Tell("Pause", Stage.Paused)
	end)
	Stage.On("Blown", function(value)
		Blown.Enabled = value == true
		Stage.Tell("Blown", Blown.Enabled)
	end)
	Stage.On("Hour", function(value)
		if type(value) == "number" and value == value then
			Air.SetHour(value)
		end
	end)
	for _, key in DIALS do
		Stage.On(`Set{key}`, function(value)
			if type(value) == "number" and value == value then
				Air.Set(key, math.clamp(value, 0, 20000))
			end
		end)
	end
	Stage.On("Heading", function(value)
		if type(value) == "number" and value == value then
			Air.SetHeading(value)
			Stage.Tell("Heading", value)
		end
	end)
	Stage.Tell("Heading", 18)
	Stage.Tell("Pause", false)
	Stage.Tell("Blown", true)

	RunService.Heartbeat:Connect(function(delta: number)
		if clock - told >= TELL then
			told = clock
			for who, count in asked do
				asked[who] = math.max(0, count - 4)
			end
			publish()
		end
		if Stage.Paused then
			told -= delta
			return
		end
		clock += delta
		if step ~= nil then
			step(delta)
		end
		Air.Step(delta, Blown.Someone())
		stepStorms(delta)
		local strongest = Air.Wind.Magnitude * 1.3
		for _, storm in storms do
			strongest = math.max(strongest, Twister.Force(storm.Twister))
		end
		Wreck.Step(delta, strongest, windAt)
		Blown.Step(delta, windAt)
		stepThings(delta)
		if Air.Now.Strikes > 0.1 and clock > nextStrike then
			if nextStrike > 0 then
				Stage.Strike(nil)
			end
			nextStrike = clock + 60 / Air.Now.Strikes * random:NextNumber(0.4, 1.6)
		end
	end)

	-- A client on its own has no server to give its player somebody to walk.
	local alone = Players.LocalPlayer :: Player?
	if RunService:IsServer() and alone ~= nil then
		task.delay(0.5, function()
			if alone.Character == nil then
				alone:LoadCharacter()
			end
		end)
	end
end

-- Hands the modules that draw to the script on each player's machine, with its first view.
--
-- @param panel `DemoPanel` and `DemoBoard`, which the demo holds beside this kit.
function Stage.Share(panel: { Instance }, shot: CFrame): Instance
	local scripts = StarterPlayer:FindFirstChild("StarterPlayerScripts")
	local companion = scripts and scripts:FindFirstChild("DemoCamera")
	assert(companion ~= nil, "DemoCamera is missing")
	companion:SetAttribute("CFrame", shot)
	for _, module in panel do
		module.Parent = companion
	end
	script.Parent.StormView.Parent = companion
	return companion
end

return Stage
