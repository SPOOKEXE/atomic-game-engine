#include <engine/ecs/EnumTable.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <array>
#include <utility>

namespace engine::world {

	namespace {
		constexpr size_t COUNT = static_cast<size_t>(RenderingProfile::Count);

		constexpr std::array<std::string_view, COUNT> MEMBERS{
			"WorldSetting",
			"Default2D",
			"DefaultOrthographic",
			"DefaultPBR",
			"DefaultPseudo3D",
			"PathTraced",
			"RasterUpscaled",
			"RayTracedPerformance",
			"RayTracedQuality",
		};

		constexpr std::array<std::pair<std::string_view, RenderingProfile>, COUNT - 1> OLD_SPELLINGS{{
			{"Default 2D", RenderingProfile::Default2D},
			{"Default Orthographic", RenderingProfile::DefaultOrthographic},
			{"Default PBR", RenderingProfile::DefaultPBR},
			{"Default Pseudo 3D", RenderingProfile::DefaultPseudo3D},
			{"Path Traced", RenderingProfile::PathTraced},
			{"Raster Upscaled", RenderingProfile::RasterUpscaled},
			{"Ray Traced Performance", RenderingProfile::RayTracedPerformance},
			{"Ray Traced Quality", RenderingProfile::RayTracedQuality},
		}};

		// Every member as a name, made once: `FrameName` is asked for each frame of each world.
		const std::array<core::Name, COUNT> &Members() {
			static const std::array<core::Name, COUNT> names = [] {
				std::array<core::Name, COUNT> made;
				for (size_t index = 0; index < COUNT; index++)
					made[index] = core::Name(MEMBERS[index]);
				return made;
			}();
			return names;
		}
	}

	core::Name RenderingProfileEnum() {
		static const core::Name name("RenderingProfile");
		return name;
	}

	core::Name FrameName(RenderingProfile profile) {
		if (profile == RenderingProfile::WorldSetting || profile >= RenderingProfile::Count) return {};
		return Members()[static_cast<size_t>(profile)];
	}

	core::Name MemberOfFrame(core::Name stored) {
		return stored.IsValid() ? stored : Members().front();
	}

	core::Name FrameOfMember(core::Name member) {
		return member == Members().front() ? core::Name{} : member;
	}

	core::Name FrameNameInFile(std::string_view text) {
		for (const auto &[old, profile] : OLD_SPELLINGS)
			if (text == old) return FrameName(profile);
		return text.empty() ? core::Name{} : FrameOfMember(core::Name(text));
	}

	void RegisterRenderingProfiles() {
		ecs::EnumTable::Register(RenderingProfileEnum().Text(), MEMBERS);
	}

	void OfferFrame(core::Name frame) {
		if (frame.IsValid()) ecs::EnumTable::Register(RenderingProfileEnum().Text(), frame.Text());
	}
}
