--!strict
-- The lights of the islands, from dusk till dawn: windows of houses somebody is in, lanterns by their doors and on the
-- pier, camp fires, and the lighthouse with its turning beam. Runs on the player's machine and changes nothing the
-- server knows of.
--
--   IsleLamps.Start(workspace.Houses)
--
-- A building with the attribute `Lit` burns, and its marks named "Lamp" say where and what. Each lights up at a time of
-- its own. By day nothing runs here but one look at the clock when it changes.
--
-- A client may not change what the server made, so glowing panes and wicks are parts of its own, laid over the dark ones.
-- What is seen from afar is a surface: panes that glow and a ball of light round each flame. The beam is a pass over the
-- finished picture, so clouds stay behind it. Real lights are few and stand at the lamps nearest to the eye.

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local Kit = (script.Parent :: any).IsleKit
local Materials = require(Kit.Materials)
local Place = require(Kit.Place)
local WildSound = require((script.Parent :: any).WildSound)

-- Real lights at once, how many of them throw shadows, and metres from the eye to the last of them.
local LIGHTS, SHADOWS, NEAR = 6, 2, 95
-- And to those of a lighthouse, which light the rock it stands on for whoever comes by sea.
local SEEN = 340
-- Seconds between two looks at which houses burn, and metres to the last fire with flames.
local LOOK, FLAMES = 0.35, 220
-- Metres across of the glow of a window, and from how far it has grown to that. Whoever stands near sees the pane alone.
local PANE, PANE_FAR = 1.3, 70
-- Seconds of one turn of the lighthouse, metres its two beams are seen, and from how far.
local TURN, BEAM, SIGHT = 16, 260, 3500

-- Light on the damp of the air: along each beam as much as the eye's ray goes through it, and a glare round the lamp when a
-- beam comes by. `lamp` is where it stands, `way` where one beam points and how strong the light is.
local SWEEP = [[
#pragma parameter vec4 lamp = 0, 0, 0, 200
#pragma parameter vec4 way = 0, 0, 1, 1
#pragma parameter vec4 tint = 1, 0.84, 0.58, 0

float Along(vec3 from, vec3 ray, vec3 axis, float depth) {
	float b = dot(ray, axis), d = dot(ray, from), e = dot(axis, from);
	float apart = max(1.0 - b * b, 1e-4);
	// The nearest points of the ray and of the beam's middle line.
	float s = clamp((e - b * d) / apart, 0.0, lamp.w);
	float t = max(b * s - d, 0.0);
	float wide = 0.45 + s * 0.030;
	vec3 off = from + ray * t - axis * s;
	float through = wide * 1.77 / sqrt(apart + wide * wide / (lamp.w * lamp.w) * 9.0);
	float left = 1.0 - s / lamp.w;
	// Damp air sends light on more than back.
	float phase = 0.55 + 1.6 * pow(max(-b, 0.0), 6.0);
	return exp(-dot(off, off) / (wide * wide)) * through / (wide * (wide + 1.6)) * left * left * phase * smoothstep(-2.0, 2.0, depth - t);
}

vec4 Pass(PassInput i) {
	vec3 seen = Colour(i.UV).rgb;
	vec3 ray = CameraRay(i.UV), from = CameraPosition() - lamp.xyz;
	float depth = IsSky(i.UV) ? 1e6 : i.Depth;
	float light = 0.40 * (Along(from, ray, way.xyz, depth) + Along(from, ray, -way.xyz * vec3(1.0, -1.0, 1.0), depth));
	float far = length(from);
	vec3 back = from / max(far, 0.01);
	// How straight the light looks at the eye, and how far off the lamp the pixel lies.
	float straight = abs(dot(normalize(back.xz), normalize(way.xz)));
	float off = length(ray + back);
	float shown = smoothstep(-3.0, 0.0, depth - far);
	float glare = 0.5 * exp(-off * 260.0) + pow(straight, 240.0) * (1.3 * exp(-off * 34.0) + 0.15 * exp(-off * 7.0));
	glare += pow(straight, 14.0) * 0.25 * exp(-off * 70.0);
	light += glare * shown * clamp(500.0 / far, 0.35, 1.0);
	return vec4(seen + tint.rgb * light * way.w, 1.0);
}
]]

type Shine = { Range: number, Brightness: number, Color: Color3, Halo: number, Flicker: number }
local FLAME = Materials.Flame :: Color3
local WINDOW = Color3.new(FLAME.R * 0.55, FLAME.G * 0.5, FLAME.B * 0.45)
-- `Halo` is metres across, and 0 for a lamp that nobody sees itself.
local SHINES: { [string]: Shine } = {
	room = { Range = 10, Brightness = 7, Color = FLAME, Halo = 0, Flicker = 0.04 },
	door = { Range = 15, Brightness = 15, Color = FLAME, Halo = 0.9, Flicker = 0.10 },
	post = { Range = 18, Brightness = 20, Color = FLAME, Halo = 1.0, Flicker = 0.10 },
	table = { Range = 9, Brightness = 6, Color = FLAME, Halo = 0.5, Flicker = 0.10 },
	fire = { Range = 24, Brightness = 34, Color = Color3.new(1, 0.44, 0.15), Halo = 1.5, Flicker = 0.30 },
	-- Lights the rock the tower stands on, and that is seen from the sea.
	tower = { Range = 90, Brightness = 700, Color = Color3.new(1, 0.80, 0.50), Halo = 0, Flicker = 0 },
}

-- `Reach` is metres from the eye to a lamp that still gives real light.
type Lamp = { Kind: string, Mark: Attachment, Own: number, Reach: number, Halo: MeshPart?, Flames: Part?, Hush: (() -> ())? }
type Window = { Ball: MeshPart, Large: number, Bright: number }
type House = { Model: Model, Own: number, Lamps: { Lamp }, Shown: Folder?, Windows: { Window } }
type Spot = { Part: Part, Light: PointLight, Lamp: Lamp?, Wanted: boolean, Level: number }

local IsleLamps = {}

-- From 0 to 1, always the same for the same numbers.
local function chance(seed: number, which: number): number
	return Random.new(seed * 31 + which * 7919):NextNumber()
end

-- Whether a house burns at an hour. People light up between five and half past six and the last sleeps by dawn.
function IsleLamps.Burns(hour: number, own: number): boolean
	return hour >= 17.1 + 1.3 * own or hour < 5 + 1.1 * own
end

-- How much further than others a lamp shines: those at the foot of a lighthouse are the strongest of the island.
local function strong(lamp: Lamp): number
	return if lamp.Reach == SEEN then 1.7 else 1
end

-- Whether any house may burn.
local function night(hour: number): boolean
	return hour >= 17.1 or hour < 6.1
end

local function hidden(name: string): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = Vector3.one * 0.1
	part.Transparency = 1
	part.Anchored, part.CanCollide, part.CanQuery, part.CanTouch, part.CastShadow = true, false, false, false, false
	return part
end

-- One piece of the kit by itself, outside of any building.
local function piece(asset: string): MeshPart
	local set = Place.New(asset, CFrame.identity, 1)
	local _, part = next(Place.Piece(set, asset, CFrame.identity))
	local made = part :: any
	made.Parent = nil
	set.Model:Destroy()
	return made
end

-- Flames over a fire place, with what glows under them.
local function kindle(at: Vector3): Part
	local spot = hidden("Fire")
	spot.Position = at
	local fire = Instance.new("ParticleEmitter")
	fire.Texture = "" -- a soft round spot
	fire.Rate = 34
	fire.Lifetime = NumberRange.new(0.3, 0.85)
	fire.Speed = NumberRange.new(0.5, 1.5)
	fire.SpreadAngle = Vector2.new(12, 12)
	fire.LightEmission, fire.LightInfluence = 1, 0
	fire.Brightness = 0.8
	fire.Color = ColorSequence.new(Color3.fromRGB(255, 150, 52), Color3.fromRGB(255, 48, 8))
	fire.Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.24), NumberSequenceKeypoint.new(0.4, 0.2), NumberSequenceKeypoint.new(1, 0.03) })
	fire.Transparency = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.55), NumberSequenceKeypoint.new(1, 1) })
	fire.Parent = spot
	local sparks = Instance.new("ParticleEmitter")
	sparks.Texture = ""
	sparks.Rate = 5
	sparks.Lifetime = NumberRange.new(0.8, 2)
	sparks.Speed = NumberRange.new(1, 2.4)
	sparks.SpreadAngle = Vector2.new(24, 24)
	sparks.LightEmission, sparks.LightInfluence = 1, 0
	sparks.Brightness = 5
	sparks.Color = ColorSequence.new(Color3.fromRGB(255, 130, 40))
	sparks.Size = NumberSequence.new(0.022)
	sparks.Parent = spot
	return spot
end

function IsleLamps.Start(houses: Instance)
	local known: { [Model]: House } = {}
	local spots: { Spot } = {}
	local folder: any = nil
	local template: MeshPart? = nil
	-- What turns on the tower: the pass over the picture and the light on what stands near.
	local beam: any, sweep: any = nil, nil
	local tower: Lamp? = nil
	local frame: RBXScriptConnection? = nil
	local clock, since = 0, LOOK

	local function make()
		local made = Instance.new("Folder")
		made.Name = "Lamps"
		made.Parent = workspace
		folder = made
		for index = 1, LIGHTS do
			local part = hidden("Lamplight")
			local light = Instance.new("PointLight")
			light.Enabled = false
			light.Shadows = false
			light.Parent = part
			part.Parent = made
			spots[index] = { Part = part, Light = light, Lamp = nil, Wanted = false, Level = 0 }
		end
		template = piece("light/halo")
		local shader = Instance.new("ShaderScript")
		shader.Name = "IsleSweepShader"
		shader.Source = SWEEP
		shader.Parent = Lighting
		beam = Instance.new("RenderPass")
		beam.Name = "IsleSweep"
		beam.Shader = shader.Name
		beam.Stage = Enum.PassStage.Transparent
		-- After the clouds and the colours of the night.
		beam.Order = 4
		beam.Enabled = false
		beam.Parent = Lighting
		local part = hidden("Sweep")
		for _, face in { Enum.NormalId.Front, Enum.NormalId.Back } do
			local light = Instance.new("SpotLight")
			light.Face, light.Angle, light.Range, light.Brightness, light.Color = face, 16, 150, 14, SHINES.tower.Color
			light.Shadows = false
			light.Parent = part
		end
		sweep = part
	end

	local function out(house: House)
		if house.Shown ~= nil then
			house.Shown:Destroy()
			house.Shown = nil
			table.clear(house.Windows)
		end
		for _, lamp in house.Lamps do
			if lamp.Halo ~= nil then
				lamp.Halo:Destroy()
				lamp.Halo = nil
			end
			if lamp.Flames ~= nil then
				lamp.Flames:Destroy()
				lamp.Flames = nil
			end
			if lamp.Hush ~= nil then
				lamp.Hush()
				lamp.Hush = nil
			end
		end
	end

	-- The same piece in another look, a finger's breadth before the server's.
	local function over(shown: Folder, part: MeshPart, look: string, before: number)
		local own = Instance.new("MeshPart")
		own.Name = part.Name
		own.MeshId = part.MeshId
		own.Size = part.Size + Vector3.one * before / 4
		own.CFrame = part.CFrame * CFrame.new(0, 0, before)
		own.Anchored, own.CanCollide, own.CanQuery, own.CanTouch = true, false, false, false
		own.CollisionShape = Enum.ShapeKind.Box
		Materials.Apply(own, look)
		own.Parent = shown
	end

	-- Lights a house: each room its own panes, and the wicks of its lanterns.
	local function burn(house: House)
		local shown = Instance.new("Folder")
		shown.Name = house.Model.Name
		local rooms: { Vector3 } = {}
		for _, lamp in house.Lamps do
			if lamp.Kind == "room" then
				table.insert(rooms, lamp.Mark.WorldPosition)
			end
		end
		for _, part in house.Model:GetDescendants() do
			local name = part.Name :: string
			if not part:IsA("MeshPart") then
				continue
			elseif name:find("__Glow$") then
				over(shown, part :: MeshPart, "Glow", 0.002)
			elseif name:find("^window/.*__Glass$") or name == "tower/ring_window__Glass" then
				local lit = #rooms == 0
				for _, room in rooms do
					local off = (part :: MeshPart).Position - room
					lit = lit or math.abs(off.Y) < 1.5 and (off * Vector3.new(1, 0, 1)).Magnitude < 9
				end
				if lit then
					over(shown, part :: MeshPart, "PaneLit", 0.008)
					-- Some lamps are weak and some stand far back.
					local bright = 0.65 + 0.6 * chance(house.Model:GetAttribute("Seed") :: number? or 1, 100 + #house.Windows)
					local ball: any = (template :: MeshPart):Clone()
					ball.Name = "WindowGlow"
					ball.Color = WINDOW
					ball.Position = (part :: MeshPart).Position + (part :: MeshPart).CFrame.ZVector * 0.12
					ball.Size = Vector3.one * 0.05
					ball.Parent = shown
					table.insert(house.Windows, { Ball = ball, Large = 0.05, Bright = bright })
				end
			end
		end
		shown.Parent = folder
		house.Shown = shown
	end

	-- A house that has come with all its parts, else nothing.
	local function meet(model: Model): House?
		local anchor = model:FindFirstChild("Anchor")
		if anchor == nil then
			return nil
		end
		local parts = 0
		for _, part in model:GetDescendants() do
			if part:IsA("MeshPart") then
				parts += 1
			end
		end
		if parts < (model:GetAttribute("Parts") :: number? or 0) then
			return nil
		end
		local seed = model:GetAttribute("Seed") :: number? or 1
		local lamps: { Lamp }, rooms = {}, 0
		for _, mark in anchor:GetChildren() do
			local kind = mark:GetAttribute("Lamp")
			if type(kind) ~= "string" or SHINES[kind] == nil then
				continue
			end
			if kind == "room" then
				rooms += 1
				-- Nobody burns a lamp in every room.
				if rooms > 1 and chance(seed, rooms) < 0.45 then
					continue
				end
			end
			table.insert(lamps, { Kind = kind, Mark = mark :: Attachment, Own = chance(seed, 40 + #lamps), Reach = if kind == "tower" then SEEN * 2 elseif model.Name == "Lighthouse" then SEEN else NEAR } :: Lamp)
		end
		return { Model = model, Own = chance(seed, 1), Lamps = lamps, Shown = nil, Windows = {} }
	end

	-- A ball of light for each flame. From afar it is larger, so it is never thinner than a pixel.
	local function shine(lamp: Lamp, eye: Vector3)
		local shape = SHINES[lamp.Kind]
		if shape.Halo == 0 then
			return
		end
		local at = lamp.Mark.WorldPosition
		local ball: any = lamp.Halo
		if ball == nil then
			ball = (template :: MeshPart):Clone()
			ball.Color = shape.Color
			ball.Parent = folder
			lamp.Halo = ball
		end
		ball.Position = at + Vector3.yAxis * (if lamp.Kind == "fire" then 0.2 else 0)
		ball.Size = Vector3.one * shape.Halo * math.max(1, (at - eye).Magnitude / 60)
	end

	-- The glow of the windows, which holds a house together in the dark when its panes are a few pixels.
	local function glow(house: House, eye: Vector3)
		for _, window in house.Windows do
			local far = (window.Ball.Position - eye).Magnitude
			local large = math.max(PANE * window.Bright * math.clamp((far - 12) / (PANE_FAR - 12), 0, 1) * math.max(1, far / PANE_FAR), 0.05)
			-- Most of them have not come nearer since.
			if math.abs(large - window.Large) > 0.04 * window.Large then
				window.Large = large;
				(window.Ball :: any).Size = Vector3.one * large
			end
		end
	end

	-- The real lights go to the lamps nearest to the eye. One that has to go dims first.
	local function share(burning: { Lamp }, eye: Vector3)
		local near: { { Lamp: Lamp, Far: number } } = {}
		for _, lamp in burning do
			local far = (lamp.Mark.WorldPosition - eye).Magnitude
			if far < lamp.Reach then
				table.insert(near, { Lamp = lamp, Far = far })
			end
		end
		table.sort(near, function(a: { Lamp: Lamp, Far: number }, b: { Lamp: Lamp, Far: number }): boolean
			return a.Far < b.Far
		end)
		for _, spot in spots do
			spot.Wanted = false
		end
		for index = 1, math.min(#near, LIGHTS) do
			local lamp = near[index].Lamp
			local free = nil :: Spot?
			for _, spot in spots do
				if spot.Lamp == lamp then
					free = spot
					break
				elseif spot.Lamp == nil then
					free = if free ~= nil then free else spot
				end
			end
			if free ~= nil then
				if free.Lamp == nil then
					free.Lamp, free.Level = lamp, 0
					local kind = SHINES[lamp.Kind]
					free.Part.Position = lamp.Mark.WorldPosition
					free.Light.Color, free.Light.Range, free.Light.Brightness = kind.Color, kind.Range * strong(lamp), 0
					free.Light.Enabled = true
				end
				free.Wanted = true
				free.Light.Shadows = index <= SHADOWS and lamp.Kind ~= "tower"
			end
		end
	end

	local function look()
		local camera = workspace.CurrentCamera :: Camera?
		if camera == nil then
			return
		end
		local eye, hour = camera.CFrame.Position, Lighting:GetAttribute("Hour") :: number
		for model, house in known do
			if model.Parent == nil then
				out(house)
				known[model] = nil
			end
		end
		for _, model in houses:GetChildren() do
			if model:GetAttribute("Lit") == true and known[model :: Model] == nil then
				local house = meet(model :: Model)
				if house ~= nil then
					known[model :: Model] = house
				end
			end
		end
		local burning: { Lamp } = {}
		tower = nil
		for _, house in known do
			local wanted = IsleLamps.Burns(hour, house.Own)
			if wanted ~= (house.Shown ~= nil) then
				(if wanted then burn else out)(house)
			end
			if not wanted then
				continue
			end
			glow(house, eye)
			for _, lamp in house.Lamps do
				table.insert(burning, lamp)
				shine(lamp, eye)
				if lamp.Kind == "tower" then
					tower = lamp
				elseif lamp.Kind == "fire" then
					local at = lamp.Mark.WorldPosition
					local close = (at - eye).Magnitude < FLAMES
					if close and lamp.Flames == nil then
						local flames = kindle(at)
						flames.Parent = folder
						lamp.Flames = flames
						lamp.Hush = WildSound.Play("campfire", at, { Looped = true })
					elseif not close and lamp.Flames ~= nil then
						lamp.Flames:Destroy()
						lamp.Flames = nil;
						(lamp.Hush :: () -> ())()
						lamp.Hush = nil
					end
				end
			end
		end
		share(burning, eye)
	end

	local function turn(eye: Vector3)
		local lamp = if tower ~= nil and tower.Mark.Parent ~= nil then tower else nil
		local at = if lamp ~= nil then lamp.Mark.WorldPosition else Vector3.zero
		local far = if lamp ~= nil then (eye - at).Magnitude else math.huge
		beam.Enabled = far < SIGHT
		sweep.Parent = if far < 260 then folder else nil
		if far >= SIGHT then
			return
		end
		-- By the clock of the server, so that two who stand side by side see the same.
		local head = CFrame.new(at) * CFrame.Angles(0, workspace:GetServerTimeNow() % TURN / TURN * 2 * math.pi, 0)
		local way = (head * CFrame.Angles(math.rad(-0.6), 0, 0)).LookVector
		beam:SetMaterialParameter("lamp", Rect.new(at.X, at.Y, at.Z, BEAM))
		beam:SetMaterialParameter("way", Rect.new(way.X, way.Y, way.Z, 1))
		sweep.CFrame = head * CFrame.Angles(math.rad(-4), 0, 0)
	end

	local function stop()
		if frame ~= nil then
			frame:Disconnect()
			frame = nil
		end
		for _, house in known do
			out(house)
		end
		table.clear(known)
		table.clear(spots)
		if beam ~= nil then
			local shader = Lighting:FindFirstChild("IsleSweepShader")
			if shader ~= nil then
				shader:Destroy()
			end
			beam:Destroy()
			sweep:Destroy()
			beam, sweep = nil, nil
		end
		tower = nil
		if folder ~= nil then
			folder:Destroy()
			folder = nil
		end
		if template ~= nil then
			template:Destroy()
			template = nil
		end
	end

	local function start()
		make()
		since = LOOK
		frame = RunService.RenderStepped:Connect(function(passed: number)
			clock += passed
			since += passed
			if since >= LOOK then
				since = 0
				look()
			end
			local camera = workspace.CurrentCamera :: Camera?
			if camera == nil then
				return
			end
			local eye = camera.CFrame.Position
			for index, spot in spots do
				local lamp = spot.Lamp
				if lamp == nil then
					continue
				elseif lamp.Mark.Parent == nil then
					-- Its house was taken down since the last look.
					spot.Lamp, spot.Level = nil, 0
					spot.Light.Enabled = false
					continue
				end
				spot.Level = math.clamp(spot.Level + (if spot.Wanted then passed else -passed) / 0.7, 0, 1)
				if spot.Level == 0 and not spot.Wanted then
					spot.Lamp = nil
					spot.Light.Enabled = false
					continue
				end
				local kind = SHINES[lamp.Kind]
				-- Over the logs and under the pot, or they would stand in its light.
				local at = lamp.Mark.WorldPosition + Vector3.yAxis * (if lamp.Kind == "fire" then 0.2 else 0)
				local far = math.clamp((lamp.Reach - (at - eye).Magnitude) / (0.3 * lamp.Reach), 0, 1)
				local own = lamp.Own * 90 + index
				local unrest = kind.Flicker * (0.65 * math.noise(clock * 4.5, own) + 0.5 * math.noise(clock * 12, own + 7.7))
				spot.Light.Brightness = kind.Brightness * strong(lamp) ^ 2 * spot.Level * far * (1 + unrest)
				-- A flame dances, and the shadows with it.
				spot.Part.Position = at + Vector3.new(math.noise(clock * 3, own + 1), 0, math.noise(clock * 3, own + 2)) * 0.12 * kind.Flicker
			end
			turn(eye)
		end)
	end

	local function hour()
		local now = Lighting:GetAttribute("Hour")
		local dark = type(now) == "number" and night(now)
		if dark and frame == nil then
			start()
		elseif not dark and frame ~= nil then
			stop()
		end
	end
	Lighting:GetAttributeChangedSignal("Hour"):Connect(hour)
	hour()
end

return IsleLamps
