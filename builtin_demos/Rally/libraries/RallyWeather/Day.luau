--!strict
-- What other parts must know of the day: which frame draws it, and its haze. Everything is set from here, once.

-- Raster costs some 2 ms of the graphics card at 640x360, half of what the rays do. Its pools mirror the hazy picture and the
-- pale sky, where a traced pool mirrors a wood without haze, nearly black.
local PROFILE = Enum.RenderingProfile.RasterUpscaled

local Day = {
	-- `RayTracedPerformance` or `RasterUpscaled`.
	Profile = PROFILE,
	-- A traced mirror shows the world without its haze, a raster one shows the hazy picture. Who paints haze into a
	-- mirror by hand must do it only when this is true.
	Traced = string.find(PROFILE.Name, "RayTraced", 1, true) == 1,
	-- In the light the scene is drawn in, as a share of 1.
	Haze = Color3.fromRGB(176, 184, 187),
	-- Metres from the eye to the first haze, and what further way leaves 1/e of the view. The haze is as bright as the
	-- sky, so a little of it already turns black grey: the wood must be free of it for as far as it is to look dark.
	HazeStart = 40,
	HazeDistance = 130,
}

-- How much of what stands so many metres away is haze, 0 to 1.
function Day.HazeAt(distance: number): number
	return 1 - math.exp(-math.max(distance - Day.HazeStart, 0) / Day.HazeDistance)
end

return Day
