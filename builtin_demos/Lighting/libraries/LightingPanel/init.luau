--!strict
-- The options of the lighting suite, drawn by each player's own script. `Settings` has the list
-- of what can be set and `DemoPanel` the rows.
local Players = game:GetService("Players")
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local Settings = require(script.Settings)
local Widgets = require((script.Parent :: any).DemoPanel)

local LightingPanel = {}

local WIDE, MARGIN = 300, 8
-- Metres from the character to the camera that starts to follow it.
local BEHIND = 8
-- Seconds between two looks at the settings, and between two askings while a slider moves.
local LOOK, ASK = 0.25, 0.05
local SECTIONS = { "Light", "Rays", "Picture", "Sun and fog", "Lamps" }

type Shown = { Setting: Settings.Setting, Row: Widgets.Row }

local function decimals(step: number): number
	return if step >= 1 then 0 elseif step >= 0.1 then 1 else 2
end

-- Shows the panel and does what a person picks in it.
--
-- @param scenes What the scene list offers, with a line on each.
-- @param camera The player's own camera, which goes to each scene's view.
-- @param open Whether all of it shows at first, or nil for all but on a touch screen.
--        False leaves the panel out, and only this player's settings are kept.
-- @return Sets one setting by its key, as a person would.
function LightingPanel.Start(
	scenes: { { Name: string, Label: string, Hint: string } },
	camera: Camera,
	open: boolean?
): (key: string, value: any) -> ()
	local suite = ReplicatedStorage:WaitForChild(Settings.SUITE, 30)
	local control = ReplicatedStorage:WaitForChild(Settings.REMOTE, 30) :: RemoteEvent?
	assert(suite ~= nil and control ~= nil, "the lighting suite did not arrive")
	-- On a joined machine a player's own choice stays with that player. In one process with the
	-- server there is only one world, and the server's script changes it.
	local joined = RunService:IsReplica()
	Settings.MakeExposure()

	-- What this player has set of their own, kept when the scene moves the same thing.
	local own: { [string]: any } = {}
	local waiting: { [string]: any } = {}
	-- What was asked for and may not be back yet.
	local expected: { [string]: { Value: any, Until: number } } = {}
	local shown: { Shown } = {}
	local clock, looked, sent = 0, 0, 0

	local function change(key: string, value: any)
		local setting = Settings.Find(key)
		local checked = if setting then Settings.Check(setting, value) else nil
		if setting == nil or checked == nil then
			return
		end
		if key == "Mode" and joined then
			local mode = Settings.ModeOf(checked :: string)
			Lighting.RenderingProfile = if mode and mode.Frame then mode.Frame else Settings.NO_FRAME
			if mode and mode.Frame then
				return
			end
		end
		if setting.Owner == "player" then
			setting.Write(checked)
			if key == "Brightness" or key == "ClockTime" then
				own[key] = checked
			end
			return
		end
		waiting[key] = checked
		expected[key] = { Value = checked, Until = clock + 0.6 }
	end

	-- A new scene, or the settings it came with: nothing of the player's own is left.
	local function forget()
		table.clear(own)
		table.clear(waiting)
		table.clear(expected)
		local exposure = Settings.Find("Exposure")
		if exposure then
			exposure.Write(0)
		end
		camera.RenderFeatureDisableMask = 0
		if joined then
			Lighting.RenderingProfile = Settings.NO_FRAME
		end
		for _, key in { "Brightness", "ClockTime" } do
			local value = suite:GetAttribute(key)
			if type(value) == "number" then
				(Lighting :: any)[key] = value
			end
		end
	end

	-- Whether the character has to stand before its next step takes the camera, so that one who
	-- walks while a view is chosen still gets to see it.
	local held = false
	local function humanoid(): Humanoid?
		local player = Players.LocalPlayer :: Player?
		local character = if player then player.Character else nil
		return if character then character:FindFirstChildOfClass("Humanoid") :: Humanoid? else nil
	end

	-- Goes to the scene's view and stays there until somebody walks.
	local function look()
		held = true
		camera.CameraSubject = nil
		local eye = suite:GetAttribute("CFrame")
		if typeof(eye) == "CFrame" then
			camera.CFrame = eye
		end
		for _, name in { "FieldOfView", "FarPlaneZ" } do
			local value = suite:GetAttribute(name)
			if type(value) == "number" then
				(camera :: any)[name] = value
			end
		end
		local name = suite:GetAttribute("Name")
		if type(name) == "string" then
			camera.Name = name
		end
	end

	-- The default camera follows the character and looks the way the view on show does.
	local function walk()
		local body = humanoid()
		local player = Players.LocalPlayer :: Player?
		if body == nil or player == nil then
			return
		end
		-- It would else go on at the angle it had when it last followed.
		local scripts = player:FindFirstChild("PlayerScripts")
		local module = if scripts then scripts:FindFirstChild("PlayerModule") else nil
		if module then
			local cameras = (require :: any)(module):GetCameras()
			if cameras:IsEnabled() then
				cameras:Disable()
				cameras:Enable()
			end
		end
		-- It takes its distance from where the camera is, and some views are right at the character.
		local root = body.RootPart
		if root ~= nil and root:IsA("BasePart") then
			local view = camera.CFrame
			camera.CFrame = view.Rotation + (root :: BasePart).Position - view.LookVector * BEHIND
		end
		camera.CameraSubject = body
		-- And the next body after this one.
		camera.CameraSubjectAutomatic = true
		camera.CameraType = Enum.CameraType.Custom
	end

	local function refresh()
		for _, line in shown do
			local setting = line.Setting
			local value: any = setting.Read()
			local hoped = expected[setting.Key]
			if hoped then
				if Settings.Same(hoped.Value, value) or clock > hoped.Until then
					expected[setting.Key] = nil
				else
					value = hoped.Value
				end
			end
			if value ~= nil then
				line.Row.Show(value, setting.Applies == nil or setting.Applies())
			end
		end
	end

	local screen: ScreenGui? = nil
	local stats: TextLabel? = nil
	local folded = false
	local sized: RBXScriptConnection? = nil
	local function draw(playerGui: Instance)
		if screen then
			screen:Destroy()
		end
		table.clear(shown)
		Widgets.ForTouch(UserInputService.TouchEnabled)
		local top = Instance.new("ScreenGui")
		top.Name = "LightingPanel"
		top.ResetOnSpawn = false
		top.DisplayOrder = 20
		screen = top

		local head, foot = Widgets.ROW + 4, Widgets.ROW + 6
		local panel = Instance.new("Frame")
		panel.Name = "Panel"
		-- The pointer stops here, so a drag on the panel does not turn the camera.
		panel.Active = true
		panel.BackgroundColor3 = Widgets.BACK
		panel.BorderSizePixel = 1
		panel.BorderColor3 = Widgets.LINE
		panel.AnchorPoint = Vector2.new(1, 0)
		panel.Position = UDim2.new(1, -MARGIN, 0, MARGIN)
		panel.ClipsDescendants = true
		panel.Parent = top

		local title = Widgets.Label(panel, "Lighting", 14, Widgets.TEXT)
		title.Font = Enum.Font.Bold
		title.Position = UDim2.fromOffset(10, 0)
		title.Size = UDim2.fromOffset(70, head)
		local figures = Widgets.Label(panel, "", 12, Widgets.MUTED)
		figures.Name = "Stats"
		figures.Font = Enum.Font.Code
		figures.Position = UDim2.fromOffset(82, 0)
		figures.Size = UDim2.new(1, -140, 0, head)
		stats = figures
		local fold = Widgets.Button(panel, "Fold", "")
		fold.AnchorPoint = Vector2.new(1, 0)
		fold.Position = UDim2.new(1, 0, 0, 0)
		fold.Size = UDim2.fromOffset(52, head)
		fold.TextColor3 = Widgets.ACCENT
		fold.TextSize = 12
		Widgets.Line(panel, UDim2.fromOffset(0, head), UDim2.new(1, 0, 0, 1))

		local rows = Instance.new("ScrollingFrame")
		rows.Name = "List"
		rows.BackgroundTransparency = 1
		rows.BorderSizePixel = 0
		rows.Position = UDim2.fromOffset(0, head + 1)
		rows.Size = UDim2.new(1, 0, 1, -head - foot - 2)
		rows.CanvasSize = UDim2.new()
		rows.AutomaticCanvasSize = Enum.AutomaticSize.Y
		rows.ScrollingDirection = Enum.ScrollingDirection.Y
		rows.ScrollBarThickness = 4
		rows.ScrollBarImageColor3 = Widgets.DIM
		rows.Selectable = false
		-- Takes a finger that lands between the controls, which would go to the panel behind it.
		rows.Active = true
		rows.Parent = panel
		Widgets.Stack(rows)

		-- The scene and the light mode are always in reach.
		local picks = {}
		local hints: { [string]: string } = {}
		for _, scene in scenes do
			table.insert(picks, { Key = scene.Name, Label = scene.Label })
			hints[scene.Name] = scene.Hint
		end
		local scene = Widgets.Dropdown(rows, "Scene", "Scene", " ", picks, function(name: string)
			control:FireServer("Scene", name)
		end)
		local about = scene.Frame:FindFirstChild("Hint") :: TextLabel
		table.insert(shown, {
			Setting = {
				Key = "Scene",
				Section = "",
				Label = "Scene",
				Kind = "choice",
				Owner = "server",
				Read = function()
					local name = suite:GetAttribute("Scene") :: string
					about.Text = hints[name] or ""
					return name
				end,
				Write = function() end,
			} :: Settings.Setting,
			Row = scene,
		})
		local modes = {}
		for _, mode in Settings.Modes do
			table.insert(modes, { Key = mode.Key, Label = mode.Label })
		end
		local places: { [string]: Instance } = { [""] = rows }

		for _, setting in Settings.List do
			local key, name = setting.Key, setting.Section
			if places[name] == nil then
				places[name] = Widgets.Section(rows, name, name == "Light" or name == "Rays")
			end
			local place = places[name]
			local row: Widgets.Row
			if key == "Mode" then
				row = Widgets.Dropdown(place, key, setting.Label, nil, modes, function(value: string)
					change(key, value)
				end)
			elseif setting.Kind == "switch" then
				row = Widgets.Switch(place, key, setting.Label, setting.Hint, function(value: boolean)
					change(key, value)
				end)
			elseif setting.Kind == "choice" then
				row = Widgets.Cells(place, key, setting.Label, setting.Hint, setting.Choices or {}, function(value: string)
					change(key, value)
				end)
			else
				local format = `%.{decimals(setting.Step or 1)}f{setting.Unit or ""}`
				row = Widgets.Slider(
					place,
					key,
					setting.Label,
					setting.Hint,
					setting.Low or 0,
					setting.High or 1,
					function(value: number): string
						return string.format(format, Settings.Check(setting, value) :: number)
					end,
					function(value: number)
						change(key, value)
					end
				)
			end
			table.insert(shown, { Setting = setting, Row = row })
			if key == "Mode" then
				-- The camera is this player's, so nobody is asked.
				local follows = Widgets.Switch(rows, "Walk", "Walk round", "On as soon as you walk. Off shows the scene's view.", function(on: boolean)
					look()
					if on then
						walk()
					end
					refresh()
				end)
				table.insert(shown, {
					Setting = {
						Key = "Walk",
						Section = "",
						Label = "Walk round",
						Kind = "switch",
						Owner = "player",
						Applies = function()
							return humanoid() ~= nil
						end,
						Read = function()
							return camera.CameraSubject ~= nil
						end,
						Write = function() end,
					} :: Settings.Setting,
					Row = follows,
				})
			end
		end
		for index, name in SECTIONS do
			(places[name].Parent :: Frame).LayoutOrder = index
		end

		local tail = Instance.new("Frame")
		tail.Name = "Foot"
		tail.BackgroundTransparency = 1
		tail.BorderSizePixel = 0
		tail.AnchorPoint = Vector2.new(0, 1)
		tail.Position = UDim2.fromScale(0, 1)
		tail.Size = UDim2.new(1, 0, 0, foot)
		tail.Parent = panel
		Widgets.Line(tail, UDim2.new(), UDim2.new(1, 0, 0, 1))
		local write = Widgets.Button(tail, "Print", "Print settings")
		write.Position = UDim2.fromOffset(0, 1)
		write.Size = UDim2.new(0.5, 0, 1, -1)
		Widgets.Line(tail, UDim2.new(0.5, 0, 0, 0), UDim2.new(0, 1, 1, 0))
		local back = Widgets.Button(tail, "Reset", "Reset scene")
		back.Position = UDim2.new(0.5, 1, 0, 1)
		back.Size = UDim2.new(0.5, -1, 1, -1)
		local told = 0
		write.Activated:Connect(function()
			local text = Settings.Print(tostring(suite:GetAttribute("Scene")))
			print(text)
			top:SetAttribute("Printed", text)
			told += 1
			local mine = told
			write.Text = "Written to the log"
			task.delay(1.5, function()
				if told == mine then
					write.Text = "Print settings"
				end
			end)
		end)
		back.Activated:Connect(function()
			control:FireServer("Reset")
		end)

		local function fit()
			rows.Visible, tail.Visible = not folded, not folded
			fold.Text = if folded then "Show" else "Hide"
			local size = camera.ViewportSize
			-- On a small screen the picture keeps more than half of it, whichever way it is held.
			local upright = size.X > 0 and size.X < size.Y and size.X < 700
			local wide = if upright or size.X <= 0 then WIDE else math.min(WIDE, math.max(240, size.X * 0.4))
			panel.Size = if folded
				then UDim2.fromOffset(wide, head)
				elseif upright then UDim2.new(1, -2 * MARGIN, 0.45, 0)
				else UDim2.new(0, wide, 1, -2 * MARGIN)
		end
		fit()
		if sized then
			sized:Disconnect()
		end
		sized = camera:GetPropertyChangedSignal("ViewportSize"):Connect(fit)
		fold.Activated:Connect(function()
			folded = not folded
			fit()
		end)
		top.Parent = playerGui
		refresh()
	end

	-- The counts of scenes built and settings put back that this player has seen. The word of the
	-- first scene can come in after the panel has started on it.
	local built, resets = suite:GetAttribute("Built"), suite:GetAttribute("Resets")
	suite:GetAttributeChangedSignal("Built"):Connect(function()
		local now = suite:GetAttribute("Built")
		if now ~= built then
			built = now
			forget()
			look()
			refresh()
		end
	end)
	suite:GetAttributeChangedSignal("Resets"):Connect(function()
		local now = suite:GetAttribute("Resets")
		if now ~= resets then
			resets = now
			forget()
			refresh()
		end
	end)
	look()

	local frames, span = 0, 0
	RunService.RenderStepped:Connect(function(step: number)
		clock += step
		if camera.CameraSubject == nil then
			local body = humanoid()
			local walks = body ~= nil and body.MoveDirection.Magnitude > 0
			if not walks then
				held = false
			elseif not held then
				walk()
				refresh()
			end
		end
		-- The scene may move the sun as well. What this player set stands.
		if built == suite:GetAttribute("Built") then
			for key, value in own do
				if (Lighting :: any)[key] ~= value then
					(Lighting :: any)[key] = value
				end
			end
		end
		if clock - sent >= ASK and next(waiting) ~= nil then
			sent = clock
			-- In the order of the list: a mode fills in what the others then change.
			for _, setting in Settings.List do
				local value = waiting[setting.Key]
				if value ~= nil then
					control:FireServer("Set", setting.Key, value)
				end
			end
			table.clear(waiting)
		end
		frames += 1
		span += step
		if clock - looked >= LOOK then
			looked = clock
			if stats and span > 0 then
				stats.Text = string.format("%3.0f FPS %5.1f ms", frames / span, 1000 * span / frames)
			end
			frames, span = 0, 0
			refresh()
		end
	end)

	local owned = Instance.new("ObjectValue")
	owned.Name = "PublishedPanel"
	owned.Parent = script.Parent
	if open ~= false then
		local player = Players.LocalPlayer :: Player?
		local playerGui = if player then player:WaitForChild("PlayerGui", 10) else nil
		if playerGui then
			-- The device may say it is a touch screen only after the first frame.
			local function start()
				-- A small touch screen starts with the picture and a head to open the panel by.
				folded = open ~= true and UserInputService.TouchEnabled
				draw(playerGui)
				owned.Value = screen :: any
			end
			start()
			UserInputService:GetPropertyChangedSignal("TouchEnabled"):Connect(start)
		end
	end
	return change
end

return LightingPanel
