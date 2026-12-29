--!strict
-- The weather of the Rally demo: the light of the day, and all the water a car meets.

local Lighting = game:GetService("Lighting")

local Types = require(script.Parent.Parent.RallyShared.Types)
local Vehicle = require(script.Parent.Parent.RallyDrive.Vehicle)
local Glass = require(script.Parent.Glass)
local GlassWater = require(script.Parent.GlassWater)
local AirWater = require(script.Parent.AirWater)
local HollowHaze = require(script.Parent.HollowHaze)
local SkyGlow = require(script.Parent.SkyGlow)
local Wake = require(script.Parent.Wake)
local Look = require(script.Parent.Look)
local ShutterSmear = require(script.Parent.Shutter)
local Tyres = require(script.Parent.Tyres)
local Path = require(script.Parent.Parent.RallyTrack.Path)
local Puddle = require(script.Parent.Parent.RallyTrack.Puddle)

type CarState = Types.CarState

-- Metres a second at which the air starts to hold the drops on the glass, and at which it has driven them all up.
local AIR_HOLDS, AIR_WINS = 5, 21
-- Metres a second at which the rings of the rain begin to blur into the road, and at which none is left to see.
local RINGS_BLUR, RINGS_GONE = 5, 14
-- How light rain falls, with a breath of wind, and for how long it leaves its streak.
local RAIN = Vector3.new(0.9, -6.5, 0.5)
local STREAK = 1 / 110
-- How long the camera's shutter stays open, in the demo's seconds and never as a share of a frame. It opens and closes
-- softly (`Shutter`), so that 1/40 smears as much as a hard one of 1/50 s. From the seat the whole world has to rush by.
-- From behind, a smear that long tears the trees beside the road into steps and grain.
local SEAT_SHUTTER, CHASE_SHUTTER = 1 / 40, 1 / 65
-- At a crawl that long a time wipes the road in the side window, so near to the eye, into a grey smear. So from the seat
-- it is only this long up to the first pace, metres a second, and its whole length from the second on.
local SEAT_SLOW, SEAT_PACES = 1 / 140, Vector2.new(7, 19.5)
-- The share of that time for the road round the car, seen from outside. Tar, leaves and cracks smeared as long as the wood
-- beside them run together into a cloudy marble.
local CHASE_ROAD = 0.25
-- Share of the rain in the air that is seen. All of it, white and evenly long, reads as scratches on the picture.
local RAIN_SEEN = 0.35
-- From the seat the car turns fast enough to lay the streaks level over the dark trees, where each one is a white scratch.
local SEAT_RAIN_SEEN = 0.08
-- Metres from the lens to the first drop, from the seat (outside the glass) and from outside, and the longest streak in
-- metres. Closer or longer ones are white scratches over the picture.
local SEAT_NEAREST, OUTSIDE_NEAREST, LONGEST_STREAK = 1.7, 2.2, 0.12
-- Seconds over which the smear follows a jolt of the camera. At once, one picture on a bump would be blurred and the next
-- one sharp.
local SETTLE = 0.07
-- An eye that goes faster than this, metres and radians a second, was put elsewhere: a cut.
local CUT_PACE, CUT_TURN = 110, 12
-- The share of the car's speed that the mist behind it is dragged along with, and how much of a front tyre's water
-- gets out from under the car.
local DRAGGED, FRONT = 0.62, 0.4
-- The share of the car's speed that thrown water falls back with: `Wake` runs its pattern 1.4 times as fast as `Drifted`. Under
-- the second, metres a second, the tyres throw it back by themselves.
local FALLS, LEAST = 1.4 * (1 - DRAGGED), 5
-- Metres in which the air ends the throw along a slanted wheel, `LEANT` in `Wake`, and seconds of the car's way that are kept:
-- the oldest water that is still drawn.
local LEANT, KEPT = 1.3, 1.2
-- Metres that the mist reaches back behind the rear axle at rest, and more for each metre a second.
local REACH = Vector2.new(0.5, 0.45)

local Weather = {}
Weather.__index = Weather

-- Sets the sky, the light, the haze, the exposure and the grade. Call it once, before the scenery is built.
Weather.Look = Look

-- Where the eye was at a moment.
type Glimpse = { At: number, Eye: CFrame }

-- How water left the car at a moment: from where, the middle of the rear axle, how fast the car went and which way its tail stood.
type Throw = { At: number, From: Vector3, Velocity: Vector3, Back: Vector3 }

export type Weather = typeof(setmetatable(
	{} :: {
		Glass: RenderPass,
		Wake: RenderPass,
		Air: RenderPass,
		SkySpill: RenderPass,
		Hollow: RenderPass,
		LowShutter: RenderPass,
		Shutter: RenderPass,
		Seen: { Glimpse }, -- the eye's places, oldest first, back to the last that is older than the shutter
		Went: Vector3, -- how far the eye went and turned while the shutter was open, evened over time
		Swung: Vector3,
		SeenFrom: string, -- the view and the respawn they belong to
		Tyres: Tyres.Tyres,
		Rig: Part, -- never seen: the engine says through it where it draws the car
		Watch: Part, -- the same for the time that drawn frame belongs to, as metres along X
		Drifted: number, -- metres the mist has fallen back behind the car
		Thrown: { Throw }, -- one for each tick, oldest first
		Fallen: number, -- how far rain has come past the eye
		Low: number, -- height of the low ground round the car, smoothed
		Lean: number, -- sideways push on that water, smoothed
		Crept: number, -- seconds of full wind that have driven the drops on the glass
		Resets: number,
	},
	Weather
))

local function Pass(name: string, source: string, stage: Enum.PassStage, order: number): RenderPass
	local shader = Instance.new("ShaderScript")
	shader.Name = `{name}Shader`
	shader.Source = source
	shader.Parent = Lighting
	local pass = Instance.new("RenderPass")
	pass.Name = name
	pass.Shader = shader.Name
	pass.Stage = stage
	pass.Order = order
	pass.Enabled = false
	pass.Parent = Lighting
	return pass
end

-- Says that a pass stands still with the screen. Drawn before the upscaler, its drops would be dragged along with the
-- wood behind them and torn. An engine from before that property tears them, and draws the rest alike.
local function KeepOnScreen(pass: RenderPass): RenderPass
	pcall(function()
		(pass :: any).ScreenFixed = true
	end)
	return pass
end

-- A part nobody sees, blended between two ticks as the car's own are.
local function Ghost(parent: Instance, name: string): Part
	local ghost = Instance.new("Part")
	ghost.Name = name
	ghost.Anchored = true
	ghost.CanCollide = false
	ghost.CanQuery = false
	ghost.CanTouch = false
	ghost.CastShadow = false
	ghost.Transparency = 1
	ghost.Size = Vector3.one * 0.05
	ghost.Parent = parent
	return ghost
end

-- A pass that only leaves its picture, a quarter as wide and high, to a pass after it.
local function Small(pass: RenderPass): RenderPass
	pass.Composite = false
	pass.Scale = 0.25
	return pass
end

-- The passes over the picture, switched off until `Draw` wants them. Made once, whoever asks.
local passes: {
	Hollow: RenderPass,
	LowShutter: RenderPass,
	Shutter: RenderPass,
	Air: RenderPass,
	SkySpill: RenderPass,
	Glass: RenderPass,
	Wake: RenderPass,
}?
local function Passes()
	local made = passes
	if made ~= nil then
		return made
	end
	local fresh = {
		Hollow = Pass("RallyHollow", HollowHaze, Enum.PassStage.Lighting, 5),
		-- The ground's part before the spray, the rest after the sky: see `Shutter`. Rain is a streak of its own already.
		LowShutter = Pass("RallyLowShutter", ShutterSmear, Enum.PassStage.Lighting, 8),
		Shutter = Pass("RallyShutter", ShutterSmear, Enum.PassStage.Transparent, 3),
		-- It needs only the depth. The rain reads what the last small pass left, so no other may come between the two.
		SkySpill = Small(Pass("RallySkySpill", SkyGlow, Enum.PassStage.Transparent, 2)),
		-- The rain is in the picture before the glass bends it.
		Air = Pass("RallyAir", AirWater, Enum.PassStage.Transparent, 5),
		-- Only the film comes after it, and that is no pass: it works on the finished picture.
		Glass = KeepOnScreen(Pass("RallyGlass", GlassWater, Enum.PassStage.Transparent, 10)),
		-- After the shutter, which smears the wood and would smear the mist with it, and before the rain close to the eye.
		Wake = Pass("RallyWake", Wake, Enum.PassStage.Transparent, 4),
	}
	passes = fresh
	return fresh
end

-- Makes the passes and the spray's shader ahead of `new`, so that they are compiled with those of the other libraries.
function Weather.Warm(parent: Instance)
	Passes()
	Tyres.Warm(parent)
end

function Weather.new(parent: Instance): Weather
	local holder = Instance.new("Folder")
	holder.Name = "RallyWeather"
	holder.Parent = parent
	local tyres = Tyres.new(holder)
	-- The water the road's shader shows. Until the road is painted it is a thin film everywhere.
	tyres.Puddle = Puddle.At
	local over = Passes()
	return setmetatable({
		Hollow = over.Hollow,
		LowShutter = over.LowShutter,
		Shutter = over.Shutter,
		Air = over.Air,
		SkySpill = over.SkySpill,
		Glass = over.Glass,
		Wake = over.Wake,
		Tyres = tyres,
		Drifted = 0,
		Thrown = {},
		Seen = {},
		Went = Vector3.zero,
		Swung = Vector3.zero,
		SeenFrom = "",
		Rig = Ghost(holder, "RallyWeatherRig"),
		Watch = Ghost(holder, "RallyWeatherWatch"),
		Lean = 0,
		Crept = 0,
		Fallen = 0,
		Low = math.huge,
		Resets = 0,
	}, Weather)
end

-- A turn as the three numbers a shader needs: the vector part of its quaternion, the real part never negative.
local function Turn(frame: CFrame): Vector3
	local axis, angle = frame:ToAxisAngle()
	local half = math.sin(angle / 2)
	return axis * (if math.cos(angle / 2) < 0 then -half else half)
end

local function Enable(pass: RenderPass, wanted: boolean)
	if pass.Enabled ~= wanted then
		pass.Enabled = wanted
	end
end

-- Hands the glass where the eye is and what drives the water.
local function DrawGlass(self: Weather, state: CarState, frame: CFrame, seconds: number, dt: number)
	local pass = self.Glass
	local camera = workspace.CurrentCamera :: Camera?
	local shown = state.View == "Cockpit" and camera ~= nil
	Enable(pass, shown)
	if not shown or camera == nil then
		return
	end
	local share = math.clamp((math.abs(state.Speed) - AIR_HOLDS) / (AIR_WINS - AIR_HOLDS), 0, 1)
	local blow = share * share * (3 - 2 * share)
	local sideways = state.Frame:VectorToObjectSpace(state.Velocity).X / 30
	self.Lean += (math.clamp(-sideways, -0.6, 0.6) - self.Lean) * math.min(dt * 5, 1)

	local seen = (frame * Glass.Frame):ToObjectSpace(camera.CFrame)
	pass:SetMaterialParameter("eye", seen.Position)
	pass:SetMaterialParameter("turn", Turn(seen))
	pass:SetMaterialParameter("clock", seconds % (Glass.Period * 720))
	pass:SetMaterialParameter("blow", blow)
	self.Crept = (self.Crept + blow * dt) % 3600
	pass:SetMaterialParameter("lean", self.Lean)
	pass:SetMaterialParameter("crept", self.Crept)
end

-- Hands the shutter where the eye was when it opened, and where the car stands, which is not smeared.
local function DrawShutter(self: Weather, state: CarState, frame: CFrame, dt: number)
	local camera = workspace.CurrentCamera :: Camera?
	if camera == nil then
		Enable(self.LowShutter, false)
		Enable(self.Shutter, false)
		return
	end
	-- No time went by, so there is nothing new to look back on.
	if dt <= 0 then
		return
	end
	local eye, seen = camera.CFrame, self.Seen
	local from = `{state.View} {state.Resets}`
	local last = seen[#seen]
	if last ~= nil then
		local step = last.Eye:ToObjectSpace(eye)
		local _, turned = step:ToAxisAngle()
		if from ~= self.SeenFrom or step.Position.Magnitude > CUT_PACE * dt + 0.05 or math.abs(turned) > CUT_TURN * dt + 0.02 then
			table.clear(seen)
			last = nil
		end
	end
	self.SeenFrom = from
	local now = if last ~= nil then last.At + dt else 0
	table.insert(seen, { At = now, Eye = eye })
	local quick = math.clamp((math.abs(state.Speed) - SEAT_PACES.X) / (SEAT_PACES.Y - SEAT_PACES.X), 0, 1)
	local shutter = if state.View == "Cockpit" then math.lerp(SEAT_SLOW, SEAT_SHUTTER, quick) else CHASE_SHUTTER
	local opened = now - shutter
	while #seen > 2 and seen[2].At <= opened do
		table.remove(seen, 1)
	end

	-- Between the two glimpses around that moment. Just after a cut there is less to look back on.
	local was = seen[1].Eye
	if #seen > 1 and seen[1].At < opened then
		was = was:Lerp(seen[2].Eye, (opened - seen[1].At) / (seen[2].At - seen[1].At))
	end
	local back = was:ToObjectSpace(eye)
	-- Just after a cut the way back is still growing.
	local follow = if now > shutter then 1 - math.exp(-dt / SETTLE) else 1
	local went = self.Went:Lerp(back.Position, follow)
	local swing = self.Swung:Lerp(Turn(back), follow)
	self.Went, self.Swung = went, swing
	local moves = went.Magnitude > 0.004 or swing.Magnitude > 0.0004
	Enable(self.LowShutter, moves)
	Enable(self.Shutter, moves)
	if not moves then
		return
	end
	local seat = frame:ToObjectSpace(eye)
	for _, pass in { self.LowShutter, self.Shutter } do
		local share = if pass == self.LowShutter and state.View ~= "Cockpit" then CHASE_ROAD else 1
		pass:SetMaterialParameter("back", went * share)
		pass:SetMaterialParameter("swing", swing * share)
		pass:SetMaterialParameter("seat", seat.Position)
		pass:SetMaterialParameter("facing", Turn(seat))
		pass:SetMaterialParameter("ground", if pass == self.LowShutter then 1 else 0)
	end
end

-- Hands the rain and the hollows where the eye is and how fast it goes.
local function DrawAir(self: Weather, state: CarState, frame: CFrame, seconds: number, dt: number)
	local camera = workspace.CurrentCamera :: Camera?
	Enable(self.Air, camera ~= nil)
	Enable(self.SkySpill, camera ~= nil)
	Enable(self.Hollow, camera ~= nil)
	if camera == nil then
		return
	end
	local eye, turn = camera.CFrame.Position, Turn(camera.CFrame)
	local clock = seconds % 900
	local past = RAIN - state.Velocity
	local pace = past.Magnitude
	self.Fallen = (self.Fallen + pace * dt) % 4000

	local air = self.Air
	air:SetMaterialParameter("eye", eye)
	air:SetMaterialParameter("turn", turn)
	air:SetMaterialParameter("axis", past / pace)
	air:SetMaterialParameter("fallen", self.Fallen)
	air:SetMaterialParameter("streak", math.clamp(pace * STREAK, 0.06, LONGEST_STREAK))
	local nearest = if state.View == "Cockpit" then SEAT_NEAREST else OUTSIDE_NEAREST
	air:SetMaterialParameter("nearest", nearest)
	air:SetMaterialParameter("amount", if state.View == "Cockpit" then SEAT_RAIN_SEEN else RAIN_SEEN)

	-- Mist gathers at the lowest place of the road near by.
	local low = math.huge
	for ahead = -60, 180, 30 do
		low = math.min(low, Path.Point(state.Along + ahead, 0).Y)
	end
	self.Low = if self.Low == math.huge then low else self.Low + (low - self.Low) * math.min(dt * 0.6, 1)
	local hollow = self.Hollow
	hollow:SetMaterialParameter("eye", eye)
	hollow:SetMaterialParameter("turn", turn)
	hollow:SetMaterialParameter("clock", clock)
	hollow:SetMaterialParameter("low", self.Low)
	hollow:SetMaterialParameter("nearest", nearest)
	local from, look = frame.Position - eye, frame.LookVector
	hollow:SetMaterialParameter("car", Vector3.new(from.X, from.Z, math.atan2(-look.X, -look.Z)))
	hollow:SetMaterialParameter("rings", math.clamp((RINGS_GONE - state.Velocity.Magnitude) / (RINGS_GONE - RINGS_BLUR), 0, 1))
end

local function Flat(way: Vector3): Vector3
	return way * Vector3.new(1, 0, 1)
end

-- The middle of the rear axle of a car that stands so.
local function Axle(frame: CFrame): Vector3
	return frame:PointToWorldSpace(Vector3.new(0, 0, Vehicle.WheelBase / 2))
end

-- Metres to the left of the car's present way that its water lies at a quarter, half, three quarters and all of `reach`. Each part
-- keeps the speed and the way it was thrown with, whatever the car has done since. `down` and `left` are that way, `slant` the sine
-- of the car's tail to it: `Wake` adds the throw of the wheels as they stand now, so only what differs from it is told here.
local function Strays(self: Weather, frame: CFrame, seconds: number, pace: number, reach: number, down: Vector3, left: Vector3, slant: number): (number, number, number, number)
	local thrown = self.Thrown
	local index = #thrown
	if index < 2 then
		return 0, 0, 0, 0
	end
	local here = Axle(frame)
	local falls = FALLS * math.max(pace, LEAST)
	local found = { 0, 0, 0, 0 }
	for part = 1, 4 do
		local back = reach * part / 4
		local age = back / falls
		local at = seconds - age
		while index > 2 and thrown[index - 1].At > at do
			index -= 1
		end
		local old, young = thrown[index - 1], thrown[index]
		local share = math.clamp((at - old.At) / math.max(young.At - old.At, 1e-4), 0, 1)
		local velocity, tail = old.Velocity:Lerp(young.Velocity, share), old.Back:Lerp(young.Back, share)
		local went = velocity.Magnitude
		local flies = velocity * (1 - FALLS) + tail * (FALLS * math.max(LEAST - went, 0))
		local off = old.From:Lerp(young.From, share) + flies * age - here
		-- The throw along a wheel that stood across the way.
		local leans = LEANT * (1 - math.exp(-back / LEANT))
		local behind = tail * 1.5 - velocity
		behind = if behind.Magnitude > 0.1 then behind.Unit else tail
		off += (tail - behind * tail:Dot(behind)) * leans
		-- The place is told for a distance and not for an age, and the car may have braked or turned since.
		local aside = off:Dot(left) * back / math.max(off:Dot(down), back / 2) - slant * leans
		found[part] = math.clamp(aside, -back, back)
	end
	return found[1], found[2], found[3], found[4]
end

-- Hands the mist where each tyre stands along the water's way and how much it throws.
local function DrawWake(self: Weather, state: CarState, frame: CFrame, seconds: number, dt: number)
	local camera = workspace.CurrentCamera :: Camera?
	local trails, wheels = self.Tyres.Trails, state.Wheels
	local most = 0
	for index, trail in trails do
		most = if wheels[index] ~= nil then math.max(most, trail.Mist) else most
	end
	local shown = camera ~= nil and most > 0.02
	Enable(self.Wake, shown)
	if not shown or camera == nil then
		return
	end
	local pass = self.Wake
	local pace = state.Velocity.Magnitude
	self.Drifted = (self.Drifted + (1 - DRAGGED) * math.max(pace, LEAST) * dt) % 4000
	-- Standing on spinning wheels it goes straight back, at speed along the way the car really goes.
	local goes = Flat(state.Velocity + frame.LookVector * 1.5)
	local down = -(if goes.Magnitude > 0.1 then goes.Unit else frame.LookVector)
	local left = Vector3.new(-down.Z, 0, down.X)
	local function Place(index: number): Vector3
		local contact = wheels[index].Contact
		return frame:PointToWorldSpace(state.Frame:PointToObjectSpace(contact))
	end
	local axle = (Place(3) + Place(4)) / 2 - camera.CFrame.Position
	local goesBack, stands = math.atan2(down.X, down.Z), -frame.LookVector
	local reach = REACH.X + REACH.Y * pace
	pass:SetMaterialParameter("flown", Rect.new(Strays(self, frame, seconds, pace, reach, down, left, Flat(stands).Unit:Dot(left))))
	pass:SetMaterialParameter("axle", Rect.new(axle.X, axle.Y, axle.Z, self.Drifted))
	-- The front tyres' water is caught by the arches and the car's flank.
	pass:SetMaterialParameter("course", Rect.new(goesBack, math.atan2(stands:Dot(left), stands:Dot(down)), FRONT * trails[1].Mist, FRONT * trails[2].Mist))
	-- A pass takes sixteen numbers and no more, so the two shares travel as one: thousandths of the left, and behind the point the right.
	local shares = math.round(trails[3].Full * 1000) + 0.999 * trails[4].Full
	pass:SetMaterialParameter("rear", Rect.new(trails[3].Mist, trails[4].Mist, shares, reach))
end

-- Keeps how the tyres throw their water at this tick, for `Strays`.
local function Remember(self: Weather, state: CarState)
	local thrown = self.Thrown
	local last = thrown[#thrown]
	if last ~= nil and state.Seconds <= last.At then
		return
	end
	table.insert(thrown, { At = state.Seconds, From = Axle(state.Frame), Velocity = Flat(state.Velocity), Back = Flat(-state.Frame.LookVector).Unit })
	while thrown[2] ~= nil and thrown[2].At < state.Seconds - KEPT do
		table.remove(thrown, 1)
	end
end

-- Once a tick: what stands in the world.
function Weather.Step(self: Weather, state: CarState, dt: number)
	if state.Resets ~= self.Resets then
		self.Resets = state.Resets
		self.Lean = 0
		self.Low = math.huge
		table.clear(self.Thrown)
		self.Tyres:Reset()
	end
	self.Rig.CFrame = state.Frame
	self.Watch.CFrame = CFrame.new(state.Seconds, 0, 0)
	Remember(self, state)
	self.Tyres:Step(state, dt)
end

-- Once a frame, after the camera: what is drawn over the picture, in time with the car as that frame shows it.
function Weather.Draw(self: Weather, state: CarState, dt: number)
	local seconds = self.Watch:GetRenderCFrame().X
	local frame = self.Rig:GetRenderCFrame()
	DrawGlass(self, state, frame, seconds, dt)
	DrawShutter(self, state, frame, dt)
	DrawAir(self, state, frame, seconds, dt)
	DrawWake(self, state, frame, seconds, dt)
end

return Weather
