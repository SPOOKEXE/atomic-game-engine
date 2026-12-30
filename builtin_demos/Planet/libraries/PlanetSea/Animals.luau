--!strict
-- The large animals of the water, for the kit of `PlanetLife`: sharks, turtles, rays, dolphins, whales, and those of lakes
-- and rivers. Small fish are in `Shoals`. All bodies look along -Z about their own middle, in metres.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, v3 = Color3.new, Vector3.new

local function soft(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

local EYE = c(0.006, 0.006, 0.008)

-- Dark above and pale below, with a wavy edge between at `edge`, minus one to one.
local function Shaded(back: Color3, belly: Color3, edge: number): (Vector3, Vector3, string, number) -> Color3
	return function(place, out, part, _variant)
		if part == "Eye" then
			return EYE
		end
		local wave = 0.12 * math.sin(place.Z * 2.3 + 1) + 0.07 * math.sin(place.Z * 5.1)
		return belly:Lerp(back, soft(edge - 0.22, edge + 0.22, out.Y + wave))
	end
end

-- A shark's body, and that of a fish with stiff fins, from a few numbers. `long` is from nose to tail fork.
local function Shark(body: any, level: number, long: number, thick: number, fin: number, snout: number)
	local w = long * thick
	body.Spine({
		Rows = {
			{ -0.50 * long, 0.02 * long, 0.10 * w, 0.05 * w, 0.07 * w },
			{ -0.47 * long, 0.015 * long, 0.42 * w * snout, 0.20 * w, 0.26 * w },
			{ -0.42 * long, 0.01 * long, 0.66 * w * snout, 0.42 * w, 0.45 * w },
			{ -0.33 * long, 0.005 * long, 0.90 * w, 0.74 * w, 0.72 * w },
			{ -0.20 * long, 0, 1.00 * w, 0.98 * w, 0.92 * w },
			{ -0.05 * long, 0, 0.96 * w, 1.02 * w, 0.94 * w },
			{ 0.12 * long, 0, 0.72 * w, 0.78 * w, 0.74 * w },
			{ 0.28 * long, 0.004 * long, 0.42 * w, 0.44 * w, 0.44 * w },
			{ 0.38 * long, 0.010 * long, 0.22 * w, 0.23 * w, 0.23 * w },
			{ 0.44 * long, 0.016 * long, 0.13 * w, 0.17 * w, 0.17 * w },
		},
		Head = 3,
		Neck = 4,
	})
	body.Blade({ Thick = 0.10 * w, Rows = {
		{ -0.13 * long, 0.86 * w, 0.90 * w, -0.12 * long },
		{ -0.09 * long, 0.86 * w, 0.90 * w + 0.6 * fin * long, -0.045 * long },
		{ -0.04 * long, 0.84 * w, 0.90 * w + fin * long, 0.02 * long },
		{ 0.01 * long, 0.78 * w, 0.84 * w + 0.2 * fin * long, 0.025 * long },
	} })
	-- The tail: a long upper lobe and a short lower one.
	body.Blade({ Thick = 0.05 * w, Rows = {
		{ 0.40 * long, 0.012 * long, 0.10 * w, 0.42 * long },
		{ 0.43 * long, 0.016 * long, 0.075 * long, 0.485 * long },
		{ 0.45 * long, 0.018 * long, 0.150 * long, 0.560 * long },
		{ 0.462 * long, 0.018 * long, 0.050 * long, 0.500 * long },
	} })
	body.Blade({ Thick = 0.05 * w, Rows = {
		{ 0.462 * long, 0.014 * long, 0.000 * long, 0.490 * long },
		{ 0.45 * long, 0.014 * long, -0.080 * long, 0.520 * long },
		{ 0.43 * long, 0.012 * long, -0.045 * long, 0.470 * long },
		{ 0.40 * long, 0.008 * long, -0.10 * w, 0.42 * long },
	} })
	body.Wings({
		Shoulder = v3(0.72 * w, -0.45 * w, -0.17 * long), Elbow = { 0.72 * w + 0.05 * long, -0.13 * long }, Wrist = { 0.72 * w + 0.10 * long, -0.09 * long }, Tip = 0.72 * w + 0.155 * long,
		Rows = { { 0, -0.21 * long, -0.11 * long, 0.10 * w }, { 1, -0.165 * long, -0.075 * long, 0.07 * w }, { 2, -0.115 * long, -0.055 * long, 0.05 * w }, { 3, -0.05 * long, -0.035 * long, 0.015 * w } },
		Part = "Wing",
	})
	if level < 3 then
		body.Wings({
			Shoulder = v3(0.30 * w, -0.48 * w, 0.16 * long), Elbow = { 0.30 * w + 0.018 * long, 0.18 * long }, Wrist = { 0.30 * w + 0.036 * long, 0.20 * long }, Tip = 0.30 * w + 0.055 * long,
			Rows = { { 0, 0.14 * long, 0.20 * long, 0.05 * w }, { 1, 0.16 * long, 0.21 * long, 0.04 * w }, { 2, 0.18 * long, 0.215 * long, 0.03 * w }, { 3, 0.205 * long, 0.218 * long, 0.01 * w } },
			Part = "Wing",
		})
		body.Blade({ Thick = 0.05 * w, Rows = {
			{ 0.235 * long, 0.42 * w, 0.44 * w, 0.24 * long }, { 0.25 * long, 0.40 * w, 0.42 * w + 0.25 * fin * long, 0.275 * long }, { 0.27 * long, 0.36 * w, 0.40 * w, 0.285 * long },
		} })
	end
	body.Eyes({ At = v3(0.72 * w * snout, 0.10 * w + 0.01 * long, -0.415 * long), Radius = 0.11 * w })
end

-- A whale's body. `head` is how much of its girth it still has at the nose, `hump` the height of what is on its back.
local function Whale(body: any, long: number, thick: number, head: number, hump: number, humpAt: number, flipper: number)
	local w = long * thick
	body.Spine({
		Rows = {
			{ -0.50 * long, -0.10 * w, 0.16 * w * (0.4 + head), 0.14 * w * (0.4 + head), 0.16 * w * (0.4 + head) },
			{ -0.47 * long, -0.08 * w, 0.46 * w * (0.4 + 0.8 * head), 0.40 * w * (0.4 + head), 0.42 * w * (0.4 + 0.8 * head) },
			{ -0.40 * long, -0.04 * w, 0.68 * w * (0.7 + 0.4 * head), 0.62 * w * (0.7 + 0.4 * head), 0.70 * w * (0.75 + 0.35 * head) },
			{ -0.28 * long, 0, 0.92 * w, 0.86 * w, 0.98 * w },
			{ -0.12 * long, 0, 1.00 * w, 0.98 * w, 1.04 * w },
			{ 0.05 * long, 0, 0.90 * w, 0.92 * w, 0.88 * w },
			{ 0.20 * long, 0.02 * w, 0.60 * w, 0.68 * w, 0.60 * w },
			{ 0.33 * long, 0.04 * w, 0.30 * w, 0.42 * w, 0.36 * w },
			{ 0.43 * long, 0.05 * w, 0.13 * w, 0.20 * w, 0.18 * w },
			{ 0.47 * long, 0.05 * w, 0.06 * w, 0.08 * w, 0.08 * w },
		},
		Head = 3,
		Neck = 4,
	})
	-- Flukes lie flat, and the notch is between them.
	body.Wings({
		Shoulder = v3(0.05 * w, 0.05 * w, 0.44 * long), Elbow = { 0.055 * long, 0.445 * long }, Wrist = { 0.095 * long, 0.462 * long }, Tip = 0.135 * long,
		Rows = { { 0, 0.415 * long, 0.480 * long, 0.07 * w }, { 1, 0.430 * long, 0.492 * long, 0.045 * w }, { 2, 0.452 * long, 0.500 * long, 0.03 * w }, { 3, 0.490 * long, 0.505 * long, 0.01 * w } },
		Part = "Fluke",
	})
	body.Wings({
		Shoulder = v3(0.78 * w, -0.45 * w, -0.24 * long), Elbow = { 0.78 * w + 0.35 * flipper, -0.215 * long }, Wrist = { 0.78 * w + 0.70 * flipper, -0.18 * long }, Tip = 0.78 * w + flipper,
		Rows = {
			{ 0, -0.265 * long, -0.21 * long, 0.10 * w }, { 1, -0.250 * long, -0.21 * long + 0.10 * flipper, 0.08 * w }, { 2, -0.215 * long, -0.17 * long + 0.08 * flipper, 0.05 * w },
			{ 3, -0.150 * long, -0.140 * long, 0.015 * w },
		},
		Part = "Flipper",
	})
	body.Blade({ Thick = 0.08 * w, Rows = {
		{ (humpAt - 0.05) * long, 0.70 * w, 0.72 * w, (humpAt - 0.05) * long },
		{ humpAt * long, 0.66 * w, 0.78 * w + 0.75 * hump, (humpAt + 0.02) * long },
		{ (humpAt + 0.03) * long, 0.60 * w, 0.72 * w + hump, (humpAt + 0.065) * long },
		{ (humpAt + 0.06) * long, 0.52 * w, 0.58 * w, (humpAt + 0.07) * long },
	} })
	body.Eyes({ At = v3(0.72 * w, -0.16 * w, -0.35 * long), Radius = 0.045 * w })
end

-- --- the kinds ------------------------------------------------------------------

type Swimmer = {
	Name: string, Rig: Kinds.Rig, PerKm2: number, Count: Kinds.Range, Spread: number, Roam: number, Length: number, Size: Kinds.Range, Speed: { number }, Beat: number, Lift: number,
	Shy: number, Reach: number, Water: any, Coat: Kinds.Coat, Variants: { Kinds.Variant }?, Build: (body: any, level: number, variant: number) -> (),
}

-- The rest of what the kit asks for. `Beat` is how many of its lengths one beat of the tail takes it.
local function swims(one: Swimmer): Kinds.Species
	local stride = one.Length / 1.4 * one.Beat
	return {
		Name = one.Name, Rig = one.Rig, Way = "Swim", PerKm2 = one.PerKm2, Count = one.Count, Spread = one.Spread, Roam = one.Roam, Length = one.Length, Size = one.Size,
		Speed = one.Speed, Stride = { stride, stride * 1.1, stride * 1.3 }, Lift = one.Lift, Shy = one.Shy, Reach = one.Reach, Water = one.Water, Coat = one.Coat,
		Variants = one.Variants, Build = one.Build,
	}
end

local list: { Kinds.Species } = {
	swims({
		Name = "Reef Shark", Rig = "Fish", PerKm2 = 14, Count = { 1, 3 }, Spread = 9, Roam = 60, Length = 1.8, Size = { 0.75, 1.1 }, Speed = { 0.9, 2.2, 7 }, Beat = 1, Lift = 0.17, Shy = 4, Reach = 130,
		Water = { Depth = { 2, 9 }, Under = 2, Salt = true, Warm = { 17, 60 } },
		Coat = { Roughness = 0.4, Paint = function(place, out, part, _)
			if part == "Eye" then
				return c(0.35, 0.33, 0.2)
			end
			local skin = c(0.58, 0.57, 0.52):Lerp(c(0.115, 0.11, 0.095), soft(-0.25, 0.2, out.Y + 0.12 * math.sin(place.Z * 5)))
			-- The black tips it has its name from.
			local tip = math.max(soft(0.26, 0.31, place.Y) * soft(0.4, 0.3, place.Z), soft(0.33, 0.40, math.abs(place.X)), soft(-0.12, -0.16, place.Y) * soft(0.85, 0.92, place.Z), soft(0.27, 0.32, place.Y) * soft(0.95, 1.0, place.Z))
			return skin:Lerp(c(0.012, 0.012, 0.014), tip)
		end },
		Build = function(body, level)
			Shark(body, level, 1.8, 0.088, 0.115, 1)
		end,
	}),
	swims({
		Name = "Great Shark", Rig = "Fish", PerKm2 = 2.5, Count = { 1, 1 }, Spread = 4, Roam = 200, Length = 4.4, Size = { 0.8, 1.15 }, Speed = { 1.2, 3, 10 }, Beat = 1.1, Lift = 0.34, Shy = 0, Reach = 220,
		Water = { Depth = { 4, 16 }, Under = 5, Salt = true, Warm = { 4, 21 } },
		Coat = { Roughness = 0.45, Paint = Shaded(c(0.075, 0.085, 0.092), c(0.62, 0.62, 0.58), -0.1) },
		Build = function(body, level)
			Shark(body, level, 4.4, 0.118, 0.105, 0.86)
		end,
	}),
	swims({
		Name = "Tuna", Rig = "Fish", PerKm2 = 5, Count = { 6, 14 }, Spread = 9, Roam = 220, Length = 1.7, Size = { 0.7, 1.1 }, Speed = { 3.2, 6, 14 }, Beat = 0.9, Lift = 0.10, Shy = 6, Reach = 140,
		Water = { Depth = { 4, 14 }, Under = 14, Salt = true, Warm = { 12, 60 } },
		Coat = { Roughness = 0.22, Paint = function(place, out, part, _)
			if part == "Eye" then
				return EYE
			end
			local skin = c(0.72, 0.74, 0.76):Lerp(c(0.010, 0.026, 0.065), soft(0.05, 0.45, out.Y))
			return skin:Lerp(c(0.85, 0.62, 0.05), soft(0.22, 0.28, math.abs(place.Y)) * soft(0.02, 0.1, place.Z) * soft(0.62, 0.55, place.Z))
		end },
		Build = function(body, level)
			Shark(body, level, 1.7, 0.125, 0.09, 0.9)
		end,
	}),
	swims({
		Name = "Green Turtle", Rig = "Whale", PerKm2 = 16, Count = { 1, 2 }, Spread = 8, Roam = 40, Length = 1.2, Size = { 0.75, 1.1 }, Speed = { 0.45, 1, 3 }, Beat = 2.6, Lift = 0.03, Shy = 2.5, Reach = 90,
		Water = { Depth = { 1.6, 5 }, Under = 1, Breath = 140, Salt = true, Warm = { 18, 60 } },
		Coat = { Roughness = 0.45, Pattern = "Patches", PatternSize = 0.17, PatternColour = c(0.105, 0.075, 0.025), Marks = function(place, out, part, _)
			return if part == "Shell" then soft(0, 0.4, out.Y) else if part == "Body" or part == "Flipper" then 0.6 else 0
		end, Paint = function(place, out, part, _)
			if part == "Eye" then
				return EYE
			elseif part == "Shell" then
				local ray = 0.5 + 0.5 * math.sin(math.atan2(place.X, place.Z) * 16 + place.Z * 6)
				return c(0.52, 0.45, 0.24):Lerp(c(0.20, 0.15, 0.06):Lerp(c(0.30, 0.22, 0.09), ray), soft(-0.1, 0.25, out.Y))
			end
			return c(0.62, 0.56, 0.36):Lerp(c(0.10, 0.10, 0.055), soft(-0.3, 0.2, out.Y))
		end },
		Build = function(body, level)
			body.Spine({ Rows = {
				{ -0.66, 0.02, 0.028, 0.025, 0.025 }, { -0.62, 0.025, 0.062, 0.055, 0.05 }, { -0.55, 0.03, 0.078, 0.07, 0.06 }, { -0.47, 0.02, 0.066, 0.06, 0.055 }, { -0.38, 0, 0.10, 0.06, 0.06 },
				{ -0.1, -0.02, 0.2, 0.08, 0.08 }, { 0.3, -0.02, 0.12, 0.06, 0.06 }, { 0.45, -0.02, 0.03, 0.02, 0.02 },
			}, Head = 3, Neck = 5 })
			body.Ball({ At = v3(0, 0.02, 0), Radius = v3(0.42, 0.165, 0.50), Part = "Shell" })
			body.Ball({ At = v3(0, -0.015, 0), Radius = v3(0.36, 0.10, 0.45), Part = "Shell" })
			body.Wings({
				Shoulder = v3(0.24, -0.02, -0.33), Elbow = { 0.44, -0.37 }, Wrist = { 0.64, -0.24 }, Tip = 0.80, Part = "Flipper",
				Rows = { { 0, -0.41, -0.25, 0.028 }, { 1, -0.44, -0.27, 0.022 }, { 2, -0.31, -0.13, 0.015 }, { 3, -0.03, 0.0, 0.005 } },
			})
			if level < 3 then
				body.Wings({
					Shoulder = v3(0.18, -0.03, 0.33), Elbow = { 0.26, 0.40 }, Wrist = { 0.33, 0.47 }, Tip = 0.38, Part = "Flipper",
					Rows = { { 0, 0.29, 0.39, 0.02 }, { 1, 0.35, 0.49, 0.015 }, { 2, 0.42, 0.56, 0.01 }, { 3, 0.54, 0.57, 0.004 } },
				})
			end
			body.Eyes({ At = v3(0.066, 0.05, -0.585), Radius = 0.015 })
		end,
	}),
	swims({
		Name = "Manta", Rig = "Whale", PerKm2 = 6, Count = { 1, 5 }, Spread = 16, Roam = 120, Length = 2, Size = { 0.8, 1.4 }, Speed = { 1.1, 2.4, 6 }, Beat = 3, Lift = 0.05, Shy = 3, Reach = 160,
		Water = { Depth = { 3, 11 }, Under = 3, Salt = true, Warm = { 18, 60 } },
		Coat = { Roughness = 0.5, Paint = function(place, out, part, _)
			if part == "Eye" then
				return EYE
			end
			local back = c(0.022, 0.024, 0.030):Lerp(c(0.40, 0.42, 0.44), soft(0.24, 0.34, math.abs(place.X)) * soft(0.75, 0.55, math.abs(place.X)) * soft(-0.72, -0.60, place.Z) * soft(-0.28, -0.42, place.Z) * 0.8)
			local belly = c(0.74, 0.74, 0.72):Lerp(c(0.03, 0.03, 0.035), math.max(soft(1.35, 1.75, math.abs(place.X)), soft(0.02, 0, (place - v3(math.sign(place.X) * 0.25, place.Y, 0.1)).Magnitude - 0.08)))
			return belly:Lerp(back, soft(-0.15, 0.15, out.Y))
		end },
		Build = function(body, level)
			body.Spine({ Rows = {
				{ -0.78, 0, 0.34, 0.03, 0.05 }, { -0.70, 0.01, 0.42, 0.08, 0.10 }, { -0.45, 0.02, 0.44, 0.15, 0.14 }, { -0.05, 0.02, 0.36, 0.18, 0.13 }, { 0.35, 0.01, 0.2, 0.10, 0.07 }, { 0.62, 0, 0.06, 0.04, 0.03 },
				{ 0.8, 0, 0.018, 0.015, 0.015 }, { 1.2, 0, 0.011, 0.01, 0.01 }, { 1.7, 0, 0.004, 0.004, 0.004 },
			}, Head = 2, Neck = 3 })
			body.Wings({
				Shoulder = v3(0.30, 0.01, -0.2), Elbow = { 0.85, -0.18 }, Wrist = { 1.40, 0.02 }, Tip = 2.05, Part = "Flap",
				Rows = { { 0, -0.70, 0.50, 0.11 }, { 1, -0.52, 0.34, 0.075 }, { 2, -0.22, 0.26, 0.04 }, { 2.6, 0.06, 0.34, 0.022 }, { 3, 0.38, 0.46, 0.006 } },
			})
			-- The two fins that roll up beside the mouth.
			body.Horn({ Pair = true, Skin = 0, Part = "Body", Rows = { { 0.36, 0, -0.68, 0.05, 0.09 }, { 0.37, -0.02, -0.86, 0.035, 0.08 }, { 0.33, -0.05, -1.02, 0.012, 0.04 } } })
			if level < 3 then
				body.Blade({ Thick = 0.015, Rows = { { 0.5, 0.05, 0.06, 0.5 }, { 0.58, 0.04, 0.15, 0.66 }, { 0.66, 0.03, 0.04, 0.68 } } })
			end
			body.Eyes({ At = v3(0.43, 0.0, -0.66), Radius = 0.03 })
		end,
	}),
	swims({
		Name = "Dolphin", Rig = "Whale", PerKm2 = 5, Count = { 5, 12 }, Spread = 12, Roam = 260, Length = 2.4, Size = { 0.85, 1.08 }, Speed = { 2.8, 5.5, 10 }, Beat = 1.1, Lift = 0.17, Shy = 0, Reach = 400,
		Water = { Depth = { 1.6, 5 }, Under = 2.5, Breath = 34, Salt = true, Warm = { 9, 60 } },
		Coat = { Roughness = 0.2, Paint = function(place, out, part, _)
			if part == "Eye" then
				return EYE
			end
			local back, side, belly = c(0.035, 0.042, 0.055), c(0.19, 0.22, 0.25), c(0.72, 0.70, 0.68)
			if part ~= "Body" then
				return back
			end
			-- A dark cape that dips below the fin.
			local cape = soft(0.05, 0.5, out.Y + 0.35 * soft(0.5, 0, math.abs(place.Z)) - 0.15)
			return belly:Lerp(side, soft(-0.65, -0.3, out.Y)):Lerp(back, cape)
		end },
		Build = function(body, _level)
			Whale(body, 2.4, 0.092, 0.55, 0.22, 0.0, 0.34)
			-- The beak.
			body.Horn({ Skin = 0, Part = "Body", Rows = { { 0, -0.02, -1.10, 0.085, 0.075 }, { 0, -0.035, -1.22, 0.05, 0.04 }, { 0, -0.045, -1.32, 0.036, 0.026 }, { 0, -0.05, -1.37, 0.015, 0.012 } } })
		end,
	}),
	swims({
		Name = "Orca", Rig = "Whale", PerKm2 = 1.6, Count = { 3, 7 }, Spread = 26, Roam = 380, Length = 6.4, Size = { 0.7, 1.1 }, Speed = { 2.2, 4.5, 12 }, Beat = 1.1, Lift = 0.42, Shy = 0, Reach = 400,
		Water = { Depth = { 3, 10 }, Under = 8, Breath = 55, Salt = true, Warm = { -5, 13 } },
		Variants = { { Share = 0.3 }, { Share = 0.7, Size = 0.8 } },
		Coat = { Roughness = 0.2, Paint = function(place, out, part, _)
			if part == "Eye" then
				return EYE
			end
			local black, white = c(0.008, 0.009, 0.011), c(0.75, 0.74, 0.70)
			if part == "Flipper" then
				return black
			elseif part == "Fluke" then
				return if out.Y < -0.2 then white:Lerp(black, soft(0.5, 0.8, math.abs(place.X))) else black
			end
			local patch = (v3(0, place.Y - 0.22, place.Z + 2.25) / v3(1, 0.17, 0.42)).Magnitude
			local colour = black:Lerp(white, soft(-0.45, -0.62, out.Y + 0.35 * soft(0.6, 1.4, place.Z) * soft(2.4, 1.6, place.Z) * -1))
			colour = colour:Lerp(white, soft(1.08, 0.92, patch))
			-- The grey saddle behind the fin.
			return colour:Lerp(c(0.24, 0.24, 0.25), soft(0.25, 0.05, math.abs(place.Z - 0.75) - 0.15) * soft(0.3, 0.6, out.Y) * soft(0.95, 0.8, place.Y))
		end },
		Build = function(body, _level, variant)
			Whale(body, 6.4, 0.115, 0.75, if variant == 1 then 1.35 else 0.75, -0.03, 0.95)
		end,
	}),
	swims({
		Name = "Humpback Whale", Rig = "Whale", PerKm2 = 1.3, Count = { 1, 3 }, Spread = 34, Roam = 380, Length = 14, Size = { 0.75, 1.05 }, Speed = { 1.5, 3, 7 }, Beat = 1.5, Lift = 0.75, Shy = 0, Reach = 700,
		Water = { Depth = { 7, 20 }, Under = 11, Breath = 75, Salt = true, Warm = { -5, 60 } },
		Variants = { { Share = 0.7 }, { Share = 0.3, Size = 0.5 } },
		Coat = { Roughness = 0.35, Pattern = "Stripes", PatternSize = 0.16, PatternColour = c(0.10, 0.11, 0.12), Marks = function(place, out, part, _)
			return if part == "Body" then soft(-0.2, -0.5, out.Y) * soft(0.5, -0.8, place.Z) * 0.8 else 0
		end, Paint = function(place, out, part, _)
			if part == "Eye" then
				return EYE
			end
			local dark, pale = c(0.030, 0.036, 0.044), c(0.60, 0.61, 0.60)
			if part == "Flipper" then
				return dark:Lerp(pale, soft(0.25, -0.1, out.Y) * 0.95 + 0.12 * math.sin(place.X * 9) ^ 2)
			elseif part == "Fluke" then
				return dark:Lerp(pale, soft(-0.1, -0.4, out.Y) * soft(0.2, 0.6, 0.5 + 0.5 * math.sin(place.X * 5 + place.Z * 3)))
			end
			-- Barnacles on the chin, and a pale belly with its folds.
			local spots = soft(0.75, 0.95, math.sin(place.X * 11 + place.Z * 3) * math.sin(place.Z * 9 + place.Y * 5)) * soft(-4.5, -6, place.Z)
			return dark:Lerp(pale, math.max(soft(-0.55, -0.85, out.Y) * 0.8, spots * 0.7))
		end },
		Build = function(body, level)
			Whale(body, 14, 0.108, 0.35, 0.55, 0.12, 4.2)
			if level == 1 then
				-- Knobs on its head, one row down the middle and one on each side.
				for index = 0, 4, 2 do
					body.Ball({ At = v3(0, 0.62 + 0.11 * index, -6.55 + 0.36 * index), Radius = v3(0.13, 0.09, 0.14) })
					body.Ball({ At = v3(0.48 + 0.10 * index, 0.10 + 0.05 * index, -6.35 + 0.36 * index), Radius = v3(0.10, 0.10, 0.13), Pair = true })
				end
			end
		end,
	}),
	-- --- lakes and rivers ---
	swims({
		Name = "Pike", Rig = "Fish", PerKm2 = 40, Count = { 1, 1 }, Spread = 2, Roam = 25, Length = 0.95, Size = { 0.6, 1.2 }, Speed = { 0.25, 0.9, 6 }, Beat = 0.8, Lift = 0.07, Shy = 2, Reach = 60,
		Water = { Depth = { 0.5, 1 }, Under = 0.5, Fresh = true, Warm = { 1, 19 } },
		Coat = { Roughness = 0.35, Pattern = "Spots", PatternSize = 0.05, PatternColour = c(0.48, 0.46, 0.20), Marks = function(_, out, _, _)
			return soft(-0.5, 0, out.Y) * 0.8
		end, Paint = Shaded(c(0.09, 0.11, 0.035), c(0.60, 0.57, 0.38), -0.35) },
		Build = function(body, level)
			Shark(body, level, 0.95, 0.072, 0.03, 0.75)
			body.Blade({ Thick = 0.004, Rows = { { 0.24, 0.035, 0.04, 0.25 }, { 0.28, 0.03, 0.11, 0.32 }, { 0.33, 0.02, 0.08, 0.38 }, { 0.36, 0.018, 0.02, 0.385 } } })
		end,
	}),
	swims({
		Name = "River Giant", Rig = "Fish", PerKm2 = 26, Count = { 1, 3 }, Spread = 5, Roam = 40, Length = 2.1, Size = { 0.7, 1.15 }, Speed = { 0.35, 1.1, 5 }, Beat = 1, Lift = 0.16, Shy = 2, Reach = 80,
		Water = { Depth = { 0.8, 1.6 }, Under = 0.8, Breath = 90, Fresh = true, Warm = { 18, 60 } },
		Coat = { Roughness = 0.35, Pattern = "Scales", PatternSize = 0.055, PatternColour = c(0.16, 0.03, 0.014), Marks = function(place, _, part, _)
			return if part == "Body" then soft(-0.7, -0.5, place.Z) * 0.9 else 0
		end, Paint = function(place, out, part, _)
			if part == "Eye" then
				return EYE
			end
			local skin = c(0.42, 0.40, 0.30):Lerp(c(0.10, 0.11, 0.075), soft(-0.3, 0.4, out.Y))
			return skin:Lerp(c(0.26, 0.03, 0.015), soft(0.1, 0.9, place.Z) * 0.75)
		end },
		Build = function(body, level)
			Shark(body, level, 2.1, 0.085, 0.02, 0.8)
			body.Blade({ Thick = 0.012, Rows = { { 0.42, 0.10, 0.11, 0.44 }, { 0.55, 0.08, 0.20, 0.62 }, { 0.72, 0.05, 0.17, 0.82 }, { 0.80, 0.04, 0.05, 0.86 } } })
			body.Blade({ Thick = 0.012, Rows = { { 0.80, 0.0, -0.01, 0.86 }, { 0.72, -0.01, -0.13, 0.82 }, { 0.55, -0.04, -0.15, 0.62 }, { 0.42, -0.07, -0.08, 0.44 } } })
		end,
	}),
}

return list
