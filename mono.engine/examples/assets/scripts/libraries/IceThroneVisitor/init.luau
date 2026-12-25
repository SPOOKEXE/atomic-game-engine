--!strict
-- The visitor's costume, over the engine's own character: hood and fur, a cloak that swings, a tunic and boots, made by
-- DemoAssets/queen/source/regalia_visitor.py.
--
-- `Visitor.Dress(character)` on the client, once for each character; a second call does nothing. It waits for parts that
-- arrive late, and all of it goes with the character. The body stays as it is for everyone else: only this screen hides it.

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")

local Manifest = require((script.Parent :: any).IceThroneKit.Manifest)
local Materials = require((script.Parent :: any).IceThroneKit.Materials)
local Cloth = require(script.Cloth)

-- The character's units in a metre of the models: it is 5 tall whatever the palace's scale.
local METRE = 2.75
-- Whether this client steps the world itself. It then draws parts between the last two ticks; a guest of a server draws
-- what a script places where it was put.
local ALONE = not RunService:IsReplica()
-- How long a part may take to come from the server.
local PATIENCE = 30

-- What each piece rides, and the joint that limb turns about, from the root's middle.
type Piece = { Asset: string, Limb: string, Joint: Vector3 }
local WAIST = Vector3.new(0, -0.5, 0)
local PIECES: { Piece } = {
	{ Asset = "queen/visitor-cloak", Limb = "Torso", Joint = WAIST },
	{ Asset = "queen/visitor-hood", Limb = "Torso", Joint = WAIST },
	{ Asset = "queen/visitor-torso", Limb = "Torso", Joint = WAIST },
	{ Asset = "queen/visitor-skirt", Limb = "Torso", Joint = WAIST },
	{ Asset = "queen/visitor-arms", Limb = "Torso", Joint = WAIST },
	{ Asset = "queen/visitor-leg-left", Limb = "Left Leg", Joint = Vector3.new(-0.5, -0.5, 0) },
	{ Asset = "queen/visitor-leg-right", Limb = "Right Leg", Joint = Vector3.new(0.5, -0.5, 0) },
}

-- Dark wool with a glow of its own: the back reads where no lamp reaches, and does not turn pale under the brightest.
type Dye = { Color: Color3, Glow: number, Tint: Color3? }
local CLOAK: Dye = { Color = Color3.fromRGB(8, 34, 68), Glow = 0.125, Tint = Color3.fromRGB(24, 102, 170) }
local TUNIC: Dye = { Color = Color3.fromRGB(78, 132, 206), Glow = 0.05 }
-- By asset and look, or by look alone.
local DYES: { [string]: Dye } = {
	Frost = { Color = Color3.fromRGB(196, 224, 255), Glow = 0.10 },
	["queen/visitor-cloak/Carpet"] = CLOAK,
	["queen/visitor-hood/Carpet"] = CLOAK,
	["queen/visitor-torso/Carpet"] = TUNIC,
	["queen/visitor-skirt/Carpet"] = TUNIC,
	["queen/visitor-arms/Carpet"] = TUNIC,
	["queen/visitor-leg-left/Carpet"] = { Color = Color3.fromRGB(70, 92, 122), Glow = 0.03 },
	["queen/visitor-leg-right/Carpet"] = { Color = Color3.fromRGB(70, 92, 122), Glow = 0.03 },
	-- The face lies in the shade of the hood, whose lining is darker still.
	["queen/visitor-hood/Marble"] = { Color = Color3.fromRGB(132, 104, 98), Glow = 0.04 },
	["queen/visitor-hood/IceDark"] = { Color = Color3.fromRGB(34, 44, 66), Glow = 0 },
}

-- The dark under the visitor: one soft patch under the cloak and one under each boot. It is painted on the floor
-- within half a unit of the soles, so it stays there when a boot lifts and is gone in a leap.
type Shade = { Size: Vector2, Clear: number }
local UNDER: Shade = { Size = Vector2.new(3.1, 2.9), Clear = 0.45 }
local BOOT: Shade = { Size = Vector2.new(0.75, 1.25), Clear = 0.15 }
local SHADE_DEEP = 1.0
-- The middle of the left sole from the leg's joint; the right one is its mirror.
local SOLE = Vector3.new(0.14, -2, -0.15)
-- Turns a decal's picture up, so it lies on a floor.
local UP = CFrame.Angles(math.pi / 2, 0, 0)

-- How far the skirt leans for the lean of a leg, so that no leg comes through its front at the pace of the palace or in a
-- leap. The far leg pushes less, and so does one that swings back: the cloak hides it there and must not be reached.
local PUSH = 1.0
local PUSH_FAR = 0.5
local PUSH_BACK = 0.5
-- The skirt falls back at this rate a second once the leg is gone.
local FALLS = 14

-- One of the cloak's chains: how it leans, in radians, and which way is away from the body.
type Chain = { Out: Vector3, Reach: Vector3, Lean: Vector3, Speed: Vector3, Below: Vector3, Hem: Vector3, Side: number }
type Worn = {
	Root: BasePart,
	Hidden: { BasePart },
	Carried: { { Part: BasePart, Limb: BasePart, Joint: Vector3, Offset: CFrame } },
	Cloak: BasePart?,
	Skirt: BasePart?,
	Torso: BasePart?,
	Leans: { number },
	Hinges: { { Bone: Bone, Slot: number } },
	Legs: { BasePart },
	Ground: BasePart,
	Boots: { ProjectedDecal },
	Bones: { { Bone: Bone, Slot: number } },
	Chains: { Chain },
	Before: CFrame?,
	Clock: number,
}

local worn: { [Instance]: Worn } = {}
local stepping: RBXScriptConnection? = nil

local function chains(): { Chain }
	local made: { Chain } = {}
	for _, joint in Cloth.Joints do
		if joint.Row == 1 then
			table.insert(made, {
				Out = Vector3.new(joint.At.X, 0, joint.At.Z).Unit,
				Reach = joint.At * METRE,
				Lean = Vector3.zero,
				Speed = Vector3.zero,
				Below = Vector3.zero,
				Hem = Vector3.zero,
				Side = joint.Around,
			})
		end
	end
	return made
end

local function shade(ground: BasePart, kind: Shade): ProjectedDecal
	local decal = Instance.new("ProjectedDecal")
	decal.Shape = Enum.DecalShape.Ellipse
	decal.Size = Vector3.new(kind.Size.X, kind.Size.Y, SHADE_DEEP)
	decal.Color = Color3.new(0, 0, 0)
	decal.Transparency = kind.Clear
	decal.EdgeFade = 1
	decal.NormalWeight = 0
	-- Ice under a boot mirrors no lamp.
	decal.SurfaceWeight, decal.Roughness = 1, 1
	decal.CFrame = CFrame.new(0, -2.5, 0) * UP
	decal.Parent = ground
	return decal
end

-- What the patches hang from: it goes where the visitor is drawn.
local function ground(model: Model): BasePart
	local part = Instance.new("Part")
	part.Name = "Shade"
	part.Size = Vector3.one
	part.Anchored = true
	part.CanCollide, part.CanQuery, part.CanTouch, part.CastShadow, part.Visible = false, false, false, false, false
	part.Parent = model
	shade(part, UNDER)
	return part
end

-- Hangs one asset from its limb.
local function wear(self: Worn, piece: Piece, limb: BasePart, model: Model)
	for _, mesh in Manifest[piece.Asset] do
		local part = Instance.new(if mesh.Skinned then "SkinnedMeshPart" else "MeshPart") :: MeshPart
		part.Name = `{string.sub(piece.Asset, 7)}-{mesh.Material}`
		part.MeshId = mesh.Mesh
		part.Size = mesh.Size * METRE
		local offset = CFrame.new((mesh.Middle :: Vector3) * METRE - piece.Joint)
		part.CFrame = self.Root.CFrame * CFrame.new(piece.Joint) * offset
		part.Anchored = true
		part.CanCollide, part.CanQuery, part.CanTouch = false, false, false
		Materials.Apply(part, mesh.Material)
		local dye = DYES[`{piece.Asset}/{mesh.Material}`] or DYES[mesh.Material]
		if dye then
			part.Color = dye.Color
			part.EmissiveStrength = dye.Glow
			part.EmissiveTint = dye.Tint or dye.Color
		end
		part.Parent = model
		if mesh.Skinned then
			local skirt = piece.Asset == "queen/visitor-skirt"
			local held = if skirt then self.Hinges else self.Bones
			local bones: { Bone } = {}
			for index, slot in (if skirt then Cloth.SkirtParts else Cloth.Parts)[mesh.Material] do
				local joint: { Name: string, At: Vector3 } = if skirt then Cloth.Hinges[slot] else Cloth.Joints[slot]
				local bone = Instance.new("Bone")
				bone.Name = joint.Name
				bone.InverseBindCFrame = CFrame.new(-joint.At)
				bone.Transform = CFrame.new(joint.At)
				bone.Parent = part
				bones[index] = bone
				table.insert(held, { Bone = bone, Slot = slot })
			end
			(part :: any):SetBones(bones)
			if skirt then
				self.Skirt = part
			else
				self.Cloak = part
			end
		end
		table.insert(self.Carried, { Part = part, Limb = limb, Joint = piece.Joint, Offset = offset })
	end
end

-- The cloak leans away from where it goes, a leg that swings back pushes it, and each row follows the one above it late.
local function swing(self: Worn, root: CFrame, step: number)
	local before = self.Before or root
	self.Before = root
	self.Clock += step
	local moved = root.Position - before.Position
	-- A jump to another place is no walk.
	if step <= 0 or moved.Magnitude > 4 then
		return
	end
	local going = root:VectorToObjectSpace(moved) / step
	local turned = before:VectorToObjectSpace(root.LookVector)
	local turning = math.clamp(math.atan2(-turned.X, -turned.Z) / step, -8, 8)
	local back = { 0, 0 }
	for index, leg in self.Legs do
		back[index] = math.max(self.Root.CFrame:VectorToObjectSpace(-leg.CFrame.UpVector).Z, 0)
	end
	local clock = self.Clock
	local ease = math.min(step, 1 / 20)
	for index, chain in self.Chains do
		-- The turn carries the cloth sideways as well.
		local reach = chain.Reach
		local passing = Vector3.new(going.X + turning * reach.Z, 0, going.Z - turning * reach.X)
		local drag = -passing * 0.020
		-- Cloth pulls away from the body more freely than it slides along it, or the shoulders would come bare.
		local wanted = chain.Out * drag:Dot(chain.Out) * 0.6 + drag * 0.4
		local push = if chain.Side < -0.1 then back[1] elseif chain.Side > 0.1 then back[2] else math.max(back[1] or 0, back[2] or 0) * 0.8
		wanted += Vector3.new(0, 0, (push or 0) * 0.34 * math.max(chain.Out.Z, 0))
		wanted += chain.Out * 0.012 * math.sin(clock * 1.1 + index * 1.7)
		chain.Speed += ((wanted - chain.Lean) * 42 - chain.Speed * 7.5) * ease
		chain.Lean += chain.Speed * ease
		-- It never swings into the body.
		local away = chain.Lean:Dot(chain.Out)
		if away < -0.015 then
			chain.Lean -= chain.Out * (away + 0.015)
			chain.Speed -= chain.Out * math.min(chain.Speed:Dot(chain.Out), 0)
		end
		chain.Below = chain.Below:Lerp(chain.Lean, 1 - math.exp(-11 * step))
		chain.Hem = chain.Hem:Lerp(chain.Below, 1 - math.exp(-9 * step))
	end
end

-- Bones stand where a part is at this tick while the part is drawn between two, so they would run ahead of the rest.
local function behind(part: BasePart?): CFrame
	return if ALONE and part then part.CFrame:Inverse() * part:GetRenderCFrame() else CFrame.identity
end

-- The skirt gives way to the legs at once and falls back slowly.
local function sway(self: Worn, seconds: number)
	local torso = self.Torso
	if torso == nil then
		return
	end
	local left, right = self.Legs[1], self.Legs[2]
	local down: { [number]: Vector3 } = {}
	for side, leg in { [-1] = left, [1] = right } :: { [number]: BasePart? } do
		if leg then
			down[side] = torso.CFrame:VectorToObjectSpace(-leg.CFrame.UpVector)
		end
	end
	local rest = math.exp(-FALLS * seconds)
	local late = behind(self.Skirt)
	local frames: { CFrame } = {}
	for slot, hinge in Cloth.Hinges do
		local out = hinge.Out
		local push = 0
		for side, way in down do
			push = math.max(push, way:Dot(out) * if out.X * side < -0.1 then PUSH_FAR else 1)
		end
		push *= if out.Z > 0.1 then PUSH_BACK else PUSH
		local lean = math.max(push, (self.Leans[slot] or 0) * rest)
		self.Leans[slot] = lean
		frames[slot] = late * CFrame.new(hinge.At) * CFrame.Angles(-out.Z * lean, 0, out.X * lean)
	end
	for _, held in self.Hinges do
		held.Bone.Transform = frames[held.Slot]
	end
end

local function pose(self: Worn)
	local frames: { CFrame } = {}
	local late = behind(self.Cloak)
	for slot, joint in Cloth.Joints do
		if joint.Parent == 0 then
			frames[slot] = late * CFrame.new(joint.At)
			continue
		end
		local chain = self.Chains[(slot - 2) // 3 + 1]
		local lean = if joint.Row == 1 then chain.Lean * 0.25 elseif joint.Row == 2 then chain.Below * 0.6 else chain.Hem * 0.7
		frames[slot] = frames[joint.Parent] * CFrame.new(joint.At - Cloth.Joints[joint.Parent].At) * CFrame.Angles(-lean.Z, 0, lean.X)
	end
	for _, held in self.Bones do
		held.Bone.Transform = frames[held.Slot]
	end
end

-- Where the root of a character is to be drawn in this frame.
local function drawn(character: Instance, self: Worn, seconds: number): CFrame
	local root = self.Root.CFrame
	if ALONE then
		return root
	end
	local me = Players.LocalPlayer :: Player?
	if me and me.Character == character then
		return self.Root:GetRenderCFrame()
	end
	-- Another visitor comes in ticks of the server.
	local before = self.Before
	if before == nil or (before.Position - root.Position).Magnitude > 4 then
		return root
	end
	return before:Lerp(root, 1 - math.exp(-18 * seconds))
end

local function step(seconds: number)
	debug.profilebegin("IceThroneVisitor")
	for character, self in worn do
		if not character:IsDescendantOf(workspace) then
			-- Not there yet, or gone for good.
			if self.Before then
				worn[character] = nil
			end
			continue
		end
		-- The camera fades a body it comes close to, and back in: this one stays unseen.
		for _, part in self.Hidden do
			if part.LocalTransparency ~= 1 then
				part:SetLocalTransparency(1)
			end
		end
		local place = drawn(character, self, seconds)
		swing(self, place, seconds)
		-- A limb stands where the root was when it was last posed, so only its turn is taken.
		for _, held in self.Carried do
			local turn = self.Root.CFrame:ToObjectSpace(held.Limb.CFrame).Rotation
			held.Part.CFrame = place * CFrame.new(held.Joint) * turn * held.Offset
		end
		self.Ground.CFrame = place
		for index, leg in self.Legs do
			local side = if index == 1 then -1 else 1
			local sole = self.Root.CFrame:ToObjectSpace(leg.CFrame):VectorToWorldSpace(SOLE * Vector3.new(-side, 1, 1))
			self.Boots[index].CFrame = CFrame.new(side * 0.5 + sole.X, -2.5, sole.Z) * UP
		end
		pose(self)
		sway(self, seconds)
	end
	debug.profileend()
end

local Visitor = {}

-- Puts the costume on a character. Returns at once; what is not there yet is dressed when it comes.
function Visitor.Dress(character: Instance)
	if worn[character] or character:FindFirstChild("Costume") then
		return
	end
	local model = Instance.new("Model")
	model.Name = "Costume"
	model.Parent = character
	task.spawn(function()
		local root = character:WaitForChild("HumanoidRootPart", PATIENCE) :: BasePart?
		if root == nil then
			model:Destroy()
			return
		end
		local under = ground(model)
		local self: Worn = { Root = root, Hidden = {}, Carried = {}, Legs = {}, Ground = under, Boots = { shade(under, BOOT), shade(under, BOOT) }, Bones = {}, Chains = chains(), Cloak = nil, Skirt = nil, Torso = nil, Leans = {}, Hinges = {}, Before = nil, Clock = 0 }
		worn[character] = self
		for _, name in { "Head", "Torso", "Left Arm", "Right Arm", "Left Leg", "Right Leg" } do
			task.spawn(function()
				local limb = character:WaitForChild(name, PATIENCE) :: BasePart?
				if limb == nil or worn[character] ~= self then
					return
				end
				for _, piece in PIECES do
					if piece.Limb == name then
						wear(self, piece, limb, model)
					end
				end
				if name == "Torso" then
					self.Torso = limb
				elseif name == "Left Leg" then
					self.Legs[1] = limb
				elseif name == "Right Leg" then
					self.Legs[2] = limb
				end
				limb:SetLocalTransparency(1)
				table.insert(self.Hidden, limb)
			end)
		end
		stepping = stepping or RunService.RenderStepped:Connect(step)
	end)
end

return Visitor
