--!strict
-- A driver for pictures, tests and tuning. It looks at the road ahead and at the car's state, and answers with what a
-- hand on a pad would do; it never touches the car.
--   "parked" stands, "auto" goes along the right lane at a sensible pace, "drift" holds the drift button
--   through every tight bend.

local Controls = require(script.Parent.Controls)
local Path = require(script.Parent.Parent.RallyTrack.Path)
local Types = require(script.Parent.Parent.RallyShared.Types)
local Vehicle = require(script.Parent.Vehicle)

local Pilot = {}
Pilot.__index = Pilot

local LANE = Path.LaneWidth / 2
local SIDEWAYS = 5.2 -- metres a second squared it takes a bend at
local BRAKING = 4.5
local FASTEST = 36
local TIGHT = 1 / 95 -- a bend worth sliding
-- How a drift turns with the wheel straight, and what the whole wheel adds or takes, metres a second squared.
local DRIFTING, DRIFTING_STEERED = 7.5, 8
local DRIFTING_PACE = 10 -- and what it takes a bend at in a drift

export type Pilot = typeof(setmetatable({} :: { Mode: string, Since: number, Bend: number }, Pilot))

-- `Bend` is the way round the bend that it drifts through, 0 between bends.
function Pilot.new(mode: string): Pilot
	return setmetatable({ Mode = mode, Since = 0, Bend = 0 }, Pilot)
end

-- The fastest it may go now to take everything ahead.
local function Pace(along: number, speed: number, sideways: number): number
	local best = FASTEST
	for ahead = 0, 30 + speed * 4, 6 do
		local bend = math.max(math.abs(Path.Curve(along + ahead)), 1e-4)
		best = math.min(best, math.sqrt(sideways / bend + 2 * BRAKING * math.max(0, ahead - 6)))
	end
	return best
end

local function Follow(state: Types.CarState, frame: CFrame, aside: number): number
	local reach = 5 + math.abs(state.Speed) * 0.5
	local goal = frame:PointToObjectSpace(Path.Point(state.Along + reach, aside))
	local bend = 2 * goal.X / math.max(goal.X * goal.X + goal.Z * goal.Z, 1)
	local angle = math.atan(Vehicle.WheelBase * bend) * (1 + state.Speed * state.Speed / 2200)
	return math.clamp(angle / Vehicle.Reach(state.Speed), -1, 1)
end

-- `frame` is the car's own: the state's is the drawn body, which leans.
function Pilot.Step(self: Pilot, state: Types.CarState, frame: CFrame, seconds: number): Controls.Pad
	if self.Mode == "parked" then
		return { Stick = 0, Throttle = 0, Brake = 0, Handbrake = false }
	end
	local drifts = self.Mode == "drift"
	local pace = Pace(state.Along, state.Speed, if drifts then DRIFTING_PACE else SIDEWAYS)
	local pad: Controls.Pad = {
		Stick = Follow(state, frame, LANE),
		Throttle = math.clamp((pace - state.Speed) * 0.5, 0, 1),
		Brake = math.clamp((state.Speed - pace - 0.7) * 0.35, 0, 1),
		Handbrake = false,
	}
	if not drifts then
		return pad
	end

	self.Since += seconds
	local bend = Path.Curve(state.Along + 6 + state.Speed * 0.35)
	if self.Bend == 0 and self.Since > 0.8 and math.abs(bend) > TIGHT and state.Speed > 13 then
		self.Bend, self.Since = math.sign(bend), 0
	elseif self.Bend ~= 0 and (bend * self.Bend < TIGHT * 0.5 and self.Since > 0.8 or state.Speed < 8) then
		self.Bend, self.Since = 0, 0
	end
	if self.Bend == 0 then
		return pad
	end
	-- It looks along the way the car goes, not the way it points, and steers for the bend that leads back to its lane.
	local pointed = state.Speed / math.max(math.cos(state.Drift), 0.3)
	local way = frame * CFrame.Angles(0, -state.Drift, 0)
	local goal = way:PointToObjectSpace(Path.Point(state.Along + 6 + pointed * 0.6, LANE))
	local turn = 2 * goal.X / math.max(goal.X * goal.X + goal.Z * goal.Z, 1) * self.Bend * pointed * pointed
	-- Straight into the bend first: that says which way round.
	local steered = if self.Since < 0.3 then 1 else math.clamp((turn - DRIFTING) / DRIFTING_STEERED, -1, 1)
	return {
		Stick = steered * self.Bend,
		Throttle = math.clamp(0.6 + (pace - pointed) * 0.2, 0.15, 1),
		Brake = 0,
		Handbrake = true,
	}
end

return Pilot
