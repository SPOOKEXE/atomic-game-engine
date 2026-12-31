// See `engine/scene/foliage/Trample.hpp`.

#include "../characters/BakedBytes.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/foliage/Trample.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/Viewers.hpp>
#include <engine/world/WallClock.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <span>
#include <type_traits>
#include <unordered_set>
#include <utility>

namespace engine::scene {
	namespace {
		using core::Vector3;
		using ecs::Entity;

		// Metres of a way that become one stamp. The plants round a body are held down by the
		// body itself for longer than this, so nobody sees one arrive.
		constexpr double STRIP = 0.75;
		// A way shorter than this is no way.
		constexpr double LEAST_WAY = 0.1;
		// Seconds after which somebody who stopped has their last piece pressed.
		constexpr double RESTS = 0.25;
		// Who goes further than this in a tick did not walk.
		constexpr double JUMP = 6.0;
		// How far from a viewer characters are followed.
		constexpr float WALKER_REACH = 256.0f;
		// What moves slower than this, in metres a second, or is smaller across, in metres,
		// is not taken in.
		constexpr float LEAST_SPEED = 0.15f, LEAST_SIDE = 0.06f;
		// How far apart the boxes of two moving parts of one model may be to be one thing, and
		// how long such a thing gets.
		constexpr float JOINED = 0.3f, LONGEST_BODY = 12.0f;
		// Half as wide as this presses as hard as a character.
		constexpr float HEAVY_SIDE = 0.35f;
		// How far above or below a stamp ground still counts as the same.
		constexpr float SAME_FLOOR = 1.5f;

		float Smooth(float low, float high, float value) {
			const float share = std::clamp((value - low) / (high - low), 0.0f, 1.0f);
			return share * share * (3.0f - 2.0f * share);
		}

		std::array<double, 3> PlaceOf(const world::WorldOrigin &origin, const Vector3 &position) {
			const world::WorldPoint point = world::WorldPointOf(origin, position);
			return {point.X, point.Y, point.Z};
		}

		double Apart(const std::array<double, 3> &a, const std::array<double, 3> &b) {
			return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
		}

		// A part's box about its middle.
		struct Box {
			Entity Part;
			Vector3 Middle;
			// Up where it is, its longest level direction, half its length along that and across, and
			// half its height.
			Vector3 Up = Vector3::YAxis, Along{1.0f, 0.0f, 0.0f};
			float Length = 0.0f, Width = 0.0f, Height = 0.0f;
			// Half of the box round it along the world's axes.
			Vector3 Half;
		};

		// How far a part reaches in a direction from its middle.
		float ReachOf(const std::array<Vector3, 3> &arms, ShapeKind shape, const Vector3 &way) {
			const float x = std::abs(arms[0].Dot(way)), y = std::abs(arms[1].Dot(way)),
						z = std::abs(arms[2].Dot(way));
			if (shape == ShapeKind::Sphere) return std::sqrt(x * x + y * y + z * z);
			// A log that rolls is as wide at every turn.
			if (shape == ShapeKind::Cylinder || shape == ShapeKind::Capsule) return y + std::hypot(x, z);
			return x + y + z;
		}

		// How long the level part of an arm is, and which way it goes.
		float LevelOf(const Vector3 &arm, const Vector3 &up, Vector3 &way) {
			const bool flat = up == Vector3::YAxis;
			const Vector3 level = flat ? Vector3{arm.X, 0.0f, arm.Z} : arm - up * arm.Dot(up);
			const float length = flat ? std::hypot(arm.X, arm.Z) : level.Magnitude();
			way = {level.X / length, level.Y / length, level.Z / length};
			return length;
		}

		bool BoxOf(const ecs::Store &store, const WorldGravity &pulls, Entity part, Box &box) {
			const auto *transform = store.Get<Transform>(part);
			const auto *bounds = store.Get<Bounds>(part);
			if (transform == nullptr || bounds == nullptr) return false;
			const auto *body = store.Get<Collider>(part);
			const ShapeKind shape = body != nullptr ? body->Shape : ShapeKind::Box;
			const core::CFrame &frame = transform->Frame;
			const Vector3 half = bounds->HalfExtent;
			const std::array<Vector3, 3> arms{
				frame.VectorToWorldSpace({half.X, 0.0f, 0.0f}),
				frame.VectorToWorldSpace({0.0f, half.Y, 0.0f}),
				frame.VectorToWorldSpace({0.0f, 0.0f, half.Z})
			};
			const float size = half.X + half.Y + half.Z;
			if (!std::isfinite(frame.Position.X + frame.Position.Y + frame.Position.Z + size)) return false;
			box.Part = part;
			box.Middle = frame.Position;
			box.Up = pulls.UpAt(box.Middle);
			box.Along = TrampleChart::Of(box.Up).X;
			float longest = 1e-4f;
			for (const Vector3 &arm : arms) {
				Vector3 way;
				const float level = LevelOf(arm, box.Up, way);
				if (level <= longest) continue;
				longest = level;
				box.Along = way;
			}
			box.Length = ReachOf(arms, shape, box.Along);
			box.Width = ReachOf(arms, shape, box.Along.Cross(box.Up));
			box.Height = ReachOf(arms, shape, box.Up);
			box.Half = {
				ReachOf(arms, shape, {1.0f, 0.0f, 0.0f}),
				ReachOf(arms, shape, {0.0f, 1.0f, 0.0f}),
				ReachOf(arms, shape, {0.0f, 0.0f, 1.0f})
			};
			return true;
		}

		// The ground under some parts that are one thing, along the longest of them.
		bool TreadOf(std::span<const Box> boxes, Entity source, TrampleTread &tread) {
			if (boxes.empty()) return false;
			const Box &main = *std::ranges::max_element(boxes, {}, [](const Box &box) {
				return box.Length * box.Width * box.Height;
			});
			const Vector3 along = main.Along, across = along.Cross(main.Up);
			float low[3]{1e30f, 1e30f, 1e30f}, high[3]{-1e30f, -1e30f, -1e30f};
			for (const Box &box : boxes) {
				const float turn = std::abs(box.Along.Dot(along));
				const float side = std::sqrt(std::max(1.0f - turn * turn, 0.0f));
				const float half[3]{
					box.Length * turn + box.Width * side, box.Height, box.Length * side + box.Width * turn
				};
				const Vector3 off = box.Middle - main.Middle;
				const float middle[3]{off.Dot(along), off.Dot(main.Up), off.Dot(across)};
				for (size_t axis = 0; axis < 3; ++axis) {
					low[axis] = std::min(low[axis], middle[axis] - half[axis]);
					high[axis] = std::max(high[axis], middle[axis] + half[axis]);
				}
			}
			const float length = 0.5f * (high[0] - low[0]), width = 0.5f * (high[2] - low[2]);
			tread.Source = source;
			tread.Feet = main.Middle + along * (0.5f * (low[0] + high[0])) +
						 across * (0.5f * (low[2] + high[2])) + main.Up * low[1];
			tread.Side = std::min(length, width);
			tread.Axis = (length > width ? along : across) * (std::max(length, width) - tread.Side);
			tread.Tall = high[1] - low[1];
			tread.Walks = false;
			return tread.Side >= LEAST_SIDE;
		}

		bool Touch(const Box &a, const Box &b) {
			return std::abs(a.Middle.X - b.Middle.X) <= a.Half.X + b.Half.X + JOINED &&
				   std::abs(a.Middle.Y - b.Middle.Y) <= a.Half.Y + b.Half.Y + JOINED &&
				   std::abs(a.Middle.Z - b.Middle.Z) <= a.Half.Z + b.Half.Z + JOINED;
		}

		// The outermost model a part is in, or the part. Null for a part of a character.
		Entity WholeOf(const ecs::Store &store, Entity part, const std::unordered_set<uint64_t> &people) {
			static const ecs::ClassId model = ModelClass();
			Entity whole = part;
			for (Entity up = store.ParentOf(part); up != ecs::NULL_ENTITY; up = store.ParentOf(up)) {
				if (people.contains(up.Id)) return ecs::NULL_ENTITY;
				if (store.IsA(up, model)) whole = up;
			}
			return whole;
		}

		// Finds the moving things near the viewers. Only parts that are awake are looked at, so
		// a world where nothing moves has none.
		void FindBodies(ecs::Store &store, std::span<const Vector3> viewers, TrampleMemory &memory) {
			const WorldGravity pulls = WorldGravityOf(store);
			std::vector<Box> moving;
			const auto near = [&](const Vector3 &place) {
				float least = 1e30f;
				for (const Vector3 &viewer : viewers)
					least = std::min(least, (viewer - place).Magnitude());
				return least;
			};
			store.Query<const Motion, const Transform>().Without<OutsideWorld>().Without<Suspended>().Each(
				[&](Entity part, const Motion &motion, const Transform &transform) {
					if (motion.Linear.MagnitudeSquared() < LEAST_SPEED * LEAST_SPEED ||
						near(transform.Frame.Position) > TRAMPLE_BODY_REACH || !store.Has<Simulated>(part))
						return;
					const auto *body = store.Get<Collider>(part);
					Box box;
					if (body == nullptr || body->Trigger || !BoxOf(store, pulls, part, box)) return;
					if (std::min(box.Length, box.Width) >= LEAST_SIDE) moving.push_back(box);
				}
			);
			const auto known = [&](Entity part) {
				return std::ranges::any_of(memory.Bodies, [&](const TrampleMemory::Body &body) {
					return std::ranges::find(body.Parts, part) != body.Parts.end();
				});
			};
			std::erase_if(moving, [&](const Box &box) { return known(box.Part); });
			if (!moving.empty()) {
				std::unordered_set<uint64_t> people;
				store.Each<const Humanoid>([&](Entity humanoid, const Humanoid &) {
					people.insert(store.ParentOf(humanoid).Id);
				});
				// Parts of one model that touch are one thing. A model may also be a heap of crates.
				std::map<uint64_t, std::vector<Box>> models;
				for (const Box &box : moving)
					if (const Entity whole = WholeOf(store, box.Part, people); whole != ecs::NULL_ENTITY)
						models[whole.Id].push_back(box);
				for (auto &[whole, boxes] : models) {
					std::ranges::sort(boxes, [](const Box &a, const Box &b) {
						const float left = a.Length * a.Width * a.Height,
									right = b.Length * b.Width * b.Height;
						return left != right ? left > right : a.Part.Id < b.Part.Id;
					});
					while (!boxes.empty()) {
						std::vector<Box> thing{boxes.front()};
						boxes.erase(boxes.begin());
						for (size_t at = 0; at < thing.size(); ++at)
							std::erase_if(boxes, [&](const Box &box) {
								if ((box.Middle - thing.front().Middle).Magnitude() + box.Length >
										0.5f * LONGEST_BODY ||
									!Touch(thing[at], box))
									return false;
								thing.push_back(box);
								return true;
							});
						TrampleMemory::Body &body = memory.Bodies.emplace_back();
						body.Source = thing.front().Part;
						for (const Box &box : thing)
							body.Parts.push_back(box.Part);
					}
				}
			}

			// The nearest stay, and a large thing counts as nearer than a small one.
			std::vector<std::pair<float, size_t>> order;
			std::vector<TrampleMemory::Body> kept;
			for (size_t at = 0; at < memory.Bodies.size(); ++at) {
				TrampleMemory::Body &body = memory.Bodies[at];
				std::erase_if(body.Parts, [&](Entity part) {
					return !store.Alive(part) || store.Has<OutsideWorld>(part);
				});
				Box box;
				if (body.Parts.empty() || !BoxOf(store, pulls, body.Parts.front(), box)) continue;
				const float away = near(box.Middle);
				if (away > 1.25f * TRAMPLE_BODY_REACH) continue;
				// What came off lies somewhere else and is found again by itself.
				std::erase_if(body.Parts, [&](Entity part) {
					Box other;
					return !BoxOf(store, pulls, part, other) ||
						   (other.Middle - box.Middle).Magnitude() + other.Length > LONGEST_BODY;
				});
				if (body.Parts.empty()) continue;
				order.emplace_back(away - 4.0f * std::min(box.Length + box.Width, 5.0f), at);
			}
			std::ranges::sort(order);
			if (order.size() > MAXIMUM_TRAMPLE_BODIES) order.resize(MAXIMUM_TRAMPLE_BODIES);
			for (const auto &[rank, at] : order)
				kept.push_back(std::move(memory.Bodies[at]));
			memory.Bodies = std::move(kept);
		}

		TrampleStamp
		StampOf(const TrampleMemory::Walker &walker, const std::array<double, 3> &to, double seconds) {
			TrampleStamp stamp;
			stamp.From = walker.From;
			stamp.Way = {
				float(to[0] - walker.From[0]), float(to[1] - walker.From[1]), float(to[2] - walker.From[2])
			};
			stamp.Axis = walker.Axis;
			stamp.Side = walker.Side;
			stamp.Strength = walker.Strength;
			stamp.Seconds = seconds;
			return stamp;
		}

		// Presses what is left of somebody's way.
		void Finish(TrampleTrail &trail, TrampleMemory::Walker &walker) {
			if (Apart(walker.From, walker.At) > LEAST_WAY)
				trail.Press(StampOf(walker, walker.At, trail.Seconds));
			walker.From = walker.At;
		}

		void
		FollowWalker(TrampleMemory &memory, const TrampleTread &tread, const std::array<double, 3> &place) {
			TrampleTrail &trail = memory.Trail;
			auto known = std::ranges::find(memory.Walkers, tread.Source, &TrampleMemory::Walker::Source);
			if (known == memory.Walkers.end()) {
				TrampleMemory::Walker &made = memory.Walkers.emplace_back();
				made.Source = tread.Source;
				made.From = made.At = place;
				made.Rests = trail.Seconds;
				known = std::prev(memory.Walkers.end());
			}
			TrampleMemory::Walker &walker = *known;
			walker.Here = true;
			const double step = Apart(walker.At, place);
			if (step > JUMP) {
				Finish(trail, walker);
				walker.From = place;
			}
			if (step > 1e-4) walker.Rests = trail.Seconds;
			walker.At = place;
			walker.Axis = tread.Axis;
			walker.Side = tread.Side;
			walker.Strength = tread.Walks ? 1.0f : std::clamp(tread.Side / HEAVY_SIDE, 0.4f, 1.0f);
			if (Apart(walker.From, place) >= STRIP || trail.Seconds - walker.Rests >= RESTS)
				Finish(trail, walker);
		}

		// Presses what the authority's scripts did since the last look. An authority presses its own
		// at once, but for those from before anything here was remembered.
		void HearCalls(ecs::Store &store, TrampleMemory &memory) {
			const auto *calls = store.Resource<TrampleCalls>();
			if (calls == nullptr) return;
			// An authority that started again counts anew.
			if (memory.Heard > calls->Next) memory.Heard = 0;
			if (calls->Next - memory.Heard > MAXIMUM_TRAMPLE_CALLS)
				memory.Heard = calls->Next - MAXIMUM_TRAMPLE_CALLS;
			for (; memory.Heard < calls->Next; ++memory.Heard) {
				const TrampleCall &call = calls->Ring[memory.Heard % MAXIMUM_TRAMPLE_CALLS];
				if (!std::isfinite(call.At[0] + call.At[1] + call.At[2] + call.Radius + call.Strength) ||
					!std::isfinite(calls->Step))
					continue;
				TrampleStamp stamp;
				stamp.From = call.At;
				stamp.Side = std::clamp(call.Radius, 0.0f, MAXIMUM_TRAMPLE_RADIUS);
				stamp.Strength = std::clamp(call.Strength, 0.0f, 1.0f);
				// Who joins late finds them as old as they are.
				const double age = world::SecondsSinceTick(store, call.Tick, calls->Step, !store.AdoptOnly());
				if (age < TRAMPLE_WORN * memory.Trail.Longest) {
					stamp.Seconds = memory.Trail.Seconds - age;
					memory.Trail.Press(stamp);
				}
			}
		}
	}

	TrampleChart TrampleChart::Of(const Vector3 &up) {
		TrampleChart chart;
		if (up == Vector3::YAxis) return chart;
		const core::CFrame upright = UprightOf(up);
		chart.X = upright.VectorToWorldSpace({1.0f, 0.0f, 0.0f});
		chart.Up = up;
		chart.Z = upright.VectorToWorldSpace({0.0f, 0.0f, 1.0f});
		return chart;
	}

	Vector3 TrampleChart::Into(const Vector3 &world) const {
		return Flat() ? world : Vector3{world.Dot(X), world.Dot(Up), world.Dot(Z)};
	}

	std::array<double, 3> TrampleChart::Into(const std::array<double, 3> &world) const {
		if (Flat()) return world;
		const auto along = [&](const Vector3 &way) {
			return world[0] * double(way.X) + world[1] * double(way.Y) + world[2] * double(way.Z);
		};
		return {along(X), along(Up), along(Z)};
	}

	TrampleStamp TrampleChart::Into(const TrampleStamp &stamp) const {
		if (Flat()) return stamp;
		TrampleStamp told = stamp;
		told.From = Into(stamp.From);
		told.Way = Into(stamp.Way);
		told.Axis = Into(stamp.Axis);
		return told;
	}

	TramplePress TramplePressOf(const TrampleStamp &stamp, float x, float z) {
		TramplePress press;
		const float way = stamp.Way.X * stamp.Way.X + stamp.Way.Z * stamp.Way.Z;
		const float axis = stamp.Axis.X * stamp.Axis.X + stamp.Axis.Z * stamp.Axis.Z;
		float along = 0.0f;
		if (way > 1e-6f) {
			// Ahead of where it ends the next strip begins. A long body has its front there.
			along = (x * stamp.Way.X + z * stamp.Way.Z) / way;
			const float front = std::abs(stamp.Axis.X * stamp.Way.X + stamp.Axis.Z * stamp.Way.Z) / way;
			if (along > 1.0f + front) return press;
			press.Behind = along < 0.0f;
			along = std::clamp(along, 0.0f, 1.0f);
			x -= stamp.Way.X * along;
			z -= stamp.Way.Z * along;
		}
		if (axis > 1e-6f) {
			const float off = std::clamp((x * stamp.Axis.X + z * stamp.Axis.Z) / axis, -1.0f, 1.0f);
			x -= stamp.Axis.X * off;
			z -= stamp.Axis.Z * off;
		}
		// `std::hypot` minds numbers no place here has, and thousands of cells may ask at once.
		const float square = x * x + z * z, reach = stamp.Side + TRAMPLE_BRUSH;
		if (!(square < reach * reach)) return press;
		const float far = std::sqrt(square);
		press.Strength = stamp.Strength * (1.0f - Smooth(stamp.Side, reach, far));
		// What stood under the middle is crushed, and what was beside it only brushed.
		press.Crush = stamp.Strength * (1.0f - Smooth(0.7f * stamp.Side, stamp.Side + 0.2f, far));
		press.Rise = stamp.Way.Y * along;
		// Along the way that was walked, and outwards at its sides.
		float towardsX = 0.0f, towardsZ = 0.0f;
		if (way > 1e-6f) {
			towardsX = stamp.Way.X / std::sqrt(way);
			towardsZ = stamp.Way.Z / std::sqrt(way);
		}
		if (far > 1e-4f) {
			const float out = way > 1e-6f ? 0.9f * Smooth(0.3f * stamp.Side, stamp.Side + 0.3f, far)
										  : Smooth(0.0f, 0.4f * stamp.Side + 0.05f, far);
			towardsX += x / far * out;
			towardsZ += z / far * out;
		}
		const float length = std::max(std::sqrt(towardsX * towardsX + towardsZ * towardsZ), 1.0f);
		press.PushX = towardsX / length * press.Strength;
		press.PushZ = towardsZ / length * press.Strength;
		return press;
	}

	float TrampleLeft(float age, float seconds, float worn) {
		if (seconds <= 0.0f) return 0.0f;
		const float lasts = seconds * (1.0f + (TRAMPLE_WORN - 1.0f) * worn);
		return 1.0f - Smooth(TRAMPLE_STANDS * lasts, lasts, age);
	}

	void TrampleTrail::Press(const TrampleStamp &stamp) {
		if (Longest <= 0.0f || stamp.Strength <= 0.0f || stamp.Side <= 0.0f) return;
		if (Ring.empty()) Ring.resize(MAXIMUM_TRAMPLE_STAMPS);
		Ring[Next % MAXIMUM_TRAMPLE_STAMPS] = stamp;
		++Next;
		First = std::max(First, Next > MAXIMUM_TRAMPLE_STAMPS ? Next - MAXIMUM_TRAMPLE_STAMPS : 0);
	}

	void TrampleTrail::Follow(const TrampleTrail &other) {
		const uint64_t from = World == other.World && Next <= other.Next && !Ring.empty()
								  ? std::max(Next, other.First)
								  : other.First;
		if (other.First < other.Next) Ring.resize(MAXIMUM_TRAMPLE_STAMPS);
		for (uint64_t number = from; number < other.Next; ++number)
			Ring[number % MAXIMUM_TRAMPLE_STAMPS] = other.At(number);
		First = other.First;
		Next = other.Next;
		World = other.World;
		Seconds = other.Seconds;
		Longest = other.Longest;
	}

	bool TrampleTrail::Any(double youngest, double oldest) const {
		// The newest are last, and only a script's press that came late is out of its place.
		for (uint64_t number = Next; number > First; --number) {
			const double age = Seconds - At(number - 1).Seconds;
			if (age >= youngest && age <= oldest) return true;
			if (age > oldest) return false;
		}
		return false;
	}

	void CollectTrampleTreads(ecs::Store &store, std::vector<TrampleTread> &treads) {
		treads.clear();
		const WorldGravity pulls = WorldGravityOf(store);
		// By humanoid rather than by player, so the script's own people count too.
		store.Query<const Humanoid>().Without<OutsideWorld>().Each([&](Entity entity,
																	   const Humanoid &humanoid) {
			const Entity root = RootOfHumanoid(store, entity);
			if (!store.Alive(root)) return;
			const auto *transform = store.Get<Transform>(root);
			const auto *bounds = store.Get<Bounds>(root);
			if (transform == nullptr || bounds == nullptr) return;
			float half = bounds->HalfExtent.Y;
			float side = std::max(bounds->HalfExtent.X, bounds->HalfExtent.Z);
			// A rig's root is a small part whose capsule reaches down to its feet.
			if (const auto *body = store.Get<Collider>(root);
				body != nullptr && body->Shape == ShapeKind::Capsule) {
				half = body->Extent.X + body->Extent.Y;
				side = body->Extent.X;
			}
			const float under = half + HoverOf(humanoid);
			TrampleTread tread;
			tread.Source = root;
			tread.Feet = transform->Frame.Position - pulls.UpAt(transform->Frame.Position) * under;
			tread.Side = side;
			tread.Tall = under + half;
			tread.Walks = true;
			if (std::isfinite(tread.Feet.X + tread.Feet.Y + tread.Feet.Z + side)) treads.push_back(tread);
		});
		const auto *memory = store.Resource<TrampleMemory>();
		if (memory == nullptr || memory->Bodies.empty()) return;
		std::vector<Box> boxes;
		for (const TrampleMemory::Body &body : memory->Bodies) {
			boxes.clear();
			for (const Entity part : body.Parts) {
				Box box;
				if (store.Alive(part) && BoxOf(store, pulls, part, box)) boxes.push_back(box);
			}
			if (TrampleTread tread; TreadOf(boxes, body.Source, tread)) treads.push_back(tread);
		}
	}

	void StepTrample(ecs::Store &store, float longest) {
		if (store.CountMatching<FoliageSpecies>() != 0)
			store.Each<const FoliageSpecies>([&](Entity, const FoliageSpecies &species) {
				if (species.BendStrength > 0.0f) longest = std::max(longest, species.TrailSeconds);
			});
		if (!(longest > 0.0f)) {
			if (store.HasResource<TrampleMemory>()) store.RemoveResource<TrampleMemory>();
			return;
		}
		ENGINE_PROFILE_CAT("trample", core::ProfileCategory::Physics);
		if (!store.HasResource<TrampleMemory>()) store.SetResource(TrampleMemory{});
		TrampleMemory &memory = *store.ResourceMutable<TrampleMemory>();
		TrampleTrail &trail = memory.Trail;
		trail.World = store.Identity();
		trail.Longest = std::min(longest, MAXIMUM_TRAIL_SECONDS);
		const double now = store.Time().Elapsed;
		// A world set back to an earlier moment has not been walked yet.
		if (now < trail.Seconds) {
			trail.Forget();
			memory.Walkers.clear();
		}
		trail.Seconds = now;
		while (trail.First < trail.Next && now - trail.At(trail.First).Seconds > TRAMPLE_WORN * trail.Longest)
			++trail.First;
		HearCalls(store, memory);

		const std::vector<Vector3> viewers = ViewerPositions(store);
		FindBodies(store, viewers, memory);
		std::vector<TrampleTread> treads;
		CollectTrampleTreads(store, treads);
		ENGINE_DELTA("scene.foliage.treads.follow");
		const world::WorldOrigin origin = world::WorldOriginOf(store);
		for (TrampleMemory::Walker &walker : memory.Walkers)
			walker.Here = false;
		for (const TrampleTread &tread : treads) {
			if (tread.Side <= 0.0f || std::ranges::none_of(viewers, [&](const Vector3 &viewer) {
					return (viewer - tread.Feet).MagnitudeSquared() <= WALKER_REACH * WALKER_REACH;
				}))
				continue;
			FollowWalker(memory, tread, PlaceOf(origin, tread.Feet));
		}
		for (TrampleMemory::Walker &walker : memory.Walkers)
			if (!walker.Here) Finish(trail, walker);
		std::erase_if(memory.Walkers, [](const TrampleMemory::Walker &walker) { return !walker.Here; });
	}

	void PressTrample(ecs::Store &store, const Vector3 &position, float radius, float strength) {
		const world::WorldOrigin origin = world::WorldOriginOf(store);
		TrampleStamp stamp;
		stamp.From = PlaceOf(origin, position);
		stamp.Side = std::clamp(radius, 0.0f, MAXIMUM_TRAMPLE_RADIUS);
		stamp.Strength = std::clamp(strength, 0.0f, 1.0f);
		if (!std::isfinite(stamp.From[0] + stamp.From[1] + stamp.From[2] + stamp.Side + stamp.Strength))
			return;
		const ecs::WorldTime time = store.Time();
		auto *const memory = store.ResourceMutable<TrampleMemory>();
		if (memory != nullptr) {
			stamp.Seconds = memory->Trail.Seconds;
			memory->Trail.Press(stamp);
		}
		// A client's is for its own player.
		if (store.AdoptOnly()) return;
		TrampleCalls calls;
		if (const auto *held = store.Resource<TrampleCalls>()) calls = *held;
		if (memory != nullptr && memory->Heard == calls.Next) ++memory->Heard;
		calls.Ring[calls.Next % MAXIMUM_TRAMPLE_CALLS] = {stamp.From, stamp.Side, stamp.Strength, time.Tick};
		++calls.Next;
		calls.Step = time.Delta;
		store.SetResource(calls);
	}

	float TrampleAt(const ecs::Store &store, const Vector3 &position) {
		const auto *memory = store.Resource<TrampleMemory>();
		if (memory == nullptr) return 0.0f;
		const TrampleTrail &trail = memory->Trail;
		const std::array<double, 3> place = PlaceOf(world::WorldOriginOf(store), position);
		const TrampleChart chart = TrampleChart::Of(WorldGravityOf(store).UpAt(position));
		// Later passes press harder, as they do in the picture.
		constexpr float AGAIN = 0.15f;
		float most = 0.0f, more = 0.0f;
		TrampleStamp told;
		for (uint64_t number = trail.Next; number > trail.First; --number) {
			const TrampleStamp &pressed = trail.At(number - 1);
			Vector3 off{
				float(place[0] - pressed.From[0]),
				float(place[1] - pressed.From[1]),
				float(place[2] - pressed.From[2])
			};
			if (!chart.Flat()) {
				const float far = pressed.Way.Magnitude() + pressed.Axis.Magnitude() + pressed.Side +
								  TRAMPLE_BRUSH + SAME_FLOOR;
				if (off.MagnitudeSquared() > far * far) continue;
				told = chart.Into(pressed);
				off = chart.Into(off);
			}
			const TrampleStamp &stamp = chart.Flat() ? pressed : told;
			const auto [x, y, z] = off;
			const float reach = std::abs(stamp.Way.X) + std::abs(stamp.Way.Z) + std::abs(stamp.Axis.X) +
								std::abs(stamp.Axis.Z) + stamp.Side + TRAMPLE_BRUSH;
			if (std::abs(x) > reach || std::abs(z) > reach) continue;
			const TramplePress press = TramplePressOf(stamp, x, z);
			if (press.Strength <= 0.0f || std::abs(y - press.Rise) > SAME_FLOOR) continue;
			const float left =
				press.Strength * TrampleLeft(float(trail.Seconds - stamp.Seconds), trail.Longest, 0.0f);
			if (!press.Behind) more += AGAIN * std::min(left, most > 0.0f ? 1.0f : 0.0f);
			most = std::max(most, left);
		}
		return std::min(most + more, 1.0f);
	}

	void RegisterTrampleComponents() {
		detail::RegisterUnsavedRow<TrampleMemory>("scene.TrampleMemory");
		static_assert(
			std::is_trivially_copyable_v<TrampleCalls> &&
			sizeof(TrampleCalls) == MAXIMUM_TRAMPLE_CALLS * sizeof(TrampleCall) + 16 &&
			sizeof(TrampleCall) == 40
		);
		ecs::Components::Register<TrampleCalls>("scene.TrampleCalls");
	}
}
