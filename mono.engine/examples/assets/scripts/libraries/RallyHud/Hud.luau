--!strict
-- What the driver of the Rally demo reads: the map with its compass in the bottom right corner, gear, speed and revs
-- beside it, and for the first seconds the keys, or the pad's buttons for who holds a pad.

local Minimap = require("./Minimap")
local Types = require("../RallyShared/Types")

local Hud = {}
Hud.__index = Hud

local ACCENT = Color3.fromRGB(239, 58, 44)
local WHITE = Color3.new(1, 1, 1)
local SOFT = Color3.fromRGB(212, 212, 216)
local PLATE = Color3.new(0, 0, 0)
local PLATE_CLEAR = 0.1

-- Pixels at 1080 lines.
local EDGE = 24
local DIAL_WIDTH = 150
local DIAL_HEIGHT = 91
local PAD = 10
local REVS_WIDTH = DIAL_WIDTH - 2 * PAD
local REVS_HEIGHT = 9
local DIGITS = 46
local SPEED_WIDTH = 88
local GAP = 24
-- The map leaves the verge free where the car slides, so out there it is smaller than its own size.
local OUTSIDE_SHARE = 0.8
local MAP_WIDTH = OUTSIDE_SHARE * Minimap.Size
local HINT_WIDTH = 382
-- What is read as a line of text gets no smaller than this share of its size at 1080 lines.
local LEAST_SCALE = 0.8
-- In the cockpit the map is smaller, so that it stays under the windscreen and beside the driver's arm, down to the least
-- that its letters fit into.
local INSIDE_SHARE = 0.75
local INSIDE_LEAST = 0.36
-- Share of the most revs where the bar turns red, and how long a new gear is marked.
local RED_SHARE = 0.88
local MARK_SECONDS = 0.14
-- Seconds of driving after which the keys go, and seconds they take to go.
local HINT_SECONDS = 7
local HINT_FADE = 0.4

-- One line of what to press. Both lines are as long as each other, so the plate fits either.
local function Line(gap: number, ...: string): string
	local words: { string } = {}
	for index, name in { ... } do
		words[index] = string.gsub(name, "^(.-)=", "<b>%1</b> ")
	end
	return table.concat(words, string.rep(" ", gap))
end
local KEYS = Line(14, "W A S D=drive", "SPACE=drift", "R=restart", "C=camera")
local BUTTONS = Line(3, "R2=drive", "L2=brake", "LS=steer", "RS=look", "A=drift", "Y=restart", "X=camera")

local function Box(parent: Instance, name: string, position: UDim2, size: UDim2, colour: Color3, clear: number): Frame
	local frame = Instance.new("Frame")
	frame.Name = name
	frame.BorderSizePixel = 0
	frame.BackgroundColor3 = colour
	frame.BackgroundTransparency = clear
	frame.Position = position
	frame.Size = size
	frame.Parent = parent
	return frame
end

local function Label(parent: Instance, name: string, size: number, bold: boolean, colour: Color3): TextLabel
	local label = Instance.new("TextLabel")
	label.Name = name
	label.BackgroundTransparency = 1
	label.Font = if bold then Enum.Font.Bold else Enum.Font.Regular
	label.TextSize = size
	label.TextColor3 = colour
	label.BorderSizePixel = 0
	label.OpenTypeFeatures = "tnum"
	label.Text = ""
	label.Parent = parent
	return label
end

-- The engine's own chat has nobody to talk to here. Its window is turned off and not destroyed, because its script lives
-- on and would call a dead box at "/". That key gives the keyboard to a box nobody sees too, so the box hands it back
-- at once and the car keeps its keys. The window can come later than this, or be made again.
local function QuietChat(gui: Instance)
	local function Quiet(child: Instance)
		if child.Name ~= "Chat" or not child:IsA("ScreenGui") then
			return
		end
		local window = child :: ScreenGui
		window.Enabled = false
		for _, each in window:GetDescendants() do
			if each:IsA("TextBox") then
				local box = each :: TextBox
				box.Focused:Connect(function()
					box:ReleaseFocus()
				end)
				box:ReleaseFocus()
			end
		end
	end
	gui.ChildAdded:Connect(Quiet)
	for _, child in gui:GetChildren() do
		Quiet(child)
	end
end

export type Hud = typeof(setmetatable(
	{} :: {
		Screen: ScreenGui,
		CornerScale: UIScale,
		MapScale: UIScale,
		HintScale: UIScale,
		Corner: Frame,
		MapCorner: Frame,
		Map: Minimap.Minimap,
		Dial: Frame,
		Gear: TextLabel,
		GearScale: UIScale,
		Speed: TextLabel,
		Revs: Frame,
		RevsRed: Frame,
		Hint: TextLabel,
		Pad: boolean, -- whose line the hint shows
		Driven: { [boolean]: number }, -- seconds driven with the pad and with the keys: each has its line for the first of them
		Scale: number,
		Pixels: number, -- of the screen for one of the canvas
		Inside: boolean,
		From: CFrame, -- where the car was a tick ago
		To: CFrame,
		Tick: number, -- seconds between those two
		Since: number, -- seconds of frames that the last tick has not used up
		Drawing: boolean,
		Resets: number,
	},
	Hud
))

-- A screen with a corner that grows from the bottom right.
local function Screen(name: string, size: UDim2): (ScreenGui, Frame, UIScale)
	local screen = Instance.new("ScreenGui")
	screen.Name = name
	screen.ResetOnSpawn = false
	screen.ScreenInsets = Enum.ScreenInsets.DeviceSafeInsets
	screen.DisplayOrder = 10
	local corner = Box(screen, "Corner", UDim2.fromScale(1, 1), size, PLATE, 1)
	corner.AnchorPoint = Vector2.new(1, 1)
	local scale = Instance.new("UIScale")
	scale.Parent = corner
	return screen, corner, scale
end

-- `parent` may be any instance: an interface is only laid out under a player's `PlayerGui` or `StarterGui`, so
-- anything else is taken as "wherever this player looks". `PlayerGui` is a name and not a class, so `IsA` cannot find it.
function Hud.new(parent: Instance): Hud
	local player = game:GetService("Players").LocalPlayer :: Player?
	local own = if player ~= nil then player:FindFirstChild("PlayerGui") else nil
	if own ~= nil then
		QuietChat(own)
	end
	local home = if own ~= nil and not parent:IsA("StarterGui") then own else game:GetService("StarterGui")

	-- The map turns in every frame, and the engine lays out a whole screen anew when one thing on it moves. So the map has
	-- a screen of its own, and its `UIScale` holds its whole size.
	local screen, corner, cornerScale = Screen("RallyHud", UDim2.fromOffset(MAP_WIDTH + GAP + DIAL_WIDTH, Minimap.Size))
	local mapScreen, mapCorner, mapScale = Screen("RallyMap", UDim2.fromOffset(Minimap.Size, Minimap.Size))
	local map = Minimap.new(mapCorner, ACCENT)
	local dial = Box(
		corner,
		"Dial",
		UDim2.new(0, 0, 1, -DIAL_HEIGHT),
		UDim2.fromOffset(DIAL_WIDTH, DIAL_HEIGHT),
		PLATE,
		PLATE_CLEAR
	)
	local gear = Label(dial, "Gear", DIGITS, true, WHITE)
	gear.AnchorPoint = Vector2.new(0.5, 0.5)
	gear.Position = UDim2.fromOffset(PAD + 14, 31)
	gear.Size = UDim2.fromOffset(34, DIGITS)
	local gearScale = Instance.new("UIScale")
	gearScale.Parent = gear

	local speed = Label(dial, "Speed", DIGITS, true, WHITE)
	speed.TextXAlignment = Enum.TextXAlignment.Right
	speed.Position = UDim2.fromOffset(DIAL_WIDTH - PAD - SPEED_WIDTH, 31 - DIGITS / 2)
	speed.Size = UDim2.fromOffset(SPEED_WIDTH, DIGITS)
	local unit = Label(dial, "Unit", 13, false, SOFT)
	unit.Text = "km/h"
	unit.TextXAlignment = Enum.TextXAlignment.Right
	unit.Position = UDim2.fromOffset(DIAL_WIDTH - PAD - SPEED_WIDTH, 53)
	unit.Size = UDim2.fromOffset(SPEED_WIDTH, 14)

	local track = Box(
		dial,
		"Revs",
		UDim2.fromOffset(PAD, DIAL_HEIGHT - PAD - REVS_HEIGHT),
		UDim2.fromOffset(REVS_WIDTH, REVS_HEIGHT),
		WHITE,
		0.8
	)
	local limit = Box(track, "Limit", UDim2.fromScale(RED_SHARE, 0), UDim2.fromScale(1 - RED_SHARE, 1), ACCENT, 0.35)
	local revs = Box(track, "Now", UDim2.fromScale(0, 0), UDim2.fromScale(0, 1), WHITE, 0)
	local revsRed = Box(track, "NowRed", UDim2.fromScale(RED_SHARE, 0), UDim2.fromScale(0, 1), ACCENT, 0)
	limit.ZIndex, revs.ZIndex, revsRed.ZIndex = 2, 3, 3

	local hint = Label(screen, "Keys", 14, false, WHITE)
	hint.RichText = true
	hint.Text = KEYS
	hint.AnchorPoint = Vector2.new(0, 1)
	hint.Size = UDim2.fromOffset(HINT_WIDTH, 28)
	hint.BackgroundColor3 = PLATE
	hint.BackgroundTransparency = PLATE_CLEAR
	local hintScale = Instance.new("UIScale")
	hintScale.Parent = hint

	local self = setmetatable({
		Screen = screen,
		CornerScale = cornerScale,
		MapScale = mapScale,
		HintScale = hintScale,
		Corner = corner,
		MapCorner = mapCorner,
		Map = map,
		Dial = dial,
		Gear = gear,
		GearScale = gearScale,
		Speed = speed,
		Revs = revs,
		RevsRed = revsRed,
		Hint = hint,
		Pad = false,
		Driven = { [true] = 0, [false] = 0 },
		Scale = 0,
		Pixels = 0,
		Inside = false,
		From = CFrame.identity,
		To = CFrame.identity,
		Tick = 1 / 60,
		Since = 0,
		Drawing = false,
		Resets = -1,
	}, Hud)
	self:Fit(false)
	screen.Parent, mapScreen.Parent = home, home
	return self
end

-- Grows with the window's lines, not so small that the numbers close up and never past what the canvas has room for.
-- `InterfaceScale` comes on top: it is why the canvas can be smaller than the window.
function Hud.Fit(self: Hud, inside: boolean)
	local camera = workspace.CurrentCamera :: Camera?
	local lines = if camera ~= nil then camera.ViewportSize.Y else 0
	local room = self.Screen.AbsoluteSize.Y
	local even = if lines > 0 then lines / 1080 else 1
	local scale = math.max(even, LEAST_SCALE)
	if room > 0 then
		scale = math.min(scale, room / 640)
	end
	if inside then
		scale = math.min(scale * INSIDE_SHARE, math.max(even * INSIDE_SHARE, INSIDE_LEAST))
	end
	local pixels = if lines > 0 and room > 0 then lines / room else 1
	if math.abs(scale - self.Scale) < 1e-3 and math.abs(pixels - self.Pixels) < 1e-3 and inside == self.Inside then
		return
	end
	self.Scale, self.Pixels, self.Inside = scale, pixels, inside
	self.CornerScale.Scale = scale
	local share = if inside then 1 else OUTSIDE_SHARE
	self.MapScale.Scale = scale * share
	self.Map:Fit(scale * share * pixels)
	local edge = math.round(EDGE * scale)
	self.Corner.Position = UDim2.new(1, -edge, 1, -edge)
	self.MapCorner.Position = self.Corner.Position
	-- The car's own display shows gear and speed in there.
	self.Dial.Visible = not inside
	-- The keys stand in the other corner, clear of the car. In the cockpit the driver's arm comes in there, so they go up to
	-- the roof's pillar.
	local words = math.max(even, LEAST_SCALE)
	if room > 0 then
		words = math.min(words, room / 550)
	end
	edge = math.round(EDGE * words)
	self.HintScale.Scale = words
	self.Hint.AnchorPoint = Vector2.new(0, if inside then 0 else 1)
	self.Hint.Position = if inside then UDim2.fromOffset(edge, edge) else UDim2.new(0, edge, 1, -edge)
end

function Hud.Step(self: Hud, state: Types.CarState, dt: number)
	self:Fit(state.View == "Cockpit")
	self.From = if self.Resets == state.Resets then self.To else state.Frame
	self.To = state.Frame
	self.Resets = state.Resets
	self.Tick = math.max(dt, 1e-3)
	-- What a frame has left over after its tick counts for the next one, as in the engine, or the map would tremble at
	-- rates that 60 does not divide.
	self.Since -= self.Tick
	self.Map:Step(state, dt)
	if not self.Drawing then
		self.Map:Draw(state.Frame)
	end

	if not self.Inside then
		local gear = if state.Gear < 0 then "R" elseif state.Gear == 0 then "N" else tostring(state.Gear)
		if self.Gear.Text ~= gear then
			self.Gear.Text = gear
		end
		local mark = math.clamp(1 - state.SinceShift / MARK_SECONDS, 0, 1)
		self.GearScale.Scale = 1 + 0.28 * mark * mark
		local speed = tostring(math.round(math.abs(state.Speed) * 3.6))
		if self.Speed.Text ~= speed then
			self.Speed.Text = speed
		end
		local share = math.clamp(state.Rpm / math.max(state.MaxRpm, 1), 0, 1)
		self.Revs.Size = UDim2.fromScale(math.min(share, RED_SHARE), 1)
		self.RevsRed.Size = UDim2.fromScale(math.max(share - RED_SHARE, 0), 1)
	end

	local pad = state.Pad == true
	if self.Pad ~= pad then
		self.Pad = pad
		self.Hint.Text = if pad then BUTTONS else KEYS
		self.Hint.Visible = true
	end
	if self.Hint.Visible then
		if math.abs(state.Speed) > 1 then
			self.Driven[self.Pad] += dt
		end
		local gone = math.clamp((self.Driven[self.Pad] - HINT_SECONDS) / HINT_FADE, 0, 1)
		self.Hint.TextTransparency = gone
		self.Hint.BackgroundTransparency = PLATE_CLEAR + (1 - PLATE_CLEAR) * gone
		self.Hint.Visible = gone < 1
	end
end

-- Once a frame, if the caller has frames between ticks. The engine draws the car between its last two ticks, and the map
-- turns with what is drawn: at more frames than ticks it would go in steps otherwise.
function Hud.Draw(self: Hud, _state: Types.CarState, dt: number)
	self.Drawing = true
	self.Since = math.clamp(self.Since + dt, 0, self.Tick)
	self.Map:Draw(self.From:Lerp(self.To, self.Since / self.Tick))
end

return Hud
