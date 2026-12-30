#include "ParticlePool.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/gui/Components.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <span>
#include <utility>

namespace engine::effects {
	namespace {
		using core::CFrame;
		using core::Vector2;
		using core::Vector3;
		using ecs::Entity;
		using Place = InterfaceParticles::Place;
		using Row = InterfaceParticles::Row;

		constexpr float RADIANS = std::numbers::pi_v<float> / 180.0f;
		// A pool starts at this many rows and doubles.
		constexpr uint32_t FIRST_ROWS = 256;
		// A frame after a stall is stepped as if it had been this long, in seconds.
		constexpr double LONGEST_STEP = 0.1;
		// A list that has not drawn an emitter for this long, in stepped seconds, neither
		// moves it nor keeps others from doing so.
		constexpr double LAPSE = 1.5 * LONGEST_STEP;
		// `NoiseFrequency` is in waves for each of these pixels.
		constexpr float NOISE_PIXELS = 100.0f;

		void PlacesIn(const ecs::Store &store, const gui::DrawList &list, std::vector<Place> &out) {
			out.clear();
			for (const gui::DrawCommand &command : list.Commands) {
				if (command.Kind != gui::DrawKind::Particles) continue;
				const auto *spatial = store.Get<gui::SpatialCanvas>(command.Collector);
				out.push_back(
					{command.Source,
					 command.Bounds,
					 spatial != nullptr ? spatial->Size : list.CanvasSize,
					 command.Rotation,
					 command.CornerRadius}
				);
			}
		}

		// `to / from` along each axis, and 1 along one that has no length.
		Vector2 Ratio(const Vector2 &from, const Vector2 &to) {
			return {
				from.X > 0.0f && to.X > 0.0f ? to.X / from.X : 1.0f,
				from.Y > 0.0f && to.Y > 0.0f ? to.Y / from.Y : 1.0f
			};
		}

		// Where a point of a canvas is after `point * Scale + Shift`.
		struct Mapping {
			Vector2 Scale{1.0f, 1.0f};
			Vector2 Shift;

			Vector2 At(const Vector2 &point) const {
				return {point.X * Scale.X + Shift.X, point.Y * Scale.Y + Shift.Y};
			}
		};

		// From one list's canvas to another's: what is somewhere in the parent stays there.
		Mapping Between(const Place &from, const Place &to) {
			const Vector2 scale = Ratio(from.Bounds.Max - from.Bounds.Min, to.Bounds.Max - to.Bounds.Min);
			return {
				scale,
				{to.Bounds.Min.X - from.Bounds.Min.X * scale.X, to.Bounds.Min.Y - from.Bounds.Min.Y * scale.Y}
			};
		}

		// Moves the live particles of a block. Their sizes and speeds stay in pixels.
		void MoveLive(ParticleSystem &pool, uint32_t index, const Mapping &mapping) {
			const EmitterBlock &block = pool.Blocks[index];
			for (uint32_t row = block.First; row < block.First + pool.RuntimeStates[index].Live; row++) {
				ParticleState &state = pool.States[row];
				state.LocalOffset.X *= mapping.Scale.X;
				state.LocalOffset.Z *= mapping.Scale.Y;
				const Vector2 at = mapping.At({state.Position.X, state.Position.Y});
				state.Position.X = at.X;
				state.Position.Y = at.Y;
				pool.Instances[row].Position = state.Position;
			}
		}

		// The block an emitter has, or `NO_SLOT`.
		uint32_t BlockOf(const ParticleSystem &pool, const InterfaceEmitterSlot &slot, Entity emitter) {
			return slot.Block < pool.Blocks.size() && pool.Blocks[slot.Block].Owner == emitter ? slot.Block
																							   : NO_SLOT;
		}

		void Release(ParticleSystem &pool, uint32_t index) {
			EmitterBlock &block = pool.Blocks[index];
			detail::Give(pool, block.First, block.Capacity);
			pool.FreeSlots.push_back(index);
			pool.Statistics.Blocks--;
			block.Capacity = 0;
			block.Owner = ecs::NULL_ENTITY;
			pool.RuntimeStates[index] = {};
		}

		// Gives an emitter a block with no rows yet.
		uint32_t Claim(InterfaceParticles &held, Entity emitter) {
			ParticleSystem &pool = held.Pool;
			uint32_t index;
			if (!pool.FreeSlots.empty()) {
				index = pool.FreeSlots.back();
				pool.FreeSlots.pop_back();
			} else {
				index = static_cast<uint32_t>(pool.Blocks.size());
				pool.Blocks.emplace_back();
				pool.SpawnStates.emplace_back();
				pool.RuntimeStates.emplace_back();
				held.Rows.emplace_back();
			}
			const uint32_t generation = pool.Blocks[index].Generation + 1;
			pool.Blocks[index] = {};
			pool.Blocks[index].Generation = generation;
			pool.Blocks[index].Owner = emitter;
			pool.Blocks[index].Flat = true;
			pool.RuntimeStates[index] = {};
			held.Rows[index] = {};
			pool.Statistics.Blocks++;
			return index;
		}

		// Makes room for `wanted` rows, moving those it has. Keeps what it has when the
		// pool is full, and then some births find no room.
		void MakeRoom(ParticleSystem &pool, uint32_t index, uint32_t wanted, uint32_t limit) {
			EmitterBlock &block = pool.Blocks[index];
			// Powers of two, so that one which grows a little each frame is not moved each frame.
			const uint32_t rows = std::min(std::bit_ceil(wanted), limit);
			if (block.Capacity >= wanted) {
				// It gives back what a burst or a higher rate took, and keeps twice what it
				// needs now, so that one which goes up and down does not trade rows each time.
				const uint32_t keep = std::min(rows * 2, limit);
				if (block.Capacity / 4 < rows || block.Capacity <= keep) return;
				detail::Give(pool, block.First + keep, block.Capacity - keep);
				block.Capacity = keep;
				return;
			}
			uint32_t first = 0;
			if (!detail::Take(pool, rows, first)) {
				pool.Statistics.EmittersRefused++;
				ENGINE_WARN_EVERY(
					5.0,
					"2D particle emitter {}: no {} rows left of the world's {}, so it makes fewer particles",
					block.Owner.Id,
					rows,
					pool.MaximumCapacity
				);
				// A burst belongs to the moment it was asked for, not to when rows come free.
				if (block.Capacity == 0) pool.RuntimeStates[index].Requested = 0;
				return;
			}
			const uint32_t live = pool.RuntimeStates[index].Live;
			std::copy_n(pool.States.begin() + block.First, live, pool.States.begin() + first);
			std::copy_n(pool.Instances.begin() + block.First, live, pool.Instances.begin() + first);
			detail::Give(pool, block.First, block.Capacity);
			block.First = first;
			block.Capacity = rows;
		}

		core::NumberRange Scaled(const core::NumberRange &range, float scale) {
			return {range.Minimum * scale, range.Maximum * scale};
		}

		// Copies what does not change from frame to frame from an emitter to its block.
		void CopySettings(
			const ecs::Store &store,
			const ParticleEmitter &emitter,
			const InterfaceEmitter &flat,
			float scale,
			ParticleSystem &pool,
			uint32_t index
		) {
			EmitterBlock &block = pool.Blocks[index];
			detail::RefreshRuntimeState(emitter, pool.RuntimeStates[index]);
			(void)detail::ApplyPlayback(store, emitter, block);
			block.Acceleration = {flat.Acceleration.X * scale, flat.Acceleration.Y * scale, 0.0f};
			block.RadialAcceleration = emitter.RadialAcceleration * scale;
			block.TangentialAcceleration = emitter.TangentialAcceleration * scale;
			block.MaxSpeed = emitter.MaxSpeed * scale;
			block.NoiseStrength = emitter.NoiseStrength * scale;
			block.NoiseFrequency =
				emitter.NoiseFrequency * 2.0f * std::numbers::pi_v<float> / (NOISE_PIXELS * scale);
			block.NoisePhase = {};
			SampleCurves(emitter, block.Curves);
			// The interface is drawn over the finished picture, which knows nothing above white.
			HoldToWhite(block.Curves);
			for (float *sizes : {block.Curves.Size, block.Curves.SizeSpread})
				for (uint32_t at = 0; at < CURVE_SAMPLES; at++)
					sizes[at] *= scale / InterfaceParticles::PIXELS_PER_SIZE;

			EmitterSpawnState &spawn = pool.SpawnStates[index];
			spawn = {};
			spawn.Flat = true;
			spawn.FlatShape = flat.Shape;
			spawn.FlatAim = flat.Aim;
			spawn.Emission = {
				std::sin(flat.EmissionAngle * RADIANS), 0.0f, std::cos(flat.EmissionAngle * RADIANS)
			};
			spawn.SpreadX = flat.Spread * RADIANS;
			spawn.Speed = Scaled(emitter.Speed, scale);
			spawn.Lifetime = emitter.Lifetime;
			spawn.Rotation = emitter.Rotation;
			spawn.RotationSpeed = emitter.RotationSpeed;
		}

		// A colour with what its flicker leaves of it.
		uint32_t Dimmed(uint32_t colour, float glow) {
			if (glow >= 1.0f) return colour;
			const auto share = static_cast<uint32_t>(std::max(glow, 0.0f) * 256.0f);
			uint32_t dimmed = colour & 0xFF000000u;
			for (uint32_t shift = 0; shift < 24; shift += 8)
				dimmed |= (((colour >> shift) & 0xFFu) * share >> 8) << shift;
			return dimmed;
		}

		// Lays an emitter's box in its parent.
		void PutInPlace(const InterfaceEmitter &flat, ParticleSystem &pool, uint32_t index, Row &row) {
			const Vector2 parent = row.At.Bounds.Max - row.At.Bounds.Min;
			const auto within = [&](const core::UDim2 &value) {
				return Vector2{
					value.X.Scale * parent.X + value.X.Offset * row.Scale,
					value.Y.Scale * parent.Y + value.Y.Offset * row.Scale
				};
			};
			const Vector2 from = within(flat.Position) - parent * 0.5f;
			const Vector2 size = within(flat.EmitterSize);
			const float turn = row.At.Rotation * RADIANS;
			row.Centre = row.At.Bounds.Center() + Vector2{
													  from.X * std::cos(turn) - from.Y * std::sin(turn),
													  from.X * std::sin(turn) + from.Y * std::cos(turn)
												  };
			// Its own X is right, its Z is up the screen, where Y is down, and its Y goes
			// into the screen, so that a turn about it is clockwise.
			static const CFrame CANVAS = CFrame::Angles(std::numbers::pi_v<float> * 0.5f, 0.0f, 0.0f);
			CFrame frame = CFrame::Angles(0.0f, 0.0f, turn) * CANVAS;
			frame.Position = {row.Centre.X, row.Centre.Y, 0.0f};
			pool.Blocks[index].Frame = frame;
			EmitterSpawnState &spawn = pool.SpawnStates[index];
			spawn.Half = {std::abs(size.X) * 0.5f, 0.0f, std::abs(size.Y) * 0.5f};
			spawn.Corner = row.At.Corner;
		}

		// Spreads the particles born in this step along the way their emitter came, so
		// that one which moves fast leaves a line and not a heap for each frame.
		void SpreadBirths(ParticleSystem &pool, uint32_t index, const Vector2 &moved) {
			const EmitterBlock &block = pool.Blocks[index];
			const uint32_t live = pool.RuntimeStates[index].Live;
			uint32_t born = 0;
			while (born < live && pool.States[block.First + live - 1 - born].Age == 0.0f)
				born++;
			for (uint32_t at = 0; at < born; at++) {
				const float back = (static_cast<float>(at) + 0.5f) / static_cast<float>(born);
				const uint32_t row = block.First + live - 1 - at;
				pool.States[row].Position.X -= moved.X * back;
				pool.States[row].Position.Y -= moved.Y * back;
				pool.Instances[row].Position = pool.States[row].Position;
			}
		}

		// Whether an emitter keeps its block with no particle alive. One whose particles
		// take some of its movement has to be followed before the first of them.
		bool KeepsBlock(const ParticleEmitter &emitter) {
			const bool emits = emitter.Enabled && emitter.TimeScale > 0.0f &&
							   (emitter.Rate > 0.0f || emitter.RateOverDistance > 0.0f);
			return emits || emitter.VelocityInheritance != 0.0f;
		}

		InterfaceParticles &PoolOf(ecs::Store &store) {
			if (auto *held = store.ResourceMutable<InterfaceParticles>()) return *held;
			// Rows written before this have no dirty bits, and need none: a block is
			// stale when it is claimed.
			store.Observe<ParticleEmitter>();
			store.Observe<InterfaceEmitter>();
			InterfaceParticles made;
			made.Pool.Capacity = FIRST_ROWS;
			made.Pool.MaximumCapacity = MAX_INTERFACE_PARTICLES;
			made.Pool.BlockCeiling = MAX_INTERFACE_EMITTER_PARTICLES;
			made.Pool.Instances.resize(FIRST_ROWS);
			made.Pool.States.resize(FIRST_ROWS);
			store.SetResource(std::move(made));
			return *store.ResourceMutable<InterfaceParticles>();
		}
	}

	InterfaceEmitterSlot &detail::InterfaceSlotOf(ecs::Store &store, Entity emitter) {
		if (!store.Has<InterfaceEmitterSlot>(emitter)) store.Set(emitter, InterfaceEmitterSlot{});
		return *store.GetMutable<InterfaceEmitterSlot>(emitter);
	}

	ParticleStatistics
	StepInterfaceParticles(ecs::Store &store, const gui::DrawList &list, uint64_t signature, double seconds) {
		if (store.CountMatching<InterfaceEmitter>() == 0) {
			if (const auto *held = store.Resource<InterfaceParticles>();
				held != nullptr && held->Pool.Statistics.Blocks > 0) {
				InterfaceParticles &emptied = *store.ResourceMutable<InterfaceParticles>();
				for (uint32_t index = 0; index < emptied.Pool.Blocks.size(); index++)
					if (emptied.Pool.Blocks[index].Owner != ecs::NULL_ENTITY) Release(emptied.Pool, index);
			}
			return {};
		}
		ENGINE_PROFILE_CAT("step interface particles", core::ProfileCategory::Particles);

		InterfaceParticles &held = PoolOf(store);
		ParticleSystem &pool = held.Pool;
		pool.Statistics.EmittersRefused = 0;
		const double passed = std::clamp(seconds - held.Stepped, 0.0, LONGEST_STEP);
		const float delta = held.Stepped > 0.0 ? static_cast<float>(passed) : 0.0f;
		held.Stepped = std::max(held.Stepped, seconds);
		held.Time += static_cast<double>(delta);

		if (signature == 0 || signature != held.PlacesOf) {
			PlacesIn(store, list, held.Places);
			held.PlacesOf = signature;
		}

		if (!held.Places.empty()) ENGINE_DELTA("effects.interface.particles.step");
		const auto stale = [&](Entity entity) {
			const InterfaceEmitterSlot *slot = store.Get<InterfaceEmitterSlot>(entity);
			if (slot == nullptr) return;
			if (const uint32_t index = BlockOf(pool, *slot, entity); index != NO_SLOT)
				held.Rows[index].Stale = true;
		};
		detail::VisitWrittenSince<const ParticleEmitter>(
			store, held.EmitterVersion, [&](Entity entity, const ParticleEmitter &) { stale(entity); }
		);
		detail::VisitWrittenSince<const InterfaceEmitter>(
			store, held.InterfaceVersion, [&](Entity entity, const InterfaceEmitter &) { stale(entity); }
		);
		const auto *textures = store.Resource<scene::TextureCatalogue>();
		if (const uint64_t revision = textures == nullptr ? 0 : textures->Revision;
			revision != held.TextureRevision) {
			held.TextureRevision = revision;
			for (Row &row : held.Rows)
				row.Stale = true;
		}

		// The rows of those that are gone serve the bursts of this very frame.
		for (uint32_t index = 0; index < pool.Blocks.size(); index++) {
			const Entity owner = pool.Blocks[index].Owner;
			if (owner != ecs::NULL_ENTITY && !store.Has<ParticleEmitter>(owner)) Release(pool, index);
		}

		for (const Place &place : held.Places) {
			if (!store.Has<InterfaceEmitter>(place.Emitter)) continue;
			InterfaceEmitterSlot *slot = &detail::InterfaceSlotOf(store, place.Emitter);
			const ParticleEmitter *emitter = store.Get<ParticleEmitter>(place.Emitter);
			const InterfaceEmitter *flat = store.Get<InterfaceEmitter>(place.Emitter);
			if (emitter == nullptr) continue;

			slot->Waited = 0.0f;
			uint32_t index = BlockOf(pool, *slot, place.Emitter);
			if (index != NO_SLOT) {
				Row &drawn = held.Rows[index];
				drawn.Seen = held.Time;
				// Another list moves it, and this one only draws it.
				if (drawn.List != &list && held.Time - drawn.Shown <= LAPSE) continue;
			} else {
				slot->ClearRequested = false;
				if (!KeepsBlock(*emitter) && slot->Requested == 0) continue;
				index = slot->Block = Claim(held, place.Emitter);
				held.Rows[index].Seen = held.Time;
			}
			EmitterRuntime &runtime = pool.RuntimeStates[index];
			Row &row = held.Rows[index];
			if (std::exchange(slot->ClearRequested, false)) runtime.Live = 0;

			const auto *parent = store.Get<gui::Resolved>(store.ParentOf(place.Emitter));
			const float scale = parent != nullptr && parent->Scale > 0.0f ? parent->Scale : 1.0f;
			const bool rewrite = row.Stale || row.Scale != scale;
			const bool moved = row.At.Bounds.Min != place.Bounds.Min ||
							   row.At.Bounds.Max != place.Bounds.Max || row.At.Canvas != place.Canvas ||
							   row.At.Rotation != place.Rotation || row.At.Corner != place.Corner;
			const Place before = row.At;
			const Vector2 centre = row.Centre;
			const double away = held.Time - row.Shown;
			const bool shown = row.Shown >= 0.0;
			const bool taken = std::exchange(row.List, &list) != &list;
			// One that was not drawn starts here, however far off it was.
			const bool followed = shown && !taken && away <= LAPSE;
			row.Shown = held.Time;
			if (rewrite || moved) {
				row.At = place;
				row.Scale = scale;
				if (rewrite) CopySettings(store, *emitter, *flat, scale, pool, index);
				PutInPlace(*flat, pool, index, row);
				row.Stale = false;
				if (taken && shown) MoveLive(pool, index, Between(before, place));
				row.Moved = followed ? row.Moved + (row.Centre - centre) : Vector2{};
				if (followed && before.Canvas != place.Canvas) {
					// A canvas in studs has more pixels as the camera comes closer, and a screen
					// can be resized. An element still in it keeps either its share of the canvas
					// or its pixels, so the way it went is the shorter by the two readings.
					const Vector2 ratio = Ratio(before.Canvas, place.Canvas);
					Mapping mapping;
					const auto read = [](float from, float to, float share, float &by, float &way) {
						if (std::abs(to - from * share) >= std::abs(to - from)) return;
						by = share;
						way += from - from * share;
					};
					read(centre.X, row.Centre.X, ratio.X, mapping.Scale.X, row.Moved.X);
					read(centre.Y, row.Centre.Y, ratio.Y, mapping.Scale.Y, row.Moved.Y);
					MoveLive(pool, index, mapping);
				}
			}
			// By the time since this list moved it last: others may have stepped in between.
			if (emitter->VelocityInheritance != 0.0f && delta > 0.0f) {
				const float took = followed ? static_cast<float>(std::max(away, 0.0)) : delta;
				const Vector2 carried =
					took > 0.0f ? row.Moved * (emitter->VelocityInheritance / took) : Vector2{};
				pool.SpawnStates[index].Inherited = {carried.X, carried.Y, 0.0f};
			}
			if (emitter->Enabled && emitter->RateOverDistance > 0.0f) {
				row.Travelled += row.Moved.Magnitude() / scale * emitter->RateOverDistance;
				const float whole = std::floor(row.Travelled);
				row.Travelled -= whole;
				runtime.Requested += static_cast<uint32_t>(std::min(whole, 4096.0f));
			}
			runtime.Requested = static_cast<uint32_t>(std::min<uint64_t>(
				uint64_t(runtime.Requested) + std::exchange(slot->Requested, 0u), pool.BlockCeiling
			));

			const uint32_t limit =
				emitter->MaxParticles > 0
					? std::min(static_cast<uint32_t>(emitter->MaxParticles), pool.BlockCeiling)
					: pool.BlockCeiling;
			if (pool.Blocks[index].Capacity > limit) {
				runtime.Live = std::min(runtime.Live, limit);
				detail::Give(pool, pool.Blocks[index].First + limit, pool.Blocks[index].Capacity - limit);
				pool.Blocks[index].Capacity = limit;
			}
			const auto due = static_cast<uint32_t>(std::ceil(runtime.ContinuousRate * delta));
			const auto wanted = static_cast<uint32_t>(
				std::min<uint64_t>(uint64_t(runtime.Live) + runtime.Requested + due + 1, limit)
			);
			// One that is off is only asked for bursts, and needs no room for its rate.
			MakeRoom(
				pool,
				index,
				emitter->Enabled ? detail::BlockSizeFor(*emitter, wanted, pool.BlockCeiling) : wanted,
				limit
			);
		}

		for (uint32_t index = 0; index < pool.Blocks.size(); index++) {
			const Entity owner = pool.Blocks[index].Owner;
			if (owner == ecs::NULL_ENTITY) continue;
			const EmitterRuntime &runtime = pool.RuntimeStates[index];
			const bool gone = held.Time - held.Rows[index].Seen > INTERFACE_EMITTER_GRACE ||
							  (runtime.Live == 0 && runtime.Requested == 0 &&
							   !KeepsBlock(*store.Get<ParticleEmitter>(owner)));
			if (gone) Release(pool, index);
		}
		// A burst asked of an emitter nobody draws is not kept for when it is shown.
		store.Each<InterfaceEmitterSlot>([&](Entity, InterfaceEmitterSlot &slot) {
			if (slot.Requested == 0 && !slot.ClearRequested) return;
			slot.Waited += delta;
			if (slot.Waited <= static_cast<float>(INTERFACE_EMITTER_GRACE)) return;
			slot.Requested = 0;
			slot.ClearRequested = false;
			slot.Waited = 0.0f;
		});

		if (delta <= 0.0f || pool.Statistics.Blocks == 0) return pool.Statistics;
		const ParticleStatistics counted = detail::StepPool(pool, textures, delta);
		for (uint32_t index = 0; index < pool.Blocks.size(); index++) {
			Row &row = held.Rows[index];
			const Vector2 moved = std::exchange(row.Moved, Vector2{});
			if (pool.Blocks[index].Owner != ecs::NULL_ENTITY && !pool.Blocks[index].Locked &&
				moved != Vector2{})
				SpreadBirths(pool, index, moved);
		}
		core::Metrics::SetGauge("effects.interface_particles.live", static_cast<double>(counted.Live));
		core::FrameGraph::Count(
			"interface particles", core::ProfileCategory::Particles, static_cast<double>(counted.Live)
		);
		return counted;
	}

	void CollectInterfaceParticles(
		const ecs::Store &store, const gui::DrawList &list, uint64_t signature, InterfaceParticleFrame &out
	) {
		out.Particles.clear();
		out.Runs.clear();
		const auto *held = store.Resource<InterfaceParticles>();
		if (held == nullptr || held->Pool.Statistics.Blocks == 0) return;
		ENGINE_PROFILE_CAT("collect interface particles", core::ProfileCategory::Particles);
		ENGINE_DELTA("effects.interface.particles.collect");

		std::vector<Place> scanned;
		const bool known = signature != 0 && signature == held->PlacesOf;
		if (!known) PlacesIn(store, list, scanned);
		const ParticleSystem &pool = held->Pool;
		// The birth number above the place in the block, so one plain sort orders the oldest first.
		std::vector<uint64_t> order;
		for (const Place &place : known ? held->Places : scanned) {
			const ParticleEmitter *emitter = store.Get<ParticleEmitter>(place.Emitter);
			const InterfaceEmitter *flat = store.Get<InterfaceEmitter>(place.Emitter);
			const InterfaceEmitterSlot *slot = store.Get<InterfaceEmitterSlot>(place.Emitter);
			if (emitter == nullptr || flat == nullptr || slot == nullptr) continue;
			const uint32_t index = BlockOf(pool, *slot, place.Emitter);
			if (index == NO_SLOT || pool.RuntimeStates[index].Live == 0) continue;

			// The canvas of the list that moves them may be another than this one's.
			const Mapping mapping = Between(held->Rows[index].At, place);
			const uint32_t live = pool.RuntimeStates[index].Live;
			const std::span<const ParticleState> states(pool.States.data() + pool.Blocks[index].First, live);
			const std::span<const ParticleInstance> instances(
				pool.Instances.data() + pool.Blocks[index].First, live
			);
			order.resize(live);
			for (uint32_t at = 0; at < live; at++)
				order[at] = uint64_t(states[at].Seed) << 32 | at;
			// Those that add or multiply come out the same in any order.
			if (flat->Blend == ParticleBlend::Normal) std::sort(order.data(), order.data() + live);

			out.Runs.push_back(
				{.Emitter = place.Emitter,
				 .First = static_cast<uint32_t>(out.Particles.size()),
				 .Count = live,
				 .Texture = emitter->Texture,
				 .Side = FlipbookSide(emitter->Flipbook),
				 .Blend = flat->Blend,
				 .Soft = emitter->SoftParticles}
			);
			for (const uint64_t key : order) {
				const auto at = static_cast<uint32_t>(key);
				const ParticleInstance &from = instances[at];
				const Vector3 &velocity = states[at].Velocity;
				float turn = static_cast<float>(from.RotationAndCell & 0xFFFFu) *
							 (2.0f * std::numbers::pi_v<float> / 65536.0f);
				if (flat->AlignToVelocity && (velocity.X != 0.0f || velocity.Y != 0.0f))
					turn += std::atan2(velocity.X, -velocity.Y);
				out.Particles.push_back(
					{.Position = mapping.At({from.Position.X, from.Position.Y}),
					 .Size = Vector2{UnpackParticleWidth(from.Size), UnpackParticleHeight(from.Size)} *
							 InterfaceParticles::PIXELS_PER_SIZE,
					 .Turn = turn,
					 .Colour = Dimmed(from.Colour, from.Glow),
					 .Cell = from.RotationAndCell >> 16}
				);
			}
		}
	}

	bool AdvanceInterfaceParticles(
		ecs::Store &store,
		const gui::DrawList &list,
		uint64_t signature,
		double seconds,
		InterfaceParticleFrame &frame
	) {
		ENGINE_PROFILE_CAT("interface particles", core::ProfileCategory::Particles);
		const bool had = !frame.Runs.empty();
		StepInterfaceParticles(store, list, signature, seconds);
		CollectInterfaceParticles(store, list, signature, frame);
		return had || !frame.Runs.empty();
	}
}
