--!strict
-- The player's half of Weather.luau: which buttons and sliders the panel has. The camera follows your
-- character, as in any game.
local StormView = require((script :: any).StormView)

local function whole(unit: string): (number) -> string
	return function(value: number): string
		return string.format(`%.0f{unit}`, value)
	end
end
local function percent(value: number): string
	return string.format("%.0f %%", value * 100)
end

StormView.Start({
	Title = "Weather",
	Figures = {
		StormView.Wind,
		{
			Label = "Rain",
			Read = function(state: Instance): string
				local rain, snow = StormView.Number(state, "Rain"), StormView.Number(state, "Snow")
				return if snow > rain then string.format("%3.0f mm/h snow", snow) else string.format("%3.0f mm/h", rain)
			end,
		},
		{
			Label = "Air",
			Read = function(state: Instance): string
				return string.format("%3.0f °C", StormView.Number(state, "Degrees"))
			end,
		},
		StormView.Clock,
	},
	Sections = {
		{ Name = "Sky", Open = true, Rows = {
			{ Kind = "grid", Key = "Look", Choices = { "Clear", "Fair cumulus", "Broken cloud", "Overcast", "Fog" } },
		} },
		{ Name = "Rain", Open = true, Rows = {
			{ Kind = "grid", Key = "Look", Columns = 3, Choices = { "Drizzle", "Rain", "Downpour" } },
		} },
		{ Name = "Wind only", Open = true, Rows = {
			{ Kind = "grid", Key = "Look", Columns = 3, Choices = { "Breeze", "Gale", "Dust storm" } },
		} },
		{ Name = "Winter", Open = true, Rows = {
			{ Kind = "grid", Key = "Look", Choices = { "Snow", "Blizzard" } },
		} },
		{ Name = "Storms", Open = true, Rows = {
			{ Kind = "grid", Key = "Look", Choices = {
				"Thunderstorm", "Dry lightning", "Hail storm", "Shelf cloud", "Squall line", "Supercell", "Hurricane",
			} },
		} },
		{ Name = "Storms that come and pass", Open = true, Rows = {
			{ Kind = "grid", Key = "Story", Choices = { "Passing storm", "Tornado outbreak", "Hurricane landfall", "Cold front" } },
		} },
		{ Name = "Change it", Open = false, Rows = {
			{ Kind = "slider", Key = "Hour", Label = "Time of day", Low = 0, High = 23.9, Write = function(value: number): string
				return string.format("%02d:%02d", math.floor(value), math.floor(value % 1 * 60))
			end },
			{ Kind = "slider", Key = "SetWind", Label = "Wind", Low = 0, High = 60, Write = whole(" m/s") },
			{ Kind = "slider", Key = "Heading", Label = "Wind from the west, turned by", Low = 0, High = 360, Write = whole("°") },
			{ Kind = "slider", Key = "SetRain", Label = "Rain or snow", Low = 0, High = 150, Write = whole(" mm/h") },
			{ Kind = "slider", Key = "SetHail", Label = "Hail", Low = 0, High = 1, Write = percent },
			{ Kind = "slider", Key = "SetCover", Label = "Cloud", Low = 0, High = 1, Write = percent },
			{ Kind = "slider", Key = "SetSight", Label = "Sight", Low = 40, High = 9000, Write = whole(" m") },
			{ Kind = "slider", Key = "SetStrikes", Label = "Lightning", Low = 0, High = 40, Write = whole(" a minute") },
			{ Kind = "switch", Key = "Blown", Label = "Wind moves you" },
			{ Kind = "switch", Key = "Pause", Label = "Hold still" },
		} },
	},
})
