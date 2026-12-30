--!native
--!strict
-- Where each of the band stands at a second of the song. The band and the cameras that follow it both ask here.

local Mesh = require(script.Parent.Parent.ConcertKit.Mesh)
local Places = require(script.Parent.Places)
local Sheet = require(script.Parent.Sheet)

local Walk = {}

local V = Vector3.new
local chance = Mesh.Chance

local SEEDS: { [string]: number } = { singer = 1, axel = 17, vera = 24, tor = 31 }
-- How far each goes from their place, in metres to a side.
local WANDER: { [string]: number } = { singer = 2.6, axel = 0.9, vera = 0.9, tor = 0.7 }

local function ease(t: number): number
	t = math.clamp(t, 0, 1)
	return t * t * (3 - 2 * t)
end

-- Who plays the solo: one guitar in its first half and the other after, or nobody.
function Walk.Soloist(now: Sheet.Now): string?
	if now.Section.Kind ~= "Solo" then
		return nil
	end
	return if now.In < now.Section.Bars / 2 then "axel" else "vera"
end

-- A place of their own for every four bars, and the way there in the first bar of them.
function Walk.Where(who: string, song: Sheet.Song, clock: number): Vector3
	local home = Places.Band[who].At
	local seed = SEEDS[who]
	if seed == nil then
		return home
	end
	local block = (clock - song.First) / (song.Bar * 4)
	local index = math.floor(block)
	local function place(k: number): Vector3
		-- Nobody walks before the song has begun.
		if k <= 1 then
			return home
		end
		local kind = Sheet.SectionAt(song, song.First + (k + 0.5) * song.Bar * 4).Kind
		local calm = if kind == "Verse" or kind == "Break" then 0.55 elseif kind == "Solo" then 0.2 else 1
		return home + V((chance(seed, k, 1) - 0.5) * 2 * WANDER[who] * calm, 0, (chance(seed, k, 2) - 0.6) * WANDER[who] * 0.35 * calm)
	end
	local at = place(index - 1):Lerp(place(index), ease((block - index) * 3.2))
	-- The one who plays the solo comes to the edge.
	local section = Sheet.SectionAt(song, clock)
	if section.Kind == "Solo" and (who == "axel" or who == "vera") then
		local half = (section.To - section.From) / 2
		local since = clock - section.From - (if who == "vera" then half else 0)
		if since > -song.Bar and since < half + song.Bar then
			local near = ease(math.min(since + song.Bar * 0.4, half + song.Bar * 0.6 - since) / song.Bar)
			at += V(if who == "axel" then 1.6 else -1.6, 0, 1.0) * near
		end
	end
	return at
end

return Walk
