#include "DefaultChat.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>

#include <optional>
#include <string>
#include <vector>

namespace client {

	namespace {
		// The window. Built from gui instances in PlayerGui; reads the log
		// through ChatService.MessageReceived and channels from the tree.
		constexpr std::string_view LUAU_SOURCE =
			R"LUAU(-- The engine's default chat window. See mono.client/src/DefaultChat.hpp.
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
-- A replica may hold the player before its gui has arrived.
local playerGui = player:WaitForChild('PlayerGui', 60)
if not playerGui then return end
-- A window from a runtime this world replaced goes first.
local stale = playerGui:FindFirstChild('Chat')
if stale then stale:Destroy() end

local screen = Instance.new('ScreenGui')
screen.Name = 'Chat'
screen.ResetOnSpawn = false
-- Under the game's own interface, so a full-screen menu covers it and takes the
-- clicks and taps that land on it.
screen.DisplayOrder = -100

local window = Instance.new('Frame')
window.Name = 'Window'
window.BackgroundColor3 = Color3.new(0, 0, 0)
window.BackgroundTransparency = 1
window.BorderSizePixel = 0
window.Visible = false
window.Parent = screen

-- Shows and hides the window, in the top bar's strip. Its picture is a speech bubble
-- made of frames, so it needs no image and no font.
local toggle = Instance.new('TextButton')
toggle.Name = 'Toggle'
toggle.Position = UDim2.new(0, 12, 0, 12)
toggle.Size = UDim2.new(0, 36, 0, 36)
toggle.BackgroundColor3 = Color3.new(0, 0, 0)
toggle.BorderSizePixel = 0
toggle.Text = ''
toggle.Parent = screen

local function shape(name, color, x, y, width, height, radius, parent)
	local made = Instance.new('Frame')
	made.Name = name
	made.Position = UDim2.new(0, x, 0, y)
	made.Size = UDim2.new(0, width, 0, height)
	made.BackgroundColor3 = color
	made.BorderSizePixel = 0
	if radius > 0 then
		local corner = Instance.new('UICorner')
		corner.CornerRadius = UDim.new(0, radius)
		corner.Parent = made
	end
	made.Parent = parent
	return made
end
local round = Instance.new('UICorner')
round.CornerRadius = UDim.new(0, 4)
round.Parent = toggle
shape('Tail', Color3.new(1, 1, 1), 12, 19, 7, 7, 0, toggle).Rotation = 45
local bubble = shape('Bubble', Color3.new(1, 1, 1), 8, 9, 20, 14, 4, toggle)
for index = 0, 2 do
	shape('Dot' .. index + 1, Color3.new(0, 0, 0), 4 + index * 5, 6, 2, 2, 0, bubble)
end
-- Shown while the window is hidden and holds a message that came since.
local unread = shape('Unread', Color3.new(1, 0.25, 0.25), 24, 5, 8, 8, 4, toggle)
unread.Visible = false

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

local log = Instance.new('ScrollingFrame')
log.Name = 'Log'
log.Position = UDim2.new(0, 0, 0, LINE_HEIGHT + 4)
log.BackgroundTransparency = 1
log.BorderSizePixel = 0
log.ScrollBarThickness = 4
log.ScrollingDirection = Enum.ScrollingDirection.Y
log.CanvasSize = UDim2.new()
log.AutomaticCanvasSize = Enum.AutomaticSize.Y
log.Parent = window
local logLayout = Instance.new('UIListLayout')
logLayout.SortOrder = Enum.SortOrder.LayoutOrder
logLayout.Parent = log

-- One label per line shown, made as they are first needed. Text is never rich,
-- so a message cannot style itself or look like somebody else's.
local labels = {}
local function labelAt(index)
	local label = labels[index]
	if label then return label end
	label = Instance.new('TextLabel')
	label.Name = 'Line' .. index
	label.LayoutOrder = index
	label.Size = UDim2.new(1, -12, 0, LINE_HEIGHT)
	label.AutomaticSize = Enum.AutomaticSize.Y
	label.BackgroundTransparency = 1
	label.RichText = false
	label.TextWrapped = true
	label.TextStrokeTransparency = 0.5
	label.TextSize = 16
	label.TextXAlignment = Enum.TextXAlignment.Left
	label.Parent = log
	labels[index] = label
	return label
end

local entry = Instance.new('TextBox')
entry.Name = 'Entry'
entry.AnchorPoint = Vector2.new(0, 1)
entry.Position = UDim2.new(0, 0, 1, -4)
entry.Size = UDim2.new(1, 0, 0, LINE_HEIGHT)
entry.BackgroundColor3 = Color3.new(0.1, 0.1, 0.1)
entry.BackgroundTransparency = 0.2
entry.BorderSizePixel = 0
entry.TextColor3 = Color3.new(1, 1, 1)
entry.TextSize = 16
entry.TextXAlignment = Enum.TextXAlignment.Left
entry.ClearTextOnFocus = true
entry.Text = ''
entry.Parent = window

-- The bottom left corner beside a keyboard. On a phone or a tablet that corner is
-- the thumbstick's, so the window is smaller and hangs under the top bar's strip.
local function place()
	local onGlass = UserInputService.TouchEnabled and not UserInputService.KeyboardEnabled
	local room = screen.AbsoluteSize.X
	local lines = onGlass and 4 or VISIBLE_LINES
	local height = (lines + 2) * LINE_HEIGHT + 12
	local width = if room <= 0 then WIDTH else math.min(WIDTH, room - 24, if onGlass then math.max(room * 0.4, 280) else WIDTH)
	window.Size = UDim2.new(0, width, 0, height)
	window.Position = if onGlass then UDim2.new(0, 12, 0, 62) else UDim2.new(0, 12, 1, -height - 72)
	log.Size = UDim2.new(1, 0, 0, lines * LINE_HEIGHT)
	entry.PlaceholderText = if onGlass then 'Tap here to chat' else 'To chat click here or press "/"'
end
screen:GetPropertyChangedSignal('AbsoluteSize'):Connect(place)
UserInputService:GetPropertyChangedSignal('TouchEnabled'):Connect(place)
UserInputService:GetPropertyChangedSignal('KeyboardEnabled'):Connect(place)
place()

-- Every channel's recent lines, and which channel the entry sends to.
local history = {}
local current = 'General'
-- Whether the entry has the keyboard.
local typing = false
-- How many lines have come, in every channel.
local order = 0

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
	local first = math.max(0, #shown - KEPT_LINES)
	for index = 1, math.max(#shown - first, #labels) do
		local line = shown[first + index]
		local label = labelAt(index)
		label.Visible = line ~= nil
		label.Text = line and line.Text or ''
		label.TextColor3 = (line and line.Notice) and Color3.new(0.67, 0.67, 0.67) or Color3.new(1, 1, 1)
	end
	-- Only the entry shows until somebody talks. An empty channel keeps its tabs,
	-- which are the way back out of it.
	local active = order > 0 or typing
	window.BackgroundTransparency = active and 0.6 or 1
	tabs.Visible = active
	log.Visible = active
end

-- Follows the newest line, unless the reader has scrolled up from it.
local following = true
local function bottom() return math.max(0, log.AbsoluteCanvasSize.Y - log.AbsoluteWindowSize.Y) end
local function toNewest()
	following = true
	log.CanvasPosition = Vector2.new(0, bottom())
end
log:GetPropertyChangedSignal('AbsoluteCanvasSize'):Connect(function()
	if following then toNewest() end
end)
log:GetPropertyChangedSignal('CanvasPosition'):Connect(function()
	following = log.CanvasPosition.Y >= bottom() - LINE_HEIGHT
end)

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
			toNewest()
		end)
	end
end

toggle.Activated:Connect(function() window.Visible = not window.Visible end)

-- Tab and "/" show and hide the window too, so the button follows the window.
local function followWindow()
	toggle.BackgroundTransparency = if window.Visible then 0.3 else 0.7
	if window.Visible then unread.Visible = false end
	-- A hidden entry must not keep the keyboard.
	if typing and not window.Visible then entry:ReleaseFocus() end
end
window:GetPropertyChangedSignal('Visible'):Connect(followWindow)
followWindow()

local function menuOpen() return GuiService ~= nil and GuiService.MenuIsOpen end

-- `processed` is true for a key some other text box took.
UserInputService.InputBegan:Connect(function(input, processed)
	if input.KeyCode == Enum.KeyCode.Slash and not processed and not typing and not menuOpen() then
		-- Hidden until the player asks for it.
		window.Visible = true
		entry:CaptureFocus()
	end
end)

entry.Focused:Connect(function()
	if menuOpen() then
		entry:ReleaseFocus()
		return
	end
	typing = true
	toNewest()
	local channel = ChatService:FindFirstChild(current)
	if channel and channel.ReadOnly then
		current = 'General'
		rebuildTabs()
	end
	redraw()
end)

entry.FocusLost:Connect(function(entered)
	local text = entry.Text
	typing = false
	entry.Text = ''
	redraw()
	if not entered or text == '' then return end
	local channel = ChatService:FindFirstChild(current)
	if not channel then return end
	local status = channel:SendAsync(text)
	-- Refused here, so no message will come back to say so.
	if status ~= 'Sending' and status ~= 'Success' and status ~= 'Empty' then
		push(current, 'Not sent (' .. status .. ')', true)
	end
end)

if GuiService then
	GuiService:GetPropertyChangedSignal('MenuIsOpen'):Connect(function()
		if GuiService.MenuIsOpen and typing then entry:ReleaseFocus() end
	end)
end

ChatService.MessageReceived:Connect(function(message)
	if not window.Visible then unread.Visible = true end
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

		// The same window for a JavaScript world, line for line where the two
		// languages allow it.
		constexpr std::string_view JAVASCRIPT_SOURCE =
			R"JS(// The engine's default chat window. See mono.client/src/DefaultChat.hpp.
const Players = game.GetService('Players');
const UserInputService = game.GetService('UserInputService');
const ChatService = game.GetService('ChatService');
// Absent in a world that never installed the gui services.
let GuiService = null;
try { GuiService = game.GetService('GuiService'); } catch (error) { GuiService = null; }

const VISIBLE_LINES = 8;
const KEPT_LINES = 100;
const LINE_HEIGHT = 20;
const WIDTH = 480;

const player = Players.LocalPlayer;
const playerGui = player.FindFirstChild('PlayerGui');
// A window from a runtime this world replaced goes first.
const stale = playerGui.FindFirstChild('Chat');
if (stale) stale.Destroy();

const screen = Instance.new('ScreenGui');
screen.Name = 'Chat';
screen.ResetOnSpawn = false;
// Under the game's own interface, so a full-screen menu covers it and takes the
// clicks and taps that land on it.
screen.DisplayOrder = -100;

const window = Instance.new('Frame');
window.Name = 'Window';
window.BackgroundColor3 = Color3.new(0, 0, 0);
window.BackgroundTransparency = 1;
window.BorderSizePixel = 0;
window.Visible = false;
window.Parent = screen;

// Shows and hides the window, in the top bar's strip. Its picture is a speech bubble
// made of frames, so it needs no image and no font.
const toggle = Instance.new('TextButton');
toggle.Name = 'Toggle';
toggle.Position = UDim2.new(0, 12, 0, 12);
toggle.Size = UDim2.new(0, 36, 0, 36);
toggle.BackgroundColor3 = Color3.new(0, 0, 0);
toggle.BorderSizePixel = 0;
toggle.Text = '';
toggle.Parent = screen;

function shape(name, color, x, y, width, height, radius, parent) {
	const made = Instance.new('Frame');
	made.Name = name;
	made.Position = UDim2.new(0, x, 0, y);
	made.Size = UDim2.new(0, width, 0, height);
	made.BackgroundColor3 = color;
	made.BorderSizePixel = 0;
	if (radius > 0) {
		const corner = Instance.new('UICorner');
		corner.CornerRadius = UDim.new(0, radius);
		corner.Parent = made;
	}
	made.Parent = parent;
	return made;
}
const round = Instance.new('UICorner');
round.CornerRadius = UDim.new(0, 4);
round.Parent = toggle;
shape('Tail', Color3.new(1, 1, 1), 12, 19, 7, 7, 0, toggle).Rotation = 45;
const bubble = shape('Bubble', Color3.new(1, 1, 1), 8, 9, 20, 14, 4, toggle);
for (let index = 0; index < 3; index++) {
	shape('Dot' + (index + 1), Color3.new(0, 0, 0), 4 + index * 5, 6, 2, 2, 0, bubble);
}
// Shown while the window is hidden and holds a message that came since.
const unread = shape('Unread', Color3.new(1, 0.25, 0.25), 24, 5, 8, 8, 4, toggle);
unread.Visible = false;

const tabs = Instance.new('Frame');
tabs.Name = 'Channels';
tabs.Size = UDim2.new(1, 0, 0, LINE_HEIGHT);
tabs.BackgroundTransparency = 1;
tabs.Parent = window;
const tabLayout = Instance.new('UIListLayout');
tabLayout.FillDirection = Enum.FillDirection.Horizontal;
tabLayout.SortOrder = Enum.SortOrder.LayoutOrder;
tabLayout.Padding = UDim.new(0, 4);
tabLayout.Parent = tabs;

const log = Instance.new('ScrollingFrame');
log.Name = 'Log';
log.Position = UDim2.new(0, 0, 0, LINE_HEIGHT + 4);
log.BackgroundTransparency = 1;
log.BorderSizePixel = 0;
log.ScrollBarThickness = 4;
log.ScrollingDirection = Enum.ScrollingDirection.Y;
log.CanvasSize = UDim2.new(0, 0, 0, 0);
log.AutomaticCanvasSize = Enum.AutomaticSize.Y;
log.Parent = window;
const logLayout = Instance.new('UIListLayout');
logLayout.SortOrder = Enum.SortOrder.LayoutOrder;
logLayout.Parent = log;

// One label per line shown, made as they are first needed. Text is never rich,
// so a message cannot style itself or look like somebody else's.
const labels = [];
function labelAt(index) {
	if (labels[index]) return labels[index];
	const label = Instance.new('TextLabel');
	label.Name = 'Line' + (index + 1);
	label.LayoutOrder = index + 1;
	label.Size = UDim2.new(1, -12, 0, LINE_HEIGHT);
	label.AutomaticSize = Enum.AutomaticSize.Y;
	label.BackgroundTransparency = 1;
	label.RichText = false;
	label.TextWrapped = true;
	label.TextStrokeTransparency = 0.5;
	label.TextSize = 16;
	label.TextXAlignment = Enum.TextXAlignment.Left;
	label.Parent = log;
	labels[index] = label;
	return label;
}

const entry = Instance.new('TextBox');
entry.Name = 'Entry';
entry.AnchorPoint = Vector2.new(0, 1);
entry.Position = UDim2.new(0, 0, 1, -4);
entry.Size = UDim2.new(1, 0, 0, LINE_HEIGHT);
entry.BackgroundColor3 = Color3.new(0.1, 0.1, 0.1);
entry.BackgroundTransparency = 0.2;
entry.BorderSizePixel = 0;
entry.TextColor3 = Color3.new(1, 1, 1);
entry.TextSize = 16;
entry.TextXAlignment = Enum.TextXAlignment.Left;
entry.ClearTextOnFocus = true;
entry.Text = '';
entry.Parent = window;

// The bottom left corner beside a keyboard. On a phone or a tablet that corner is
// the thumbstick's, so the window is smaller and hangs under the top bar's strip.
function place() {
	const onGlass = UserInputService.TouchEnabled && !UserInputService.KeyboardEnabled;
	const room = screen.AbsoluteSize.X;
	const lines = onGlass ? 4 : VISIBLE_LINES;
	const height = (lines + 2) * LINE_HEIGHT + 12;
	const width = room <= 0 ? WIDTH : Math.min(WIDTH, room - 24, onGlass ? Math.max(room * 0.4, 280) : WIDTH);
	window.Size = UDim2.new(0, width, 0, height);
	window.Position = onGlass ? UDim2.new(0, 12, 0, 62) : UDim2.new(0, 12, 1, -height - 72);
	log.Size = UDim2.new(1, 0, 0, lines * LINE_HEIGHT);
	entry.PlaceholderText = onGlass ? 'Tap here to chat' : 'To chat click here or press "/"';
}
screen.GetPropertyChangedSignal('AbsoluteSize').Connect(place);
UserInputService.GetPropertyChangedSignal('TouchEnabled').Connect(place);
UserInputService.GetPropertyChangedSignal('KeyboardEnabled').Connect(place);
place();

// Every channel's recent lines, and which channel the entry sends to.
const history = {};
let current = 'General';
// Whether the entry has the keyboard.
let typing = false;
// How many lines have come, in every channel.
let order = 0;

function linesOf(channel) {
	if (!history[channel]) history[channel] = [];
	return history[channel];
}

// The current channel's lines merged with System's, newest last.
function redraw() {
	const shown = linesOf(current).slice();
	if (current !== 'System') shown.push(...linesOf('System'));
	shown.sort((a, b) => a.Order - b.Order);
	const first = Math.max(0, shown.length - KEPT_LINES);
	for (let index = 0; index < Math.max(shown.length - first, labels.length); index++) {
		const line = shown[first + index];
		const label = labelAt(index);
		label.Visible = line !== undefined;
		label.Text = line ? line.Text : '';
		label.TextColor3 = line && line.Notice ? Color3.new(0.67, 0.67, 0.67) : Color3.new(1, 1, 1);
	}
	// Only the entry shows until somebody talks. An empty channel keeps its tabs,
	// which are the way back out of it.
	const active = order > 0 || typing;
	window.BackgroundTransparency = active ? 0.6 : 1;
	tabs.Visible = active;
	log.Visible = active;
}

// Follows the newest line, unless the reader has scrolled up from it.
let following = true;
function bottom() { return Math.max(0, log.AbsoluteCanvasSize.Y - log.AbsoluteWindowSize.Y); }
function toNewest() {
	following = true;
	log.CanvasPosition = Vector2.new(0, bottom());
}
log.GetPropertyChangedSignal('AbsoluteCanvasSize').Connect(() => {
	if (following) toNewest();
});
log.GetPropertyChangedSignal('CanvasPosition').Connect(() => {
	following = log.CanvasPosition.Y >= bottom() - LINE_HEIGHT;
});

function push(channel, text, notice) {
	order += 1;
	const lines = linesOf(channel);
	lines.push({ Text: text, Notice: notice, Order: order });
	if (lines.length > KEPT_LINES) lines.shift();
	redraw();
}

// A channel the local player may switch to: one with their ChatMember row.
function isMine(channel) {
	if (!channel.IsA('ChatChannel')) return false;
	return channel.GetChildren().some((member) => member.IsA('ChatMember') && member.Player && member.Player.Equals(player));
}

function rebuildTabs() {
	for (const child of tabs.GetChildren()) {
		if (child.IsA('TextButton')) child.Destroy();
	}
	const channels = ChatService.GetChildren().filter(isMine);
	if (channels.length < 2) return;
	channels.forEach((channel, index) => {
		const tab = Instance.new('TextButton');
		tab.Name = channel.Name;
		tab.LayoutOrder = index + 1;
		tab.Size = UDim2.new(0, 80, 1, 0);
		tab.BackgroundColor3 = Color3.new(0, 0, 0);
		tab.BackgroundTransparency = channel.Name === current ? 0.3 : 0.7;
		tab.BorderSizePixel = 0;
		tab.TextColor3 = Color3.new(1, 1, 1);
		tab.TextSize = 14;
		tab.Text = channel.Name;
		tab.Parent = tabs;
		tab.Activated.Connect(() => {
			current = channel.Name;
			rebuildTabs();
			redraw();
			toNewest();
		});
	});
}

toggle.Activated.Connect(() => { window.Visible = !window.Visible; });

// Tab and "/" show and hide the window too, so the button follows the window.
function followWindow() {
	toggle.BackgroundTransparency = window.Visible ? 0.3 : 0.7;
	if (window.Visible) unread.Visible = false;
	// A hidden entry must not keep the keyboard.
	if (typing && !window.Visible) entry.ReleaseFocus();
}
window.GetPropertyChangedSignal('Visible').Connect(followWindow);
followWindow();

function menuOpen() { return GuiService !== null && GuiService.MenuIsOpen; }

// `processed` is true for a key some other text box took.
UserInputService.InputBegan.Connect((input, processed) => {
	if (input.KeyCode.Name === 'Slash' && !processed && !typing && !menuOpen()) {
		// Hidden until the player asks for it.
		window.Visible = true;
		entry.CaptureFocus();
	}
});

entry.Focused.Connect(() => {
	if (menuOpen()) {
		entry.ReleaseFocus();
		return;
	}
	typing = true;
	toNewest();
	const channel = ChatService.FindFirstChild(current);
	if (channel && channel.ReadOnly) {
		current = 'General';
		rebuildTabs();
	}
	redraw();
});

entry.FocusLost.Connect((entered) => {
	const text = entry.Text;
	typing = false;
	entry.Text = '';
	redraw();
	if (!entered || text === '') return;
	const channel = ChatService.FindFirstChild(current);
	if (!channel) return;
	const status = channel.SendAsync(text);
	// Refused here, so no message will come back to say so.
	if (status !== 'Sending' && status !== 'Success' && status !== 'Empty') push(current, 'Not sent (' + status + ')', true);
});

if (GuiService) {
	GuiService.GetPropertyChangedSignal('MenuIsOpen').Connect(() => {
		if (GuiService.MenuIsOpen && typing) entry.ReleaseFocus();
	});
}

function lineOf(message) {
	return message.Status === 'Success'
		? message.SenderName + ': ' + message.Text
		: 'Not sent (' + message.Status + '): ' + message.Text;
}

ChatService.MessageReceived.Connect((message) => {
	if (!window.Visible) unread.Visible = true;
	push(message.Channel, lineOf(message), message.Status !== 'Success');
});
ChatService.DescendantAdded.Connect(rebuildTabs);
ChatService.DescendantRemoving.Connect(() => task.defer(rebuildTabs));

for (const message of ChatService.GetRecentMessages()) {
	if (message.Status === 'Success') push(message.Channel, lineOf(message), false);
}
rebuildTabs();
redraw();
screen.Parent = playerGui;
)JS";

		// The cache key each language's program is stored under. Its extension
		// is what `ActiveLanguageOf` reads.
		engine::core::Name SourceKey(engine::script::Language language) {
			return engine::core::Name(
				language == engine::script::Language::JavaScript ? "engine/DefaultChat.js"
																 : "engine/DefaultChat.luau"
			);
		}
	}

	std::string_view DefaultChatSource(engine::script::Language language) {
		return language == engine::script::Language::JavaScript ? JAVASCRIPT_SOURCE : LUAU_SOURCE;
	}

	engine::script::Language DefaultChatLanguage(engine::ecs::Store &store) {
		for (const engine::ecs::Entity script : engine::script::ClientScriptsIn(store)) {
			if (!IsDefaultChat(store, script) && engine::script::ActiveSourceOf(store, script).IsValid() &&
				engine::script::ActiveLanguageOf(store, script) == engine::script::Language::JavaScript)
				return engine::script::Language::JavaScript;
		}
		return engine::script::Language::Luau;
	}

	bool IsDefaultChat(const engine::ecs::Store &store, engine::ecs::Entity instance) {
		return instance != engine::ecs::NULL_ENTITY && store.Alive(instance) &&
			   store.Has<engine::ecs::ClientLocal>(instance) &&
			   store.InstanceNameOf(instance) == engine::core::Name(DEFAULT_CHAT_NAME) &&
			   store.IsA(instance, engine::script::LocalScriptClass());
	}

	engine::ecs::Entity InstallDefaultChat(engine::ecs::Store &store, engine::script::Language language) {
		const engine::ecs::Entity first = engine::scene::ServiceOf(
			store, engine::ecs::Classes::Find(engine::core::Name("ReplicatedFirst"))
		);
		if (first == engine::ecs::NULL_ENTITY) return engine::ecs::NULL_ENTITY;
		RemoveDefaultChat(store, language);
		engine::ecs::Entity existing = engine::ecs::NULL_ENTITY;
		store.EachChild(first, [&](engine::ecs::Entity child) {
			if (IsDefaultChat(store, child)) existing = child;
		});
		if (existing != engine::ecs::NULL_ENTITY) return existing;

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
		// The program lives in this world's cache, which a replica never
		// receives from its authority, so nothing overwrites it.
		if (store.Resource<engine::script::SourceCache>() == nullptr)
			store.SetResource(engine::script::SourceCache{});
		const engine::core::Name key = SourceKey(language);
		store.ResourceMutable<engine::script::SourceCache>()->Set(key, DefaultChatSource(language));
		engine::script::SetSourcePath(store, script, key);
		if (!store.SetParent(script, first)) {
			store.DestroyInstance(script);
			return engine::ecs::NULL_ENTITY;
		}
		return script;
	}

	void RemoveDefaultChat(engine::ecs::Store &store, std::optional<engine::script::Language> keep) {
		std::vector<engine::ecs::Entity> found;
		store.Each<const engine::ecs::ClientLocal>([&](engine::ecs::Entity instance,
													   const engine::ecs::ClientLocal &) {
			if (IsDefaultChat(store, instance) &&
				(!keep || engine::script::ActiveLanguageOf(store, instance) != *keep))
				found.push_back(instance);
		});
		for (const engine::ecs::Entity instance : found)
			store.DestroyInstance(instance);
	}
}
