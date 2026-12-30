#include "StandingMoves.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/AuthoredAffordance.hpp>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

namespace engine::physics {

	namespace {
		// One collider as a question held it. Its geometry is compared by address and
		// never read: another bake at the same place has another edition, and another fit
		// of the same bake has another bound.
		struct HeldShape {
			uint64_t Owner = 0;
			uint64_t Edition = 0;
			const void *Geometry = nullptr;
			scene::ShapeKind Kind = scene::ShapeKind::Box;
			// The frame, the extent and the bound of the geometry in its own space.
			std::array<float, 16> Numbers{};
		};

		template <size_t Count>
		bool SameBits(const std::array<float, Count> &one, const std::array<float, Count> &other) {
			return std::memcmp(one.data(), other.data(), sizeof(one)) == 0;
		}

		HeldShape HeldOf(const SolidShape &solid) {
			const ShapeInstance &shape = solid.Shape;
			HeldShape held{solid.Owner.Id, solid.Edition, nullptr, shape.Shape, {}};
			core::AABB bounds{};
			if (shape.Hull != nullptr) {
				held.Geometry = shape.Hull;
				bounds = shape.Hull->Bounds;
			} else if (shape.Mesh != nullptr) {
				held.Geometry = shape.Mesh;
				bounds = shape.Mesh->Bounds;
			} else if (shape.Compound != nullptr) {
				held.Geometry = shape.Compound;
				bounds = shape.Compound->Bounds;
			}
			held.Numbers = {
				shape.Frame.Position.X,
				shape.Frame.Position.Y,
				shape.Frame.Position.Z,
				shape.Frame.QuaternionX,
				shape.Frame.QuaternionY,
				shape.Frame.QuaternionZ,
				shape.Frame.QuaternionW,
				shape.Extent.X,
				shape.Extent.Y,
				shape.Extent.Z,
				bounds.Minimum.X,
				bounds.Minimum.Y,
				bounds.Minimum.Z,
				bounds.Maximum.X,
				bounds.Maximum.Y,
				bounds.Maximum.Z,
			};
			return held;
		}

		bool Same(const HeldShape &one, const HeldShape &other) {
			return one.Owner == other.Owner && one.Edition == other.Edition &&
				   one.Geometry == other.Geometry && one.Kind == other.Kind &&
				   SameBits(one.Numbers, other.Numbers);
		}

		struct HeldMove {
			bool Used = false;
			uint64_t Body = 0;
			std::array<float, 21> Numbers{};
			std::vector<HeldShape> Shapes;
			CharacterMoveResult Answer;

			bool Answers(const StandingQuestion &question) const {
				return Used && Body == question.Body && SameBits(Numbers, question.Numbers) &&
					   std::ranges::equal(
						   Shapes, question.Shapes, [](const HeldShape &held, const SolidShape &asked) {
							   return Same(held, HeldOf(asked));
						   }
					   );
			}
		};

		// The two last moves of one body in one world: a client asks from where it
		// predicts and from where the server last had the body.
		struct Place {
			std::mutex Lock;
			std::array<HeldMove, 2> Moves;
			size_t Next = 0;
		};

		// Shared by the threads, because a world is stepped by whichever has the time.
		std::array<Place, 256> &Places() {
			static std::array<Place, 256> places;
			return places;
		}

		// The store only spreads the worlds over the places. What it is chosen by never
		// reaches an answer.
		Place &PlaceOf(const ecs::Store &store, uint64_t body) {
			const auto world = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&store)) >> 4;
			const uint64_t mixed = (body * 0x9E3779B97F4A7C15ull) ^ (world * 0xC2B2AE3D27D4EB4Full);
			return Places()[mixed >> 56];
		}
	}

	std::optional<CharacterMoveResult>
	FindStandingMove(const ecs::Store &store, const StandingQuestion &question) {
		std::optional<CharacterMoveResult> found;
		{
			Place &place = PlaceOf(store, question.Body);
			const std::lock_guard<std::mutex> held(place.Lock);
			for (const HeldMove &move : place.Moves)
				if (move.Answers(question)) {
					found = move.Answer;
					break;
				}
		}
		if (!found) return found;
		for (size_t index = 0; index < found->HitCount; ++index) {
			CharacterHit &hit = found->Hits[index];
			hit.Climbable =
				scene::ActiveAffordance(store, hit.Entity, scene::AuthoredAffordanceKind::Climbable) !=
				nullptr;
		}
		return found;
	}

	void KeepStandingMove(
		const ecs::Store &store, const StandingQuestion &question, const CharacterMoveResult &answer
	) {
		Place &place = PlaceOf(store, question.Body);
		const std::lock_guard<std::mutex> held(place.Lock);
		HeldMove &move = place.Moves[place.Next];
		place.Next = (place.Next + 1) % place.Moves.size();
		move.Used = true;
		move.Body = question.Body;
		move.Numbers = question.Numbers;
		move.Shapes.clear();
		for (const SolidShape &shape : question.Shapes)
			move.Shapes.push_back(HeldOf(shape));
		move.Answer = answer;
	}

	void ForgetStandingMoves() {
		for (Place &place : Places()) {
			const std::lock_guard<std::mutex> held(place.Lock);
			for (HeldMove &move : place.Moves)
				move.Used = false;
		}
	}
}
