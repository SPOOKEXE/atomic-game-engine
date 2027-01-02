--!strict
-- A shop screen in five languages. One `LocalizationTable` holds every text:
-- plain labels are translated by what they say, and the labels with a number in
-- them are found by key and filled in for the viewer's locale. The client half
-- switches the language while the game runs.

local BLACK = Color3.new(0, 0, 0)
local WHITE = Color3.new(1, 1, 1)
local SURFACE = Color3.fromRGB(20, 20, 20)

local words = Instance.new("LocalizationTable")
words.Name = "ShopWords"
words.SourceLocaleId = "en"
words:SetEntries({
	{
		Source = "Shop",
		Values = { fr = "Boutique", de = "Laden", pl = "Sklep", ar = "متجر" },
	},
	{
		Source = "Buy a coin",
		Values = { fr = "Acheter une pièce", de = "Münze kaufen", pl = "Kup monetę", ar = "اشتر عملة" },
	},
	{
		Key = "shop.coins",
		Source = "{count, plural, =0 {No coins} one {# coin} other {# coins}}",
		Values = {
			fr = "{count, plural, =0 {Aucune pièce} one {# pièce} other {# pièces}}",
			de = "{count, plural, =0 {Keine Münzen} one {# Münze} other {# Münzen}}",
			pl = "{count, plural, =0 {Brak monet} one {# moneta} few {# monety} many {# monet} other {# monety}}",
			ar = "{count, plural, zero {لا عملات} one {عملة واحدة} two {عملتان} few {# عملات} many {# عملة} other {# عملة}}",
		},
	},
	{
		Key = "shop.total",
		Source = "Total {amount, number} on {day, date}",
		Values = {
			fr = "Total {amount, number} le {day, date}",
			de = "Summe {amount, number} am {day, date}",
			pl = "Razem {amount, number} dnia {day, date}",
			ar = "المجموع {amount, number} في {day, date}",
		},
	},
	{
		-- Polish, German and Arabic are left out, so they show the source.
		Key = "shop.sale",
		Source = "Sale: {share, number, percent} off",
		Values = { fr = "Solde : -{share, number, percent}" },
	},
})
words.Parent = game:GetService("LocalizationService")

local screen = Instance.new("ScreenGui")
screen.Name = "ShopScreen"
screen.IgnoreGuiInset = false

local backdrop = Instance.new("Frame")
backdrop.Name = "Backdrop"
backdrop.Size = UDim2.new(1, 0, 1, 0)
backdrop.BackgroundColor3 = BLACK
backdrop.BorderSizePixel = 0
backdrop.Parent = screen

local function place(item: TextLabel | TextButton, name: string, text: string, y: number)
	item.Name = name
	item.Position = UDim2.new(0, 40, 0, y)
	item.Size = UDim2.new(0, 420, 0, 34)
	item.BorderSizePixel = 0
	item.Text = text
	item.TextColor3 = WHITE
	item.TextSize = 20
	item.TextXAlignment = Enum.TextXAlignment.Left
	item.Parent = backdrop
end

local function label(name: string, text: string, y: number): TextLabel
	local item = Instance.new("TextLabel")
	item.BackgroundTransparency = 1
	place(item, name, text, y)
	return item
end

local function button(name: string, text: string, y: number): TextButton
	local item = Instance.new("TextButton")
	item.BackgroundColor3 = SURFACE
	place(item, name, text, y)
	return item
end

label("Title", "Shop", 40)
label("Coins", "", 90).LocalizationKey = "shop.coins"
label("Total", "", 130).LocalizationKey = "shop.total"
label("Sale", "", 170).LocalizationKey = "shop.sale"
button("Buy", "Buy a coin", 220)
button("Next", "", 264).AutoLocalize = false
-- A person's name is never looked up, even when a table has the word.
label("Seller", "Shop", 320).AutoLocalize = false

local localPlayer = game:GetService("Players").LocalPlayer
if localPlayer then
	screen.Parent = assert(localPlayer:FindFirstChild("PlayerGui"))
else
	screen.Parent = game:GetService("StarterGui")
end
