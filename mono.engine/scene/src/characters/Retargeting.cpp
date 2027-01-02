#include "../PropertyTags.hpp"
#include "BakedBytes.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Retargeting.hpp>

#include <array>
#include <string_view>

namespace engine::scene {
	namespace {
		constexpr std::string_view RAW_PROFILE = "atomic-retarget-1:", PACKED_PROFILE = "atomic-retarget-2:";
	}

	bool SetRetargetProfile(ecs::Store &store, ecs::Entity instance, std::span<const std::byte> bytes) {
		return detail::SetBakedBytes<RetargetProfile>(store, instance, bytes);
	}

	void RegisterRetargetingComponents() {
		detail::RegisterBakedBytes<RetargetProfile>("scene.RetargetProfile");
	}

	void RegisterRetargetingClasses(ecs::ClassId instance) {
		const ecs::ClassId profile = ecs::Classes::Register(
			"RetargetProfile", instance, std::array{ecs::Components::Of<RetargetProfile>()}
		);
		ecs::Classes::Computed(
			profile, detail::BakedTextProperty<RetargetProfile, RAW_PROFILE, PACKED_PROFILE>("Profile")
		);
		ecs::Classes::Computed(profile, detail::BakedSizeProperty<RetargetProfile>());
		TagDeclaredProperties(profile, core::Name("Animation"));
		constexpr ecs::PropertyDoc DOCS[] = {
			{"Profile",
			 "Both rigs and the bones that follow each other, for saved games. MatchRigs fills it."},
			{"DataSize", "Bytes in the profile; 0 until MatchRigs has run."},
		};
		ecs::Classes::Document(profile, DOCS);
	}
}
