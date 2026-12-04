--!strict
-- State policy: which state a character is in after it moved.
-- `CharacterController.Step` calls it after `Motor`.
local States = {}

-- Commits one state for one character.
function States.Step(_ctx: any) end

return States
