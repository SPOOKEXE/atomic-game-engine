#include "BeamGeometry.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/ContentEffect.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::effects {

	namespace {
		using core::CFrame;
		using core::Vector2;
		using core::Vector3;
	}

	// --- trails ---------------------------------------------------------------

	size_t RecordTrails(ecs::Store &store, float delta) {
		ENGINE_PROFILE_CAT("record trails", core::ProfileCategory::Particles);

		size_t recorded = 0;
		// A trail in storage records nothing and keeps no points, so one taken
		// back into Workspace does not draw a streak from where it was stored.
		static thread_local std::vector<ecs::Entity> stale;
		stale.clear();
		store.Query<const TrailHistory>().With<scene::OutsideWorld>().Each([](ecs::Entity entity,
																			  const TrailHistory &history) {
			if (history.Recorded > 0) stale.push_back(entity);
		});
		for (const ecs::Entity entity : stale)
			store.GetMutable<TrailHistory>(entity)->Recorded = 0;

		// A trail that arrived from an authority has no ring of its own yet.
		stale.clear();
		store.Query<const Trail>().Without<TrailHistory>().Each([](ecs::Entity entity, const Trail &) {
			stale.push_back(entity);
		});
		for (const ecs::Entity entity : stale)
			store.Set(entity, TrailHistory{});

		const EffectRuns *const effects = store.Resource<EffectRuns>();
		store.Query<const Trail, TrailHistory>().Without<scene::OutsideWorld>().Each(
			[&store, delta, &recorded, effects](
				ecs::Entity entity, const Trail &trail, TrailHistory &history
			) {
				// Ageing happens whether or not the trail is enabled, so a disabled
				// trail fades out rather than freezing. That is the other half of
				// "disabling does not clear": it stops recording and lets what is
				// there expire.
				for (uint32_t index = 0; index < history.Recorded; index++) {
					history.Age[(history.Head + index) % TRAIL_POINTS] += delta;
				}

				// Retire from the tail, which is where the oldest is. One per step is
				// enough at any frame rate that matters - sixteen points over a
				// lifetime means a point expires every lifetime/16 seconds, and a step
				// long enough to expire two is a step in which the trail has already
				// stopped being continuous.
				while (history.Recorded > 0) {
					const uint32_t tail = (history.Head + history.Recorded - 1) % TRAIL_POINTS;
					if (history.Age[tail] < trail.Lifetime) {
						break;
					}
					history.Recorded--;
				}

				if (!trail.Enabled && !(EffectLevel(effects, entity) > 0.0f)) {
					return;
				}

				const CFrame top = scene::ResolveAttachment(store, trail.Attachment0);
				const CFrame bottom = scene::ResolveAttachment(store, trail.Attachment1);

				// **A new point every step, not only when the trail has moved.** A
				// stationary trail recording nothing looks correct until it starts
				// moving again, at which point the newest point is however old the
				// pause was and the first segment stretches across it. Recording
				// always keeps the ring's ages honest, and the minimum-angle test
				// below is what removes the segments that are not worth drawing.
				history.Head = (history.Head + TRAIL_POINTS - 1) % TRAIL_POINTS;
				history.Top[history.Head] = top.Position;
				history.Bottom[history.Head] = bottom.Position;
				history.Age[history.Head] = 0.0f;
				history.Recorded = std::min(history.Recorded + 1, TRAIL_POINTS);
				recorded++;
			}
		);

		return recorded;
	}

	// --- building -------------------------------------------------------------

	namespace {
		// Appends one pair of vertices - one segment's worth of strip.
		void Emit(
			std::vector<RibbonVertex> &out,
			const Vector3 &top,
			const Vector3 &bottom,
			float along,
			uint32_t colour
		) {
			out.push_back(RibbonVertex{top, Vector2{along, 0.0f}, colour});
			out.push_back(RibbonVertex{bottom, Vector2{along, 1.0f}, colour});
		}

		void BuildTrail(
			const Trail &trail,
			const TrailHistory &history,
			const Vector3 &eye,
			std::vector<RibbonVertex> &out
		) {
			if (history.Recorded < 2) {
				// One point is not a strip. Skipped rather than emitted as a
				// degenerate quad, which would draw a zero-area sliver that some
				// rasterisers show as a stray pixel.
				return;
			}

			const float cosLimit =
				std::cos((180.0f - trail.MinimumAngle) * std::numbers::pi_v<float> / 180.0f);

			Vector3 previousAlong;
			bool havePrevious = false;
			float travelled = 0.0f;

			for (uint32_t index = 0; index < history.Recorded; index++) {
				const uint32_t at = (history.Head + index) % TRAIL_POINTS;
				const Vector3 top = history.Top[at];
				const Vector3 bottom = history.Bottom[at];
				const Vector3 centre = (top + bottom) * 0.5f;

				if (index + 1 < history.Recorded) {
					const uint32_t next = (history.Head + index + 1) % TRAIL_POINTS;
					const Vector3 along = ((history.Top[next] + history.Bottom[next]) * 0.5f - centre);

					// **The doubling-back test.** Two consecutive segments turning
					// through more than `MinimumAngle` from a straight line
					// produce a bow tie of crossed quads - the thing that makes a
					// fast sword swipe look like a folded ribbon. Dropping the
					// point breaks the trail there, which is what it should look
					// like.
					if (havePrevious && along.Magnitude() > 1e-5f && previousAlong.Magnitude() > 1e-5f) {
						if (previousAlong.Unit().Dot(along.Unit()) < cosLimit) {
							// The visible gap in a fast swipe, and the only
							// evidence it was deliberate rather than a dropped
							// frame. Counted rather than logged per point: this
							// runs per recorded point per trail per frame.
							core::Metrics::Count("effects.trail.broken", 1.0);
							havePrevious = false;
							continue;
						}
					}
					previousAlong = along;
					havePrevious = true;
					travelled += along.Magnitude();
				}

				// **The width comes from the attachments and not from a
				// property**, which is Roblox's design and the right one: the
				// distance between the two attachments *is* how wide the trail is,
				// so widening it is moving them apart rather than editing a
				// number that then disagrees with where they are.
				const float age = trail.Lifetime > 0.0f ? history.Age[at] / trail.Lifetime : 1.0f;
				const uint32_t colour = beam_geometry::PackRibbonRgba(
					trail.Colour.Evaluate(age), 1.0f - trail.Transparency.Evaluate(age)
				);

				const float repeat = trail.TextureLength > 0.0f ? travelled / trail.TextureLength : age;
				Emit(out, top, bottom, repeat, colour);
			}

			(void)eye;
		}

		struct FaceBasis {
			Vector3 Normal;
			Vector3 Right;
			Vector3 Up;
			float HalfWidth = 0.0f;
			float HalfHeight = 0.0f;
			float Depth = 0.0f;
		};

		FaceBasis BasisOf(scene::NormalId face, const scene::Bounds &bounds) {
			const Vector3 normal = scene::NormalOf(face);
			const Vector3 reference = std::abs(normal.Y) > 0.5f ? Vector3::ZAxis : Vector3::YAxis;
			const Vector3 right = reference.Cross(normal).Unit();
			const Vector3 up = normal.Cross(right).Unit();
			const auto reach = [&bounds](const Vector3 &axis) {
				return std::abs(axis.X) * bounds.HalfExtent.X + std::abs(axis.Y) * bounds.HalfExtent.Y +
					   std::abs(axis.Z) * bounds.HalfExtent.Z;
			};
			return FaceBasis{normal, right, up, reach(right), reach(up), reach(normal)};
		}

		// A centimetre at twenty metres, and a tenth more for each `ZIndex` step
		// so a higher image clears a lower one on the same face.
		float FacePull(int32_t zIndex) {
			return 0.0005f * (1.0f + 0.1f * static_cast<float>(std::clamp(zIndex, 0, 50)));
		}

		template <class FaceImage>
		bool BuildFaceImage(
			const ecs::Store &store,
			ecs::Entity instance,
			const FaceImage &image,
			float u0,
			float v0,
			float u1,
			float v1,
			std::vector<RibbonVertex> &out
		) {
			const ecs::Entity parent = store.ParentOf(instance);
			const auto *transform = store.Get<scene::Transform>(parent);
			const auto *bounds = store.Get<scene::Bounds>(parent);
			if (transform == nullptr || bounds == nullptr || image.Transparency >= 1.0f) {
				return false;
			}

			const FaceBasis basis = BasisOf(image.Face, *bounds);
			const Vector3 centre = transform->Frame.PointToWorldSpace(basis.Normal * basis.Depth);
			const Vector3 right = transform->Frame.VectorToWorldSpace(basis.Right) * basis.HalfWidth;
			const Vector3 up = transform->Frame.VectorToWorldSpace(basis.Up) * basis.HalfHeight;
			const uint32_t colour = beam_geometry::PackRibbonRgba(image.Colour, 1.0f - image.Transparency);

			out.push_back(RibbonVertex{centre - right + up, Vector2{u0, v0}, colour});
			out.push_back(RibbonVertex{centre - right - up, Vector2{u0, v1}, colour});
			out.push_back(RibbonVertex{centre + right + up, Vector2{u1, v0}, colour});
			out.push_back(RibbonVertex{centre + right - up, Vector2{u1, v1}, colour});
			return true;
		}
	}

	size_t BuildRibbons(ecs::Store &store, const Vector3 &eye, float elapsed) {
		auto *buffer = store.ResourceMutable<RibbonBuffer>();
		return buffer == nullptr ? 0 : BuildRibbons(store, eye, elapsed, *buffer);
	}

	size_t BuildRibbons(ecs::Store &store, const Vector3 &eye, float elapsed, RibbonBuffer &output) {
		ENGINE_PROFILE_CAT("build ribbons", core::ProfileCategory::Particles);
		auto *buffer = &output;
		auto *beamCache = beam_geometry::PrepareBeamCache(store);
		uint64_t uncachedRebuilt = 0;

		// Cleared rather than resized, because the vertex count is a function of
		// how many ribbons doubled back this frame and no count is known ahead of
		// the walk. The capacity stays, so a steady scene stops allocating after
		// its first frame - the same argument `engine::render::CollectInstances` makes for
		// its own buffer.
		buffer->Vertices.clear();
		buffer->Runs.clear();

		const EffectRuns *const effects = store.Resource<EffectRuns>();
		// Beams, trails, decals and textures in storage are not drawn; see
		// `scene/WorldMembership.hpp`.
		store.Query<const Beam>().Without<scene::OutsideWorld>().Each([&](ecs::Entity entity,
																		  const Beam &beam) {
			const float level = beam.Enabled ? 1.0f : EffectLevel(effects, entity);
			if (!(level > 0.0f)) {
				return;
			}

			const auto first = static_cast<uint32_t>(buffer->Vertices.size());
			if (!beam_geometry::AppendBeamGeometry(
					store, beamCache, entity, beam, eye, elapsed, buffer->Vertices
				))
				return;
			if (beamCache == nullptr) uncachedRebuilt++;
			if (level < 1.0f)
				for (size_t at = first; at < buffer->Vertices.size(); ++at) {
					uint32_t &colour = buffer->Vertices[at].Colour;
					const float alpha = static_cast<float>(colour >> 24) * level;
					colour = (colour & 0x00FFFFFFu) | (static_cast<uint32_t>(alpha + 0.5f) << 24);
				}

			RibbonRun run;
			run.First = first;
			run.Count = static_cast<uint32_t>(buffer->Vertices.size()) - first;
			run.Texture = beam.Texture;
			run.ZOffset = beam.ZOffset;
			run.Additive = beam.Additive;
			run.FaceCamera = beam.FaceCamera;
			run.Effect = scene::ContentEffectOf(store, entity);
			if (run.Count >= 4) {
				buffer->Runs.push_back(run);
			} else {
				// An enabled beam that produced less than one quad draws
				// nothing, and the entity is simply absent from the frame.
				ENGINE_DEBUG_EVERY(5.0, "a beam produced {} vertices and was dropped", run.Count);
				buffer->Vertices.resize(first);
			}
		});

		store.Query<const Trail, const TrailHistory>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity entity, const Trail &trail, const TrailHistory &history) {
				const auto first = static_cast<uint32_t>(buffer->Vertices.size());
				BuildTrail(trail, history, eye, buffer->Vertices);

				RibbonRun run;
				run.First = first;
				run.Count = static_cast<uint32_t>(buffer->Vertices.size()) - first;
				run.Texture = trail.Texture;
				run.Additive = trail.Additive;
				run.Effect = scene::ContentEffectOf(store, entity);
				if (run.Count >= 4) {
					buffer->Runs.push_back(run);
				} else {
					// **Rolled back rather than left as a one-pair run.** A run of two
					// vertices is half a quad, and a strip pass given one would read
					// past its own run to find the third. Cheaper to refuse it here
					// than to make every consumer check.
					//
					// A trail with fewer than two recorded points is the ordinary
					// case for a trail that has not moved yet, so this is `trace`
					// rather than a warning.
					ENGINE_TRACE("a trail produced {} vertices and was dropped", run.Count);
					buffer->Vertices.resize(first);
				}
			}
		);

		store.Query<const Decal>().Without<scene::OutsideWorld>().Each([&](ecs::Entity entity,
																		   const Decal &decal) {
			const auto first = static_cast<uint32_t>(buffer->Vertices.size());
			if (!BuildFaceImage(store, entity, decal, 0.0f, 0.0f, 1.0f, 1.0f, buffer->Vertices)) {
				return;
			}

			RibbonRun run;
			run.First = first;
			run.Count = 4;
			run.Texture = decal.Image;
			run.EyePull = FacePull(decal.ZIndex);
			buffer->Runs.push_back(run);
		});

		store.Query<const Texture>().Without<scene::OutsideWorld>().Each([&](ecs::Entity entity,
																			 const Texture &texture) {
			const ecs::Entity parent = store.ParentOf(entity);
			const auto *bounds = store.Get<scene::Bounds>(parent);
			if (bounds == nullptr) {
				return;
			}

			const FaceBasis basis = BasisOf(texture.Face, *bounds);
			const float tileU = std::max(texture.StudsPerTileU, 0.001f);
			const float tileV = std::max(texture.StudsPerTileV, 0.001f);
			const float u0 = texture.OffsetStudsU / tileU;
			const float v0 = texture.OffsetStudsV / tileV;
			const float u1 = u0 + basis.HalfWidth * 2.0f / tileU;
			const float v1 = v0 + basis.HalfHeight * 2.0f / tileV;

			const auto first = static_cast<uint32_t>(buffer->Vertices.size());
			if (!BuildFaceImage(store, entity, texture, u0, v0, u1, v1, buffer->Vertices)) {
				return;
			}

			RibbonRun run;
			run.First = first;
			run.Count = 4;
			run.Texture = texture.Image;
			run.EyePull = FacePull(texture.ZIndex);
			run.RepeatV = true;
			buffer->Runs.push_back(run);
		});

		core::Metrics::SetGauge("effects.ribbon.runs", static_cast<double>(buffer->Runs.size()));
		core::Metrics::SetGauge("effects.ribbon.vertices", static_cast<double>(buffer->Vertices.size()));
		core::Metrics::Count(
			"effects.beam.geometry.rebuilt",
			static_cast<double>(beamCache == nullptr ? uncachedRebuilt : beamCache->Rebuilt)
		);
		if (beamCache != nullptr) {
			core::Metrics::Count("effects.beam.geometry.skipped", static_cast<double>(beamCache->Skipped));
			core::Metrics::Count(
				"effects.beam.geometry.critical", static_cast<double>(beamCache->CriticalRebuilds)
			);
			core::Metrics::Count(
				"effects.beam.geometry.capacity-refused", static_cast<double>(beamCache->CapacityRefused)
			);
			core::Metrics::Count(
				"effects.beam.geometry.invalid-source", static_cast<double>(beamCache->InvalidSources)
			);
			core::Metrics::SetGauge(
				"effects.beam.geometry.cached", static_cast<double>(beamCache->Beams.size())
			);
		}
		return buffer->Runs.size();
	}

	bool FaceRibbonVertices(
		std::span<const RibbonVertex> source,
		std::span<const RibbonRun> runs,
		const Vector3 &eye,
		std::vector<RibbonVertex> &output
	) {
		ENGINE_PROFILE_CAT("face ribbon vertices", core::ProfileCategory::Particles);
		for (const auto &run : runs) {
			if (uint64_t(run.First) + run.Count > source.size() ||
				(run.FaceCamera && (run.Count < 4 || run.Count % 2 != 0))) {
				return false;
			}
		}
		if (source.data() == output.data() && source.size() != output.size()) {
			return false;
		}
		if (source.data() != output.data()) {
			output.assign(source.begin(), source.end());
		}
		for (const auto &run : runs) {
			if (!run.FaceCamera) {
				continue;
			}
			Vector3 previous;
			for (uint32_t index = 0; index < run.Count; index += 2) {
				const uint32_t at = run.First + index;
				const Vector3 centre = (source[at].Position + source[at + 1].Position) * .5f;
				const Vector3 along = index == 0
										  ? (source[at + 2].Position + source[at + 3].Position) * .5f - centre
										  : centre - previous;
				previous = centre;
				const float halfWidth = (source[at].Position - source[at + 1].Position).Magnitude() * .5f;
				const Vector3 offset =
					beam_geometry::RibbonSideVector(along, (eye - centre).Unit()) * halfWidth;
				output[at].Position = centre + offset;
				output[at + 1].Position = centre - offset;
			}
		}
		return true;
	}

	std::span<const RibbonVertex> RibbonStream(const ecs::Store &store) {
		const auto *buffer = store.Resource<RibbonBuffer>();
		return buffer == nullptr ? std::span<const RibbonVertex>{} : std::span(buffer->Vertices);
	}

	std::span<const RibbonRun> RibbonRuns(const ecs::Store &store) {
		const auto *buffer = store.Resource<RibbonBuffer>();
		return buffer == nullptr ? std::span<const RibbonRun>{} : std::span(buffer->Runs);
	}

	// --- serialisation --------------------------------------------------------
	//
	// Both hold a `core::Name` and both hold sequences whose unused tail is most
	// of their bytes, so both are written field by field - `Registration.cpp`
	// carries the whole argument for the emitter and it is the same one here.
	//
	// **A trail's recorded history is not written.** It is where something has
	// been over the last second, and a world restored from a file has not been
	// anywhere. Writing it would put a metre of sword swipe in the save file and
	// then draw it, motionless, at the position the world was saved from.

	namespace {
		void WriteRibbonGradient(core::ByteWriter &writer, const core::ColorSequence &sequence) {
			writer.WriteUInt32(sequence.Count);
			for (uint32_t index = 0; index < sequence.Count; index++) {
				writer.WriteFloat(sequence.Keypoints[index].Time);
				writer.WriteFloat(sequence.Keypoints[index].Value.R);
				writer.WriteFloat(sequence.Keypoints[index].Value.G);
				writer.WriteFloat(sequence.Keypoints[index].Value.B);
			}
		}

		void ReadRibbonGradient(core::ByteReader &reader, core::ColorSequence &sequence) {
			sequence = core::ColorSequence{};
			const uint32_t count = reader.ReadUInt32();
			for (uint32_t index = 0; index < count; index++) {
				const float time = reader.ReadFloat();
				const float red = reader.ReadFloat();
				const float green = reader.ReadFloat();
				const float blue = reader.ReadFloat();
				(void)sequence.Add(core::ColorKeypoint{time, core::Color3{red, green, blue}});
			}
		}

		void WriteCurve(core::ByteWriter &writer, const core::NumberSequence &sequence) {
			writer.WriteUInt32(sequence.Count);
			for (uint32_t index = 0; index < sequence.Count; index++) {
				writer.WriteFloat(sequence.Keypoints[index].Time);
				writer.WriteFloat(sequence.Keypoints[index].Value);
				writer.WriteFloat(sequence.Keypoints[index].Envelope);
			}
		}

		void ReadCurve(core::ByteReader &reader, core::NumberSequence &sequence) {
			sequence = core::NumberSequence{};
			const uint32_t count = reader.ReadUInt32();
			for (uint32_t index = 0; index < count; index++) {
				const float time = reader.ReadFloat();
				const float value = reader.ReadFloat();
				const float envelope = reader.ReadFloat();
				(void)sequence.Add(core::NumberKeypoint{time, value, envelope});
			}
		}
	}

	namespace {
		// Opens a beam or trail row that names its two attachments. A row
		// without it starts with its gradient's keypoint count, a small number,
		// and belongs to a file that kept no attachments.
		constexpr uint32_t RIBBON_ENDS = 0xBEA30002u;

		void WriteRibbonEnds(core::ByteWriter &writer, ecs::Entity first, ecs::Entity second) {
			writer.WriteUInt32(RIBBON_ENDS);
			writer.WriteUInt64(first.Id);
			writer.WriteUInt64(second.Id);
		}

		void ReadRibbonEnds(core::ByteReader &reader, ecs::Entity &first, ecs::Entity &second) {
			first = second = ecs::NULL_ENTITY;
			if (core::ByteReader ahead = reader; ahead.ReadUInt32() != RIBBON_ENDS) return;
			(void)reader.ReadUInt32();
			first = ecs::Entity{reader.ReadUInt64()};
			second = ecs::Entity{reader.ReadUInt64()};
		}
	}

	void WriteBeams(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *beams = static_cast<const Beam *>(source);
		for (size_t index = 0; index < count; index++) {
			const Beam &beam = beams[index];
			WriteRibbonEnds(writer, beam.Attachment0, beam.Attachment1);
			WriteRibbonGradient(writer, beam.Colour);
			WriteCurve(writer, beam.Transparency);
			writer.WriteName(beam.Texture);
			writer.WriteFloat(beam.CurveSize0);
			writer.WriteFloat(beam.CurveSize1);
			writer.WriteFloat(beam.Width0);
			writer.WriteFloat(beam.Width1);
			writer.WriteFloat(beam.TextureSpeed);
			writer.WriteFloat(beam.TextureLength);
			writer.WriteFloat(beam.ZOffset);
			writer.WriteBool(beam.FaceCamera);
			writer.WriteBool(beam.Additive);
			writer.WriteBool(beam.Enabled);
		}
	}

	void ReadBeams(core::ByteReader &reader, void *destination, size_t count) {
		auto *beams = static_cast<Beam *>(destination);
		for (size_t index = 0; index < count; index++) {
			Beam &beam = beams[index];
			ReadRibbonEnds(reader, beam.Attachment0, beam.Attachment1);
			ReadRibbonGradient(reader, beam.Colour);
			ReadCurve(reader, beam.Transparency);
			beam.Texture = reader.ReadName();

			beam.CurveSize0 = reader.ReadFloat();
			beam.CurveSize1 = reader.ReadFloat();
			beam.Width0 = reader.ReadFloat();
			beam.Width1 = reader.ReadFloat();
			beam.TextureSpeed = reader.ReadFloat();
			beam.TextureLength = reader.ReadFloat();
			beam.ZOffset = reader.ReadFloat();
			beam.FaceCamera = reader.ReadBool();
			beam.Additive = reader.ReadBool();
			beam.Enabled = reader.ReadBool();
		}
	}

	void WriteTrails(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *trails = static_cast<const Trail *>(source);
		for (size_t index = 0; index < count; index++) {
			const Trail &trail = trails[index];
			WriteRibbonEnds(writer, trail.Attachment0, trail.Attachment1);
			WriteRibbonGradient(writer, trail.Colour);
			WriteCurve(writer, trail.Transparency);
			writer.WriteName(trail.Texture);
			writer.WriteFloat(trail.Lifetime);
			writer.WriteFloat(trail.MinimumAngle);
			writer.WriteFloat(trail.TextureLength);
			writer.WriteBool(trail.Enabled);
			writer.WriteBool(trail.Additive);
		}
	}

	void ReadTrails(core::ByteReader &reader, void *destination, size_t count) {
		auto *trails = static_cast<Trail *>(destination);
		for (size_t index = 0; index < count; index++) {
			Trail &trail = trails[index];
			ReadRibbonEnds(reader, trail.Attachment0, trail.Attachment1);
			ReadRibbonGradient(reader, trail.Colour);
			ReadCurve(reader, trail.Transparency);
			trail.Texture = reader.ReadName();
			trail.Lifetime = reader.ReadFloat();
			trail.MinimumAngle = reader.ReadFloat();
			trail.TextureLength = reader.ReadFloat();
			trail.Enabled = reader.ReadBool();
			trail.Additive = reader.ReadBool();
		}
	}

	void WriteDecals(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *decals = static_cast<const Decal *>(source);
		for (size_t index = 0; index < count; index++) {
			const Decal &decal = decals[index];
			writer.WriteFloat(decal.Colour.R);
			writer.WriteFloat(decal.Colour.G);
			writer.WriteFloat(decal.Colour.B);
			writer.WriteName(decal.Image);
			writer.WriteFloat(decal.Transparency);
			writer.WriteInt32(decal.ZIndex);
			writer.WriteUInt8(static_cast<uint8_t>(decal.Face));
		}
	}

	void ReadDecals(core::ByteReader &reader, void *destination, size_t count) {
		auto *decals = static_cast<Decal *>(destination);
		for (size_t index = 0; index < count; index++) {
			Decal &decal = decals[index];
			decal.Colour = core::Color3{reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
			decal.Image = reader.ReadName();
			decal.Transparency = reader.ReadFloat();
			decal.ZIndex = reader.ReadInt32();
			decal.Face = static_cast<scene::NormalId>(reader.ReadUInt8());
		}
	}

	void WriteTextures(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *textures = static_cast<const Texture *>(source);
		for (size_t index = 0; index < count; index++) {
			const Texture &texture = textures[index];
			writer.WriteFloat(texture.Colour.R);
			writer.WriteFloat(texture.Colour.G);
			writer.WriteFloat(texture.Colour.B);
			writer.WriteName(texture.Image);
			writer.WriteFloat(texture.Transparency);
			writer.WriteFloat(texture.StudsPerTileU);
			writer.WriteFloat(texture.StudsPerTileV);
			writer.WriteFloat(texture.OffsetStudsU);
			writer.WriteFloat(texture.OffsetStudsV);
			writer.WriteInt32(texture.ZIndex);
			writer.WriteUInt8(static_cast<uint8_t>(texture.Face));
		}
	}

	void ReadTextures(core::ByteReader &reader, void *destination, size_t count) {
		auto *textures = static_cast<Texture *>(destination);
		for (size_t index = 0; index < count; index++) {
			Texture &texture = textures[index];
			texture.Colour = core::Color3{reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
			texture.Image = reader.ReadName();
			texture.Transparency = reader.ReadFloat();
			texture.StudsPerTileU = reader.ReadFloat();
			texture.StudsPerTileV = reader.ReadFloat();
			texture.OffsetStudsU = reader.ReadFloat();
			texture.OffsetStudsV = reader.ReadFloat();
			texture.ZIndex = reader.ReadInt32();
			texture.Face = static_cast<scene::NormalId>(reader.ReadUInt8());
		}
	}
}
