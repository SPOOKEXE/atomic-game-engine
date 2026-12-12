#include <engine/core/Hooks.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.core.hooks")
TEST_TIER("fast")

using engine::core::Describe;
using engine::core::HOOK_FAMILY_COUNT;
using engine::core::HookConsumer;
using engine::core::HookFamily;
using engine::core::HookFamilyNamed;
using engine::core::HookMask;
using engine::core::HookSwitch;
using engine::core::IsHookFamilyCompiled;

TEST_CASE("a hook family round trips through its stable name", "[hooks]") {
	for (size_t index = 0; index < HOOK_FAMILY_COUNT; index++) {
		const auto family = static_cast<HookFamily>(index);
		CHECK_FALSE(Describe(family).empty());
		CHECK(HookFamilyNamed(Describe(family)) == family);
	}
	CHECK_FALSE(HookFamilyNamed("shadow").has_value());
	CHECK_FALSE(HookFamilyNamed("").has_value());
}

TEST_CASE("a hook switch enables what any consumer still asks for", "[hooks]") {
	HookSwitch hooks;
	CHECK_FALSE(hooks.Has(HookFamily::Physics));

	hooks.Ask(HookConsumer::Host, HookFamily::Physics);
	hooks.Ask(HookConsumer::Control, {HookFamily::Physics, HookFamily::Replication});
	CHECK(hooks.Has(HookFamily::Physics));
	CHECK(hooks.Has(HookFamily::Replication));
	CHECK_FALSE(hooks.Has(HookFamily::Render));
	CHECK(hooks.AskedBy(HookConsumer::Host) == HookMask(HookFamily::Physics));
	CHECK(hooks.AskedBy(HookConsumer::Control).Without(HookFamily::Physics) == HookFamily::Replication);

	// The client leaves. What only it read goes off, what the host reads stays.
	hooks.Ask(HookConsumer::Control, {});
	CHECK(hooks.Has(HookFamily::Physics));
	CHECK_FALSE(hooks.Has(HookFamily::Replication));
	hooks.Ask(HookConsumer::Host, {});
	CHECK_FALSE(hooks.Has(HookFamily::Physics));

	// A build without the test family cannot switch it on.
	hooks.Ask(HookConsumer::Host, HookFamily::Test);
	CHECK(hooks.Has(HookFamily::Test) == IsHookFamilyCompiled(HookFamily::Test));
}
