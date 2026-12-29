--!strict
-- A virtual device fed by script, shaped by a preprocessor and a profile, and going stale in silence.

local VirtualDeviceService = game:GetService("VirtualDeviceService")

local Kind = Enum.VirtualDeviceValueType
local definition = VirtualDeviceService:DefineDevice("TrackedHand", Enum.VirtualDeviceDefinitions.Multiple, {
	Pinch = { Type = Kind.Scalar, Default = 0, Min = 0, Max = 1 },
	Pinched = { Type = Kind.Boolean, Default = false, Optional = true },
})
local hand = definition:CreateDevice("Left", { StaleAfterTicks = 12 })
hand:SetProfile({ Name = "Desk", Fields = { Pinched = { From = "Pinch", Press = 0.8, Release = 0.6 } } })
hand.PreprocessData = function(raw: any): { [string]: any }?
	return { Pinch = raw.pinch }
end
hand.OnDataReceived:Connect(function(sample: any)
	print(`sample pinch {sample.Pinch} pinched {sample.Pinched}`)
end)
hand.OnStatusChanged:Connect(function()
	print(`status {hand:GetStatus().Status.Name}`)
end)

task.wait(0.2)
hand:PushData({ pinch = 0 }) -- the first sample opens the control, at rest
task.wait(0.1)
print(`push {hand:PushData({ pinch = 0.9 })}`)
task.wait(0.6)
print(`value after silence {hand:GetValue("Pinched")}`)
