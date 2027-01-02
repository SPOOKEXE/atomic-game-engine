--!strict
-- How dark the picture is and how much of the title shows, from the clock of a shot.
--
-- The film opens out of black. In its last shot the title comes up over the full picture, which goes
-- down by a quarter only once both lines have been read, so that the station and the one on the line
-- stay to be seen. Then all goes out, and shot 1 follows from black. `Sound` is how loud the film is,
-- which goes down earlier than the picture and is gone with it.
export type Card = { Black: number, Title: number, Line: number, Sound: number }

local LAST = 14
-- How far down the picture goes behind the title.
local DIM = 0.25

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
		local black = 1 - rise(seconds, 0, 1.2)
		return { Black = black, Title = 0, Line = 0, Sound = 1 - black }
	elseif shot ~= LAST then
		return { Black = 0, Title = 0, Line = 0, Sound = 1 }
	end
	local out = 1 - rise(seconds, length - 1.4, length - 0.3)
	return {
		Black = math.max(rise(seconds, 6, 8.4) * DIM, 1 - out),
		Title = rise(seconds, 3.5, 5.2) * out,
		Line = rise(seconds, 4.1, 5.5) * out,
		Sound = math.min(1 - rise(seconds, length - 4.6, length - 1.6) * 0.94, out),
	}
end

return Titles
