--!strict
-- The tracks a car draws in the water of the road: its tyres push the film aside, and it closes again behind them. The
-- same numbers tell the road where the car is, whose tail it mirrors.
--
-- The road's shader knows the last places of the rear axle as metres aside at about every third metre along, so a track
-- costs sixteen numbers and no picture. In a slide that axle runs well beside the car's middle. Skid marks that stay are
-- somebody else's.
--
-- Those numbers change each tick, and traced light finds the mean colour of a part anew whenever a number of its material
-- changes. So they are in a material of their own, which only the one or two parts of the road behind the car wear.

local Path = require(script.Parent.Path)
local Posts = require(script.Parent.Posts)
local Types = require(script.Parent.Parent.RallyShared.Types)

local Wake = {}

local KEPT = 12
-- Metres between two kept places, as in the shader: near 3, and the closed road is a whole number of them.
local PLACES = math.floor(Path.Length / 3 + 0.5)
local STEP = Path.Length / PLACES
-- Metres behind the car where the shader's track has faded, and a little over.
local REACH = 34
-- Metres from the car's middle back to its rear axle, as in the shader.
local REAR = 1.27

export type Wake = {
	Material: Material, -- the road's with the track in it
	Plain: Material,
	Parts: { [number]: MeshPart }, -- the road from its start on, each `PartLength` metres and the last one shorter
	PartLength: number,
	Worn: { number }, -- which of `Parts` wear `Material`
	Kept: { number }, -- metres aside of the rear axle
	Lay: { number }, -- the sine of the car's turn at the same places
	Newest: number, -- which place of the road `Kept[1]` is, in steps
	Resets: number,
	Along: number,
	Aside: number,
	Rear: number, -- the same for the rear axle
	Sine: number, -- of the car's turn to the road's right
	Strength: number,
	Low: number, -- 2 when the eye is as low as the driver's, from where the wet road needs another shape, else 0
	Fast: number, -- how fast it goes, in sixteenths: 0 up to 30 km/h, 16 from 70 on
	Fallen: number, -- which posts near it are run down, as `Posts.Fallen` gives it
	Turn: number, -- how the car lies on the road and brakes, see `TurnOf`
	Frame: CFrame, -- the car's at the last tick
	Told: boolean, -- `Tail` was called since the last tick, and does the sending
	Sent: { number }, -- the last head that was sent, and the place its kept places start from
}

function Wake.new(material: Material, plain: Material, parts: { [number]: MeshPart }, partLength: number): Wake
	return {
		Material = material,
		Plain = plain,
		Parts = parts,
		PartLength = partLength,
		Worn = {},
		Kept = table.create(KEPT, 0),
		Lay = table.create(KEPT, 0),
		Newest = -1,
		Resets = -1,
		Along = 0,
		Aside = 0,
		Rear = 0,
		Sine = 0,
		Strength = 0,
		Low = 0,
		Fast = 0,
		Fallen = 0,
		Turn = 0,
		Frame = CFrame.identity,
		Told = false,
		Sent = { 0, 0, 0, 0, -1 },
	}
end

-- Gives the track's material to the parts it reaches, and the plain one back to those it has left.
local function Wear(wake: Wake)
	local function At(along: number): number
		return math.floor((along % Path.Length) / wake.PartLength) + 1
	end
	local under, last = At(wake.Along), At(wake.Along - REACH)
	local worn = wake.Worn
	if worn[1] == under and worn[2] == last then
		return
	end
	for _, index in worn do
		local part = wake.Parts[index]
		if index ~= under and index ~= last and part ~= nil then
			part.MaterialInstance = wake.Plain
		end
	end
	for _, index in { under, last } do
		local part = wake.Parts[index]
		if part ~= nil and not table.find(worn, index) then
			part.MaterialInstance = wake.Material
		end
	end
	worn[1], worn[2] = under, last
end

-- One kept place as the one number that the shader has room for: metres aside in steps of 4 mm, and above that the sine of the
-- car's turn in steps of a 128th. All of it stays below 2 ^ 24, so a float of the card holds it whole.
local function Packed(wake: Wake, index: number): number
	local aside = math.clamp(math.round((wake.Kept[index] + 16) * 256), 0, 8191)
	return aside + 8192 * math.round((math.clamp(wake.Lay[index], -1, 1) + 1) * 128)
end

-- Tells the shader of a car at `along` and `aside`. Each number sent has its price, so the kept places go only when others
-- are the newest, or when `anew` says that all of them are.
local function Send(wake: Wake, along: number, aside: number, anew: boolean)
	local material, sent = wake.Material, wake.Sent
	-- The shader counts back from the last place that the car has passed. A car drawn behind its tick may not have come to
	-- the newest one yet.
	local place = math.floor(along / STEP) % PLACES
	local late = (wake.Newest - place) % PLACES
	if late >= KEPT then
		late = 0
	end
	if anew or sent[5] ~= place then
		local function Four(first: number): Rect
			local function At(index: number): number
				return Packed(wake, math.min(index + late, KEPT))
			end
			return Rect.new(At(first), At(first + 1), At(first + 2), At(first + 3))
		end
		material:SetMaterialParameter("wakeA", Four(1))
		material:SetMaterialParameter("wakeB", Four(5))
		material:SetMaterialParameter("wakeC", Four(9))
		sent[5] = place
	end
	local strong = wake.Strength + wake.Low + 4 * wake.Fast + 128 * wake.Fallen
	local still = math.abs(sent[1] - along) < 0.001 and math.abs(sent[2] - aside) < 0.001
	if anew or not still or sent[3] ~= strong or math.abs(sent[4] - wake.Turn) > 0.002 then
		material:SetMaterialParameter("wakeHead", Rect.new(along, aside, strong, wake.Turn))
		sent[1], sent[2], sent[3], sent[4] = along, aside, strong, wake.Turn
	end
end

-- The sine of the car's turn to the road's right.
local function SineOf(along: number, frame: CFrame): number
	local right = Path.Point(along, 1) - Path.Point(along, 0)
	return math.clamp(frame.LookVector:Dot(right.Unit), -1, 1)
end

-- 2 and that sine, and 4 more for each eighth of its brake light: 0 tells the shader
-- that there is no car.
local function TurnOf(along: number, frame: CFrame, brake: number): number
	return 2 + SineOf(along, frame) + 4 * math.round(math.clamp(brake, 0, 1) * 8)
end

-- Call it on every frame that is drawn. `frame` is where the car is drawn, between its last two ticks, and `brake` how
-- bright its brake lamps are, 0 to 1. Without it the mirror stands where the last tick was and shakes against the car.
function Wake.Tail(wake: Wake, frame: CFrame, brake: number)
	if wake.Resets < 0 then
		return
	end
	local right = (Path.Point(wake.Along, 1) - Path.Point(wake.Along, 0)).Unit
	local off = frame.Position - wake.Frame.Position
	-- A car that was put back is not drawn between here and there.
	if off.Magnitude > 2 then
		off = Vector3.zero
	end
	local aside = off:Dot(right)
	-- The road's way ahead is a quarter turn to the left of its right.
	local along = (wake.Along + off:Dot(Vector3.yAxis:Cross(right))) % Path.Length
	wake.Told = true
	wake.Turn = TurnOf(wake.Along, frame, brake)
	Send(wake, along, wake.Aside + aside, false)
end

-- Call it once a tick.
function Wake.Step(wake: Wake, state: Types.CarState)
	-- A car that was put back, that backs or that leaves the road starts its track afresh.
	local moved = (state.Along - wake.Along + Path.Length / 2) % Path.Length - Path.Length / 2
	local broken = state.Resets ~= wake.Resets or math.abs(moved) > STEP * KEPT or moved < -0.05
	local before, lay = wake.Rear, wake.Sine
	wake.Along, wake.Aside, wake.Resets = state.Along, state.Aside, state.Resets
	local sine = SineOf(state.Along, state.Frame)
	local rear = state.Aside - REAR * sine
	wake.Rear, wake.Sine, wake.Frame = rear, sine, state.Frame
	-- In steps, so that the number seldom changes at an even speed.
	wake.Fast = math.round(math.clamp((state.Speed - 8.3) / 11.1, 0, 1) * 16)
	local told = wake.Told
	wake.Told = false
	local low = if state.View == "Cockpit" or state.View == "Bonnet" then 2 else 0
	local fallen = Posts.Fallen(state.Along, state.Frame.LookVector:Dot(Path.Point(state.Along + 1, 0) - Path.Point(state.Along, 0)) > 0)
	if low ~= wake.Low or fallen ~= wake.Fallen then
		-- The rest of the road is told as well, but only now: it has no car on it.
		wake.Low, wake.Fallen = low, fallen
		wake.Plain:SetMaterialParameter("wakeHead", Rect.new(0, 0, low + 128 * fallen, 0))
	end
	if not told then
		wake.Turn = TurnOf(state.Along, state.Frame, if state.Handbrake then 1 else state.Brake)
	end
	if broken then
		wake.Newest = math.floor(state.Along / STEP)
		for index = 1, KEPT do
			wake.Kept[index], wake.Lay[index] = rear, sine
		end
		wake.Strength = 0
		Wear(wake)
		Send(wake, wake.Along, wake.Aside, true)
		return
	end
	if moved < 0.002 then
		-- It may still turn on the spot, and brake.
		if not told then
			Send(wake, wake.Along, wake.Aside, false)
		end
		return
	end
	local newest = math.floor(state.Along / STEP)
	local passed = (newest - wake.Newest) % PLACES
	for step = 1, math.min(passed, KEPT) do
		local place = (newest - passed + step) * STEP
		-- `state.Along - moved` and not where it was: past the seam the count starts again at 0.
		local share = math.clamp((place - state.Along + moved) / moved, 0, 1)
		table.insert(wake.Kept, 1, before + (rear - before) * share)
		table.insert(wake.Lay, 1, lay + (sine - lay) * share)
		wake.Kept[KEPT + 1], wake.Lay[KEPT + 1] = nil, nil
	end
	wake.Newest = newest
	local wanted = math.clamp((state.Speed - 1) / 6, 0, 1)
	wake.Strength += (wanted - wake.Strength) * math.min(moved / 12, 1)
	Wear(wake)
	if not told then
		Send(wake, wake.Along, wake.Aside, false)
	end
end

return Wake
