// See `engine/physics/Wormholes.hpp`.

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Query.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <vector>

namespace engine::physics {

	namespace {
		using core::CFrame;
		using core::Vector3;
		using wormhole::Double3;
		using wormhole::Double4;
		using wormhole::MouthSide;

		// A step either candidate of which is longer than this is a cut (a
		// teleport, an editor focus): the traveller starts over where it is.
		constexpr double CUT_DISTANCE = 50.0;
		// The authority band around w = 0, as a fraction of the throat depth.
		constexpr double AUTHORITY_BAND = 0.25;

		// How a mouth moved over the tick: its frame at the tick's start and its
		// linear and angular velocity, from its `PreviousTransform`. Zero for a
		// mouth that has none yet (it gets one at the end of its first tick).
		struct MouthMotion {
			CFrame Previous;
			Vector3 Linear;
			Vector3 Angular;
		};

		// One resolved pair in library terms.
		struct Pair {
			scene::WormholeState State;
			wormhole::WormholeShape Shape;
			ecs::Entity A;
			ecs::Entity B;
			std::array<MouthMotion, 2> Motion;
		};

		wormhole::WormholeShape LibraryShape(const scene::WormholeState &state) {
			// `scene::WormholeShape` mirrors `wormhole::ShapeKind` by ordinal; the
			// library floors and caps every length itself.
			return {
				.Kind = static_cast<wormhole::ShapeKind>(state.Shape),
				.Size = {state.Size.X, state.Size.Y, state.Size.Z},
				.Depth = state.Depth,
				.Squash = state.Squash,
				.Softness = state.Softness,
			};
		}

		std::vector<Pair> ResolvePairs(const ecs::Store &store) {
			std::array<scene::WormholeState, scene::MAX_SCENE_WORMHOLES> states;
			const size_t count = scene::ResolveWormholes(store, states);
			std::vector<Pair> pairs;
			pairs.reserve(count);
			for (size_t index = 0; index < count; ++index)
				pairs.push_back(
					{states[index],
					 LibraryShape(states[index]),
					 ecs::Entity{states[index].EntityA},
					 ecs::Entity{states[index].EntityB},
					 {MouthMotion{states[index].FrameA, {}, {}}, MouthMotion{states[index].FrameB, {}, {}}}}
				);
			return pairs;
		}

		// Fills each mouth's motion over a tick of `seconds`.
		void ResolveMotion(const ecs::Store &store, std::vector<Pair> &pairs, double seconds) {
			for (Pair &pair : pairs) {
				for (size_t side = 0; side < 2; ++side) {
					const CFrame &now = side == 0 ? pair.State.FrameA : pair.State.FrameB;
					MouthMotion &motion = pair.Motion[side];
					motion = {now, Vector3::Zero, Vector3::Zero};
					const auto *previous = store.Get<scene::PreviousTransform>(side == 0 ? pair.A : pair.B);
					if (previous == nullptr || !(seconds > 0.0)) continue;
					motion.Previous = previous->Frame;
					motion.Linear = (now.Position - previous->Frame.Position) * float(1.0 / seconds);
					// The rotation over the tick as an axis and angle, over the tick.
					glm::quat turn = now.Rotation() * glm::conjugate(previous->Frame.Rotation());
					if (turn.w < 0.0f) turn = -turn;
					const float angle = 2.0f * std::acos(std::clamp(turn.w, -1.0f, 1.0f));
					const glm::vec3 axis(turn.x, turn.y, turn.z);
					const float length = glm::length(axis);
					if (length > 1e-7f) {
						const glm::vec3 spin = axis / length * (angle / float(seconds));
						motion.Angular = {spin.x, spin.y, spin.z};
					}
				}
			}
		}

		// Gives every mouth a `PreviousTransform`, so the next tick can tell how it moved.
		void TrackMouths(ecs::Store &store, const std::vector<Pair> &pairs) {
			for (const Pair &pair : pairs)
				for (const ecs::Entity mouth : {pair.A, pair.B})
					if (!store.Has<scene::PreviousTransform>(mouth))
						if (const auto *placed = store.Get<scene::Transform>(mouth))
							store.Set(mouth, scene::PreviousTransform{placed->Frame});
		}

		// The velocity of the point `at` carried by a moving mouth.
		Vector3 CarriedVelocity(const MouthMotion &motion, const CFrame &mouth, const Vector3 &at) {
			const glm::vec3 spin(motion.Angular.X, motion.Angular.Y, motion.Angular.Z);
			const glm::vec3 arm(at.X - mouth.Position.X, at.Y - mouth.Position.Y, at.Z - mouth.Position.Z);
			const glm::vec3 swept = glm::cross(spin, arm);
			return motion.Linear + Vector3{swept.x, swept.y, swept.z};
		}

		const Pair *FindPair(const std::vector<Pair> &pairs, ecs::Entity a, ecs::Entity b) {
			for (const Pair &pair : pairs)
				if (pair.A == a && pair.B == b) return &pair;
			return nullptr;
		}

		const CFrame &FrameOf(const Pair &pair, MouthSide side) {
			return side == MouthSide::A ? pair.State.FrameA : pair.State.FrameB;
		}

		// Side B's chart is mouth B's frame reflected (`wormhole::ChartReflection`).
		Double3 ChartSign(const Pair &pair, MouthSide side) {
			return side == MouthSide::A ? Double3{1.0, 1.0, 1.0} : wormhole::ChartReflection(pair.Shape.Kind);
		}

		Double3 Scaled(const Double3 &vector, const Double3 &signs) {
			return {vector.X * signs.X, vector.Y * signs.Y, vector.Z * signs.Z};
		}

		Double3 ToDouble(const Vector3 &vector) {
			return {vector.X, vector.Y, vector.Z};
		}

		Vector3 ToFloat(const Double3 &vector) {
			return {float(vector.X), float(vector.Y), float(vector.Z)};
		}

		Double3 PointToChart(const Pair &pair, MouthSide side, const Vector3 &world) {
			return Scaled(ToDouble(FrameOf(pair, side).PointToObjectSpace(world)), ChartSign(pair, side));
		}

		Double3 VectorToChart(const Pair &pair, MouthSide side, const Vector3 &world) {
			return Scaled(ToDouble(FrameOf(pair, side).VectorToObjectSpace(world)), ChartSign(pair, side));
		}

		Vector3 PointFromChart(const Pair &pair, MouthSide side, const Double3 &local) {
			return FrameOf(pair, side).PointToWorldSpace(ToFloat(Scaled(local, ChartSign(pair, side))));
		}

		Vector3 VectorFromChart(const Pair &pair, MouthSide side, const Double3 &local) {
			return FrameOf(pair, side).VectorToWorldSpace(ToFloat(Scaled(local, ChartSign(pair, side))));
		}

		MouthSide SideFromIndex(uint8_t side) {
			return side == 0 ? MouthSide::A : MouthSide::B;
		}

		uint8_t IndexOf(MouthSide side) {
			return side == MouthSide::A ? 0 : 1;
		}

		// The world rotation a rider's trip applied: exit chart * axes rotation *
		// entry chart inverse. Proper, because each chart reflection undoes the
		// surface's parity at its sheet.
		glm::quat
		TripRotation(const Pair &pair, MouthSide entry, MouthSide exit, const wormhole::RiderAxes &axes) {
			const std::array<Double3, 3> columns = wormhole::AxesRotation(axes);
			const Double3 into = ChartSign(pair, entry);
			const Double3 out = ChartSign(pair, exit);
			// S_exit * M * S_entry, with both reflections diagonal.
			glm::mat3 local;
			const double entrySigns[3] = {into.X, into.Y, into.Z};
			for (int column = 0; column < 3; ++column) {
				const Double3 turned = Scaled(columns[column], out) * entrySigns[column];
				local[column] = glm::vec3(float(turned.X), float(turned.Y), float(turned.Z));
			}
			// The axes are re-orthonormalised each substep, so this is a rotation
			// up to rounding; rebuilding Z keeps it exactly proper.
			local[2] = glm::normalize(glm::cross(local[0], local[1]));
			const glm::quat middle = glm::quat_cast(local);
			return glm::normalize(
				FrameOf(pair, exit).Rotation() * middle * glm::conjugate(FrameOf(pair, entry).Rotation())
			);
		}

		Vector3 Rotate(const glm::quat &rotation, const Vector3 &vector) {
			const glm::vec3 turned = rotation * glm::vec3(vector.X, vector.Y, vector.Z);
			return {turned.x, turned.y, turned.z};
		}

		// The rider's state in library types, and back.
		wormhole::WormholeRider LoadRider(const scene::WormholeRider &stored) {
			wormhole::WormholeRider rider;
			rider.State.Position = {
				stored.Position[0], stored.Position[1], stored.Position[2], stored.Position[3]
			};
			rider.State.Direction = {
				stored.Direction[0], stored.Direction[1], stored.Direction[2], stored.Direction[3]
			};
			rider.Speed = stored.Speed;
			return rider;
		}

		wormhole::RiderAxes LoadAxes(const scene::WormholeRider &stored) {
			wormhole::RiderAxes axes;
			for (size_t axis = 0; axis < 3; ++axis)
				axes.Axes[axis] = {
					stored.Axes[4 * axis],
					stored.Axes[4 * axis + 1],
					stored.Axes[4 * axis + 2],
					stored.Axes[4 * axis + 3]
				};
			return axes;
		}

		void StoreRider(
			scene::WormholeRider &stored,
			const wormhole::WormholeRider &rider,
			const wormhole::RiderAxes &axes
		) {
			const Double4 &position = rider.State.Position;
			const Double4 &direction = rider.State.Direction;
			const double positions[4] = {position.X, position.Y, position.Z, position.W};
			const double directions[4] = {direction.X, direction.Y, direction.Z, direction.W};
			std::copy(positions, positions + 4, stored.Position);
			std::copy(directions, directions + 4, stored.Direction);
			for (size_t axis = 0; axis < 3; ++axis) {
				const Double4 &value = axes.Axes[axis];
				stored.Axes[4 * axis] = value.X;
				stored.Axes[4 * axis + 1] = value.Y;
				stored.Axes[4 * axis + 2] = value.Z;
				stored.Axes[4 * axis + 3] = value.W;
			}
			stored.Speed = rider.Speed;
		}

		void StoreShape(scene::WormholeRider &stored, const Pair &pair) {
			stored.Size = pair.State.Size;
			stored.Depth = pair.State.Depth;
			stored.Squash = pair.State.Squash;
			stored.Softness = pair.State.Softness;
			stored.Shape = pair.State.Shape;
		}

		bool ShapeChanged(const scene::WormholeRider &stored, const Pair &pair) {
			return !(stored.Size == pair.State.Size) || stored.Depth != pair.State.Depth ||
				   stored.Squash != pair.State.Squash || stored.Softness != pair.State.Softness ||
				   stored.Shape != pair.State.Shape;
		}

		wormhole::WormholeShape StoredShape(const scene::WormholeRider &stored) {
			scene::WormholeState state;
			state.Size = stored.Size;
			state.Depth = stored.Depth;
			state.Squash = stored.Squash;
			state.Softness = stored.Softness;
			state.Shape = stored.Shape;
			return LibraryShape(state);
		}

		// Where a rider is drawn and found while parked: its surface point's XYZ
		// in the chart of the side its w is on.
		Vector3 Projection(const Pair &pair, const wormhole::WormholeRider &rider) {
			return PointFromChart(
				pair, wormhole::SideOf(rider.State.Position), rider.State.Position.Spatial()
			);
		}

		void Record(ecs::Store &store, ecs::Entity rider, scene::WormholeCrossingKind kind, uint8_t side) {
			auto *log = store.ResourceMutable<scene::WormholeCrossingLog>();
			if (log == nullptr) {
				store.SetResource(scene::WormholeCrossingLog{});
				log = store.ResourceMutable<scene::WormholeCrossingLog>();
			}
			if (log->Events.size() >= scene::MAX_WORMHOLE_CROSSING_EVENTS)
				log->Events.erase(log->Events.begin());
			log->Events.push_back({rider, kind, side});
			++log->Total;
		}

		// The authority protocol at w = 0. An Offer when w changes sign, a Commit
		// once past the band on the offered side, a Cancel when it comes back
		// across w = 0 first. The band scales with the depth, so a 1 mm throat
		// commits within a fraction of a millimetre.
		//
		// `record` takes each step as it is made; a prediction passes none.
		template <class Recorder>
		void StepAuthority(scene::WormholeRider &stored, const Pair &pair, Recorder &&record) {
			const double w = stored.Position[3];
			const double band = AUTHORITY_BAND * wormhole::EffectiveDepth(pair.Shape);
			const uint8_t onSide = w < 0.0 ? 0 : 1;
			if (!stored.Offered) {
				if (onSide != stored.AuthoritySide) {
					stored.Offered = true;
					record(scene::WormholeCrossingKind::Offer, onSide);
				}
			} else if (onSide == stored.AuthoritySide) {
				stored.Offered = false;
				record(scene::WormholeCrossingKind::Cancel, stored.AuthoritySide);
			}
			if (stored.Offered && std::abs(w) >= band && onSide != stored.AuthoritySide) {
				stored.AuthoritySide = onSide;
				stored.Offered = false;
				record(scene::WormholeCrossingKind::Commit, onSide);
			}
		}

		void UpdateAuthority(
			ecs::Store &store, ecs::Entity entity, scene::WormholeRider &stored, const Pair &pair
		) {
			StepAuthority(stored, pair, [&](scene::WormholeCrossingKind kind, uint8_t side) {
				Record(store, entity, kind, side);
			});
		}

		// The humanoid driving a root body, if any.
		const scene::Humanoid *HumanoidOf(ecs::Store &store, ecs::Entity body, ecs::Entity *row = nullptr) {
			const scene::Humanoid *found = nullptr;
			store.Each<const scene::Humanoid>([&](ecs::Entity entity, const scene::Humanoid &humanoid) {
				const ecs::Entity root = humanoid.RootPart == ecs::NULL_ENTITY ? entity : humanoid.RootPart;
				if (root == body) {
					found = &humanoid;
					if (row != nullptr) *row = entity;
				}
			});
			return found;
		}

		// The earliest capture of a world segment.
		struct Capture {
			const Pair *Into = nullptr;
			MouthSide Side = MouthSide::A;
			double Fraction = 2.0;
			// Where the segment entered, in world terms through the mouth's
			// current frame.
			Vector3 At;
		};

		// Points a walking character along `move` and gives it its speed, as far
		// from a doorway's edge as the frame outside holds it. There is no frame in the
		// throat, and one that walked onto the edge would stay there: the way
		// forward meets the surface head on.
		//
		// @param seconds How long it is about to walk for.
		void SteerCharacter(
			const Pair &pair,
			MouthSide entry,
			const Vector3 &move,
			float walkSpeed,
			double seconds,
			const wormhole::RiderAxes &axes,
			wormhole::WormholeRider &rider
		) {
			rider.Speed = 0.0;
			const double input = move.Magnitude();
			const double step = input * walkSpeed * seconds;
			if (!(step > 0.0)) return;
			Double4 wanted = wormhole::AlongAxes(axes, VectorToChart(pair, entry, move));
			const double length = wanted.Length();
			if (!(length > 0.0)) return;
			double share = 1.0;
			if (wormhole::IsThinShape(pair.Shape)) {
				const double x = rider.State.Position.X;
				const double y = rider.State.Position.Y;
				const auto distance = [&](double atX, double atY) {
					return wormhole::OpeningDistance(pair.Shape, atX, atY);
				};
				const double half = -distance(0.0, 0.0);
				const double room = std::min(double(scene::R6_CAPSULE_RADIUS), 0.75 * half);
				const double probe = 1e-4 * half;
				const Double3 slope{
					distance(x + probe, y) - distance(x - probe, y),
					distance(x, y + probe) - distance(x, y - probe),
					0.0,
				};
				if (slope.Length() > 0.0) {
					const Double3 out = slope.Unit();
					// What is left before it touches, or how far it is past that.
					const double gap = -distance(x, y) - room;
					const double outward = wanted.X * out.X + wanted.Y * out.Y;
					const double most = length * std::clamp(gap / step, -1.0, 1.0);
					if (outward > most) {
						wanted.X += out.X * (most - outward);
						wanted.Y += out.Y * (most - outward);
						share = std::min(wanted.Length() / length, 1.0);
					}
				}
			}
			if (wormhole::SteerRider(pair.Shape, rider, wanted)) rider.Speed = share * input * walkSpeed;
		}

		// Whether a side's mouth is a stand-in for another world's mouth.
		bool Remote(const Pair &pair, MouthSide side) {
			return pair.State.RemoteSide == IndexOf(side);
		}

		// Whether nothing may leave through a side: its mouth is a stand-in, or
		// the cells around it are not loaded yet (`scene::IsRegionLoaded`). For the
		// player whose body it is, or null.
		bool Shut(const ecs::Store &store, const Pair &pair, MouthSide side, ecs::Entity player) {
			return Remote(pair, side) || !scene::IsRegionLoaded(
											 store,
											 FrameOf(pair, side).Position,
											 pair.State.LensRadius + scene::PORTAL_ARRIVAL_MARGIN,
											 player
										 );
		}

		// The player a rider's body is the character of, or null.
		ecs::Entity PlayerOfRider(const ecs::Store &store, ecs::Entity body) {
			const ecs::Entity model = store.ParentOf(body);
			return store.Has<scene::Character>(model) ? scene::PlayerOf(store, model) : ecs::NULL_ENTITY;
		}

		// The player a client predicts, or null.
		ecs::Entity PredictedPlayer(const ecs::Store &store) {
			const auto *local = store.Resource<scene::LocalPlayer>();
			return local == nullptr ? ecs::NULL_ENTITY : local->Instance;
		}

		// Advances a rider by `seconds`. A rider that would leave through a
		// stand-in is the far world's to finish, and one that would leave into
		// cells that are not here would fall out of the world, so either stops
		// inside the throat: at the longest halving of `seconds` that keeps it
		// in, which takes it at least half way to the far edge each tick and so
		// across w = 0 however short the throat and however long the tick. It
		// then waits there for its handoff to seal, or for the cells. The
		// returned step never leaves through a side that is shut.
		wormhole::RiderStep AdvanceHeld(
			const ecs::Store &store,
			const Pair &pair,
			wormhole::WormholeRider &rider,
			wormhole::RiderAxes &axes,
			double seconds,
			ecs::Entity player
		) {
			const wormhole::WormholeRider before = rider;
			const wormhole::RiderAxes axesBefore = axes;
			const wormhole::MarchSettings settings = wormhole::RiderSettings(pair.Shape);
			const wormhole::RiderStep step =
				wormhole::AdvanceOrientedRider(pair.Shape, rider, axes, seconds, settings);
			if (!step.Left || !Shut(store, pair, step.LeftSide, player)) return step;
			rider = before;
			axes = axesBefore;
			double part = seconds;
			for (int halving = 0; halving < 30; ++halving) {
				part *= 0.5;
				wormhole::WormholeRider trial = before;
				wormhole::RiderAxes trialAxes = axesBefore;
				const wormhole::RiderStep held =
					wormhole::AdvanceOrientedRider(pair.Shape, trial, trialAxes, part, settings);
				if (held.Lost) break;
				if (held.Left) continue;
				rider = trial;
				axes = trialAxes;
				return held;
			}
			wormhole::RiderStep stay;
			stay.W = rider.State.Position.W;
			return stay;
		}

		// The earliest capture over every mouth this world owns. A stand-in's
		// surroundings are another world's, so nothing here enters through it:
		// only an eye already away beyond `awayBeyond` does, and through no other.
		// The segment's start is taken against the mouth where it was at the
		// tick's start, so a moving mouth sweeps up what it passes over.
		Capture FirstCaptureOf(
			const std::vector<Pair> &pairs,
			const Vector3 &from,
			const Vector3 &to,
			ecs::Entity awayBeyond = ecs::NULL_ENTITY
		) {
			Capture best;
			for (const Pair &pair : pairs) {
				for (const MouthSide side : {MouthSide::A, MouthSide::B}) {
					const ecs::Entity mouth = side == MouthSide::A ? pair.A : pair.B;
					const bool open =
						awayBeyond == ecs::NULL_ENTITY ? !Remote(pair, side) : mouth == awayBeyond;
					if (!open) continue;
					const CFrame &previous = pair.Motion[IndexOf(side)].Previous;
					const Double3 start =
						Scaled(ToDouble(previous.PointToObjectSpace(from)), ChartSign(pair, side));
					const Double3 end = PointToChart(pair, side, to);
					const std::optional<double> fraction = wormhole::FirstCapture(pair.Shape, start, end);
					if (fraction && *fraction < best.Fraction)
						best = {
							&pair,
							side,
							*fraction,
							PointFromChart(pair, side, start + (end - start) * *fraction)
						};
				}
			}
			return best;
		}

		// Where a simulated body's path over the tick enters a mouth first. One
		// that bounced inside a step flew from turn to turn, so it can have gone
		// in and come back out between two end points that both lie outside.
		struct PathEntry {
			Capture At;
			// Its velocity there, and where that leg of the path led.
			Vector3 Linear;
			Vector3 Toward;
		};

		PathEntry FirstEntryOf(
			const std::vector<Pair> &pairs,
			std::span<const PathTurn> turns,
			ecs::Entity entity,
			const Vector3 &from,
			const Vector3 &to,
			const Vector3 &linear,
			double seconds
		) {
			Vector3 start = from;
			double spent = 0.0;
			auto turn =
				std::lower_bound(turns.begin(), turns.end(), entity, [](const PathTurn &a, ecs::Entity b) {
					return a.Owner.Id < b.Id;
				});
			const auto leg = [&](const Vector3 &end, double until, const Vector3 &speed) {
				PathEntry entry{FirstCaptureOf(pairs, start, end), speed, end};
				entry.At.Fraction = spent + (until - spent) * entry.At.Fraction;
				start = end;
				spent = until;
				return entry;
			};
			for (; turn != turns.end() && turn->Owner == entity; ++turn) {
				const double until = seconds > 0.0 ? std::clamp(turn->Seconds / seconds, spent, 1.0) : spent;
				const PathEntry entry = leg(turn->At, until, turn->Linear);
				if (entry.At.Into != nullptr) return entry;
			}
			return leg(to, 1.0, linear);
		}

		// The mouth an owner-moved thing (a part a script moves, a camera)
		// enters on its step. A step that starts already inside a capture region
		// is no entry: its owner put it there, and a camera spawned at a mouth's
		// centre (a replica's starts at the origin) goes where it is written to.
		Capture OwnerEntryOf(
			const std::vector<Pair> &pairs,
			const Vector3 &from,
			const Vector3 &to,
			ecs::Entity awayBeyond = ecs::NULL_ENTITY
		) {
			const Capture capture = FirstCaptureOf(pairs, from, to, awayBeyond);
			return capture.Fraction > 0.0 ? capture : Capture{};
		}

		// Starts a rider at a captured world point, moving along a world heading.
		std::optional<std::pair<wormhole::WormholeRider, wormhole::RiderAxes>>
		StartRider(const Capture &capture, const Vector3 &at, const Vector3 &heading, double speed) {
			Double3 local = VectorToChart(*capture.Into, capture.Side, heading);
			if (!(local.Length() > 0.0)) local = {0.0, 0.0, 1.0};
			std::optional<wormhole::WormholeRider> rider = wormhole::EnterRider(
				capture.Into->Shape,
				capture.Side,
				PointToChart(*capture.Into, capture.Side, at),
				local.Unit() * speed
			);
			if (!rider) return std::nullopt;
			wormhole::RiderAxes axes;
			wormhole::TransportAxes(capture.Into->Shape, rider->State, axes);
			return std::pair{*rider, axes};
		}

		// A point along a segment.
		Vector3 Along(const Vector3 &from, const Vector3 &to, double fraction) {
			return from + (to - from) * float(fraction);
		}

		// Restores what parking removed and gives the body its mapped motion.
		void Unpark(
			ecs::Store &store,
			ecs::Entity entity,
			const scene::WormholeRider &stored,
			const Vector3 &linear,
			const Vector3 &angular
		) {
			if (stored.HadCollider) store.Set(entity, stored.Parked);
			if (stored.WasSimulated) store.Set(entity, scene::Simulated{});
			if (stored.HadMotion || stored.WasSimulated) store.Set(entity, scene::Motion{linear, angular});
		}

		void Park(ecs::Store &store, ecs::Entity entity, scene::WormholeRider &stored) {
			if (const scene::Collider *collider = store.Get<scene::Collider>(entity)) {
				stored.Parked = *collider;
				stored.HadCollider = true;
				store.Remove<scene::Collider>(entity);
			}
			if (const scene::Motion *motion = store.Get<scene::Motion>(entity)) {
				stored.Angular = motion->Angular;
				stored.HadMotion = true;
				store.Remove<scene::Motion>(entity);
			}
			if (store.Has<scene::Simulated>(entity)) {
				stored.WasSimulated = true;
				store.Remove<scene::Simulated>(entity);
			}
		}

		// The map a crossing applies, as `scene::PortalTransit::Frame` composes
		// it: the trip's turn, and the offset that takes the entry point to
		// where the body was placed.
		CFrame TransitMap(const glm::quat &rotation, const Vector3 &from, const Vector3 &to) {
			return CFrame(to - Rotate(rotation, from), rotation);
		}

		// Tells the presenting host the body went through, the way a planar
		// crossing does, so a following camera turns with it and the drawn pose
		// does not streak from the entry mouth.
		void MarkTransit(
			ecs::Store &store,
			ecs::Entity entity,
			const glm::quat &rotation,
			const Vector3 &from,
			const Vector3 &to
		) {
			scene::PortalTransit went;
			if (const auto *previous = store.Get<scene::PortalTransit>(entity)) went = *previous;
			went.Frame = (TransitMap(rotation, from, to) * went.Frame).Orthonormalize();
			++went.Serial;
			store.Set(entity, went);
			store.Set(entity, scene::PortalTransitSeen{went.Serial});
		}

		// Where a body rider that left is placed, and how it moves: its pose
		// turned by the trip from `rotation`, its velocity mapped.
		struct Release {
			CFrame Placed;
			Vector3 Linear;
			glm::quat Turn{1, 0, 0, 0};
		};

		Release ReleaseOf(
			const scene::WormholeRider &stored,
			const Pair &pair,
			const wormhole::RiderStep &step,
			const wormhole::RiderAxes &axes,
			const glm::quat &rotation
		) {
			const MouthSide entry = SideFromIndex(stored.EntrySide);
			const glm::quat turn = TripRotation(pair, entry, step.LeftSide, axes);
			// The chart velocity is relative to the exit mouth; a moving mouth
			// adds its own: vB = uB + R (vA - uA), with uA taken off at entry.
			const MouthMotion &exit = pair.Motion[IndexOf(step.LeftSide)];
			Vector3 position = PointFromChart(pair, step.LeftSide, step.Position);
			const Vector3 velocity = VectorFromChart(pair, step.LeftSide, step.Velocity) +
									 CarriedVelocity(exit, FrameOf(pair, step.LeftSide), position);
			position = position + velocity * float(step.RemainingSeconds);
			return {CFrame(position, glm::normalize(turn * rotation)), velocity, turn};
		}

		// Finishes a body rider that left: placed in world, unparked, mapped.
		void ReleaseBody(
			ecs::Store &store,
			ecs::Entity entity,
			scene::WormholeRider stored,
			const Pair &pair,
			const wormhole::RiderStep &step,
			const wormhole::RiderAxes &axes
		) {
			const scene::Transform *now = store.Get<scene::Transform>(entity);
			const glm::quat rotation = now == nullptr ? glm::quat{1, 0, 0, 0} : now->Frame.Rotation();
			const Release out = ReleaseOf(stored, pair, step, axes, rotation);
			const MouthMotion &exit = pair.Motion[IndexOf(step.LeftSide)];
			store.Remove<scene::WormholeRider>(entity);
			store.Set(entity, scene::Transform{out.Placed});
			store.Set(entity, scene::PreviousTransform{out.Placed});
			// wB = omegaB + R (wA - omegaA), with omegaA taken off at entry.
			Unpark(store, entity, stored, out.Linear, Rotate(out.Turn, stored.Angular) + exit.Angular);
			MarkTransit(store, entity, out.Turn, stored.Entry.Position, out.Placed.Position);
		}

		// Gives up on a rider whose step failed or whose mouth went away: it is
		// left where it is drawn, at rest.
		void Eject(ecs::Store &store, ecs::Entity entity, const scene::WormholeRider &stored) {
			ENGINE_LOG(core::LogLevel::Debug, "physics", "wormhole rider {} ejected", entity.Id);
			const scene::WormholeRider copy = stored;
			store.Remove<scene::WormholeRider>(entity);
			if (copy.Kind == scene::WormholeRiderKind::Body ||
				copy.Kind == scene::WormholeRiderKind::Character)
				Unpark(store, entity, copy, Vector3::Zero, Vector3::Zero);
			else if (copy.HadCollider)
				store.Set(entity, copy.Parked);
		}

		// Re-seats a rider after a live edit of its pair. False when it cannot settle.
		bool FollowEdits(scene::WormholeRider &stored, const Pair &pair) {
			if (!ShapeChanged(stored, pair)) return true;
			wormhole::WormholeRider rider = LoadRider(stored);
			wormhole::RiderAxes axes = LoadAxes(stored);
			if (!wormhole::RescaleRider(rider, StoredShape(stored), pair.Shape)) return false;
			wormhole::TransportAxes(pair.Shape, rider.State, axes);
			StoreRider(stored, rider, axes);
			StoreShape(stored, pair);
			return true;
		}

		// One owner-moved step, told apart as relative or absolute.
		struct OwnerStep {
			Vector3 Move;
			glm::quat Turn{1, 0, 0, 0};
			bool Cut = false;
			bool Rebased = false;
		};

		// An absolute owner's step is read in its own chart, unless its write
		// lands nearer the pose this system wrote than its own chart puts it:
		// then the owner read the mapped pose back and wrote relative to it
		// (`view.CFrame = view.CFrame + step`), so the step is taken from
		// Written and its chart is the world's again (`Rebased`).
		OwnerStep StepOf(const scene::WormholeTraveller &traveller, const CFrame &intended) {
			OwnerStep step;
			const Vector3 relative = intended.Position - traveller.Written.Position;
			if (traveller.Absolute) {
				const glm::quat chart = traveller.Chart.Rotation();
				step.Move = Rotate(chart, intended.Position - traveller.Intended.Position);
				step.Turn = chart * intended.Rotation() * glm::conjugate(traveller.Intended.Rotation()) *
							glm::conjugate(chart);
				if (relative.Magnitude() < step.Move.Magnitude()) {
					step.Move = relative;
					step.Turn = intended.Rotation() * glm::conjugate(traveller.Written.Rotation());
					step.Rebased = true;
				}
			} else {
				step.Move = relative;
				step.Turn = intended.Rotation() * glm::conjugate(traveller.Written.Rotation());
			}
			step.Cut = step.Move.Magnitude() > CUT_DISTANCE;
			return step;
		}

		bool SameFrame(const CFrame &left, const CFrame &right) {
			return std::memcmp(&left, &right, sizeof(CFrame)) == 0;
		}

		// Records that the active camera's eye left through `side` of `pair`:
		// away in the far world when that is a stand-in, else here.
		void PlaceEye(ecs::Store &store, const Pair &pair, MouthSide side) {
			if (Remote(pair, side))
				store.SetResource(
					scene::EyeWorld{side == MouthSide::A ? pair.A : pair.B, pair.State.RemoteWorld}
				);
			else
				store.RemoveResource<scene::EyeWorld>();
		}

		// The stand-in the active camera's eye is away beyond, or null. An eye
		// whose stand-in no longer opens anything is back here.
		ecs::Entity EyeAwayBeyond(ecs::Store &store, const std::vector<Pair> &pairs) {
			const auto *away = store.Resource<scene::EyeWorld>();
			if (away == nullptr) return ecs::NULL_ENTITY;
			for (const Pair &pair : pairs)
				for (const MouthSide side : {MouthSide::A, MouthSide::B})
					if (Remote(pair, side) && (side == MouthSide::A ? pair.A : pair.B) == away->StandIn &&
						pair.State.RemoteWorld == away->World)
						return away->StandIn;
			store.RemoveResource<scene::EyeWorld>();
			return ecs::NULL_ENTITY;
		}

		// Moves an owner-moved thing (a part or a free camera) by its owner's
		// latest write, through any mouth it enters, and writes its Transform.
		// The first call only records where it is.
		//
		// @return Whether it is riding afterwards.
		bool MoveTraveller(
			ecs::Store &store,
			ecs::Entity entity,
			const std::vector<Pair> &pairs,
			scene::WormholeRiderKind kind,
			bool absolute
		) {
			const scene::Transform *placed = store.Get<scene::Transform>(entity);
			if (placed == nullptr) return false;
			const CFrame intended = placed->Frame;
			const bool eye = kind == scene::WormholeRiderKind::Camera;
			const ecs::Entity awayBeyond = eye ? EyeAwayBeyond(store, pairs) : ecs::NULL_ENTITY;
			const auto *known = store.Get<scene::WormholeTraveller>(entity);
			if (known == nullptr || known->Following) {
				if (eye) store.RemoveResource<scene::EyeWorld>();
				store.Set(entity, scene::WormholeTraveller{intended, intended, CFrame{}, absolute});
				return false;
			}
			scene::WormholeTraveller traveller = *known;
			traveller.Absolute = absolute;
			if (SameFrame(intended, traveller.Written)) return store.Has<scene::WormholeRider>(entity);
			const OwnerStep step = StepOf(traveller, intended);
			if (step.Cut) {
				if (eye) store.RemoveResource<scene::EyeWorld>();
				if (const auto *stored = store.Get<scene::WormholeRider>(entity))
					Eject(store, entity, *stored);
				store.Set(entity, scene::WormholeTraveller{intended, intended, CFrame{}, absolute});
				return false;
			}
			if (step.Rebased) traveller.Chart = CFrame{};
			glm::quat rotation = glm::normalize(step.Turn * traveller.Written.Rotation());
			Vector3 position = traveller.Written.Position;
			double distance = step.Move.Magnitude();

			std::optional<scene::WormholeRider> stored;
			const Pair *pair = nullptr;
			wormhole::WormholeRider rider;
			wormhole::RiderAxes axes;
			if (const auto *found = store.Get<scene::WormholeRider>(entity)) {
				stored = *found;
				pair = FindPair(pairs, stored->MouthA, stored->MouthB);
				if (pair == nullptr || !FollowEdits(*stored, *pair)) {
					Eject(store, entity, *stored);
					stored.reset();
				} else {
					rider = LoadRider(*stored);
					axes = LoadAxes(*stored);
					const MouthSide entry = SideFromIndex(stored->EntrySide);
					const Double4 wanted = wormhole::AlongAxes(axes, VectorToChart(*pair, entry, step.Move));
					if (!wormhole::SteerRider(pair->Shape, rider, wanted)) distance = 0.0;
				}
			} else if (distance > 0.0) {
				const Vector3 to = position + step.Move;
				const Capture capture = OwnerEntryOf(pairs, position, to, awayBeyond);
				const Vector3 at = capture.Into == nullptr ? to : Along(position, to, capture.Fraction);
				if (capture.Into != nullptr) {
					if (auto started = StartRider(capture, at, step.Move, 1.0)) {
						pair = capture.Into;
						stored = scene::WormholeRider{};
						stored->MouthA = pair->A;
						stored->MouthB = pair->B;
						stored->Kind = kind;
						stored->EntrySide = IndexOf(capture.Side);
						stored->AuthoritySide = stored->EntrySide;
						stored->Entry = CFrame(at, rotation);
						StoreShape(*stored, *pair);
						if (const scene::Collider *collider = store.Get<scene::Collider>(entity)) {
							stored->Parked = *collider;
							stored->HadCollider = true;
							store.Remove<scene::Collider>(entity);
						}
						rider = started->first;
						axes = started->second;
						distance *= 1.0 - capture.Fraction;
					}
				}
				position = at;
				if (!stored) distance = 0.0;
			}

			bool riding = false;
			if (stored) {
				const MouthSide entry = SideFromIndex(stored->EntrySide);
				wormhole::RiderStep advanced;
				if (distance > 0.0) {
					rider.Speed = distance;
					advanced = wormhole::AdvanceOrientedRider(
						pair->Shape, rider, axes, 1.0, wormhole::RiderSettings(pair->Shape)
					);
				}
				StoreRider(*stored, rider, axes);
				UpdateAuthority(store, entity, *stored, *pair);
				if (advanced.Lost) {
					position = Projection(*pair, rider);
					Eject(store, entity, *stored);
				} else if (advanced.Left) {
					const glm::quat turn = TripRotation(*pair, entry, advanced.LeftSide, axes);
					position = PointFromChart(*pair, advanced.LeftSide, advanced.Position) +
							   VectorFromChart(*pair, advanced.LeftSide, advanced.Velocity) *
								   float(advanced.RemainingSeconds);
					rotation = glm::normalize(turn * rotation);
					traveller.Chart =
						CFrame(Vector3::Zero, glm::normalize(turn * traveller.Chart.Rotation()));
					store.Remove<scene::WormholeRider>(entity);
					if (stored->HadCollider) store.Set(entity, stored->Parked);
					if (eye) PlaceEye(store, *pair, advanced.LeftSide);
				} else {
					store.Set(entity, *stored);
					position = Projection(*pair, rider);
					riding = true;
				}
			}
			traveller.Written = CFrame(position, rotation);
			traveller.Intended = intended;
			store.Set(entity, traveller);
			store.Set(entity, scene::Transform{traveller.Written});
			if (kind == scene::WormholeRiderKind::Kinematic)
				store.Set(entity, scene::PreviousTransform{traveller.Written});
			return riding;
		}
	}

	namespace {
		// The authority's riders, published for observers: one riding per body
		// rider, none without one. A replica only reads them.
		void SyncRidings(ecs::Store &store) {
			if (store.AdoptOnly()) return;
			std::vector<std::pair<ecs::Entity, scene::WormholeRiding>> riding;
			store.Each<const scene::WormholeRider>([&](ecs::Entity entity,
													   const scene::WormholeRider &rider) {
				if (rider.Kind == scene::WormholeRiderKind::Body ||
					rider.Kind == scene::WormholeRiderKind::Character)
					riding.emplace_back(entity, scene::RidingOf(rider));
			});
			std::vector<ecs::Entity> stale;
			store.Each<const scene::WormholeRiding>([&](ecs::Entity entity, const scene::WormholeRiding &) {
				const auto *rider = store.Get<scene::WormholeRider>(entity);
				if (rider == nullptr || (rider->Kind != scene::WormholeRiderKind::Body &&
										 rider->Kind != scene::WormholeRiderKind::Character))
					stale.push_back(entity);
			});
			for (const ecs::Entity entity : stale)
				store.Remove<scene::WormholeRiding>(entity);
			for (const auto &[entity, value] : riding)
				store.Set(entity, value);
		}

		// Whether this replica predicts `body`: it simulates it, or it is the
		// local player's (by `NetworkOwner`, or as its character's root). The
		// authority parks a rider, so the delta that brings its riding also
		// takes its `Simulated` away; ownership is what survives that delta.
		bool PredictedHere(ecs::Store &store, ecs::Entity body) {
			if (store.Has<scene::Simulated>(body)) return true;
			const auto *local = store.Resource<scene::LocalPlayer>();
			if (local == nullptr || local->Instance == ecs::NULL_ENTITY) return false;
			if (scene::NetworkOwnerOf(store, body) == local->Instance) return true;
			const ecs::Entity model = scene::CharacterOf(store, local->Instance);
			return model != ecs::NULL_ENTITY && store.IsDescendantOf(body, model) &&
				   HumanoidOf(store, body) != nullptr;
		}

		// The rider a published riding describes, entered at `entry`.
		scene::WormholeRider
		RiderOf(const scene::WormholeRiding &riding, const Pair &pair, const CFrame &entry) {
			scene::WormholeRider stored;
			stored.MouthA = riding.MouthA;
			stored.MouthB = riding.MouthB;
			std::copy(std::begin(riding.Position), std::end(riding.Position), stored.Position);
			std::copy(std::begin(riding.Direction), std::end(riding.Direction), stored.Direction);
			std::copy(std::begin(riding.Axes), std::end(riding.Axes), stored.Axes);
			stored.Speed = riding.Speed;
			stored.Kind = riding.Kind;
			stored.EntrySide = riding.EntrySide;
			stored.AuthoritySide = riding.AuthoritySide;
			stored.Offered = riding.Offered;
			stored.Entry = entry;
			StoreShape(stored, pair);
			return stored;
		}

		// A body this replica predicts that the authority says is riding, and
		// that is not riding here yet: it takes the authority's state and is
		// parked, so prediction carries on through the throat, including after
		// arriving from another world mid-throat.
		void AdoptRidings(ecs::Store &store, const std::vector<Pair> &pairs) {
			std::vector<std::pair<ecs::Entity, scene::WormholeRiding>> adopt;
			store.Each<const scene::WormholeRiding>([&](ecs::Entity entity, const scene::WormholeRiding &) {
				if (!store.Has<scene::WormholeRider>(entity))
					adopt.emplace_back(entity, scene::WormholeRiding{});
			});
			std::erase_if(adopt, [&](auto &candidate) {
				if (!PredictedHere(store, candidate.first)) return true;
				candidate.second = *store.Get<scene::WormholeRiding>(candidate.first);
				return false;
			});
			for (const auto &[entity, riding] : adopt) {
				const Pair *pair = FindPair(pairs, riding.MouthA, riding.MouthB);
				if (pair == nullptr) continue;
				const scene::Transform *placed = store.Get<scene::Transform>(entity);
				scene::WormholeRider stored =
					RiderOf(riding, *pair, placed == nullptr ? CFrame{} : placed->Frame);
				Park(store, entity, stored);
				store.Set(entity, stored);
			}
		}
	}

	size_t PlaceWormholeFrames(ecs::Store &store) {
		const std::vector<Pair> pairs = ResolvePairs(store);
		struct Wanted {
			ecs::Entity Mouth;
			uint32_t Index;
			CFrame Frame;
			Vector3 Half;
		};
		std::vector<Wanted> wanted;
		std::array<wormhole::FramePiece, wormhole::MAX_FRAME_PIECES> pieces;
		for (const Pair &pair : pairs) {
			const size_t count = wormhole::FramePieces(pair.Shape, pieces);
			for (const MouthSide side : {MouthSide::A, MouthSide::B}) {
				// The stand-in's frame is the far world's to build.
				if (Remote(pair, side)) continue;
				const ecs::Entity mouth = side == MouthSide::A ? pair.A : pair.B;
				for (size_t index = 0; index < count; ++index) {
					const wormhole::FramePiece &piece = pieces[index];
					// Built in chart A terms; side B's chart reflection maps the
					// symmetric frame onto itself, so the mouth frame alone places it.
					const glm::quat turn = glm::angleAxis(float(piece.TurnZ), glm::vec3(0, 0, 1));
					const CFrame local(ToFloat(piece.Centre), turn);
					wanted.push_back(
						{mouth, uint32_t(index), FrameOf(pair, side) * local, ToFloat(piece.HalfExtent)}
					);
				}
			}
		}
		std::vector<ecs::Entity> stale;
		store.Each<const scene::WormholeFramePiece>([&](ecs::Entity entity,
														const scene::WormholeFramePiece &piece) {
			const auto match = std::find_if(wanted.begin(), wanted.end(), [&](const Wanted &want) {
				return want.Mouth == piece.Mouth && want.Index == piece.Index;
			});
			if (match == wanted.end()) {
				stale.push_back(entity);
				return;
			}
			const scene::Transform *placed = store.Get<scene::Transform>(entity);
			const scene::Collider *collider = store.Get<scene::Collider>(entity);
			if (placed == nullptr || !SameFrame(placed->Frame, match->Frame) || collider == nullptr ||
				!(collider->Extent == match->Half))
				stale.push_back(entity);
			else
				match->Mouth = ecs::NULL_ENTITY;
		});
		for (const ecs::Entity entity : stale)
			store.Destroy(entity);
		size_t alive = 0;
		for (const Wanted &want : wanted) {
			++alive;
			if (want.Mouth == ecs::NULL_ENTITY) continue;
			const ecs::Entity piece = store.Create();
			store.Set(piece, scene::Transform{want.Frame});
			store.Set(piece, scene::Bounds{want.Half});
			scene::Collider collider;
			collider.Extent = want.Half;
			collider.Shape = scene::ShapeKind::Box;
			collider.CanQuery = false;
			store.Set(piece, collider);
			store.Set(piece, scene::WormholeFramePiece{want.Mouth, want.Index});
		}
		return alive;
	}

	size_t StepWormholeRiders(ecs::Store &store) {
		std::vector<Pair> pairs = ResolvePairs(store);
		const double seconds = PhysicsStepSeconds(store);
		ResolveMotion(store, pairs, seconds);
		TrackMouths(store, pairs);
		const bool mouthsMoved = std::any_of(pairs.begin(), pairs.end(), [](const Pair &pair) {
			return !SameFrame(pair.Motion[0].Previous, pair.State.FrameA) ||
				   !SameFrame(pair.Motion[1].Previous, pair.State.FrameB);
		});
		if (store.AdoptOnly()) AdoptRidings(store, pairs);

		if (!pairs.empty()) ENGINE_DELTA_ROWS("physics.wormholes.pairs", pairs.size(), mouthsMoved ? 1 : 0);
		// Existing body riders: one tick along the surface.
		std::vector<ecs::Entity> bodies;
		std::vector<ecs::Entity> owned;
		store.Each<const scene::WormholeRider>([&](ecs::Entity entity, const scene::WormholeRider &rider) {
			if (rider.Kind == scene::WormholeRiderKind::Body ||
				rider.Kind == scene::WormholeRiderKind::Character)
				bodies.push_back(entity);
		});
		for (const ecs::Entity entity : bodies) {
			scene::WormholeRider stored = *store.Get<scene::WormholeRider>(entity);
			// A sealed cross-world handoff owns this state until it resolves.
			if (stored.Sealed) continue;
			const Pair *pair = FindPair(pairs, stored.MouthA, stored.MouthB);
			if (pair == nullptr || !FollowEdits(stored, *pair)) {
				Eject(store, entity, stored);
				continue;
			}
			wormhole::WormholeRider rider = LoadRider(stored);
			wormhole::RiderAxes axes = LoadAxes(stored);
			const MouthSide entry = SideFromIndex(stored.EntrySide);
			if (stored.Kind == scene::WormholeRiderKind::Character) {
				// Forward along the throat: the move input, read in the entry
				// chart the camera still uses, carried onto the surface. No input
				// stands still; reversed input turns round.
				// The authority steers by the intent and commits it, as
				// the character step does for a body it moves; a replica predicts
				// from the committed direction it was sent.
				ecs::Entity row = ecs::NULL_ENTITY;
				if (const scene::Humanoid *humanoid = HumanoidOf(store, entity, &row)) {
					core::Vector3 move = humanoid->MoveDirection;
					if (!store.AdoptOnly()) {
						move = humanoid->PlatformStand ? core::Vector3{} : scene::CommandOf(store, row).Move;
						store.GetMutableImmediate<scene::Humanoid>(row)->MoveDirection = move;
						humanoid = store.Get<scene::Humanoid>(row);
					}
					SteerCharacter(*pair, entry, move, humanoid->WalkSpeed, seconds, axes, rider);
				}
			}
			const wormhole::RiderStep step =
				AdvanceHeld(store, *pair, rider, axes, seconds, PlayerOfRider(store, entity));
			StoreRider(stored, rider, axes);
			UpdateAuthority(store, entity, stored, *pair);
			if (step.Lost) {
				Eject(store, entity, stored);
				continue;
			}
			if (step.Left && !Remote(*pair, step.LeftSide)) {
				ReleaseBody(store, entity, stored, *pair, step, axes);
				continue;
			}
			store.Set(entity, stored);
			if (const scene::Transform *placed = store.Get<scene::Transform>(entity)) {
				const CFrame frame(Projection(*pair, rider), placed->Frame.Rotation());
				store.Set(entity, scene::Transform{frame});
			}
		}

		// Owner-moved parts already travelling: their script's latest write.
		store.Each<const scene::WormholeTraveller>([&](ecs::Entity entity, const scene::WormholeTraveller &) {
			if (!store.Has<scene::Camera>(entity)) owned.push_back(entity);
		});
		for (const ecs::Entity entity : owned)
			(void)MoveTraveller(store, entity, pairs, scene::WormholeRiderKind::Kinematic, true);

		// Parts an owner moves are watched once they are near a mouth: from then
		// on each tick compares the owner's write with the last one, which
		// does not depend on when in the tick a script ran.
		if (pairs.empty()) {
			SyncRidings(store);
			return bodies.size() + owned.size();
		}
		// Which mouths a part may be near is asked of every part there is, so a sphere round
		// each mouth, a little too large, answers for nearly all of them.
		struct Near {
			const Pair *Of = nullptr;
			MouthSide Side = MouthSide::A;
			Vector3 Centre;
			double Reach = 0.0;
			float LooseSquared = 0.0f;
		};
		std::vector<Near> mouths;
		mouths.reserve(pairs.size() * 2);
		for (const Pair &pair : pairs) {
			const double reach = 2.0 * wormhole::LensBound(pair.Shape, pair.State.LensRadius);
			const auto loose = static_cast<float>(reach * 1.01 + 0.01);
			for (const MouthSide side : {MouthSide::A, MouthSide::B})
				mouths.push_back({&pair, side, FrameOf(pair, side).Position, reach, loose * loose});
		}
		std::vector<ecs::Entity> watch;
		auto unwatched = store.Query<const scene::Transform>()
							 .Without<
								 scene::Simulated,
								 scene::WormholeTraveller,
								 scene::Wormhole,
								 scene::WormholeFramePiece,
								 scene::Camera,
								 scene::CharacterLimb,
								 scene::WormholeRider>();
		unwatched.Each([&](ecs::Entity entity, const scene::Transform &placed) {
			for (const Near &mouth : mouths) {
				const Vector3 apart = placed.Frame.Position - mouth.Centre;
				if (!(apart.Dot(apart) <= mouth.LooseSquared)) continue;
				if (!(PointToChart(*mouth.Of, mouth.Side, placed.Frame.Position).Length() < mouth.Reach))
					continue;
				watch.push_back(entity);
				return;
			}
		});
		ENGINE_DELTA_ROWS("physics.wormholes.watch", unwatched.Count(), watch.size());
		for (const ecs::Entity entity : watch) {
			const CFrame frame = store.Get<scene::Transform>(entity)->Frame;
			store.Set(entity, scene::WormholeTraveller{frame, frame, CFrame{}, true});
		}

		// New captures: every simulated body's tick segment that entered a mouth.
		struct Candidate {
			ecs::Entity Entity;
			CFrame From;
			CFrame To;
		};
		std::vector<Candidate> moved;
		store
			.Query<const scene::Transform, const scene::PreviousTransform>()
			.With<scene::Motion, scene::Simulated>()
			.Without<
				scene::WormholeRider,
				scene::WormholeTraveller,
				scene::Wormhole,
				scene::WormholeFramePiece,
				scene::Camera,
				scene::CharacterLimb>()
			.Each([&](ecs::Entity entity,
					  const scene::Transform &now,
					  const scene::PreviousTransform &before) {
				// A body at rest can still be swept up by a moving mouth.
				if (!mouthsMoved && SameFrame(now.Frame, before.Frame)) return;
				moved.push_back({entity, before.Frame, now.Frame});
			});
		const PhysicsWorld *physics =
			HasPhysicsWorld(store) ? PhysicsWorldOfRoot(store, ecs::NULL_ENTITY) : nullptr;
		const std::span<const PathTurn> turns =
			physics != nullptr ? physics->PathTurns(store.Time().Tick) : std::span<const PathTurn>();
		size_t captured = 0;
		for (const Candidate &candidate : moved) {
			const ecs::Entity entity = candidate.Entity;
			if (store.Has<scene::WormholeRider>(entity) || store.Has<scene::WormholeTraveller>(entity) ||
				store.Has<scene::Wormhole>(entity) || store.Has<scene::WormholeFramePiece>(entity) ||
				store.Has<scene::Camera>(entity) || store.Has<scene::CharacterLimb>(entity))
				continue;
			// A seat or a ragdoll takes its character through with it.
			if (const auto *hold = store.Get<scene::CharacterHold>(entity);
				hold != nullptr && hold->Kind != scene::HoldKind::Platform)
				continue;
			const scene::Motion *motion = store.Get<scene::Motion>(entity);
			if (motion == nullptr || !store.Has<scene::Simulated>(entity)) continue;
			const PathEntry path = FirstEntryOf(
				pairs, turns, entity, candidate.From.Position, candidate.To.Position, motion->Linear, seconds
			);
			const Capture &capture = path.At;
			if (capture.Into == nullptr) continue;
			// Relative to the entry mouth, which may itself be moving.
			const MouthMotion &entry = capture.Into->Motion[IndexOf(capture.Side)];
			const Vector3 entryPoint = capture.At;
			const Vector3 relative =
				path.Linear - CarriedVelocity(entry, FrameOf(*capture.Into, capture.Side), entryPoint);
			const double speed = relative.Magnitude();
			const Vector3 heading = speed > 0.0 ? relative : path.Toward - candidate.From.Position;
			auto started = StartRider(capture, entryPoint, heading, speed);
			if (!started) continue;
			scene::WormholeRider stored;
			stored.MouthA = capture.Into->A;
			stored.MouthB = capture.Into->B;
			stored.Kind = HumanoidOf(store, entity) != nullptr ? scene::WormholeRiderKind::Character
															   : scene::WormholeRiderKind::Body;
			stored.EntrySide = IndexOf(capture.Side);
			stored.AuthoritySide = stored.EntrySide;
			stored.Entry = CFrame(entryPoint, candidate.To.Rotation());
			StoreShape(stored, *capture.Into);
			Park(store, entity, stored);
			// The angular velocity is kept in world terms relative to the entry
			// mouth's spin; the trip rotation maps it.
			stored.Angular = stored.Angular - entry.Angular;
			wormhole::WormholeRider rider = started->first;
			wormhole::RiderAxes axes = started->second;
			const wormhole::RiderStep step = AdvanceHeld(
				store,
				*capture.Into,
				rider,
				axes,
				seconds * (1.0 - capture.Fraction),
				PlayerOfRider(store, entity)
			);
			StoreRider(stored, rider, axes);
			UpdateAuthority(store, entity, stored, *capture.Into);
			++captured;
			if (step.Left && !Remote(*capture.Into, step.LeftSide)) {
				ReleaseBody(store, entity, stored, *capture.Into, step, axes);
				continue;
			}
			store.Set(entity, stored);
			store.Set(
				entity, scene::Transform{CFrame(Projection(*capture.Into, rider), candidate.To.Rotation())}
			);
		}
		SyncRidings(store);
		return bodies.size() + owned.size() + captured;
	}

	namespace {
		// Where above its root a followed subject's camera arm starts, in metres
		// before portal scale: the default `CameraController` script's focus.
		constexpr float CAMERA_HEAD_HEIGHT = 1.5f;

		float CameraHeadHeight(const ecs::Store &store, ecs::Entity subject) {
			const auto *went = store.Get<scene::PortalTransit>(subject);
			return CAMERA_HEAD_HEIGHT * (went != nullptr && went->Scale > 0.0f ? went->Scale : 1.0f);
		}
	}

	bool TraverseWormholeCameras(ecs::Store &store) {
		const auto *active = store.Resource<scene::ActiveCamera>();
		const ecs::Entity camera = active == nullptr ? ecs::NULL_ENTITY : active->Entity;
		const scene::Transform *placed = store.Alive(camera) ? store.Get<scene::Transform>(camera) : nullptr;
		if (placed == nullptr) {
			store.RemoveResource<scene::EyeWorld>();
			return false;
		}
		const std::vector<Pair> pairs = ResolvePairs(store);
		if (pairs.empty() && !store.Has<scene::WormholeRider>(camera)) {
			store.Remove<scene::WormholeTraveller>(camera);
			store.RemoveResource<scene::EyeWorld>();
			return false;
		}

		const auto *lens = store.Get<scene::Camera>(camera);
		const bool scripted = lens != nullptr && lens->Type == scene::CameraType::Scriptable;
		const ecs::Entity subject = scene::CameraSubjectRoot(store, camera);
		const scene::Transform *subjectPlaced = store.Get<scene::Transform>(subject);
		const bool following = !scripted && subjectPlaced != nullptr;
		if (!following)
			return MoveTraveller(store, camera, pairs, scene::WormholeRiderKind::Camera, scripted);

		// A following eye: the arm from the subject's head to the placed eye.
		// A subject riding a throat itself
		// marches from its own throat point. Stateless, so it cannot drift from
		// the body.
		// A subject drawn away from its row (a predicting client's own
		// character) is followed where it is drawn.
		// A pose this call wrote is not one to carry through again.
		const CFrame intended = scene::OwnerPoseOf(store, camera);
		CFrame followed = subjectPlaced->Frame;
		// A pose nobody placed anew is still the one placed for the body as it
		// stood then, however far the body has moved since.
		std::optional<CFrame> placedFor;
		if (const auto *last = store.Get<scene::WormholeTraveller>(camera);
			last != nullptr && last->Following && SameFrame(last->Intended, intended))
			placedFor = last->Chart;
		const auto carry = [&](const CFrame &written) {
			store.Set(camera, scene::Transform{written});
			store.Set(
				camera, scene::WormholeTraveller{written, intended, placedFor.value_or(followed), false, true}
			);
		};
		// Said again below when this frame's arm leaves through a stand-in.
		store.RemoveResource<scene::EyeWorld>();
		if (const auto *drawn = store.Resource<scene::RenderPose>();
			drawn != nullptr && drawn->Root == subject)
			followed = drawn->Frame;
		const Vector3 root = store.Has<scene::WormholeRider>(subject)
								 ? followed.Position
								 : followed.Position + followed.UpVector() * CameraHeadHeight(store, subject);
		const Vector3 arm = intended.Position - root;
		const double length = arm.Magnitude();
		std::optional<wormhole::WormholeRider> rider;
		wormhole::RiderAxes axes;
		const Pair *pair = nullptr;
		MouthSide entry = MouthSide::A;
		scene::WormholeRider stored;
		if (const auto *carrier = store.Get<scene::WormholeRider>(subject)) {
			pair = FindPair(pairs, carrier->MouthA, carrier->MouthB);
			if (pair != nullptr) {
				rider = LoadRider(*carrier);
				axes = LoadAxes(*carrier);
				entry = SideFromIndex(carrier->EntrySide);
				stored = *carrier;
				if (length > 0.0 &&
					!wormhole::SteerRider(
						pair->Shape, *rider, wormhole::AlongAxes(axes, VectorToChart(*pair, entry, arm))
					))
					rider.reset();
			}
		} else {
			const Capture capture = FirstCaptureOf(pairs, root, intended.Position);
			if (capture.Into != nullptr) {
				auto started =
					StartRider(capture, Along(root, intended.Position, capture.Fraction), arm, 1.0);
				if (started) {
					pair = capture.Into;
					entry = capture.Side;
					rider = started->first;
					axes = started->second;
					stored.MouthA = pair->A;
					stored.MouthB = pair->B;
					stored.EntrySide = IndexOf(entry);
					StoreShape(stored, *pair);
				}
				// Only the rest of the arm is inside.
				if (rider) rider->Speed = length * (1.0 - capture.Fraction);
			}
		}
		if (!rider || pair == nullptr) {
			store.Remove<scene::WormholeRider>(camera);
			store.Remove<scene::WormholeTraveller>(camera);
			store.Set(camera, scene::Transform{intended});
			return false;
		}
		if (store.Has<scene::WormholeRider>(subject)) rider->Speed = length;
		wormhole::RiderStep step;
		if (rider->Speed > 0.0)
			step = wormhole::AdvanceOrientedRider(
				pair->Shape, *rider, axes, 1.0, wormhole::RiderSettings(pair->Shape)
			);
		if (step.Left) {
			const glm::quat turn = TripRotation(*pair, entry, step.LeftSide, axes);
			const Vector3 position = PointFromChart(*pair, step.LeftSide, step.Position) +
									 VectorFromChart(*pair, step.LeftSide, step.Velocity).Unit() *
										 float(step.RemainingSeconds * rider->Speed);
			store.Remove<scene::WormholeRider>(camera);
			PlaceEye(store, *pair, step.LeftSide);
			carry(CFrame(position, glm::normalize(turn * intended.Rotation())));
			return false;
		}
		scene::WormholeRider eye;
		eye.MouthA = stored.MouthA;
		eye.MouthB = stored.MouthB;
		eye.EntrySide = stored.EntrySide;
		eye.Kind = scene::WormholeRiderKind::Camera;
		StoreShape(eye, *pair);
		StoreRider(eye, *rider, axes);
		store.Set(camera, eye);
		carry(CFrame(Projection(*pair, *rider), intended.Rotation()));
		return true;
	}

	namespace {
		// `TraceWormholeArm`, and the stand-in an arm leaves through, or
		// `NULL_ENTITY` when its far mouth is in this world.
		std::optional<WormholeArm>
		TraceArm(const ecs::Store &store, const Vector3 &from, const Vector3 &to, ecs::Entity &standIn) {
			standIn = ecs::NULL_ENTITY;
			const Vector3 arm = to - from;
			const double length = arm.Magnitude();
			if (!(length > 0.0)) return std::nullopt;
			const std::vector<Pair> pairs = ResolvePairs(store);
			if (pairs.empty()) return std::nullopt;
			const Capture capture = FirstCaptureOf(pairs, from, to);
			if (capture.Into == nullptr) return std::nullopt;

			WormholeArm traced;
			traced.EntryDistance = float(length * capture.Fraction);
			auto started = StartRider(capture, Along(from, to, capture.Fraction), arm, 1.0);
			if (!started) return traced;
			// The rest of the arm is marched for one second, as the camera is.
			wormhole::WormholeRider rider = started->first;
			wormhole::RiderAxes axes = started->second;
			rider.Speed = length * (1.0 - capture.Fraction);
			if (!(rider.Speed > 0.0)) return traced;
			const Pair &pair = *capture.Into;
			const wormhole::RiderStep step = wormhole::AdvanceOrientedRider(
				pair.Shape, rider, axes, 1.0, wormhole::RiderSettings(pair.Shape)
			);
			if (!step.Left) return traced;
			// A stand-in's chart is the far mouth's, so its exit is a point in
			// the far world as much as in this one.
			traced.Exits = true;
			traced.ExitPosition = PointFromChart(pair, step.LeftSide, step.Position);
			traced.ExitDirection = VectorFromChart(pair, step.LeftSide, step.Velocity).Unit();
			traced.ExitLength = float(step.RemainingSeconds * rider.Speed);
			if (Remote(pair, step.LeftSide)) {
				traced.ExitWorld = pair.State.RemoteWorld;
				standIn = step.LeftSide == MouthSide::A ? pair.A : pair.B;
			}
			return traced;
		}

		// Whether the default camera looks through a far-world collider: the
		// tag its `CameraController` ignores in its own world.
		bool FarCastAccepts(const ecs::Store &store, ecs::Entity collider) {
			return !scene::HasTag(store, collider, core::Name("IgnorePoppercam"));
		}
	}

	std::optional<WormholeArm>
	TraceWormholeArm(const ecs::Store &store, const Vector3 &from, const Vector3 &to) {
		ecs::Entity standIn;
		return TraceArm(store, from, to, standIn);
	}

	std::optional<WormholeArm> AskWormholeArm(ecs::Store &store, const Vector3 &from, const Vector3 &to) {
		ecs::Entity standIn;
		std::optional<WormholeArm> traced = TraceArm(store, from, to, standIn);
		if (!traced || standIn == ecs::NULL_ENTITY) return traced;
		if (!store.HasResource<scene::WormholeFarCasts>()) store.SetResource(scene::WormholeFarCasts{});
		scene::WormholeFarCasts &casts = *store.ResourceMutable<scene::WormholeFarCasts>();

		scene::WormholeFarCast asked;
		asked.StandIn = standIn;
		asked.World = traced->ExitWorld;
		asked.Origin = traced->ExitPosition;
		asked.Direction = traced->ExitDirection;
		asked.Length = traced->ExitLength;
		uint32_t slot = 0;
		while (slot < casts.AskedCount && casts.Asked[slot].StandIn != standIn)
			++slot;
		if (slot < casts.Asked.size()) {
			casts.Asked[slot] = asked;
			casts.AskedCount = std::max(casts.AskedCount, slot + 1);
		}

		for (uint32_t index = 0; index < casts.AnsweredCount; ++index) {
			const scene::WormholeFarCast &answer = casts.Answered[index];
			if (answer.StandIn != standIn || answer.World != asked.World || !answer.Hit) continue;
			// Last frame's surface, met by this frame's piece: along the piece
			// to its plane, or straight along it when the piece runs parallel.
			const Vector3 toHit = answer.HitPosition - asked.Origin;
			const float facing = asked.Direction.Dot(answer.HitNormal);
			const float distance =
				facing < -1e-4f ? toHit.Dot(answer.HitNormal) / facing : toHit.Dot(asked.Direction);
			if (distance <= asked.Length) traced->FarDistance = std::max(distance, 0.0f);
			break;
		}
		return traced;
	}

	size_t
	ServeWormholeFarCasts(ecs::Store &store, const std::function<bool(scene::WormholeFarCast &cast)> &cast) {
		scene::WormholeFarCasts *casts = store.HasResource<scene::WormholeFarCasts>()
											 ? store.ResourceMutable<scene::WormholeFarCasts>()
											 : nullptr;
		if (casts == nullptr) return 0;
		uint32_t answered = 0;
		for (uint32_t index = 0; index < casts->AskedCount; ++index) {
			scene::WormholeFarCast piece = casts->Asked[index];
			piece.Hit = false;
			if (cast(piece)) casts->Answered[answered++] = piece;
		}
		casts->AnsweredCount = answered;
		casts->AskedCount = 0;
		return answered;
	}

	void RaycastWormholeFarCast(const ecs::Store &far, scene::WormholeFarCast &cast) {
		cast.Hit = false;
		if (!(cast.Length > 0.0f) || !(cast.Direction.Magnitude() > 0.0f)) return;
		PhysicsQueryParams filter;
		filter.Triggers = QueryTriggers::Exclude;
		filter.Accept = FarCastAccepts;
		const auto hit = Raycast(far, core::Ray{cast.Origin, cast.Direction.Unit()}, cast.Length, filter);
		if (!hit) return;
		cast.Hit = true;
		cast.HitPosition = hit->Position;
		cast.HitNormal = hit->Normal;
	}

	core::CFrame RideFreeEye(const ecs::Store &store, scene::FreeEyeRide &ride, const core::CFrame &wanted) {
		if (!ride.Known) {
			ride = scene::FreeEyeRide{wanted, std::nullopt, true};
			return wanted;
		}
		const Vector3 move = wanted.Position - ride.Written.Position;
		const glm::quat turn = wanted.Rotation() * glm::conjugate(ride.Written.Rotation());
		if (move.Magnitude() > CUT_DISTANCE) {
			ride = scene::FreeEyeRide{wanted, std::nullopt, true};
			return wanted;
		}
		const std::vector<Pair> pairs = ResolvePairs(store);
		// Outside every throat and entering none, the owner's pose is handed
		// back exactly, so an eye that only moves in flat space never drifts by
		// rounding and never looks moved when it is not.
		if (!ride.Rider && OwnerEntryOf(pairs, ride.Written.Position, wanted.Position).Into == nullptr) {
			ride.Written = wanted;
			return wanted;
		}
		glm::quat rotation = glm::normalize(turn * ride.Written.Rotation());
		Vector3 position = ride.Written.Position;
		double distance = move.Magnitude();

		const Pair *pair = nullptr;
		wormhole::WormholeRider rider;
		wormhole::RiderAxes axes;
		if (ride.Rider) {
			pair = FindPair(pairs, ride.Rider->MouthA, ride.Rider->MouthB);
			if (pair == nullptr || !FollowEdits(*ride.Rider, *pair)) {
				// The pair went away under it: stay where it was drawn.
				ride.Rider.reset();
				distance = 0.0;
			} else {
				rider = LoadRider(*ride.Rider);
				axes = LoadAxes(*ride.Rider);
				const MouthSide entry = SideFromIndex(ride.Rider->EntrySide);
				if (!wormhole::SteerRider(
						pair->Shape, rider, wormhole::AlongAxes(axes, VectorToChart(*pair, entry, move))
					))
					distance = 0.0;
			}
		} else if (distance > 0.0) {
			const Vector3 to = position + move;
			const Capture capture = OwnerEntryOf(pairs, position, to);
			position = capture.Into == nullptr ? to : Along(position, to, capture.Fraction);
			if (capture.Into != nullptr) {
				if (auto started = StartRider(capture, position, move, 1.0)) {
					pair = capture.Into;
					scene::WormholeRider stored;
					stored.MouthA = pair->A;
					stored.MouthB = pair->B;
					stored.Kind = scene::WormholeRiderKind::Camera;
					stored.EntrySide = IndexOf(capture.Side);
					stored.AuthoritySide = stored.EntrySide;
					stored.Entry = CFrame(position, rotation);
					StoreShape(stored, *pair);
					ride.Rider = stored;
					rider = started->first;
					axes = started->second;
					distance *= 1.0 - capture.Fraction;
				}
			}
			if (!ride.Rider) distance = 0.0;
		}

		if (ride.Rider) {
			const MouthSide entry = SideFromIndex(ride.Rider->EntrySide);
			wormhole::RiderStep advanced;
			if (distance > 0.0) {
				rider.Speed = distance;
				advanced = wormhole::AdvanceOrientedRider(
					pair->Shape, rider, axes, 1.0, wormhole::RiderSettings(pair->Shape)
				);
			}
			StoreRider(*ride.Rider, rider, axes);
			if (advanced.Lost) {
				position = Projection(*pair, rider);
				ride.Rider.reset();
			} else if (advanced.Left) {
				const glm::quat trip = TripRotation(*pair, entry, advanced.LeftSide, axes);
				position = PointFromChart(*pair, advanced.LeftSide, advanced.Position) +
						   VectorFromChart(*pair, advanced.LeftSide, advanced.Velocity) *
							   float(advanced.RemainingSeconds);
				rotation = glm::normalize(trip * rotation);
				ride.Rider.reset();
			} else {
				position = Projection(*pair, rider);
			}
		}
		ride.Written = CFrame(position, rotation);
		return ride.Written;
	}

	namespace {
		// How fast a rider's throat projection moves in world: its surface
		// velocity's XYZ in the chart of the side it is on.
		Vector3 ProjectionVelocity(const Pair &pair, const wormhole::WormholeRider &rider) {
			const Double3 spatial = rider.State.Direction.Spatial();
			return VectorFromChart(
				pair,
				wormhole::SideOf(rider.State.Position),
				{spatial.X * rider.Speed, spatial.Y * rider.Speed, spatial.Z * rider.Speed}
			);
		}

		// Ends a predicted throat step: out of the far mouth, lost, or still inside.
		std::optional<CFrame> SettlePredicted(
			scene::PredictedThroat &throat,
			scene::WormholeRider &stored,
			const Pair &pair,
			const wormhole::WormholeRider &rider,
			const wormhole::RiderAxes &axes,
			const wormhole::RiderStep &step,
			CFrame &frame,
			Vector3 &linear
		) {
			StoreRider(stored, rider, axes);
			StepAuthority(stored, pair, [](scene::WormholeCrossingKind, uint8_t) {});
			if (step.Lost) {
				// As the authority ejects it: left where it is drawn, at rest.
				throat.Riding = false;
				frame = CFrame(Projection(pair, rider), frame.Rotation());
				linear = Vector3::Zero;
				return std::nullopt;
			}
			if (step.Left && !Remote(pair, step.LeftSide)) {
				const Release out = ReleaseOf(stored, pair, step, axes, frame.Rotation());
				throat.Riding = false;
				frame = out.Placed;
				linear = out.Linear;
				return TransitMap(out.Turn, stored.Entry.Position, out.Placed.Position);
			}
			throat.Rider = stored;
			throat.Riding = true;
			frame = CFrame(Projection(pair, rider), frame.Rotation());
			linear = ProjectionVelocity(pair, rider);
			return std::nullopt;
		}
	}

	std::optional<CFrame> StepPredictedThroat(
		const ecs::Store &store,
		scene::PredictedThroat &throat,
		CFrame &frame,
		Vector3 &linear,
		const Vector3 &move,
		float walkSpeed,
		double seconds
	) {
		if (!throat.Riding) return std::nullopt;
		const std::vector<Pair> pairs = ResolvePairs(store);
		scene::WormholeRider stored = throat.Rider;
		const Pair *pair = FindPair(pairs, stored.MouthA, stored.MouthB);
		if (pair == nullptr || !FollowEdits(stored, *pair)) {
			throat.Riding = false;
			linear = Vector3::Zero;
			return std::nullopt;
		}
		wormhole::WormholeRider rider = LoadRider(stored);
		wormhole::RiderAxes axes = LoadAxes(stored);
		// Steered as `StepWormholeRiders` steers a character rider.
		SteerCharacter(*pair, SideFromIndex(stored.EntrySide), move, walkSpeed, seconds, axes, rider);
		const wormhole::RiderStep step =
			AdvanceHeld(store, *pair, rider, axes, seconds, PredictedPlayer(store));
		return SettlePredicted(throat, stored, *pair, rider, axes, step, frame, linear);
	}

	std::optional<CFrame> CapturePredictedThroat(
		const ecs::Store &store,
		scene::PredictedThroat &throat,
		const CFrame &before,
		CFrame &frame,
		Vector3 &linear,
		double seconds
	) {
		if (throat.Riding) return std::nullopt;
		const std::vector<Pair> pairs = ResolvePairs(store);
		if (pairs.empty()) return std::nullopt;
		const Capture capture = FirstCaptureOf(pairs, before.Position, frame.Position);
		if (capture.Into == nullptr) return std::nullopt;
		// The authority's capture of a character: heading and speed from its
		// velocity, or its segment when it has none.
		const double speed = linear.Magnitude();
		const Vector3 heading = speed > 0.0 ? linear : frame.Position - before.Position;
		auto started = StartRider(capture, capture.At, heading, speed);
		if (!started) return std::nullopt;
		scene::WormholeRider stored;
		stored.MouthA = capture.Into->A;
		stored.MouthB = capture.Into->B;
		stored.Kind = scene::WormholeRiderKind::Character;
		stored.EntrySide = IndexOf(capture.Side);
		stored.AuthoritySide = stored.EntrySide;
		stored.Entry = CFrame(capture.At, frame.Rotation());
		StoreShape(stored, *capture.Into);
		wormhole::WormholeRider rider = started->first;
		wormhole::RiderAxes axes = started->second;
		const wormhole::RiderStep step = AdvanceHeld(
			store, *capture.Into, rider, axes, seconds * (1.0 - capture.Fraction), PredictedPlayer(store)
		);
		// A capture whose first step is lost stays a rider, as on the authority,
		// and the next step decides.
		wormhole::RiderStep settled = step;
		settled.Lost = false;
		return SettlePredicted(throat, stored, *capture.Into, rider, axes, settled, frame, linear);
	}

	bool AdoptPredictedThroat(
		const ecs::Store &store,
		scene::PredictedThroat &throat,
		const scene::WormholeRiding &riding,
		const CFrame &placed
	) {
		throat.Riding = false;
		const std::vector<Pair> pairs = ResolvePairs(store);
		const Pair *pair = FindPair(pairs, riding.MouthA, riding.MouthB);
		if (pair == nullptr) return false;
		throat.Rider = RiderOf(riding, *pair, placed);
		throat.Riding = true;
		return true;
	}

	Vector3 PredictedThroatDifference(
		const ecs::Store &store,
		const scene::PredictedThroat &from,
		const Vector3 &fromPosition,
		const scene::PredictedThroat &to,
		const Vector3 &toPosition
	) {
		const Vector3 plain = fromPosition - toPosition;
		if (!from.Riding || !to.Riding || from.Rider.MouthA != to.Rider.MouthA ||
			from.Rider.MouthB != to.Rider.MouthB)
			return plain;
		const Double4 a = LoadRider(from.Rider).State.Position;
		const Double4 b = LoadRider(to.Rider).State.Position;
		const MouthSide fromSide = wormhole::SideOf(a);
		const MouthSide toSide = wormhole::SideOf(b);
		if (fromSide == toSide) return plain;
		const std::vector<Pair> pairs = ResolvePairs(store);
		const Pair *pair = FindPair(pairs, from.Rider.MouthA, from.Rider.MouthB);
		if (pair == nullptr) return plain;
		const Vector3 across =
			PointFromChart(*pair, fromSide, a.Spatial()) - PointFromChart(*pair, fromSide, b.Spatial());
		return VectorFromChart(*pair, toSide, VectorToChart(*pair, fromSide, across));
	}

	void RegisterWormholeSystems(ecs::Scheduler &scheduler) {
		scheduler.Add("wormhole.frames", ecs::Phase::PreSimulation, [](ecs::Store &store) {
			(void)PlaceWormholeFrames(store);
		});
		scheduler.SetCategory("wormhole.frames", core::ProfileCategory::Portals);
		// After the solver, so the tick segment is final.
		scheduler.Add(
			"wormhole.ride",
			ecs::Phase::PostSimulation,
			[](ecs::Store &store) {
				if (IsPhysicsPaused(store)) return;
				(void)StepWormholeRiders(store);
			},
			ecs::SystemOrder{}
		);
		scheduler.SetCategory("wormhole.ride", core::ProfileCategory::Portals);
		RegisterWormholeCameraSystem(scheduler);
	}

	void RegisterWormholeCameraSystem(ecs::Scheduler &scheduler) {
		if (scheduler.HasSystem("wormhole.camera", ecs::Phase::PreRender)) return;
		// A following camera's script reads the pose it wrote, not where the last
		// frame folded it to, before it writes the next. On a client the drawn body
		// is known first (`replica-camera`), since a carried camera hangs from it.
		scheduler.Add(
			"wormhole.camera.owner",
			ecs::Phase::PreRender,
			[](ecs::Store &store) {
				const auto *active = store.Resource<scene::ActiveCamera>();
				if (active == nullptr) return;
				const ecs::Entity camera = active->Entity;
				const auto *arm = store.Get<scene::WormholeTraveller>(camera);
				if (arm != nullptr && arm->Following)
					store.Set(camera, scene::Transform{scene::OwnerPoseOf(store, camera)});
				scene::FollowCarriedCamera(store);
			},
			ecs::SystemOrder{{}, {}, {"script-render-stepped", "wormhole.camera"}, {"replica-camera"}}
		);
		scheduler.SetCategory("wormhole.camera.owner", core::ProfileCategory::Portals);
		// After the camera scripts and the character pose (a replica's is
		// `pose-characters`), before the frame's draw rows are collected.
		scheduler.Add(
			"wormhole.camera",
			ecs::Phase::PreRender,
			[](ecs::Store &store) { (void)TraverseWormholeCameras(store); },
			ecs::SystemOrder{
				{},
				{},
				{"collect-instances", "collect-replicated"},
				{"script-render-stepped", "character.pose", "pose-characters"}
			}
		);
		scheduler.SetCategory("wormhole.camera", core::ProfileCategory::Portals);
	}
}
