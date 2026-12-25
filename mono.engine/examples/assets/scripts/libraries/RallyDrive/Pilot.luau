--!strict
-- A driver for pictures, tests and tuning. It looks at the road ahead and at the car's state, and answers with what a
-- hand on a pad would do; it never touches the car.
--   "parked" stands, "auto" goes along the right lane at a sensible pace, "drift" throws the car into the next tight bend
--   and holds the slide through it.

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
-- The slide's angle in a wide bend and in the tightest: a wide bend taken far sideways scrubs off so much speed that the
-- car ends on the inside of it.
local ANGLE_WIDE, ANGLE_TIGHT = math.rad(22), math.rad(32)
local SLIDING = 6.4 -- metres a second squared that a sliding car turns with

export type Pilot = typeof(setmetatable({} :: { Mode: string, Phase: string, Since: number, Bend: number, Angle: number, Goal: number }, Pilot))

function Pilot.new(mode: string): Pilot
	return setmetatable({ Mode = mode, Phase = "Approach", Since = 0, Bend = 0, Angle = 0, Goal = ANGLE_WIDE }, Pilot)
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
	local sliding = self.Mode == "drift"
	local pace = Pace(state.Along, state.Speed, if sliding then 6.6 else SIDEWAYS)
	local pad: Controls.Pad = {
		Stick = Follow(state, frame, LANE),
		Throttle = math.clamp((pace - state.Speed) * 0.5, 0, 1),
		Brake = math.clamp((state.Speed - pace - 0.7) * 0.35, 0, 1),
		Handbrake = false,
	}
	if not sliding then
		return pad
	end

	self.Since += seconds
	local bend = Path.Curve(state.Along + 8 + state.Speed * 0.45)
	if self.Phase == "Approach" and math.abs(bend) > TIGHT and state.Speed > 13 then
		self.Phase, self.Since, self.Bend = "Throw", 0, math.sign(bend)
		local tightest = 0
		for ahead = 0, 60, 6 do
			tightest = math.max(tightest, Path.Curve(state.Along + ahead) * self.Bend)
		end
		self.Goal = ANGLE_WIDE + (ANGLE_TIGHT - ANGLE_WIDE) * math.clamp((tightest - TIGHT) / (1 / 55 - TIGHT), 0, 1)
	end
	-- The slide's angle, positive when the nose points into the bend.
	local angle = -state.Drift * self.Bend
	local rate = (angle - self.Angle) / math.max(seconds, 1 / 1000)
	self.Angle = angle
	if self.Phase == "Throw" then
		if angle > self.Goal * 0.55 or self.Since > 1.1 then
			self.Phase, self.Since = "Hold", 0
		end
		return { Stick = self.Bend, Throttle = 0.2, Brake = 0, Handbrake = self.Since > 0.12 }
	elseif self.Phase == "Hold" then
		local ahead = Path.Curve(state.Along + 5 + state.Speed * 0.5) * self.Bend
		if (ahead < TIGHT * 0.4 and self.Since > 0.5) or state.Speed < 6 then
			self.Phase, self.Since = "Recover", 0
		end
		-- Where the car will be against its lane in most of a second, positive when it runs wide.
		local reach = state.Speed * 0.7
		local travel = CFrame.Angles(0, -state.Drift, 0)
		local later = frame.Position + frame:VectorToWorldSpace(travel:VectorToWorldSpace(Vector3.new(0, 0, -reach)))
		local _, aside = Path.Nearest(later.X, later.Z)
		local wide = (aside - LANE) * -self.Bend - 1
		local goal = self.Goal + math.clamp(wide * 0.08, -0.4, 0.15)
		-- The front wheels turn into the slide by themselves; the hand adds to it, into the bend while the slide is short
		-- of its angle and out of it when it is over.
		local wheels = 0.08 + (goal - angle) * 0.9 - rate * 0.2
		local fastest = math.sqrt(SLIDING / math.max(ahead, 1 / 300))
		return {
			Stick = math.clamp(wheels / Vehicle.Reach(state.Speed), -1, 1) * self.Bend,
			Throttle = math.clamp(0.62 + (fastest - state.Speed) * 0.12 + (goal - angle) * 0.8 - math.max(wide, 0) * 0.14, 0.05, 1),
			Brake = 0,
			Handbrake = false,
		}
	elseif self.Phase == "Recover" then
		-- Half the throttle until the tail is back, or it would slide on past the bend.
		pad.Throttle = math.min(pad.Throttle, math.clamp(1 - math.abs(angle) * 1.6, 0.25, 1))
		if self.Since > 1.2 and math.abs(angle) < 0.1 then
			self.Phase = "Approach"
		end
	end
	return pad
end

return Pilot
