--!strict
-- A yard with a crane, played through named input actions. The project's
-- `InputActionMap` says what can be asked for and which controls ask for it; no
-- script reads a key.
--
-- Two contexts share the same controls. `Gameplay` walks and opens the crane;
-- `Crane` lies over it while somebody drives, so the keys that walked now swing the
-- jib and Space opens the grab instead of jumping. Holding a key while the context
-- changes does nothing until it is let go.
--
-- The panel shows what each action is bound to on the device last used. Its buttons
-- rebind `Use` and turn `Hoist` from holding into toggling, which is the player's own
-- setting and stays on their machine.
--
-- Run it: `client --script InputActions.luau`

local BLACK = Color3.new(0, 0, 0)
local WHITE = Color3.new(1, 1, 1)
local SURFACE = Color3.fromRGB(20, 20, 20)

-- --- the map -------------------------------------------------------------------

local map = Instance.new("InputActionMap")
map.Name = "CraneYard"
map.Value = [[
{
  "version": 1,
  "name": "CraneYard",
  "contexts": [
    {"name": "Gameplay", "priority": 0, "active": true},
    {"name": "Crane", "priority": 50}
  ],
  "actions": [
    {
      "name": "Use", "displayName": "Use the crane", "contexts": ["Gameplay"],
      "bindings": [
        {"id": "Key", "control": "keyboard/e"},
        {"id": "Button", "control": "gamepad/button/west"}
      ]
    },
    {
      "name": "Swing", "type": "Vector2", "displayName": "Swing and reach", "contexts": ["Crane"],
      "bindings": [
        {"id": "Keys", "up": "keyboard/w", "down": "keyboard/s", "left": "keyboard/a", "right": "keyboard/d"},
        {"id": "Stick", "control": "gamepad/stick/left",
         "processors": [{"type": "RadialDeadzone", "min": 0.2}]}
      ]
    },
    {
      "name": "Hoist", "displayName": "Lift the hook", "contexts": ["Crane"], "toggleable": true,
      "bindings": [
        {"id": "Key", "control": "keyboard/leftshift"},
        {"id": "Trigger", "control": "gamepad/trigger/right"}
      ]
    },
    {
      "name": "Grab", "displayName": "Grab or let go", "contexts": ["Crane"],
      "bindings": [
        {"id": "Key", "control": "keyboard/space"},
        {"id": "Button", "control": "gamepad/button/south"}
      ]
    },
    {
      "name": "Leave", "displayName": "Leave the crane", "contexts": ["Crane"],
      "bindings": [
        {"id": "Key", "control": "keyboard/e", "interaction": {"type": "Hold", "ticks": 20}},
        {"id": "Button", "control": "gamepad/button/east"}
      ]
    }
  ]
}
]]
map.Parent = game:GetService("ReplicatedStorage")

-- --- the yard ------------------------------------------------------------------

local function part(name: string, size: Vector3, at: Vector3, color: Color3): Part
	local item = Instance.new("Part")
	item.Name = name
	item.Size = size
	item.Position = at
	item.Color = color
	item.Anchored = true
	item.Parent = workspace
	return item
end

part("Ground", Vector3.new(80, 2, 80), Vector3.new(0, -1, 0), Color3.fromRGB(70, 74, 70))

local spawn = Instance.new("SpawnLocation")
spawn.Size = Vector3.new(6, 0.2, 6)
spawn.Position = Vector3.new(0, 0.1, 24)
spawn.Anchored = true
spawn.Parent = workspace

part("CraneBase", Vector3.new(4, 1, 4), Vector3.new(0, 0.5, 0), Color3.fromRGB(60, 60, 66))
part("CraneMast", Vector3.new(1, 14, 1), Vector3.new(0, 8, 0), Color3.fromRGB(214, 160, 40))
-- The moving half of the crane and its crates are the client script's own parts, since a
-- client may only move what it made.
part("Tray", Vector3.new(8, 0.4, 8), Vector3.new(12, 0.2, 0), Color3.fromRGB(40, 90, 60))

-- A client on its own has no server to give its player somebody to walk.
local localPlayer = game:GetService("Players").LocalPlayer :: Player?
if game:GetService("RunService"):IsServer() and localPlayer and localPlayer.Character == nil then
	localPlayer:LoadCharacter()
end

-- --- the panel -----------------------------------------------------------------

local screen = Instance.new("ScreenGui")
screen.Name = "ControlsPanel"
-- The panel and its script stay when the player gets a new body.
screen.ResetOnSpawn = false

local panel = Instance.new("Frame")
panel.Name = "Panel"
panel.Position = UDim2.new(0, 12, 0, 12)
panel.Size = UDim2.new(0, 320, 0, 224)
panel.BackgroundColor3 = BLACK
panel.BackgroundTransparency = 0.25
panel.BorderSizePixel = 0
panel.Parent = screen

local function place(item: TextLabel | TextButton, name: string, y: number)
	item.Name = name
	item.Position = UDim2.new(0, 8, 0, y)
	item.Size = UDim2.new(1, -16, 0, 22)
	item.BorderSizePixel = 0
	item.Text = ""
	item.TextColor3 = WHITE
	item.TextSize = 14
	item.TextXAlignment = Enum.TextXAlignment.Left
	item.Parent = panel
end

for index, name in { "Mode", "First", "Second", "Third", "Fourth", "Message" } do
	local label = Instance.new("TextLabel")
	label.BackgroundTransparency = 1
	place(label, name, 8 + (index - 1) * 24)
end
for index, name in { "Rebind", "Toggle" } do
	local button = Instance.new("TextButton")
	button.BackgroundColor3 = SURFACE
	place(button, name, 164 + (index - 1) * 26)
end

if localPlayer then
	screen.Parent = assert(localPlayer:FindFirstChild("PlayerGui"))
else
	screen.Parent = game:GetService("StarterGui")
end
