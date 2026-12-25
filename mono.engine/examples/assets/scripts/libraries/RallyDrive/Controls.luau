--!strict
-- What the player holds down, as pedals and a wheel. Keys and pads end in the same three numbers, and so does the
-- demo's own driver (`Pilot`), which uses this as a pad with no hands on it.

-- The types' own list of services leaves this one out.
local GuiService = (game :: any):GetService("GuiService") :: GuiService
local UserInputService = game:GetService("UserInputService")

local Vehicle = require(script.Parent.Vehicle)

local Controls = {}
Controls.__index = Controls

-- What is held of the keys.
export type Keys = { Left: boolean, Right: boolean, Go: boolean, Stop: boolean, Pull: boolean }

-- What the hands feel of the car: metres a second forwards, the angle of its slide and how fast it turns, in radians and
-- positive to the right.
export type Motion = { Speed: number, Drift: number, Yaw: number }

-- A pad as the demo's own driver holds it.
export type Pad = { Stick: number, Throttle: number, Brake: number, Handbrake: boolean }

export type Controls = typeof(setmetatable(
	{} :: {
		Input: Vehicle.Input,
		Pads: { [string]: Pad }, -- how each pad was held when it last moved
		Moved: string?, -- the pad that moved last
		OnPad: boolean, -- it was used after the keys
		OnReset: () -> (),
		OnCamera: () -> (),
	},
	Controls
))

local DEAD, SQUEEZE = 0.14, 0.05 -- what a stick and a trigger may stand off their rest without being touched
local MOVED = 0.02 -- of the way, before a stick or a trigger counts as moved

-- A key is all or nothing and people see 0.2 s late, so between a key and the wheel stands a hand that helps. Without it a
-- car on keys weaves by 20 degrees at 85 km/h and a slide never ends. A pad does without it.
local LEAST_LOCK = 0.6 -- of the wheel's lock at speed, reached between these two, in metres a second
local LOCK_FROM, LOCK_TO = 12, 36
local TURN_IN, TURN_IN_SLOWER = 7, 40 -- locks a second for a key held, half of it at this speed
local LET_GO = 12 -- and for the way back
local CASTER, CASTER_FROM = 0.4, math.rad(2) -- the wheel turns towards the way the car goes, past this angle
local DAMPING = 0.3 -- and against a turn that nobody asked for
local BEND = 4.7 -- metres a second squared that a held key asks for
local LIGHT = 0.4 -- of that help for a driver who holds a slide on purpose
local TAIL_FROM, TAIL_OUT = math.rad(6), math.rad(14)

function Controls.new(onReset: () -> (), onCamera: () -> ()): Controls
	local self = setmetatable({
		Input = { Steer = 0, Throttle = 0, Brake = 0, Handbrake = false },
		Pads = {},
		Moved = nil :: string?,
		OnPad = false,
		OnReset = onReset,
		OnCamera = onCamera,
	}, Controls)
	UserInputService.InputBegan:Connect(function(input: InputObject, taken: boolean)
		-- Typed into a text box, or pressed behind the client's menu.
		if taken or GuiService.MenuIsOpen then
			return
		end
		local key = input.KeyCode
		if key == Enum.KeyCode.R or key == Enum.KeyCode.ButtonY then
			self.OnReset()
		elseif key == Enum.KeyCode.C or key == Enum.KeyCode.ButtonX then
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

local function Squeezed(trigger: number): number
	return math.clamp((trigger - SQUEEZE) / (1 - SQUEEZE), 0, 1)
end

local function ReadPad(which: Enum_UserInputType): Pad
	local pad: Pad = { Stick = 0, Throttle = 0, Brake = 0, Handbrake = false }
	for _, input in UserInputService:GetGamepadState(which) do
		if input.KeyCode == Enum.KeyCode.Thumbstick1 then
			local push = input.Position.X
			local size = math.clamp((math.abs(push) - DEAD) / (1 - DEAD), 0, 1)
			-- Gentle near the middle, where a stick is hard to hold still.
			pad.Stick = math.sign(push) * size ^ 1.6
		elseif input.KeyCode == Enum.KeyCode.ButtonR2 then
			pad.Throttle = Squeezed(input.Position.Z)
		elseif input.KeyCode == Enum.KeyCode.ButtonL2 then
			pad.Brake = Squeezed(input.Position.Z)
		end
	end
	pad.Handbrake = UserInputService:IsGamepadButtonDown(which, Enum.KeyCode.ButtonA)
	return pad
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

-- Moves pedals and wheel for the keys held, as a foot and two hands would.
function Controls.Hands(input: Vehicle.Input, keys: Keys, seconds: number, car: Motion)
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
	input.Throttle = Toward(input.Throttle, if keys.Go then 1 else 0, (if keys.Go then 6 else 12) * seconds)
	input.Brake = Toward(input.Brake, if keys.Stop then 1 else 0, (if keys.Stop then 7 else 14) * seconds)
	input.Handbrake = keys.Pull
end

-- Reads keys and pads: a key held comes first, and with none held whatever was used last. So a pad that only lies there
-- does not take the hand's help from a player on keys. `pilot` drives until somebody touches a key.
function Controls.Step(self: Controls, seconds: number, car: Motion, pilot: Pad?): Vehicle.Input
	local input = self.Input
	local keys: Keys = {
		Left = Down(Enum.KeyCode.A, Enum.KeyCode.Left),
		Right = Down(Enum.KeyCode.D, Enum.KeyCode.Right),
		Go = Down(Enum.KeyCode.W, Enum.KeyCode.Up),
		Stop = Down(Enum.KeyCode.S, Enum.KeyCode.Down),
		Pull = UserInputService:IsKeyDown(Enum.KeyCode.Space),
	}
	local pad = pilot or LastPad(self)
	local keyed = keys.Left or keys.Right or keys.Go or keys.Stop or keys.Pull
	if keyed then
		self.OnPad = false
	elseif pad ~= nil and (pad.Stick ~= 0 or pad.Throttle > 0 or pad.Brake > 0 or pad.Handbrake) then
		self.OnPad = true
	end
	if pad ~= nil and (pilot ~= nil or self.OnPad) and not keyed then
		input.Steer = Toward(input.Steer, pad.Stick, 9 * seconds)
		input.Throttle, input.Brake, input.Handbrake = pad.Throttle, pad.Brake, pad.Handbrake
		return input
	end
	Controls.Hands(input, keys, seconds, car)
	return input
end

return Controls
