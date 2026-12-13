#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/LocalizationService.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.localization_service")

using namespace engine;

namespace {
	std::string HeardLocale(const ecs::Store &store, const char *name) {
		ecs::AttributeValue value;
		const ecs::Entity holder = store.FindFirstChild(scene::WorkspaceOf(store), name);
		if (!ecs::GetAttribute(store, holder, core::Name(name), value)) return {};
		return value.String;
	}

	constexpr const char *SERVER_LUAU = R"(
local service = game:GetService('LocalizationService')
local words = Instance.new('LocalizationTable')
words.Parent = service
words:SetEntries({
	{ Key = 'greet', Source = 'Hello, {name}', Values = { fr = 'Bonjour, {name}', ['pt-br'] = 'Ola, {name}' } },
	{ Key = 'coins', Source = '{n, plural, one {# coin} other {# coins}}', Values = { fr = '{n, plural, one {# piece} other {# pieces}}' } },
	{ Source = 'Play', Context = 'menu', Values = { fr = 'Jouer' } },
})
local entries = words:GetEntries()
assert(#entries == 3 and entries[1].Values['pt-BR'] == 'Ola, {name}' and entries[3].Context == 'menu')
assert(#service:GetTableEntries() == 3 and #service:GetTableEntries(words) == 3)

local french = service:GetTranslatorForLocaleAsync('fr_CA')
assert(french.LocaleId == 'fr-CA' and french:IsA('Translator'))
assert(french == service:GetTranslatorForLocaleAsync('fr-ca'), 'one translator for a locale')
local greeting = french:FormatByKey('greet', { name = 'Ana' })
assert(greeting == 'Bonjour, Ana', greeting)
assert(french:FormatByKey('coins', { n = 1 }) == '1 piece')
assert(french:FormatByKey('coins', { n = 2 }) == '2 pieces')
assert(french:Translate(nil, 'Play') == 'Jouer')
assert(french:Translate(workspace, 'Nobody translated this') == 'Nobody translated this')
assert(service:GetTranslatorForLocaleAsync('de'):FormatByKey('greet', { name = 'Ana' }) == 'Hello, Ana')

local alice = game:GetService('Players'):FindFirstChild('alice')
assert(alice.LocaleId == 'fr')
assert(service:GetTranslatorForPlayerAsync(alice).LocaleId == 'fr')

words:SetEntry({ Source = 'Play', Values = { de = 'Spielen' } })
assert(french:Translate(nil, 'Play') == 'Play', 'an entry is replaced whole')
words:SetEntryValue('', 'Play', '', 'fr', 'Lancer')
assert(french:Translate(nil, 'Play') == 'Lancer')
words:SetEntryValue('quit', 'Quit', '', 'fr', 'Quitter')
words:SetEntryKey('quit', '', '', 'menu.quit')
assert(french:FormatByKey('menu.quit') == 'Quitter')
words:RemoveEntryValue('menu.quit', '', '', 'fr')
assert(french:FormatByKey('menu.quit') == 'Quit')
words:RemoveEntry('menu.quit')
words:RemoveTargetLocale('pt-BR')
assert(#words:GetEntries() == 3)

local function refused(call, reason)
	local ok, why = pcall(call)
	assert(not ok and string.find(tostring(why), reason, 1, true), tostring(why))
end
refused(function() french:FormatByKey('missing') end, 'missing')
refused(function() french:FormatByKey('greet', { name = true }) end, 'name')
refused(function() service:GetTranslatorForLocaleAsync('not a locale') end, 'locale')
refused(function() service:GetTranslatorForPlayerAsync(workspace) end, 'Player')
refused(function() words:SetEntries({ { Key = 'a' }, { Key = 'a' } }) end, 'SetEntries')
refused(function() words:SetEntry({ Key = 'a', Values = { ['no locale'] = 'x' } }) end, 'no locale')
refused(function() workspace:GetEntries() end, 'LocalizationTable')
refused(function() Instance.new('Translator') end, '')
assert(#words:GetEntries() == 3, 'a refused change leaves the table')
)";

	constexpr const char *SERVER_JAVASCRIPT = R"(
const check = (value, why) => { if (!value) throw new Error(why); };
const service = game.GetService('LocalizationService');
const words = Instance.new('LocalizationTable');
words.Parent = service;
words.SetEntries([
	{ Key: 'greet', Source: 'Hello, {name}', Values: { fr: 'Bonjour, {name}', 'pt-br': 'Ola, {name}' } },
	{ Key: 'coins', Source: '{n, plural, one {# coin} other {# coins}}', Values: { fr: '{n, plural, one {# piece} other {# pieces}}' } },
	{ Source: 'Play', Context: 'menu', Values: { fr: 'Jouer' } },
]);
const entries = words.GetEntries();
check(entries.length === 3 && entries[0].Values['pt-BR'] === 'Ola, {name}' && entries[2].Context === 'menu', 'entries');
check(service.GetTableEntries().length === 3 && service.GetTableEntries(words).length === 3, 'table entries');

const french = service.GetTranslatorForLocaleAsync('fr_CA');
check(french.LocaleId === 'fr-CA' && french.IsA('Translator'), 'translator');
check(french.FormatByKey('greet', { name: 'Ana' }) === 'Bonjour, Ana', 'name');
check(french.FormatByKey('coins', { n: 1 }) === '1 piece', 'one');
check(french.FormatByKey('coins', { n: 2 }) === '2 pieces', 'other');
check(french.Translate(null, 'Play') === 'Jouer', 'source');

const alice = game.GetService('Players').FindFirstChild('alice');
check(alice.LocaleId === 'fr' && service.GetTranslatorForPlayerAsync(alice).LocaleId === 'fr', 'player');

words.SetEntry({ Source: 'Play', Values: { de: 'Spielen' } });
check(french.Translate(null, 'Play') === 'Play', 'replaced');
words.SetEntryValue(null, 'Play', null, 'fr', 'Lancer');
check(french.Translate(null, 'Play') === 'Lancer', 'value');
words.SetEntryValue('quit', 'Quit', null, 'fr', 'Quitter');
words.SetEntryKey('quit', null, null, 'menu.quit');
check(french.FormatByKey('menu.quit') === 'Quitter', 'key');
words.RemoveEntryValue('menu.quit', null, null, 'fr');
check(french.FormatByKey('menu.quit') === 'Quit', 'value removed');
words.RemoveEntry('menu.quit');
words.RemoveTargetLocale('pt-BR');
check(words.GetEntries().length === 3, 'removed');

let refused = 0;
for (const call of [
	() => french.FormatByKey('missing'),
	() => french.FormatByKey('greet', { name: true }),
	() => service.GetTranslatorForLocaleAsync('not a locale'),
	() => service.GetTranslatorForPlayerAsync(workspace),
	() => words.SetEntries([{ Key: 'a' }, { Key: 'a' }]),
	() => workspace.GetEntries(),
]) {
	try { call(); } catch (error) { refused++; }
}
check(refused === 6, `refused ${refused}`);
)";
}

TEST_CASE("a server script edits tables and translates in both languages", "[script][localization]") {
	scene::RegisterSceneClasses();
	(void)script::ScriptClass();
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		ecs::Store store("script.localization.server");
		scene::InstallServices(store);
		const ecs::Entity alice = scene::AddPlayer(store, "alice", false, 7);
		REQUIRE(scene::SetPlayerLocale(store, alice, "FR"));
		const auto runtime = script::MakeRuntime(store, language);
		const bool ran =
			runtime->Run(language == script::Language::Luau ? SERVER_LUAU : SERVER_JAVASCRIPT, "words");
		INFO(runtime->LastError());
		CHECK(ran);
	}
}

TEST_CASE("a client script sets the viewer's locale and hears the change", "[script][localization]") {
	scene::RegisterSceneClasses();
	(void)script::ScriptClass();
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		ecs::Store store("script.localization.client");
		scene::InstallServices(store);
		scene::InstallLocalizationViewer(store, "de-AT");
		scene::AddPlayer(store, "alice", true, 7);
		script::RuntimeLimits limits;
		limits.Role = script::HostRole::OfClient();
		const auto runtime = script::MakeRuntime(store, language, limits);
		const bool ran = runtime->Run(
			language == script::Language::Luau ? R"(
local service = game:GetService('LocalizationService')
local player = game:GetService('Players').LocalPlayer
assert(service.LocaleId == 'de-AT' and service.SystemLocaleId == 'de-AT')
assert(service:GetTranslatorForPlayerAsync(player).LocaleId == 'de-AT')
local heard = Instance.new('Folder')
heard.Name = 'Heard'
heard.Parent = workspace
service:GetPropertyChangedSignal('LocaleId'):Connect(function()
	heard:SetAttribute('Heard', service.LocaleId .. ' ' .. service:GetTranslatorForPlayerAsync(player).LocaleId)
end)
service.LocaleId = 'fr_ca'
assert(service.LocaleId == 'fr-CA')
pcall(function() service.LocaleId = '../../etc' end)
assert(service.LocaleId == 'fr-CA')
assert(not pcall(function() service.SystemLocaleId = 'fr' end))
)"
											   : R"(
const service = game.GetService('LocalizationService');
const player = game.GetService('Players').LocalPlayer;
if (service.LocaleId !== 'de-AT' || service.SystemLocaleId !== 'de-AT') throw new Error('start');
const heard = Instance.new('Folder');
heard.Name = 'Heard';
heard.Parent = workspace;
service.GetPropertyChangedSignal('LocaleId').Connect(() => {
	heard.SetAttribute('Heard', `${service.LocaleId} ${service.GetTranslatorForPlayerAsync(player).LocaleId}`);
});
service.LocaleId = 'fr_ca';
if (service.LocaleId !== 'fr-CA') throw new Error('set');
try { service.LocaleId = '../../etc'; } catch (error) {}
if (service.LocaleId !== 'fr-CA') throw new Error('refused');
)",
			"viewer"
		);
		INFO(runtime->LastError());
		REQUIRE(ran);
		store.FlushSignals();
		const bool stepped = runtime->Heartbeat(1.0f / 60.0f);
		INFO(runtime->LastError());
		CHECK(stepped);
		CHECK(HeardLocale(store, "Heard") == "fr-CA fr-CA");
	}
}
