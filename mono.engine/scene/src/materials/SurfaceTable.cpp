#include <engine/scene/materials/SurfaceTable.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::scene {

	namespace {
		constexpr std::array<std::string_view, COMBINE_MODE_COUNT> COMBINE_MODES{
			"GeometricMean", "Average", "Minimum", "Maximum", "Multiply"
		};

		bool Within(float value, float maximum) {
			return std::isfinite(value) && value >= 0.0f && value <= maximum;
		}

		bool SamePair(const ContactRule &rule, ContactMatch match, core::Name first, core::Name second) {
			return rule.Match == match && ((rule.First == first && rule.Second == second) ||
										   (rule.First == second && rule.Second == first));
		}
	}

	std::string_view Describe(CombineMode mode) {
		const auto index = static_cast<size_t>(mode);
		return index < COMBINE_MODES.size() ? COMBINE_MODES[index] : std::string_view{};
	}

	std::optional<CombineMode> CombineModeNamed(std::string_view name) {
		const auto found = std::find(COMBINE_MODES.begin(), COMBINE_MODES.end(), name);
		if (found == COMBINE_MODES.end()) return std::nullopt;
		return static_cast<CombineMode>(found - COMBINE_MODES.begin());
	}

	bool Valid(const SurfaceProperties &properties) {
		const core::Vector3 &velocity = properties.SurfaceVelocity;
		const auto known = [](const CombineRule &rule) {
			return static_cast<uint8_t>(rule.Mode) < COMBINE_MODE_COUNT;
		};
		return Within(properties.Friction, MAXIMUM_FRICTION) &&
			   Within(properties.StaticFriction.value_or(0.0f), MAXIMUM_FRICTION) &&
			   Within(properties.Restitution, 1.0f) &&
			   Within(properties.RollingResistance, MAXIMUM_ROLLING_RESISTANCE) &&
			   Within(velocity.Magnitude(), MAXIMUM_SURFACE_SPEED) && known(properties.FrictionCombine) &&
			   known(properties.RestitutionCombine) && known(properties.RollingCombine);
	}

	bool Valid(const ContactRule &rule) {
		return rule.Second.IsValid() && static_cast<uint8_t>(rule.Match) <= 1 &&
			   Within(rule.Friction.value_or(0.0f), MAXIMUM_FRICTION) &&
			   Within(rule.Restitution.value_or(0.0f), 1.0f) && !(rule.OneWay && rule.First == rule.Second);
	}

	bool SurfaceTable::Set(core::Name material, const SurfaceProperties &properties) {
		if (!material.IsValid() || !Valid(properties)) return false;
		for (SurfaceRow &row : Rows) {
			if (row.Material == material) {
				row.Properties = properties;
				return true;
			}
		}
		if (Rows.size() >= MAXIMUM_ROWS) return false;
		Rows.push_back(SurfaceRow{material, properties});
		return true;
	}

	bool SurfaceTable::Remove(core::Name material) {
		return std::erase_if(Rows, [&](const SurfaceRow &row) { return row.Material == material; }) != 0;
	}

	const SurfaceProperties *SurfaceTable::Find(core::Name material) const {
		// An invalid name matching an invalid row would make "no material set"
		// resolve to whatever was registered first without one, which is the
		// silent default this table exists to refuse.
		if (!material.IsValid()) {
			return nullptr;
		}

		for (const SurfaceRow &row : Rows) {
			if (row.Material == material) {
				return &row.Properties;
			}
		}
		return nullptr;
	}

	bool SurfaceTable::SetRule(const ContactRule &rule) {
		if (!Valid(rule)) return false;
		for (ContactRule &existing : Rules) {
			if (SamePair(existing, rule.Match, rule.First, rule.Second)) {
				existing = rule;
				return true;
			}
		}
		if (Rules.size() >= MAXIMUM_RULES) return false;
		Rules.push_back(rule);
		return true;
	}

	bool SurfaceTable::RemoveRule(ContactMatch match, core::Name first, core::Name second) {
		return std::erase_if(Rules, [&](const ContactRule &rule) {
				   return SamePair(rule, match, first, second);
			   }) != 0;
	}
}
