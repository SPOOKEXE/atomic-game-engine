--!strict
-- The engine and its automatic box: torque against revs, a clutch, six gears and reverse, and the rules that choose
-- between them. It knows nothing of the road. The vehicle asks for torque and says how fast the wheels turn.

local Gearbox = {}
Gearbox.__index = Gearbox

Gearbox.MaxRpm = 7500
Gearbox.Limiter = 7300
Gearbox.Idle = 950

local RPM = 30 / math.pi -- revolutions a minute in one radian a second

-- Turns of the engine for one turn of a wheel, final drive included. Sixth meets the limiter just past 200 km/h.
local RATIOS = { 12.9, 8.35, 6.35, 5.25, 4.6, 4.2 }
local REVERSE = 13.0

-- Newton metres at full throttle, one for each thousand revs from zero: most in the middle, 370 hp from 5000 to 6000.
local TORQUE = { 90, 200, 400, 550, 575, 520, 435, 325, 200 }

local INERTIA = 0.16 -- engine and flywheel, kilogram square metres
local CLUTCH = 760 -- the most it carries, newton metres
local PEDAL = 0.7 -- half a pedal gives more than half of the pull, as in any quick car
local LAUNCH = 2200 -- revs by which a wide open throttle keeps the clutch waiting at a start
local CUT = 0.13 -- seconds without drive in a change of gear
local LOSS = 0.9

export type Gearbox = typeof(setmetatable(
	{} :: {
		Gear: number,
		SinceShift: number,
		Dropped: boolean, -- the last shift went down
		Wish: number, -- seconds for which a shift up has been wanted
		Turning: number, -- radians a second of the engine
		Boost: number,
		Cut: number, -- seconds of the change still to go
		Limited: boolean,
		Bite: number, -- 0 to 1, how far the clutch is let in
		Mood: number, -- the throttle as the box remembers it: quick to wake, slow to calm down
	},
	Gearbox
))

function Gearbox.new(): Gearbox
	return setmetatable({
		Gear = 1,
		SinceShift = 10,
		Dropped = false,
		Wish = 0,
		Turning = Gearbox.Idle / RPM,
		Boost = 0,
		Cut = 0,
		Limited = false,
		Bite = 0,
		Mood = 0,
	}, Gearbox)
end

-- Turns of the engine for one of a wheel in a gear, negative in reverse.
function Gearbox.Ratio(gear: number): number
	return if gear > 0 then RATIOS[gear] elseif gear < 0 then -REVERSE else 0
end

function Gearbox.Rpm(self: Gearbox): number
	return self.Turning * RPM
end

local function FullTorque(rpm: number): number
	local place = math.clamp(rpm / 1000, 0, #TORQUE - 1.001)
	local whole = math.floor(place)
	return TORQUE[whole + 1] + (TORQUE[whole + 2] - TORQUE[whole + 1]) * (place - whole)
end

function Gearbox.Into(self: Gearbox, gear: number)
	if gear == self.Gear then
		return
	end
	self.Dropped = gear < self.Gear
	self.Gear = gear
	self.SinceShift = 0
	self.Cut = CUT
	self.Bite = 0
end

-- Chooses the gear once a tick. `turning` is the speed of the wheels as the road gives it, not as a spinning tyre does,
-- so wheelspin does not shift the box up. `sliding` holds the gear in a drift.
function Gearbox.Choose(self: Gearbox, seconds: number, turning: number, throttle: number, brake: number, sliding: boolean, spinning: number)
	local gear = self.Gear
	self.Mood += (throttle - self.Mood) * math.min(1, seconds / (if throttle > self.Mood then 0.12 else 1.6))
	if gear < 1 or self.Cut > 0 then
		return
	end
	local rpm = math.abs(turning) * RATIOS[gear] * RPM
	local spunRpm = math.abs(spinning) * RATIOS[gear] * RPM
	-- Even a light foot keeps the turbo awake, as in a rally car; a road car would shift up at half of this.
	local up = 4300 + 2700 * self.Mood ^ 1.5
	-- A lifted foot holds the gear, and so does a shift down for a while: both are for the next bend, not for the road
	-- after it.
	if brake > 0.1 or throttle < 0.15 or (self.Dropped and self.SinceShift < 1.6) then
		up = Gearbox.Limiter - 500
	end
	local wants = rpm > up and not sliding
	-- On the limiter with nothing more to gain it goes up even in a slide, unless the next gear would bog.
	local stuck = spunRpm > Gearbox.Limiter - 150 and rpm * RATIOS[math.min(gear + 1, 6)] / RATIOS[gear] > 4300
	-- The wish must last, or a foot that comes back on gets a shift up and at once one down again.
	self.Wish = if wants then self.Wish + seconds else 0
	if gear < 6 and self.SinceShift > 0.45 and (stuck or wants and (self.Wish > 0.35 or rpm > 6700)) then
		self:Into(gear + 1)
		return
	end
	-- In a slide it drops at once to the gear that keeps the rear tyres turning over.
	-- They turn a third faster than the road there, so a gear lower than this would only meet the limiter.
	if sliding and gear > 2 and brake < 0.1 and self.SinceShift > 0.9 then
		local most = if throttle > 0.6 then 5000 else 4400
		local lowest = gear
		while lowest > 2 and rpm * RATIOS[lowest - 1] / RATIOS[gear] < most do
			lowest -= 1
		end
		if lowest < gear then
			self:Into(lowest)
			return
		end
	end
	if gear > 1 and self.SinceShift > (if throttle > 0.9 or brake > 0.3 then 0.22 else 0.6) then
		local lower = rpm * RATIOS[gear - 1] / RATIOS[gear]
		-- The way down sits far below the way up of the lower gear, so it never hunts between two.
		local down = 2300 + 1800 * self.Mood ^ 2
		if brake > 0.3 then
			down = 3700
		end
		if sliding then
			down = math.min(down, 2600)
		end
		if rpm < down and lower < 6300 then
			self:Into(gear - 1)
		end
	end
end

-- One small step. `reflected` is how freely the wheels take torque: radians a second gained at the box's input for one
-- newton metre second. Gives the torque at the wheels, all of them together.
--
-- `ease` is what the tyres can take, 0 to 1: it lets the clutch slip while the car gets going, and shuts the throttle
-- a little once it rolls.
function Gearbox.Step(self: Gearbox, step: number, pedal: number, ease: number, wheelTurning: number, freedom: number): number
	local ratio = Gearbox.Ratio(self.Gear)
	local input = wheelTurning * ratio
	local rpm = self.Turning * RPM
	self.SinceShift += step
	local slow = 1 - math.clamp(math.abs(input) * RPM / 3800, 0, 1)
	local throttle = pedal * (ease + (1 - ease) * slow)

	-- The turbo wakes with the throttle and sleeps slowly, as with an anti-lag it does.
	local wanted = throttle * math.clamp((rpm - 1200) / 1800, 0, 1)
	self.Boost += (wanted - self.Boost) * math.min(1, step / (if wanted > self.Boost then 0.16 else 0.5))

	if self.Cut > 0 then
		-- Between two gears the engine is led to the revs of the next: they fall going up and flare going down.
		self.Cut -= step
		local goal = math.clamp(math.abs(input) * RPM, Gearbox.Idle, Gearbox.Limiter) / RPM
		if goal > self.Turning then
			goal *= 1.05
		end
		self.Turning += (goal - self.Turning) * math.min(1, step / 0.035)
		self.Bite = 0
		return 0
	end

	if rpm > Gearbox.Limiter then
		self.Limited = true
	elseif rpm < Gearbox.Limiter - 130 then
		self.Limited = false
	end
	local pull = if self.Limited then 0 else throttle ^ PEDAL * FullTorque(rpm) * (0.7 + 0.3 * self.Boost)
	local drag = (18 + 0.0085 * rpm) * (1 - 0.6 * throttle)
	if rpm < Gearbox.Idle then
		pull += (Gearbox.Idle - rpm) * 0.9 + drag
	end

	-- The clutch lets go near idle, so the car stands in gear. From a standstill with the throttle wide open it waits
	-- for the revs where the engine pulls, and slips from there.
	local hold = math.clamp((rpm - 1250 - LAUNCH * throttle * slow) / 1500, 0, 1) * (1 - (1 - ease) * slow)
	self.Bite = math.min(1, self.Bite + step / 0.05)
	local most = if self.Gear == 0 then 0 else CLUTCH * hold * self.Bite
	-- What makes both sides turn alike by the end of this step, within what the plates hold.
	local push = pull - drag
	local carried = (self.Turning + push * step / INERTIA - input) / (step * (1 / INERTIA + freedom * ratio * ratio))
	carried = math.clamp(carried, -most, most)
	self.Turning = math.clamp(self.Turning + (push - carried) * step / INERTIA, 300 / RPM, 7600 / RPM)
	return carried * ratio * LOSS
end

return Gearbox
