--!strict
-- UserInputService hears every key; ContextActionService claims one, and Pass lets it through.

local ContextActionService = game:GetService("ContextActionService")
local UserInputService = game:GetService("UserInputService")
local AutomationService = game:GetService("AutomationService")

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	print(`raw {input.KeyCode.Name} processed {processed}`)
end)

local function low(_name: string, state: Enum.UserInputState): Enum.ContextActionResult?
	print(`low heard {state.Name}`)
	return Enum.ContextActionResult.Sink
end
local function high(_name: string, state: Enum.UserInputState): Enum.ContextActionResult?
	print(`high heard {state.Name}, passing on`)
	return Enum.ContextActionResult.Pass
end
ContextActionService:BindActionAtPriority("Low", low, false, 100, Enum.KeyCode.E)
ContextActionService:BindActionAtPriority("High", high, false, 200, Enum.KeyCode.E)

task.wait(0.2)
AutomationService:TapKey(Enum.KeyCode.E)
task.wait(0.3)
print(`preferred input {UserInputService.PreferredInput.Name}, keyboard {UserInputService.KeyboardEnabled}`)
local info = ContextActionService:GetBoundActionInfo("High")
print(`High claims {info and #info.inputTypes} input at priority {info and info.priorityLevel}`)
ContextActionService:UnbindAllActions()
