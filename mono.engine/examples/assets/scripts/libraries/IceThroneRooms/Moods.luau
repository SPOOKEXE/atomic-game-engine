--!strict
-- How loud each asset may be. The rooms are dark teal ice, and few things in them are bright: the throne's niche,
-- the doors' runes, the chandeliers and the hearts of the short pillars. Whatever repeats along the walls and the vault
-- is quieter than those, so the eye goes to the throne.

export type Mood = {
	Looks: { [string]: string }?, -- wears another look: { Ice = "IceDark" }
	Tint: Color3?, -- times the look's own colour, for crystal and stone
	Frost: Color3?, -- the tint of its frost, where half of the other is too little
	Glow: number?, -- times the light its runes and gems give
	Panes: number?, -- times the light its glass gives
	GlowTint: Color3?, -- the colour of the glass
}

local rgb = Color3.fromRGB

-- Things far back are a little darker than what stands near, and the vault is the darkest.
local FAR = rgb(148, 180, 196)
local NEAR = rgb(172, 204, 220)
local HIGH = rgb(84, 105, 122)

-- Statues are the palest stone, and as cold as the light on them.
local MARBLE = rgb(226, 238, 255)

local VAULT: Mood = { Looks = { Ice = "IceDark" }, Tint = HIGH, Glow = 0.12 }
local WALL: Mood = { Tint = FAR, Glow = 0.3 }
-- The long walls of the hall are the quiet ground its columns stand out from, so their leaves and stars of frost are dim.
local LONG: Mood = { Tint = FAR, Glow = 0.3, Looks = { Ice = "IceCalm", IceDark = "IceDarkCalm" }, Frost = rgb(96, 128, 160) }
-- The small crystals of the crown stay darker than the great clusters among them.
local CROWN: Mood = { Tint = rgb(150, 200, 235), Glow = 0.6 }
local HANGING: Mood = { Tint = rgb(98, 148, 192), Glow = 0.35 }
local FLAKE: Mood = { Glow = 0.12 }
local GROWN: Mood = { Glow = 0.45 }
-- Its petals are pale ice, so that only the lines between them are dark.
local MEDALLION: Mood = { Looks = { IceDark = "Ice" }, Glow = 1.6 }
-- Teal panes are the second colour of the throne room. The moon stands right in a window: its frost is dark, and its bars
-- are ice, as silver would mirror the moon in white dots.
local WINDOW: Mood = { Looks = { Silver = "IceDark" }, Tint = FAR, Glow = 0.4, Panes = 8, GlowTint = rgb(70, 216, 236), Frost = rgb(78, 100, 112) }

local Moods: { [string]: Mood } = {
	["vault-throne"] = VAULT,
	["vault-hall"] = VAULT,
	["gable-throne"] = VAULT,
	["gable-hall"] = VAULT,
	["gable-hall-south"] = { Looks = { Ice = "IceDark" }, Tint = HIGH, Glow = 0.12, Panes = 4, GlowTint = rgb(70, 216, 236) },

	["wall-window"] = WINDOW,
	["wall-bay"] = WALL,
	["wall-bay-b"] = WALL,
	["wall-hall"] = LONG,
	["wall-hall-b"] = LONG,
	["wall-door-side"] = WALL,
	["cornice"] = WALL,
	["pillar"] = { Tint = NEAR, Glow = 0.3 },
	["pillar-hall"] = { Tint = NEAR, Glow = 0.4 },
	["pillar-hall-b"] = { Tint = NEAR, Glow = 0.4 },
	["pillar-hall-c"] = { Tint = NEAR, Glow = 0.4 },
	["sconce"] = { Looks = { Rune = "Flame" }, Glow = 1.2 },
	["newel"] = { Looks = { Rune = "Flame" }, Glow = 1.2 },
	["banner"] = { Glow = 0.4 },
	["statue-knight-a"] = { Tint = MARBLE },
	["statue-knight-b"] = { Tint = MARBLE },
	["statue-guardian-a"] = { Tint = MARBLE },
	["statue-guardian-b"] = { Tint = MARBLE },
	["statue-maiden-a"] = { Tint = MARBLE },
	["statue-maiden-b"] = { Tint = MARBLE },
	["statue-head"] = { Tint = NEAR, Glow = 0.4 },

	["backwall-middle"] = { Tint = NEAR, Glow = 0.8, Panes = 0.8, GlowTint = rgb(110, 200, 255) },
	["backwall-wing"] = WALL,
	["backwall-wing-west"] = WALL,
	-- Its plate and blades are cut ice. As silver they mirror the lamp on her face in grey smears.
	["throne"] = { Looks = { Silver = "IceDark" } },
	["gallery"] = { Tint = NEAR, Glow = 0.3 },
	["gallery-west"] = { Tint = NEAR, Glow = 0.3 },
	["brazier"] = { Glow = 2.2 },
	["chandelier"] = { Glow = 0.7 },

	["floor-medallion"] = MEDALLION,
	["floor-round"] = { Glow = 1.3 },

	["roof-field-a"] = CROWN,
	["roof-field-b"] = CROWN,
	["ceiling-a"] = HANGING,
	["ceiling-b"] = HANGING,
	["ceiling-c"] = HANGING,
	["ceiling-d"] = HANGING,
	["flake-a"] = FLAKE,
	["flake-b"] = FLAKE,
	["flake-c"] = FLAKE,
	["flake-d"] = FLAKE,
	["flake-e"] = FLAKE,
	["flake-f"] = FLAKE,
	["cluster-a"] = GROWN,
	["cluster-b"] = GROWN,
	["cluster-c"] = GROWN,
	["cluster-d"] = GROWN,
	["frost-spikes"] = GROWN,
	["boulder-a"] = GROWN,
	["boulder-b"] = GROWN,
	["boulder-c"] = GROWN,
	["vine-a"] = GROWN,
	["vine-b"] = GROWN,
	["vine-c"] = GROWN,
}

-- What is large enough to throw a shadow anybody sees. Every lamp with shadows draws all of these six times more, so what
-- hangs, grows and glitters throws none, and of these only the bodies do.
local CASTS: { [string]: boolean } = {}
for _, asset in {
	"pillar", "pillar-hall", "pillar-hall-b", "pillar-hall-c", "pillar-short", "wall-window", "doorway", "door-left", "door-right", "throne", "dais",
	"dais-rail", "stair-side", "stair-hall", "backwall-middle", "balustrade", "balustrade-stair-hall", "newel",
	"statue-knight-a", "statue-knight-b", "statue-guardian-a", "statue-guardian-b", "statue-maiden-a", "statue-maiden-b",
} do
	CASTS[asset] = true
end
-- The moon has one shadow map for the whole palace, with texels of 17 centimetres, and what is not much wider falls on a
-- cloak as square steps. So the panes cast none of their lead, and the pillars at the windows only their smooth dark core.
local BODIES = { Ice = true, IceDark = true, Marble = true }

-- Frost is white however dark the room is, so a tint reaches it as well, half as much, and it is blue in the shade.
local SHADE = rgb(170, 214, 255)
local function halved(tint: Color3): Color3
	return tint:Lerp(SHADE, 0.5)
end

local function times(a: Color3, b: Color3): Color3
	return Color3.new(a.R * b.R, a.G * b.G, a.B * b.B)
end

-- Sets the mood of an asset's parts, which are given by the look they were made with.
local function set(asset: string, parts: { [string]: BasePart })
	local mood: Mood = Moods[asset] or {}
	for look, part in parts do
		if look == "Frost" then
			part.Color = times(part.Color, mood.Frost or if mood.Tint then halved(mood.Tint) else SHADE)
		elseif mood.Tint and look ~= "Glass" and look ~= "Rune" then
			part.Color = times(part.Color, mood.Tint)
		end
		part.EmissiveStrength *= (if look == "Glass" then mood.Panes else mood.Glow) or 1
		part.CastShadow = CASTS[asset] == true and BODIES[look] == true and not (asset == "pillar" and look == "Ice")
		if look == "Glass" then
			part.EmissiveTint = mood.GlowTint or part.EmissiveTint
		end
	end
end

-- The other look an asset wears for the sake of its mood.
local function looks(asset: string): { [string]: string }?
	local mood = Moods[asset]
	return mood and mood.Looks
end

return { Set = set, Looks = looks }
