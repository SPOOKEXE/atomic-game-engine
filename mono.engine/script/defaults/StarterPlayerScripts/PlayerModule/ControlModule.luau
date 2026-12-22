--!strict
-- The default control policy. It runs on the local player's client, bound at
-- `Enum.RenderPriority.Input`, and turns keys, sticks and touches into the
-- local character's move request: WASD, the arrows and the left stick walk
-- relative to the camera through `Player:Move(direction, true)`, and Space or
-- the A button holds `Humanoid.Jump`. The engine sends that to the authority.
-- Losing window focus stops the character. Disabled, it sends neutral input
-- once and then nothing.
--
-- Touch: on a touch screen, or after the first touch, it builds a ScreenGui
-- named TouchGui in the player's PlayerGui. A thumb landing in the walking
-- corner (the lower left; the bottom of an upright screen), outside any GUI
-- button, walks; every other finger is the camera's. JumpButton holds jump while
-- a finger is on it. Both sit inside the device's safe area. A game restyles them
-- by editing the TouchGui instances.
--
-- Movement modes, from the local player's settings:
--   DevTouchMovementMode     UserChoice and DynamicThumbstick put the stick
--                            where the thumb lands, Thumbstick keeps it at the
--                            bottom left, ClickToMove walks to a tapped point,
--                            Scriptable draws nothing and reads no touches.
--   DevComputerMovementMode  UserChoice and KeyboardMouse walk with the keys,
--                            ClickToMove also walks to a left-clicked point,
--                            Scriptable reads no keys.
-- Click-to-move walks in a straight line to the clicked point, with no path
-- around obstacles, and any key or stick input cancels it.
--
-- A game adds its own source (a vehicle, a replay) with `AddSource`: a
-- function returning a camera-relative move (X right, Z back, length at most
-- one) and whether to jump. Sources are summed with the built-in ones.
--
--   local controls = require(Players.LocalPlayer.PlayerScripts.PlayerModule):GetControls()
--   controls:Disable()
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local ControlModule = {}

-- Sticks below this read as centred.
local STICK_DEADZONE = 0.2
-- How far, in pixels, the thumb travels from the stick's centre for full speed.
local THUMBSTICK_RADIUS = 60
-- The fixed stick's gap from the screen's corner, in pixels.
local THUMBSTICK_MARGIN = 30
-- A click or tap shorter than this, in seconds, sets a click-to-move target.
local CLICK_SECONDS = 0.3
-- How close, in metres along the ground, counts as arrived.
local ARRIVE_DISTANCE = 1
-- The farthest a click-to-move ray looks for ground.
local CLICK_RANGE = 1000

export type Source = () -> (Vector3, boolean)

local enabled = false
local focused = true
local jumping = false
local sources: { [string]: Source } = {}
local connections: { RBXScriptConnection } = {}

-- Touch control state.
local touchGui: ScreenGui? = nil
local thumbBase: Frame? = nil
local thumbKnob: Frame? = nil
local jumpButton: TextButton? = nil
local thumbTouch: InputObject? = nil
local thumbOrigin = Vector2.new()
local thumbMove = Vector3.zero
local jumpTouches: { [InputObject]: boolean } = {}

-- Click-to-move state: the target in world space, and when the mouse went down.
local clickTarget: Vector3? = nil
local clickStarted = 0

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

local function rootOf(player: Player): BasePart?
	local humanoid = humanoidOf(player)
	if humanoid == nil then
		return nil
	end
	return humanoid.RootPart :: BasePart?
end

-- The local player's touch and computer movement modes.
local function modes(): (typeof(Enum.DevTouchMovementMode.UserChoice), typeof(Enum.DevComputerMovementMode.UserChoice))
	local player = localPlayer()
	if player == nil then
		return Enum.DevTouchMovementMode.UserChoice, Enum.DevComputerMovementMode.UserChoice
	end
	return player.DevTouchMovementMode, player.DevComputerMovementMode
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

-- --- touch controls ------------------------------------------------------------

local function screenSize(): Vector2
	local camera = workspace.CurrentCamera :: Camera?
	return if camera ~= nil then camera.ViewportSize else Vector2.new()
end

local function inside(gui: GuiObject?, point: Vector2): boolean
	if gui == nil or not gui.Visible then
		return false
	end
	local low = gui.AbsolutePosition
	local high = low + gui.AbsoluteSize
	return point.X >= low.X and point.Y >= low.Y and point.X <= high.X and point.Y <= high.Y
end

-- The corner and size of the safe area TouchGui is laid out in, in screen pixels.
local function touchArea(): (Vector2, Vector2)
	if touchGui ~= nil then
		return touchGui.AbsolutePosition, touchGui.AbsoluteSize
	end
	return Vector2.new(), screenSize()
end

-- Whether a finger landing at `point` takes the dynamic thumbstick: the left two
-- fifths of the lower two thirds, or the bottom two fifths of an upright screen.
-- Out to the screen's own edges, past the safe area.
local function inWalkingCorner(point: Vector2): boolean
	local low, size = touchArea()
	if size.Y > size.X then
		return point.Y >= low.Y + size.Y * 0.6
	end
	return point.X <= low.X + size.X * 0.4 and point.Y >= low.Y + size.Y / 3
end

-- Sizes the jump button for the screen: 70 pixels in a phone's corner, 120 and
-- higher up the side on a tablet.
local function layoutJump(gui: ScreenGui, jump: TextButton)
	local small = math.min(gui.AbsoluteSize.X, gui.AbsoluteSize.Y) <= 500
	local side = if small then 70 else 120
	jump.Size = UDim2.fromOffset(side, side)
	jump.Position = UDim2.new(1, 10 - side * 1.5, 1, if small then -side - 20 else -side * 1.75)
end

-- Where a fixed thumbstick sits: its centre in screen pixels, at the bottom left
-- of the safe area TouchGui is laid out in.
local function fixedOrigin(): Vector2
	local low, size = touchArea()
	local gap = THUMBSTICK_MARGIN + THUMBSTICK_RADIUS * 1.5
	return low + Vector2.new(gap, size.Y - gap)
end

-- Draws the stick at `origin` in screen pixels, with its knob pushed by `offset`.
local function placeThumb(origin: Vector2, offset: Vector2)
	local at = if touchGui ~= nil then origin - touchGui.AbsolutePosition else origin
	if thumbBase ~= nil then
		thumbBase.Position = UDim2.fromOffset(at.X, at.Y)
	end
	if thumbKnob ~= nil then
		thumbKnob.Position = UDim2.fromOffset(at.X + offset.X, at.Y + offset.Y)
	end
end

local function releaseThumb()
	thumbTouch = nil
	thumbMove = Vector3.zero
	local touchMode = modes()
	if touchMode == Enum.DevTouchMovementMode.Thumbstick then
		placeThumb(fixedOrigin(), Vector2.new())
	else
		if thumbBase ~= nil then
			thumbBase.Visible = false
		end
		if thumbKnob ~= nil then
			thumbKnob.Visible = false
		end
	end
end

-- Builds TouchGui once: a stick base and knob, and a jump button. Plain
-- instances, so a game may restyle or replace any of them.
local function buildTouchGui()
	if touchGui ~= nil and touchGui.Parent ~= nil then
		return
	end
	local player = localPlayer()
	local playerGui = if player then player:FindFirstChild("PlayerGui") else nil
	if playerGui == nil then
		return
	end
	local existing = playerGui:FindFirstChild("TouchGui")
	if existing ~= nil and existing:IsA("ScreenGui") then
		touchGui = existing :: ScreenGui
		thumbBase = existing:FindFirstChild("ThumbstickBase") :: Frame?
		thumbKnob = existing:FindFirstChild("ThumbstickKnob") :: Frame?
		jumpButton = existing:FindFirstChild("JumpButton") :: TextButton?
		return
	end

	local gui = Instance.new("ScreenGui")
	gui.Name = "TouchGui"
	gui.ResetOnSpawn = false

	local base = Instance.new("Frame")
	base.Name = "ThumbstickBase"
	base.AnchorPoint = Vector2.new(0.5, 0.5)
	base.Size = UDim2.fromOffset(THUMBSTICK_RADIUS * 2, THUMBSTICK_RADIUS * 2)
	base.BackgroundColor3 = Color3.new(0, 0, 0)
	base.BackgroundTransparency = 0.6
	base.Visible = false
	base.Parent = gui
	local baseCorner = Instance.new("UICorner")
	baseCorner.CornerRadius = UDim.new(0.5, 0)
	baseCorner.Parent = base

	local knob = Instance.new("Frame")
	knob.Name = "ThumbstickKnob"
	knob.AnchorPoint = Vector2.new(0.5, 0.5)
	knob.Size = UDim2.fromOffset(THUMBSTICK_RADIUS, THUMBSTICK_RADIUS)
	knob.BackgroundColor3 = Color3.new(1, 1, 1)
	knob.BackgroundTransparency = 0.3
	knob.Visible = false
	knob.Parent = gui
	local knobCorner = Instance.new("UICorner")
	knobCorner.CornerRadius = UDim.new(0.5, 0)
	knobCorner.Parent = knob

	local jump = Instance.new("TextButton")
	jump.Name = "JumpButton"
	jump.BackgroundColor3 = Color3.new(0, 0, 0)
	jump.BackgroundTransparency = 0.5
	jump.TextColor3 = Color3.new(1, 1, 1)
	jump.Text = "Jump"
	jump.TextSize = 20
	jump.Parent = gui
	local jumpCorner = Instance.new("UICorner")
	jumpCorner.CornerRadius = UDim.new(0.5, 0)
	jumpCorner.Parent = jump

	gui.Parent = playerGui
	layoutJump(gui, jump)
	gui:GetPropertyChangedSignal("AbsoluteSize"):Connect(function()
		layoutJump(gui, jump)
	end)
	touchGui = gui
	thumbBase = base
	thumbKnob = knob
	jumpButton = jump
end

-- Shows or hides the touch controls for the current mode.
local function showTouchControls(visible: boolean)
	local touchMode = modes()
	local sticks = touchMode ~= Enum.DevTouchMovementMode.Scriptable
		and touchMode ~= Enum.DevTouchMovementMode.ClickToMove
	if visible and touchMode ~= Enum.DevTouchMovementMode.Scriptable then
		buildTouchGui()
	end
	if touchGui == nil then
		return
	end
	touchGui.Enabled = visible and touchMode ~= Enum.DevTouchMovementMode.Scriptable
	if jumpButton ~= nil then
		jumpButton.Visible = sticks
	end
	if thumbTouch == nil then
		releaseThumb()
	end
	if sticks and touchMode == Enum.DevTouchMovementMode.Thumbstick and thumbBase ~= nil and thumbKnob ~= nil then
		thumbBase.Visible = true
		thumbKnob.Visible = true
	end
end

local function touchControlsActive(): boolean
	local touchMode = modes()
	return touchGui ~= nil and touchGui.Enabled and touchMode ~= Enum.DevTouchMovementMode.Scriptable
		and touchMode ~= Enum.DevTouchMovementMode.ClickToMove
end

-- --- click to move ---------------------------------------------------------------

-- The world ray through a screen point, from the current camera.
local function screenRay(point: Vector2, size: Vector2): (Vector3?, Vector3?)
	local camera = workspace.CurrentCamera :: Camera?
	if camera == nil or size.X <= 0 or size.Y <= 0 then
		return nil, nil
	end
	local slope = math.tan(math.rad(camera.FieldOfView) / 2)
	local x = (2 * point.X / size.X - 1) * slope * size.X / size.Y
	local y = (1 - 2 * point.Y / size.Y) * slope
	local frame = camera.CFrame
	return frame.Position, frame:VectorToWorldSpace(Vector3.new(x, y, -1)).Unit
end

-- Sets the click-to-move target where the ray through `point` meets the world.
local function clickTo(point: Vector2)
	local origin, direction = screenRay(point, screenSize())
	if origin == nil or direction == nil then
		return
	end
	local hit = workspace:Raycast(origin, direction * CLICK_RANGE)
	if hit ~= nil then
		clickTarget = hit.Position
	end
end

-- The world-space walk toward the click target, or nil once arrived.
local function clickMove(player: Player): Vector3?
	local target = clickTarget
	local root = rootOf(player)
	if target == nil or root == nil then
		return nil
	end
	local offset = target - root.Position
	local flat = Vector3.new(offset.X, 0, offset.Z)
	if flat.Magnitude <= ARRIVE_DISTANCE then
		clickTarget = nil
		return nil
	end
	return flat.Unit
end

-- --- input handlers -----------------------------------------------------------

local function onTouchStarted(input: InputObject, processed: boolean)
	showTouchControls(true)
	local point = Vector2.new(input.Position.X, input.Position.Y)
	if touchControlsActive() and inside(jumpButton, point) then
		jumpTouches[input] = true
		return
	end
	if processed or thumbTouch ~= nil or not touchControlsActive() then
		return
	end
	local touchMode = modes()
	if touchMode == Enum.DevTouchMovementMode.Thumbstick then
		local origin = fixedOrigin()
		if (point - origin).Magnitude > THUMBSTICK_RADIUS * 2 then
			return
		end
		thumbOrigin = origin
	else
		if not inWalkingCorner(point) then
			return
		end
		thumbOrigin = point
	end
	thumbTouch = input
	clickTarget = nil
	if thumbBase ~= nil and thumbKnob ~= nil then
		thumbBase.Visible = true
		thumbKnob.Visible = true
	end
	placeThumb(thumbOrigin, Vector2.new())
end

local function onTouchMoved(input: InputObject, _processed: boolean)
	if input ~= thumbTouch then
		return
	end
	local offset = Vector2.new(input.Position.X, input.Position.Y) - thumbOrigin
	if offset.Magnitude > THUMBSTICK_RADIUS then
		offset = offset.Unit * THUMBSTICK_RADIUS
	end
	placeThumb(thumbOrigin, offset)
	local stick = Vector3.new(offset.X, 0, offset.Y) / THUMBSTICK_RADIUS
	thumbMove = if stick.Magnitude >= STICK_DEADZONE then stick else Vector3.zero
end

local function onTouchEnded(input: InputObject, _processed: boolean)
	jumpTouches[input] = nil
	if input == thumbTouch then
		releaseThumb()
	end
end

local function onTouchTap(positions: { Vector2 }, processed: boolean)
	local touchMode = modes()
	if not processed and touchMode == Enum.DevTouchMovementMode.ClickToMove and positions[1] ~= nil then
		clickTo(positions[1])
	end
end

local function onInputBegan(input: InputObject, processed: boolean)
	if not processed and input.UserInputType == Enum.UserInputType.MouseButton1 then
		clickStarted = os.clock()
	end
end

local function onInputEnded(input: InputObject, processed: boolean)
	if processed or input.UserInputType ~= Enum.UserInputType.MouseButton1 then
		return
	end
	local _, computerMode = modes()
	if computerMode == Enum.DevComputerMovementMode.ClickToMove and os.clock() - clickStarted <= CLICK_SECONDS then
		clickTo(UserInputService:GetMouseLocation())
	end
end

local function onLastInputTypeChanged(lastType: typeof(Enum.UserInputType.Touch))
	if lastType == Enum.UserInputType.Touch then
		showTouchControls(true)
	elseif
		lastType == Enum.UserInputType.Keyboard
		or lastType == Enum.UserInputType.MouseButton1
		or lastType == Enum.UserInputType.MouseMovement
	then
		if touchGui ~= nil and thumbTouch == nil then
			showTouchControls(false)
		end
	end
end

local function step(_delta: number)
	local player = localPlayer()
	if player == nil then
		return
	end
	local _, computerMode = modes()
	local move = Vector3.zero
	local jump = false
	if focused then
		if computerMode ~= Enum.DevComputerMovementMode.Scriptable then
			for _, binding in KEYS do
				if UserInputService:IsKeyDown(binding.key :: any) then
					move += binding.move
				end
			end
			jump = UserInputService:IsKeyDown(Enum.KeyCode.Space)
		end
		local stick, button = gamepad()
		move += stick
		jump = jump or button
		move += thumbMove
		jump = jump or next(jumpTouches) ~= nil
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
	if move.Magnitude > 0 then
		clickTarget = nil
	end
	local walk = if focused and move.Magnitude == 0 then clickMove(player) else nil
	if walk ~= nil then
		player:Move(walk, false)
	else
		player:Move(move, true)
	end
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
	table.insert(connections, UserInputService.TouchStarted:Connect(onTouchStarted))
	table.insert(connections, UserInputService.TouchMoved:Connect(onTouchMoved))
	table.insert(connections, UserInputService.TouchEnded:Connect(onTouchEnded))
	table.insert(connections, UserInputService.TouchTap:Connect(onTouchTap))
	table.insert(connections, UserInputService.InputBegan:Connect(onInputBegan))
	table.insert(connections, UserInputService.InputEnded:Connect(onInputEnded))
	table.insert(connections, UserInputService.LastInputTypeChanged:Connect(onLastInputTypeChanged))
	if UserInputService.TouchEnabled then
		showTouchControls(true)
	end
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
	releaseThumb()
	table.clear(jumpTouches)
	clickTarget = nil
	if touchGui ~= nil then
		touchGui.Enabled = false
	end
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

-- The ScreenGui holding the touch controls, once one has been built.
function ControlModule:GetTouchGui(): ScreenGui?
	return touchGui
end

-- Whether a finger is the thumbstick's or the jump button's. The camera leaves
-- those alone.
function ControlModule:OwnsTouch(input: InputObject): boolean
	return input == thumbTouch or jumpTouches[input] == true
end

-- Walks in a straight line to `target`, as a click does in ClickToMove.
-- Any key, stick or thumb input cancels it.
function ControlModule:MoveTo(target: Vector3)
	clickTarget = target
end

return ControlModule
