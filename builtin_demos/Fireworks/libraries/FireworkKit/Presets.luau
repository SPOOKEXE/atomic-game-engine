--!strict
-- The shells of the show, in metres, seconds and colours as light, where 1 is white and a
-- star may be far beyond it. `Shell.luau` turns a row into effects.
--
-- A shell is a graph. Its head has a list of pops, each pop starts a burst, a burst is stars,
-- and each kind of star has a list of pops again. So one star into five into twenty-five is
-- three bursts that name each other, and a shell that breaks three times on its way up is a
-- head with three pops.
--
-- The first six are those of the Godot project FireHazardLabV2, number for number. What one
-- of them leaves out has the value `BurstPreset.gd` starts with, and the crossette is the one
-- of `NightTestField.tscn`, which its maker went on tuning after the preset file was saved.
-- The others are made for this show.

export type Span = { number } -- least, most
export type Stops = { { number } } -- time, value
export type Tints = { { number } } -- time, red, green, blue

-- What a star leaves behind it. `Rate` is a second along each star.
export type Spark = {
	Rate: number,
	Life: Span,
	Size: Span,
	Wander: number,
	Gravity: number,
	Inherit: number,
	Light: number,
	Tints: Tints,
	LightOver: Stops?,
	SizeOver: Stops?,
	Flicker: number,
}
export type Smoke = {
	Rate: number,
	Life: Span,
	Size: number,
	Growth: number,
	Opacity: number,
	Shade: { number },
	FadeIn: number,
	FadePower: number,
	Drift: { number },
	Wander: number,
	Inherit: number,
}
export type Star = {
	Count: number,
	Speed: Span,
	Life: Span,
	Drag: number,
	Gravity: number,
	Size: number,
	Jitter: number, -- degrees off its even place
	Light: number,
	Tints: Tints,
	LightOver: Stops?,
	SizeOver: Stops?,
	FadeFrom: number, -- the share of its life after which it goes out
	Glow: number, -- how bright the halo round it is, and how many times as wide
	GlowSize: number,
	Spark: Spark?,
	Smoke: Smoke?,
	Ring: boolean?, -- all in one plane, and not over a ball
	Lean: number?, -- degrees that plane leans
	Cone: number?, -- degrees off straight up, and not to all sides
	Inherit: number?, -- the share it takes of the speed of what bursts
	Strobe: { number }?, -- how much of its light it loses, and how many times a second
	Again: { number }?, -- how many more such rounds, and how many seconds apart
	Cut: Span?, -- the share of its life after which it breaks up
	Pops: { Pop }?,
	Lamps: Lamps?,
}
-- What happens to each star of one kind, or to the head of a shell.
export type Pop = {
	Burst: Burst,
	At: Span?, -- the share of its life at which it does, or at its end
	Every: number?, -- only one star in so many
	Skip: number?, -- after the first so many
	Chance: number?,
	Scale: number?, -- how large the burst is, and all that comes of it
}
export type Noise = { Id: string, Db: number, Range: number, After: number?, Chance: number? }
-- A lamp where something bursts, or that rides on one star in `Every`.
export type Lamp = { Tint: { number }, Light: number, Reach: number, Hold: number, Fade: number }
export type Lamps = { Every: number, Lamp: Lamp }
export type Burst = {
	Name: string,
	Blink: number?, -- how wide the flash in the middle is
	Stars: { Star },
	Noises: { Noise }?,
	Lamp: Lamp?,
}
export type Launch = {
	Speed: number,
	Tilt: number,
	Gravity: number,
	Drag: number,
	Time: number,
	Head: number,
	Spark: Spark,
	Smoke: Smoke,
	Flash: number,
	PuffLife: number,
	PuffSize: number,
	PuffOpacity: number,
	Tint: { number }?, -- the colour of a comet's head, gold if left out
	Hush: boolean?, -- no thump and no puff: a fountain has no lifting charge
}
export type Preset = {
	Name: string,
	Launch: Launch,
	Pops: { Pop }, -- none for a comet
	Mine: Burst?, -- what comes out of the mortar at once, and then no shell does
}

local function With<T>(plain: T, over: any): T
	local made = table.clone(plain :: any)
	for key, value in over do
		made[key] = value
	end
	return made
end

local SPARK: Spark = {
	Rate = 31,
	Life = { 0.40, 0.72 },
	Size = { 0.065, 0.11 },
	Wander = 0.78,
	Gravity = 3.2,
	Inherit = 0.085,
	Light = 1,
	Tints = { { 0, 1, 0.43, 0.10 } },
	Flicker = 0.75,
}
local SMOKE: Smoke = {
	Rate = 6.5,
	Life = { 2.2, 4 },
	Size = 0.58,
	Growth = 1.45,
	Opacity = 0.095,
	Shade = { 0.45, 0.48, 0.55 },
	FadeIn = 0.14,
	FadePower = 1.35,
	Drift = { 0.24, 0.25, 0 },
	Wander = 0.24,
	Inherit = 0,
}
local STAR: Star = {
	Count = 72,
	Speed = { 13, 18 },
	Life = { 1.33, 1.99 },
	Drag = 0.7,
	Gravity = 4,
	Size = 0.21,
	Jitter = 6.3,
	Light = 1,
	Tints = { { 0, 1, 0.96, 0.78 }, { 0.09, 1, 0.923, 0.714 }, { 0.18, 1, 0.84, 0.57 }, { 0.27, 1, 0.757, 0.426 }, { 0.36, 1, 0.72, 0.36 } },
	FadeFrom = 0.57,
	Glow = 0,
	GlowSize = 1,
	Spark = SPARK,
	Smoke = SMOKE,
}
-- The rising shell burns a gold tail and leaves a thread of smoke. Its speed and its fall
-- are four times what the project's inspector shows, as `ShellFlightPath.gd` has it.
local LAUNCH: Launch = {
	Speed = 56,
	Tilt = 3,
	Gravity = 14,
	Drag = 0.2,
	Time = 1.45,
	Head = 0.3,
	Spark = With(SPARK, {
		Rate = 200,
		Life = { 0.05, 1.2 },
		Size = { 0.16, 0.29 },
		Wander = 0.62,
		Gravity = 0.6,
		Inherit = 0,
		Tints = { { 0, 1, 0.91, 0.54 }, { 0.08, 0.646, 0.349, 0.055 }, { 1, 0.632, 0.327, 0.036 } },
	}),
	Smoke = With(SMOKE, { Rate = 51, Life = { 3.6, 4.85 }, Size = 0.36, Growth = 1.4, Opacity = 0.1, Shade = { 0.48, 0.46, 0.43 } }),
	Flash = 1.15,
	PuffLife = 2.05,
	PuffSize = 3.6,
	PuffOpacity = 0.5,
}

-- A lamp of this colour as bright as the flash of a shell, and what is heard of one.
local function Flare(tint: { number }, light: number?): Lamp
	return { Tint = tint, Light = light or 3200, Reach = 170, Hold = 0.05, Fade = 1.2 }
end
local function Boom(db: number, range: number): { Noise }
	return { { Id = "burst", Db = db, Range = range }, { Id = "tail", Db = -12, Range = range, After = 0.45 } }
end
-- Rides on every so many-th star of a round and lasts as long as that star burns well.
local function Riding(every: number, tint: { number }, light: number, hold: number, fade: number): Lamps
	return { Every = every, Lamp = { Tint = tint, Light = light, Reach = 80, Hold = hold, Fade = fade } }
end
-- The usual shell: it climbs, dies and is a round of stars.
local function Shot(name: string, stars: { Star }, lamp: Lamp, db: number?, range: number?): Preset
	return {
		Name = name,
		Launch = LAUNCH,
		Pops = { { Burst = { Name = "Burst", Blink = 5, Stars = stars, Noises = Boom(db or -5, range or 28), Lamp = lamp } } },
	}
end

local AMBER, AZURE, SCARLET, VIOLET, PEARL = { 1, 0.62, 0.24 }, { 0.12, 0.42, 1 }, { 1, 0.05, 0.03 }, { 0.62, 0.12, 1 }, { 1, 0.93, 0.82 }

local GOLD = Shot("Gold Chrysanthemum", { With(STAR, { Lamps = Riding(12, AMBER, 260, 0.9, 0.7) }) }, Flare(AMBER))

local SILVER = Shot("Silver Chrysanthemum", {
	With(STAR, {
		Lamps = Riding(6, AZURE, 420, 0.6, 0.6),
		Count = 34,
		Speed = { 28.5, 30.3 },
		Life = { 1, 1.5 },
		Drag = 2.45,
		Gravity = 0.9,
		Size = 0.475,
		Light = 2.8,
		Tints = { { 0, 0.0039, 0.41, 1 } },
		Glow = 0.59,
		GlowSize = 5.9,
		Spark = With(SPARK, {
			Rate = 48,
			Life = { 0.5, 0.88 },
			Size = { 0.036, 0.061 },
			Gravity = 0.7,
			Inherit = 0.12,
			Light = 4,
			Tints = { { 0, 0.759, 0.487, 0.216 } },
		}),
		Smoke = With(SMOKE, { Rate = 32, Life = { 8.6, 12 }, Size = 0.66, Growth = 2.27, Opacity = 0.05, Shade = { 0.45, 0.45, 0.452 }, Wander = 0.14 }),
	}),
}, Flare(PEARL))

local GOLD_RED = Shot("Gold Outer Red Inner", {
	With(STAR, {
		Lamps = Riding(13, AMBER, 320, 1.1, 0.9),
		Count = 74,
		Speed = { 22, 25 },
		Life = { 1.95, 2.35 },
		Drag = 0.47,
		Gravity = 2.9,
		Size = 0.36,
		Light = 1.65,
		Tints = { { 0, 1, 0.83, 0.34 }, { 1, 1, 0.46, 0.06 } },
		Glow = 0.82,
		GlowSize = 5.5,
		Spark = With(SPARK, {
			Rate = 65,
			Life = { 0.8, 1.15 },
			Size = { 0.16, 0.23 },
			Wander = 0.38,
			Light = 2.1,
			Tints = { { 0, 1, 0.68, 0.18 }, { 1, 1, 0.27, 0.01 } },
		}),
		Smoke = With(SMOKE, { Rate = 1.5 }),
	}),
	With(STAR, {
		Count = 38,
		Speed = { 7.5, 10 },
		Life = { 1.7, 2.1 },
		Drag = 0.5,
		Gravity = 2,
		Size = 0.32,
		Jitter = 0,
		Light = 2,
		Tints = { { 0, 1, 0.008, 0.023 }, { 1, 1, 0.015, 0.004 } },
		Glow = 1.1,
		GlowSize = 6.5,
		Spark = false,
		Smoke = false,
	}),
}, Flare(AMBER))

local CROSS: Burst = {
	Name = "Arms",
	Blink = 1.6,
	Stars = {
		With(STAR, {
			Ring = true,
			Inherit = 0.3,
			Count = 3,
			Speed = { 8.25, 9.8 },
			Life = { 1.47, 1.47 },
			Drag = 0.91,
			Size = 0.54,
			Jitter = 0,
			Light = 9.5,
			Tints = { { 0, 0.925, 0.851, 1 }, { 0.184, 1, 0, 0.133 }, { 1, 1, 0.014, 0.13 } },
			Glow = 1.19,
			GlowSize = 12,
			Spark = With(SPARK, { Rate = 19.1, Life = { 1.7, 3 }, Size = { 0.036, 0.061 }, Tints = { { 0, 1, 0.76, 0.42 } }, Light = 10.6 }),
			Smoke = With(SMOKE, { Rate = 11.3, Life = { 1.3, 2.3 }, Size = 0.65 }),
		}),
	},
	Noises = { { Id = "split-pop", Db = -10, Range = 64, Chance = 0.4 } },
}
local CROSSETTE = Shot("Crossette", {
	With(STAR, {
		Cut = { 0.43, 0.61 },
		Pops = { { Burst = CROSS } },
		Lamps = Riding(7, AZURE, 600, 1.2, 0.5),
		Count = 40,
		Speed = { 46.1, 46.1 },
		Life = { 2.14, 3.97 },
		Drag = 1.34,
		Size = 0.6,
		Jitter = 0,
		Light = 3.755,
		Tints = { { 0, 0, 0.236, 1 }, { 0.75, 1, 0, 0.691 } },
		LightOver = { { 0, 0 }, { 0.144, 1.99 }, { 0.26, 3.33 }, { 0.477, 3.89 }, { 0.783, 3.38 }, { 1, 0 } },
		Glow = 3,
		GlowSize = 4.2,
		Spark = With(SPARK, {
			Rate = 205.5,
			Life = { 0.135, 1.435 },
			Size = { 0.1, 0.166 },
			Wander = 0.91,
			Light = 10.6,
			Tints = { { 0, 1, 1, 1 }, { 0.159, 1, 0.955, 0.854 }, { 0.164, 1, 0.81, 0.38 }, { 0.276, 0.664, 0.38, 0.042 }, { 1, 0.653, 0.366, 0.032 } },
			LightOver = { { 0, 1 }, { 0.092, 1 }, { 0.148, 0.025 }, { 0.22, 0.977 }, { 0.416, 0.965 }, { 0.659, 0.616 }, { 1, 0 } },
			SizeOver = { { 0, 1.78 }, { 0.42, 1.72 }, { 0.607, 1.39 }, { 0.774, 0.7 }, { 1, 0 } },
		}),
		Smoke = With(SMOKE, { Rate = 45.6, Life = { 6.6, 9.15 }, Size = 0.98, Growth = 1.98, FadeIn = 0.29, FadePower = 2, Wander = 0.41 }),
	}),
}, Flare(PEARL, 4000), 4, 64)

local COLOURS: Tints = { { 0, 0.08, 0.84, 1 }, { 0.3, 1, 0.65, 0.18 }, { 0.62, 1, 0.18, 0.57 }, { 1, 0.66, 0.14, 1 } }
local BRIGHT: Stops = { { 0, 0.4 }, { 0.27, 1.75 }, { 0.55, 1.05 }, { 0.84, 0.62 }, { 1, 0.18 } }
local WIDE: Stops = { { 0, 0.55 }, { 0.29, 1.72 }, { 0.61, 1.12 }, { 0.85, 0.63 }, { 1, 0.23 } }
local BLOOM: Burst = {
	Name = "Arms",
	Blink = 1.6,
	Stars = {
		With(STAR, {
			Ring = true,
			Inherit = 0.3,
			Count = 4,
			Speed = { 6.8, 6.8 },
			Life = { 1.05, 1.05 },
			Size = 0.3,
			Jitter = 0,
			Light = 1.65,
			Tints = COLOURS,
			LightOver = BRIGHT,
			SizeOver = WIDE,
			FadeFrom = 0.78,
			Glow = 0.37,
			GlowSize = 3.6,
			Spark = With(SPARK, { Rate = 5, Life = { 0.38, 0.68 }, Inherit = 0.1, Wander = 0.65, Tints = { { 0, 1, 0.76, 0.42 } } }),
			Smoke = With(SMOKE, { Rate = 1.8, Life = { 1.3, 2.3 }, Size = 0.65 }),
		}),
	},
	Noises = { { Id = "split-pop", Db = -12, Range = 28, Chance = 0.7 } },
}
local LIFETIME = Shot("Star Lifetime", {
	With(STAR, {
		Cut = { 0.645, 0.695 },
		Pops = { { Burst = BLOOM } },
		Lamps = Riding(4, AZURE, 300, 1.2, 0.5),
		Count = 18,
		Speed = { 13.5, 13.5 },
		Life = { 2.09, 2.41 },
		Size = 0.5,
		Light = 1.65,
		Tints = COLOURS,
		LightOver = BRIGHT,
		SizeOver = WIDE,
		FadeFrom = 0.78,
		Glow = 0.37,
		GlowSize = 3.6,
		Spark = With(SPARK, {
			Rate = 8,
			Life = { 0.59, 1.05 },
			Size = { 0.053, 0.089 },
			Tints = { { 0, 1, 0.87, 0.58 }, { 0.47, 1, 0.42, 0.2 }, { 1, 0.64, 0.09, 0.19 } },
			LightOver = { { 0, 1.2 }, { 0.45, 0.74 }, { 1, 0.15 } },
			SizeOver = { { 0, 1.12 }, { 1, 0.46 } },
		}),
		Smoke = With(SMOKE, { Rate = 3.5 }),
	}),
}, Flare(AZURE))

local COMET: Preset = {
	Name = "Comet",
	Launch = {
		Speed = 48,
		Tilt = 8,
		Gravity = 12.6,
		Drag = 0.12,
		Time = 1.48,
		Head = 0.64,
		Spark = With(SPARK, {
			Rate = 105,
			Life = { 0.46, 1.05 },
			Size = { 0.33, 0.58 },
			Wander = 0.62,
			Gravity = 0.6,
			Inherit = 0,
			Tints = { { 0, 1, 0.96, 0.68 }, { 0.3, 0.93, 0.632, 0.223 }, { 0.82, 0.564, 0.156, 0.033 }, { 1, 0, 0, 0 } },
		}),
		Smoke = With(SMOKE, { Rate = 19, Life = { 1.2, 1.4 }, Size = 1.8, Growth = 1.4, Opacity = 0.24, Shade = { 0.48, 0.46, 0.43 } }),
		Flash = 0.65,
		PuffLife = 0.8,
		PuffSize = 3.6,
		PuffOpacity = 0.5,
	},
	Pops = {},
}

-- --- the shells of this show ---------------------------------------------------

local LEAF, ROSE, SEA = { 0.2, 1, 0.16 }, { 1, 0.1, 0.42 }, { 0.05, 0.95, 0.75 }
-- One colour that starts near white and goes out darker.
local function Hue(tint: { number }): Tints
	return {
		{ 0, 0.6 + 0.4 * tint[1], 0.6 + 0.4 * tint[2], 0.6 + 0.4 * tint[3] },
		{ 0.12, tint[1], tint[2], tint[3] },
		{ 1, tint[1] * 0.8, tint[2] * 0.8, tint[3] * 0.8 },
	}
end
-- A round star that burns in one colour and leaves nothing.
local function Peony(count: number, speed: Span, life: Span, tint: { number }, over: any?): Star
	return With(
		With(STAR, {
			Count = count,
			Speed = speed,
			Life = life,
			Drag = 1.1,
			Gravity = 2.4,
			Size = 0.5,
			Jitter = 3,
			Light = 5,
			Tints = Hue(tint),
			FadeFrom = 0.72,
			Glow = 0.9,
			GlowSize = 6,
			Spark = false,
			Smoke = false,
		}),
		over or {}
	)
end

-- One star into five, into twenty-five, into a hundred and twenty-five, into as many small
-- ones again. Each burst names the next.
-- The trails outlive their stars by enough that the whole tree hangs in the sky.
local STEPS = {
	{ Tint = AMBER, Speed = 34, Life = 1.05, Size = 0.85, Rate = 170, Trail = { 1.5, 3.1 }, Grain = 0.2, Blink = 8 },
	{ Tint = SEA, Speed = 23, Life = 0.95, Size = 0.65, Rate = 110, Trail = { 1.1, 2.2 }, Grain = 0.16, Blink = 4.5 },
	{ Tint = VIOLET, Speed = 15, Life = 0.85, Size = 0.5, Rate = 60, Trail = { 0.7, 1.5 }, Grain = 0.14, Blink = 2.8 },
	{ Tint = ROSE, Speed = 10, Life = 1.3, Size = 0.4, Rate = 22, Trail = { 0.4, 0.9 }, Grain = 0.12, Blink = 1.6 },
}
local function Cascade(step: number): Burst
	local row = STEPS[step]
	return {
		Name = if step == 1 then "Burst" else `Generation{step}`,
		Blink = row.Blink,
		Stars = {
			Peony(5, { row.Speed, row.Speed }, { row.Life, row.Life * 1.12 }, row.Tint, {
				Size = row.Size,
				Light = 5,
				Jitter = 0,
				Drag = 1.3,
				Gravity = 3,
				-- A star that breaks up does so while it burns.
				FadeFrom = if step < #STEPS then 0.97 else 0.5,
				Inherit = 0.25,
				GlowSize = 8,
				Glow = 1.4,
				Spark = With(SPARK, { Rate = row.Rate, Life = row.Trail, Size = { row.Grain * 0.75, row.Grain * 1.25 }, Wander = 0.35, Gravity = 0.8, Light = 5, Tints = Hue(row.Tint) }),
				Lamps = if step == 1 then Riding(1, AMBER, 420, 1.05, 0.2) elseif step == 2 then Riding(4, SEA, 260, 0.95, 0.2) else nil,
				Pops = if step < #STEPS then { { Burst = Cascade(step + 1) } } else nil,
			}),
		},
		Noises = if step == 1
			then Boom(-3, 36)
			else { { Id = "split-pop", Db = -5 - 2 * step, Range = 48, Chance = ({ 1, 1, 0.6, 0.12 })[step] } },
		Lamp = if step == 1 then Flare(AMBER) else nil,
	}
end
local CASCADE: Preset = { Name = "Cascade", Launch = LAUNCH, Pops = { { Burst = Cascade(1), Scale = 0.75 } } }

-- Stars that glow like coals and then crackle, each in its own time and three times over.
local CRACKLE: Burst = {
	Name = "Crackle",
	Blink = 0.8,
	Stars = {
		Peony(9, { 5, 15 }, { 0.12, 0.34 }, PEARL, { Size = 0.34, Light = 2.4, Jitter = 40, Drag = 3, Glow = 0.2, GlowSize = 5, Again = { 2, 0.09 }, Lamps = Riding(216, PEARL, 420, 0.05, 0.2) }),
	},
	Noises = { { Id = "crackle", Db = -9, Range = 48, Chance = 0.3 } },
}
local EGGS = Shot("Dragon Eggs", {
	Peony(90, { 34, 39 }, { 1.9, 3.1 }, { 1, 0.24, 0.03 }, {
		Size = 0.34,
		Light = 1.2,
		Glow = 0.5,
		Drag = 1.35,
		FadeFrom = 0.98,
		Spark = With(SPARK, { Rate = 34, Life = { 0.5, 1 }, Light = 1.6 }),
		Smoke = With(SMOKE, { Rate = 2 }),
		Lamps = Riding(14, { 1, 0.3, 0.08 }, 160, 1.4, 0.8),
		Pops = { { Burst = CRACKLE } },
	}),
}, Flare({ 1, 0.4, 0.15 }))

-- Gold that hangs in the air and comes down as a curtain. One star in four ends in glitter.
local GLITTER: Burst = {
	Name = "Glitter",
	Stars = { Peony(6, { 1, 4 }, { 0.5, 1.1 }, PEARL, { Size = 0.2, Light = 3, Jitter = 50, Strobe = { 1, 16 }, Glow = 0.5, GlowSize = 5 }) },
}
local WILLOW = Shot("Brocade Willow", {
	With(STAR, {
		Count = 90,
		Speed = { 33, 38 },
		Life = { 3.9, 5 },
		Drag = 1.25,
		Gravity = 3.1,
		Size = 0.3,
		Jitter = 5,
		Light = 1.6,
		Tints = { { 0, 1, 0.9, 0.6 }, { 0.12, 1, 0.66, 0.2 }, { 0.7, 1, 0.42, 0.06 }, { 1, 0.8, 0.2, 0.02 } },
		FadeFrom = 0.8,
		Glow = 0.6,
		GlowSize = 5,
		Spark = With(SPARK, {
			Rate = 44,
			Life = { 1.2, 2.9 },
			Size = { 0.11, 0.18 },
			Wander = 0.42,
			Gravity = 1.1,
			Inherit = 0.05,
			Light = 2.4,
			Tints = { { 0, 1, 0.82, 0.42 }, { 0.3, 1, 0.55, 0.12 }, { 1, 0.7, 0.16, 0.01 } },
			Flicker = 0.9,
		}),
		Smoke = With(SMOKE, { Rate = 2.2 }),
		Lamps = Riding(13, AMBER, 300, 2.4, 1.6),
		Pops = { { Burst = GLITTER, Every = 4, At = { 0.72, 0.95 } }, { Burst = GLITTER, Every = 4, Skip = 2 } },
	}),
}, Flare(AMBER, 4000), -2, 40)

-- A blue ball in a leaning ring of gold.
local SATURN = Shot("Saturn", {
	Peony(130, { 17, 18.5 }, { 1.9, 2.4 }, AZURE, { Drag = 0.9, Lamps = Riding(21, AZURE, 360, 1, 0.9) }),
	With(STAR, {
		Count = 60,
		Speed = { 37, 38 },
		Life = { 1.9, 2.3 },
		Drag = 0.9,
		Gravity = 2.2,
		Size = 0.4,
		Jitter = 0,
		Ring = true,
		Lean = 24,
		Light = 2.2,
		Tints = { { 0, 1, 0.9, 0.6 }, { 0.2, 1, 0.66, 0.2 }, { 1, 1, 0.4, 0.05 } },
		Glow = 0.9,
		GlowSize = 6,
		Spark = With(SPARK, { Rate = 60, Life = { 0.4, 0.8 }, Size = { 0.1, 0.16 }, Wander = 0.3, Light = 2 }),
		Smoke = false,
	}),
}, Flare(AZURE))

-- A few thick arms that bend down and carry a flower each at their tips.
local COCONUT: Burst = {
	Name = "Coconut",
	Blink = 2.4,
	Stars = { Peony(16, { 9, 11 }, { 0.8, 1.2 }, LEAF, { Size = 0.34, Inherit = 0.2, Drag = 1.6 }) },
	Noises = { { Id = "split-pop", Db = -7, Range = 48 } },
	Lamp = { Tint = LEAF, Light = 200, Reach = 80, Hold = 0.05, Fade = 0.7 },
}
local PALM = Shot("Palm", {
	With(STAR, {
		Count = 13,
		Speed = { 34, 39 },
		Life = { 1.9, 2.3 },
		Drag = 0.85,
		Gravity = 7.5,
		Size = 0.7,
		Jitter = 7,
		Light = 3,
		Tints = { { 0, 1, 0.92, 0.7 }, { 0.2, 1, 0.7, 0.28 }, { 1, 1, 0.45, 0.1 } },
		FadeFrom = 0.96,
		Glow = 1.4,
		GlowSize = 6,
		Spark = With(SPARK, {
			Rate = 260,
			Life = { 0.5, 1.7 },
			Size = { 0.14, 0.27 },
			Wander = 0.9,
			Gravity = 1.4,
			Light = 3.4,
			Tints = { { 0, 1, 0.84, 0.46 }, { 0.25, 1, 0.52, 0.12 }, { 1, 0.7, 0.18, 0.02 } },
		}),
		Smoke = With(SMOKE, { Rate = 20, Size = 0.9, Growth = 2 }),
		Lamps = Riding(3, AMBER, 420, 1.7, 0.4),
		Pops = { { Burst = COCONUT } },
	}),
}, Flare(AMBER), -3, 36)

-- White stars that blink while they sink.
local STROBE = Shot("Strobe", {
	Peony(140, { 36, 42 }, { 3, 4.6 }, PEARL, {
		Drag = 1.9,
		Gravity = 1.5,
		Size = 0.42,
		Light = 5,
		Jitter = 10,
		FadeFrom = 0.9,
		Strobe = { 1, 9 },
		Smoke = With(SMOKE, { Rate = 1.5 }),
	}),
	Peony(70, { 19, 21 }, { 1.7, 2.2 }, SCARLET),
}, Flare(PEARL))

-- One shell that breaks three times on its way up and is another colour each time.
local function Break(name: string, tint: { number }, inner: { number }, count: number): Burst
	return {
		Name = name,
		Blink = 5,
		Stars = {
			Peony(count, { 24, 26 }, { 1.5, 2 }, tint, { Drag = 1.2, Inherit = 0.15, Spark = With(SPARK, { Rate = 26, Life = { 0.3, 0.55 }, Light = 3, Wander = 0.2, Tints = Hue(tint) }), Lamps = Riding(12, tint, 340, 0.8, 0.7) }),
			Peony(count // 2, { 10, 11 }, { 1.2, 1.6 }, inner, { Drag = 1.2, Inherit = 0.15 }),
		},
		Noises = Boom(-4, 30),
		Lamp = Flare(tint),
	}
end
local TRIPLE: Preset = {
	Name = "Triple Break",
	Launch = With(LAUNCH, { Speed = 55, Time = 1.95, Head = 0.4 }),
	Pops = {
		{ Burst = Break("First", SCARLET, PEARL, 70), At = { 0.4, 0.4 }, Scale = 0.85 },
		{ Burst = Break("Second", LEAF, PEARL, 80), At = { 0.68, 0.68 } },
		{ Burst = Break("Burst", AZURE, AMBER, 96), Scale = 1.15 },
	},
}

-- No shell at all: the mortar throws its stars up in a cone.
local MINE: Preset = {
	Name = "Mine",
	Launch = With(LAUNCH, { Time = 0, Flash = 2, Tilt = 0 }),
	Pops = {},
	Mine = {
		Name = "Fan",
		Stars = {
			Peony(46, { 30, 52 }, { 1.5, 2.3 }, SEA, { Cone = 17, Drag = 0.5, Gravity = 9, Size = 0.42, Lamps = Riding(9, SEA, 200, 1, 0.8) }),
			With(STAR, {
				Count = 40,
				Speed = { 24, 46 },
				Life = { 1.4, 2.2 },
				Drag = 0.5,
				Gravity = 9,
				Cone = 22,
				Light = 2.4,
				Spark = With(SPARK, { Rate = 60, Life = { 0.4, 0.9 }, Light = 1.6 }),
				Smoke = With(SMOKE, { Rate = 4 }),
				Pops = { { Burst = GLITTER, Every = 3 } },
			}),
		},
		Lamp = { Tint = AMBER, Light = 160, Reach = 60, Hold = 0.05, Fade = 0.5 },
	},
}

return {
	Shells = { GOLD, SILVER, GOLD_RED, CROSSETTE, LIFETIME, COMET, CASCADE, EGGS, WILLOW, SATURN, PALM, STROBE, TRIPLE, MINE },
	-- What `Assortment.luau` makes more of them with.
	With = With,
	Star = STAR,
	Spark = SPARK,
	Smoke = SMOKE,
	Launch = LAUNCH,
	Comet = COMET,
	Crackle = CRACKLE,
	Glitter = GLITTER,
	Peony = Peony,
	Hue = Hue,
	Shot = Shot,
	Flare = Flare,
	Boom = Boom,
	Riding = Riding,
	Break = Break,
	Tints = { Amber = AMBER, Azure = AZURE, Scarlet = SCARLET, Violet = VIOLET, Pearl = PEARL, Leaf = LEAF, Rose = ROSE, Sea = SEA },
}
