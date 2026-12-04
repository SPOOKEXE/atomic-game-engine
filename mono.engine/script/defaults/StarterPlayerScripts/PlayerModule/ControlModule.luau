--!strict
-- The default control policy. It runs on the local player's client, bound at
-- `Enum.RenderPriority.Input`, and turns keys and sticks into the local
-- character's move request: WASD, the arrows and the left stick walk relative
-- to the camera through `Player:Move(direction, true)`, and Space or the A
-- button holds `Humanoid.Jump`. The engine sends that to the authority. Losing
-- window focus stops the character. Disabled, it sends neutral input once and
-- then nothing.
--
-- A game adds its own source (touch, a vehicle, a replay) with `AddSource`: a
-- function returning a camera-relative move (X right, Z back, length at most
-- one) and whether to jump. Sources are summed with the keyboard and sticks.
--
--   local controls = require(Players.LocalPlayer.PlayerScripts.PlayerModule):GetControls()
--   controls:Disable()
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local ControlModule = {}

-- Sticks below this read as centred.
local STICK_DEADZONE = 0.2

export type Source = () -> (Vector3, boolean)

local enabled = false
local focused = true
local jumping = false
local sources: { [string]: Source } = {}
local connections: { RBXScriptConnection } = {}

local KEYS: { { key: EnumItem, move: Vector3 } } = {
	{ key = Enum.KeyCode.W, move = Vector3.new(0, 0, -1) },
	{ key = Enum.KeyCode.Up, move = Vector3.new(0, 0, -1) },
	{ key = Enum.KeyCode.S, move = Vector3.new(0, 0, 1) },
	{ key = Enum.KeyCode.Down, move = Vector3.new(0, 0, 1) },
	{ key = Enum.KeyCode.A, move = Vector3.new(-1, 0, 0) },
	{ key = Enum.KeyCode.Left, move = Vector3.new(-1, 0, 0) },
	{ key = Enum.KeyCode.D, move = Vector3.new(1, 0, 0) },
	{ key = Enum.KeyCode.Right, move = Vector3.new(1, 0, 0) },
}

local function localPlayer(): Player?
	return Players.LocalPlayer :: Player?
end

local function humanoidOf(player: Player): Humanoid?
	local character = player.Character
	if character == nil then
		return nil
	end
	return character:FindFirstChildOfClass("Humanoid") :: Humanoid?
end

local function activeGamepad(): EnumItem?
	local pads = UserInputService:GetConnectedGamepads()
	local last = UserInputService:GetLastInputType()
	for _, pad in pads do
		if pad == last then
			return pad
		end
	end
	return pads[1]
end

-- The left stick as a camera-relative move, and whether A is held.
local function gamepad(): (Vector3, boolean)
	local pad = activeGamepad()
	if pad == nil then
		return Vector3.zero, false
	end
	local move = Vector3.zero
	local jump = false
	for _, input in UserInputService:GetGamepadState(pad :: any) do
		if input.KeyCode == Enum.KeyCode.Thumbstick1 then
			-- The stick reads down as positive, which is backward.
			local stick = Vector3.new(input.Position.X, 0, input.Position.Y)
			if stick.Magnitude >= STICK_DEADZONE then
				move = stick
			end
		elseif input.KeyCode == Enum.KeyCode.ButtonA then
			jump = true
		end
	end
	return move, jump
end

local function setJump(player: Player, held: boolean)
	if held == jumping then
		return
	end
	local humanoid = humanoidOf(player)
	if humanoid ~= nil then
		humanoid.Jump = held
	end
	jumping = held
end

local function step(_delta: number)
	local player = localPlayer()
	if player == nil then
		return
	end
	local move = Vector3.zero
	local jump = false
	if focused then
		for _, binding in KEYS do
			if UserInputService:IsKeyDown(binding.key :: any) then
				move += binding.move
			end
		end
		jump = UserInputService:IsKeyDown(Enum.KeyCode.Space)
		local stick, button = gamepad()
		move += stick
		jump = jump or button
		for _, source in sources do
			local extra, wantsJump = source()
			move += extra
			jump = jump or wantsJump
		end
	end
	-- Two keys at once are not faster than one.
	if move.Magnitude > 1 then
		move = move.Unit
	end
	player:Move(move, true)
	setJump(player, jump)
end

-- Starts reading input.
function ControlModule:Enable()
	if enabled then
		return
	end
	enabled = true
	focused = true
	RunService:BindToRenderStep("ControlModule", Enum.RenderPriority.Input, step)
	-- The belt under the client's own key clearing: an alt-tab while W is held
	-- must not leave the character walking.
	table.insert(
		connections,
		UserInputService.WindowFocusReleased:Connect(function()
			focused = false
		end)
	)
	table.insert(
		connections,
		UserInputService.WindowFocused:Connect(function()
			focused = true
		end)
	)
end

-- Stops reading input and sends the character neutral input.
function ControlModule:Disable()
	if not enabled then
		return
	end
	enabled = false
	RunService:UnbindFromRenderStep("ControlModule")
	for _, connection in connections do
		connection:Disconnect()
	end
	table.clear(connections)
	local player = localPlayer()
	if player ~= nil then
		player:Move(Vector3.zero, false)
		setJump(player, false)
	end
end

-- `Enable` or `Disable` by flag.
function ControlModule:SetEnabled(on: boolean)
	if on then
		ControlModule:Enable()
	else
		ControlModule:Disable()
	end
end

-- Whether the module is reading input.
function ControlModule:IsEnabled(): boolean
	return enabled
end

-- Adds a move source under `name`, replacing one of the same name.
function ControlModule:AddSource(name: string, source: Source)
	sources[name] = source
end

-- Removes the move source `name`.
function ControlModule:RemoveSource(name: string)
	sources[name] = nil
end

return ControlModule
