#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>

#include <client/DefaultChat.hpp>
#include <string>
#include <vector>

namespace client {

	namespace {
		// The window. Built from gui instances in PlayerGui; reads the log
		// through ChatService.MessageReceived and channels from the tree.
		constexpr std::string_view SOURCE =
			R"LUAU(-- The engine's default chat window. See client/DefaultChat.hpp.
local Players = game:GetService('Players')
local UserInputService = game:GetService('UserInputService')
-- Absent in a world that never installed the gui services.
local hasGuiService, GuiService = pcall(game.GetService, game, 'GuiService')
if not hasGuiService then GuiService = nil end
local ChatService = game:GetService('ChatService')

local VISIBLE_LINES = 8
local KEPT_LINES = 100
local LINE_HEIGHT = 20
local WIDTH = 480

local player = Players.LocalPlayer
while not player do
	task.wait()
	player = Players.LocalPlayer
end
local playerGui = player:WaitForChild('PlayerGui')

local screen = Instance.new('ScreenGui')
screen.Name = 'Chat'
screen.ResetOnSpawn = false
screen.DisplayOrder = 100

local window = Instance.new('Frame')
window.Name = 'Window'
window.Position = UDim2.new(0, 12, 1, -(VISIBLE_LINES + 2) * LINE_HEIGHT - 84)
window.Size = UDim2.new(0, WIDTH, 0, (VISIBLE_LINES + 2) * LINE_HEIGHT + 12)
window.BackgroundColor3 = Color3.new(0, 0, 0)
window.BackgroundTransparency = 1
window.BorderSizePixel = 0
window.Parent = screen

local tabs = Instance.new('Frame')
tabs.Name = 'Channels'
tabs.Size = UDim2.new(1, 0, 0, LINE_HEIGHT)
tabs.BackgroundTransparency = 1
tabs.Parent = window
local tabLayout = Instance.new('UIListLayout')
tabLayout.FillDirection = Enum.FillDirection.Horizontal
tabLayout.SortOrder = Enum.SortOrder.LayoutOrder
tabLayout.Padding = UDim.new(0, 4)
tabLayout.Parent = tabs

local log = Instance.new('Frame')
log.Name = 'Log'
log.Position = UDim2.new(0, 0, 0, LINE_HEIGHT + 4)
log.Size = UDim2.new(1, 0, 0, VISIBLE_LINES * LINE_HEIGHT)
log.BackgroundTransparency = 1
log.Parent = window

local labels = {}
for index = 1, VISIBLE_LINES do
	local label = Instance.new('TextLabel')
	label.Name = 'Line' .. index
	label.Position = UDim2.new(0, 6, 0, (index - 1) * LINE_HEIGHT)
	label.Size = UDim2.new(1, -12, 0, LINE_HEIGHT)
	label.BackgroundTransparency = 1
	label.TextColor3 = Color3.new(1, 1, 1)
	label.TextStrokeTransparency = 0.5
	label.TextSize = 16
	label.TextXAlignment = Enum.TextXAlignment.Left
	label.Text = ''
	label.Parent = log
	labels[index] = label
end

local entry = Instance.new('TextBox')
entry.Name = 'Entry'
entry.Position = UDim2.new(0, 0, 0, (VISIBLE_LINES + 1) * LINE_HEIGHT + 8)
entry.Size = UDim2.new(1, 0, 0, LINE_HEIGHT)
entry.BackgroundColor3 = Color3.new(0.1, 0.1, 0.1)
entry.BackgroundTransparency = 0.2
entry.BorderSizePixel = 0
entry.TextColor3 = Color3.new(1, 1, 1)
entry.TextSize = 16
entry.TextXAlignment = Enum.TextXAlignment.Left
entry.ClearTextOnFocus = true
entry.PlaceholderText = 'To chat click here or press "/"'
entry.Text = ''
entry.Visible = false
entry.Parent = window

-- Every channel's recent lines, and which channel the entry sends to.
local history = {}
local current = 'General'

local function linesOf(channel)
	local lines = history[channel]
	if not lines then
		lines = {}
		history[channel] = lines
	end
	return lines
end

-- The current channel's lines merged with System's, newest last.
local function redraw()
	local shown = {}
	for _, line in ipairs(linesOf(current)) do table.insert(shown, line) end
	if current ~= 'System' then
		for _, line in ipairs(linesOf('System')) do table.insert(shown, line) end
	end
	table.sort(shown, function(a, b) return a.Order < b.Order end)
	local first = math.max(1, #shown - VISIBLE_LINES + 1)
	for index = 1, VISIBLE_LINES do
		local line = shown[first + index - 1]
		labels[index].Text = line and line.Text or ''
		labels[index].TextColor3 = (line and line.Notice) and Color3.new(0.67, 0.67, 0.67) or Color3.new(1, 1, 1)
	end
	window.BackgroundTransparency = (#shown > 0 or entry.Visible) and 0.6 or 1
end

local order = 0
local function push(channel, text, notice)
	order += 1
	local lines = linesOf(channel)
	table.insert(lines, { Text = text, Notice = notice, Order = order })
	if #lines > KEPT_LINES then table.remove(lines, 1) end
	redraw()
end

-- A channel the local player may switch to: one with their ChatMember row.
local function isMine(channel)
	if not channel:IsA('ChatChannel') then return false end
	for _, member in ipairs(channel:GetChildren()) do
		if member:IsA('ChatMember') and member.Player == player then return true end
	end
	return false
end

local function rebuildTabs()
	for _, child in ipairs(tabs:GetChildren()) do
		if child:IsA('TextButton') then child:Destroy() end
	end
	local channels = {}
	for _, channel in ipairs(ChatService:GetChildren()) do
		if isMine(channel) then table.insert(channels, channel) end
	end
	if #channels < 2 then return end
	for index, channel in ipairs(channels) do
		local tab = Instance.new('TextButton')
		tab.Name = channel.Name
		tab.LayoutOrder = index
		tab.Size = UDim2.new(0, 80, 1, 0)
		tab.BackgroundColor3 = Color3.new(0, 0, 0)
		tab.BackgroundTransparency = channel.Name == current and 0.3 or 0.7
		tab.BorderSizePixel = 0
		tab.TextColor3 = Color3.new(1, 1, 1)
		tab.TextSize = 14
		tab.Text = channel.Name
		tab.Parent = tabs
		tab.Activated:Connect(function()
			current = channel.Name
			rebuildTabs()
			redraw()
		end)
	end
end

local function open()
	if GuiService and GuiService.MenuIsOpen then return end
	local channel = ChatService:FindFirstChild(current)
	if channel and channel.ReadOnly then current = 'General' end
	entry.Visible = true
	entry:CaptureFocus()
	redraw()
end

local function close()
	if entry.Visible then
		entry.Visible = false
		entry:ReleaseFocus()
		entry.Text = ''
		redraw()
	end
end

UserInputService.InputBegan:Connect(function(input)
	if input.KeyCode == Enum.KeyCode.Slash and not entry.Visible then open() end
end)

entry.FocusLost:Connect(function(entered)
	local text = entry.Text
	close()
	if not entered or text == '' then return end
	local channel = ChatService:FindFirstChild(current)
	if channel then channel:SendAsync(text) end
end)

if GuiService then
	GuiService:GetPropertyChangedSignal('MenuIsOpen'):Connect(function()
		if GuiService.MenuIsOpen then close() end
	end)
end

ChatService.MessageReceived:Connect(function(message)
	if message.Status == 'Success' then
		push(message.Channel, message.SenderName .. ': ' .. message.Text, false)
	else
		push(message.Channel, 'Not sent (' .. message.Status .. '): ' .. message.Text, true)
	end
end)

ChatService.DescendantAdded:Connect(rebuildTabs)
ChatService.DescendantRemoving:Connect(function() task.defer(rebuildTabs) end)

for _, message in ipairs(ChatService:GetRecentMessages()) do
	if message.Status == 'Success' then
		push(message.Channel, message.SenderName .. ': ' .. message.Text, false)
	end
end
rebuildTabs()
redraw()
screen.Parent = playerGui
)LUAU";

		bool IsLuauScript(const engine::ecs::Store &store, engine::ecs::Entity instance) {
			return engine::script::ActiveLanguageOf(store, instance) == engine::script::Language::Luau;
		}
	}

	std::string_view DefaultChatSource() {
		return SOURCE;
	}

	bool IsDefaultChat(const engine::ecs::Store &store, engine::ecs::Entity instance) {
		return instance != engine::ecs::NULL_ENTITY && store.Alive(instance) &&
			   store.Has<engine::ecs::ClientLocal>(instance) &&
			   store.InstanceNameOf(instance) == engine::core::Name(DEFAULT_CHAT_NAME) &&
			   store.IsA(instance, engine::script::LocalScriptClass());
	}

	engine::ecs::Entity InstallDefaultChat(engine::ecs::Store &store) {
		const engine::ecs::Entity first = engine::scene::ServiceOf(
			store, engine::ecs::Classes::Find(engine::core::Name("ReplicatedFirst"))
		);
		if (first == engine::ecs::NULL_ENTITY) return engine::ecs::NULL_ENTITY;
		engine::ecs::Entity existing = engine::ecs::NULL_ENTITY;
		store.EachChild(first, [&](engine::ecs::Entity child) {
			if (IsDefaultChat(store, child)) existing = child;
		});
		if (existing != engine::ecs::NULL_ENTITY) return existing;

		// One world runs one language, so a JavaScript game keeps its own.
		for (const engine::ecs::Entity script : engine::script::ClientScriptsIn(store)) {
			if (engine::script::ActiveSourceOf(store, script).IsValid() && !IsLuauScript(store, script))
				return engine::ecs::NULL_ENTITY;
		}

		const engine::ecs::Entity script = engine::script::MakeScript(
			store,
			"",
			DEFAULT_CHAT_NAME,
			true,
			store.AdoptOnly() ? engine::script::InstanceRange::Predicted
							  : engine::script::InstanceRange::Authoritative
		);
		if (script == engine::ecs::NULL_ENTITY) return script;
		store.Set(script, engine::ecs::ClientLocal{});
		std::string error;
		if (!engine::script::WriteScriptSourceText(store, script, SOURCE, error) ||
			!store.SetParent(script, first)) {
			store.DestroyInstance(script);
			return engine::ecs::NULL_ENTITY;
		}
		return script;
	}

	void RemoveDefaultChat(engine::ecs::Store &store) {
		std::vector<engine::ecs::Entity> found;
		store.Each<const engine::ecs::ClientLocal>([&](engine::ecs::Entity instance,
													   const engine::ecs::ClientLocal &) {
			if (IsDefaultChat(store, instance)) found.push_back(instance);
		});
		for (const engine::ecs::Entity instance : found)
			store.DestroyInstance(instance);
	}
}
