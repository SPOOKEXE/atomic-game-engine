--!strict
-- An on-screen button that asks for an action, listed from the input map.

local InputActionService = game:GetService("InputActionService")

InputActionService:AddMap({
	contexts = { { name = "Arms", active = true } },
	actions = { { name = "Fire", contexts = { "Arms" }, bindings = { "mouse/button/primary" } } },
	touch = { { name = "Fire", action = "Fire", label = "Fire", anchor = { 1, 1 }, offset = { -160, -60 }, size = 70 } },
})
InputActionService:SetTouchControls({ Enabled = true, FixedSticks = true })
task.wait(0.3)
for _, control in InputActionService:GetTouchControls() do
	print(`{control.Name} at {control.Position}, held {control.Held}`)
end
