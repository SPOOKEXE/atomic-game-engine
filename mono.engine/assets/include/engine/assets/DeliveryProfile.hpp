#pragma once

// The kinds of machine an asset can be cooked for, and the names their copies
// have in a manifest.
//
// A variant is an ordinary asset called `@mobile/models/crate.atex`. The plain
// name always exists too, so a manifest without variants, or a profile without
// one, still answers. Only what is seen may vary: a texture, or a generated
// level of detail. Never a base mesh, because collision reads it and every
// machine must agree.
//
// @tier L8 · shared
// @since v0.28

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace engine::assets {

	enum class DeliveryProfile : uint8_t {
		// The plain asset, which any device can use.
		Base,
		// BC block textures at full size.
		Desktop,
		// ASTC block textures at a smaller size, and lighter levels of detail.
		Mobile,
		// Block textures for a headset that a desktop drives.
		Vr,
	};

	// The profiles that have variants, in the order they are written.
	std::span<const DeliveryProfile> VariantProfiles();

	// The lowercase word a flag, a name and a report use.
	std::string_view Describe(DeliveryProfile profile);

	// The profile of that word, or nothing.
	std::optional<DeliveryProfile> DeliveryProfileOf(std::string_view word);

	// The manifest name of `name` for one profile. `Base` answers `name`.
	std::string VariantName(DeliveryProfile profile, std::string_view name);

	// A manifest name taken apart.
	struct VariantParts {
		DeliveryProfile Profile = DeliveryProfile::Base;
		// Points into the name that was given.
		std::string_view Name;
	};

	// What a manifest name says. A name with no known profile in front is a base
	// asset, whatever it starts with.
	VariantParts SplitVariant(std::string_view name);

	// Whether a name is a generated level of detail of a cooked mesh. Those are
	// called `crate.amesh.auto-lod-1-...` by `scene::AutoMeshLodArtifactName`.
	bool IsGeneratedLevel(std::string_view name);

	// Whether a person choosing an asset should see this one: neither a variant
	// nor a generated level, which a client picks by itself.
	bool IsAuthored(std::string_view name);
}
