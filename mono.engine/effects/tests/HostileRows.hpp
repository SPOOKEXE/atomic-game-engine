#pragma once

// Rows as a file or a server may send them, holding what no script can set.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/ecs/TypeDescriptor.hpp>
#include <engine/effects/Registration.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <initializer_list>
#include <limits>
#include <string_view>
#include <utility>

namespace engine::effects::testing {
	// The row its component's reader makes of what its writer wrote.
	template <class Row> Row ThroughBytes(std::string_view component, const Row &row) {
		const auto &type = ecs::Components::Describe(ecs::Components::Find(core::Name(component)));
		core::ByteWriter bytes;
		type.Write(bytes, &row, 1);
		Row back;
		core::ByteReader reader(bytes.Bytes());
		type.Read(reader, &back, 1);
		CHECK_FALSE(reader.Failed());
		CHECK(reader.Remaining() == 0);
		return back;
	}

	// Checks that a row's reader holds each number to what the property setter allows,
	// so the two cannot come to disagree.
	template <class Row>
	void CheckHeldToSetters(
		std::string_view className,
		std::string_view component,
		std::initializer_list<std::pair<float Row::*, std::string_view>> numbers,
		std::initializer_list<std::pair<int32_t Row::*, std::string_view>> counts = {}
	) {
		RegisterEffectClasses();
		constexpr float INFINITE = std::numeric_limits<float>::infinity();
		for (const float value :
			 {std::numeric_limits<float>::quiet_NaN(), INFINITE, -INFINITE, 1.0e30f, -1.0e30f}) {
			INFO(className << " given " << value);
			const int32_t whole =
				value > 0.0f ? std::numeric_limits<int32_t>::max() : std::numeric_limits<int32_t>::min();
			ecs::Store store("hostile_rows_test");
			const ecs::Entity instance = store.CreateInstance(ecs::Classes::Find(core::Name(className)));
			Row hostile;
			for (const auto &[member, property] : numbers) {
				hostile.*member = value;
				(void)store.SetProperty(instance, core::Name(property), &value, sizeof(value));
			}
			for (const auto &[member, property] : counts) {
				hostile.*member = whole;
				REQUIRE(store.SetProperty(instance, core::Name(property), &whole, sizeof(whole)));
			}
			const Row back = ThroughBytes(component, hostile);
			const Row *held = store.Get<Row>(instance);
			const Row expected = held == nullptr ? Row{} : *held;
			for (const auto &[member, property] : numbers) {
				INFO(property);
				if (std::isinf(value))
					CHECK(std::isfinite(back.*member));
				else
					CHECK(back.*member == expected.*member);
			}
			for (const auto &[member, property] : counts) {
				INFO(property);
				CHECK(back.*member == expected.*member);
			}
		}
	}
}
