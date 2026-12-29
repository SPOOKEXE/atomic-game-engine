--!strict
-- The shells of the Godot project FireHazardLabV2, number for number: metres, seconds, and
-- colours as light, where 1 is white and a star may be far beyond it. A field left out has
-- the value `BurstPreset.gd` starts with, and `Shell.luau` turns a row into emitters.
--
-- The crossette is the one of `NightTestField.tscn`, which its maker went on tuning after
-- the preset file was saved.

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
	Glow: number, -- how bright the soft disc round it is, and how many times as wide
	GlowSize: number,
	Spark: Spark?,
	Smoke: Smoke?,
}
-- What each star breaks into, as so many arms in a plane of their own.
export type Split = {
	At: Span, -- the share of a star's life it lives until then
	Inherit: number,
	Child: Star,
	PopDb: number,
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
}
export type Preset = {
	Name: string,
	Launch: Launch,
	Stars: { Star }, -- none for a comet
	Split: Split?, -- of the first of them
	BoomDb: number,
	Range: number,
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

local GOLD: Preset = { Name = "Gold Chrysanthemum", Launch = LAUNCH, Stars = { STAR }, BoomDb = -5, Range = 28 }

local SILVER: Preset = {
	Name = "Silver Chrysanthemum",
	Launch = LAUNCH,
	Stars = {
		With(STAR, {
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
	},
	BoomDb = -5,
	Range = 28,
}

local GOLD_RED: Preset = {
	Name = "Gold Outer Red Inner",
	Launch = LAUNCH,
	Stars = {
		With(STAR, {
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
	},
	BoomDb = -5,
	Range = 28,
}

local CROSSETTE: Preset = {
	Name = "Crossette",
	Launch = LAUNCH,
	Stars = {
		With(STAR, {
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
	},
	Split = {
		At = { 0.43, 0.61 },
		Inherit = 0.3,
		PopDb = -10,
		Child = With(STAR, {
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
	BoomDb = 4,
	Range = 64,
}

local COLOURS: Tints = { { 0, 0.08, 0.84, 1 }, { 0.3, 1, 0.65, 0.18 }, { 0.62, 1, 0.18, 0.57 }, { 1, 0.66, 0.14, 1 } }
local BRIGHT: Stops = { { 0, 0.4 }, { 0.27, 1.75 }, { 0.55, 1.05 }, { 0.84, 0.62 }, { 1, 0.18 } }
local WIDE: Stops = { { 0, 0.55 }, { 0.29, 1.72 }, { 0.61, 1.12 }, { 0.85, 0.63 }, { 1, 0.23 } }
local LIFETIME: Preset = {
	Name = "Star Lifetime",
	Launch = LAUNCH,
	Stars = {
		With(STAR, {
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
	},
	Split = {
		At = { 0.645, 0.695 },
		Inherit = 0.3,
		PopDb = -12,
		Child = With(STAR, {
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
	BoomDb = -5,
	Range = 28,
}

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
	Stars = {},
	BoomDb = -5,
	Range = 28,
}

return { GOLD, SILVER, GOLD_RED, CROSSETTE, LIFETIME, COMET }
