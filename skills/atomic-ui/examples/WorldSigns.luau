--!strict
-- A sign on a part's face and a name plate over it, with translated text and a
-- label bound to an attribute. Prints what the translator and the binding give.

local LocalizationService = game:GetService("LocalizationService")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local words = Instance.new("LocalizationTable")
words:SetEntries({
	{ Key = "shop.coins", Source = "{count} coins", Values = { fr = "{count} pièces" } },
	{ Key = "shop.title", Source = "Shop", Values = { fr = "Boutique" } },
})
words.Parent = ReplicatedStorage

local post = Instance.new("Part")
post.Name = "Post"
post.Anchored = true
post.Size = Vector3.new(8, 4, 1)
post:SetAttribute("Owner", "Ada")
post.Parent = workspace

local sign = Instance.new("SurfaceGui")
sign.Face = Enum.NormalId.Front
sign.SizingMode = Enum.SurfaceSizingMode.PixelsPerStud
sign.PixelsPerStud = 50
sign.Parent = post
local title = Instance.new("TextLabel")
title.Size = UDim2.fromScale(1, 1)
title.LocalizationKey = "shop.title"
title.Text = "Shop"
title.TextScaled = true
title.Parent = sign

local plate = Instance.new("BillboardGui")
plate.Size = UDim2.fromOffset(160, 40)
plate.StudsOffset = Vector3.new(0, 3, 0)
plate.MaxDistance = 60
plate.Adornee = post
plate.Parent = post
local owner = Instance.new("TextLabel")
owner.Size = UDim2.fromScale(1, 1)
owner.Parent = plate
local binding = Instance.new("UIBinding")
binding.SourcePath = "Workspace/Post"
binding.Attribute = "Owner"
binding.Target = "Text"
binding.Fallback = "nobody"
binding.Parent = owner

local french = LocalizationService:GetTranslatorForLocaleAsync("fr")
print("fr:", french:FormatByKey("shop.title"), french:FormatByKey("shop.coins", { count = 3 }))
task.wait(0.3)
print("binding valid", binding.Valid, "value", binding.Value)
print("sign canvas", title.AbsoluteSize, "label text stays", title.Text)
