// See `DeviceGroup.hpp`.

#include "DeviceGroup.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <utility>

namespace engine::deform::detail {
	namespace {
		// A colour is a pass on the device, so a sheet needing more is slow there.
		constexpr uint32_t MOST_COLOURS = 32;
		constexpr uint32_t NO_ANCHOR = ~0u;

		uint64_t Fold(uint64_t hash, uint64_t value) {
			return (hash ^ value) * 1099511628211ull;
		}

		// Everything a shape holds but where its particles are. Links share
		// their settings a lattice at a time, so this is one pass over them.
		uint64_t ShapeSignature(const ParticleSystem &system) {
			uint64_t hash = 1469598103934665603ull;
			hash = Fold(hash, system.Count());
			for (const std::vector<Link> *links : {&system.Links, &system.Tethers})
				for (const Link &link : *links) {
					hash = Fold(hash, (uint64_t(link.A) << 32) | link.B);
					hash = Fold(
						hash,
						(uint64_t(std::bit_cast<uint32_t>(link.Rest)) << 32) |
							std::bit_cast<uint32_t>(link.Compliance)
					);
				}
			for (const uint8_t collides : system.Collides)
				hash = Fold(hash, collides);
			for (const Anchor &anchor : system.Anchors)
				hash = Fold(hash, anchor.Particle);
			return hash;
		}
	}

	std::shared_ptr<const scene::DeviceClothShape> DeviceShapeOf(const ParticleSystem &system) {
		auto shape = std::make_shared<scene::DeviceClothShape>();
		const size_t count = system.Count();
		shape->Positions = system.Positions;
		shape->Previous = system.Previous;
		shape->InverseMasses = system.InverseMasses;
		shape->Collides = system.Collides;
		shape->Collides.resize(count, system.Collides.empty() ? 1 : 0);
		shape->Anchors.assign(count, NO_ANCHOR);
		for (size_t a = 0; a < system.Anchors.size(); ++a) {
			const uint32_t particle = system.Anchors[a].Particle;
			if (particle >= count) continue;
			if (shape->Anchors[particle] != NO_ANCHOR) return nullptr;
			shape->Anchors[particle] = uint32_t(a);
		}

		// Greedy, all links of one kind and direction before the next, so each
		// run of a lattice takes two colours.
		std::vector<uint32_t> order(system.Links.size());
		for (uint32_t l = 0; l < order.size(); ++l)
			order[l] = l;
		const auto family = [&](uint32_t l) {
			const Link &link = system.Links[l];
			return std::pair(uint8_t(link.Kind), int64_t(link.B) - int64_t(link.A));
		};
		std::stable_sort(order.begin(), order.end(), [&](uint32_t l, uint32_t r) {
			return family(l) < family(r);
		});
		std::vector<uint32_t> taken(count, 0);
		std::vector<std::vector<uint32_t>> colours;
		for (const uint32_t l : order) {
			const Link &link = system.Links[l];
			const uint32_t colour = uint32_t(std::countr_one(taken[link.A] | taken[link.B]));
			if (colour >= MOST_COLOURS) return nullptr;
			if (colour >= colours.size()) colours.resize(colour + 1);
			taken[link.A] |= 1u << colour;
			taken[link.B] |= 1u << colour;
			colours[colour].push_back(l);
		}
		shape->Links.reserve(system.Links.size());
		for (const std::vector<uint32_t> &colour : colours) {
			for (const uint32_t l : colour) {
				const Link &link = system.Links[l];
				shape->Links.push_back({link.A, link.B, link.Rest, link.Compliance});
			}
			shape->ColourEnds.push_back(uint32_t(shape->Links.size()));
		}
		for (const Link &tether : system.Tethers)
			shape->Tethers.push_back({tether.A, tether.B, tether.Rest, 0.0f});
		return shape;
	}

	bool DeviceGroup::Send(
		uint64_t group,
		const ParticleSystem &system,
		const Settings &settings,
		std::span<const Collider> colliders,
		float seconds
	) {
		if (colliders.size() > scene::MAXIMUM_DEVICE_CLOTH_COLLIDERS || !(seconds > 0.0f)) return false;
		const uint64_t signature = ShapeSignature(system);
		auto sheet = std::make_shared<scene::DeviceClothSheet>();
		if (Sheet != nullptr && signature == Signature)
			*sheet = *Sheet;
		else {
			sheet->Shape = DeviceShapeOf(system);
			if (sheet->Shape == nullptr) return false;
			static std::atomic<uint64_t> builds{0};
			sheet->Group = group;
			sheet->Build = ++builds;
			Signature = signature;
			Shift = Vector3();
		}

		auto step = std::make_shared<scene::DeviceClothStep>();
		step->Sequence = sheet->Steps.empty() ? 1 : sheet->Steps.back()->Sequence + 1;
		step->Seconds = seconds;
		// The CPU's passes over its links, each a substep of its own: the same
		// work, and links solved by colour stretch about half as far with it.
		step->Substeps =
			uint32_t(std::clamp(settings.Substeps, 1, 64) * std::clamp(settings.Iterations, 1, 64));
		step->Gravity = settings.Gravity;
		step->Wind = settings.Wind;
		step->WindDrag = settings.WindDrag;
		step->Damping = settings.Damping;
		step->Thickness = settings.Thickness;
		step->Shift = Shift;
		for (const Anchor &anchor : system.Anchors)
			step->Anchors.push_back({anchor.From.value_or(anchor.Target), anchor.Target, anchor.Strength});
		for (const Collider &collider : colliders) {
			// A shape that jumped past the sweep limit is where it landed.
			const bool swept =
				collider.From &&
				std::sqrt((collider.Frame.Position - collider.From->Position).MagnitudeSquared()) <=
					settings.SweepLimit;
			step->Colliders.push_back(
				{uint32_t(collider.Shape),
				 swept ? *collider.From : collider.Frame,
				 collider.Frame,
				 collider.Size,
				 collider.Friction >= 0.0f ? collider.Friction : std::max(settings.Friction, 0.0f)}
			);
		}
		if (sheet->Steps.size() >= scene::DEVICE_CLOTH_STEPS) sheet->Steps.erase(sheet->Steps.begin());
		sheet->Steps.push_back(std::move(step));
		Sheet = std::move(sheet);
		return true;
	}

	void DeviceGroup::Accept(ParticleSystem &system, scene::DeviceClothReturn &&moved) const {
		if (Sheet == nullptr || moved.Build != Sheet->Build || moved.Positions.size() != system.Count() ||
			moved.Previous.size() != system.Count())
			return;
		system.Positions = std::move(moved.Positions);
		system.Previous = std::move(moved.Previous);
		const Vector3 since = Shift - moved.Shift;
		if (since == Vector3()) return;
		for (size_t p = 0; p < system.Count(); ++p) {
			system.Positions[p] = system.Positions[p] + since;
			system.Previous[p] = system.Previous[p] + since;
		}
	}
}
