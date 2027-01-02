--!strict
-- The default control policy. It runs on the local player's client, bound at
-- `Enum.RenderPriority.Input`, and turns the `Move` and `Jump` input actions into
-- the local character's move request, relative to the camera, through
-- `Player:Move(direction, true)` and `Humanoid.Jump`. The engine sends that to the
-- authority. Losing window focus stops the character. Disabled, it sends neutral
-- input once and then nothing.
--
-- What asks for the actions is the input map's to say (WASD, the arrows, the left
-- stick, Space and the A button by default), so a game's own map and a player's
-- rebinding both reach the character. See docs/engine/INPUT_ACTIONS.md.
--
-- Touch: on a touch screen, or after the first touch, it builds a ScreenGui
-- named TouchGui in the player's PlayerGui and draws the input map's touch controls
-- in it: a button is `<name>Button`, a stick `<name>Base` and `<name>Knob`. The
-- default map has a stick called Thumbstick, which walks under a thumb that lands in
-- the lower left (the bottom of an upright screen), and a button called Jump. Every
-- finger that no control has is the camera's. Which finger has what is
-- `InputActionService`'s to say, and where a control is the map's. A game restyles
-- them by editing the TouchGui instances, and a button that was moved is pressed
-- where it is.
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
local InputActionService = game:GetService("InputActionService")

local ControlModule = {}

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

-- How see-through each part of a touch control is at full opacity.
local BUTTON_TRANSPARENCY = 0.5
local BASE_TRANSPARENCY = 0.6
local KNOB_TRANSPARENCY = 0.3

-- What shows one touch control, and what it was last drawn as.
type Drawn = {
	Button: GuiButton?,
	Base: GuiObject?,
	Knob: GuiObject?,
	-- Whether this module made them. It moves and fades nobody else's buttons.
	Made: boolean,
	At: Vector2?,
	Size: number,
	Opacity: number,
}

-- Touch control state.
local touchGui: ScreenGui? = nil
local touchShown = false
local drawn: { [string]: Drawn } = {}
-- The touch mode the controls were last set up for.
local touchMode: typeof(Enum.DevTouchMovementMode.UserChoice)? = nil

-- Click-to-move state: the target in world space, and when the mouse went down.
local clickTarget: Vector3? = nil
local clickStarted = 0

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

-- Whether a control path is a key or a mouse button's.
local function isComputerControl(path: string): boolean
	return string.find(path, "^keyboard/") ~= nil or string.find(path, "^mouse/") ~= nil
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

-- Finds TouchGui, or makes it. Plain instances, so a game may restyle or replace any
-- of them, or bring a TouchGui of its own.
local function findTouchGui(): ScreenGui?
	if touchGui ~= nil and touchGui.Parent ~= nil then
		return touchGui
	end
	table.clear(drawn)
	touchGui = nil
	local player = localPlayer()
	local playerGui = if player then player:FindFirstChild("PlayerGui") else nil
	if playerGui == nil then
		return nil
	end
	local existing = playerGui:FindFirstChild("TouchGui")
	if existing ~= nil and existing:IsA("ScreenGui") then
		touchGui = existing :: ScreenGui
		return touchGui
	end
	local gui = Instance.new("ScreenGui")
	gui.Name = "TouchGui"
	gui.ResetOnSpawn = false
	gui.Parent = playerGui
	touchGui = gui
	return gui
end

local function round(object: GuiObject)
	object.AnchorPoint = Vector2.new(0.5, 0.5)
	local corner = Instance.new("UICorner")
	corner.CornerRadius = UDim.new(0.5, 0)
	corner.Parent = object
end

local function makeDisc(name: string, color: Color3): Frame
	local disc = Instance.new("Frame")
	disc.Name = name
	disc.BackgroundColor3 = color
	round(disc)
	return disc
end

-- The instances of a control: the ones TouchGui has by its name, or new ones.
local function drawnOf(gui: ScreenGui, control: InputTouchControl): Drawn
	local known = drawn[control.Name]
	if known ~= nil then
		return known
	end
	local parts: Drawn = {
		Button = nil,
		Base = nil,
		Knob = nil,
		Made = false,
		At = nil,
		Size = 0,
		Opacity = -1,
	}
	if control.Type == "Stick" then
		parts.Base = gui:FindFirstChild(control.Name .. "Base") :: GuiObject?
		parts.Knob = gui:FindFirstChild(control.Name .. "Knob") :: GuiObject?
		if parts.Base == nil and parts.Knob == nil then
			parts.Made = true
			local base = makeDisc(control.Name .. "Base", Color3.new(0, 0, 0))
			local knob = makeDisc(control.Name .. "Knob", Color3.new(1, 1, 1))
			base.Visible = false
			knob.Visible = false
			base.Parent = gui
			knob.Parent = gui
			parts.Base = base
			parts.Knob = knob
		end
	else
		parts.Button = gui:FindFirstChild(control.Name .. "Button") :: GuiButton?
		if parts.Button == nil then
			parts.Made = true
			local button = Instance.new("TextButton")
			button.Name = control.Name .. "Button"
			button.BackgroundColor3 = Color3.new(0, 0, 0)
			button.TextColor3 = Color3.new(1, 1, 1)
			button.TextSize = 20
			button.Text = if control.Icon ~= "" then "" elseif control.Label ~= "" then control.Label else control.Name
			round(button)
			if control.Icon ~= "" then
				local icon = Instance.new("ImageLabel")
				icon.Name = "Icon"
				icon.AnchorPoint = Vector2.new(0.5, 0.5)
				icon.Position = UDim2.fromScale(0.5, 0.5)
				icon.Size = UDim2.fromScale(0.6, 0.6)
				icon.BackgroundTransparency = 1
				icon.Image = control.Icon
				icon.Parent = button
			end
			button.Visible = false
			button.Parent = gui
			parts.Button = button
		end
	end
	drawn[control.Name] = parts
	return parts
end

local function faded(transparency: number, opacity: number): number
	return 1 - (1 - transparency) * opacity
end

local function drawControl(gui: ScreenGui, control: InputTouchControl)
	local parts = drawnOf(gui, control)
	local at = control.Position - gui.AbsolutePosition
	local moved = at ~= parts.At or control.Size ~= parts.Size
	parts.At = at
	parts.Size = control.Size
	local fade = control.Opacity ~= parts.Opacity
	parts.Opacity = control.Opacity

	local button = parts.Button
	if button ~= nil then
		if button.Visible ~= control.Shown then
			button.Visible = control.Shown
		end
		if moved and parts.Made then
			button.Position = UDim2.fromOffset(at.X, at.Y)
			button.Size = UDim2.fromOffset(control.Size, control.Size)
		end
		if fade and parts.Made then
			button.BackgroundTransparency = faded(BUTTON_TRANSPARENCY, control.Opacity)
		end
	end

	-- A floating stick is there while a thumb is.
	local shown = control.Shown and (control.Held or not control.Floating)
	local base, knob = parts.Base, parts.Knob
	if base ~= nil then
		if base.Visible ~= shown then
			base.Visible = shown
		end
		if moved then
			base.Position = UDim2.fromOffset(at.X, at.Y)
			if parts.Made then
				base.Size = UDim2.fromOffset(control.Size, control.Size)
			end
		end
		if fade and parts.Made then
			base.BackgroundTransparency = faded(BASE_TRANSPARENCY, control.Opacity)
		end
	end
	if knob ~= nil then
		if knob.Visible ~= shown then
			knob.Visible = shown
		end
		if shown then
			local push = Vector2.new(control.Value.X, -control.Value.Y) * (control.Size / 2)
			knob.Position = UDim2.fromOffset(at.X + push.X, at.Y + push.Y)
		end
		if moved and parts.Made then
			knob.Size = UDim2.fromOffset(control.Size / 2, control.Size / 2)
		end
		if fade and parts.Made then
			knob.BackgroundTransparency = faded(KNOB_TRANSPARENCY, control.Opacity)
		end
	end
end

local function drawTouchControls()
	if not touchShown then
		return
	end
	local gui = findTouchGui()
	if gui == nil then
		return
	end
	local there: { [string]: boolean } = {}
	for _, control in InputActionService:GetTouchControls() do
		there[control.Name] = true
		-- Nobody has said how large the screen is yet.
		if control.Size > 0 then
			drawControl(gui, control)
		end
	end
	-- Another map may have fewer.
	for name, parts in drawn do
		if there[name] then
			continue
		end
		for _, object in { parts.Button, parts.Base, parts.Knob } :: { GuiObject? } do
			if object ~= nil then
				if parts.Made then
					object:Destroy()
				else
					object.Visible = false
				end
			end
		end
		drawn[name] = nil
	end
end

-- Shows or hides the touch controls for the current mode.
local function showTouchControls(visible: boolean)
	local mode = modes()
	touchMode = mode
	touchShown = visible and mode ~= Enum.DevTouchMovementMode.Scriptable
	local hidden: { string } = {}
	if mode == Enum.DevTouchMovementMode.ClickToMove then
		-- A tap walks instead. A game's own buttons stay.
		for _, control in InputActionService:GetTouchControls() do
			if control.Action == "Move" or control.Action == "Jump" then
				table.insert(hidden, control.Name)
			end
		end
	end
	InputActionService:SetTouchControls({
		Enabled = touchShown,
		FixedSticks = mode == Enum.DevTouchMovementMode.Thumbstick,
		Hidden = hidden,
	})
	drawTouchControls()
	if touchGui ~= nil then
		touchGui.Enabled = touchShown
	end
end

local function isTouchControlHeld(): boolean
	for _, control in InputActionService:GetTouchControls() do
		if control.Held then
			return true
		end
	end
	return false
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

local function onTouchStarted(_input: InputObject, _processed: boolean)
	if not touchShown then
		showTouchControls(true)
	end
end

local function onTouchTap(positions: { Vector2 }, processed: boolean)
	local mode = modes()
	if not processed and mode == Enum.DevTouchMovementMode.ClickToMove and positions[1] ~= nil then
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
		if touchShown and not isTouchControlHeld() then
			showTouchControls(false)
		end
	end
end

local function step(_delta: number)
	local player = localPlayer()
	if player == nil then
		return
	end
	local mode, computerMode = modes()
	if touchShown and mode ~= touchMode then
		showTouchControls(true)
	end
	drawTouchControls()
	local move = Vector3.zero
	local jump = false
	if focused then
		local scriptable = computerMode == Enum.DevComputerMovementMode.Scriptable
		if not (scriptable and isComputerControl(InputActionService:GetActionState("Move").Control)) then
			local steer = InputActionService:GetActionValue("Move") :: Vector2
			move = Vector3.new(steer.X, 0, -steer.Y)
		end
		if not (scriptable and isComputerControl(InputActionService:GetActionState("Jump").Control)) then
			jump = InputActionService:GetActionValue("Jump") :: boolean
		end
		for _, source in sources do
			local extra, wantsJump = source()
			move += extra
			jump = jump or wantsJump
		end
	end
	-- A source and the player together are not faster than one.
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
	showTouchControls(false)
	clickTarget = nil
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

-- Whether a finger is a touch control's. The camera leaves those alone.
function ControlModule:OwnsTouch(input: InputObject): boolean
	return InputActionService:IsTouchControl(input)
end

-- Walks in a straight line to `target`, as a click does in ClickToMove.
-- Any key, stick or thumb input cancels it.
function ControlModule:MoveTo(target: Vector3)
	clickTarget = target
end

return ControlModule
