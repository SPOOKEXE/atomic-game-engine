// See `engine/deform/ParticleSystem.hpp`.

#include "Descent.hpp"
#include "LinkBatches.hpp"
#include "LinkSearch.hpp"
#include "NearLists.hpp"
#include "ParticleGeometry.hpp"
#include "SelfGrid.hpp"
#include "ShapeCodes.hpp"
#include "StepEnergy.hpp"
#include "StepProfile.hpp"
#include "UnionFind.hpp"

#include <engine/core/Assert.hpp>
#include <engine/core/math/Segments.hpp>
#include <engine/deform/ParticleSystem.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <numeric>
#include <optional>
#include <queue>
#include <utility>

namespace engine::deform {

	namespace {
		namespace segments = core::math::segments;
		using detail::BoxDistance;
		using detail::BoxDistanceFloor;
		using detail::ClosestLocal;
		using detail::ContactShares;
		using detail::Enter;
		using detail::FaceCrossing;
		using detail::FacePoints;
		using detail::FrameMath;
		using detail::HalfBox;
		using detail::LevelBeyond;
		using detail::LinkSearch;
		using detail::NearestAlong;
		using detail::ParticleLength;
		using detail::ParticleLerp;
		using detail::PhaseTimer;
		using detail::PrismTest;
		using detail::ShapeCodes;
		using detail::ShapeWeightAt;
		using detail::ShareContact;
		using detail::SixVolume;
		using detail::StepPhase;
		using detail::TurnBetween;

		// Where in the ascending `list` the first entry past `index` is.
		size_t After(const std::vector<uint32_t> &list, uint32_t index) {
			return size_t(std::upper_bound(list.begin(), list.end(), index) - list.begin());
		}

		// The point of a box or sphere nearest `point`, in its frame.
		Vector3 NearestOn(const Collider &collider, const Vector3 &point) {
			const Vector3 &h = collider.Size;
			if (collider.Shape == ColliderShape::Sphere)
				return point * (h.X / std::max(ParticleLength(point), 1e-9f));
			return Vector3(
				std::clamp(point.X, -h.X, h.X), std::clamp(point.Y, -h.Y, h.Y), std::clamp(point.Z, -h.Z, h.Z)
			);
		}

		// Moves `position` back by its slide `s` under Coulomb friction: all
		// of it while the slide is under `mu` times the push `d` (static), the
		// share `mu d / |s|` otherwise (kinetic).
		Vector3 Rub(const Vector3 &position, const Vector3 &s, float push, float mu) {
			const float slide = ParticleLength(s);
			if (slide < 1e-12f || mu <= 0.0f || push <= 0.0f) return position;
			return position - s * std::min(mu * push / slide, 1.0f);
		}

		// The share of a shape's slide each particle of cloth held at its
		// stretch limit takes out. Each rubs the whole shape, moving and turning
		// it; all of it at every one has them fight, and a brick at rest on them
		// jitters and creeps. At 0.3 a lone brick rocks for longer in the
		// sheet's sag, and from 0.6 one slips off a sheet drawn sideways.
		constexpr float HELD_GRIP = 0.45f;

		bool Holds(const Link &link) {
			return !link.Torn && (link.Kind == LinkKind::Stretch || link.Kind == LinkKind::Shear ||
								  link.Kind == LinkKind::Seam);
		}

		// Tears each Shear and Bend link that every way round it between its
		// ends, over cell sides (Stretch links), crosses a torn side: it would
		// tie together cloth its sides have cut apart, and hold a scrap on
		// whatever carries it. A Shear link goes two ways, by its cell's other
		// corners, and a Bend link one, over the particle in its middle.
		// With `only` set, only the links it marks may tear. Returns how many
		// tore.
		size_t
		TearAcrossCuts(std::vector<Link> &links, size_t particles, std::span<const uint8_t> only = {}) {
			// Each particle's sides, by the particle at their other end.
			std::vector<uint32_t> start(particles + 1, 0);
			for (const Link &link : links)
				if (link.Kind == LinkKind::Stretch) ++start[link.A + 1], ++start[link.B + 1];
			std::partial_sum(start.begin(), start.end(), start.begin());
			std::vector<std::pair<uint32_t, uint32_t>> ends(start.back());
			std::vector<uint32_t> filled(start.begin(), start.end() - 1);
			for (uint32_t l = 0; l < uint32_t(links.size()); ++l) {
				const Link &link = links[l];
				if (link.Kind != LinkKind::Stretch) continue;
				ends[filled[link.A]++] = {link.B, l};
				ends[filled[link.B]++] = {link.A, l};
			}
			auto side = [&](uint32_t a, uint32_t b) -> const Link * {
				for (uint32_t k = start[a]; k < start[a + 1]; ++k)
					if (ends[k].first == b) return &links[ends[k].second];
				return nullptr;
			};
			size_t torn = 0;
			for (uint32_t l = 0; l < uint32_t(links.size()); ++l) {
				Link &link = links[l];
				if (link.Torn || (link.Kind != LinkKind::Shear && link.Kind != LinkKind::Bend)) continue;
				if (!only.empty() && !only[l]) continue;
				bool around = false, whole = false;
				for (uint32_t k = start[link.A]; k < start[link.A + 1]; ++k) {
					const Link *on = side(ends[k].first, link.B);
					if (on == nullptr) continue;
					around = true;
					whole = whole || (!links[ends[k].second].Torn && !on->Torn);
				}
				if (!around || whole) continue;
				link.Torn = true;
				++torn;
			}
			return torn;
		}

		// A lattice's tear, as its step ends: a link of any kind past `stretch`
		// times its rest, then the links across the cuts. Once a step: after
		// every substep it cost 12 times as much and freed ClothBench's net no
		// better.
		size_t TearLattice(std::vector<Link> &links, std::span<const Vector3> positions, float stretch) {
			size_t torn = 0;
			bool sides = false;
			for (Link &link : links) {
				if (link.Torn || link.Kind == LinkKind::Tether) continue;
				const float most = link.Rest * stretch;
				if (!((positions[link.B] - positions[link.A]).MagnitudeSquared() > most * most)) continue;
				link.Torn = true;
				sides = sides || link.Kind == LinkKind::Stretch;
				++torn;
			}
			return sides ? torn + TearAcrossCuts(links, positions.size()) : torn;
		}

		// How far round a sleeping piece, in thicknesses, a shape or another
		// piece's particles wake it: XPBD meets at one thickness and two
		// between particles, VBD looks twice its contact radius ahead.
		constexpr float SLEEP_REACH = 4.0f;

		// Folds `value` into `key` (splitmix64's finaliser on the sum).
		uint64_t Fold(uint64_t key, uint64_t value) {
			uint64_t z = key + value + 0x9e3779b97f4a7c15ull;
			z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
			z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
			return z ^ (z >> 31);
		}
		uint64_t Fold(uint64_t key, float value) {
			return Fold(key, uint64_t(std::bit_cast<uint32_t>(value)));
		}
		uint64_t Fold(uint64_t key, const Vector3 &v) {
			return Fold(Fold(Fold(key, v.X), v.Y), v.Z);
		}

		// What a step's sleepers depend on: its settings and length. One
		// under any other wakes them.
		uint64_t SleepKey(const Settings &settings, float dt) {
			uint64_t key = Fold(Fold(Fold(0, dt), settings.Gravity), settings.Wind);
			for (const float value :
				 {settings.WindDrag,
				  settings.Damping,
				  settings.Thickness,
				  settings.Friction,
				  settings.TearStretch,
				  settings.SweepLimit,
				  settings.StretchLimit,
				  settings.StretchRoom,
				  settings.MaxSpeed})
				key = Fold(key, value);
			for (const int value : {settings.Substeps, settings.Iterations})
				key = Fold(key, uint64_t(uint32_t(value)));
			const uint64_t flags = uint64_t(settings.TearLattice) | uint64_t(settings.SelfCollision) << 1 |
								   uint64_t(settings.EdgeCollision) << 2 | uint64_t(settings.PullFirst) << 3 |
								   uint64_t(settings.Solver) << 4;
			return Fold(key, flags);
		}

		// A still shape as a sleeping piece remembers it: one that comes,
		// goes or changes changes the sum of these round the piece.
		uint64_t ShapeKey(const Collider &collider) {
			const CFrame &frame = collider.Frame;
			uint64_t key = Fold(Fold(Fold(0, uint64_t(collider.Shape)), collider.Size), frame.Position);
			for (const float value :
				 {frame.QuaternionX,
				  frame.QuaternionY,
				  frame.QuaternionZ,
				  frame.QuaternionW,
				  collider.Friction})
				key = Fold(key, value);
			return key;
		}

		bool SameFrame(const CFrame &a, const CFrame &b) {
			return a.Position == b.Position && a.QuaternionX == b.QuaternionX &&
				   a.QuaternionY == b.QuaternionY && a.QuaternionZ == b.QuaternionZ &&
				   a.QuaternionW == b.QuaternionW;
		}

		// A box round some particles.
		struct SleepBox {
			Vector3 Low{INFINITY, INFINITY, INFINITY};
			Vector3 High{-INFINITY, -INFINITY, -INFINITY};
			// For a piece that moves, the square of its fastest particle's
			// last substep.
			float Moved = 0.0f;

			void Grow(const Vector3 &p) {
				Low = Vector3(std::min(Low.X, p.X), std::min(Low.Y, p.Y), std::min(Low.Z, p.Z));
				High = Vector3(std::max(High.X, p.X), std::max(High.Y, p.Y), std::max(High.Z, p.Z));
			}
			// Whether the box from `low` to `high` comes within `reach` of it.
			bool Meets(const Vector3 &low, const Vector3 &high, float reach) const {
				return !(
					high.X + reach < Low.X || low.X - reach > High.X || high.Y + reach < Low.Y ||
					low.Y - reach > High.Y || high.Z + reach < Low.Z || low.Z - reach > High.Z
				);
			}
		};
	}

	void ExtractRotation(const glm::mat3 &fit, glm::quat &rotation, int iterations) {
		for (int i = 0; i < iterations; ++i) {
			const glm::mat3 r = glm::mat3_cast(rotation);
			const glm::vec3 turn =
				glm::cross(r[0], fit[0]) + glm::cross(r[1], fit[1]) + glm::cross(r[2], fit[2]);
			const float scale =
				std::abs(glm::dot(r[0], fit[0]) + glm::dot(r[1], fit[1]) + glm::dot(r[2], fit[2])) + 1e-9f;
			const glm::vec3 omega = turn / scale;
			const float angle = glm::length(omega);
			if (angle < 1e-9f) break;
			rotation = glm::normalize(glm::angleAxis(angle, omega / angle) * rotation);
		}
	}

	CFrame Between(const CFrame &a, const CFrame &b, float t) {
		if (t <= 0.0f) return a;
		if (t >= 1.0f) return b;
		glm::quat qa = a.Rotation(), qb = b.Rotation();
		if (glm::dot(qa, qb) < 0.0f) qb = -qb;
		return CFrame(ParticleLerp(a.Position, b.Position, t), glm::normalize(glm::slerp(qa, qb, t)));
	}

	ParticleSystem::ParticleSystem() = default;
	ParticleSystem::~ParticleSystem() = default;
	ParticleSystem::ParticleSystem(ParticleSystem &&) noexcept = default;
	ParticleSystem &ParticleSystem::operator=(ParticleSystem &&) noexcept = default;

	uint32_t ParticleSystem::AddParticle(const Vector3 &position, float inverseMass) {
		Positions.push_back(position);
		Previous.push_back(position);
		RestPositions.push_back(position);
		InverseMasses.push_back(std::max(0.0f, inverseMass));
		return uint32_t(Positions.size() - 1);
	}

	void ParticleSystem::Connect(uint32_t a, uint32_t b, float compliance, LinkKind kind) {
		Links.push_back({a, b, ParticleLength(Positions[b] - Positions[a]), compliance, kind});
	}

	void ParticleSystem::Translate(const Vector3 &offset) {
		for (size_t i = 0; i < Positions.size(); ++i) {
			Positions[i] = Positions[i] + offset;
			Previous[i] = Previous[i] + offset;
		}
		for (Anchor &anchor : Anchors) {
			anchor.Target = anchor.Target + offset;
			if (anchor.From) *anchor.From = *anchor.From + offset;
		}
	}

	void ParticleSystem::Tether(std::span<const uint32_t> held, float slack, bool alongLinks) {
		TetherHeld.assign(held.begin(), held.end());
		TetherSlack = std::max(0.0f, slack);
		TetherAlongLinks = alongLinks;
		Retether();
	}

	void ParticleSystem::Retether() {
		Tethers.clear();
		TetherLambdas.clear();
		const size_t n = Positions.size();
		if (TetherHeld.empty() || n == 0) return;

		// Whole links as an adjacency list, in link order so ties resolve the
		// same way every build.
		std::vector<uint32_t> start(n + 1, 0);
		for (const Link &link : Links)
			if (Holds(link)) {
				++start[link.A + 1];
				++start[link.B + 1];
			}
		for (size_t i = 0; i < n; ++i)
			start[i + 1] += start[i];
		std::vector<std::pair<uint32_t, float>> edges(start[n]);
		std::vector<uint32_t> fill(start.begin(), start.end() - 1);
		for (const Link &link : Links)
			if (Holds(link)) {
				edges[fill[link.A]++] = {link.B, link.Rest};
				edges[fill[link.B]++] = {link.A, link.Rest};
			}

		// Multi-source Dijkstra from every held particle over rest lengths.
		std::vector<float> distance(n, INFINITY);
		std::vector<uint32_t> source(n, UINT32_MAX);
		using Entry = std::pair<float, uint32_t>;
		std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
		for (const uint32_t h : TetherHeld) {
			if (h >= n) continue;
			distance[h] = 0.0f;
			source[h] = h;
			open.push({0.0f, h});
		}
		while (!open.empty()) {
			const auto [d, i] = open.top();
			open.pop();
			if (d > distance[i]) continue;
			for (uint32_t e = start[i]; e < start[i + 1]; ++e) {
				const auto [j, rest] = edges[e];
				const float next = d + rest;
				if (next < distance[j] || (next == distance[j] && source[i] < source[j])) {
					distance[j] = next;
					source[j] = source[i];
					open.push({next, j});
				}
			}
		}

		std::vector<uint8_t> isHeld(n, 0);
		for (const uint32_t h : TetherHeld)
			if (h < n) isHeld[h] = 1;
		for (uint32_t i = 0; i < n; ++i) {
			if (isHeld[i] || source[i] == UINT32_MAX || InverseMasses[i] == 0.0f) continue;
			const float rest =
				TetherAlongLinks ? distance[i] : ParticleLength(RestPositions[i] - RestPositions[source[i]]);
			if (!(rest > 1e-6f)) continue;
			Tethers.push_back({source[i], i, rest * (1.0f + TetherSlack), 0.0f, LinkKind::Tether});
		}
	}

	void ClosestOnCollider(
		const Collider &collider, const Vector3 &point, Vector3 &surface, Vector3 &normal, float &depth
	) {
		const CFrame &frame = collider.Frame;
		ClosestLocal(collider.Shape, collider.Size, frame.PointToObjectSpace(point), surface, normal, depth);
		surface = frame.PointToWorldSpace(surface);
		normal = frame.VectorToWorldSpace(normal);
	}

	int SubstepsForStep(int perSixtieth, float dt) {
		const int each = std::clamp(perSixtieth, 1, MAX_SUBSTEPS_PER_SIXTIETH);
		if (!(dt > 0.0f) || !std::isfinite(dt)) return each;
		const float sixtieths = std::min(dt * 60.0f, float(MAX_SIXTIETHS_PER_STEP));
		// Less a hundredth of a substep, so a tick of 1/60 s rounded to a float
		// (1.0000001 sixtieths) is not given one more.
		return std::max(each, int(std::ceil(float(each) * sixtieths - 0.01f)));
	}

	size_t ParticleSystem::Step(
		float dt,
		const Settings &settings,
		std::span<const Collider> colliders,
		const SubstepHook &after,
		const PlaneSource &planes
	) {
		if (!(dt > 0.0f) || Positions.empty()) return 0;
		ENGINE_ASSERT(LinkDampings.empty() || LinkDampings.size() == Links.size());
		// Sleepers a shape or a piece may meet wake first, so the meter
		// reads them awake and the masks below leave them in.
		{
			const PhaseTimer timer(Profile, StepPhase::Sleep);
			WakeTouched(dt, settings, colliders);
		}
		// The rest the step leaves where they are: out of the colliders'
		// mask for the substeps, and of the weights each substep sets.
		Sleeping = !Asleep.empty();
		if (Sleeping) {
			CollidesKept = Collides;
			if (Collides.empty()) Collides.assign(Positions.size(), 1);
			for (size_t i = 0; i < Positions.size(); ++i)
				if (Asleep[i]) Collides[i] = 0;
		}
		const int substeps =
			std::clamp(settings.Substeps, 1, MAX_SUBSTEPS_PER_SIXTIETH * MAX_SIXTIETHS_PER_STEP);
		const float h = dt / float(substeps);
		std::optional<PhaseTimer> readying(std::in_place, Profile, StepPhase::Predict);

		Touching.assign(Positions.size(), 0);
		ColliderImpulses.assign(colliders.size(), Vector3());
		ColliderShoves.assign(colliders.size(), Vector3());
		ColliderTurns.assign(colliders.size(), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
		ColliderSpins.assign(colliders.size(), Vector3());
		Grounds.assign(Positions.size(), Vector3());
		GridFollows = false;
		MarkWholeFaces();
		if (!Codes) Codes = std::make_unique<detail::ShapeCodes>();
		if (!Near) Near = std::make_unique<detail::NearLists>();
		const uint64_t listsBefore = Near->Builds;
		Near->Reset(*this, colliders.size(), settings.EdgeCollision, settings.Solver == SolverKind::VBD);

		if (!Order) Order = std::make_unique<detail::LinkOrder>();
		if (settings.Solver != SolverKind::VBD) {
			Order->Links.Follow(Links, false, LinkDampings);
			Order->Tethers.Follow(Tethers, false);
			if (!LinkCaps.empty()) [[unlikely]] {
				// Each cap as a tether with its knee for rest.
				ENGINE_ASSERT(LinkCaps.size() == Links.size());
				CapLinks.resize(Links.size());
				for (size_t l = 0; l < Links.size(); ++l) {
					Link &cap = CapLinks[l] = Links[l];
					cap.Rest = LinkCaps[l].Knee;
					cap.Compliance = LinkCaps[l].Compliance;
					cap.Kind = LinkKind::Tether;
					cap.Torn = cap.Torn || !(LinkCaps[l].Knee > 0.0f);
				}
				Order->Caps.Follow(CapLinks, false);
			}
		}
		if (settings.StretchLimit > 0.0f) Order->Limited.Follow(Links, true);

		// A shape that jumped further than the sweep limit is where it landed
		// for the whole step.
		std::vector<Collider> moving(colliders.begin(), colliders.end());
		for (Collider &c : moving) {
			if (c.From && ParticleLength(c.Frame.Position - c.From->Position) > settings.SweepLimit)
				c.From.reset();
			c.Turns = c.Turns && detail::InverseInertia(c).X > 0.0f;
		}

		readying.reset();
		// Read before the first substep moves anything, at the speed the last
		// step left.
		if (Energy != nullptr) [[unlikely]] {
			const auto began = std::chrono::steady_clock::now();
			detail::StepEnergy &energy = *Energy;
			detail::Weigh(energy, *this, h);
			energy.Air = energy.Damping = energy.MaxSpeed = energy.Springs = energy.Torn = 0.0;
			energy.Inputs = detail::UncountedInputs(*this, colliders);
			energy.Inputs.NewSubstep = energy.LastSubstep > 0.0f && energy.LastSubstep != h;
			const float last = energy.LastSubstep > 0.0f ? energy.LastSubstep : h;
			// Untouched since the last step's end, the particles still hold
			// what it read; a checked build reads them again to prove it.
			// The kept softness is this step's substep's; a new one reads the
			// start's afresh.
			if (energy.Fresh || energy.LastSubstep <= 0.0f || energy.Inputs.Any()) {
				const std::span<const double> soft =
					last == h ? std::span<const double>(energy.Soft) : std::span<const double>();
				energy.Start = detail::MeasureEnergy(*this, settings, energy.Masses, soft, last);
			} else {
				// Read from nothing kept, so a write that set no `Fresh` shows.
				energy.Start = energy.End;
				ENGINE_ASSERT(
					energy.Start == detail::MeasureEnergy(*this, settings, detail::MassesOf(*this), {}, last)
				);
			}
			energy.Fresh = false;
			energy.Nanoseconds += detail::Elapsed(began);
		}
		if (settings.StretchLimit > 0.0f) StepStart = Positions;
		ShoveDrift.assign(colliders.size(), Vector3());
		TurnDrift.assign(colliders.size(), Vector3());
		Approaches.resize(colliders.size());
		Leavings.resize(colliders.size());
		for (size_t c = 0; c < colliders.size(); ++c) {
			Approaches[c] = colliders[c].Approach;
			Leavings[c] = colliders[c].Leaving ? 1 : 0;
		}
		Told.assign(colliders.size(), Vector3());
		ToldTurns.assign(colliders.size(), Vector3());
		GroundShoves.clear();
		GroundTurns.clear();
		const bool pushable =
			std::any_of(colliders.begin(), colliders.end(), [](const Collider &c) { return c.Mass > 0.0f; });
		const bool vbd = settings.Solver == SolverKind::VBD;
		// The pushed shapes carried through the substeps and told their end
		// speed. VBD's descent aims every pushed shape at its drift, but one
		// not carried is told only what its contacts moved it over the step.
		std::vector<uint8_t> carries(colliders.size());
		for (size_t c = 0; c < colliders.size(); ++c)
			carries[c] = colliders[c].Mass > 0.0f && colliders[c].Carried;
		const bool carrying = std::find(carries.begin(), carries.end(), uint8_t(1)) != carries.end();
		std::vector<Vector3> carried(colliders.size()), carriedTurns(colliders.size()), held;
		std::vector<Vector3> path(colliders.size()), lag(colliders.size());
		std::vector<glm::quat> turnsHeld;
		std::vector<float> overlaps(colliders.size());
		for (int s = 0; s < substeps; ++s) {
			SubstepsDone = float(s + 1);
			SubstepShoves = ColliderShoves;
			SubstepTurns = ColliderTurns;
			const float from = float(s) / float(substeps), to = float(s + 1) / float(substeps);
			if (pushable) {
				// A carried shape goes on at the speed the last substep's
				// solve left it. VBD's descent aims every pushed one there
				// itself.
				carried = ShoveDrift;
				carriedTurns = TurnDrift;
				if (!vbd)
					for (size_t c = 0; c < moving.size(); ++c)
						if (!carries[c]) carried[c] = carriedTurns[c] = Vector3();
				if (carrying) {
					GroundShoves.assign(colliders.size(), Vector3());
					GroundTurns.assign(colliders.size(), Vector3());
				}
				for (size_t c = 0; c < moving.size(); ++c) {
					if (!carries[c]) continue;
					// What the scene gave it since the cloth last told it, a
					// substep's share more each substep: its path is at the
					// end's speed, so this one lags it by the shares still to
					// come.
					path[c] = moving[c].Gained * (-h * float(substeps - 1 - s) / float(substeps));
					lag[c] = lag[c] + path[c];
					ColliderShoves[c] = ColliderShoves[c] + carried[c] + path[c];
					if (moving[c].Turns && carriedTurns[c].MagnitudeSquared() > 0.0f) {
						const Vector3 by = carriedTurns[c] * 0.5f;
						ColliderTurns[c] =
							glm::normalize(glm::quat(1.0f, by.X, by.Y, by.Z) * ColliderTurns[c]);
					}
				}
				// VBD's contacts give, so a particle a few thousandths inside
				// as a later substep begins is their press, not an overlap;
				// carried, the step's first is the last step's press too, and
				// VBD's stabilisation already keeps an old overlap from
				// becoming speed.
				for (size_t c = 0; c < moving.size(); ++c)
					overlaps[c] = moving[c].Mass > 0.0f && (s == 0 || !vbd) && !(vbd && carries[c])
									  ? Overlap(settings, moving[c], c, from)
									  : 0.0f;
			}
			if (Energy != nullptr) [[unlikely]] {
				const auto began = std::chrono::steady_clock::now();
				// The first substep begins where the start was read.
				detail::CountPrediction(*Energy, *this, settings, h, s == 0 ? &Energy->Start : nullptr);
				Energy->Nanoseconds += detail::Elapsed(began);
			}
			if (vbd)
				SubstepDescent(h, settings, moving, from, to, planes);
			else
				Substep(h, settings, moving, from, to);
			if (pushable)
				CarryShapes(
					moving, carried, carriedTurns, path, overlaps, carries, h, 1.0f / float(substeps)
				);
			if (settings.StretchLimit > 0.0f) {
				if (pushable) {
					held = ColliderShoves;
					turnsHeld = ColliderTurns;
					Solved = Positions;
				}
				HoldLimits(settings, moving, from, to);
				if (pushable) KeepStopping(settings, moving, from, to, held, turnsHeld, path);
			}
			if (after) {
				const PhaseTimer timer(Profile, StepPhase::After);
				after(h, from, to);
			}
		}
		if (Profile != nullptr) [[unlikely]] {
			Profile->Counts.Substeps += uint64_t(substeps);
			Profile->Counts.ListsMade += Near->Builds - listsBefore;
		}
		// Before a tear's drop marks the mask, which it keeps.
		if (Sleeping) {
			Collides.swap(CollidesKept);
			Sleeping = false;
		}

		// What each pushable shape was told over the step, as momentum, and
		// its spin on its inertia as it stands at the end. A carried one is
		// told the speed it ends the step with past its path, and what a
		// stretch limit stopped or cloth pressed into a fixed shape gave it;
		// one nothing moved but its gain's spread is left where the scene put
		// it.
		for (size_t c = 0; c < colliders.size(); ++c) {
			ColliderSpins[c] = Vector3();
			if (colliders[c].Mass <= 0.0f) continue;
			Vector3 spin = ToldTurns[c] / dt;
			if (!carries[c]) {
				ColliderImpulses[c] = Told[c] * (colliders[c].Mass / dt);
			} else {
				ColliderImpulses[c] = (Told[c] / dt + ShoveDrift[c] / h) * colliders[c].Mass;
				spin = spin + TurnDrift[c] / h;
				if (ColliderShoves[c] == lag[c]) ColliderShoves[c] = Vector3();
			}
			if (!moving[c].Turns) continue;
			const FrameMath frame = Standing(moving[c], ColliderTurns, c, 1.0f);
			const Vector3 inverse = detail::InverseInertia(moving[c]), own = frame.VectorToObjectSpace(spin);
			ColliderSpins[c] =
				frame.VectorToWorldSpace(Vector3(own.X / inverse.X, own.Y / inverse.Y, own.Z / inverse.Z));
		}

		if (Energy != nullptr) [[unlikely]] {
			const auto began = std::chrono::steady_clock::now();
			Energy->End = detail::MeasureEnergy(*this, settings, Energy->Masses, Energy->Soft, h);
			Energy->LastSubstep = h;
			Energy->Nanoseconds += detail::Elapsed(began);
		}

		size_t torn = 0;
		if (settings.TearStretch > 1.0f && settings.TearLattice) {
			torn = TearLattice(Links, Positions, settings.TearStretch);
		} else if (settings.TearStretch > 1.0f) {
			for (Link &link : Links) {
				if (link.Torn || (link.Kind != LinkKind::Stretch && link.Kind != LinkKind::Seam)) continue;
				if (ParticleLength(Positions[link.B] - Positions[link.A]) >
					link.Rest * settings.TearStretch) {
					link.Torn = true;
					++torn;
				}
			}
		}
		// A cloth's speck freezes before the meter reads what tore, in case
		// the links its drop tears held anything.
		if (torn > 0 && !Pieces.empty()) {
			const PhaseTimer timer(Profile, StepPhase::Pieces);
			torn += DropLoneParticles();
		}
		if (torn > 0 && Energy != nullptr) [[unlikely]] {
			// The links that tore take what they held with them.
			const auto began = std::chrono::steady_clock::now();
			const detail::EnergySums whole = Energy->End;
			Energy->End = detail::MeasureEnergy(*this, settings, Energy->Masses, Energy->Soft, h);
			Energy->Torn = whole.ElasticTotal() - Energy->End.ElasticTotal();
			// Retethering below moves what the tethers hold.
			Energy->Fresh = true;
			Energy->Nanoseconds += detail::Elapsed(began);
		}
		if (torn > 0 && !Pieces.empty()) {
			const PhaseTimer timer(Profile, StepPhase::Pieces);
			FindPieces();
		}
		if (torn > 0 && !TetherHeld.empty()) Retether();
		{
			const PhaseTimer timer(Profile, StepPhase::Sleep);
			Settle(dt, settings, colliders);
		}
		return torn;
	}

	size_t ParticleSystem::SleepingCount() const {
		return size_t(std::count(Asleep.begin(), Asleep.end(), uint8_t(1)));
	}

	void ParticleSystem::Wake() {
		if (Asleep.empty()) return;
		for (size_t i = 0; i < Asleep.size(); ++i)
			if (Asleep[i] && i < StillFor.size()) StillFor[i] = 0.0f;
		Asleep.clear();
		SleepPieces.clear();
		SleepShapes.clear();
		SleepBoxes.clear();
		if (Energy != nullptr) Energy->Fresh = true;
	}

	void ParticleSystem::WakePieces(const std::vector<uint8_t> &wake) {
		if (std::find(wake.begin(), wake.end(), uint8_t(1)) == wake.end()) return;
		const size_t n = Positions.size();
		PieceFlags.assign(n, 0);
		size_t kept = 0;
		for (size_t k = 0; k < SleepPieces.size(); ++k) {
			if (wake[k]) {
				PieceFlags[SleepPieces[k]] = 1;
				continue;
			}
			SleepPieces[kept] = SleepPieces[k];
			SleepShapes[kept] = SleepShapes[k];
			SleepBoxes[2 * kept] = SleepBoxes[2 * k];
			SleepBoxes[2 * kept + 1] = SleepBoxes[2 * k + 1];
			++kept;
		}
		SleepPieces.resize(kept);
		SleepShapes.resize(kept);
		SleepBoxes.resize(2 * kept);
		for (size_t i = 0; i < n; ++i) {
			if (!Asleep[i] || !PieceFlags[Pieces[i]]) continue;
			Asleep[i] = 0;
			if (i < StillFor.size()) StillFor[i] = 0.0f;
		}
		if (kept == 0) Asleep.clear();
		if (Energy != nullptr) Energy->Fresh = true;
	}

	void ParticleSystem::QuietReach(
		std::span<const uint32_t> labels,
		float dt,
		const Settings &settings,
		std::span<const Collider> colliders,
		std::vector<uint8_t> &touched,
		std::vector<uint64_t> &shapes,
		std::vector<Vector3> &corners
	) {
		const size_t n = Positions.size(), count = labels.size();
		const bool self = settings.SelfCollision;
		touched.assign(count, 0);
		shapes.assign(count, 0);
		// A sleeping piece's box is kept, since nothing moves it; another's
		// is grown from its particles, and with self contact each piece's
		// not named too, by the slot its label is given as its lowest
		// particle comes.
		std::vector<SleepBox> boxes(count);
		std::vector<uint8_t> known(count, 0);
		bool grow = self;
		for (size_t k = 0; k < count; ++k) {
			const auto at = std::lower_bound(SleepPieces.begin(), SleepPieces.end(), labels[k]);
			if (at != SleepPieces.end() && *at == labels[k]) {
				const size_t slot = size_t(at - SleepPieces.begin());
				boxes[k].Low = SleepBoxes[2 * slot];
				boxes[k].High = SleepBoxes[2 * slot + 1];
				known[k] = 1;
			} else {
				grow = true;
			}
		}
		if (grow) {
			PieceSlots.assign(n, UINT32_MAX);
			for (uint32_t k = 0; k < count; ++k)
				PieceSlots[labels[k]] = k;
			for (size_t i = 0; i < n; ++i) {
				const uint32_t label = Pieces[i];
				if (label == NO_PIECE) continue;
				uint32_t &slot = PieceSlots[label];
				if (slot == UINT32_MAX) {
					if (!self) continue;
					slot = uint32_t(boxes.size());
					boxes.emplace_back();
				}
				if (slot < count && known[slot]) continue;
				SleepBox &box = boxes[slot];
				box.Grow(Positions[i]);
				if (slot >= count)
					box.Moved = std::max(box.Moved, (Positions[i] - Previous[i]).MagnitudeSquared());
			}
		}
		corners.resize(2 * count);
		for (size_t k = 0; k < count; ++k) {
			corners[2 * k] = boxes[k].Low;
			corners[2 * k + 1] = boxes[k].High;
		}
		const float reach = SLEEP_REACH * std::max(settings.Thickness, 0.0f);
		for (const Collider &collider : colliders) {
			const bool moving = collider.From && !SameFrame(*collider.From, collider.Frame);
			const bool pushed = collider.Mass > 0.0f;
			// Its bound round where it was and where it is, and for a shape
			// the cloth pushes, as far again and what the scene gave it.
			const Vector3 &at = collider.Frame.Position;
			const Vector3 was = collider.From ? collider.From->Position : at;
			float round = detail::ShapeReach(collider.Shape, collider.Size, 0.0f);
			if (pushed) round += ParticleLength(at - was) + ParticleLength(collider.Gained) * dt;
			const Vector3 out(round, round, round);
			const Vector3 low(std::min(at.X, was.X), std::min(at.Y, was.Y), std::min(at.Z, was.Z));
			const Vector3 high(std::max(at.X, was.X), std::max(at.Y, was.Y), std::max(at.Z, was.Z));
			const uint64_t key = moving || pushed ? 0 : ShapeKey(collider);
			for (size_t k = 0; k < count; ++k) {
				if (!boxes[k].Meets(low - out, high + out, reach)) continue;
				if (moving || pushed)
					touched[k] = 1;
				else
					shapes[k] += key;
			}
		}
		if (!self) return;
		// Another piece reaches as far as its fastest particle goes in a
		// step at its last substep's speed, gravity's gain on top.
		const int substeps =
			std::clamp(settings.Substeps, 1, MAX_SUBSTEPS_PER_SIXTIETH * MAX_SIXTIETHS_PER_STEP);
		const float fall = ParticleLength(settings.Gravity) * dt * dt;
		for (size_t o = count; o < boxes.size(); ++o) {
			const float far = reach + std::sqrt(boxes[o].Moved) * float(substeps) + fall;
			for (size_t k = 0; k < count; ++k)
				if (!touched[k] && boxes[k].Meets(boxes[o].Low, boxes[o].High, far)) touched[k] = 1;
		}
		// A named piece met moves too, and may reach the next.
		std::vector<uint32_t> spreading;
		for (uint32_t k = 0; k < count; ++k)
			if (touched[k]) spreading.push_back(k);
		while (!spreading.empty()) {
			const SleepBox &from = boxes[spreading.back()];
			spreading.pop_back();
			for (uint32_t k = 0; k < count; ++k)
				if (!touched[k] && boxes[k].Meets(from.Low, from.High, reach + fall)) {
					touched[k] = 1;
					spreading.push_back(k);
				}
		}
	}

	void
	ParticleSystem::WakeTouched(float dt, const Settings &settings, std::span<const Collider> colliders) {
		if (Asleep.empty()) return;
		const size_t n = Positions.size();
		if (!(SleepAfter > 0.0f) || Pieces.size() != n || Asleep.size() != n ||
			SleepBoxes.size() != 2 * SleepPieces.size() || SleepKey(settings, dt) != SleptUnder) {
			Wake();
			return;
		}
		std::vector<uint8_t> touched;
		std::vector<uint64_t> shapes;
		std::vector<Vector3> corners;
		QuietReach(SleepPieces, dt, settings, colliders, touched, shapes, corners);
		for (size_t k = 0; k < SleepPieces.size(); ++k)
			touched[k] = touched[k] || shapes[k] != SleepShapes[k];
		WakePieces(touched);
	}

	void ParticleSystem::Settle(float dt, const Settings &settings, std::span<const Collider> colliders) {
		const size_t n = Positions.size();
		if (!(SleepAfter > 0.0f) || Pieces.size() != n || PieceCount < 2 || !AnyTorn) return;
		// Which pieces an anchor or a zero inverse mass holds, by label.
		constexpr uint8_t HELD = 1;
		PieceFlags.assign(n, 0);
		for (const Anchor &anchor : Anchors)
			if (anchor.Particle < n && anchor.Strength > 0.0f && Pieces[anchor.Particle] != NO_PIECE)
				PieceFlags[Pieces[anchor.Particle]] = HELD;
		for (size_t i = 0; i < n; ++i)
			if (InverseMasses[i] == 0.0f && Pieces[i] != NO_PIECE) PieceFlags[Pieces[i]] = HELD;
		// Each awake free particle's still time, and each such piece's least.
		const int substeps =
			std::clamp(settings.Substeps, 1, MAX_SUBSTEPS_PER_SIXTIETH * MAX_SIXTIETHS_PER_STEP);
		const float most = STILL_SPEED * dt / float(substeps);
		const bool asleep = !Asleep.empty();
		PieceStill.resize(n);
		std::vector<uint32_t> candidates;
		for (uint32_t i = 0; i < uint32_t(n); ++i) {
			const uint32_t label = Pieces[i];
			if (label == NO_PIECE || PieceFlags[label] == HELD || (asleep && Asleep[i])) continue;
			if (StillFor.size() != n) StillFor.assign(n, 0.0f);
			float &still = StillFor[i];
			still = (Positions[i] - Previous[i]).MagnitudeSquared() <= most * most ? still + dt : 0.0f;
			// A piece's lowest particle is its label, so it comes first.
			if (label == i) candidates.push_back(i);
			PieceStill[label] = label == i ? still : std::min(PieceStill[label], still);
		}
		std::erase_if(candidates, [&](uint32_t label) { return !(PieceStill[label] >= SleepAfter); });
		if (candidates.empty()) return;
		// Those no shape or piece may meet in the next step sleep, the
		// sleepers beside them counted as still.
		std::vector<uint32_t> quiet;
		std::merge(
			candidates.begin(),
			candidates.end(),
			SleepPieces.begin(),
			SleepPieces.end(),
			std::back_inserter(quiet)
		);
		std::vector<uint8_t> touched;
		std::vector<uint64_t> shapes;
		std::vector<Vector3> corners;
		QuietReach(quiet, dt, settings, colliders, touched, shapes, corners);
		PieceFlags.assign(n, 0);
		std::vector<uint32_t> pieces;
		std::vector<uint64_t> keys;
		std::vector<Vector3> boxes;
		bool slept = false;
		for (size_t k = 0; k < quiet.size(); ++k) {
			const uint32_t label = quiet[k];
			const auto at = std::lower_bound(SleepPieces.begin(), SleepPieces.end(), label);
			const bool already = at != SleepPieces.end() && *at == label;
			if (!already && touched[k]) continue;
			if (!already) {
				PieceFlags[label] = 1;
				slept = true;
			}
			pieces.push_back(label);
			keys.push_back(already ? SleepShapes[size_t(at - SleepPieces.begin())] : shapes[k]);
			boxes.push_back(corners[2 * k]);
			boxes.push_back(corners[2 * k + 1]);
		}
		if (!slept) return;
		if (Asleep.empty()) Asleep.assign(n, 0);
		for (size_t i = 0; i < n; ++i) {
			const uint32_t label = Pieces[i];
			if (label == NO_PIECE || !PieceFlags[label]) continue;
			Asleep[i] = 1;
			Previous[i] = Positions[i];
		}
		SleepPieces = std::move(pieces);
		SleepShapes = std::move(keys);
		SleepBoxes = std::move(boxes);
		SleptUnder = SleepKey(settings, dt);
		// Their last moves are gone, so the next start is read again.
		if (Energy != nullptr) Energy->Fresh = true;
	}

	void ParticleSystem::FindPieces() {
		if (PieceLinks.empty())
			for (uint32_t l = 0; l < uint32_t(Links.size()); ++l)
				if (Links[l].Kind == LinkKind::Stretch || Links[l].Kind == LinkKind::Seam)
					PieceLinks.push_back(l);
		const uint32_t count = uint32_t(Positions.size());
		Pieces.resize(count);
		std::iota(Pieces.begin(), Pieces.end(), 0u);
		for (const uint32_t l : PieceLinks) {
			ENGINE_ASSERT(Links[l].Kind == LinkKind::Stretch || Links[l].Kind == LinkKind::Seam);
			if (!Links[l].Torn) detail::JoinLower(Pieces, Links[l].A, Links[l].B);
		}
		detail::Flatten(Pieces);
		// Every link to a dropped particle is torn, so each is its own root.
		if (!Dropped.empty()) [[unlikely]]
			for (uint32_t i = 0; i < count; ++i)
				if (Dropped[i]) Pieces[i] = NO_PIECE;
		PieceCount = 0;
		for (uint32_t i = 0; i < count; ++i)
			PieceCount += Pieces[i] == i ? 1 : 0;
		++PieceFinds;
		// A tear leaves a sleeping piece as it was, since none of its links
		// moves; should one not be a piece of its own, every sleeper wakes.
		if (!Asleep.empty()) [[unlikely]] {
			PieceFlags.assign(count, 0);
			for (const uint32_t label : SleepPieces)
				if (label < count && Pieces[label] == label) PieceFlags[label] = 1;
			for (uint32_t i = 0; i < count; ++i)
				if (Asleep.size() != count ||
					Asleep[i] != (Pieces[i] != NO_PIECE && PieceFlags[Pieces[i]] != 0)) {
					Wake();
					break;
				}
		}
	}

	size_t ParticleSystem::Drop(std::span<const uint32_t> particles) {
		// Its labels change, and a sleeper's piece with them.
		Wake();
		const size_t torn = Freeze(particles);
		if (!Pieces.empty()) FindPieces();
		if (Energy != nullptr) Energy->Fresh = true;
		return torn;
	}

	size_t ParticleSystem::Mend(uint32_t first, uint32_t end, float stretch) {
		std::vector<uint8_t> mended;
		size_t count = 0;
		for (uint32_t l = 0; l < uint32_t(Links.size()); ++l) {
			Link &link = Links[l];
			if (!link.Torn || link.A < first || link.A >= end || link.B < first || link.B >= end) continue;
			if (!Dropped.empty() && (Dropped[link.A] || Dropped[link.B])) continue;
			// As `TearLattice` reads it: a link it would tear as the next
			// step ends stays torn.
			if (stretch > 1.0f) {
				const float most = link.Rest * stretch;
				if ((Positions[link.B] - Positions[link.A]).MagnitudeSquared() > most * most) continue;
			}
			link.Torn = false;
			if (mended.empty()) mended.assign(Links.size(), 0);
			mended[l] = 1;
			++count;
		}
		if (count == 0) return 0;
		Wake();
		count -= TearAcrossCuts(Links, Positions.size(), mended);
		if (!Pieces.empty()) FindPieces();
		return count;
	}

	size_t ParticleSystem::Freeze(std::span<const uint32_t> particles) {
		const size_t n = Positions.size();
		const bool any = std::any_of(particles.begin(), particles.end(), [&](uint32_t p) {
			return p < n && (Dropped.empty() || !Dropped[p]);
		});
		if (!any) return 0;
		if (Dropped.empty()) Dropped.assign(n, 0);
		if (Collides.empty()) Collides.assign(n, 1);
		for (const uint32_t p : particles) {
			if (p >= n) continue;
			Dropped[p] = 1;
			Collides[p] = 0;
			InverseMasses[p] = 0.0f;
			Previous[p] = Positions[p];
		}
		size_t torn = 0;
		for (Link &link : Links) {
			if (link.Torn || !(Dropped[link.A] || Dropped[link.B])) continue;
			link.Torn = true;
			++torn;
		}
		return torn;
	}

	size_t ParticleSystem::DropLoneParticles() {
		const size_t n = Positions.size();
		std::vector<uint8_t> holds(n, 0);
		for (const Link &link : Links)
			if (!link.Torn && (link.Kind == LinkKind::Stretch || link.Kind == LinkKind::Seam))
				holds[link.A] = holds[link.B] = 1;
		for (const Anchor &anchor : Anchors)
			if (anchor.Particle < n && anchor.Strength > 0.0f) holds[anchor.Particle] = 1;
		std::vector<uint32_t> lone;
		for (uint32_t i = 0; i < uint32_t(n); ++i)
			if (!holds[i] && InverseMasses[i] != 0.0f) lone.push_back(i);
		return Freeze(lone);
	}

	float
	ParticleSystem::Overlap(const Settings &settings, const Collider &collider, size_t c, float from) const {
		const float grow = settings.Thickness;
		const FrameMath start = Standing(collider, SubstepTurns, c, from);
		const float reach = detail::ShapeReach(collider.Shape, collider.Size, grow);
		// Most particles are far from a shape, and turning one into its frame
		// keeps its distance but for the rounding this leaves room for.
		const float far = reach * reach * 1.01f;
		float deepest = 0.0f;
		for (size_t i = 0; i < Positions.size(); ++i) {
			if (i < Collides.size() && !Collides[i]) continue;
			const Vector3 at = Positions[i] - SubstepShoves[c];
			if ((at - start.Position).MagnitudeSquared() > far) continue;
			const Vector3 local = start.PointToObjectSpace(at);
			if (local.MagnitudeSquared() > reach * reach) continue;
			Vector3 surface, normal;
			float depth = 0.0f;
			ClosestLocal(collider.Shape, collider.Size, local, surface, normal, depth);
			deepest = std::max(deepest, depth + grow);
		}
		// Contact leaves a particle on the plane it came in by, which round a
		// curve is a few hundred-thousandths inside: what a heavy shape's push
		// a substep is made of. Under a hundredth of the thickness is touching.
		return deepest > grow * 0.01f ? deepest : 0.0f;
	}

	void ParticleSystem::CarryShapes(
		std::span<const Collider> colliders,
		std::span<const Vector3> carried,
		std::span<const Vector3> carriedTurns,
		std::span<const Vector3> path,
		std::span<const float> overlaps,
		std::span<const uint8_t> carries,
		float h,
		float share
	) {
		for (size_t c = 0; c < colliders.size(); ++c) {
			const Collider &collider = colliders[c];
			if (collider.Mass <= 0.0f) continue;
			Vector3 moved = ColliderShoves[c] - SubstepShoves[c] - path[c];
			Vector3 turned = collider.Turns ? TurnBetween(SubstepTurns[c], ColliderTurns[c]) : Vector3();
			// What cloth pressed into a fixed shape gave it is told over the
			// step, never carried.
			if (carries[c] && c < GroundShoves.size()) {
				moved = moved - GroundShoves[c];
				turned = turned - GroundTurns[c];
				Told[c] = Told[c] + GroundShoves[c];
				ToldTurns[c] = ToldTurns[c] + GroundTurns[c];
			}
			const Vector3 pushed = moved - carried[c];
			const float length = ParticleLength(pushed);
			if (length > 1e-9f && overlaps[c] > 0.0f) {
				const float cleared = std::min(overlaps[c], length);
				moved = moved - pushed * (cleared / length);
				if (collider.Turns)
					turned = carriedTurns[c] + (turned - carriedTurns[c]) * (1.0f - cleared / length);
			}
			if (carries[c] && collider.Bounce >= 0.0f)
				LoseContact(collider, c, carried[c], path[c], pushed, moved, h, share);
			ShoveDrift[c] = moved;
			TurnDrift[c] = turned;
			if (carries[c]) continue;
			Told[c] = Told[c] + moved;
			ToldTurns[c] = ToldTurns[c] + turned;
		}
	}

	void ParticleSystem::LoseContact(
		const Collider &collider,
		size_t c,
		const Vector3 &carried,
		const Vector3 &path,
		const Vector3 &pushed,
		Vector3 &moved,
		float h,
		float share
	) {
		if (!(ParticleLength(pushed) > 1e-9f) || !(h > 0.0f)) return;
		// Its own path this substep, which the drift is on top of.
		const Vector3 own =
			(collider.From ? collider.Frame.Position - collider.From->Position : Vector3()) * share + path;
		// Going against this substep's push as it began: on its way in, the
		// fastest since it last went back out. Once out, a way in is a new
		// one only past half the speed it may keep of the last: at a dip's
		// bottom gravity may start it a hair back in just after the push sent
		// it out, and taken as its way in that hair would leave the loss
		// acting sideways (cloth-remake.md S22).
		Vector3 &approach = Approaches[c];
		const Vector3 in = (carried + own) / h;
		const float keep = std::min(collider.Bounce, 1.0f);
		const float least = Leavings[c] != 0 ? 0.25f * keep * keep : 1.0f;
		if (-in.Dot(pushed) > 0.0f && in.MagnitudeSquared() > least * approach.MagnitudeSquared()) {
			approach = in;
			Leavings[c] = 0;
		}
		const float speed = ParticleLength(approach);
		if (!(speed > 0.0f)) return;
		const Vector3 back = approach / -speed;
		// Of its speed back out past what it may keep, only what the contacts
		// gave this substep is taken.
		const float over = (moved + own).Dot(back) - keep * speed * h;
		const float take = std::min(over, pushed.Dot(back));
		if (take > 0.0f) moved = moved - back * take;
		// Going back out, it is leaving: its next way in is a new one.
		if ((moved + own).Dot(back) > 0.0f) Leavings[c] = 1;
	}

	void ParticleSystem::KeepStopping(
		const Settings &settings,
		std::span<const Collider> colliders,
		float from,
		float to,
		std::span<const Vector3> before,
		std::span<const glm::quat> turnsBefore,
		std::span<const Vector3> path
	) {
		const float grow = settings.Thickness;
		for (size_t c = 0; c < colliders.size(); ++c) {
			const Collider &collider = colliders[c];
			if (collider.Mass <= 0.0f) continue;
			const Vector3 pushed = ColliderShoves[c] - before[c];
			const float length = ParticleLength(pushed);
			if (!(length > 1e-9f)) continue;
			const Vector3 out = pushed / length;
			// The cloth it touches, and how far the solve moved that this
			// substep, before the limit put any of it back.
			const FrameMath end = Standing(collider, ColliderTurns, c, to);
			const float reach = detail::ShapeReach(collider.Shape, collider.Size, grow * 1.5f);
			// As in `Overlap`.
			const float far = reach * reach * 1.01f;
			float cloth = 0.0f;
			uint32_t touching = 0;
			for (size_t i = 0; i < Positions.size(); ++i) {
				if (i < Collides.size() && !Collides[i]) continue;
				const Vector3 at = Positions[i] - ColliderShoves[c];
				if ((at - end.Position).MagnitudeSquared() > far) continue;
				const Vector3 local = end.PointToObjectSpace(at);
				if (local.MagnitudeSquared() > reach * reach) continue;
				Vector3 surface, normal;
				float depth = 0.0f;
				ClosestLocal(collider.Shape, collider.Size, local, surface, normal, depth);
				if (depth + grow * 1.5f < 0.0f) continue;
				cloth += (Solved[i] - Previous[i]).Dot(out);
				++touching;
			}
			if (touching > 0) cloth /= float(touching);
			// What the limit stopped: the shape's own way in, or its way into
			// cloth the solve moved toward it (a sheet drawn under a brick).
			const Vector3 own = collider.From ? Between(*collider.From, collider.Frame, to).Position -
													Between(*collider.From, collider.Frame, from).Position
											  : Vector3();
			const float going = (own + path[c] + ShoveDrift[c]).Dot(out);
			const float stopped = std::min(length, std::max({0.0f, -going, cloth - going}));
			Told[c] = Told[c] + out * stopped;
			if (collider.Turns)
				ToldTurns[c] =
					ToldTurns[c] + TurnBetween(turnsBefore[c], ColliderTurns[c]) * (stopped / length);
		}
	}

	void ParticleSystem::Substep(
		float h, const Settings &settings, std::span<const Collider> colliders, float from, float to
	) {
		std::optional<PhaseTimer> predicting(std::in_place, Profile, StepPhase::Predict);
		const size_t n = Positions.size();
		const float keep = std::pow(std::clamp(settings.Damping, 0.0f, 1.0f), h);
		const float drag = 1.0f - std::exp(-std::max(0.0f, settings.WindDrag) * h);
		const Vector3 gravity = settings.Gravity * (h * h);
		auto targetAt = [](const Anchor &anchor, float t) {
			return anchor.From ? ParticleLerp(*anchor.From, anchor.Target, t) : anchor.Target;
		};

		// Predict.
		for (size_t i = 0; i < n; ++i) {
			if (InverseMasses[i] == 0.0f || (Sleeping && Asleep[i])) {
				Previous[i] = Positions[i];
				continue;
			}
			Vector3 velocity = (Positions[i] - Previous[i]) * keep;
			velocity = velocity + (settings.Wind * h - velocity) * drag;
			if (settings.MaxSpeed > 0.0f) {
				const float most = settings.MaxSpeed * h, length = ParticleLength(velocity);
				if (length > most) velocity = velocity * (most / length);
			}
			Previous[i] = Positions[i];
			Positions[i] = Positions[i] + velocity + gravity;
			if (i < Accelerations.size()) Positions[i] = Positions[i] + Accelerations[i] * (h * h);
		}

		// Pinned particles go on their targets first and weigh nothing to the
		// constraints, so links pull the cloth toward a pin instead of the pin
		// toward the cloth.
		Weights.assign(InverseMasses.begin(), InverseMasses.end());
		// A sleeper weighs nothing, so no link or contact moves it.
		if (Sleeping)
			for (size_t i = 0; i < n; ++i)
				if (Asleep[i]) Weights[i] = 0.0f;
		for (const Anchor &anchor : Anchors) {
			if (anchor.Particle >= n || anchor.Strength < 1.0f) continue;
			Positions[anchor.Particle] = targetAt(anchor, to);
			Weights[anchor.Particle] = 0.0f;
		}
		if (settings.PullFirst)
			for (const Anchor &anchor : Anchors) {
				if (anchor.Particle >= n || anchor.Strength >= 1.0f) continue;
				Vector3 &p = Positions[anchor.Particle];
				p = p + (targetAt(anchor, to) - p) * std::clamp(anchor.Strength, 0.0f, 1.0f);
			}

		const float h2 = h * h;
		Pushes.assign(n * colliders.size(), 0.0f);
		ResetMultipliers();
		Order->Ready(*this, Weights);
		if (Order->LinksReady) Order->Links.Begin(h);
		if (Order->TethersReady) Order->Tethers.Begin(h);
		if (Order->CapsReady) Order->Caps.Begin(h);
		if (Order->LinksReady && Order->Links.Damped())
			detail::ToPlaces(Previous, Order->Before, Order->Shares);
		predicting.reset();
		const bool apart = colliders.empty() && Volumes.empty() && Clusters.empty() && LinkCaps.empty() &&
						   PullApart(settings);
		for (int iteration = 0; !apart && iteration < std::clamp(settings.Iterations, 1, 64); ++iteration) {
			PullLinks(h);
			ProjectShapes(h2);
			// Contact with shapes inside each iteration, so links and the
			// friction that holds cloth on a bar settle together instead of the
			// last pass undoing the other. Links against shapes first, so the
			// particles' own test has the last word.
			if (settings.EdgeCollision) {
				CollideFaces(settings, colliders, from, to);
				CollideEdges(settings, colliders, from, to);
			}
			Collide(settings, colliders, from, to, iteration + 1 == std::clamp(settings.Iterations, 1, 64));
		}

		// Contact has had the last word in the loop; a held region volume gets
		// it back with what contact now holds fixed, so a press bulges round
		// itself every substep rather than losing what contact pushed away.
		if (!VolumeGroups.empty()) SolveVolumeGroups(h2);

		// Anchors after links too: a partial pull acts on the solved position,
		// and a pin ends the substep exactly on its target, having come from
		// where its target was at the substep's start (so a released pin keeps
		// its target's speed and no other).
		for (const Anchor &anchor : Anchors) {
			if (anchor.Particle >= n || (settings.PullFirst && anchor.Strength < 1.0f)) continue;
			const float strength = std::clamp(anchor.Strength, 0.0f, 1.0f);
			Vector3 &p = Positions[anchor.Particle];
			p = p + (targetAt(anchor, to) - p) * strength;
			if (strength >= 1.0f) Previous[anchor.Particle] = targetAt(anchor, from);
		}

		// A partial pull may have drawn a particle into a shape.
		if (!settings.PullFirst &&
			std::any_of(Anchors.begin(), Anchors.end(), [](const Anchor &a) { return a.Strength < 1.0f; }))
			Collide(settings, colliders, from, to, true);
		if (settings.SelfCollision) CollideSelf(settings.Thickness, settings.Friction);
	}

	bool ParticleSystem::PullApart(const Settings &settings) {
		const uint32_t shares = Order->Shares;
		if (shares < 2 || !Order->LinksReady || (!Order->TethersReady && !Tethers.empty())) return false;
		const PhaseTimer timer(Profile, StepPhase::Links);
		std::vector<detail::Place4> &places = Order->Places;
		detail::ToPlaces(Positions, places, shares);
		parallel::Jobs::For(
			shares,
			1,
			[&](size_t begin, size_t end) {
				for (uint32_t share = uint32_t(begin); share < end; ++share)
					for (int iteration = 0; iteration < std::clamp(settings.Iterations, 1, 64); ++iteration) {
						Order->Links.Pull(places, Order->Before, share);
						if (!Tethers.empty()) Order->Tethers.Tether(places, share);
					}
			},
			2
		);
		detail::FromPlaces(places, Positions);
		return true;
	}

	void ParticleSystem::PullLinks(float h) {
		// Four at a time where the order allows it, else one after another: the
		// same answer either way.
		std::optional<PhaseTimer> pulling(std::in_place, Profile, StepPhase::Links);
		const float h2 = h * h;
		std::vector<detail::Place4> &places = Order->Places;
		const bool damped = !LinkDampings.empty();
		const bool together = Order->LinksReady, tethered = Order->TethersReady && !Tethers.empty();
		if (together) {
			detail::ToPlaces(Positions, places, Order->Shares);
			Order->Links.Pull(places, Order->Before);
			if (!LinkCaps.empty()) [[unlikely]] {
				if (Order->CapsReady)
					Order->Caps.Cap(places);
				else {
					detail::FromPlaces(places, Positions);
					PullCaps(h2);
					detail::ToPlaces(Positions, places, Order->Shares);
				}
			}
		} else {
			for (size_t l = 0; l < Links.size(); ++l) {
				const Link &link = Links[l];
				if (link.Torn) continue;
				const float wa = Weights[link.A], wb = Weights[link.B];
				const float w = wa + wb;
				if (w == 0.0f) continue;
				const Vector3 d = Positions[link.B] - Positions[link.A];
				const float length = ParticleLength(d);
				if (length < 1e-9f) continue;
				const float c = length - link.Rest;
				const float alpha = link.Compliance / h2;
				float &lambda = LinkLambdas[l];
				float dl = (-c - alpha * lambda) / (w + alpha);
				if (damped && LinkDampings[l] > 0.0f) {
					// Macklin, Muller and Chentanez 2016, eq. 26: the dashpot's
					// gamma is its seconds over the substep's, against the
					// link's stretching since the substep began.
					const float gamma = LinkDampings[l] / h;
					const Vector3 moved = d - (Previous[link.B] - Previous[link.A]);
					const float stretching = moved.Dot(d) / length;
					dl = (-c - alpha * lambda - gamma * stretching) / ((1.0f + gamma) * w + alpha);
				}
				if (link.Kind == LinkKind::Tether) {
					// Only pulls: the multiplier never pushes the ends apart.
					const float total = std::min(lambda + dl, 0.0f);
					dl = total - lambda;
				}
				lambda += dl;
				const Vector3 correction = d * (dl / length);
				Positions[link.A] = Positions[link.A] - correction * wa;
				Positions[link.B] = Positions[link.B] + correction * wb;
			}
			if (!LinkCaps.empty()) [[unlikely]]
				PullCaps(h2);
		}
		pulling.emplace(Profile, StepPhase::Tethers);
		if (tethered) {
			if (!together) detail::ToPlaces(Positions, places, Order->Shares);
			Order->Tethers.Tether(places);
		}
		if (together || tethered) detail::FromPlaces(places, Positions);
		if (tethered) return;
		for (size_t l = 0; l < Tethers.size(); ++l) {
			const Link &tether = Tethers[l];
			const float wa = Weights[tether.A], wb = Weights[tether.B];
			const float w = wa + wb;
			if (w == 0.0f) continue;
			const Vector3 d = Positions[tether.B] - Positions[tether.A];
			const float length = ParticleLength(d);
			if (length <= tether.Rest && TetherLambdas[l] == 0.0f) continue;
			if (length < 1e-9f) continue;
			float &lambda = TetherLambdas[l];
			const float total = std::min(lambda + (-(length - tether.Rest)) / w, 0.0f);
			const float dl = total - lambda;
			lambda = total;
			const Vector3 correction = d * (dl / length);
			Positions[tether.A] = Positions[tether.A] - correction * wa;
			Positions[tether.B] = Positions[tether.B] + correction * wb;
		}
	}

	void ParticleSystem::PullCaps(float h2) {
		ENGINE_ASSERT(LinkCaps.size() == Links.size());
		for (size_t l = 0; l < LinkCaps.size(); ++l) {
			const LinkCap &cap = LinkCaps[l];
			if (!(cap.Knee > 0.0f)) continue;
			// Most links sit under their knee: turned back on the squared
			// length before anything else is read.
			const Link &link = Links[l];
			const Vector3 d = Positions[link.B] - Positions[link.A];
			const float squared = d.MagnitudeSquared();
			float &lambda = CapLambdas[l];
			if (squared <= cap.Knee * cap.Knee && lambda == 0.0f) continue;
			if (link.Torn) continue;
			const float wa = Weights[link.A], wb = Weights[link.B];
			const float w = wa + wb;
			const float length = std::sqrt(squared);
			if (w == 0.0f || length < 1e-9f) continue;
			// A tether with a compliance: its multiplier only ever pulls.
			const float alpha = cap.Compliance / h2;
			const float total = std::min(lambda + (cap.Knee - length - alpha * lambda) / (w + alpha), 0.0f);
			const float dl = total - lambda;
			lambda = total;
			const Vector3 correction = d * (dl / length);
			Positions[link.A] = Positions[link.A] - correction * wa;
			Positions[link.B] = Positions[link.B] + correction * wb;
		}
	}

	uint32_t ParticleSystem::NextLocalPass() {
		FaceLocal.resize(Positions.size());
		LocalPasses.resize(Positions.size(), 0);
		if (++LocalPass == 0) {
			std::fill(LocalPasses.begin(), LocalPasses.end(), 0);
			LocalPass = 1;
		}
		return LocalPass;
	}

	void ParticleSystem::MarkWholeFaces() {
		FaceWhole.clear();
		std::vector<uint64_t> torn;
		auto key = [](uint32_t a, uint32_t b) { return uint64_t(std::min(a, b)) << 32 | std::max(a, b); };
		for (const Link &link : Links)
			if (link.Torn) torn.push_back(key(link.A, link.B));
		AnyTorn = !torn.empty();
		if (torn.empty()) return;
		std::sort(torn.begin(), torn.end());
		FaceWhole.resize(Faces.size());
		for (size_t f = 0; f < Faces.size(); ++f) {
			const auto &face = Faces[f];
			auto held = [&](uint32_t a, uint32_t b) {
				return !std::binary_search(torn.begin(), torn.end(), key(a, b));
			};
			FaceWhole[f] = held(face[0], face[1]) && held(face[1], face[2]) && held(face[2], face[0]) ? 1 : 0;
		}
	}

	void ParticleSystem::LimitStretch(float limit, float room) {
		const PhaseTimer timer(Profile, StepPhase::Limit);
		// Over-relaxed passes in link order, which carry a pull from a dent to
		// the held edges of a sheet in about as many passes as it has rows.
		// Each link's whole pull is kept and is never a push, so a pass gives
		// back what an earlier one overdid and the sheet ends moved no more
		// than the limit needs: an overshoot would stay in it as speed, and a
		// sheet hanging at its limit would never lie still. Settled is every
		// pulled link at its longest and no other past it, to TOLERANCE.
		constexpr int PASSES = 80;
		constexpr float RELAX = 1.85f, TOLERANCE = 0.002f;
		if (Order->Limited.Ready(Weights)) {
			detail::ToPlaces(Positions, Order->Places);
			Order->Limited.BeginLimit(limit, room);
			for (int pass = 0; pass < PASSES; ++pass) {
				if (Profile != nullptr) [[unlikely]]
					++Profile->Counts.LimitPasses;
				if (Order->Limited.Limit(Order->Places, RELAX, TOLERANCE)) break;
			}
			detail::FromPlaces(Order->Places, Positions);
			return;
		}
		Limited.clear();
		for (const Link &link : Links)
			if (!link.Torn && link.Kind == LinkKind::Stretch && Weights[link.A] + Weights[link.B] > 0.0f)
				Limited.push_back({link.A, link.B, link.Rest * (1.0f + limit) + room, 0.0f});
		for (int pass = 0; pass < PASSES; ++pass) {
			bool settled = true;
			if (Profile != nullptr) [[unlikely]]
				++Profile->Counts.LimitPasses;
			for (LimitedLink &link : Limited) {
				const Vector3 d = Positions[link.B] - Positions[link.A];
				const float squared = d.MagnitudeSquared();
				if (link.Pull == 0.0f && squared <= link.Most * link.Most) continue;
				const float length = std::sqrt(squared), wa = Weights[link.A], wb = Weights[link.B];
				if (length < 1e-9f) continue;
				const float before = link.Pull;
				link.Pull = std::max(0.0f, before + RELAX * (length - link.Most));
				const float change = link.Pull - before;
				settled = settled && std::abs(change) <= TOLERANCE * link.Most;
				const Vector3 pull = d * (change / (length * (wa + wb)));
				Positions[link.A] = Positions[link.A] + pull * wa;
				Positions[link.B] = Positions[link.B] - pull * wb;
			}
			if (settled) break;
		}
	}

	detail::FrameMath ParticleSystem::Standing(
		const Collider &collider, const std::vector<glm::quat> &turns, size_t c, float t
	) {
		FrameMath frame(collider.From ? Between(*collider.From, collider.Frame, t) : collider.Frame);
		if (collider.Turns) frame.TurnBy(turns[c]);
		return frame;
	}

	void ParticleSystem::TurnShape(size_t c, const Collider &collider, FrameMath &frame, const Vector3 &by) {
		const Vector3 inverse = detail::InverseInertia(collider), own = frame.VectorToObjectSpace(by);
		ColliderSpins[c] =
			ColliderSpins[c] +
			frame.VectorToWorldSpace(Vector3(own.X / inverse.X, own.Y / inverse.Y, own.Z / inverse.Z));
		const glm::quat turn = glm::normalize(glm::quat(1.0f, by.X * 0.5f, by.Y * 0.5f, by.Z * 0.5f));
		ColliderTurns[c] = glm::normalize(turn * ColliderTurns[c]);
		frame.TurnBy(turn);
	}

	void ParticleSystem::PushShape(
		size_t c, const Collider &collider, FrameMath &frame, const Vector3 &arm, const Vector3 &by
	) {
		const float length = ParticleLength(by);
		if (!(length > 0.0f)) return;
		const Vector3 out = by / length;
		const float impulse = length / detail::ShapeWeightAt(collider, frame, arm, out);
		ColliderShoves[c] = ColliderShoves[c] + out * (impulse / collider.Mass);
		const Vector3 moment = arm.Cross(frame.VectorToObjectSpace(out)) * impulse,
					  inverse = detail::InverseInertia(collider);
		TurnShape(
			c,
			collider,
			frame,
			frame.VectorToWorldSpace(
				Vector3(moment.X * inverse.X, moment.Y * inverse.Y, moment.Z * inverse.Z)
			)
		);
	}

	void ParticleSystem::NoteGrounded(
		size_t c,
		const Vector3 &before,
		const glm::quat &turnedBefore,
		std::initializer_list<uint32_t> particles
	) {
		if (c >= GroundShoves.size()) return;
		if (std::none_of(particles.begin(), particles.end(), [&](uint32_t p) {
				return Grounds[p].MagnitudeSquared() > 0.0f;
			}))
			return;
		GroundShoves[c] = GroundShoves[c] + (ColliderShoves[c] - before);
		GroundTurns[c] = GroundTurns[c] + TurnBetween(turnedBefore, ColliderTurns[c]);
	}

	void ParticleSystem::HoldLimits(
		const Settings &settings, std::span<const Collider> colliders, float from, float to
	) {
		LimitStretch(settings.StretchLimit, settings.StretchRoom);
		ClothHeld = true;
		// What this pushes is rubbed with here, on top of what the solver did.
		Pushes.assign(Positions.size() * colliders.size(), 0.0f);
		for (int pass = 0; pass < 4; ++pass) {
			const std::vector<Vector3> before = ColliderShoves;
			const std::vector<glm::quat> faced = ColliderTurns;
			if (settings.EdgeCollision) {
				CollideFaces(settings, colliders, from, to);
				CollideEdges(settings, colliders, from, to);
			}
			Collide(settings, colliders, from, to, false);
			if (before == ColliderShoves && faced == ColliderTurns) break;
		}
		Collide(settings, colliders, from, to, true);
		ClothHeld = false;
	}

	void ParticleSystem::ResetMultipliers() {
		LinkLambdas.assign(Links.size(), 0.0f);
		TetherLambdas.assign(Tethers.size(), 0.0f);
		CapLambdas.assign(LinkCaps.size(), 0.0f);
		VolumeLambdas.assign(Volumes.size(), 0.0f);
		GroupLambdas.assign(VolumeGroups.size(), 0.0f);
		GroupGradients.assign(Positions.size(), Vector3());
	}

	void ParticleSystem::ProjectShapes(float h2) {
		const PhaseTimer timer(Profile, StepPhase::Shapes);
		for (size_t v = 0; v < Volumes.size(); ++v) {
			const Volume &volume = Volumes[v];
			Vector3 *p[4];
			float w[4], wsum = 0.0f;
			for (int k = 0; k < 4; ++k) {
				p[k] = &Positions[volume.Particles[k]];
				w[k] = Weights[volume.Particles[k]];
			}
			// Gradients of six times the volume with respect to each corner.
			const Vector3 g[4] = {
				(*p[3] - *p[1]).Cross(*p[2] - *p[1]),
				(*p[2] - *p[0]).Cross(*p[3] - *p[0]),
				(*p[3] - *p[0]).Cross(*p[1] - *p[0]),
				(*p[1] - *p[0]).Cross(*p[2] - *p[0]),
			};
			for (int k = 0; k < 4; ++k)
				wsum += w[k] * g[k].MagnitudeSquared();
			if (wsum < 1e-12f) continue;
			const float c = SixVolume(*p[0], *p[1], *p[2], *p[3]) - volume.Rest * 6.0f;
			const float alpha = volume.Compliance / h2;
			float &lambda = VolumeLambdas[v];
			const float dl = (-c - alpha * lambda) / (wsum + alpha);
			lambda += dl;
			for (int k = 0; k < 4; ++k)
				*p[k] = *p[k] + g[k] * (dl * w[k]);
		}
		for (Cluster &cluster : Clusters) {
			if (cluster.Members.empty() || cluster.Shape.size() != cluster.Members.size()) continue;
			Vector3 centre;
			for (const uint32_t m : cluster.Members)
				centre = centre + Positions[m];
			centre = centre / float(cluster.Members.size());
			const float share = std::clamp(cluster.Share, 0.0f, 1.0f);
			// The shape as it should stand now: turned (and squashed) to fit.
			glm::mat3 shape(1.0f);
			if (cluster.Rotate) {
				glm::mat3 fit(0.0f);
				for (size_t k = 0; k < cluster.Members.size(); ++k) {
					const Vector3 p = Positions[cluster.Members[k]] - centre;
					const Vector3 &q = cluster.Shape[k];
					fit += glm::outerProduct(glm::vec3(p.X, p.Y, p.Z), glm::vec3(q.X, q.Y, q.Z));
				}
				ExtractRotation(fit, cluster.Rotation, cluster.Fitted ? 3 : 40);
				cluster.Fitted = true;
				shape = glm::mat3_cast(cluster.Rotation);
				const float squash = std::clamp(cluster.Squash, 0.0f, 1.0f);
				if (squash > 0.0f) {
					// The linear fit A Aqq^-1 with its volume kept.
					glm::mat3 rest(0.0f);
					for (const Vector3 &q : cluster.Shape)
						rest += glm::outerProduct(glm::vec3(q.X, q.Y, q.Z), glm::vec3(q.X, q.Y, q.Z));
					if (std::abs(glm::determinant(rest)) > 1e-12f) {
						glm::mat3 linear = fit * glm::inverse(rest);
						const float det = glm::determinant(linear);
						if (det > 1e-9f) {
							linear /= std::cbrt(det);
							shape = linear * squash + shape * (1.0f - squash);
						}
					}
				}
			}
			for (size_t k = 0; k < cluster.Members.size(); ++k) {
				const uint32_t m = cluster.Members[k];
				if (Weights[m] == 0.0f) continue;
				const Vector3 &q = cluster.Shape[k];
				const glm::vec3 turned = shape * glm::vec3(q.X, q.Y, q.Z);
				const Vector3 goal = centre + Vector3(turned.x, turned.y, turned.z);
				Positions[m] = Positions[m] + (goal - Positions[m]) * share;
			}
		}
		// A region's held volume after its lumps, so a lump's fit does not
		// undo what the volume put back.
		SolveVolumeGroups(h2);
	}

	void ParticleSystem::SolveVolumeGroups(float h2) {
		for (size_t gi = 0; gi < VolumeGroups.size(); ++gi) {
			const VolumeGroup &group = VolumeGroups[gi];
			float six = 0.0f;
			GroupTouched.clear();
			for (const auto &tet : group.Tets) {
				const Vector3 &p0 = Positions[tet[0]], &p1 = Positions[tet[1]], &p2 = Positions[tet[2]],
							  &p3 = Positions[tet[3]];
				six += SixVolume(p0, p1, p2, p3);
				const Vector3 g[4] = {
					(p3 - p1).Cross(p2 - p1),
					(p2 - p0).Cross(p3 - p0),
					(p3 - p0).Cross(p1 - p0),
					(p1 - p0).Cross(p2 - p0),
				};
				for (int k = 0; k < 4; ++k) {
					if (GroupGradients[tet[k]].MagnitudeSquared() == 0.0f) GroupTouched.push_back(tet[k]);
					GroupGradients[tet[k]] = GroupGradients[tet[k]] + g[k];
				}
			}
			std::sort(GroupTouched.begin(), GroupTouched.end());
			GroupTouched.erase(std::unique(GroupTouched.begin(), GroupTouched.end()), GroupTouched.end());
			// A particle a shape is holding this step counts as fixed, so the
			// volume it gives up comes out elsewhere (a press bulges round
			// itself) instead of pushing it back into the shape.
			auto weight = [&](uint32_t p) { return p < Touching.size() && Touching[p] ? 0.0f : Weights[p]; };
			float wsum = 0.0f;
			for (const uint32_t p : GroupTouched)
				wsum += weight(p) * GroupGradients[p].MagnitudeSquared();
			const float alpha = group.Compliance / h2;
			float &lambda = GroupLambdas[gi];
			if (wsum + alpha > 1e-12f) {
				const float dl = (-(six - group.Rest * 6.0f) - alpha * lambda) / (wsum + alpha);
				lambda += dl;
				for (const uint32_t p : GroupTouched)
					Positions[p] = Positions[p] + GroupGradients[p] * (dl * weight(p));
			}
			for (const uint32_t p : GroupTouched)
				GroupGradients[p] = Vector3();
		}
	}

	void ParticleSystem::Collide(
		const Settings &settings, std::span<const Collider> colliders, float from, float to, bool last
	) {
		// Each particle is taken into the shape's own frame: where it began
		// the substep through where the shape was then, where it is now
		// through where the shape is now. There the shape is still, so a
		// moving shape is a still one met by the particle's relative motion,
		// and the slide friction acts on is relative to the shape. A pinned
		// particle stays where its pin put it. A shape with a mass takes its
		// share of each correction, and is met where that has moved it. Fixed
		// shapes go first, so a pushable one knows what they hold.
		const PhaseTimer timer(Profile, StepPhase::Particles);
		const size_t n = Positions.size();
		const float grow = settings.Thickness;
		const float mu = std::max(0.0f, settings.Friction);
		Near->Follow(Positions, Previous);
		for (size_t round = 0; round < 2 * colliders.size(); ++round) {
			const size_t ci = round % colliders.size();
			if ((colliders[ci].Mass > 0.0f) != (round >= colliders.size())) continue;
			if (ClothHeld && colliders[ci].Mass <= 0.0f) continue;
			const Collider &collider = colliders[ci];
			FrameMath end = Standing(collider, ColliderTurns, ci, to);
			const FrameMath start = Standing(collider, SubstepTurns, ci, from);
			const float friction = collider.Friction >= 0.0f ? collider.Friction : mu;
			const float shoveWeight = ShoveWeight(collider);
			const std::span<const float> rubbed(&Pushes[ci * n], n);
			const detail::NearLists::Place place{end, ColliderShoves[ci], start, SubstepShoves[ci]};
			const std::vector<uint32_t> *near = &Near->Of(ci, collider, place, grow, rubbed).Particles;
			if (near->empty()) continue;
			if (Profile != nullptr) [[unlikely]]
				Profile->Counts.ParticlesTried += near->size();
			auto read = [&] {
				Codes->Around(
					collider,
					place,
					*near,
					Positions,
					Previous,
					HalfBox(collider),
					grow,
					ShapeCodes::Past::Throughout
				);
			};
			read();
			for (size_t at = 0; at < near->size(); ++at) {
				const size_t i = (*near)[at];
				// A held particle stays where its hold puts it, and pushes only
				// a carried shape that meets it.
				const bool pinned = InverseMasses[i] == 0.0f || Weights[i] == 0.0f;
				if (pinned && !(collider.MeetsHeld && shoveWeight > 0.0f)) continue;
				if (i < Collides.size() && !Collides[i]) continue;
				// A path that never comes near the shape is left where it is,
				// unless this pass rubs what the substep pushed.
				if ((*Codes)[uint32_t(i)] != 0 && (!last || Pushes[ci * n + i] == 0.0f)) continue;
				const Vector3 shove = ColliderShoves[ci];
				const glm::quat turned = ColliderTurns[ci];
				const Vector3 a = start.PointToObjectSpace(Previous[i] - SubstepShoves[ci]);
				const Vector3 b = end.PointToObjectSpace(Positions[i] - shove);
				Vector3 surface, normal;
				float depth = 0.0f;
				ClosestLocal(collider.Shape, collider.Size, a, surface, normal, depth);
				Vector3 placed = b;
				// Where the particle must stay outside of: the tangent plane of the
				// shape grown by the thickness, where it touched or entered.
				// Every shape is convex, so that plane's outside is outside the
				// grown shape too, and a particle on the far side of the plane is
				// put back on the side it came from, never pushed through.
				auto keepOutside = [&](const Vector3 &point, const Vector3 &n) {
					const float under = (b - point).Dot(n);
					if (under < 0.0f) placed = b - n * under;
				};
				// Out the nearest way from where it is now, if not clear.
				auto nearestOut = [&]() {
					ClosestLocal(collider.Shape, collider.Size, b, surface, normal, depth);
					if (depth + grow > 0.0f) placed = b + normal * (depth + grow);
				};
				// A path through the thickness alone never reached the shape, so
				// there is nothing to go through. Cloth drawn past a shape moving
				// at under half its speed slides over its skin the nearest way: a
				// tablecloth pulled from under a cup passes beneath its edge
				// (lifting it) instead of catching on the side of its skin. A
				// shape sweeping into slower cloth carries what its skin meets on
				// the side it came from, so a sheet holds a brick narrower than
				// its cells.
				auto skims = [&]() {
					const float own = ParticleLength(Positions[i] - Previous[i]);
					const float shape =
						ParticleLength(end.Position - start.Position + shove - SubstepShoves[ci]);
					return own > 2.0f * shape && Enter(collider.Shape, collider.Size, 0.0f, a, b) < 0.0f;
				};
				if (depth > 0.0f) {
					// Began inside the shape itself (it was placed or jumped
					// there).
					nearestOut();
				} else if (depth + grow >= 0.0f) {
					// Began touching: stays on that side. Resting on a fixed
					// shape counts as held by it.
					if (shoveWeight == 0.0f) Grounds[i] = end.VectorToWorldSpace(normal);
					if (skims()) {
						nearestOut();
					} else
						keepOutside(surface + normal * grow, normal);
				} else {
					const float t = Enter(collider.Shape, collider.Size, grow, a, b);
					if (t < 0.0f || skims()) {
						// Missed by rounding at a grazing touch, or skimmed.
						nearestOut();
					} else {
						// Came in from outside: back onto the plane where it entered,
						// keeping its sliding.
						const Vector3 hit = ParticleLerp(a, b, t);
						ClosestLocal(collider.Shape, collider.Size, hit, surface, normal, depth);
						keepOutside(hit, normal);
					}
				}
				// Untouched this pass: nothing to do, unless this substep pushed
				// it (here or through a link or face) and this pass rubs.
				float &pushes = Pushes[ci * n + i];
				if (placed == b && (!last || pushes == 0.0f)) continue;
				if (Profile != nullptr) [[unlikely]]
					++Profile->Counts.ParticlesMet;
				const Vector3 pushed = placed - b;
				const float push = ParticleLength(pushed);
				const Vector3 n0 = push > 1e-12f ? pushed / push : normal;
				// The push as an impulse: its length over the weight that takes
				// it, the particle's along the push (none into a fixed shape
				// under it) and the shape's. A cup on a tablecloth on a table
				// presses with its own weight though the cloth cannot move.
				// A shape that turns weighs less where the push also turns it.
				Vector3 arm;
				float weight = shoveWeight;
				if (collider.Turns) {
					arm = NearestOn(collider, b + pushed);
					weight = ShapeWeightAt(collider, end, arm, end.VectorToWorldSpace(n0));
				}
				pushes +=
					push / (WeightAgainst(uint32_t(i), shoveWeight, end.VectorToWorldSpace(n0)) + weight);
				// A shape with a mass takes its share of the push the other way,
				// and all of what would press the particle into a fixed shape.
				Vector3 correction = pushed;
				const FrameMath met = end;
				if (shoveWeight > 0.0f) {
					const Vector3 world = end.VectorToWorldSpace(correction);
					const Vector3 held = Held(uint32_t(i), world);
					const float share = ClothHeld ? 0.0f : Weights[i] / (Weights[i] + weight);
					if (collider.Turns)
						PushShape(ci, collider, end, arm, held * -1.0f - (world - held) * (1.0f - share));
					else
						ColliderShoves[ci] = ColliderShoves[ci] - held - (world - held) * (1.0f - share);
					correction = met.VectorToObjectSpace((world - held) * share);
				}
				// Friction once a substep, on the last pass, against everything
				// the shape pushed this substep: rubbing on every pass would
				// hold the cloth several times harder than Coulomb says. Each
				// side moves at most as far as that impulse (`mu d`) moves it,
				// and together they take out at most the slide. A shape with a
				// mass goes first: a particle is held in its sheet far harder
				// than its own mass says, so a cup rides a tablecloth pulled
				// slowly and slides on one yanked.
				if (last && friction > 0.0f) {
					// Cloth held at its stretch limit carries a shape only as far
					// as it goes over the step so far: it works back and forth
					// each substep and presses for part of that, so rubbing with
					// every move of it walks a resting brick along like a shaken
					// tray.
					const Vector3 began =
						ClothHeld ? start.PointToObjectSpace(
										Positions[i] - (Positions[i] - StepStart[i]) / SubstepsDone -
										SubstepShoves[ci]
									)
								  : a;
					const Vector3 motion = b + correction - began;
					const Vector3 slide = motion - n0 * motion.Dot(n0);
					Vector3 carried;
					if (shoveWeight > 0.0f) {
						const float along = ParticleLength(slide);
						if (collider.Turns && along > 1e-12f)
							weight = ShapeWeightAt(collider, met, arm, met.VectorToWorldSpace(slide / along));
						carried = slide - Rub(slide, slide, pushes * weight, friction);
						if (ClothHeld) carried = carried * HELD_GRIP;
						if (collider.Turns)
							PushShape(ci, collider, end, arm, met.VectorToWorldSpace(carried));
						else
							ColliderShoves[ci] = ColliderShoves[ci] + end.VectorToWorldSpace(carried);
					}
					if (!ClothHeld)
						correction = Rub(correction, slide - carried, pushes * Weights[i], friction);
				}
				if (!pinned) Positions[i] = met.PointToWorldSpace(b + correction) + shove;
				if (shoveWeight > 0.0f) NoteGrounded(ci, shove, turned, {uint32_t(i)});
				if (shoveWeight == 0.0f && push > 0.0f) Grounds[i] = met.VectorToWorldSpace(pushed / push);
				Touching[i] = 1;
				Near->Moved(uint32_t(i), Positions[i]);
				// A list made afresh goes on from the particle after this one.
				const uint64_t builds = Near->Builds;
				near = &Near->Of(ci, collider, place, grow, rubbed).Particles;
				if (Near->Builds != builds) at = After(*near, uint32_t(i)) - 1;
				if (Near->Builds != builds || !Codes->Hold(end, ColliderShoves[ci])) read();
			}
		}
	}

	void ParticleSystem::CollideEdges(
		const Settings &settings, std::span<const Collider> colliders, float from, float to
	) {
		// A Stretch link is a thin capsule: where it passes closer to a sphere's
		// centre or a capsule's core than the radius plus the thickness, both
		// ends move out by their weights, the nearer end more. Out means back to
		// the side of the core the link was on when the substep began, so a link
		// pulled across the core is put back, not pushed on through.
		const PhaseTimer timer(Profile, StepPhase::Edges);
		Near->Follow(Positions, Previous);
		for (size_t ci = 0; ci < colliders.size(); ++ci) {
			const Collider &collider = colliders[ci];
			if (collider.Shape == ColliderShape::Plane || (ClothHeld && collider.Mass <= 0.0f)) continue;
			FrameMath end = Standing(collider, ColliderTurns, ci, to);
			const FrameMath start = Standing(collider, SubstepTurns, ci, from);
			const detail::NearLists::Place place{end, ColliderShoves[ci], start, SubstepShoves[ci]};
			const detail::Near *nearby = &Near->Of(ci, collider, place, settings.Thickness, {});
			const std::vector<uint32_t> *near = &nearby->Links;
			if (near->empty()) continue;
			if (Profile != nullptr) [[unlikely]]
				Profile->Counts.LinksTried += near->size();
			if (collider.Shape == ColliderShape::Box) {
				CollideEdgesWithBox(settings, collider, ci, from, to);
				continue;
			}
			const float shoveWeight = ShoveWeight(collider);
			const float reach = collider.Size.X + settings.Thickness;
			const Vector3 top(0, collider.Shape == ColliderShape::Capsule ? collider.Size.Y : 0.0f, 0);
			const Vector3 bottom = top * -1.0f;
			auto read = [&] {
				Codes->Around(
					collider,
					place,
					nearby->Particles,
					Positions,
					Previous,
					HalfBox(collider),
					settings.Thickness,
					ShapeCodes::Past::Now
				);
			};
			read();
			// Each end in the shape's frame, turned when a link first needs it
			// and again when this pass moves it or the shape (a pushed shape
			// moves itself as links act).
			uint32_t pass = NextLocalPass();
			auto local = [&](uint32_t p, const Vector3 &shove) {
				if (LocalPasses[p] != pass) {
					FaceLocal[p] = end.PointToObjectSpace(Positions[p] - shove);
					LocalPasses[p] = pass;
				}
				return FaceLocal[p];
			};
			for (size_t at = 0; at < near->size(); ++at) {
				const uint32_t l = (*near)[at];
				const Link &link = Links[l];
				if (((*Codes)[link.A] & (*Codes)[link.B]) != 0) continue;
				if (link.Torn || link.Kind != LinkKind::Stretch) continue;
				if ((link.A < Collides.size() && !Collides[link.A]) ||
					(link.B < Collides.size() && !Collides[link.B]))
					continue;
				if (Weights[link.A] + Weights[link.B] == 0.0f) continue;
				const Vector3 shove = ColliderShoves[ci];
				const Vector3 a = local(link.A, shove);
				const Vector3 b = local(link.B, shove);
				const auto [s, u] = segments::ClosestBetween({a, b}, {bottom, top});
				// The ends are tested as particles already.
				if (s <= 0.0f || s >= 1.0f) continue;
				const Vector3 offset = ParticleLerp(a, b, s) - ParticleLerp(bottom, top, u);
				if (offset.MagnitudeSquared() >= reach * reach) continue;
				// Only a shape between two particles that both stand clear of it:
				// where an end touches, the particles' own test (with its
				// friction) holds the cloth, and lifting the end here would
				// leave it nothing to rub against.
				auto clear = [&](const Vector3 &end) {
					const float pu = segments::ClosestBetween({end, end}, {bottom, top}).Second;
					return (end - ParticleLerp(bottom, top, pu)).MagnitudeSquared() > reach * reach * 1.0001f;
				};
				if (!clear(a) || !clear(b)) continue;
				// The side the link was on at the substep's start.
				const Vector3 pa = start.PointToObjectSpace(Previous[link.A] - SubstepShoves[ci]);
				const Vector3 pb = start.PointToObjectSpace(Previous[link.B] - SubstepShoves[ci]);
				const auto [ps, pu] = segments::ClosestBetween({pa, pb}, {bottom, top});
				Vector3 side = ParticleLerp(pa, pb, ps) - ParticleLerp(bottom, top, pu);
				float sideLength = ParticleLength(side);
				if (sideLength < 1e-6f) {
					side = offset;
					sideLength = ParticleLength(side);
					if (sideLength < 1e-9f) continue;
				}
				const Vector3 normal = side / sideLength;
				// A chord between two ends resting at the reach dips inside it by
				// its sagitta; only a link deeper than that is pushed, so cloth
				// lying on a bar keeps its particles in contact (and friction).
				const float half = ParticleLength(b - a) * 0.5f;
				const float chord = std::sqrt(std::max(reach * reach - half * half, 0.0f));
				const float gap = chord - offset.Dot(normal);
				if (gap <= 0.0f) continue;
				if (Profile != nullptr) [[unlikely]]
					++Profile->Counts.LinksMet;
				const Vector3 push = normal * gap;
				const Vector3 out = end.VectorToWorldSpace(normal);
				const float w[2] = {
					WeightAgainst(link.A, shoveWeight, out), WeightAgainst(link.B, shoveWeight, out)
				};
				const float along[2] = {1.0f - s, s};
				const ContactShares split = ShareContact(w, along, shoveWeight);
				Positions[link.A] = end.PointToWorldSpace(a + push * split.Moves[0]) + shove;
				Positions[link.B] = end.PointToWorldSpace(b + push * split.Moves[1]) + shove;
				LocalPasses[link.A] = LocalPasses[link.B] = 0;
				if (shoveWeight > 0.0f) pass = NextLocalPass();
				Pushes[ci * Positions.size() + link.A] += gap * split.Pushes[0];
				Pushes[ci * Positions.size() + link.B] += gap * split.Pushes[1];
				const Vector3 before = ColliderShoves[ci];
				ColliderShoves[ci] = ColliderShoves[ci] - end.VectorToWorldSpace(push) * split.Shape;
				NoteGrounded(ci, before, ColliderTurns[ci], {link.A, link.B});
				Touching[link.A] = Touching[link.B] = 1;
				Codes->Moved(link.A);
				Codes->Moved(link.B);
				Near->Moved(link.A, Positions[link.A]);
				Near->Moved(link.B, Positions[link.B]);
				const uint64_t builds = Near->Builds;
				nearby = &Near->Of(ci, collider, place, settings.Thickness, {});
				near = &nearby->Links;
				if (Near->Builds != builds) at = After(*near, l) - 1;
				if (Near->Builds != builds || !Codes->Hold(end, ColliderShoves[ci])) read();
			}
		}
	}

	void ParticleSystem::CollideEdgesWithBox(
		const Settings &settings, const Collider &collider, size_t index, float from, float to
	) {
		// A box smaller than the particle spacing (a brick) slips between two
		// particles; the link between them is held off it instead. Distance
		// to a convex box is convex along a line, so the link's nearest point
		// is searched for, several links at a time; out is back to the side of
		// the box the link was on when the substep began.
		FrameMath end = Standing(collider, ColliderTurns, index, to);
		const FrameMath start = Standing(collider, SubstepTurns, index, from);
		const Vector3 &h = collider.Size;
		const float reach = settings.Thickness;
		const float size = std::max({std::abs(h.X), std::abs(h.Y), std::abs(h.Z)}) + std::abs(reach);
		// Each end in the box's frame, turned once a pass and again when this
		// pass moves it or the box (a pushed box moves itself as links act).
		const float shoveWeight = ShoveWeight(collider);
		uint32_t pass = NextLocalPass();
		auto local = [&](uint32_t p, const Vector3 &shove) {
			if (LocalPasses[p] != pass) {
				FaceLocal[p] = end.PointToObjectSpace(Positions[p] - shove);
				LocalPasses[p] = pass;
			}
			return FaceLocal[p];
		};
		// Links that need the search are taken a batch at a time and then acted
		// on in order. Where one moves anything, the links after it start
		// afresh from where it left things, in a batch of one that grows again
		// as nothing moves, so every link is met as if taken one by one.
		LinkSearch search;
		std::array<size_t, LinkSearch::LANES> lanes{};
		size_t most = LinkSearch::LANES;
		const detail::NearLists::Place place{end, ColliderShoves[index], start, SubstepShoves[index]};
		const detail::Near *nearby = &Near->Of(index, collider, place, reach, {});
		const std::vector<uint32_t> *near = &nearby->Links;
		auto read = [&] {
			Codes->Around(
				collider,
				place,
				nearby->Particles,
				Positions,
				Previous,
				HalfBox(collider),
				reach,
				ShapeCodes::Past::Now
			);
		};
		read();
		for (size_t next = 0; next < near->size();) {
			const Vector3 shove = ColliderShoves[index];
			search.Clear();
			for (; next < near->size() && search.Count() < most; ++next) {
				const Link &link = Links[(*near)[next]];
				if (((*Codes)[link.A] & (*Codes)[link.B]) != 0) continue;
				if (link.Torn || link.Kind != LinkKind::Stretch) continue;
				if (Weights[link.A] + Weights[link.B] == 0.0f) continue;
				const Vector3 a = local(link.A, shove);
				const Vector3 b = local(link.B, shove);
				// The two tests that follow the search are tried on the floor
				// first: it is cheaper than the search and settles most links.
				const float floor = BoxDistanceFloor(h, size, a, b);
				if (floor >= reach || LevelBeyond(h, reach, a, b)) continue;
				// Where an end touches about as deep as the link does anywhere
				// (a link lying along a face), the particles' own test holds it.
				// A link bent round an edge dips deeper than its ends and is
				// held off here, or a fast brick slips between particles caught
				// on its sides.
				const float nearer = std::min(BoxDistance(h, a), BoxDistance(h, b));
				if (nearer <= reach && nearer <= floor + reach * 0.25f) continue;
				lanes[search.Count()] = next;
				search.Add(a, b);
			}
			search.Run(h);
			most = std::min(most * 2, LinkSearch::LANES);
			for (size_t lane = 0; lane < search.Count(); ++lane) {
				const float s = search.At[lane], inner = search.Distance[lane];
				if (inner >= reach || s <= 0.0f || s >= 1.0f) continue;
				const uint32_t l = (*near)[lanes[lane]];
				const Link &link = Links[l];
				const Vector3 a = local(link.A, shove);
				const Vector3 b = local(link.B, shove);
				const float nearer = std::min(BoxDistance(h, a), BoxDistance(h, b));
				if (nearer <= reach && nearer <= inner + reach * 0.25f) continue;
				const Vector3 point = ParticleLerp(a, b, s);
				// The side the link was on at the substep's start.
				const Vector3 pa = start.PointToObjectSpace(Previous[link.A] - SubstepShoves[index]);
				const Vector3 pb = start.PointToObjectSpace(Previous[link.B] - SubstepShoves[index]);
				Vector3 surface, normal;
				float depth = 0.0f;
				ClosestLocal(
					collider.Shape, h, ParticleLerp(pa, pb, NearestAlong(h, pa, pb)), surface, normal, depth
				);
				if (depth > 0.0f) ClosestLocal(collider.Shape, h, point, surface, normal, depth);
				const float gap = reach - (point - surface).Dot(normal);
				if (gap <= 0.0f) continue;
				if (Profile != nullptr) [[unlikely]]
					++Profile->Counts.LinksMet;
				const Vector3 push = normal * gap;
				const Vector3 out = end.VectorToWorldSpace(normal);
				const float w[2] = {
					WeightAgainst(link.A, shoveWeight, out), WeightAgainst(link.B, shoveWeight, out)
				};
				const float along[2] = {1.0f - s, s};
				const Vector3 arm = collider.Turns ? NearestOn(collider, point) : Vector3();
				const ContactShares split = ShareContact(
					w, along, collider.Turns ? ShapeWeightAt(collider, end, arm, out) : shoveWeight
				);
				Positions[link.A] = end.PointToWorldSpace(a + push * split.Moves[0]) + shove;
				Positions[link.B] = end.PointToWorldSpace(b + push * split.Moves[1]) + shove;
				LocalPasses[link.A] = LocalPasses[link.B] = 0;
				if (shoveWeight > 0.0f) pass = NextLocalPass();
				Pushes[index * Positions.size() + link.A] += gap * split.Pushes[0];
				Pushes[index * Positions.size() + link.B] += gap * split.Pushes[1];
				const Vector3 before = ColliderShoves[index];
				const glm::quat turnedBefore = ColliderTurns[index];
				if (collider.Turns)
					PushShape(index, collider, end, arm, out * (-gap * split.Shape));
				else
					ColliderShoves[index] =
						ColliderShoves[index] - end.VectorToWorldSpace(push) * split.Shape;
				NoteGrounded(index, before, turnedBefore, {link.A, link.B});
				Touching[link.A] = Touching[link.B] = 1;
				Codes->Moved(link.A);
				Codes->Moved(link.B);
				Near->Moved(link.A, Positions[link.A]);
				Near->Moved(link.B, Positions[link.B]);
				// The rest of the batch, and what it passed over, again.
				next = lanes[lane] + 1;
				const uint64_t builds = Near->Builds;
				nearby = &Near->Of(index, collider, place, reach, {});
				near = &nearby->Links;
				if (Near->Builds != builds) next = After(*near, l);
				if (Near->Builds != builds || !Codes->Hold(end, ColliderShoves[index])) read();
				most = 1;
				break;
			}
		}
	}

	void ParticleSystem::CollideFaces(
		const Settings &settings, std::span<const Collider> colliders, float from, float to
	) {
		// Points of each shape (a sphere's centre, a capsule's core, a box's
		// corners, edge middles, face middles and centre) are kept off each
		// face, on the side of it they were on when the substep began, by the
		// thickness plus their own radius. The face's corners move by their
		// weights at the nearest point, so a shape smaller than a cell meets
		// the cloth there instead of passing through the hole between links.
		if (Faces.empty()) return;
		const PhaseTimer timer(Profile, StepPhase::Faces);
		const float reach = settings.Thickness;
		Near->Follow(Positions, Previous);
		for (size_t ci = 0; ci < colliders.size(); ++ci) {
			const Collider &collider = colliders[ci];
			if (collider.Shape == ColliderShape::Plane || (ClothHeld && collider.Mass <= 0.0f)) continue;
			const float shoveWeight = ShoveWeight(collider);
			FrameMath end = Standing(collider, ColliderTurns, ci, to);
			const FrameMath start = Standing(collider, SubstepTurns, ci, from);
			const detail::NearLists::Place place{end, ColliderShoves[ci], start, SubstepShoves[ci]};
			const detail::Near *lists = &Near->Of(ci, collider, place, reach, {});
			const std::vector<uint32_t> *nearby = &lists->Faces;
			if (nearby->empty()) continue;
			if (Profile != nullptr) [[unlikely]]
				Profile->Counts.FacesTried += nearby->size();
			std::array<std::pair<Vector3, float>, 27> every;
			size_t count = 0;
			const Vector3 &h = collider.Size;
			float bound = 0.0f;
			if (collider.Shape == ColliderShape::Sphere) {
				every[count++] = {Vector3(), h.X};
				bound = h.X;
			} else if (collider.Shape == ColliderShape::Capsule) {
				for (int k = -2; k <= 2; ++k)
					every[count++] = {Vector3(0, h.Y * float(k) / 2.0f, 0), h.X};
				bound = h.X + h.Y;
			} else {
				for (int x = -1; x <= 1; ++x)
					for (int y = -1; y <= 1; ++y)
						for (int z = -1; z <= 1; ++z)
							every[count++] = {Vector3(h.X * float(x), h.Y * float(y), h.Z * float(z)), 0.0f};
				bound = ParticleLength(h);
			}
			const std::span<const std::pair<Vector3, float>> points(every.data(), count);
			// How far the points reach from the shape's centre on each axis,
			// and the widest of them.
			Vector3 extent;
			float widest = 0.0f;
			for (const auto &[point, radius] : points) {
				widest = std::max(widest, radius);
				extent = Vector3(
					std::max(extent.X, std::abs(point.X)),
					std::max(extent.Y, std::abs(point.Y)),
					std::max(extent.Z, std::abs(point.Z))
				);
			}
			// Each particle in the shape's frame, turned when a face first
			// needs it and kept as faces move it. A shape that is pushed moves
			// itself as faces act, so it is met afresh after each face that
			// moves it.
			const bool cache = shoveWeight == 0.0f;
			const Vector3 *grid = collider.Shape == ColliderShape::Box ? &h : nullptr;
			// A face past the box round the points, by as far as it may have
			// crossed one, is clear of them all.
			auto read = [&] {
				Codes->Around(
					collider,
					place,
					lists->Particles,
					Positions,
					Previous,
					extent,
					widest + reach,
					ShapeCodes::Past::Crossing
				);
			};
			read();
			const core::Four corner = core::Four::From(extent.X, extent.Y, extent.Z, 0.0f);
			uint32_t localPass = NextLocalPass();
			auto local = [&](uint32_t p, const Vector3 &shove) {
				if (LocalPasses[p] != localPass) {
					FaceLocal[p] = end.PointToObjectSpace(Positions[p] - shove);
					LocalPasses[p] = localPass;
				}
				return FaceLocal[p];
			};
			for (size_t at = 0; at < nearby->size(); ++at) {
				const uint32_t f = (*nearby)[at];
				const uint32_t i = Faces[f][0], j = Faces[f][1], k = Faces[f][2];
				if (((*Codes)[i] & (*Codes)[j] & (*Codes)[k]) != 0) continue;
				if (grid && !Codes->NearGrid(i, j, k, corner)) continue;
				if (!FaceWhole.empty() && !FaceWhole[f]) continue;
				if (Weights[i] + Weights[j] + Weights[k] == 0.0f) continue;
				if (i < Collides.size() && (!Collides[i] || !Collides[j] || !Collides[k])) continue;
				const Vector3 shove = ColliderShoves[ci];
				const Vector3 p[3] = {local(i, shove), local(j, shove), local(k, shove)};
				// Far from the shape: nothing to do.
				const Vector3 centre = (p[0] + p[1] + p[2]) / 3.0f;
				const float span = std::max(
					{ParticleLength(p[0] - centre),
					 ParticleLength(p[1] - centre),
					 ParticleLength(p[2] - centre)}
				);
				if (ParticleLength(centre) > bound + span + reach) continue;
				Vector3 normal = (p[1] - p[0]).Cross(p[2] - p[0]);
				const float area = ParticleLength(normal);
				if (area < 1e-12f) continue;
				normal = normal / area;
				auto began = [&](uint32_t v) {
					return start.PointToObjectSpace(Previous[v] - SubstepShoves[ci]);
				};
				const Vector3 q[3] = {began(i), began(j), began(k)};
				const Vector3 was = (q[1] - q[0]).Cross(q[2] - q[0]);
				// Most faces near the shape are clear of all of it, or have
				// none of its points over them.
				uint32_t near = FacePoints(p, q, area, extent, points, grid, widest + reach);
				if (near == 0) continue;
				// The face's own share of each point's place in it.
				const Vector3 v0 = p[1] - p[0], v1 = p[2] - p[0];
				const float d00 = v0.Dot(v0), d01 = v0.Dot(v1), d11 = v1.Dot(v1);
				const float spread = d00 * d11 - d01 * d01;
				if (std::abs(spread) < 1e-18f) continue;
				const PrismTest prism(p[0], v0, v1, d00, d01, d11, spread, extent);
				if (prism.Misses()) continue;
				float moved = 0.0f;
				for (int c = 0; c < 3; ++c)
					moved = std::max(moved, (p[c] - q[c]).MagnitudeSquared());
				const float crossing = FaceCrossing(std::sqrt(moved));
				near &= prism.Inside(points, grid);
				if (near == 0) continue;
				for (size_t pi = 0; pi < points.size(); ++pi) {
					// Points too far to act are passed over.
					if (!(near >> pi & 1u)) continue;
					const auto &[point, radius] = points[pi];
					const float height = (point - p[0]).Dot(normal);
					const float wanted = radius + reach;
					// The side the point was on, by the face as it was. A point
					// now on the other side, as far as the face's motion could
					// have taken it, crossed the face in this substep and goes
					// back.
					float side = (point - q[0]).Dot(was);
					if (std::abs(side) < 1e-12f) side = height;
					const float sign = side >= 0.0f ? 1.0f : -1.0f;
					if (height * sign >= wanted || height * sign < -crossing) continue;
					// Inside the face's prism only: its edges and corners are the
					// links' and particles' own tests.
					const Vector3 v2 = point - p[0];
					const float d20 = v2.Dot(v0), d21 = v2.Dot(v1);
					const float v = (d11 * d20 - d01 * d21) / spread, u = (d00 * d21 - d01 * d20) / spread;
					const Vector3 weights(1.0f - v - u, v, u);
					if (weights.X <= 0.0f || weights.Y <= 0.0f || weights.Z <= 0.0f) continue;
					// The face must sit `wanted` below the point on that side.
					const float gap = wanted - height * sign;
					if (gap <= 0.0f) continue;
					const float b[3] = {weights.X, weights.Y, weights.Z};
					const Vector3 out = end.VectorToWorldSpace(normal * -sign);
					const float w[3] = {
						WeightAgainst(i, shoveWeight, out),
						WeightAgainst(j, shoveWeight, out),
						WeightAgainst(k, shoveWeight, out)
					};
					const ContactShares split = ShareContact(
						w, b, collider.Turns ? ShapeWeightAt(collider, end, point, out) : shoveWeight
					);
					if (split.Moves[0] + split.Moves[1] + split.Moves[2] + split.Shape <= 0.0f) continue;
					if (Profile != nullptr) [[unlikely]]
						++Profile->Counts.FacesMet;
					const uint32_t ids[3] = {i, j, k};
					for (int c = 0; c < 3; ++c) {
						const Vector3 placed = p[c] - normal * (sign * gap * split.Moves[c]);
						Positions[ids[c]] = end.PointToWorldSpace(placed) + shove;
						Codes->Moved(ids[c]);
						Near->Moved(ids[c], Positions[ids[c]]);
						if (cache) {
							FaceLocal[ids[c]] = end.PointToObjectSpace(Positions[ids[c]] - shove);
							LocalPasses[ids[c]] = localPass;
						}
						Pushes[ci * Positions.size() + ids[c]] += gap * split.Pushes[c];
						Touching[ids[c]] = 1;
					}
					const Vector3 before = ColliderShoves[ci];
					const glm::quat turnedBefore = ColliderTurns[ci];
					if (collider.Turns)
						PushShape(ci, collider, end, point, out * (-gap * split.Shape));
					else
						ColliderShoves[ci] =
							ColliderShoves[ci] + end.VectorToWorldSpace(normal) * (sign * gap * split.Shape);
					NoteGrounded(ci, before, turnedBefore, {i, j, k});
					if (!cache) localPass = NextLocalPass();
					const uint64_t builds = Near->Builds;
					lists = &Near->Of(ci, collider, place, reach, {});
					nearby = &lists->Faces;
					if (Near->Builds != builds) at = After(*nearby, f) - 1;
					if (Near->Builds != builds || !Codes->Hold(end, ColliderShoves[ci])) read();
					break;
				}
			}
		}
	}

	void ParticleSystem::CollideSelf(float thickness, float friction) {
		const size_t n = Positions.size();
		if (n < 2 || !(thickness > 0.0f)) return;
		const PhaseTimer timer(Profile, StepPhase::Self);

		const float minimum = thickness * 2.0f;
		if (!Grid) Grid = std::make_unique<detail::SelfGrid>();
		// The links hold for the step.
		if (!GridFollows) Grid->Follow(*this);
		GridFollows = true;
		const uint64_t tried = Grid->Tried;
		Grid->Sort(Positions, minimum);

		const float mu = std::max(0.0f, friction);
		// Past this squared distance a pair is surely at least `minimum` apart.
		const float reject = minimum * minimum * 1.001f;
		// A dropped particle is out of the cloth, not an immovable obstacle,
		// and a sleeping one is out until a step finds a piece near it.
		const bool dropped = !Dropped.empty(), asleep = Sleeping;
		for (uint32_t i = 0; i < n; ++i) {
			if ((dropped && Dropped[i]) || (asleep && Asleep[i])) [[unlikely]]
				continue;
			Grid->Each(i, Positions, reject, [&](uint32_t j) {
				const Vector3 d = Positions[j] - Positions[i];
				if ((dropped && Dropped[j]) || (asleep && Asleep[j])) [[unlikely]]
					return false;
				if (Grid->Linked(i, j)) return false;
				// Pairs built close together are a surface's own neighbours
				// while one piece holds them; two pieces meet wherever they
				// were built (cloth-pieces.md PS6).
				if (ParticleLength(RestPositions[j] - RestPositions[i]) < minimum &&
					(Pieces.empty() || Pieces[i] == Pieces[j]))
					return false;
				const float wi = Weights[i], wj = Weights[j];
				if (wi + wj == 0.0f) return false;
				const float distance = ParticleLength(d);
				if (distance >= minimum || distance < 1e-9f) return false;
				if (Profile != nullptr) [[unlikely]]
					++Profile->Counts.PairsMet;
				const Vector3 normal = d / distance;
				const float overlap = minimum - distance;
				const Vector3 correction = normal * (overlap / (wi + wj));
				Positions[i] = Positions[i] - correction * wi;
				Positions[j] = Positions[j] + correction * wj;
				// Overlap they already had when the substep began is
				// put right without becoming speed.
				const float before = minimum - ParticleLength(Previous[j] - Previous[i]);
				if (before > 0.0f) {
					const Vector3 carried = normal * (std::min(before, overlap) / (wi + wj));
					Previous[i] = Previous[i] - carried * wi;
					Previous[j] = Previous[j] + carried * wj;
				}
				// Friction on their relative slide.
				const Vector3 relative = (Positions[j] - Previous[j]) - (Positions[i] - Previous[i]);
				const Vector3 slide = relative - normal * relative.Dot(normal);
				const float length = ParticleLength(slide);
				if (length > 1e-12f && mu > 0.0f) {
					const Vector3 hold = slide * (std::min(mu * overlap / length, 1.0f) / (wi + wj));
					Positions[i] = Positions[i] + hold * wi;
					Positions[j] = Positions[j] - hold * wj;
				}
				Grid->Moved(i, Positions[i]);
				Grid->Moved(j, Positions[j]);
				return true;
			});
		}
		if (Profile != nullptr) [[unlikely]]
			Profile->Counts.PairsTried += Grid->Tried - tried;
	}

}
