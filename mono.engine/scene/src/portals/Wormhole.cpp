// See `engine/scene/portals/Wormhole.hpp`.

#include "../PropertyTags.hpp"
#include "../deform/EnumField.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/wormhole/Shape.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace engine::scene {

	namespace {

		const core::Name &WormholeShapeEnum() {
			static const core::Name name("WormholeShape");
			return name;
		}

		// The largest authored length, matching Depth's bound. The library caps
		// lengths at 10 km anyway; refusing here tells the script.
		constexpr float MAXIMUM_SIZE = 100000.0f;

		constexpr std::array<std::string_view, 6> SHAPE_NAMES{
			"Sphere", "Disc", "Box", "Prism", "Torus", "Cylinder"
		};

		bool Finite(const core::CFrame &frame) {
			for (const float value :
				 {frame.Position.X,
				  frame.Position.Y,
				  frame.Position.Z,
				  frame.QuaternionX,
				  frame.QuaternionY,
				  frame.QuaternionZ,
				  frame.QuaternionW}) {
				if (!std::isfinite(value)) return false;
			}
			const float norm = frame.QuaternionX * frame.QuaternionX + frame.QuaternionY * frame.QuaternionY +
							   frame.QuaternionZ * frame.QuaternionZ + frame.QuaternionW * frame.QuaternionW;
			return norm > 0.5f && norm < 1.5f;
		}

		// Whether the authored numbers describe a surface the march can walk.
		bool Valid(const Wormhole &mouth) {
			for (const float value :
				 {mouth.Size.X,
				  mouth.Size.Y,
				  mouth.Size.Z,
				  mouth.Depth,
				  mouth.Squash,
				  mouth.Softness,
				  mouth.LensRadius}) {
				if (!std::isfinite(value) || value < 0.0f) return false;
			}
			return mouth.Squash > 0.0f && static_cast<size_t>(mouth.Shape) < SHAPE_NAMES.size();
		}

		void WriteWormholes(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *mouths = static_cast<const Wormhole *>(source);
			for (size_t index = 0; index < count; ++index) {
				const Wormhole &mouth = mouths[index];
				writer.WriteUInt64(mouth.Destination.Id);
				writer.WriteName(mouth.DestinationWorld);
				writer.WriteFloat(mouth.Size.X);
				writer.WriteFloat(mouth.Size.Y);
				writer.WriteFloat(mouth.Size.Z);
				writer.WriteFloat(mouth.Depth);
				writer.WriteFloat(mouth.Squash);
				writer.WriteFloat(mouth.Softness);
				writer.WriteFloat(mouth.LensRadius);
				writer.WriteUInt8(static_cast<uint8_t>(mouth.Shape));
				writer.WriteBool(mouth.Enabled);
			}
		}

		// Refuses a row a writer could not have produced: non-finite or negative
		// lengths, a non-positive squash or an unknown shape.
		void ReadWormholes(core::ByteReader &reader, void *destination, size_t count) {
			auto *mouths = static_cast<Wormhole *>(destination);
			for (size_t index = 0; index < count; ++index) {
				Wormhole mouth;
				mouth.Destination = ecs::Entity{reader.ReadUInt64()};
				mouth.DestinationWorld = reader.ReadName();
				mouth.Size.X = reader.ReadFloat();
				mouth.Size.Y = reader.ReadFloat();
				mouth.Size.Z = reader.ReadFloat();
				mouth.Depth = reader.ReadFloat();
				mouth.Squash = reader.ReadFloat();
				mouth.Softness = reader.ReadFloat();
				mouth.LensRadius = reader.ReadFloat();
				mouth.Shape = static_cast<WormholeShape>(reader.ReadUInt8());
				mouth.Enabled = reader.ReadBool();
				if (!Valid(mouth)) reader.Fail();
				mouths[index] = mouth;
			}
		}

		// Destination: the other mouth. Refused unless it is another live
		// `Wormhole` with a place in the world; clearing it is allowed.
		ecs::PropertyDescriptor DestinationProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Destination");
			property.Type = ecs::PropertyType::Reference;
			property.Size = sizeof(ecs::Entity);
			property.Kind = ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Wormhole>()});
			property.Writes = property.Reads;
			property.PrepareStoredReference =
				[](ecs::Store &store, ecs::Entity instance, ecs::Entity target) -> ecs::Entity * {
				if (target != ecs::NULL_ENTITY &&
					(target == instance || !store.Has<Wormhole>(target) || !store.Has<Transform>(target)))
					return nullptr;
				Wormhole *mouth = store.GetMutable<Wormhole>(instance);
				return mouth == nullptr ? nullptr : &mouth->Destination;
			};
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Wormhole *mouth = store.Get<Wormhole>(instance);
				if (mouth == nullptr) return false;
				*static_cast<ecs::Entity *>(out) = mouth->Destination;
				return true;
			};
			property.GetStoredReference = property.Get;
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const auto target = *static_cast<const ecs::Entity *>(value);
				if (target != ecs::NULL_ENTITY &&
					(target == instance || store.Get<Wormhole>(target) == nullptr ||
					 store.Get<Transform>(target) == nullptr))
					return false;
				Wormhole *mouth = store.GetMutable<Wormhole>(instance);
				if (mouth == nullptr) return false;
				mouth->Destination = target;
				return true;
			};
			return property;
		}

		// DestinationWorld: a `Name`, unvalidated, for `Portal::DestinationWorld`'s reason.
		ecs::PropertyDescriptor DestinationWorldProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("DestinationWorld");
			property.Type = ecs::PropertyType::Name;
			property.Size = sizeof(core::Name);
			property.Kind = ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Wormhole>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Wormhole *mouth = store.Get<Wormhole>(instance);
				if (mouth == nullptr) return false;
				*static_cast<core::Name *>(out) = mouth->DestinationWorld;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				Wormhole *mouth = store.GetMutable<Wormhole>(instance);
				if (mouth == nullptr) return false;
				mouth->DestinationWorld = *static_cast<const core::Name *>(value);
				return true;
			};
			return property;
		}

		// Size: every component positive, finite and at most MAXIMUM_SIZE, so a
		// script cannot author a shape the march cannot walk.
		ecs::PropertyDescriptor SizeProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Size");
			property.Type = ecs::PropertyType::Vector3;
			property.Size = sizeof(core::Vector3);
			property.Kind = ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Wormhole>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Wormhole *mouth = store.Get<Wormhole>(instance);
				if (mouth == nullptr) return false;
				*static_cast<core::Vector3 *>(out) = mouth->Size;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const auto size = *static_cast<const core::Vector3 *>(value);
				for (const float component : {size.X, size.Y, size.Z})
					if (!std::isfinite(component) || component <= 0.0f || component > MAXIMUM_SIZE) return false;
				Wormhole *mouth = store.GetMutable<Wormhole>(instance);
				if (mouth == nullptr) return false;
				mouth->Size = size;
				return true;
			};
			return property;
		}

		// A mouth that may take part in a pair this frame.
		const Wormhole *Usable(const ecs::Store &store, ecs::Entity entity, const Transform *&transform) {
			const Wormhole *mouth = store.Get<Wormhole>(entity);
			transform = store.Get<Transform>(entity);
			if (mouth == nullptr || transform == nullptr || !mouth->Enabled || !Valid(*mouth) ||
				!Finite(transform->Frame))
				return nullptr;
			return mouth;
		}
	}

	size_t ResolveWormholes(const ecs::Store &store, std::span<WormholeState> out) {
		if (out.empty()) return 0;
		// Reused, so a world with mouths does not allocate per frame.
		static thread_local std::vector<ecs::Entity> candidates;
		candidates.clear();
		auto &mutableStore = const_cast<ecs::Store &>(store);
		mutableStore.Each<const Wormhole>([&](ecs::Entity entity, const Wormhole &mouth) {
			if (mouth.Enabled && mouth.Destination != ecs::NULL_ENTITY && mouth.Destination != entity)
				candidates.push_back(entity);
		});
		std::sort(candidates.begin(), candidates.end(), [](ecs::Entity left, ecs::Entity right) {
			return left.Id < right.Id;
		});

		static thread_local std::vector<uint64_t> used;
		used.clear();
		const auto taken = [&](uint64_t id) { return std::find(used.begin(), used.end(), id) != used.end(); };
		size_t count = 0;
		for (const ecs::Entity entity : candidates) {
			if (count == out.size()) break;
			const Transform *nearTransform = nullptr;
			const Transform *farTransform = nullptr;
			const Wormhole *mouth = Usable(store, entity, nearTransform);
			if (mouth == nullptr || !store.Alive(mouth->Destination)) continue;
			const ecs::Entity other = mouth->Destination;
			if (Usable(store, other, farTransform) == nullptr) continue;
			if (taken(entity.Id) || taken(other.Id)) continue;
			used.push_back(entity.Id);
			used.push_back(other.Id);
			// The one place authored numbers become the ones every reader uses.
			const wormhole::WormholeShape authored{
				.Kind = static_cast<wormhole::ShapeKind>(mouth->Shape),
				.Size = {mouth->Size.X, mouth->Size.Y, mouth->Size.Z},
				.Depth = mouth->Depth,
				.Squash = mouth->Squash,
				.Softness = mouth->Softness,
			};
			const wormhole::WormholeShape shape = wormhole::Sanitized(authored);
			out[count++] = WormholeState{
				.FrameA = nearTransform->Frame,
				.FrameB = farTransform->Frame,
				.EntityA = entity.Id,
				.EntityB = other.Id,
				.Size = {float(shape.Size.X), float(shape.Size.Y), float(shape.Size.Z)},
				.Depth = float(shape.Depth),
				.Squash = float(shape.Squash),
				.Softness = float(shape.Softness),
				.LensRadius = float(wormhole::LensBound(shape, mouth->LensRadius)),
				.Shape = mouth->Shape,
			};
		}
		return count;
	}

	size_t ResolveWormholeRiders(
		const ecs::Store &store,
		std::span<const WormholeState> pairs,
		std::span<WormholeRiderState> riders,
		WormholeEyeState &eye
	) {
		eye = {};
		const auto pairOf = [&](const WormholeRider &rider) -> std::optional<uint32_t> {
			for (size_t index = 0; index < pairs.size(); ++index)
				if (pairs[index].EntityA == rider.MouthA.Id && pairs[index].EntityB == rider.MouthB.Id)
					return static_cast<uint32_t>(index);
			return std::nullopt;
		};
		const auto *active = store.Resource<ActiveCamera>();
		const ecs::Entity camera = active == nullptr ? ecs::NULL_ENTITY : active->Entity;
		size_t count = 0;
		auto &mutableStore = const_cast<ecs::Store &>(store);
		mutableStore.Each<const WormholeRider>([&](ecs::Entity entity, const WormholeRider &rider) {
			const std::optional<uint32_t> pair = pairOf(rider);
			if (!pair) return;
			if (rider.Kind == WormholeRiderKind::Camera) {
				if (entity != camera) return;
				eye.Inside = true;
				eye.EntrySide = rider.EntrySide;
				eye.Pair = *pair;
				for (size_t index = 0; index < 4; ++index)
					eye.Position[index] = static_cast<float>(rider.Position[index]);
				for (size_t index = 0; index < 12; ++index)
					eye.Axes[index] = static_cast<float>(rider.Axes[index]);
				return;
			}
			if (count == riders.size()) return;
			WormholeRiderState &state = riders[count++];
			state.Entity = entity.Id;
			state.Pair = *pair;
			for (size_t index = 0; index < 4; ++index)
				state.Position[index] = static_cast<float>(rider.Position[index]);
		});
		return count;
	}

	void RegisterWormholeRiderComponents() {
		// Never saved: riders, travellers and frame boxes are the authority's
		// own bookkeeping, rebuilt from the mouths and the bodies, and a rider
		// holds a parked Collider whose Name is process-local.
		ecs::Components::Register<WormholeRider>("scene.WormholeRider", nullptr, nullptr);
		ecs::Components::Register<WormholeTraveller>("scene.WormholeTraveller", nullptr, nullptr);
		ecs::Components::Register<WormholeFramePiece>("scene.WormholeFramePiece", nullptr, nullptr);
		// A resource, registered before the seal like every other type.
		ecs::Components::Register<WormholeCrossingLog>("scene.WormholeCrossingLog");
	}

	void RegisterWormholeComponents() {
		// Every field is written by name or value, so no process-local id or
		// padding reaches a file.
		ecs::Components::Register<Wormhole>("scene.Wormhole", WriteWormholes, ReadWormholes);
		// Appended after the mouth, at the end of the scene list.
		RegisterWormholeRiderComponents();
	}

	void RegisterWormholeClasses(ecs::ClassId pvInstance) {
		ecs::EnumTable::Register(WormholeShapeEnum().Text(), SHAPE_NAMES);
		const ecs::ClassId wormhole =
			ecs::Classes::Register("Wormhole", pvInstance, std::array{ecs::Components::Of<Wormhole>()});
		ecs::Classes::Computed(wormhole, DestinationProperty());
		ecs::Classes::Computed(wormhole, DestinationWorldProperty());
		ecs::Classes::Computed(
			wormhole, deform_detail::EnumField<Wormhole, &Wormhole::Shape, WormholeShapeEnum>("Shape")
		);
		ecs::Classes::Computed(wormhole, SizeProperty());
		ecs::Classes::ClampedProperty<&Wormhole::Depth, 0.0f, 100000.0f>(wormhole, "Depth");
		ecs::Classes::ClampedProperty<&Wormhole::Squash, 0.25f, 3.0f>(wormhole, "Squash");
		ecs::Classes::ClampedProperty<&Wormhole::Softness, 0.0f, 100000.0f>(wormhole, "Softness");
		ecs::Classes::ClampedProperty<&Wormhole::LensRadius, 0.0f, 1000000.0f>(wormhole, "LensRadius");
		ecs::Classes::Property<&Wormhole::Enabled>(wormhole, "Enabled");
		TagDeclaredProperties(wormhole, core::Name("Rendering"));
		TagProperty(wormhole, "Shape", "Geometry");
		TagProperty(wormhole, "Size", "Geometry");
		TagProperty(wormhole, "Enabled", "Behavior");
	}
}
