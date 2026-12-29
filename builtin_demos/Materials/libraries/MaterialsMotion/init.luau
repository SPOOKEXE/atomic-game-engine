--!strict
-- What the hall's two image graphs are given at a moment, from the server's time alone, so the
-- server and every client move their own copies alike and nothing about it is sent.
local Motion = {}

-- Seconds between two moments. The drift is slow enough that more would not show.
Motion.STEP = 1 / 30

-- Seconds of the hall now, or nil before the server has said when it started.
function Motion.Now(): number?
	local start = script:GetAttribute("Start")
	if typeof(start) ~= "number" then
		return nil
	end
	return math.max(0, workspace:GetServerTimeNow() - start) // Motion.STEP * Motion.STEP
end

function Motion.Pose(galaxy: ImageGraph, rune: ImageGraph, time: number)
	galaxy:SetInput("spin", (time * 4) % 360)
	galaxy:SetInput("glowspin", (-time * 2.5) % 360)
	galaxy:SetInput("swirl", 160 + math.sin(time * 0.4) * 50)
	galaxy:SetInput("twinkle", 0.55 + math.sin(time * 2.3) * 0.08)
	rune:SetInput("spin", (time * 30) % 360)
	rune:SetInput("pulse", 1.3 + math.sin(time * 2.2) * 0.35)
	rune:SetInput("ripple", time * 0.3)
end

return Motion
