#include <engine/core/Bytes.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <type_traits>

namespace engine::effects {

	using core::CFrame;
	using core::Vector3;
	using ecs::Entity;

	namespace {
		// The first byte of every written row.
		constexpr uint8_t DECAL_FORMAT = 2;

		// How many live stamps a limit allows before the oldest start to fade.
		// Under eight there is no reserve, so a small limit shows all it allows.
		size_t ReserveStart(size_t limit) {
			return limit - limit / 8;
		}

		// A value in [0, 1) for one stamp and purpose, by SplitMix64's finaliser.
		float StampRandom(uint64_t stamp, uint64_t purpose) {
			uint64_t z = (stamp * 2 + purpose + 1) * 0x9E3779B97F4A7C15ull;
			z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
			z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
			return static_cast<float>((z ^ (z >> 31)) >> 40) * (1.0f / 16777216.0f);
		}

		// Starts the fade-out of the oldest live stamps past `keep` that `mine` takes.
		template <class Match> void FadeOldest(std::vector<DecalStamp> &stamps, size_t keep, Match &&mine) {
			size_t live = 0;
			for (const DecalStamp &stamp : stamps)
				live += stamp.FadeStart < 0.0f && mine(stamp) ? 1 : 0;
			for (DecalStamp &stamp : stamps) {
				if (live <= keep) return;
				if (stamp.FadeStart >= 0.0f || !mine(stamp)) continue;
				stamp.FadeStart = stamp.Age;
				live--;
			}
		}

		// Removes the oldest stamps `mine` takes until at most `keep` are left.
		template <class Match> void EvictOldest(DecalPool &pool, size_t keep, Match &&mine) {
			auto count = static_cast<size_t>(std::count_if(pool.Stamps.begin(), pool.Stamps.end(), mine));
			if (count <= keep) return;
			std::erase_if(pool.Stamps, [&](const DecalStamp &stamp) {
				if (count <= keep || !mine(stamp)) return false;
				count--;
				pool.Evicted++;
				return true;
			});
		}

		// How much of a stamp is left, 0 to 1.
		float StampOpacity(const DecalStamp &stamp, const ProjectedDecal &decal) {
			const float in = decal.FadeInTime > 0.0f ? std::min(stamp.Age / decal.FadeInTime, 1.0f) : 1.0f;
			if (stamp.FadeStart < 0.0f) return in;
			if (decal.FadeOutTime <= 0.0f) return 0.0f;
			return in * std::clamp(1.0f - (stamp.Age - stamp.FadeStart) / decal.FadeOutTime, 0.0f, 1.0f);
		}

		// The decal's look in the renderer's form, without a place.
		DecalInstance LookOf(const ProjectedDecal &decal, const scene::TagTable *tags) {
			DecalInstance instance;
			instance.HalfExtent = decal.Size * 0.5f;
			instance.Colour = decal.Colour;
			instance.Emission = core::Color3{
				decal.EmissiveTint.R * decal.EmissiveStrength,
				decal.EmissiveTint.G * decal.EmissiveStrength,
				decal.EmissiveTint.B * decal.EmissiveStrength
			};
			instance.ColourMap = decal.ColourMap;
			instance.NormalMap = decal.NormalMap;
			instance.RoughnessMap = decal.RoughnessMap;
			instance.MetalnessMap = decal.MetalnessMap;
			instance.EmissiveMap = decal.EmissiveMap;
			instance.Opacity = 1.0f - std::clamp(decal.Transparency, 0.0f, 1.0f);
			instance.ColourWeight = decal.ColourWeight;
			instance.NormalWeight = decal.NormalMap.IsValid() ? decal.NormalWeight : 0.0f;
			instance.SurfaceWeight = decal.SurfaceWeight;
			instance.Flatness = decal.Flatness;
			instance.Roughness = decal.Roughness;
			instance.Metalness = decal.Metalness;
			instance.DepthFade = decal.DepthFade;
			instance.EdgeFade = decal.EdgeFade;
			// Kept apart so the shader's ramp never divides by zero.
			constexpr float TO_RADIANS = std::numbers::pi_v<float> / 180.0f;
			instance.FadeStartCosine = std::cos(decal.AngleFadeStart * TO_RADIANS);
			instance.FadeEndCosine =
				std::min(std::cos(decal.AngleFadeEnd * TO_RADIANS), instance.FadeStartCosine - 0.001f);
			instance.FadeDistance = decal.FadeDistance;
			instance.TileSize = decal.TileSize;
			instance.HeightMix = decal.HeightMix;
			instance.SortOrder = decal.SortOrder;
			// A tag no instance carries has no bit. Nothing can match a required one,
			// so the caller drops the decal, and nothing can carry an ignored one.
			if (tags != nullptr) {
				instance.ReceiverTags = tags->Find(decal.ReceiverTag);
				instance.IgnoreTags = tags->Find(decal.IgnoreTag);
			}
			instance.Receivers = decal.Receivers;
			instance.Shape = decal.Shape;
			return instance;
		}

		// Whether a decal can paint anything at all wherever it is.
		bool Paints(const ProjectedDecal &decal, const DecalInstance &look) {
			const bool colours = look.ColourWeight > 0.0f || look.SurfaceWeight > 0.0f ||
								 look.NormalWeight > 0.0f || look.Flatness > 0.0f ||
								 look.Emission.R + look.Emission.G + look.Emission.B > 0.0f;
			const bool hasBox = decal.Size.X > 0.0f && decal.Size.Y > 0.0f && decal.Size.Z > 0.0f;
			const bool tagExists = !decal.ReceiverTag.IsValid() || look.ReceiverTags != 0;
			return colours && hasBox && tagExists && look.Opacity > 0.0f;
		}

		// What a stamp made on `part` sticks to. A piece of smooth ground is taken away
		// and made again when somebody digs in it or walks off, so its marks stick to
		// the `Terrain`, which stays and does not move.
		Entity StampAnchor(const ecs::Store &store, Entity part) {
			if (!store.Alive(part)) return part;
			const bool ground = store.Has<scene::TerrainChunk>(part) || store.Has<scene::Terrain>(part);
			return ground && scene::HasSmoothTerrain(store) ? scene::TerrainInstanceOf(store) : part;
		}

		// The `Terrain` an attachment is under, straight or through other attachments.
		Entity GroundOver(const ecs::Store &store, Entity attachment) {
			do
				attachment = store.ParentOf(attachment);
			while (attachment != ecs::NULL_ENTITY && store.Has<scene::Attachment>(attachment));
			return attachment != ecs::NULL_ENTITY && store.Has<scene::Terrain>(attachment) ? attachment
																						   : ecs::NULL_ENTITY;
		}
	}

	bool StaysInWorld(const ecs::Store &store, Entity anchor) {
		return anchor == ecs::NULL_ENTITY || (store.Alive(anchor) && store.Has<scene::Terrain>(anchor));
	}

	bool StampDecal(ecs::Store &store, Entity decal, const CFrame &place, Entity anchor) {
		if (!store.Alive(decal)) return false;
		const auto *row = store.Get<ProjectedDecal>(decal);
		if (row == nullptr || row->MaxStamps <= 0) return false;
		const scene::Transform *part = nullptr;
		anchor = StampAnchor(store, anchor);
		if (anchor != ecs::NULL_ENTITY) {
			part = store.Alive(anchor) ? store.Get<scene::Transform>(anchor) : nullptr;
			if (part == nullptr && !StaysInWorld(store, anchor)) return false;
		}

		if (!store.HasResource<DecalPool>()) store.SetResource(DecalPool{});
		DecalPool &pool = *store.ResourceMutable<DecalPool>();
		if (pool.Limit == 0) return false;
		const auto mine = [decal](const DecalStamp &stamp) { return stamp.Template == decal; };
		const auto any = [](const DecalStamp &) { return true; };
		const auto most = static_cast<size_t>(row->MaxStamps);
		EvictOldest(pool, most - 1, mine);
		EvictOldest(pool, pool.Limit - 1, any);

		DecalStamp stamp;
		stamp.Template = decal;
		stamp.Anchor = anchor;
		const uint64_t made = pool.Made++;
		stamp.Serial = made;
		CFrame turned = place;
		if (row->RandomSpin) {
			const float angle = StampRandom(made, 0) * 2.0f * std::numbers::pi_v<float>;
			turned = place * CFrame::FromAxisAngle(Vector3::ZAxis, angle);
		}
		stamp.Frame = part == nullptr ? turned : part->Frame.ToObjectSpace(turned);
		stamp.SizeScale = 1.0f + (StampRandom(made, 1) * 2.0f - 1.0f) * row->SizeVariation;
		pool.Stamps.push_back(stamp);

		if (row->FadeOutTime > 0.0f) FadeOldest(pool.Stamps, ReserveStart(most), mine);
		FadeOldest(pool.Stamps, ReserveStart(pool.Limit), any);
		return true;
	}

	size_t ClearDecalStamps(ecs::Store &store, Entity decal) {
		auto *pool = store.ResourceMutable<DecalPool>();
		if (pool == nullptr) return 0;
		return std::erase_if(pool->Stamps, [decal](const DecalStamp &stamp) {
			return stamp.Template == decal;
		});
	}

	size_t StepDecals(ecs::Store &store, float delta) {
		ENGINE_PROFILE_CAT("step decals", core::ProfileCategory::Particles);

		// A decal that arrived from an authority has no fade of its own yet, and one
		// taken back out of storage starts over.
		static thread_local std::vector<Entity> stale;
		stale.clear();
		store.Query<const ProjectedDecal>().Without<DecalFade>().Each(
			[](Entity entity, const ProjectedDecal &) { stale.push_back(entity); }
		);
		store.Query<const DecalFade>().With<scene::OutsideWorld>().Each([](Entity entity,
																		   const DecalFade &fade) {
			if (fade.Shown >= 0.0f) stale.push_back(entity);
		});
		for (const Entity entity : stale)
			store.Set(entity, DecalFade{});

		store.Query<const ProjectedDecal, DecalFade>().Without<scene::OutsideWorld>().Each(
			[delta](Entity, const ProjectedDecal &decal, DecalFade &fade) {
				if (fade.Shown < 0.0f) fade.Shown = decal.Enabled && decal.FadeInTime <= 0.0f ? 1.0f : 0.0f;
				fade.Age = decal.Enabled ? fade.Age + delta : 0.0f;
				const bool wanted = decal.Enabled && (decal.Lifetime <= 0.0f || fade.Age < decal.Lifetime);
				const float time = wanted ? decal.FadeInTime : decal.FadeOutTime;
				const float step = time > 0.0f ? delta / time : 1.0f;
				fade.Shown = wanted ? std::min(fade.Shown + step, 1.0f) : std::max(fade.Shown - step, 0.0f);
			}
		);

		auto *pool = store.ResourceMutable<DecalPool>();
		if (pool == nullptr) return 0;
		std::erase_if(pool->Stamps, [&store, delta](DecalStamp &stamp) {
			const auto *decal =
				store.Alive(stamp.Template) ? store.Get<ProjectedDecal>(stamp.Template) : nullptr;
			if (decal == nullptr) return true;
			if (stamp.Anchor != ecs::NULL_ENTITY && !store.Alive(stamp.Anchor)) return true;
			stamp.Age += delta;
			if (stamp.FadeStart < 0.0f && decal->Lifetime > 0.0f && stamp.Age >= decal->Lifetime)
				stamp.FadeStart = decal->Lifetime;
			return stamp.FadeStart >= 0.0f && stamp.Age - stamp.FadeStart >= decal->FadeOutTime;
		});
		return pool->Stamps.size();
	}

	void CollectDecals(ecs::Store &store, DecalFrame &frame) {
		ENGINE_PROFILE_CAT("collect decals", core::ProfileCategory::Render);
		std::vector<DecalInstance> &output = frame.Instances;
		output.clear();
		frame.Revision = 0;
		const auto *tags = store.Resource<scene::TagTable>();

		store.Query<const ProjectedDecal, const scene::Attachment>().Without<scene::OutsideWorld>().Each(
			[&](Entity entity, const ProjectedDecal &decal, const scene::Attachment &) {
				const auto *fade = store.Get<DecalFade>(entity);
				const float shown =
					fade == nullptr || fade->Shown < 0.0f ? (decal.Enabled ? 1.0f : 0.0f) : fade->Shown;
				if (shown <= 0.0f) return;
				DecalInstance instance = LookOf(decal, tags);
				instance.Opacity *= shown;
				if (!Paints(decal, instance)) return;
				CFrame local, part;
				const Entity parent = scene::AttachmentPart(store, entity, local);
				const bool attached = parent != ecs::NULL_ENTITY && scene::RenderFrameOf(store, parent, part);
				instance.Frame = attached ? part * local : local;
				instance.Owner = attached ? parent.Id : 0;
				if (!attached && decal.Receivers == DecalReceivers::ParentOnly) {
					const Entity ground = GroundOver(store, entity);
					if (ground == ecs::NULL_ENTITY) return;
					instance.Owner = ground.Id;
				}
				instance.Id = entity.Id;
				output.push_back(instance);
			}
		);

		if (const auto *pool = store.Resource<DecalPool>(); pool != nullptr) {
			for (const DecalStamp &stamp : pool->Stamps) {
				const auto *decal =
					store.Alive(stamp.Template) ? store.Get<ProjectedDecal>(stamp.Template) : nullptr;
				if (decal == nullptr) continue;
				DecalInstance instance = LookOf(*decal, tags);
				instance.Opacity *= StampOpacity(stamp, *decal);
				if (!Paints(*decal, instance)) continue;
				instance.Frame = stamp.Frame;
				// Counted down from the end, where no entity is.
				instance.Id = ~stamp.Serial;
				if (StaysInWorld(store, stamp.Anchor)) {
					if (stamp.Anchor == ecs::NULL_ENTITY && decal->Receivers == DecalReceivers::ParentOnly)
						continue;
					instance.Owner = stamp.Anchor.Id;
				} else {
					CFrame part;
					if (!store.Alive(stamp.Anchor) || store.Has<scene::OutsideWorld>(stamp.Anchor) ||
						!scene::RenderFrameOf(store, stamp.Anchor, part))
						continue;
					instance.Frame = part * stamp.Frame;
					instance.Owner = stamp.Anchor.Id;
				}
				instance.HalfExtent.X *= stamp.SizeScale;
				instance.HalfExtent.Y *= stamp.SizeScale;
				output.push_back(instance);
			}
		}

		// Decals with equal images draw together where the order between them is the
		// renderer's to choose. By the names' text, whose order every run agrees on,
		// and stable, so of one decal's stamps the newest is on top.
		const auto less = [](const DecalInstance &left, const DecalInstance &right) {
			if (left.SortOrder != right.SortOrder) return left.SortOrder < right.SortOrder;
			for (const auto map :
				 {&DecalInstance::ColourMap,
				  &DecalInstance::NormalMap,
				  &DecalInstance::RoughnessMap,
				  &DecalInstance::MetalnessMap,
				  &DecalInstance::EmissiveMap})
				if (left.*map != right.*map) return (left.*map).Text() < (right.*map).Text();
			return false;
		};
		std::stable_sort(output.begin(), output.end(), less);

		if (output.empty()) return;
		static_assert(std::is_trivially_copyable_v<DecalInstance> && sizeof(DecalInstance) % 8 == 0);
		std::array<uint64_t, sizeof(DecalInstance) / 8> words;
		frame.Revision = scene::MixSignature(1, output.size());
		for (const DecalInstance &instance : output) {
			std::memcpy(words.data(), &instance, sizeof(instance));
			for (const uint64_t word : words)
				frame.Revision = scene::MixSignature(frame.Revision, word);
		}
	}

	// --- the file and wire form ------------------------------------------------

	namespace {
		// Visits every authored field once, so writing and reading cannot disagree. A
		// range is the one the field's property clamps to.
		//
		// @param format The one the bytes have. An older one ends sooner.
		template <class Row, class Visitor>
		void VisitDecal(Row &decal, Visitor &&visit, uint8_t format = DECAL_FORMAT) {
			visit(decal.Size.X);
			visit(decal.Size.Y);
			visit(decal.Size.Z);
			visit(decal.Colour.R);
			visit(decal.Colour.G);
			visit(decal.Colour.B);
			visit(decal.EmissiveTint.R);
			visit(decal.EmissiveTint.G);
			visit(decal.EmissiveTint.B);
			visit(decal.ColourMap);
			visit(decal.NormalMap);
			visit(decal.RoughnessMap);
			visit(decal.MetalnessMap);
			visit(decal.EmissiveMap);
			visit(decal.Transparency, 0.0f, 1.0f);
			visit(decal.ColourWeight, 0.0f, 1.0f);
			visit(decal.NormalWeight, 0.0f, 1.0f);
			visit(decal.SurfaceWeight, 0.0f, 1.0f);
			visit(decal.Flatness, 0.0f, 1.0f);
			visit(decal.Roughness, 0.0f, 1.0f);
			visit(decal.Metalness, 0.0f, 1.0f);
			visit(decal.EmissiveStrength, 0.0f, 100.0f);
			visit(decal.DepthFade, 0.0f, 1.0f);
			visit(decal.EdgeFade, 0.0f, 1.0f);
			visit(decal.AngleFadeStart, 0.0f, 180.0f);
			visit(decal.AngleFadeEnd, 0.0f, 180.0f);
			visit(decal.FadeDistance, 0.0f, 100000.0f);
			visit(decal.Lifetime, 0.0f, 100000.0f);
			visit(decal.FadeInTime, 0.0f, 1000.0f);
			visit(decal.FadeOutTime, 0.0f, 1000.0f);
			visit(decal.SizeVariation, 0.0f, 1.0f);
			visit(decal.ReceiverTag);
			visit(decal.IgnoreTag);
			visit(decal.SortOrder, -1000000, 1000000);
			visit(decal.MaxStamps, 0, MAX_DECAL_STAMPS);
			visit(decal.Receivers);
			visit(decal.Shape);
			visit(decal.Enabled);
			visit(decal.RandomSpin);
			if (format < 2) return;
			visit(decal.TileSize, 0.0f, 1000.0f);
			visit(decal.HeightMix, 0.0f, 1.0f);
		}

		struct FieldWriter {
			core::ByteWriter &Bytes;
			void operator()(float value, float = 0.0f, float = 0.0f) const {
				Bytes.WriteFloat(value);
			}
			void operator()(const core::Name &value) const {
				Bytes.WriteName(value);
			}
			void operator()(int32_t value, int32_t, int32_t) const {
				Bytes.WriteInt32(value);
			}
			void operator()(bool value) const {
				Bytes.WriteBool(value);
			}
			void operator()(DecalReceivers value) const {
				Bytes.WriteUInt8(static_cast<uint8_t>(value));
			}
			void operator()(DecalShape value) const {
				Bytes.WriteUInt8(static_cast<uint8_t>(value));
			}
		};

		// An ordinal from a newer build reads as the default, not as a value no
		// branch handles. So does what is not a number, which would spread through
		// every image the decal is drawn into.
		struct FieldReader {
			core::ByteReader &Bytes;
			static constexpr float ANY = std::numeric_limits<float>::max();
			void operator()(float &value, float low = -ANY, float high = ANY) const {
				value = Bytes.ReadFloatWithin(low, high, value);
			}
			void operator()(core::Name &value) const {
				value = Bytes.ReadName();
			}
			void operator()(int32_t &value, int32_t low, int32_t high) const {
				value = std::clamp(Bytes.ReadInt32(), low, high);
			}
			void operator()(bool &value) const {
				value = Bytes.ReadBool();
			}
			void operator()(DecalReceivers &value) const {
				const uint8_t ordinal = Bytes.ReadUInt8();
				value = ordinal <= static_cast<uint8_t>(DecalReceivers::ParentOnly)
							? static_cast<DecalReceivers>(ordinal)
							: DecalReceivers::Scenery;
			}
			void operator()(DecalShape &value) const {
				const uint8_t ordinal = Bytes.ReadUInt8();
				value = ordinal <= static_cast<uint8_t>(DecalShape::Ellipse)
							? static_cast<DecalShape>(ordinal)
							: DecalShape::Box;
			}
		};
	}

	void WriteProjectedDecals(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *decals = static_cast<const ProjectedDecal *>(source);
		for (size_t index = 0; index < count; index++) {
			writer.WriteUInt8(DECAL_FORMAT);
			VisitDecal(decals[index], FieldWriter{writer});
		}
	}

	void ReadProjectedDecals(core::ByteReader &reader, void *destination, size_t count) {
		auto *decals = static_cast<ProjectedDecal *>(destination);
		for (size_t index = 0; index < count; index++) {
			const uint8_t format = reader.ReadUInt8();
			if (format == 0 || format > DECAL_FORMAT) {
				reader.Fail();
				return;
			}
			decals[index] = {};
			VisitDecal(decals[index], FieldReader{reader}, format);
		}
	}
}
