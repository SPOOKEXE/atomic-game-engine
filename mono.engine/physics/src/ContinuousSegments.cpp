#include "ContinuousSegments.hpp"

#include "Assemblies.hpp"
#include "ConvexQuery.hpp"
#include "Inertia.hpp"
#include "PairFilterInternal.hpp"
#include "PipelineInternals.hpp"
#include "RigidBlocks.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Continuous.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/FittedShapes.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <tuple>
#include <utility>

namespace engine::physics {

	namespace {
		using core::Vector3;

		constexpr uint32_t NO_ACTOR = std::numeric_limits<uint32_t>::max();

		// Sweeps over the points of one impact. A face landing flat has four and
		// settles in a few.
		constexpr size_t IMPACT_SWEEPS = 12;

		// The cosine from which two impacts push a body along one line.
		constexpr float SAME_LINE = 0.9995f;

		// Rows per worker for the mode scan: one byte read a row.
		constexpr size_t MODE_GRAIN = 4096;

		// A body, or a whole rigid assembly, on its way through the step.
		struct Actor {
			uint32_t FirstMember = 0;
			uint32_t MemberCount = 0;
			ecs::Entity Root;
			SweepMode Mode = SweepMode::Swept;
			bool Movable = false;
			bool Turns = false;
			// Whether it stands where it is for the rest of the step.
			bool Still = false;
			bool Struck = false;
			// `PlacedBody::Bend`, and whether a later impact left its line.
			Vector3 Bend;
			bool Skewed = false;
			float Mass = 0.0f;
			// About the centre, in the root's axes.
			float Inertia[6] = {};

			// Where it was at `Start`, in seconds into the step.
			core::CFrame Frame;
			Vector3 Centre;
			Vector3 Linear;
			Vector3 Angular;
			float Start = 0.0f;

			uint32_t Course = 0;
			uint32_t Segments = 0;
		};

		struct Member {
			uint32_t Slot = 0;
			// In the actor's root, and whether it is the root.
			core::CFrame Local;
			bool Lead = true;
			const collision::TriangleMesh *Mesh = nullptr;
		};

		// One side of an impact. A side that cannot move has no inverse mass.
		struct ImpactSide {
			Vector3 Centre;
			Vector3 Linear;
			Vector3 Angular;
			float InverseMass = 0.0f;
			float InverseInertia[6] = {};

			Vector3 At(const Vector3 &point) const {
				return Linear + Angular.Cross(point - Centre);
			}

			void Push(const Vector3 &impulse, const Vector3 &point) {
				Linear = Linear + impulse * InverseMass;
				Angular = Angular + TimesTensor(InverseInertia, (point - Centre).Cross(impulse));
			}

			// How much a unit impulse along `axis` at `point` changes the speed there.
			float Give(const Vector3 &axis, const Vector3 &point) const {
				const Vector3 arm = point - Centre;
				return InverseMass + TimesTensor(InverseInertia, arm.Cross(axis)).Cross(arm).Dot(axis);
			}
		};

		ImpactPath StillPath(const PlacedCollider &fixed, float thinnest) {
			ImpactPath path;
			path.Shape = fixed.Shape;
			path.Centre = fixed.Shape.Frame.Position;
			path.Thinnest = thinnest;
			return path;
		}

		// The soup of a moving mesh. The gathered shape leaves it out, as the
		// sweep cannot use one that moves.
		const collision::TriangleMesh *MeshOf(const SweepTables &tables, uint32_t slot) {
			if (tables.Shapes[slot].Shape.Shape != scene::ShapeKind::Mesh) return nullptr;
			const ecs::Entity owner = tables.Records[slot].Owner;
			const auto *collider = tables.Store.Get<scene::Collider>(owner);
			return collider == nullptr ? nullptr
									   : scene::ColliderShapes(tables.Store).Of(owner, *collider).Mesh;
		}

		// The conservative sweep from `begin`, for a pair the impact search
		// cannot answer.
		bool SweepPaths(
			const SweepTables &tables,
			const ImpactPath &first,
			const ImpactPath &second,
			float begin,
			SegmentImpact &found
		) {
			const ShapeInstance from = first.At(begin), otherFrom = second.At(begin);
			const float left = tables.Delta - begin;
			const ConvexSweep hit = SweepConvexMotion(
				from,
				first.VelocityAt(from.Frame.Position, begin),
				first.Angular,
				otherFrom,
				second.VelocityAt(otherFrom.Frame.Position, begin),
				second.Angular,
				left
			);
			if (!hit.Hit) return false;
			found.Seconds = begin + hit.Fraction * left;
			found.Stops = true;
			found.Bite = SweepBite(hit, tables.Delta) * tables.Delta;
			return true;
		}

		// The furthest any point of a gathered body moves in `seconds`.
		float Travel(const SweepTables &tables, uint32_t slot, const ImpactPath &path, float seconds) {
			const float lever =
				(path.Shape.Frame.Position - path.Centre).Magnitude() + tables.Shapes[slot].MaximumRadius;
			return (path.Linear.Magnitude() + path.Angular.Magnitude() * lever) * seconds;
		}

		float Gate(const SweepTables &tables, uint32_t slot) {
			return std::min(tables.Thresholds[slot], CONTINUOUS_PAIR_REACH);
		}

		bool Tied(const SweepTables &tables, uint32_t slot) {
			return tables.Sets[slot] != NO_JOINT_SET;
		}

		// How far a pair may close before it is searched. A jointed body halts
		// its whole set, so a slow touch is left to the narrow phase.
		float PairGate(const SweepTables &tables, uint32_t first, uint32_t second) {
			const float thinnest = std::min(tables.Thresholds[first], tables.Thresholds[second]);
			return Tied(tables, first) || Tied(tables, second) ? thinnest
															   : std::min(thinnest, CONTINUOUS_PAIR_REACH);
		}

		// Solves the points of one impact: no point closes, friction holds what
		// it can, and a fast enough point leaves at its restitution.
		//
		// @param normal From the second side toward the first.
		// @return The impulses along the normal and across it.
		std::pair<float, float> SolveImpact(
			ImpactSide &first,
			ImpactSide &second,
			const ImpactContacts &contacts,
			const Vector3 &normal,
			const ContactResponse &response
		) {
			struct Row {
				Vector3 Point;
				float NormalMass = 0.0f;
				float TangentMass[2] = {};
				float Leave = 0.0f;
				float Normal = 0.0f;
				float Tangent[2] = {};
			};
			Row rows[ImpactContacts::MAXIMUM_POINTS];
			Vector3 tangents[2];
			ContactTangentBasis(normal, tangents[0], tangents[1]);
			const auto massAlong = [&](const Vector3 &axis, const Vector3 &point) {
				const float give = first.Give(axis, point) + second.Give(axis, point);
				return give > 0.0f ? 1.0f / give : 0.0f;
			};
			for (size_t at = 0; at < contacts.Count; at++) {
				Row &row = rows[at];
				row.Point = contacts.Points[at];
				row.NormalMass = massAlong(normal, row.Point);
				for (size_t axis = 0; axis < 2; axis++)
					row.TangentMass[axis] = massAlong(tangents[axis], row.Point);
				const float closing = (second.At(row.Point) - first.At(row.Point)).Dot(normal);
				row.Leave = closing > BOUNCE_THRESHOLD ? response.Restitution * closing : 0.0f;
			}
			// `CombineSurfaces` was given the normal from the first collider to the
			// second, and its surface velocity is the first less the second.
			const Vector3 slide = response.TangentVelocity;
			for (size_t sweep = 0; sweep < IMPACT_SWEEPS; sweep++) {
				for (size_t at = 0; at < contacts.Count; at++) {
					Row &row = rows[at];
					const auto apply = [&](const Vector3 &impulse) {
						first.Push(impulse, row.Point);
						second.Push(impulse * -1.0f, row.Point);
					};
					const float parting = (first.At(row.Point) - second.At(row.Point)).Dot(normal);
					const float held = std::max(row.Normal + (row.Leave - parting) * row.NormalMass, 0.0f);
					apply(normal * (held - row.Normal));
					row.Normal = held;

					const Vector3 across = first.At(row.Point) - second.At(row.Point) + slide;
					float wanted[2];
					for (size_t axis = 0; axis < 2; axis++)
						wanted[axis] = row.Tangent[axis] - across.Dot(tangents[axis]) * row.TangentMass[axis];
					const float size = std::hypot(wanted[0], wanted[1]);
					if (size > response.StaticFriction * row.Normal) {
						const float kept = size > 0.0f ? response.DynamicFriction * row.Normal / size : 0.0f;
						wanted[0] *= kept;
						wanted[1] *= kept;
					}
					apply(
						tangents[0] * (wanted[0] - row.Tangent[0]) +
						tangents[1] * (wanted[1] - row.Tangent[1])
					);
					row.Tangent[0] = wanted[0];
					row.Tangent[1] = wanted[1];
				}
			}
			std::pair<float, float> given{0.0f, 0.0f};
			for (size_t at = 0; at < contacts.Count; at++) {
				given.first += rows[at].Normal;
				given.second += std::hypot(rows[at].Tangent[0], rows[at].Tangent[1]);
			}
			return given;
		}

		// The whole walk of one island.
		class SegmentRun {
		  public:
			SegmentRun(
				const SweepTables &tables,
				std::span<uint32_t> actorOf,
				std::span<float> fractions,
				std::span<uint64_t> scratch,
				SegmentMeter &meter,
				SegmentResult &result
			)
				: Tables(tables), ActorOf(actorOf), Fractions(fractions), Scratch(scratch), Meter(meter),
				  Result(result) {}

			void
			Run(std::span<const uint32_t> slots,
				std::span<const SegmentImpact> impacts,
				std::span<const ContinuousImpactEvent> stops) {
				Slots = slots;
				Gather(slots);
				Events.reserve(impacts.size() + stops.size());
				for (const SegmentImpact &impact : impacts)
					Events.push_back(impact);
				for (const ContinuousImpactEvent &stop : stops) {
					SegmentImpact event;
					event.Seconds = stop.Fraction * Tables.Delta;
					event.First = stop.First;
					event.Second = stop.Second;
					event.Dynamic = stop.Dynamic;
					event.Stops = true;
					event.Bite = stop.BiteFraction * Tables.Delta;
					Events.push_back(event);
				}
				const auto later = [this](const SegmentImpact &a, const SegmentImpact &b) {
					return Before(b, a);
				};
				std::make_heap(Events.begin(), Events.end(), later);
				while (!Events.empty()) {
					if (!Meter.Charge(1)) return;
					std::pop_heap(Events.begin(), Events.end(), later);
					const SegmentImpact event = Events.back();
					Events.pop_back();
					Fresh.clear();
					if (!Handle(event)) return;
					for (const SegmentImpact &found : Fresh) {
						Events.push_back(found);
						std::push_heap(Events.begin(), Events.end(), later);
					}
				}
				Finish();
			}

		  private:
			// The path a member is on now.
			ImpactPath PathOf(const Actor &actor, const Member &member) const {
				ImpactPath path;
				const ShapeInstance &shape = Tables.Shapes[member.Slot].Shape;
				path.Shape = ShapeInstance{
					member.Lead ? actor.Frame : actor.Frame * member.Local,
					shape.Extent,
					shape.Shape,
					shape.Hull,
					member.Mesh,
					shape.Compound,
				};
				path.Centre = actor.Centre;
				path.Linear = actor.Still ? Vector3{} : actor.Linear;
				path.Angular = actor.Still ? Vector3{} : actor.Angular;
				path.Start = actor.Start;
				path.Thinnest = Tables.Thresholds[member.Slot];
				return path;
			}

			const Member &MemberOf(const Actor &actor, uint32_t slot) const {
				for (uint32_t at = 0; at < actor.MemberCount; at++)
					if (Members[actor.FirstMember + at].Slot == slot) return Members[actor.FirstMember + at];
				return Members[actor.FirstMember];
			}

			// Groups the slots into actors, in slot order of their first member.
			void Gather(std::span<const uint32_t> slots) {
				const AssemblySet &set = PipelineInternals::Solver(Tables.World).Assemblies;
				// Each assembly's root and actor, by root.
				std::vector<std::pair<uint64_t, uint32_t>> roots;
				for (const uint32_t slot : slots) {
					const ecs::Entity owner = Tables.Records[slot].Owner;
					const ecs::Entity root = Tables.World.RigidAssemblyRoot(owner);
					const RigidAssembly *assembly = root == ecs::NULL_ENTITY ? nullptr : set.Find(root);
					const bool whole = assembly != nullptr && assembly->Movable;
					uint32_t index = NO_ACTOR;
					auto known = roots.begin();
					if (whole) {
						known = std::lower_bound(roots.begin(), roots.end(), std::pair{root.Id, uint32_t{0}});
						if (known != roots.end() && known->first == root.Id) index = known->second;
					}
					if (index == NO_ACTOR) {
						index = static_cast<uint32_t>(Actors.size());
						Actors.push_back(whole ? FromAssembly(*assembly, slot) : FromBody(slot));
						if (whole) roots.emplace(known, root.Id, index);
					}
					Actors[index].MemberCount++;
					ActorOf[slot] = index;
				}
				uint32_t first = 0;
				for (Actor &actor : Actors) {
					actor.FirstMember = first;
					first += actor.MemberCount;
					actor.MemberCount = 0;
				}
				Members.resize(first);
				for (const uint32_t slot : slots) {
					Actor &actor = Actors[ActorOf[slot]];
					Member &member = Members[actor.FirstMember + actor.MemberCount++];
					member.Slot = slot;
					const ecs::Entity owner = Tables.Records[slot].Owner;
					member.Lead = owner == actor.Root;
					member.Mesh = MeshOf(Tables, slot);
					if (!member.Lead) member.Local = LocalOf(set, *set.Find(actor.Root), owner);
					// One member that asks for it carries the whole assembly.
					if (Tables.Modes[slot] == SweepMode::Continuous && actor.Mode != SweepMode::Jointed)
						actor.Mode = SweepMode::Continuous;
				}
			}

			static core::CFrame
			LocalOf(const AssemblySet &set, const RigidAssembly &assembly, ecs::Entity part) {
				for (uint32_t at = 0; at < assembly.MemberCount; at++) {
					const AssemblyMember &member = set.Members[assembly.FirstMember + at];
					if (member.Part == part) return member.Local;
				}
				return {};
			}

			Actor FromAssembly(const RigidAssembly &assembly, uint32_t slot) const {
				Actor actor;
				actor.Root = assembly.Root;
				actor.Mode = Tables.Modes[slot];
				actor.Movable = true;
				actor.Turns = assembly.Turns;
				actor.Mass = assembly.Mass;
				std::copy(
					std::begin(assembly.Inertia), std::end(assembly.Inertia), std::begin(actor.Inertia)
				);
				actor.Frame = assembly.Began;
				actor.Centre = assembly.Began.PointToWorldSpace(assembly.Centre);
				actor.Linear = assembly.Linear;
				actor.Angular = Tables.Shapes[slot].AngularVelocity;
				return actor;
			}

			Actor FromBody(uint32_t slot) const {
				Actor actor;
				const PlacedCollider &placed = Tables.Shapes[slot];
				actor.Root = Tables.Records[slot].Owner;
				actor.Mode = Tables.Modes[slot];
				actor.Frame = placed.Shape.Frame;
				actor.Centre = actor.Frame.Position;
				actor.Linear = placed.LinearVelocity;
				actor.Angular = placed.AngularVelocity;
				if (actor.Mode == SweepMode::Character) return actor;
				const auto *body = Tables.Store.Get<scene::RigidBody>(actor.Root);
				const auto *collider = Tables.Store.Get<scene::Collider>(actor.Root);
				if (body == nullptr || collider == nullptr || body->Kind != scene::BodyKind::Dynamic)
					return actor;
				const float mass =
					scene::MassOf(*collider, *body, Tables.Store.Get<scene::PhysicsProperties>(actor.Root));
				if (!(mass > 0.0f) || !std::isfinite(mass)) return actor;
				actor.Movable = true;
				actor.Mass = mass;
				const Vector3 inverse = InverseInertiaOf(*collider, mass);
				actor.Turns = inverse.X > 0.0f && inverse.Y > 0.0f && inverse.Z > 0.0f;
				if (actor.Turns) InertiaTensor(inverse, core::CFrame{}, actor.Inertia);
				return actor;
			}

			// A total order, so one heap gives one answer.
			bool Before(const SegmentImpact &a, const SegmentImpact &b) const {
				if (a.Seconds != b.Seconds) return a.Seconds < b.Seconds;
				const auto pair = [&](const SegmentImpact &event) {
					const uint64_t first = Tables.Records[event.First].Owner.Id;
					const uint64_t second =
						(event.Dynamic ? Tables.Records[event.Second]
									   : PipelineInternals::StaticRecords(Tables.World)[event.Second])
							.Owner.Id;
					return std::pair{std::min(first, second), std::max(first, second)};
				};
				return std::tuple{
						   pair(a), a.Stops, a.Dynamic, a.First, a.Second, a.FirstCourse, a.SecondCourse
					   } < std::tuple{
							   pair(b), b.Stops, b.Dynamic, b.First, b.Second, b.FirstCourse, b.SecondCourse
						   };
			}

			void MoveTo(Actor &actor, float seconds) const {
				const float span = seconds - actor.Start;
				if (!actor.Still && span != 0.0f) {
					actor.Frame = AdvancedAbout(actor.Frame, actor.Centre, actor.Linear, actor.Angular, span);
					actor.Centre = actor.Centre + actor.Linear * span;
				}
				actor.Start = seconds;
			}

			void Hold(Actor &actor, float seconds) const {
				MoveTo(actor, std::min(seconds, Tables.Delta));
				actor.Still = true;
				actor.Course++;
			}

			// Handles one event. False once the budget is dry.
			bool Handle(const SegmentImpact &event) {
				const uint32_t firstIndex = ActorOf[event.First];
				const uint32_t secondIndex = event.Dynamic ? ActorOf[event.Second] : NO_ACTOR;
				Actor &first = Actors[firstIndex];
				Actor *second = event.Dynamic ? &Actors[secondIndex] : nullptr;
				if (first.Course != event.FirstCourse ||
					(second != nullptr && second->Course != event.SecondCourse))
					return true;

				if (event.Stops) {
					if (first.Mode == SweepMode::Continuous ||
						(second != nullptr && second->Mode == SweepMode::Continuous))
						Result.Fallbacks++;
					const bool firstMoves = !first.Still;
					const bool secondMoves = second != nullptr && !second->Still;
					if (firstMoves) Hold(first, event.Seconds + event.Bite);
					if (secondMoves) Hold(*second, event.Seconds + event.Bite);
					if (firstMoves && !Search(firstIndex, event.Seconds, NO_ACTOR)) return false;
					return !secondMoves || Search(secondIndex, event.Seconds, firstIndex);
				}
				return Strike(event, firstIndex, secondIndex);
			}

			bool Strike(const SegmentImpact &event, uint32_t firstIndex, uint32_t secondIndex) {
				const float now = event.Seconds;
				Actor &first = Actors[firstIndex];
				Actor *second = event.Dynamic ? &Actors[secondIndex] : nullptr;
				const ColliderRecord &firstRecord = Tables.Records[event.First];
				const ColliderRecord &secondRecord =
					event.Dynamic ? Tables.Records[event.Second]
								  : PipelineInternals::StaticRecords(Tables.World)[event.Second];
				const PlacedCollider &firstPlaced = Tables.Shapes[event.First];
				const PlacedCollider &secondPlaced =
					event.Dynamic ? Tables.Shapes[event.Second]
								  : PipelineInternals::StaticShapes(Tables.World)[event.Second];
				const ImpactPath firstPath = PathOf(first, MemberOf(first, event.First));
				const ImpactPath secondPath = second != nullptr
												  ? PathOf(*second, MemberOf(*second, event.Second))
												  : StillPath(secondPlaced, firstPath.Thinnest);
				const Vector3 &normal = event.Impact.Normal;

				// A partner this pass cannot push is left to the solver, pressed
				// into the contact: a sleeper has to be woken by it, one that
				// already stopped owes its motion to another contact, and a jointed
				// one may only move with its set.
				const bool sleeper = second == nullptr && Tables.Store.Alive(secondRecord.Owner) &&
									 Tables.Store.Has<scene::Simulated>(secondRecord.Owner);
				const bool spent = first.Still || (second != nullptr && second->Still);
				const bool tied =
					Tied(Tables, event.First) || (second != nullptr && Tied(Tables, event.Second));
				if (event.Impact.Unresolved || sleeper || spent || tied) {
					float bite = 0.0f;
					// An unresolved one far from contact just waits for the next step.
					if (event.Impact.Unresolved || tied) Result.Fallbacks++;
					if (!event.Impact.Unresolved || event.Impact.Gap <= IMPACT_TOUCH) {
						const float closing = (secondPath.VelocityAt(event.Impact.Position, now) -
											   firstPath.VelocityAt(event.Impact.Position, now))
												  .Dot(normal);
						const float gap = event.Impact.Gap + CONTINUOUS_BITE;
						if (closing > 0.0f && gap > 0.0f) bite = gap / closing;
					}
					return Stop(firstIndex, secondIndex, now, now + bite);
				}

				const ImpactContacts contacts = ContactsAt(firstPath, secondPath, event.Impact);
				MoveTo(first, now);
				if (second != nullptr) MoveTo(*second, now);

				const CompiledContactRules &rules = PipelineInternals::SurfaceState(Tables.World).Rules;
				const auto surface =
					[&](const ColliderRecord &record, const PlacedCollider &placed, const ImpactPath &path) {
						PlacedCollider there = placed;
						there.Shape = path.At(now);
						return SurfaceOf(Tables.Store, rules, record, there);
					};
				const ContactSurface firstSurface = surface(firstRecord, firstPlaced, firstPath);
				const ContactSurface secondSurface = surface(secondRecord, secondPlaced, secondPath);
				const ContactResponse response =
					ResponseOf(rules, firstSurface, secondSurface, normal * -1.0f);

				// The impact happens at the speed the bodies have by now, so the
				// gravity still to come is set aside and given back after it.
				const auto left = [&](const Actor &actor) {
					return Tables.GravityLeft(actor.Root, actor.Frame.Position, now);
				};
				const Vector3 firstAhead = left(first);
				const Vector3 secondAhead = second != nullptr ? left(*second) : Vector3{};
				ImpactSide firstSide = SideOf(first, firstAhead);
				ImpactSide secondSide = second != nullptr ? SideOf(*second, secondAhead) : ImpactSide{};
				const Vector3 point = Middle(contacts);
				const Vector3 speed = secondSide.At(point) - firstSide.At(point);
				const auto [pressed, rubbed] = SolveImpact(firstSide, secondSide, contacts, normal, response);
				Result.Segments++;
				// From the second side toward the first, and reported from the lower
				// entity toward the higher.
				const bool ordered = firstRecord.Owner.Id < secondRecord.Owner.Id;
				SweptContact contact;
				contact.A = ordered ? firstRecord.Owner : secondRecord.Owner;
				contact.B = ordered ? secondRecord.Owner : firstRecord.Owner;
				contact.Normal = ordered ? normal * -1.0f : normal;
				contact.Point = point;
				contact.RelativeVelocity = ordered ? speed : speed * -1.0f;
				contact.NormalImpulse = pressed;
				contact.TangentImpulse = rubbed;
				contact.MaterialA = (ordered ? firstSurface : secondSurface).Material;
				contact.MaterialB = (ordered ? secondSurface : firstSurface).Material;
				Result.Contacts.push_back(contact);

				const bool firstMoved = Deflect(first, firstSide, normal, firstAhead, now);
				const bool secondMoved =
					second != nullptr && Deflect(*second, secondSide, normal, secondAhead, now);
				if (firstMoved && !Search(firstIndex, now, NO_ACTOR)) return false;
				return !secondMoved || Search(secondIndex, now, firstMoved ? firstIndex : NO_ACTOR);
			}

			// Stops what still moves, where it presses into the contact.
			bool Stop(uint32_t firstIndex, uint32_t secondIndex, float now, float until) {
				const auto moves = [&](uint32_t index) {
					return index != NO_ACTOR && !Actors[index].Still && Actors[index].Movable;
				};
				const bool first = moves(firstIndex), second = moves(secondIndex);
				if (first) Hold(Actors[firstIndex], until);
				if (second) Hold(Actors[secondIndex], until);
				if (first && !Search(firstIndex, now, NO_ACTOR)) return false;
				return !second || Search(secondIndex, now, firstIndex);
			}

			ImpactSide SideOf(const Actor &actor, const Vector3 &ahead) const {
				ImpactSide side;
				side.Centre = actor.Centre;
				side.Linear = actor.Linear;
				side.Angular = actor.Angular;
				if (!actor.Movable) return side;
				side.Linear = side.Linear - ahead;
				side.InverseMass = 1.0f / actor.Mass;
				if (actor.Turns) {
					float world[6];
					TurnTensor(actor.Inertia, actor.Frame, world);
					InvertSymmetric(world, side.InverseInertia);
				}
				return side;
			}

			// Gives an actor the velocity an impact left it, and says whether its
			// path changed.
			bool Deflect(
				Actor &actor, const ImpactSide &side, const Vector3 &normal, const Vector3 &ahead, float now
			) {
				if (!actor.Movable) return false;
				if (!actor.Struck)
					actor.Bend = normal;
				else if (std::abs(actor.Bend.Dot(normal)) < SAME_LINE)
					actor.Skewed = true;
				Result.Turns.push_back(
					{actor.Root,
					 actor.Frame.Position,
					 actor.Linear + actor.Angular.Cross(actor.Frame.Position - actor.Centre),
					 now}
				);
				actor.Linear = side.Linear + ahead;
				actor.Angular = side.Angular;
				actor.Struck = true;
				actor.Course++;
				actor.Segments++;
				if (actor.Mode == SweepMode::Discrete) return true;
				if (actor.Mode != SweepMode::Continuous) {
					actor.Still = true;
					return true;
				}
				float widest = 0.0f;
				for (uint32_t at = 0; at < actor.MemberCount; at++) {
					const Member &member = Members[actor.FirstMember + at];
					widest = std::max(
						widest, Travel(Tables, member.Slot, PathOf(actor, member), Tables.Delta - now)
					);
				}
				if (actor.Segments >= CONTINUOUS_SEGMENTS) {
					actor.Still = true;
					if (widest >= CONTINUOUS_MINIMUM_MOTION) Result.Clamped++;
				} else if (widest < CONTINUOUS_MINIMUM_MOTION) {
					actor.Still = true;
				}
				return true;
			}

			static Vector3 Middle(const ImpactContacts &contacts) {
				Vector3 sum;
				for (size_t at = 0; at < contacts.Count; at++)
					sum = sum + contacts.Points[at];
				return sum / static_cast<float>(contacts.Count);
			}

			// Finds what an actor meets on its new path. False once the budget is
			// dry.
			//
			// @param skip An actor whose own search already covered the pair.
			bool Search(uint32_t index, float now, uint32_t skip) {
				// Its neighbours were gathered for a region around where it began.
				// A path that leaves it could meet a body of another island. Only
				// a discrete body goes on past it, as it does past anything.
				if (Tables.Moving != nullptr && !Actors[index].Still &&
					Actors[index].Mode == SweepMode::Continuous) {
					const Actor &actor = Actors[index];
					for (uint32_t at = 0; at < actor.MemberCount; at++) {
						const Member &member = Members[actor.FirstMember + at];
						const core::AABB reach = ImpactReach(PathOf(actor, member), now, Tables.Delta);
						const core::AABB &region = Tables.Proxies[member.Slot].Bounds;
						if (region.Contains(reach.Minimum) && region.Contains(reach.Maximum)) continue;
						Actors[index].Still = true;
						Result.Clamped++;
						break;
					}
				}
				const Actor &actor = Actors[index];
				for (uint32_t at = 0; at < actor.MemberCount; at++) {
					const Member &member = Members[actor.FirstMember + at];
					const ImpactPath path = PathOf(actor, member);
					if (actor.Mode == SweepMode::Continuous && !actor.Still) {
						SegmentImpact found;
						if (!FindStaticImpact(Tables, member.Slot, path, now, Scratch, Meter, found))
							return false;
						if (found.Impact.Hit || found.Stops) {
							found.FirstCourse = actor.Course;
							Fresh.push_back(found);
						}
					}
					if (Tables.Moving == nullptr) continue;
					const core::AABB reach = ImpactReach(path, now, Tables.Delta);
					const spatial::QueryResult hits =
						Meter.Limited
							? spatial::OverlapBox(
								  *Tables.Moving, reach, spatial::LayerMask::All(), Scratch, Meter.Budget
							  )
							: spatial::OverlapBox(*Tables.Moving, reach, spatial::LayerMask::All(), Scratch);
					if (hits.BudgetExhausted) {
						Meter.Exhausted = true;
						return false;
					}
					for (size_t hit = 0; hit < hits.Written; hit++) {
						const auto slot = static_cast<uint32_t>(Scratch[hit]);
						// The table is shared with the islands of other workers.
						if (!std::binary_search(Slots.begin(), Slots.end(), slot)) continue;
						const uint32_t other = ActorOf[slot];
						if (other == index || other == skip) continue;
						if (!Meet(index, member, path, other, MemberOf(Actors[other], slot), now))
							return false;
					}
				}
				return true;
			}

			bool Meet(
				uint32_t index,
				const Member &member,
				const ImpactPath &path,
				uint32_t otherIndex,
				const Member &otherMember,
				float now
			) {
				const Actor &actor = Actors[index];
				const Actor &other = Actors[otherIndex];
				if (actor.Still && other.Still) return true;
				if (Tied(Tables, member.Slot) && Tables.Sets[member.Slot] == Tables.Sets[otherMember.Slot])
					return true;
				const PlacedCollider &placed = Tables.Shapes[member.Slot];
				const PlacedCollider &otherPlaced = Tables.Shapes[otherMember.Slot];
				const ColliderRecord &record = Tables.Records[member.Slot];
				const ColliderRecord &otherRecord = Tables.Records[otherMember.Slot];
				if (placed.Trigger || otherPlaced.Trigger || !PairMeets(Tables.World, record, otherRecord))
					return true;
				const ImpactPath otherPath = PathOf(other, otherMember);
				if (Tables.RulesPass && SweepPasses(
											Tables.Store,
											Tables.World,
											record,
											AsPlaced(placed, path, now),
											otherRecord,
											AsPlaced(otherPlaced, otherPath, now)
										))
					return true;

				SegmentImpact found;
				found.FirstCourse = actor.Course;
				found.SecondCourse = other.Course;
				if (actor.Mode == SweepMode::Continuous || other.Mode == SweepMode::Continuous) {
					if (!FindBodyImpact(
							Tables, member.Slot, path, otherMember.Slot, otherPath, now, Meter, found
						))
						return false;
					if (found.Impact.Hit || found.Stops) Fresh.push_back(found);
					return true;
				}
				if (actor.Mode == SweepMode::Character || other.Mode == SweepMode::Character) return true;
				if (actor.Mode == SweepMode::Discrete && other.Mode == SweepMode::Discrete) return true;

				// Neither is solved inside the step, so the sweep stops them.
				const float left = Tables.Delta - now;
				const float reach = Travel(Tables, member.Slot, path, left) +
									Travel(Tables, otherMember.Slot, otherPath, left);
				if (!actor.Still && !other.Still && reach <= PairGate(Tables, member.Slot, otherMember.Slot))
					return true;
				if (!Meter.Charge(PhysicsPairWork(path.Shape, otherPath.Shape, reach))) return false;
				if (!SweepPaths(Tables, path, otherPath, now, found)) return true;
				found.First = member.Slot;
				found.Second = otherMember.Slot;
				found.Dynamic = true;
				Fresh.push_back(found);
				return true;
			}

			static PlacedCollider AsPlaced(const PlacedCollider &placed, const ImpactPath &path, float now) {
				PlacedCollider there = placed;
				there.Shape = path.At(now);
				there.LinearVelocity = path.VelocityAt(there.Shape.Frame.Position, now);
				there.AngularVelocity = path.Angular;
				return there;
			}

			void Finish() {
				for (Actor &actor : Actors) {
					if (actor.Still) {
						for (uint32_t at = 0; at < actor.MemberCount; at++)
							Fractions[Members[actor.FirstMember + at].Slot] = actor.Start / Tables.Delta;
					}
					if (!actor.Struck) continue;
					PlacedBody placed;
					placed.Owner = actor.Root;
					placed.Carried = actor.Still ? 0.0f : (Tables.Delta - actor.Start) / Tables.Delta;
					MoveTo(actor, Tables.Delta);
					placed.Frame = actor.Frame;
					placed.Linear = actor.Linear + actor.Angular.Cross(actor.Frame.Position - actor.Centre);
					placed.Angular = actor.Angular;
					if (!actor.Skewed) placed.Bend = actor.Bend;
					Result.Placed.push_back(placed);
				}
			}

			const SweepTables &Tables;
			std::span<uint32_t> ActorOf;
			std::span<float> Fractions;
			std::span<uint64_t> Scratch;
			SegmentMeter &Meter;
			SegmentResult &Result;

			std::span<const uint32_t> Slots;
			std::vector<Actor> Actors;
			std::vector<Member> Members;
			std::vector<SegmentImpact> Events;
			std::vector<SegmentImpact> Fresh;
		};
	}

	bool SegmentMeter::Charge(uint64_t units) {
		if (!Limited) return true;
		if (units > std::numeric_limits<size_t>::max() || !Budget.Consume(static_cast<size_t>(units))) {
			Exhausted = true;
			return false;
		}
		return true;
	}

	void SegmentResult::Clear() {
		Placed.clear();
		Contacts.clear();
		Turns.clear();
		Segments = 0;
		Clamped = 0;
		Fallbacks = 0;
	}

	void ReadSweepModes(
		ecs::Store &store,
		const PhysicsScope &scope,
		std::span<const ColliderRecord> owners,
		std::span<const uint32_t> sets,
		std::vector<SweepMode> &modes
	) {
		modes.clear();
		std::atomic<bool> chosen{false};
		Scoped(store.Query<const scene::RigidBody, const scene::Motion>(), scope)
			.EachParallel(
				[&chosen](ecs::Entity, const scene::RigidBody &body, const scene::Motion &) {
					if (body.Detection != scene::CollisionDetection::Swept)
						chosen.store(true, std::memory_order_relaxed);
				},
				MODE_GRAIN
			);
		if (!chosen.load(std::memory_order_relaxed)) return;

		modes.resize(owners.size());
		parallel::Jobs::For(
			owners.size(),
			MODE_GRAIN,
			[&](size_t begin, size_t end) {
				for (size_t slot = begin; slot < end; slot++) {
					modes[slot] = SweepMode::Swept;
					const auto *body = store.Get<scene::RigidBody>(owners[slot].Owner);
					if (body == nullptr || body->Kind != scene::BodyKind::Dynamic) continue;
					if (body->Detection == scene::CollisionDetection::Discrete) {
						modes[slot] = SweepMode::Discrete;
					} else if (body->Detection == scene::CollisionDetection::Continuous) {
						modes[slot] = sets[slot] != NO_JOINT_SET ? SweepMode::Jointed : SweepMode::Continuous;
					}
				}
			},
			MODE_GRAIN
		);
	}

	void MergeSweptContacts(std::vector<SweptContact> &contacts) {
		// Stable, so a pair's impacts stay in the order they happened: one pair
		// is always solved by one island.
		std::stable_sort(contacts.begin(), contacts.end(), [](const SweptContact &a, const SweptContact &b) {
			return CandidatePair{a.A, a.B} < CandidatePair{b.A, b.B};
		});
		size_t kept = 0;
		for (const SweptContact &contact : contacts) {
			if (kept != 0 && contacts[kept - 1].A == contact.A && contacts[kept - 1].B == contact.B) {
				contacts[kept - 1].NormalImpulse += contact.NormalImpulse;
				contacts[kept - 1].TangentImpulse += contact.TangentImpulse;
				continue;
			}
			contacts[kept++] = contact;
		}
		contacts.resize(kept);
	}

	ImpactPath WholePath(const SweepTables &tables, uint32_t slot) {
		const PlacedCollider &placed = tables.Shapes[slot];
		ImpactPath path;
		path.Shape = placed.Shape;
		path.Shape.Mesh = MeshOf(tables, slot);
		path.Centre = placed.Shape.Frame.Position;
		path.Linear = placed.LinearVelocity;
		path.Angular = placed.AngularVelocity;
		path.Thinnest = tables.Thresholds[slot];
		const ecs::Entity owner = tables.Records[slot].Owner;
		const ecs::Entity root = tables.World.RigidAssemblyRoot(owner);
		if (root == ecs::NULL_ENTITY) return path;
		const AssemblySet &set = PipelineInternals::Solver(tables.World).Assemblies;
		const RigidAssembly *assembly = set.Find(root);
		if (assembly == nullptr || !assembly->Movable) return path;
		for (uint32_t at = 0; at < assembly->MemberCount; at++) {
			const AssemblyMember &member = set.Members[assembly->FirstMember + at];
			if (member.Part != owner) continue;
			const ShapeInstance &shape = placed.Shape;
			path.Shape = ShapeInstance{
				owner == root ? assembly->Began : assembly->Began * member.Local,
				shape.Extent,
				shape.Shape,
				shape.Hull,
				path.Shape.Mesh,
				shape.Compound,
			};
			break;
		}
		path.Centre = assembly->Began.PointToWorldSpace(assembly->Centre);
		path.Linear = assembly->Linear;
		return path;
	}

	bool FindStaticImpact(
		const SweepTables &tables,
		uint32_t slot,
		const ImpactPath &path,
		float begin,
		std::span<uint64_t> scratch,
		SegmentMeter &meter,
		SegmentImpact &found
	) {
		found.Impact = {};
		const std::vector<PlacedCollider> &shapes = PipelineInternals::StaticShapes(tables.World);
		const std::vector<ColliderRecord> &records = PipelineInternals::StaticRecords(tables.World);
		const PlacedCollider &moving = tables.Shapes[slot];
		const float travel = Travel(tables, slot, path, tables.Delta - begin);
		if (moving.Trigger || shapes.empty() || travel <= Gate(tables, slot)) return true;
		const ColliderRecord &record = tables.Records[slot];
		const core::AABB reach = ImpactReach(path, begin, tables.Delta);
		const spatial::QueryResult hits =
			QueryStatic(tables.World, scratch, [&](const auto &grid, std::span<uint64_t> into) {
				return meter.Limited ? spatial::OverlapBox(grid, reach, record.Mask, into, meter.Budget)
									 : spatial::OverlapBox(grid, reach, record.Mask, into);
			});
		if (hits.BudgetExhausted) {
			meter.Exhausted = true;
			return false;
		}
		size_t kept = 0;
		ImpactRest rest;
		for (size_t at = 0; at < hits.Written; at++) {
			const uint64_t index = scratch[at];
			const PlacedCollider &fixed = shapes[index];
			if (fixed.Trigger || !PairMeets(tables.World, record, records[index]) ||
				!ImpactPossible(path.Shape, fixed.Shape))
				continue;
			if (tables.RulesPass) {
				PlacedCollider there = moving;
				there.Shape = path.At(begin);
				there.LinearVelocity = path.VelocityAt(there.Shape.Frame.Position, begin);
				if (SweepPasses(tables.Store, tables.World, record, there, records[index], fixed)) continue;
			}
			if (!meter.Charge(PhysicsPairWork(path.Shape, fixed.Shape, travel))) return false;
			if (ImpactSupported(path.Shape, fixed.Shape))
				AddRests(path, StillPath(fixed, path.Thinnest), begin, rest);
			scratch[kept++] = index;
		}
		float end = tables.Delta;
		for (size_t at = 0; at < kept; at++) {
			const auto index = static_cast<uint32_t>(scratch[at]);
			const ImpactPath still = StillPath(shapes[index], path.Thinnest);
			SegmentImpact one;
			if (ImpactSupported(path.Shape, still.Shape)) {
				one.Impact = TimeOfImpact(path, still, begin, end, rest);
				one.Seconds = one.Impact.Seconds;
				if (!one.Impact.Hit) continue;
			} else if (!SweepPaths(tables, path, still, begin, one) || one.Seconds > end) {
				continue;
			}
			const bool known = found.Impact.Hit || found.Stops;
			if (known && one.Seconds == found.Seconds &&
				records[index].Owner.Id > records[found.Second].Owner.Id)
				continue;
			found = one;
			found.First = slot;
			found.Second = index;
			end = one.Seconds;
		}
		return true;
	}

	bool FindBodyImpact(
		const SweepTables &tables,
		uint32_t first,
		const ImpactPath &firstPath,
		uint32_t second,
		const ImpactPath &secondPath,
		float begin,
		SegmentMeter &meter,
		SegmentImpact &found
	) {
		// One order of the two, whoever asks.
		if (second < first) {
			std::swap(found.FirstCourse, found.SecondCourse);
			return FindBodyImpact(tables, second, secondPath, first, firstPath, begin, meter, found);
		}
		found.First = first;
		found.Second = second;
		found.Dynamic = true;
		found.Impact = {};
		if (!ImpactPossible(firstPath.Shape, secondPath.Shape)) return true;
		const float left = tables.Delta - begin;
		const float reach = (firstPath.Linear - secondPath.Linear).Magnitude() * left +
							Travel(tables, first, firstPath, left) - firstPath.Linear.Magnitude() * left +
							Travel(tables, second, secondPath, left) - secondPath.Linear.Magnitude() * left;
		if (reach <= PairGate(tables, first, second)) return true;
		const auto ball = [&](const ImpactPath &path, uint32_t slot) {
			return (path.Shape.Frame.Position - path.Centre).Magnitude() + tables.Shapes[slot].MaximumRadius;
		};
		const float met = BallsMeet(
			firstPath.Centre + firstPath.Linear * (begin - firstPath.Start) -
				(secondPath.Centre + secondPath.Linear * (begin - secondPath.Start)),
			firstPath.Linear - secondPath.Linear,
			ball(firstPath, first) + ball(secondPath, second)
		);
		if (!(met <= left)) return true;
		if (!meter.Charge(PhysicsPairWork(firstPath.Shape, secondPath.Shape, reach))) return false;
		if (!ImpactSupported(firstPath.Shape, secondPath.Shape)) {
			SweepPaths(tables, firstPath, secondPath, begin, found);
			return true;
		}
		found.Impact = TimeOfImpact(firstPath, secondPath, begin, tables.Delta, {});
		found.Seconds = found.Impact.Seconds;
		return true;
	}

	void RunSegments(
		const SweepTables &tables,
		std::span<const uint32_t> members,
		std::span<const SegmentImpact> impacts,
		std::span<const ContinuousImpactEvent> stops,
		std::span<uint32_t> actorOf,
		std::span<float> fractions,
		std::span<uint64_t> scratch,
		SegmentMeter &meter,
		SegmentResult &result
	) {
		SegmentRun(tables, actorOf, fractions, scratch, meter, result).Run(members, impacts, stops);
	}
}
