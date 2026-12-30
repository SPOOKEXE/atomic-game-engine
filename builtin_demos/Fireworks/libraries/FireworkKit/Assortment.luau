--!strict
-- More shells, comets, mines, fountains and cakes, made with the pieces of `Presets.luau`: the
-- colours and calibres a show is filled with between the big ones. `Catalogue.luau` gives each
-- its number, name and price.

local Presets = require(script.Parent.Presets)
type Star = Presets.Star
type Preset = Presets.Preset
type Burst = Presets.Burst
type Launch = Presets.Launch

local With, Peony, Hue, Shot = Presets.With, Presets.Peony, Presets.Hue, Presets.Shot
local Flare, Boom, Riding = Presets.Flare, Presets.Boom, Presets.Riding
local STAR, SPARK, SMOKE, LAUNCH = Presets.Star, Presets.Spark, Presets.Smoke, Presets.Launch
local AMBER, AZURE, SCARLET, VIOLET = Presets.Tints.Amber, Presets.Tints.Azure, Presets.Tints.Scarlet, Presets.Tints.Violet
local PEARL, LEAF, ROSE, SEA = Presets.Tints.Pearl, Presets.Tints.Leaf, Presets.Tints.Rose, Presets.Tints.Sea
local LEMON, SNOW = { 1, 0.82, 0.12 }, { 0.86, 0.93, 1 }

-- The same shell out of a smaller or larger mortar: how high it climbs and how wide it opens,
-- both beside a four inch one.
local function Sized(preset: Preset, high: number, wide: number): Preset
	local launch = preset.Launch
	local pops = {}
	for index, pop in preset.Pops do
		pops[index] = With(pop, { Scale = (pop.Scale or 1) * wide })
	end
	return With(preset, {
		-- A shell that goes higher takes longer, as the square root of it.
		Launch = With(launch, { Speed = launch.Speed * math.sqrt(high), Time = launch.Time * math.sqrt(high), Head = launch.Head * math.sqrt(wide) }),
		Pops = pops,
	})
end

-- The plain round ones: a ball of one colour, with a few lamps in it.
local function Ball(name: string, tint: { number }, count: number, high: number, wide: number, heart: { number }?): Preset
	local stars = { Peony(count, { 27, 29 }, { 1.5, 2 }, tint, { Lamps = Riding(math.max(count // 8, 1), tint, 340, 0.9, 0.7) }) }
	if heart ~= nil then
		table.insert(stars, Peony(count // 3, { 11, 12 }, { 1.3, 1.7 }, heart, { Size = 0.42 }))
	end
	return Sized(Shot(name, stars, Flare(tint)), high, wide)
end

-- A ball whose stars draw their colour behind them.
local function Chrysanthemum(name: string, tint: { number }, tail: { number }, high: number, wide: number): Preset
	return Sized(
		Shot(name, {
			Peony(84, { 26, 30 }, { 1.9, 2.5 }, tint, {
				Drag = 0.9,
				Spark = With(SPARK, { Rate = 62, Life = { 0.6, 1.1 }, Size = { 0.1, 0.17 }, Wander = 0.3, Light = 2.6, Tints = Hue(tail) }),
				Smoke = With(SMOKE, { Rate = 1.5 }),
				Lamps = Riding(12, tint, 340, 1.1, 0.8),
			}),
		}, Flare(tint)),
		high,
		wide
	)
end

local function Ring(tint: { number }, lean: number, speed: number, count: number): Star
	return Peony(count, { speed, speed + 0.6 }, { 1.9, 2.2 }, tint, { Ring = true, Lean = lean, Jitter = 0, Drag = 0.9, Size = 0.46, Lamps = Riding(math.max(count // 5, 1), tint, 300, 1, 0.8) })
end

local function Comet(name: string, tint: { number }, tail: { number }, over: any?): Preset
	local plain = Presets.Comet
	return With(
		With(plain, {
			Name = name,
			Launch = With(plain.Launch, {
				Tint = tint,
				Spark = With(plain.Launch.Spark, { Tints = Hue(tail), LightOver = { { 0, 1.4 }, { 0.4, 0.8 }, { 1, 0.05 } } }),
			}),
		}),
		over or {}
	)
end

-- A cone of stars straight out of the mortar.
local function Mine(name: string, stars: { Star }, tint: { number }): Preset
	return {
		Name = name,
		Launch = With(LAUNCH, { Time = 0, Flash = 2, Tilt = 0 }),
		Pops = {},
		Mine = { Name = "Fan", Stars = stars, Lamp = { Tint = tint, Light = 160, Reach = 60, Hold = 0.05, Fade = 0.5 } },
	}
end
local function Fan(tint: { number }, count: number, over: any?): Star
	return Peony(count, { 28, 50 }, { 1.4, 2.2 }, tint, With({ Cone = 16, Drag = 0.5, Gravity = 9, Size = 0.42, Lamps = Riding(math.max(count // 5, 1), tint, 200, 1, 0.8) }, over or {}))
end

-- Sparks out of a tube for as long as it burns: `rounds` puffs of stars that follow so closely
-- that they are one stream.
local function Fountain(name: string, tint: { number }, high: number, seconds: number, over: any?): Preset
	local PUFF = 0.05
	local star = Peony(
		13,
		{ high * 0.7, high },
		{ 0.7, 1.25 },
		tint,
		With({
			Cone = 9,
			Drag = 0.7,
			Gravity = 9,
			Size = 0.1,
			SizeOver = { { 0, 0.26 }, { 1, 0.16 } },
			Light = 0.002,
			Spark = With(SPARK, { Rate = 22, Life = { 0.08, 0.2 }, Size = { 0.05, 0.09 }, Wander = 0.2, Light = 0.03, Tints = Hue(tint) }),
			Glow = 0,
			Jitter = 0,
			Again = { math.floor(seconds / PUFF) - 1, PUFF },
			Lamps = Riding(130, tint, 40, 0.4, 0.3),
		}, over or {})
	)
	return {
		Name = name,
		Launch = With(LAUNCH, { Time = 0, Flash = 0.3, Tilt = 0, Hush = true }),
		Pops = {},
		Mine = { Name = "Stream", Stars = { star } },
	}
end

-- Shot after shot out of a box. Each is a comet that ends in `burst`.
local function Cake(name: string, shots: number, apart: number, cone: number, tint: { number }, burst: Burst): Preset
	return {
		Name = name,
		Launch = With(LAUNCH, { Time = 0, Flash = 1.2, Tilt = 0 }),
		Pops = {},
		Mine = {
			Name = "Shots",
			Stars = {
				Peony(1, { 40, 44 }, { 1.05, 1.2 }, tint, {
					Cone = cone,
					Drag = 0.35,
					Gravity = 9,
					FadeFrom = 0.97,
					Size = 0.45,
					Again = { shots - 1, apart },
					Spark = With(SPARK, { Rate = 120, Life = { 0.3, 0.7 }, Size = { 0.14, 0.24 }, Wander = 0.4, Light = 2.4, Tints = Hue(AMBER) }),
					Smoke = With(SMOKE, { Rate = 6 }),
					Pops = { { Burst = burst } },
				}),
			},
			-- The lift of every shot after the first, which the mortar's own thump is.
			Noises = { { Id = "thump", Db = -9, Range = 24, After = apart } },
		},
	}
end
local function Small(name: string, tint: { number }, inner: { number }?): Burst
	local stars = { Peony(26, { 14, 16 }, { 0.9, 1.3 }, tint, { Size = 0.36, Lamps = Riding(26, tint, 260, 0.5, 0.5) }) }
	if inner ~= nil then
		table.insert(stars, Peony(12, { 6, 7 }, { 0.8, 1.1 }, inner, { Size = 0.3 }))
	end
	return { Name = name, Blink = 2.4, Stars = stars, Noises = { { Id = "split-pop", Db = -3, Range = 60 } } }
end

local Assortment = {}

Assortment.RedPeony = Ball("Red Peony", SCARLET, 72, 0.8, 0.8)
Assortment.BluePeony = Ball("Blue Peony", AZURE, 90, 1, 1)
Assortment.GreenPeony = Ball("Green Peony", LEAF, 72, 0.8, 0.8)
Assortment.VioletPeony = Ball("Violet Peony", VIOLET, 90, 1, 1)
Assortment.LemonPeony = Ball("Lemon Peony", LEMON, 72, 0.8, 0.8)
Assortment.BluePistil = Ball("Blue Peony Red Pistil", AZURE, 110, 1.15, 1.2, SCARLET)
Assortment.RosePistil = Ball("Rose Peony Sea Pistil", ROSE, 110, 1.15, 1.2, SEA)
Assortment.RedSilver = Chrysanthemum("Red Chrysanthemum Silver Tail", SCARLET, SNOW, 1, 1)
Assortment.GreenGold = Chrysanthemum("Green Chrysanthemum Gold Tail", LEAF, AMBER, 1, 1)

-- Few stars, large and far apart.
Assortment.Dahlia = Sized(
	Shot("Ruby Dahlia", {
		Peony(26, { 31, 33 }, { 2.1, 2.6 }, SCARLET, { Size = 0.95, Light = 8, Glow = 1.8, GlowSize = 7, Jitter = 8, Drag = 0.95, Lamps = Riding(4, SCARLET, 460, 1.3, 0.9) }),
	}, Flare(SCARLET)),
	1.1,
	1.15
)
-- Stars of four colours in one round.
Assortment.Rainbow = Sized(
	Shot("Rainbow Peony", {
		Peony(30, { 27, 29 }, { 1.6, 2.1 }, SCARLET, { Jitter = 14, Lamps = Riding(10, SCARLET, 260, 0.9, 0.7) }),
		Peony(31, { 27, 29 }, { 1.6, 2.1 }, LEMON, { Jitter = 14 }),
		Peony(32, { 27, 29 }, { 1.6, 2.1 }, LEAF, { Jitter = 14, Lamps = Riding(10, LEAF, 260, 0.9, 0.7) }),
		Peony(33, { 27, 29 }, { 1.6, 2.1 }, AZURE, { Jitter = 14 }),
	}, Flare(PEARL)),
	1.1,
	1.15
)
Assortment.RedRing = Sized(Shot("Red Ring", { Ring(SCARLET, 32, 30, 48) }, Flare(SCARLET)), 0.8, 0.9)
Assortment.Atom = Sized(Shot("Atom Rings", { Ring(AZURE, 58, 32, 46), Ring(LEMON, -58, 32, 46), Ring(ROSE, 4, 32, 46), Peony(24, { 5, 6 }, { 1.6, 2 }, PEARL, { Size = 0.4 }) }, Flare(PEARL)), 1.1, 1)
-- A flash and a bang, and white embers for a moment.
Assortment.Salute = Sized({
	Name = "Titanium Salute",
	Launch = With(LAUNCH, { Spark = With(LAUNCH.Spark, { Rate = 60 }) }),
	Pops = {
		{
			Burst = {
				Name = "Burst",
				Blink = 17,
				Stars = { Peony(70, { 30, 62 }, { 0.25, 0.6 }, SNOW, { Drag = 3.4, Size = 0.3, Light = 9, Jitter = 40, FadeFrom = 0.4, Glow = 0.5, GlowSize = 5 }) },
				Noises = Boom(3, 60),
				Lamp = With(Flare(SNOW, 3500), { Fade = 0.3 }),
			},
		},
	},
}, 0.8, 0.8)
Assortment.CracklePeony = Sized(
	Shot("Crackling Peony", {
		Peony(64, { 27, 30 }, { 1.5, 2.3 }, LEMON, { Lamps = Riding(8, LEMON, 300, 0.9, 0.7), Pops = { { Burst = Presets.Crackle, Every = 2 } } }),
		Peony(34, { 13, 14 }, { 1.3, 1.7 }, VIOLET),
	}, Flare(LEMON)),
	1,
	1
)
-- The largest: a crown of silver gold that comes most of the way down.
Assortment.Kamuro = Sized(
	Shot("Kamuro Crown", {
		With(STAR, {
			Count = 130,
			Speed = { 35, 40 },
			Life = { 4.4, 5.8 },
			Drag = 1.15,
			Gravity = 3.4,
			Size = 0.3,
			Jitter = 5,
			Light = 1.5,
			Tints = { { 0, 1, 0.94, 0.78 }, { 0.15, 1, 0.8, 0.45 }, { 0.8, 1, 0.55, 0.16 }, { 1, 0.8, 0.25, 0.03 } },
			FadeFrom = 0.82,
			Glow = 0.5,
			GlowSize = 5,
			Spark = With(SPARK, {
				Rate = 38,
				Life = { 1, 2.4 },
				Size = { 0.1, 0.17 },
				Wander = 0.35,
				Gravity = 1.2,
				Light = 2.2,
				Tints = { { 0, 1, 0.9, 0.62 }, { 0.3, 1, 0.66, 0.26 }, { 1, 0.7, 0.2, 0.02 } },
				Flicker = 0.9,
			}),
			Smoke = With(SMOKE, { Rate = 1.6 }),
			Lamps = Riding(14, AMBER, 320, 2.8, 1.8),
			Pops = { { Burst = Presets.Glitter, Every = 3, At = { 0.8, 0.98 } } },
		}),
	}, Flare(AMBER, 4600), 0, 48),
	1.45,
	1.4
)
Assortment.SilverPalm = Sized(
	Shot("Silver Palm", {
		Peony(11, { 34, 38 }, { 1.9, 2.3 }, SNOW, {
			Drag = 0.85,
			Gravity = 7.5,
			Size = 0.65,
			Jitter = 7,
			FadeFrom = 0.8,
			Glow = 1.2,
			Spark = With(SPARK, { Rate = 230, Life = { 0.5, 1.6 }, Size = { 0.13, 0.25 }, Wander = 0.9, Gravity = 1.4, Light = 3.2, Tints = Hue(SNOW) }),
			Smoke = With(SMOKE, { Rate = 14, Size = 0.9, Growth = 2 }),
			Lamps = Riding(3, SNOW, 380, 1.7, 0.4),
		}),
	}, Flare(SNOW), -3, 36),
	1,
	1
)
Assortment.DoubleBreak = {
	Name = "Double Break",
	Launch = With(LAUNCH, { Speed = 55, Time = 1.85, Head = 0.38 }),
	Pops = {
		{ Burst = Presets.Break("First", VIOLET, LEMON, 76), At = { 0.55, 0.55 }, Scale = 0.9 },
		{ Burst = Presets.Break("Burst", SEA, ROSE, 90), Scale = 1.1 },
	},
} :: Preset

Assortment.RedComet = Comet("Red Comet", SCARLET, SCARLET)
Assortment.GreenComet = Comet("Green Comet", LEAF, LEAF)
Assortment.BlueComet = Comet("Blue Comet", AZURE, AZURE)
Assortment.SilverComet = Comet("Silver Comet", SNOW, SNOW)

Assortment.RedMine = Mine("Red Mine", { Fan(SCARLET, 52) }, SCARLET)
Assortment.BlueMine = Mine("Blue Mine", { Fan(AZURE, 52) }, AZURE)
Assortment.SilverMine = Mine("Silver Mine", {
	Fan(SNOW, 44, { Size = 0.3, Light = 3, Spark = With(SPARK, { Rate = 70, Life = { 0.35, 0.8 }, Light = 2.4, Tints = Hue(SNOW) }) }),
}, SNOW)
Assortment.CrackleMine = Mine("Crackle Mine", { Fan(LEMON, 46, { Pops = { { Burst = Presets.Crackle, Every = 2 } } }) }, LEMON)

Assortment.SilverFountain = Fountain("Silver Fountain", SNOW, 17, 9)
Assortment.GoldFountain = Fountain("Gold Fountain", AMBER, 14, 12, { Pops = { { Burst = Presets.Glitter, Every = 26, Scale = 0.3 } } })
Assortment.Candle = Cake("Candle 8 Shot", 8, 0.75, 0, SEA, Small("Puff", SCARLET))
Assortment.Cake = Cake("Cake 25 Shot Fan", 25, 0.32, 19, LEMON, Small("Puff", VIOLET, LEMON))

return Assortment
