--!strict
-- Client half of the shop. Each person sees it in their own language: the one
-- their system asks for until they press the language button.

local LANGUAGES = { "en", "fr", "de", "pl", "ar" }
local PRICE = 1234.5
-- 31 December 2026, in UTC.
local DAY = 1798675200

local LocalizationService = game:GetService("LocalizationService")
local localPlayer = game:GetService("Players").LocalPlayer
if localPlayer == nil then
	return
end
local player = localPlayer :: Player
local playerGui = player:WaitForChild("PlayerGui", 10)
assert(playerGui ~= nil, "PlayerGui did not arrive")
local screen = playerGui:WaitForChild("ShopScreen", 10) :: ScreenGui
assert(screen ~= nil, "ShopScreen did not arrive")

local function find(name: string): any
	local found = screen:FindFirstChild(name, true)
	assert(found ~= nil, name .. " is missing from the shop")
	return found
end

local coins = find("Coins") :: TextLabel
local total = find("Total") :: TextLabel
local sale = find("Sale") :: TextLabel
local nextLanguage = find("Next") :: TextButton

local count = 0
local function refresh()
	coins:SetLocalizedNumberArgument("count", count)
	total:SetLocalizedNumberArgument("amount", count * PRICE)
end
total:SetLocalizedDateArgument("day", DAY)
sale:SetLocalizedNumberArgument("share", 0.25)
refresh()

local function showLanguage()
	nextLanguage.Text = LocalizationService.LocaleId
	-- The same table, asked by a script for this player's language.
	local translator = LocalizationService:GetTranslatorForPlayerAsync(player)
	screen:SetAttribute("Spoken", translator:FormatByKey("shop.coins", { count = count }))
end
LocalizationService:GetPropertyChangedSignal("LocaleId"):Connect(showLanguage)
showLanguage()

local buy = find("Buy") :: TextButton
buy.Activated:Connect(function()
	count += 1
	refresh()
	showLanguage()
end)

nextLanguage.Activated:Connect(function()
	local at = table.find(LANGUAGES, LocalizationService.LocaleId) or 0
	LocalizationService.LocaleId = LANGUAGES[at % #LANGUAGES + 1]
end)
