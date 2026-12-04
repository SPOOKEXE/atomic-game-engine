--!strict
-- The default control policy. It runs on the local player's client and turns
-- keys and sticks into the local character's move intent. Disabled, the
-- character receives no input from it.
local ControlModule = {}

local enabled = false

-- Starts reading input.
function ControlModule:Enable()
	enabled = true
end

-- Stops reading input.
function ControlModule:Disable()
	enabled = false
end

-- `Enable` or `Disable` by flag.
function ControlModule:SetEnabled(on: boolean)
	enabled = on
end

-- Whether the module is reading input.
function ControlModule:IsEnabled(): boolean
	return enabled
end

return ControlModule
