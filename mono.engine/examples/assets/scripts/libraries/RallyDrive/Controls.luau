--!strict
-- What the player holds down, as pedals and a wheel. Keys and pads end in the same three numbers, and so does the
-- demo's own driver (`Pilot`), which uses this as a pad with no hands on it.

-- The types' own list of services leaves this one out.
local GuiService = (game :: any):GetService("GuiService") :: GuiService
local InputActionService = (game :: any):GetService("InputActionService")
local UserInputService = game:GetService("UserInputService")

local Vehicle = require(script.Parent.Vehicle)

local Controls = {}
Controls.__index = Controls

-- What is held of the keys.
export type Keys = { Left: boolean, Right: boolean, Go: boolean, Stop: boolean, Pull: boolean }

-- What the hands feel of the car: metres a second forwards, the angle of its slide and how fast it turns, in radians and
-- positive to the right.
export type Motion = { Speed: number, Drift: number, Yaw: number }

-- A pad as it is held. The demo's own driver has no use for the cross, which is all or nothing as keys are.
export type Pad = { Stick: number, Throttle: number, Brake: number, Handbrake: boolean, Left: boolean?, Right: boolean? }

export type Controls = typeof(setmetatable(
	{} :: {
		Input: Vehicle.Input,
		Pads: { [string]: Pad }, -- how each pad was held when it last moved
		Moved: string?, -- the pad that moved last
		Held: { [string]: boolean }, -- the pads' own two buttons that were down in the last tick
		OnPad: boolean, -- it was used after the keys
		Buzzed: number, -- seconds since the pad's motors were last told
		Sticks: { [string]: Vector3 }, -- how each pad's right stick stood when it last moved
		Looks: string?, -- the pad whose right stick moved last
		Grabbed: boolean, -- the right mouse button holds the pointer
		OnReset: () -> (),
		OnCamera: () -> (),
	},
	Controls
))

local DEAD, SQUEEZE = 0.14, 0.05 -- what a stick and a trigger may stand off their rest without being touched
local ROUND = 0.15 -- and the right stick, all round
local MOVED = 0.02 -- of the way, before a stick or a trigger counts as moved

-- A key is all or nothing and people see 0.2 s late, so between a key and the wheel stands a hand that helps. Without it a
-- car on keys weaves from one side of its lane to the other. A pad does without it.
local LEAST_LOCK = 0.65 -- of the wheel's lock at speed, reached between these two, in metres a second
local LOCK_FROM, LOCK_TO = 12, 36
local TURN_IN, TURN_IN_SLOWER = 7, 40 -- locks a second for a key held, half of it at this speed
local LET_GO = 12 -- and for the way back
-- Shares of a pedal a second, down and up. Triggers go through this too: on many pads they are plain buttons.
local PRESS_GO, LIFT_GO, PRESS_STOP, LIFT_STOP = 6, 12, 7, 14
local CASTER, CASTER_FROM = 0.4, math.rad(2) -- the wheel turns towards the way the car goes, past this angle
local DAMPING = 0.3 -- and against a turn that nobody asked for
local BEND = 8 -- metres a second squared that a held key asks for
local LIGHT = 0.4 -- of that help for a driver who holds a slide on purpose
local TAIL_FROM, TAIL_OUT = math.rad(6), math.rad(14)
local MOUSE = 0.0035 -- radians for each pixel, as the engine's own camera turns

function Controls.new(onReset: () -> (), onCamera: () -> ()): Controls
	local self = setmetatable({
		Input = { Steer = 0, Throttle = 0, Brake = 0, Handbrake = false },
		Pads = {},
		Moved = nil :: string?,
		Held = {},
		OnPad = false,
		Buzzed = 0,
		Sticks = {},
		Looks = nil :: string?,
		Grabbed = false,
		OnReset = onReset,
		OnCamera = onCamera,
	}, Controls)
	UserInputService.InputBegan:Connect(function(input: InputObject, taken: boolean)
		-- Typed into a text box, or pressed behind the client's menu.
		if taken or GuiService.MenuIsOpen then
			return
		end
		local key = input.KeyCode
		if input.UserInputType == Enum.UserInputType.Keyboard then
			self.OnPad = false
		end
		if key == Enum.KeyCode.R then
			self.OnReset()
		elseif key == Enum.KeyCode.C then
			self.OnCamera()
		end
	end)
	return self
end

local function Down(key: Enum_KeyCode, other: Enum_KeyCode): boolean
	return UserInputService:IsKeyDown(key) or UserInputService:IsKeyDown(other)
end

local function Toward(value: number, goal: number, step: number): number
	return value + math.clamp(goal - value, -step, step)
end

local function Past(value: number, rest: number): number
	return math.clamp((value - rest) / (1 - rest), 0, 1)
end

local function ReadPad(which: Enum_UserInputType): Pad
	local pad: Pad = { Stick = 0, Throttle = 0, Brake = 0, Handbrake = false }
	for _, input in UserInputService:GetGamepadState(which) do
		local key, at = input.KeyCode, input.Position
		if key == Enum.KeyCode.Thumbstick1 then
			-- Gentle near the middle, where a stick is hard to hold still.
			pad.Stick = math.sign(at.X) * Past(math.abs(at.X), DEAD) ^ 1.6
		elseif key == Enum.KeyCode.ButtonR2 then
			pad.Throttle = Past(at.Z, SQUEEZE)
		elseif key == Enum.KeyCode.ButtonL2 then
			pad.Brake = Past(at.Z, SQUEEZE)
		end
	end
	local function Held(key: Enum_KeyCode): boolean
		return UserInputService:IsGamepadButtonDown(which, key)
	end
	pad.Handbrake = Held(Enum.KeyCode.ButtonA) or Held(Enum.KeyCode.ButtonR1)
	pad.Left, pad.Right = Held(Enum.KeyCode.DPadLeft), Held(Enum.KeyCode.DPadRight)
	return pad
end

-- The pads' buttons for the start line and the camera. They are looked at once a tick and not waited for: the engine tells
-- of a pad's button only when a tick falls into the very frame of the press, and at 240 frames a second three of four do not.
local function Tap(self: Controls)
	for _, which in UserInputService:GetConnectedGamepads() do
		for key, act in { [Enum.KeyCode.ButtonY] = self.OnReset, [Enum.KeyCode.ButtonX] = self.OnCamera } do
			local name = `{which.Name} {key.Name}`
			local down = UserInputService:IsGamepadButtonDown(which, key)
			if down and not self.Held[name] and not GuiService.MenuIsOpen then
				self.Moved, self.OnPad = which.Name, true
				act()
			end
			self.Held[name] = down
		end
	end
end

-- The pad that moved last, whichever place it has: a forgotten one may be plugged in before it, and one that lies on its
-- stick is held but does not move. One that goes is forgotten.
local function LastPad(self: Controls): Pad?
	local there: { [string]: Pad } = {}
	for _, which in UserInputService:GetConnectedGamepads() do
		local name = which.Name
		local pad, before = ReadPad(which), self.Pads[name]
		there[name] = pad
		if before == nil then
			self.Pads[name] = pad
		elseif
			math.abs(pad.Stick - before.Stick) > MOVED
			or math.abs(pad.Throttle - before.Throttle) > MOVED
			or math.abs(pad.Brake - before.Brake) > MOVED
			or pad.Handbrake ~= before.Handbrake
			or pad.Left ~= before.Left
			or pad.Right ~= before.Right
		then
			self.Pads[name], self.Moved = pad, name
		end
	end
	for name in self.Pads do
		if there[name] == nil then
			self.Pads[name] = nil
		end
	end
	local moved = self.Moved
	if moved == nil then
		return nil
	end
	local pad = there[moved]
	if pad == nil then
		self.Moved, self.OnPad = nil, false
	end
	return pad
end

-- Where the player looks, to be asked once a drawn frame: how far the right stick is pushed, 0 to 1, and radians that the
-- mouse has turned the view since the last frame, or nil while its right button is up. Right and up are positive.
function Controls.Look(self: Controls): (Vector2, Vector2?)
	local menu = GuiService.MenuIsOpen
	local there: { [string]: Vector3 } = {}
	for _, which in UserInputService:GetConnectedGamepads() do
		for _, input in UserInputService:GetGamepadState(which) do
			if input.KeyCode == Enum.KeyCode.Thumbstick2 then
				local name, at = which.Name, input.Position
				local before = self.Sticks[name] or at
				there[name] = before
				if (at - before).Magnitude > MOVED then
					there[name], self.Looks = at, name
				end
				-- A stick that moved less than that is still where it is.
				if self.Looks == name then
					there[name] = at
				end
			end
		end
	end
	self.Sticks = there
	local stick = Vector2.zero
	local at = if self.Looks ~= nil then there[self.Looks] else nil
	if at == nil then
		self.Looks = nil
	elseif not menu then
		-- Up is below zero here. Gentle near the middle.
		local pushed = Vector2.new(at.X, -at.Y)
		local far = pushed.Magnitude
		if far > ROUND then
			stick = pushed / far * Past(math.min(far, 1), ROUND) ^ 1.6
		end
	end

	local grabs = not menu and UserInputService:IsMouseButtonPressed(Enum.UserInputType.MouseButton2)
	if grabs ~= self.Grabbed then
		self.Grabbed = grabs
		UserInputService.MouseBehavior = if grabs then Enum.MouseBehavior.LockCurrentPosition else Enum.MouseBehavior.Default
	end
	if not grabs then
		return stick, nil
	end
	local moved = UserInputService:GetMouseDelta()
	return stick, Vector2.new(moved.X, -moved.Y) * MOUSE
end

-- Turns the wheel for what is held, as two hands would.
local function Turn(input: Vehicle.Input, keys: Keys, seconds: number, car: Motion)
	local goal = (if keys.Right then 1 else 0) - (if keys.Left then 1 else 0)
	local speed = math.abs(car.Speed)
	-- 1 with the tail out or on its way: the whole lock is there to throw the car and to catch it.
	local loose = if keys.Pull then 1 else math.clamp((math.abs(car.Drift) - TAIL_FROM) / (TAIL_OUT - TAIL_FROM), 0, 1)
	local lock = 1 - (1 - LEAST_LOCK) * (1 - loose) * math.clamp((speed - LOCK_FROM) / (LOCK_TO - LOCK_FROM), 0, 1)
	local wheel = goal * lock
	if car.Speed > 6 and not keys.Pull then
		local caster = math.max(0, math.abs(car.Drift) - CASTER_FROM) * math.sign(car.Drift) * CASTER
		local calm = (wheel * BEND / speed - car.Yaw) * DAMPING
		-- Steering into a slide, or throttle alone in one, means to keep it.
		local kept = loose > 0 and (goal * car.Drift < 0 or (goal == 0 and keys.Go))
		local help = (caster + calm) * math.min(1, (speed - 6) / 6) * (if kept then LIGHT else 1)
		wheel = math.clamp(wheel + help / Vehicle.Reach(car.Speed), -1, 1)
	end
	local further = goal ~= 0 and wheel * input.Steer >= 0 and math.abs(wheel) > math.abs(input.Steer)
	local rate = if further then TURN_IN / (1 + speed / TURN_IN_SLOWER) else LET_GO
	input.Steer = Toward(input.Steer, wheel, (rate + (LET_GO - rate) * loose) * seconds)
end

local function Press(input: Vehicle.Input, throttle: number, brake: number, seconds: number)
	input.Throttle = Toward(input.Throttle, throttle, (if throttle > input.Throttle then PRESS_GO else LIFT_GO) * seconds)
	input.Brake = Toward(input.Brake, brake, (if brake > input.Brake then PRESS_STOP else LIFT_STOP) * seconds)
end

-- Moves pedals and wheel for the keys held, as a foot and two hands would.
function Controls.Hands(input: Vehicle.Input, keys: Keys, seconds: number, car: Motion)
	Turn(input, keys, seconds, car)
	Press(input, if keys.Go then 1 else 0, if keys.Stop then 1 else 0, seconds)
	input.Handbrake = keys.Pull
end

-- Reads keys and pads: a key held comes first, and with none held whatever was used last. So a pad that only lies there
-- does not take the hand's help from a player on keys. `pilot` drives until somebody touches a key.
function Controls.Step(self: Controls, seconds: number, car: Motion, pilot: Pad?): Vehicle.Input
	Tap(self)
	local input = self.Input
	local keys: Keys = {
		Left = Down(Enum.KeyCode.A, Enum.KeyCode.Left),
		Right = Down(Enum.KeyCode.D, Enum.KeyCode.Right),
		Go = Down(Enum.KeyCode.W, Enum.KeyCode.Up),
		Stop = Down(Enum.KeyCode.S, Enum.KeyCode.Down),
		Pull = UserInputService:IsKeyDown(Enum.KeyCode.Space),
	}
	if keys.Left or keys.Right or keys.Go or keys.Stop or keys.Pull then
		self.OnPad = false
		Controls.Hands(input, keys, seconds, car)
		return input
	end
	if pilot ~= nil then
		input.Steer = Toward(input.Steer, pilot.Stick, 9 * seconds)
		input.Throttle, input.Brake, input.Handbrake = pilot.Throttle, pilot.Brake, pilot.Handbrake
		return input
	end
	local pad = LastPad(self)
	if pad ~= nil and (pad.Stick ~= 0 or pad.Throttle > 0 or pad.Brake > 0 or pad.Handbrake or pad.Left or pad.Right) then
		self.OnPad = true
	end
	if pad == nil or not self.OnPad then
		Controls.Hands(input, keys, seconds, car)
		return input
	end
	if pad.Left or pad.Right then
		local cross: Keys = { Left = pad.Left == true, Right = pad.Right == true, Go = pad.Throttle > 0.3, Stop = pad.Brake > 0.3, Pull = pad.Handbrake }
		Turn(input, cross, seconds, car)
	else
		input.Steer = Toward(input.Steer, pad.Stick, 9 * seconds)
	end
	Press(input, pad.Throttle, pad.Brake, seconds)
	input.Handbrake = pad.Handbrake
	return input
end

-- What the pad's motors make of the drive: `slide` 0 to 1, and `lost`, the metres a second that a blow has just taken. The
-- engine keeps a pad still that has none, or that is not in use.
function Controls.Feel(self: Controls, slide: number, lost: number, seconds: number)
	self.Buzzed += seconds
	if not self.OnPad then
		return
	end
	if lost > 0 then
		InputActionService:PlayRumble({ Low = math.clamp(0.3 + lost / 3, 0, 1), High = 0.5, Seconds = 0.22 })
	elseif slide > 0.15 and self.Buzzed > 0.1 then
		self.Buzzed = 0
		-- Longer than the time between two, so the motors run on without a gap.
		InputActionService:PlayRumble({ Low = 0.12 * slide, High = 0.4 * slide, Seconds = 0.16 })
	end
end

return Controls
