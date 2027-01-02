--!strict
-- A named action in a pushed context, asked for by a key that a script presses.

local InputActionService = game:GetService("InputActionService")
local AutomationService = game:GetService("AutomationService")

InputActionService:AddMap({
	contexts = { { name = "Boat", priority = 10 } },
	actions = {
		{ name = "Horn", contexts = { "Boat" }, bindings = { "keyboard/h", "gamepad/button/west" } },
	},
})
local token = InputActionService:PushContext("Boat")
InputActionService:GetActionSignal("Horn", "Performed"):Connect(function()
	print(`honk, active {InputActionService:IsActionActive("Horn")}`)
end)

task.wait(0.2)
print(`press {InputActionService:GetBindingDisplay("Horn", "KeyboardMouse")} to honk`)
for _, context in InputActionService:GetActiveContexts() do
	print(`context {context.Name}`)
end
local sent, why = AutomationService:TapKey(Enum.KeyCode.H)
print(`key sent {sent} {why or ""}`)
task.wait(0.3)
assert(InputActionService:PopContext(token))
AutomationService:TapKey(Enum.KeyCode.H) -- the context is gone, so no honk
task.wait(0.3)
print("done")
