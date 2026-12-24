--!strict
--!native
-- Lit screens. A layout is painted once into an image, and the shader moves what should
-- move (traces, sweeps, rolling text, blinking warnings), so a running screen costs the
-- scripts nothing and a hundred of them share five pictures.
--
-- In the image red is light that stays, green is light that rolls upwards or blinks, and
-- blue says which: 0 none, 0.25 rolls, 0.5 blinks, 0.75 a live trace, 1 a radar sweep.

local Marks = require(script.Parent.Marks)
local Mesh = require(script.Parent.Mesh)
local Shapes = require(script.Parent.Shapes)
local Surfaces = require(script.Parent.Surfaces)
type Batch = Mesh.Batch
type Patch = Shapes.Patch

local WIDE, TALL = 512, 320

local SHADER = [[
#pragma texture sheet
#pragma texture grime
#pragma parameter float phase = 0
#pragma parameter float fault = 0
#pragma parameter float power = 3
#pragma parameter vec3 alarm = 1, 0.22, 0.08

float Hash(float n) { return fract(sin(n * 127.1) * 43758.5453); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 at = fract(i.MeshUV);
	float time = i.Time + phase * 37.0;

	// A bad screen tears sideways for a moment and drops out.
	float beat = floor(time * 9.0);
	float tear = step(1.0 - fault * 0.35, Hash(beat + phase)) * (Hash(floor(at.y * 14.0) + beat) - 0.5) * 0.22;
	float alive = mix(1.0, step(fault * 0.3, Hash(floor(time * 13.0) + 5.0 + phase)), step(0.01, fault));
	vec2 read = vec2(clamp(at.x + tear, 0.0, 1.0), at.y);

	vec4 still = texture(sheet, read);
	float kind = still.b;
	float light = still.r;
	float hot = 0.0;
	if (kind > 0.15 && kind < 0.4) {
		// The rolling column lies between a tenth and nine tenths of the height.
		float line = floor(time * 1.6) / 17.0;
		float y = 0.1 + fract((read.y - 0.1) / 0.8 + line) * 0.8;
		light += texture(sheet, vec2(read.x, y)).g;
	} else if (kind > 0.4 && kind < 0.6) {
		hot = still.g * step(0.45, fract(time * 0.8));
	} else if (kind > 0.6 && kind < 0.85) {
		float x = read.x * 26.0 + time * 1.3;
		float wave = sin(x) * 0.35 + sin(x * 2.7 + 1.0) * 0.22 + (Hash(floor(x * 3.0)) - 0.5) * 0.3;
		float local = fract(read.y * 4.0) * 2.0 - 1.0;
		float thick = 0.07 + fwidth(local);
		light += (1.0 - smoothstep(thick * 0.4, thick, abs(local - wave * 0.7))) * smoothstep(0.0, 0.1, read.x);
	} else if (kind > 0.85) {
		vec2 from = (read - vec2(0.36, 0.5)) * vec2(1.6, 1.0);
		float turn = fract(atan(from.y, from.x) / 6.2831853 + time * 0.16);
		float far = length(from);
		light += pow(turn, 9.0) * 0.55 * step(far, 0.42);
		hot = (1.0 - smoothstep(0.008, 0.014, length(from - vec2(0.17, -0.11)))) * pow(turn, 2.0);
	}

	float lines = 0.5 + 0.5 * cos(at.y * 320.0 * 3.14159);
	float close = 1.0 - smoothstep(0.3, 1.0, fwidth(at.y) * 160.0);
	float scan = mix(0.85, 0.65 + 0.35 * lines, close);
	float edge = smoothstep(0.0, 0.02, at.x) * smoothstep(0.0, 0.02, at.y) * smoothstep(0.0, 0.02, 1.0 - at.x) * smoothstep(0.0, 0.02, 1.0 - at.y);
	vec3 shown = inColour.rgb * (light + 0.035) + alarm * hot * 1.3;

	// Dust and finger marks on the glass, seen where the lamp of the room catches them.
	vec3 dust = texture(grime, i.MeshUV * 0.7 + phase).rgb;
	o.Albedo = vec3(0.012) + 0.05 * dust.r * dust.g;
	o.Roughness = 0.12 + 0.35 * smoothstep(0.3, 0.8, dust.r);
	o.Metalness = 0.0;
	o.Emissive = shown * scan * edge * alive * power * (1.0 - 0.35 * dust.r);
}
]]

local Screens = {}

type Pen = {
	Image: EditableImage,
	Random: Random,
}

local STILL = Color3.new(1, 0, 0)
local DIM = Color3.new(0.35, 0, 0)

-- Text with its upper left at (x, y) in pixels, `size` high.
local function Write(pen: Pen, x: number, y: number, size: number, text: string, colour: Color3)
	local strokes = Marks.Strokes(text, size)
	local bold = math.max(1, math.round(size / 9))
	for _, stroke in strokes do
		for index = 1, #stroke - 1 do
			for thick = 0, bold - 1 do
				local a = Vector2.new(x + stroke[index].X + thick, y + size - stroke[index].Y)
				local b = Vector2.new(x + stroke[index + 1].X + thick, y + size - stroke[index + 1].Y)
				pen.Image:DrawLine(a, b, colour)
				pen.Image:DrawLine(a + Vector2.yAxis, b + Vector2.yAxis, colour)
			end
		end
	end
end

local function Fill(pen: Pen, x: number, y: number, width: number, height: number, colour: Color3)
	pen.Image:DrawRectangle(Vector2.new(x, y), Vector2.new(width, height), colour)
end

local function Box(pen: Pen, x: number, y: number, width: number, height: number, colour: Color3)
	Fill(pen, x, y, width, 2, colour)
	Fill(pen, x, y + height - 2, width, 2, colour)
	Fill(pen, x, y, 2, height, colour)
	Fill(pen, x + width - 2, y, 2, height, colour)
end

local function Digits(pen: Pen): string
	return string.format("%03d.%d", pen.Random:NextInteger(0, 999), pen.Random:NextInteger(0, 9))
end

local function Head(pen: Pen, title: string)
	Fill(pen, 8, 8, WIDE - 16, 22, DIM)
	Write(pen, 16, 12, 13, title, STILL)
	Write(pen, WIDE - 92, 12, 13, "KR-209", STILL)
end

local LAYOUTS: { [string]: (pen: Pen) -> () } = {
	-- A table of systems, bars and one blinking warning.
	Status = function(pen)
		Head(pen, "HALCYON / SYSTEMS")
		for row, name in { "PRESS A", "PRESS B", "O2 PART", "COOLANT", "BUS 1", "BUS 2", "GYRO", "RCS" } do
			local y = 16 + row * 28
			Write(pen, 16, y, 13, name, STILL)
			Write(pen, 128, y, 13, Digits(pen), STILL)
			local full = pen.Random:NextNumber(0.1, 0.95)
			Box(pen, 220, y, 170, 14, DIM)
			Fill(pen, 223, y + 3, 164 * full, 8, STILL)
			Write(pen, 410, y, 13, if full < 0.3 then "LOW" else "OK", STILL)
		end
		Fill(pen, 8, 274, WIDE - 16, 38, Color3.new(0, 0, 0.5))
		Write(pen, 110, 282, 20, "! HULL BREACH DECK 3", Color3.new(0, 1, 0.5))
	end,
	-- Rolling lines of a log.
	Log = function(pen)
		Head(pen, "MOTH 6 / LOG")
		Fill(pen, 8, 32, WIDE - 16, 256, Color3.new(0, 0, 0.25))
		local words = { "LINK LOST", "RETRY", "VALVE 12 SHUT", "NO REPLY", "CO2 HIGH", "SEAL HELD", "TEMP -41", "RCS LOCKED", "DRIFT 0.3", "BEACON ON", "HATCH 4 OPEN" }
		for row = 0, 16 do
			local y = 34 + row * 15
			local ink = Color3.new(0, if pen.Random:NextNumber() < 0.2 then 1 else 0.6, 0.25)
			Write(pen, 16, y, 9, string.format("%02d:%02d:%02d", row // 6 + 3, row * 7 % 60, row * 23 % 60), ink)
			Write(pen, 110, y, 9, words[pen.Random:NextInteger(1, #words)], ink)
			Write(pen, 300, y, 9, `{Digits(pen)} {Digits(pen)}`, ink)
		end
		Write(pen, 16, 296, 11, "> _", STILL)
	end,
	-- Four live traces.
	Traces = function(pen)
		Fill(pen, 0, 0, WIDE, TALL, Color3.new(0, 0, 0.75))
		for row = 0, 3 do
			local y = row * TALL / 4
			Fill(pen, 8, y + 78, WIDE - 16, 1, Color3.new(0.35, 0, 0.75))
			for column = 1, 15 do
				Fill(pen, column * 32, y + 34, 1, 10, Color3.new(0.25, 0, 0.75))
			end
			Write(pen, 12, y + 6, 11, ({ "HEART", "O2", "SUIT", "CABIN" })[row + 1], Color3.new(1, 0, 0.75))
		end
	end,
	-- Rings, a sweep and a list of contacts.
	Radar = function(pen)
		Fill(pen, 0, 0, 368, TALL, Color3.new(0, 0, 1))
		local middle = Vector2.new(0.36 * WIDE, TALL / 2)
		for ring = 1, 4 do
			local radius = ring * 0.105 * TALL
			for step = 0, 95 do
				local a, b = step / 96 * math.pi * 2, (step + 1) / 96 * math.pi * 2
				pen.Image:DrawLine(
					middle + Vector2.new(math.cos(a), math.sin(a)) * radius,
					middle + Vector2.new(math.cos(b), math.sin(b)) * radius,
					Color3.new(if ring == 4 then 1 else 0.4, 0, 1)
				)
			end
		end
		Fill(pen, middle.X - 134, middle.Y, 268, 1, Color3.new(0.4, 0, 1))
		Fill(pen, middle.X, middle.Y - 134, 1, 268, Color3.new(0.4, 0, 1))
		Write(pen, 12, 10, 12, "PROX", Color3.new(1, 0, 1))
		for row = 0, 8 do
			Write(pen, 380, 20 + row * 30, 10, `C{pen.Random:NextInteger(10, 99)} {Digits(pen)}`, STILL)
		end
	end,
	-- One big warning, readable across a room.
	Alarm = function(pen)
		Box(pen, 10, 10, WIDE - 20, TALL - 20, STILL)
		Fill(pen, 30, 60, WIDE - 60, 130, Color3.new(0, 0, 0.5))
		Write(pen, 82, 78, 76, "NO AIR", Color3.new(0, 1, 0.5))
		Write(pen, 70, 220, 20, "SECTION C SEALED", STILL)
		Write(pen, 70, 256, 14, "SUIT REQUIRED / MOTH 6", STILL)
	end,
}

local sheets: { [string]: string } = {}
local made = false
local count = 0

local function Sheet(layout: string): string
	local id = sheets[layout]
	if id == nil then
		local image = Instance.new("EditableImage")
		image.Name = `DerelictScreen{layout}`
		image.ColorSpace = "linear"
		image.Parent = Surfaces.Store
		assert(image:Resize(WIDE, TALL), `{layout}: the size was refused`)
		image:DrawRectangle(Vector2.zero, Vector2.new(WIDE, TALL), Color3.new(0, 0, 0))
		assert(LAYOUTS[layout], `DerelictKit has no screen "{layout}"`)({ Image = image, Random = Random.new(#layout) })
		id = image.ContentId
		sheets[layout] = id
	end
	return id
end

export type ScreenOptions = {
	-- Colour of the light, amber unless said.
	Color: Color3?,
	-- Brightness, 3 unless said.
	Power: number?,
	-- 0 sound, 1 tears and drops out all the time.
	Fault: number?,
	-- Housing round the glass in metres (0.03 unless said, 0 for none) and its surface.
	Rim: number?,
	Case: string?,
}

-- A screen `width` by `height` in its housing, facing the +Z of `at`. The housing goes in the
-- batch (about 400 tris), the glass is a part of its own under `parent`, which this answers:
-- put its light source in front of it, or call Set on it later. `origin` is the CFrame the
-- batch will be placed with.
-- Layouts: Status, Log, Traces, Radar, Alarm.
function Screens.Screen(batch: Batch, parent: Instance, origin: CFrame, at: CFrame, width: number, height: number, layout: string, options: ScreenOptions?): Part
	local choice: ScreenOptions = options or {}
	local rim = choice.Rim or 0.03
	if rim > 0 then
		local case = choice.Case or "Black"
		Mesh.Piece(batch)
		Shapes.Box(batch, case, at * CFrame.new(0, 0, -0.03), Vector3.new(width + rim * 2, height + rim * 2, 0.06), 0.008)
		for _, side in { -1, 1 } do
			Shapes.Box(batch, case, at * CFrame.new(side * (width + rim) / 2, 0, 0.008), Vector3.new(rim, height + rim * 2, 0.03), 0.006)
			Shapes.Box(batch, case, at * CFrame.new(0, side * (height + rim) / 2, 0.008), Vector3.new(width, rim, 0.03), 0.006)
		end
	end
	local glass = Instance.new("Part")
	glass.Name = `Screen {layout}`
	glass.Anchored = true
	glass.CanCollide = false
	glass.CanQuery = false
	glass.CanTouch = false
	glass.CastShadow = false
	glass.Size = Vector3.new(width, height, 0.004)
	glass.CFrame = origin * batch.Frame * at * CFrame.new(0, 0, 0.003)
	Screens.Set(glass, layout, choice)
	glass.Parent = parent
	return glass
end

-- Puts a layout on a part, also on one that already shows another.
function Screens.Set(part: BasePart, layout: string, options: ScreenOptions?)
	local choice: ScreenOptions = options or {}
	if not made then
		made = true
		local shader = Instance.new("ShaderScript")
		shader.Name = "DerelictScreen"
		shader.Source = SHADER
		shader.Parent = Surfaces.Store
	end
	count += 1
	local material = Instance.new("Material")
	material.Name = `DerelictScreen{count}`
	material.Shader = "DerelictScreen"
	material:SetMaterialTexture("sheet", Sheet(layout))
	material:SetMaterialTexture("grime", Surfaces.Grime())
	material:SetMaterialParameter("phase", count * 0.618 % 1)
	material:SetMaterialParameter("fault", choice.Fault or 0)
	material:SetMaterialParameter("power", choice.Power or 3)
	material.Parent = Surfaces.Store
	part.Color = choice.Color or Color3.fromRGB(255, 170, 70)
	part.MaterialInstance = material
end

return Screens
