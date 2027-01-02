--!strict
-- The player's half of Lighting.luau: the camera, which goes to each scene's view, and the panel.
local LightingPanel = require((script :: any).LightingPanel)
local Settings = require((script :: any).LightingPanel.Settings)

local camera = Instance.new("Camera")
camera.Name = tostring(script:GetAttribute("Name"))
camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera

local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script

local scenes = {
	{ Name = "ColourRoom", Label = "Colour room", Hint = "White boxes take the red and green of the walls." },
	{ Name = "MirrorRoom", Label = "Mirror room", Hint = "The mirror shows a ball that stands behind you." },
	{ Name = "Courtyard", Label = "Courtyard", Hint = "The arcade is lit by what comes off the paving." },
	{ Name = "NeonHall", Label = "Neon hall", Hint = "Mirrors show what is behind you, glass bends it." },
	{ Name = "Causeway", Label = "Causeway", Hint = "A low sun, haze, clouds and 512 lanterns." },
	{ Name = "LampField", Label = "Lamp field", Hint = "512 lamps and 256 clouds of fog." },
}

local open = script:GetAttribute("Panel")
local change = LightingPanel.Start(scenes, camera, if type(open) == "boolean" then open else nil)
for _, setting in Settings.List do
	local value = script:GetAttribute(setting.Key)
	if setting.Owner == "player" and value ~= nil then
		change(setting.Key, value)
	end
end
