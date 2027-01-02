--!strict
-- The two wormholes of Oasis.luau: a stone arch by the pool whose other side stands on the
-- cliff and looks back over the whole island, and a round mouth on the beach whose other side hangs
-- over the breakers. What stands far off, the grass, the palms, the sea and its waves, is
-- drawn through them as it is seen from there, and fire burns on both sides of the arch.
local v = Vector3.new

-- A character is five metres tall and four wide at its arms.
local ARCH_WIDTH, ARCH_HEIGHT = 5.4, 6.2
local STONE = "demoassets/shared/image/ground/ledge.amat"
local EMBER = Color3.fromRGB(255, 120, 40)

-- Where they stand, for the views of the camera script: metres from the world's middle.
local ARCH, CLIFF = v(33, 0, 11), v(-49, 0, -37)
local BALL, OVER_SEA = v(-2, 0, 60), v(34, 9, 108)

local function numbers(...: number): NumberSequence
	local keys = {}
	local values = { ... }
	for index, value in values do
		table.insert(keys, NumberSequenceKeypoint.new((index - 1) / (#values - 1), value))
	end
	return NumberSequence.new(keys)
end

-- A round soft spot, white in its middle, for flames and motes.
local function softSpot(): string
	local SIDE = 32
	local image = Instance.new("EditableImage")
	image.Name = "Soft spot"
	image.Parent = game:GetService("ReplicatedStorage")
	assert(image:Resize(SIDE, SIDE), "the spot's size was refused")
	local pixels = buffer.create(SIDE * SIDE * 4)
	for row = 0, SIDE - 1 do
		for column = 0, SIDE - 1 do
			local away = v(column + 0.5 - SIDE / 2, row + 0.5 - SIDE / 2, 0).Magnitude / (SIDE / 2)
			local share = math.clamp(1 - away, 0, 1)
			local alpha = math.round(share * share * (3 - 2 * share) * 255)
			buffer.writeu32(pixels, (row * SIDE + column) * 4, bit32.bor(0x00FFFFFF, bit32.lshift(alpha, 24)))
		end
	end
	assert(image:FromBuffer(pixels), "the spot was refused")
	return image.ContentId
end

-- @param groundAt The height of the ground over the sea at x and z.
return function(demo: LuaSourceContainer, groundAt: (number, number) -> number)
	local set = require((demo :: any).DemoSet).New(workspace)
	local stone = Instance.new("Material")
	stone.Name = "Arch stone"
	stone.MaterialId = STONE
	stone.Parent = game:GetService("ReplicatedStorage")
	local spot = softSpot()
	local dice = Random.new(5)

	-- A bowl of fire on a post: coals that glow, a lamp, flames and sparks.
	local function fire(at: CFrame)
		set:Block("Fire post", v(0.5, 1.5, 0.5), at * CFrame.new(0, 0.75, 0), Color3.fromRGB(200, 196, 186), stone)
		set:Block("Fire bowl", v(1.1, 0.3, 1.1), at * CFrame.new(0, 1.6, 0), Color3.fromRGB(120, 116, 110), stone)
		local coals = set:Neon("Coals", v(0.8, 0.16, 0.8), at * CFrame.new(0, 1.8, 0), EMBER, 1.6)
		local lamp = Instance.new("PointLight")
		lamp.Color = EMBER
		lamp.Brightness = 5
		lamp.Range = 14
		lamp.Shadows = false
		lamp.Parent = coals
		local flames = Instance.new("ParticleEmitter")
		flames.Name = "Flames"
		flames.Texture = spot
		flames.Rate = 46
		flames.Lifetime = NumberRange.new(0.45, 0.85)
		flames.Speed = NumberRange.new(1.4, 2.4)
		flames.SpreadAngle = Vector2.new(9, 9)
		flames.Size = numbers(0.7, 0.55, 0.12)
		flames.Transparency = numbers(0.55, 0.25, 1)
		-- Not added to the sky behind it, which would burn it white by day.
		flames.LightEmission = 0.35
		flames.LightInfluence = 0
		flames.Brightness = 1.5
		flames.Color = ColorSequence.new({
			ColorSequenceKeypoint.new(0, Color3.fromRGB(255, 176, 66)),
			ColorSequenceKeypoint.new(0.45, Color3.fromRGB(255, 104, 28)),
			ColorSequenceKeypoint.new(1, Color3.fromRGB(120, 18, 6)),
		})
		flames.Parent = coals
		local sparks = Instance.new("ParticleEmitter")
		sparks.Name = "Sparks"
		sparks.Texture = spot
		sparks.Rate = 9
		sparks.Lifetime = NumberRange.new(1.4, 2.6)
		sparks.Speed = NumberRange.new(1.6, 3)
		sparks.SpreadAngle = Vector2.new(24, 24)
		sparks.NoiseStrength = 1.6
		sparks.Size = numbers(0.09, 0.07, 0)
		sparks.Additive = true
		sparks.Brightness = 4
		sparks.Color = ColorSequence.new(Color3.fromRGB(255, 150, 60))
		sparks.Parent = coals
	end

	-- One side of the arch on a floor of slabs. `foot` looks to where one steps out.
	local function gate(place: Vector3, toward: Vector3): CFrame
		local from = v(place.X, groundAt(place.X, place.Z) + 0.25, place.Z)
		local foot = CFrame.lookAt(from, v(toward.X, from.Y, toward.Z))
		local pale = Color3.fromRGB(236, 230, 214)
		-- Cut stones, each turned its own way, so that no two show the same grain side by side.
		local function cut(name: string, size: Vector3, at: CFrame)
			local shade = pale:Lerp(Color3.fromRGB(196, 188, 170), dice:NextNumber())
			set:Block(name, size, foot * at * CFrame.Angles(0, dice:NextInteger(0, 1) * math.pi, 0), shade, stone)
		end
		for row = -1, 1 do
			for column = -2, 2 do
				cut("Arch floor", v(1.68, 1.2, 1.9), CFrame.new(column * 1.7, -0.6, row * 1.92))
			end
		end
		local course = ARCH_HEIGHT / 5
		for _, side in { -1, 1 } do
			local out = side * (ARCH_WIDTH / 2 + 0.55)
			for step = 0, 4 do
				local wide = if step == 0 then 1.3 else 1.1
				cut("Arch post", v(1.1, course - 0.02, wide), CFrame.new(out, (step + 0.5) * course, 0))
			end
			fire(foot * CFrame.new(side * (ARCH_WIDTH / 2 + 1.6), -0.1, -3.4))
		end
		for column = -2, 2 do
			cut("Arch lintel", v(1.58, 1.1, 1.4), CFrame.new(column * 1.6, ARCH_HEIGHT + 0.55, 0))
		end
		for column = -1, 1 do
			cut("Arch crown", v(1.58, 0.8, 1.2), CFrame.new(column * 1.6, ARCH_HEIGHT + 1.5, 0))
		end
		return foot
	end
	set:Doorway("Arch", gate(ARCH, v(22, 0, 23)), gate(CLIFF, v(14, 0, 14)), ARCH_WIDTH, ARCH_HEIGHT)

	-- The ball turns nothing over: a pair of equal frames goes straight on along Z.
	local toSea = CFrame.lookAt(BALL, v(BALL.X + 6, 0, BALL.Z + 40)).Rotation
	local near = Instance.new("Wormhole")
	near.Name = "Beach ball"
	near.CFrame = CFrame.new(BALL.X, groundAt(BALL.X, BALL.Z) + 3, BALL.Z) * toSea
	near.Shape = Enum.WormholeShape.Sphere
	near.Size = v(2.6, 2.6, 2.6)
	near.Depth = 0.6
	near.Softness = 0.15
	near.Parent = workspace
	local far = Instance.new("Wormhole")
	far.Name = "Over the sea"
	-- One who looks out to sea into the ball looks from the sea back at the land.
	far.CFrame = CFrame.lookAt(OVER_SEA, v(0, OVER_SEA.Y, 0))
	far.Parent = workspace
	near.Destination = far
end
