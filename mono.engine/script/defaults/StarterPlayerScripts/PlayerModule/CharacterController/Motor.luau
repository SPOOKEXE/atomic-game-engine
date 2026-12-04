--!strict
-- Movement policy: speed, acceleration, jump and turning, applied through the
-- step context. `CharacterController.Step` calls it first.
local Motor = {}

-- Decides this tick's velocity and facing for one character.
function Motor.Step(_ctx: any) end

return Motor
