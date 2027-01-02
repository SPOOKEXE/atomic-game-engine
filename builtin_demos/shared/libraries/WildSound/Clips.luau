--!strict
-- Every sound of `demoassets/shared/audio/wild` and its place in the mix. Files are levelled by kind (README.md beside
-- them), so these volumes are the whole mix.

export type Clip = {
	-- Files `name-1` to `name-Takes`, or 0 for the one file `name`.
	Takes: number,
	-- "wav" or "mp3".
	Form: string,
	Volume: number,
	-- Metres of full loudness, and metres where it is silent.
	Near: number,
	Far: number,
	-- The most it is tuned up or down, as a share.
	Pitch: number,
	-- Which group turns it up and down: "Beds", "Life" or "Body".
	Group: string,
	-- Gives way first when voices are short.
	Small: boolean?,
	Folder: string?,
}

local clips: { [string]: Clip } = {}

local function loop(name: string, volume: number, near: number, far: number, folder: string?)
	clips[name] = { Takes = 0, Form = "wav", Volume = volume, Near = near, Far = far, Pitch = 0, Group = "Beds", Folder = folder }
end

local function shot(name: string, takes: number, form: string, group: string, volume: number, near: number, far: number, pitch: number, small: boolean?)
	clips[name] = { Takes = takes, Form = form, Volume = volume, Near = near, Far = far, Pitch = pitch, Group = group, Small = small }
end

loop("wind-leaves", 0.8, 10, 60)
loop("wind-needles", 0.78, 10, 60)
loop("wind-grass", 0.42, 10, 60)
loop("wind-ridge", 0.7, 10, 60)
loop("surf-far", 0.85, 60, 1100)
loop("surf-wash", 0.7, 9, 110)
loop("surf-pebbles", 0.4, 5, 45)
loop("lake", 0.42, 4, 40)
loop("creek-small", 0.5, 3, 40)
loop("creek", 0.65, 5, 70)
loop("creek-big", 0.85, 9, 130)
loop("waterfall", 1.1, 9, 260)
loop("meadow", 0.46, 10, 60)
loop("bees", 0.3, 1.2, 9)
loop("crickets", 0.5, 10, 60)
loop("dawn", 0.62, 10, 60)
loop("campfire", 0.75, 2.5, 35)
loop("cabin", 0.7, 10, 60)
loop("rain", 0.55, 10, 60, "storm")

shot("chaffinch", 4, "mp3", "Life", 0.6, 9, 130, 0.03)
shot("tit", 3, "mp3", "Life", 0.5, 9, 120, 0.04)
shot("wren", 3, "mp3", "Life", 0.6, 8, 110, 0.03)
shot("blackbird", 5, "mp3", "Life", 0.65, 11, 160, 0.03)
shot("robin", 4, "mp3", "Life", 0.5, 8, 110, 0.03)
shot("cuckoo", 2, "mp3", "Life", 0.6, 22, 320, 0.02)
shot("woodpecker", 3, "mp3", "Life", 0.65, 18, 260, 0.06)
shot("crow", 3, "mp3", "Life", 0.6, 20, 300, 0.06)
shot("pigeon", 2, "mp3", "Life", 0.5, 12, 150, 0.03)
shot("gull", 4, "mp3", "Life", 0.55, 20, 280, 0.06)
shot("owl", 2, "mp3", "Life", 0.65, 22, 300, 0.04)

for _, ground in { "grass", "litter", "sand", "gravel", "rock", "boards", "water" } do
	shot("step-" .. ground, 5, "wav", "Body", 0.3, 4, 45, 0.07, true)
end
clips["step-grass"].Volume = 0.22
clips["step-sand"].Volume = 0.24
clips["step-boards"].Volume = 0.36
for _, plant in { "grass", "fern", "bush" } do
	shot(`brush-{plant}-soft`, 4, "mp3", "Body", 0.17, 4, 35, 0.08, true)
	shot(`brush-{plant}-hard`, 4, "mp3", "Body", 0.3, 5, 45, 0.08, true)
end
shot("land", 3, "wav", "Body", 0.5, 4, 45, 0.06)
shot("wade", 4, "mp3", "Body", 0.4, 5, 50, 0.08, true)
shot("twig", 4, "wav", "Body", 0.32, 4, 50, 0.12, true)
shot("berries", 4, "wav", "Body", 0.4, 3, 20, 0.08)
shot("door", 2, "mp3", "Body", 0.6, 4, 45, 0.05)
shot("axe", 4, "wav", "Body", 0.8, 8, 220, 0.05)
shot("tree-creak", 4, "mp3", "Life", 0.4, 7, 80, 0.12, true)
shot("tree-crash", 2, "mp3", "Body", 1, 14, 400, 0.05)
shot("gust", 3, "mp3", "Beds", 0.55, 14, 120, 0.1, true)
shot("surf-breaker", 4, "mp3", "Beds", 0.9, 14, 260, 0.08)
shot("surf-hiss", 3, "mp3", "Beds", 0.5, 8, 80, 0.08, true)
shot("sail", 3, "mp3", "Body", 0.6, 5, 70, 0.08)
shot("rope", 3, "wav", "Body", 0.4, 3, 30, 0.08, true)
shot("foghorn", 0, "mp3", "Life", 1.1, 120, 3500, 0)

return clips
