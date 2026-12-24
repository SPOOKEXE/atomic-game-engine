--!strict
-- How dark the picture is and how much of the title shows, from the clock of a shot.
--
-- The film opens out of black. In its last shot the title comes up over the picture, the
-- picture goes out behind it, and then the title does, so that shot 1 follows from black.
export type Card = { Black: number, Title: number, Line: number }

local LAST = 14

-- Up from `from` to `to`, with no corner at either end.
local function rise(seconds: number, from: number, to: number): number
	local t = math.clamp((seconds - from) / (to - from), 0, 1)
	return t * t * (3 - 2 * t)
end

local Titles = { Title = "DERELICT", Line = "KR-209 HALCYON" }

-- @param shot The number of the shot.
-- @param seconds Seconds into it, and `length` how many it has.
function Titles.At(shot: number, seconds: number, length: number): Card
	if shot == 1 then
		return { Black = 1 - rise(seconds, 0, 1.2), Title = 0, Line = 0 }
	elseif shot ~= LAST then
		return { Black = 0, Title = 0, Line = 0 }
	end
	local out = 1 - rise(seconds, length - 1.4, length - 0.3)
	return {
		Black = math.max(rise(seconds, length - 4.6, length - 1.6) * 0.94, 1 - out),
		Title = rise(seconds, 3, 5) * out,
		Line = rise(seconds, 4.2, 5.8) * out,
	}
end

return Titles
