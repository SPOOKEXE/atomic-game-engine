--!strict
-- Client half of the crane yard: it hears the actions, drives the crane and keeps
-- the panel's prompts true. What moves is this client's own: a server that wanted
-- everybody to see it would hear `Swing` and `Hoist` in a remote and move its own.

local InputActionService = game:GetService("InputActionService")
local RunService = game:GetService("RunService")

local localPlayer = game:GetService("Players").LocalPlayer
if localPlayer == nil then
	return
end
local playerGui = (localPlayer :: Player):WaitForChild("PlayerGui", 10)
assert(playerGui ~= nil, "PlayerGui did not arrive")
local screen = playerGui:WaitForChild("ControlsPanel", 10)
assert(screen ~= nil, "ControlsPanel did not arrive")
local panel = screen:WaitForChild("Panel", 10) :: Frame

local function part(name: string, size: Vector3, color: Color3): Part
	local item = Instance.new("Part")
	item.Name = name
	item.Size = size
	item.Color = color
	item.Anchored = true
	item.Parent = workspace
	return item
end

local jib = part("CraneJib", Vector3.new(1, 1, 18), Color3.fromRGB(214, 160, 40))
local rope = part("CraneRope", Vector3.new(0.15, 6, 0.15), Color3.new(0, 0, 0))
local hook = part("CraneHook", Vector3.new(1.2, 0.8, 1.2), Color3.fromRGB(150, 40, 40))
local crates: { Part } = {}
for index = 1, 3 do
	local crate = part("Crate" .. index, Vector3.new(2, 2, 2), Color3.fromRGB(150, 110, 70))
	crate.Position = Vector3.new(-9, 1, (index - 2) * 5)
	crates[index] = crate
end

local MAST_TOP = Vector3.new(0, 15, 0)
local REACH_LOW, REACH_HIGH = 5, 17
local ROPE_LOW, ROPE_HIGH = 2, 13
local GRAB_DISTANCE = 3

local angle, reach, length = 0, 10, 6
-- The `PushContext` token while somebody drives.
local driving: number? = nil
local carried: Part? = nil

-- --- prompts -------------------------------------------------------------------

local LINES = { "First", "Second", "Third", "Fourth" }
local WALKING = { "Move", "Jump", "Use" }
local DRIVING = { "Swing", "Hoist", "Grab", "Leave" }

local function setText(name: string, text: string)
	(panel:FindFirstChild(name) :: TextLabel).Text = text
end

local function displayName(action: string): string
	for _, info in InputActionService:GetActions() do
		if info.Name == action and info.DisplayName ~= "" then
			return info.DisplayName
		end
	end
	return action
end

local function refresh()
	local actions = if driving ~= nil then DRIVING else WALKING
	setText("Mode", if driving ~= nil then "Driving the crane" else "Walking")
	for index, line in LINES do
		local action = actions[index]
		if action == nil then
			setText(line, "")
			continue
		end
		-- For the device the player used last, and by name when it has none there.
		local shown = InputActionService:GetBindingDisplay(action)
		setText(line, displayName(action) .. ": " .. (shown or "unbound"))
	end
	local toggles = InputActionService:GetAccessibility().Toggles or {}
	setText("Rebind", "Rebind " .. displayName("Use"))
	setText("Toggle", "Lift the hook by " .. (if table.find(toggles, "Hoist") then "pressing once" else "holding"))
end

InputActionService.BindingsChanged:Connect(refresh)

-- --- the player's own settings ---------------------------------------------------

InputActionService.RebindChanged:Connect(function(rebind)
	if rebind.State == "Capturing" then
		setText("Message", "Press a control, or Escape")
	elseif rebind.State == "Conflicted" then
		setText("Message", "Swapped with " .. rebind.Conflicts[1].Action)
		InputActionService:ResolveRebind("Swap")
	elseif rebind.State ~= "Committed" then
		setText("Message", "")
	end
end)
do
	(panel:FindFirstChild("Rebind") :: TextButton).Activated:Connect(function()
		setText("Message", "")
		InputActionService:BeginRebind("Use")
	end);
	(panel:FindFirstChild("Toggle") :: TextButton).Activated:Connect(function()
		local toggles = InputActionService:GetAccessibility().Toggles or {}
		InputActionService:SetAccessibility({
			Toggles = if table.find(toggles, "Hoist") then {} else { "Hoist" },
		})
	end)
end

-- --- the crane -------------------------------------------------------------------

InputActionService:GetActionSignal("Use", "Performed"):Connect(function()
	-- The panel owns the push, so the walking controls come back if it is destroyed.
	driving = InputActionService:PushContext("Crane", nil, panel)
	refresh()
end)

InputActionService:GetActionSignal("Leave", "Performed"):Connect(function()
	if driving ~= nil then
		InputActionService:PopContext(driving :: number)
		driving = nil
		refresh()
	end
end)

InputActionService:GetActionSignal("Grab", "Performed"):Connect(function()
	local held = carried
	if held ~= nil then
		carried = nil
		held.Position = Vector3.new(held.Position.X, held.Size.Y / 2, held.Position.Z)
		return
	end
	for _, crate in crates do
		if (crate.Position - hook.Position).Magnitude < GRAB_DISTANCE then
			carried = crate
			return
		end
	end
end)

local function pose()
	local turn = CFrame.new(MAST_TOP) * CFrame.Angles(0, angle, 0)
	jib.CFrame = turn * CFrame.new(0, 0, -9)
	rope.Size = Vector3.new(0.15, length, 0.15)
	rope.CFrame = turn * CFrame.new(0, -length / 2, -reach)
	hook.CFrame = turn * CFrame.new(0, -length - 0.4, -reach)
	if carried ~= nil then
		carried.CFrame = hook.CFrame * CFrame.new(0, -1.4, 0)
	end
end

RunService.Heartbeat:Connect(function(delta: number)
	if driving == nil then
		return
	end
	local swing = InputActionService:GetActionValue("Swing") :: Vector2
	angle -= swing.X * delta
	reach = math.clamp(reach + swing.Y * 6 * delta, REACH_LOW, REACH_HIGH)
	local lift = if InputActionService:IsActionActive("Hoist") then -1 else 1
	length = math.clamp(length + lift * 5 * delta, ROPE_LOW, ROPE_HIGH)
	pose()
end)

pose()
refresh()
