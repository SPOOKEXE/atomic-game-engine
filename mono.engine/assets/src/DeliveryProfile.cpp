#include <engine/assets/DeliveryProfile.hpp>

namespace engine::assets {

	namespace {
		constexpr DeliveryProfile VARIANTS[] = {
			DeliveryProfile::Desktop,
			DeliveryProfile::Mobile,
			DeliveryProfile::Vr,
		};
	}

	std::span<const DeliveryProfile> VariantProfiles() {
		return VARIANTS;
	}

	std::string_view Describe(DeliveryProfile profile) {
		switch (profile) {
		case DeliveryProfile::Desktop:
			return "desktop";
		case DeliveryProfile::Mobile:
			return "mobile";
		case DeliveryProfile::Vr:
			return "vr";
		case DeliveryProfile::Base:
			break;
		}
		return "base";
	}

	std::optional<DeliveryProfile> DeliveryProfileOf(std::string_view word) {
		if (word == Describe(DeliveryProfile::Base)) return DeliveryProfile::Base;
		for (const DeliveryProfile profile : VARIANTS)
			if (word == Describe(profile)) return profile;
		return std::nullopt;
	}

	std::string VariantName(DeliveryProfile profile, std::string_view name) {
		if (profile == DeliveryProfile::Base) return std::string(name);
		std::string out("@");
		out += Describe(profile);
		out += '/';
		out += name;
		return out;
	}

	VariantParts SplitVariant(std::string_view name) {
		if (!name.starts_with('@')) return {DeliveryProfile::Base, name};
		const size_t slash = name.find('/');
		if (slash == std::string_view::npos || slash + 1 == name.size()) return {DeliveryProfile::Base, name};
		const std::string_view word = name.substr(1, slash - 1);
		for (const DeliveryProfile profile : VARIANTS)
			if (word == Describe(profile)) return {profile, name.substr(slash + 1)};
		return {DeliveryProfile::Base, name};
	}

	bool IsGeneratedLevel(std::string_view name) {
		return name.find(".amesh.auto-lod-") != std::string_view::npos;
	}

	bool IsAuthored(std::string_view name) {
		return SplitVariant(name).Profile == DeliveryProfile::Base && !IsGeneratedLevel(name);
	}
}
