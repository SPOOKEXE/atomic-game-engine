#include "FaceImages.hpp"

#include "BeamGeometry.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/LocalIntent.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <tuple>
#include <type_traits>
#include <utility>

namespace engine::effects {

	namespace {
		using core::CFrame;
		using core::Vector2;
		using core::Vector3;

		constexpr uint32_t NONE = FaceImages::NONE;
		constexpr size_t CHUNK_VERTICES = FACE_IMAGE_CHUNK * 4;

		// Parts or images worth handing to another worker, a few microseconds of
		// lookups each, and the count from which it is worth waking one.
		constexpr size_t LOOK_GRAIN = 256;
		constexpr size_t LOOK_FLOOR = 1024;

		static_assert(std::has_unique_object_representations_v<ecs::Entity>);
		static_assert(sizeof(RibbonVertex) == 6 * sizeof(float), "its bytes are compared");

		uint64_t NextRevision() {
			static std::atomic<uint64_t> revisions{0};
			return ++revisions;
		}

		// By field, as the bytes between them say nothing.
		bool SameRuns(const RibbonRun *left, const RibbonRun *right, size_t count) {
			const auto fields = [](const RibbonRun &run) {
				return std::tie(
					run.First,
					run.Count,
					run.Texture,
					run.ZOffset,
					run.EyePull,
					run.Additive,
					run.RepeatV,
					run.FaceCamera,
					run.Effect,
					run.Box
				);
			};
			return std::equal(left, left + count, right, [&](const RibbonRun &one, const RibbonRun &other) {
				return fields(one) == fields(other);
			});
		}

		size_t ChunksOf(size_t count, size_t chunk) {
			return (count + chunk - 1) / chunk;
		}

		template <class Value> bool SameBytes(const Value *left, const Value *right, size_t count) {
			return std::memcmp(left, right, count * sizeof(Value)) == 0;
		}

		bool Same(const CFrame &left, const CFrame &right) {
			return left.Position == right.Position && left.QuaternionX == right.QuaternionX &&
				   left.QuaternionY == right.QuaternionY && left.QuaternionZ == right.QuaternionZ &&
				   left.QuaternionW == right.QuaternionW;
		}

		// --- the shape of one image -------------------------------------------

		struct FaceBasis {
			Vector3 Normal;
			Vector3 Right;
			Vector3 Up;
			float HalfWidth = 0.0f;
			float HalfHeight = 0.0f;
			float Depth = 0.0f;
		};

		FaceBasis BasisOf(scene::NormalId face, const Vector3 &half) {
			const Vector3 normal = scene::NormalOf(face);
			const Vector3 reference = std::abs(normal.Y) > 0.5f ? Vector3::ZAxis : Vector3::YAxis;
			const Vector3 right = reference.Cross(normal).Unit();
			const Vector3 up = normal.Cross(right).Unit();
			const auto reach = [&half](const Vector3 &axis) {
				return std::abs(axis.X) * half.X + std::abs(axis.Y) * half.Y + std::abs(axis.Z) * half.Z;
			};
			return FaceBasis{normal, right, up, reach(right), reach(up), reach(normal)};
		}

		// A centimetre at twenty metres, and a tenth more for each `ZIndex` step
		// so a higher image clears a lower one on the same face.
		float FacePull(int32_t zIndex) {
			return 0.0005f * (1.0f + 0.1f * static_cast<float>(std::clamp(zIndex, 0, 50)));
		}

		// One image as it should be drawn, or nothing.
		struct Quad {
			std::array<RibbonVertex, 4> Vertices;
			RibbonRun Run;
			bool Drawn = false;
		};

		template <class FaceImage>
		void MakeQuad(
			const FaceImages::Carrier &carrier,
			const FaceImage &image,
			const FaceBasis &basis,
			const Vector2 &from,
			const Vector2 &to,
			Quad &out
		) {
			const CFrame &drawn = carrier.Drawn;
			const Vector3 centre = drawn.PointToWorldSpace(basis.Normal * basis.Depth);
			const Vector3 right = drawn.VectorToWorldSpace(basis.Right) * basis.HalfWidth;
			const Vector3 up = drawn.VectorToWorldSpace(basis.Up) * basis.HalfHeight;
			const uint32_t colour = beam_geometry::PackRibbonRgba(image.Colour, 1.0f - image.Transparency);
			out.Vertices = {
				RibbonVertex{centre - right + up, Vector2{from.X, from.Y}, colour},
				RibbonVertex{centre - right - up, Vector2{from.X, to.Y}, colour},
				RibbonVertex{centre + right + up, Vector2{to.X, from.Y}, colour},
				RibbonVertex{centre + right - up, Vector2{to.X, to.Y}, colour},
			};
			out.Run = {};
			out.Run.Count = 4;
			out.Run.Texture = image.Image;
			out.Run.EyePull = FacePull(image.ZIndex);
			MeasureRibbon(out.Run, out.Vertices);
			out.Drawn = true;
		}

		Quad QuadOf(const ecs::Store &store, const FaceImages &faces, uint32_t index) {
			Quad quad;
			const FaceImages::Image &image = faces.Images[index];
			const FaceImages::Carrier &carrier = faces.Carriers[image.Carrier];
			if (!carrier.Placed) return quad;
			if (image.Tiled) {
				const Texture *const texture = store.Get<Texture>(image.Instance);
				if (texture == nullptr || texture->Transparency >= 1.0f) return quad;
				const FaceBasis basis = BasisOf(texture->Face, carrier.HalfExtent);
				const float tileU = std::max(texture->StudsPerTileU, 0.001f);
				const float tileV = std::max(texture->StudsPerTileV, 0.001f);
				const Vector2 from{texture->OffsetStudsU / tileU, texture->OffsetStudsV / tileV};
				const Vector2 to{
					from.X + basis.HalfWidth * 2.0f / tileU, from.Y + basis.HalfHeight * 2.0f / tileV
				};
				MakeQuad(carrier, *texture, basis, from, to, quad);
				quad.Run.RepeatV = true;
			} else {
				const Decal *const decal = store.Get<Decal>(image.Instance);
				if (decal == nullptr || decal->Transparency >= 1.0f) return quad;
				MakeQuad(carrier, *decal, BasisOf(decal->Face, carrier.HalfExtent), {0, 0}, {1, 1}, quad);
			}
			quad.Run.First = index * 4;
			return quad;
		}

		// --- what changed -----------------------------------------------------

		// One sync. Everything it has to look at goes through a `Touch`, so a
		// thing that several writes name is looked at once.
		struct Sync {
			ecs::Store &Store;
			// arch-waiver ecs-copy: the store's own row, for the length of one sync.
			FaceImages &Faces;

			std::vector<uint32_t> Carriers{};
			std::vector<uint32_t> Images{};

			// Parts whose last image went. Their places are used again only once
			// `Between` and `Posed` have forgotten them.
			std::vector<uint32_t> Released{};

			// Which chunks hold other bytes than before.
			std::vector<uint8_t> VertexChunks{};
			std::vector<uint8_t> RunChunks{};

			// How many of the runs are strung. Those of images that came into sight
			// wait behind them.
			size_t Strung = 0;

			// Whether other images are drawn than before, or in another order.
			bool Restring = false;

			void TouchCarrier(uint32_t at) {
				FaceImages::Carrier &carrier = Faces.Carriers[at];
				if (carrier.Touched) return;
				carrier.Touched = true;
				Carriers.push_back(at);
			}

			void TouchImage(uint32_t at) {
				FaceImages::Image &image = Faces.Images[at];
				if (image.Touched) return;
				image.Touched = true;
				Images.push_back(at);
			}

			void TakeDown(uint32_t at) {
				FaceImages::Image &image = Faces.Images[at];
				FaceImages::Carrier &carrier = Faces.Carriers[image.Carrier];
				(image.Previous == NONE ? carrier.First : Faces.Images[image.Previous].Next) = image.Next;
				if (image.Next != NONE) Faces.Images[image.Next].Previous = image.Previous;
				if (carrier.First == NONE) {
					Faces.CarrierOf.erase(carrier.Part.Id);
					Released.push_back(image.Carrier);
				}
				image.Carrier = image.Next = image.Previous = NONE;
			}

			// Hangs an image on the part it is under, and has it looked at.
			void Hang(uint32_t at) {
				const ecs::Entity part = Store.ParentOf(Faces.Images[at].Instance);
				const auto [found, made] = Faces.CarrierOf.try_emplace(part.Id, NONE);
				if (made) {
					if (Faces.FreeCarriers.empty()) {
						found->second = static_cast<uint32_t>(Faces.Carriers.size());
						Faces.Carriers.emplace_back();
					} else {
						found->second = Faces.FreeCarriers.back();
						Faces.FreeCarriers.pop_back();
					}
					Faces.Carriers[found->second].Part = part;
					TouchCarrier(found->second);
				}
				FaceImages::Image &image = Faces.Images[at];
				image.Carrier = found->second;
				image.Previous = NONE;
				image.Next = std::exchange(Faces.Carriers[image.Carrier].First, at);
				if (image.Next != NONE) Faces.Images[image.Next].Previous = at;
				TouchImage(at);
			}

			uint32_t MakeImage(ecs::Entity instance, bool tiled) {
				uint32_t at = 0;
				if (Faces.FreeImages.empty()) {
					at = static_cast<uint32_t>(Faces.Images.size());
					Faces.Images.emplace_back();
					Faces.Vertices.resize(Faces.Images.size() * 4);
					VertexChunks.resize(ChunksOf(Faces.Images.size(), FACE_IMAGE_CHUNK), 1);
				} else {
					at = Faces.FreeImages.back();
					Faces.FreeImages.pop_back();
				}
				Faces.Images[at].Instance = instance;
				Faces.Images[at].Tiled = tiled;
				VertexChunks[at / FACE_IMAGE_CHUNK] = 1;
				Hang(at);
				return at;
			}
		};

		// Has the images follow the rows of one component, which move whenever a
		// row is made, destroyed or given a component.
		template <class FaceImage> void FollowRows(Sync &sync, FaceImages::Rows &rows, bool tiled) {
			struct Newcomer {
				size_t Row;
				ecs::Entity Instance;
			};
			static thread_local std::vector<Newcomer> newcomers;
			newcomers.clear();
			std::vector<ecs::Entity> &kept = rows.Instances;
			// Never dispatched: this is a comparison of handles that lie in a row.
			constexpr size_t WHOLE = size_t{1} << 30;
			const size_t count =
				sync.Store.Query<const FaceImage>()
					.template Without<scene::OutsideWorld>()
					.EachBatchEntitiesParallel(
						[&](size_t first, size_t size, const ecs::Entity *instances, const FaceImage *) {
							if (first + size <= kept.size() && SameBytes(&kept[first], instances, size))
								return;
							for (size_t row = 0; row < size; row++)
								if (first + row >= kept.size() || kept[first + row] != instances[row])
									newcomers.push_back({first + row, instances[row]});
						},
						WHOLE
					);
			if (newcomers.empty() && count == kept.size()) return;

			sync.Restring = true;
			static thread_local std::vector<uint32_t> loose;
			loose.clear();
			const auto loosen = [&](size_t row) {
				sync.Faces.Images[rows.Images[row]].Placed = false;
				loose.push_back(rows.Images[row]);
			};
			for (const Newcomer &newcomer : newcomers)
				if (newcomer.Row < kept.size()) loosen(newcomer.Row);
			for (size_t row = count; row < kept.size(); row++)
				loosen(row);

			kept.resize(count);
			rows.Images.resize(count, NONE);
			for (const Newcomer &newcomer : newcomers) {
				const auto [found, made] = rows.ImageOf.try_emplace(newcomer.Instance.Id, NONE);
				if (made) found->second = sync.MakeImage(newcomer.Instance, tiled);
				kept[newcomer.Row] = newcomer.Instance;
				rows.Images[newcomer.Row] = found->second;
				sync.Faces.Images[found->second].Placed = true;
			}
			for (const uint32_t at : loose) {
				FaceImages::Image &image = sync.Faces.Images[at];
				if (image.Placed || image.Carrier == NONE) continue;
				rows.ImageOf.erase(image.Instance.Id);
				sync.TakeDown(at);
				image = {};
				sync.Faces.FreeImages.push_back(at);
			}
		}

		// The rows of a component that were written since a sync last asked.
		template <class Component>
		std::span<const ecs::Entity> WrittenSince(const ecs::Store &store, uint64_t &seen) {
			const uint64_t version = store.ComponentChangeVersion<Component>();
			return std::exchange(seen, version) == version ? std::span<const ecs::Entity>{}
														   : store.ChangedEntitiesOf<Component>();
		}

		// Whether naming this many rows is dearer than looking at all of them. An
		// edited world never ticks, so its lists of written rows only grow.
		bool Many(size_t named, size_t all) {
			return named > all;
		}

		void LookAtPart(const ecs::Store &store, FaceImages::Carrier &carrier, bool &changed) {
			const auto *const bounds = store.Get<scene::Bounds>(carrier.Part);
			CFrame drawn;
			const bool placed = bounds != nullptr && scene::DrawnCarrier(store, carrier.Part, drawn);
			const Vector3 half = placed ? bounds->HalfExtent : Vector3{};
			changed = placed != carrier.Placed || !Same(drawn, carrier.Drawn) || half != carrier.HalfExtent;
			carrier.Placed = placed;
			carrier.Drawn = drawn;
			carrier.HalfExtent = half;
			const auto *const now = store.Get<scene::Transform>(carrier.Part);
			const auto *const before = store.Get<scene::PreviousTransform>(carrier.Part);
			carrier.Moving = now != nullptr && before != nullptr && !Same(now->Frame, before->Frame);
			carrier.Posed = store.Has<scene::CharacterLimb>(carrier.Part);
		}

		// Looks at the touched parts again and touches the images of those that
		// are drawn otherwise.
		void LookAtParts(Sync &sync) {
			FaceImages &faces = sync.Faces;
			faces.Looked = sync.Carriers.size();
			static thread_local std::vector<uint8_t> results;
			results.assign(sync.Carriers.size(), 0);
			constexpr uint8_t OTHER = 1, STARTED = 2, FOLLOWS = 4;
			const ecs::Store &store = sync.Store;
			uint8_t *const out = results.data();
			parallel::Jobs::For(
				sync.Carriers.size(),
				LOOK_GRAIN,
				[&](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++) {
						FaceImages::Carrier &carrier = faces.Carriers[sync.Carriers[at]];
						carrier.Touched = false;
						if (carrier.First == NONE) continue;
						const bool moved = carrier.Moving, posed = carrier.Posed;
						bool changed = false;
						LookAtPart(store, carrier, changed);
						out[at] = static_cast<uint8_t>(
							(changed ? OTHER : 0) | (carrier.Moving && !moved ? STARTED : 0) |
							(carrier.Posed && !posed ? FOLLOWS : 0)
						);
					}
				},
				LOOK_FLOOR
			);
			const auto forget = [&faces](std::vector<uint32_t> &list, bool FaceImages::Carrier::*still) {
				std::erase_if(list, [&](uint32_t at) {
					return faces.Carriers[at].First == NONE || !(faces.Carriers[at].*still);
				});
			};
			forget(faces.Between, &FaceImages::Carrier::Moving);
			forget(faces.Posed, &FaceImages::Carrier::Posed);
			for (size_t at = 0; at < sync.Carriers.size(); at++) {
				const uint32_t carrier = sync.Carriers[at];
				if ((out[at] & STARTED) != 0) faces.Between.push_back(carrier);
				if ((out[at] & FOLLOWS) != 0) faces.Posed.push_back(carrier);
				if ((out[at] & OTHER) == 0) continue;
				for (uint32_t image = faces.Carriers[carrier].First; image != NONE;
					 image = faces.Images[image].Next)
					sync.TouchImage(image);
			}
			for (const uint32_t at : sync.Released) {
				faces.Carriers[at] = {};
				faces.FreeCarriers.push_back(at);
			}
		}

		// Makes the touched images again and keeps what came out otherwise.
		void MakeImages(Sync &sync) {
			FaceImages &faces = sync.Faces;
			// By place, so that a sync that starts over writes its memory in order.
			std::ranges::sort(sync.Images);
			faces.Made = 0;
			static thread_local std::vector<Quad> quads;
			// In stretches, so that a first look at a great world holds no second copy.
			constexpr size_t STRETCH = 16384;
			for (size_t first = 0; first < sync.Images.size(); first += STRETCH) {
				const std::span<const uint32_t> images =
					std::span(sync.Images).subspan(first, std::min(STRETCH, sync.Images.size() - first));
				quads.resize(images.size());
				Quad *const made = quads.data();
				parallel::Jobs::For(
					images.size(),
					LOOK_GRAIN,
					[&, &store = std::as_const(sync.Store)](size_t begin, size_t end) {
						for (size_t at = begin; at < end; at++)
							made[at] = faces.Images[images[at]].Carrier == NONE
										   ? Quad{}
										   : QuadOf(store, faces, images[at]);
					},
					LOOK_FLOOR
				);
				for (size_t at = 0; at < images.size(); at++) {
					FaceImages::Image &image = faces.Images[images[at]];
					image.Touched = false;
					if (image.Carrier == NONE) continue;
					faces.Made++;
					const Quad &quad = made[at];
					if (quad.Drawn != image.Drawn) {
						image.Drawn = quad.Drawn;
						image.Run = quad.Drawn ? static_cast<uint32_t>(faces.Runs.size()) : NONE;
						if (quad.Drawn) faces.Runs.push_back(quad.Run);
						sync.Restring = true;
					} else if (quad.Drawn && !SameRuns(&faces.Runs[image.Run], &quad.Run, 1)) {
						faces.Runs[image.Run] = quad.Run;
						const size_t chunk = image.Run / FACE_IMAGE_CHUNK;
						if (chunk < sync.RunChunks.size()) sync.RunChunks[chunk] = 1;
					}
					RibbonVertex *const vertices = &faces.Vertices[size_t{images[at]} * 4];
					if (!quad.Drawn || SameBytes(vertices, quad.Vertices.data(), 4)) continue;
					std::ranges::copy(quad.Vertices, vertices);
					sync.VertexChunks[images[at] / FACE_IMAGE_CHUNK] = 1;
				}
			}
		}

		// Puts the runs of the drawn images in the order of their rows.
		void StringRuns(Sync &sync) {
			FaceImages &faces = sync.Faces;
			std::vector<RibbonRun> strung;
			strung.reserve(faces.Runs.size());
			for (const FaceImages::Rows *rows : {&faces.Decals, &faces.Textures})
				for (const uint32_t at : rows->Images) {
					FaceImages::Image &image = faces.Images[at];
					if (!image.Drawn) continue;
					strung.push_back(faces.Runs[image.Run]);
					image.Run = static_cast<uint32_t>(strung.size() - 1);
				}
			// A chunk may hold the runs it held before, as those before a row that came.
			sync.RunChunks.resize(ChunksOf(strung.size(), FACE_IMAGE_CHUNK), 1);
			for (size_t chunk = 0; chunk < sync.RunChunks.size(); chunk++) {
				const size_t first = chunk * FACE_IMAGE_CHUNK;
				const size_t end = std::min(first + FACE_IMAGE_CHUNK, strung.size());
				if (end != std::min(first + FACE_IMAGE_CHUNK, sync.Strung) ||
					!SameRuns(&faces.Runs[first], &strung[first], end - first))
					sync.RunChunks[chunk] = 1;
			}
			faces.Runs.swap(strung);
		}

		// Copies the chunks that `held` does not know.
		template <class Value, class Held>
		void
		CopyChunks(std::span<const Value> from, Value *to, size_t chunk, size_t chunks, const Held &held) {
			for (size_t at = 0; at < chunks; at++) {
				if (held(at)) continue;
				const size_t first = at * chunk;
				std::copy_n(from.data() + first, std::min(chunk, from.size() - first), to + first);
			}
		}

		void Stamp(Sync &sync) {
			FaceImages &faces = sync.Faces;
			faces.VertexRevisions.resize(sync.VertexChunks.size());
			for (size_t chunk = 0; chunk < sync.VertexChunks.size(); chunk++)
				if (sync.VertexChunks[chunk] != 0) faces.VertexRevisions[chunk] = NextRevision();
			faces.RunChunks.resize(sync.RunChunks.size());
			for (size_t chunk = 0; chunk < sync.RunChunks.size(); chunk++) {
				if (sync.RunChunks[chunk] == 0) continue;
				const size_t first = chunk * FACE_IMAGE_CHUNK;
				const size_t end = std::min(first + FACE_IMAGE_CHUNK, faces.Runs.size());
				core::AABB box = faces.Runs[first].Box;
				for (size_t run = first + 1; run < end; run++) {
					box.Minimum = box.Minimum.Min(faces.Runs[run].Box.Minimum);
					box.Maximum = box.Maximum.Max(faces.Runs[run].Box.Maximum);
				}
				faces.RunChunks[chunk] = {NextRevision(), box};
			}
		}
	}

	void WatchFaceImages(ecs::Store &store) {
		store.Observe<Decal>();
		store.Observe<Texture>();
		store.Observe<scene::Transform>();
		store.Observe<scene::PreviousTransform>();
		store.Observe<scene::Bounds>();
		store.Observe<ecs::Hierarchy>();
		if (!store.HasResource<FaceImages>()) store.SetResource(FaceImages{});
		if (!store.HasResource<ecs::MembershipJournal>()) store.SetResource(ecs::MembershipJournal{});
	}

	const FaceImages *SyncFaceImages(ecs::Store &store) {
		ENGINE_PROFILE_CAT("sync face images", core::ProfileCategory::Particles);
		const auto *const kept = store.Resource<FaceImages>();
		if (store.CountMatching<Decal>() + store.CountMatching<Texture>() == 0) {
			if (kept != nullptr && !kept->Images.empty()) *store.ResourceMutable<FaceImages>() = {};
			return nullptr;
		}
		WatchFaceImages(store);

		// What a part is drawn by, and what is written on it or on an image. The
		// journal names who gained or lost one, and the writes that a tick has
		// cleared since the last look.
		static const core::Name READER("effects.FaceImages");
		static const std::array SUBJECTS{
			ecs::Components::Of<scene::Bounds>(),
			ecs::Components::Of<scene::Transform>(),
			ecs::Components::Of<scene::PreviousTransform>(),
			ecs::Components::Of<scene::Rendered>(),
			ecs::Components::Of<scene::CharacterLimb>(),
		};
		static const std::array WRITTEN{
			ecs::Components::Of<Decal>(),
			ecs::Components::Of<Texture>(),
			ecs::Components::Of<scene::Transform>(),
			ecs::Components::Of<scene::PreviousTransform>(),
			ecs::Components::Of<scene::Bounds>(),
			ecs::Components::Of<ecs::Hierarchy>(),
		};
		static thread_local std::vector<ecs::Entity> journal;
		bool complete = ecs::TakeMembership(store, READER, SUBJECTS, journal, WRITTEN);

		FaceImages &faces = *store.ResourceMutable<FaceImages>();
		// A world that lost most of its images starts over, or every stream would
		// keep the places of those that went.
		constexpr size_t SPARE_IMAGES = FACE_IMAGE_CHUNK * 16;
		const bool hollow = faces.FreeImages.size() > std::max(SPARE_IMAGES, faces.Images.size() / 2);
		if (hollow || faces.Seen.Identity != store.Identity() || faces.Seen.AdoptOnly != store.AdoptOnly()) {
			faces = {};
			faces.Seen.Identity = store.Identity();
			faces.Seen.AdoptOnly = store.AdoptOnly();
			complete = false;
		}
		FaceImages::Look &seen = faces.Seen;

		Sync sync{store, faces};
		sync.Strung = faces.Runs.size();
		sync.VertexChunks.assign(faces.VertexRevisions.size(), 0);
		sync.RunChunks.assign(faces.RunChunks.size(), 0);

		const uint64_t layout = store.LayoutRevision();
		if (!complete || std::exchange(seen.Layout, layout) != layout) {
			seen.Layout = layout;
			ENGINE_DELTA("effects.faces.rows.follow");
			FollowRows<Decal>(sync, faces.Decals, false);
			FollowRows<Texture>(sync, faces.Textures, true);
		}

		const auto decals = WrittenSince<Decal>(store, seen.Decals);
		const auto textures = WrittenSince<Texture>(store, seen.Textures);
		const auto transforms = WrittenSince<scene::Transform>(store, seen.Transforms);
		const auto previous = WrittenSince<scene::PreviousTransform>(store, seen.Previous);
		const auto bounds = WrittenSince<scene::Bounds>(store, seen.Bounds);
		const auto tree = WrittenSince<ecs::Hierarchy>(store, seen.Tree);

		// An image under another part than it hangs on.
		const auto rehang = [&](uint32_t at) {
			const FaceImages::Image &image = faces.Images[at];
			if (image.Carrier == NONE || faces.Carriers[image.Carrier].Part == store.ParentOf(image.Instance))
				return;
			sync.TakeDown(at);
			sync.Hang(at);
		};
		const auto eachOf =
			[&](const FaceImages::Rows &rows, std::span<const ecs::Entity> named, auto &&body) {
				if (rows.ImageOf.empty()) return;
				for (const ecs::Entity entity : named)
					if (const auto found = rows.ImageOf.find(entity.Id); found != rows.ImageOf.end())
						body(found->second);
			};
		const auto touch = [&](uint32_t at) { sync.TouchImage(at); };
		const size_t live = faces.Images.size() - faces.FreeImages.size();
		if (!complete || Many(journal.size() + tree.size(), live)) {
			for (uint32_t at = 0; at < faces.Images.size(); at++)
				rehang(at);
		} else {
			for (const auto *rows : {&faces.Decals, &faces.Textures}) {
				eachOf(*rows, journal, rehang);
				eachOf(*rows, tree, rehang);
			}
		}
		if (!complete || Many(journal.size() + decals.size() + textures.size(), live)) {
			for (uint32_t at = 0; at < faces.Images.size(); at++)
				if (faces.Images[at].Carrier != NONE) sync.TouchImage(at);
		} else {
			eachOf(faces.Decals, journal, touch);
			eachOf(faces.Decals, decals, touch);
			eachOf(faces.Textures, journal, touch);
			eachOf(faces.Textures, textures, touch);
		}

		const auto touchPart = [&](ecs::Entity part) {
			if (const auto found = faces.CarrierOf.find(part.Id); found != faces.CarrierOf.end())
				sync.TouchCarrier(found->second);
		};
		if (!complete ||
			Many(
				journal.size() + transforms.size() + previous.size() + bounds.size(), faces.CarrierOf.size()
			)) {
			for (uint32_t at = 0; at < faces.Carriers.size(); at++)
				if (faces.Carriers[at].First != NONE) sync.TouchCarrier(at);
		} else {
			for (const auto named : {std::span<const ecs::Entity>(journal), transforms, previous, bounds})
				std::ranges::for_each(named, touchPart);
			// What moves without a write: between two ticks, with a pose, and the
			// root that a predicting client draws away from its row.
			const ecs::WorldTime time = store.Time();
			if (time.Alpha != seen.Alpha || time.Tick != seen.Tick)
				for (const uint32_t at : faces.Between)
					sync.TouchCarrier(at);
			for (const uint32_t at : faces.Posed)
				sync.TouchCarrier(at);
		}
		const auto *const pose = store.Resource<scene::RenderPose>();
		const ecs::Entity root = pose == nullptr ? ecs::NULL_ENTITY : pose->Root;
		for (const ecs::Entity drawn : {root, std::exchange(seen.PosedRoot, root)})
			if (drawn != ecs::NULL_ENTITY) touchPart(drawn);
		seen.Alpha = store.Time().Alpha;
		seen.Tick = store.Time().Tick;

		LookAtParts(sync);
		MakeImages(sync);
		if (sync.Restring) StringRuns(sync);
		Stamp(sync);
		core::Metrics::Count("effects.face-images.made", static_cast<double>(faces.Made));
		core::Metrics::SetGauge("effects.face-images.drawn", static_cast<double>(faces.Runs.size()));
		return &faces;
	}

	void CarryFaceVertices(const FaceImages *faces, RibbonBuffer &output) {
		FaceImageStretch &held = output.Faces;
		// Whoever emptied the stream took them along.
		if (output.Vertices.size() < held.Vertices) held.VertexRevisions.clear();
		if (faces == nullptr) {
			output.Vertices.clear();
			held.Vertices = 0;
			held.VertexRevisions.clear();
			return;
		}
		output.Vertices.resize(faces->Vertices.size());
		CopyChunks(
			std::span(faces->Vertices),
			output.Vertices.data(),
			CHUNK_VERTICES,
			faces->VertexRevisions.size(),
			[&](size_t chunk) {
				return chunk < held.VertexRevisions.size() &&
					   held.VertexRevisions[chunk] == faces->VertexRevisions[chunk];
			}
		);
		held.Vertices = static_cast<uint32_t>(faces->Vertices.size());
		held.VertexRevisions = faces->VertexRevisions;
	}

	void CarryFaceRuns(const FaceImages *faces, std::span<const RibbonRun> before, RibbonBuffer &output) {
		FaceImageStretch &held = output.Faces;
		if (output.Runs.size() < size_t{held.FirstRun} + held.Runs || held.FirstRun != before.size())
			held.RunChunks.clear();
		held.FirstRun = static_cast<uint32_t>(before.size());
		held.Runs = faces == nullptr ? 0 : static_cast<uint32_t>(faces->Runs.size());
		output.Runs.resize(before.size() + held.Runs);
		std::ranges::copy(before, output.Runs.begin());
		if (faces == nullptr) {
			held.RunChunks.clear();
			return;
		}
		CopyChunks(
			std::span(faces->Runs),
			output.Runs.data() + before.size(),
			FACE_IMAGE_CHUNK,
			faces->RunChunks.size(),
			[&](size_t chunk) {
				return chunk < held.RunChunks.size() &&
					   held.RunChunks[chunk].Revision == faces->RunChunks[chunk].Revision;
			}
		);
		held.RunChunks = faces->RunChunks;
	}
}
