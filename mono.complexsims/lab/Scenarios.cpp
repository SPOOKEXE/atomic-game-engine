// See `Scenarios.hpp`.

#include "Scenarios.hpp"

#include <algorithm>
#include <cmath>

namespace complexsims {

	namespace {
		constexpr float QUARTER_TURN = 1.5707963f;
		// How high the trampoline is held.
		constexpr float TRAMPOLINE = 15.0f;

		// An anchored box, the engine's `block` in ThrowIntoNet.
		int AddBlock(RigidWorld &world, const Vector3 &at, const Vector3 &size, bool collide) {
			Body body;
			body.Shape = BodyShape::Box;
			body.Half = size * 0.5f;
			body.Position = at;
			body.Anchored = true;
			body.Collides = collide;
			world.Bodies.push_back(body);
			return int(world.Bodies.size()) - 1;
		}

		// A free ball of `size` studs across, mass 1 unless told.
		int AddBall(
			RigidWorld &world, const Vector3 &at, float size, const Vector3 &velocity, float mass = 1.0f
		) {
			Body body;
			body.Shape = BodyShape::Sphere;
			body.Half = Vector3(size, size, size) * 0.5f;
			body.Position = at;
			body.Velocity = velocity;
			body.Mass = mass;
			world.Bodies.push_back(body);
			return int(world.Bodies.size()) - 1;
		}

		// A free body's kinetic energy, spin included, and its potential in
		// `gravity`.
		double BodyEnergy(const Body &body, const Vector3 &gravity) {
			const double m = double(body.Mass);
			double e = 0.5 * m * double(body.Velocity.MagnitudeSquared());
			const Vector3 inverse = body.InverseInertia();
			if (inverse.X > 0.0f && inverse.Y > 0.0f && inverse.Z > 0.0f) {
				const Vector3 w = body.Frame().VectorToObjectSpace(body.AngularVelocity);
				e += 0.5 * (double(w.X) * double(w.X) / double(inverse.X) +
							double(w.Y) * double(w.Y) / double(inverse.Y) +
							double(w.Z) * double(w.Z) / double(inverse.Z));
			}
			return e - m * double(gravity.Dot(body.Position));
		}

		// Every free body's energy in the world's gravity.
		double BodiesEnergy(const RigidWorld &world) {
			double e = 0.0;
			for (const Body &body : world.Bodies)
				if (!body.Anchored) e += BodyEnergy(body, world.Gravity);
			return e;
		}

		// The options' overrides on top of a scenario's group and lattice.
		void Override(Cloth &cloth, const Options &o) {
			ClothSettings &s = cloth.Settings;
			LatticeSpec &l = cloth.Lattice;
			if (o.Closed.value_or(false)) {
				s.Damping = 1.0f;
				s.WindDrag = 0.0f;
				s.Friction = 0.0f;
			}
			if (o.Damping) s.Damping = *o.Damping;
			if (o.WindDrag) s.WindDrag = *o.WindDrag;
			if (o.Friction) s.Friction = *o.Friction;
			if (o.Bounciness) s.Bounciness = *o.Bounciness;
			if (o.ContactBounce) s.ContactBounce = *o.ContactBounce;
			if (o.RestSpeed) s.RestSpeed = *o.RestSpeed;
			if (o.Substeps) s.Substeps = *o.Substeps;
			if (o.Iterations) s.Iterations = *o.Iterations;
			if (o.Thickness) s.Thickness = *o.Thickness;
			if (o.Elasticity) l.Elasticity = *o.Elasticity;
			if (o.TearStretch) l.TearStretch = *o.TearStretch;
			if (o.NetMass) l.Mass = *o.NetMass;
			if (o.Mode) l.Mode = *o.Mode;
			if (o.Strength) l.StretchStrength = *o.Strength;
			if (o.MaxStretch) l.MaxStretch = *o.MaxStretch;
			if (o.CapKnee) l.CapKnee = *o.CapKnee;
			if (o.CapRatio) l.CapRatio = *o.CapRatio;
			if (o.SpringDamping) l.SpringDamping = *o.SpringDamping;
			s.Solver = o.Solver;
			s.StretchLimit = o.StretchLimit;
			s.Tethers = o.Tethers;
			s.CarryPushed = o.Coupling == Coupling::Carried;
			cloth.Metered = o.Metered;
		}

		// ThrowIntoNet (deform/tests/ClothSystem.cpp at the copied commit):
		// ClothBench's net, 8 by 6 studs of 32 by 24 particles, held by its
		// left and right edges on two posts and its top on a bar, over a floor,
		// pushing what it meets. After half a second a 1.6 stud ball of mass 1
		// is thrown at it along -z from 1.6 studs in front, for 2 seconds.
		// `fling` is P14's sheet instead: Spring, strength 1, mass 1, no spring
		// damping, closed, weightless, no floor, held on four sides.
		void BuildNet(Scene &scene, const Options &o, bool fling) {
			const bool weightless = o.Weightless.value_or(fling);
			const bool floor = o.Floor.value_or(!fling);
			const bool below = o.HeldBelow.value_or(fling);
			Options with = o;
			if (!with.Closed) with.Closed = fling;
			if (fling) {
				if (!with.Mode) with.Mode = StretchMode::Spring;
				if (!with.Strength) with.Strength = 1.0f;
				if (!with.SpringDamping) with.SpringDamping = 0.0f;
				if (!with.NetMass) with.NetMass = 1.0f;
			}
			RigidWorld &world = scene.World;
			if (weightless) world.Gravity = Vector3();
			if (floor) {
				AddBlock(world, {0, -4.5f, 0}, {40, 1, 40}, true);
				// Port: the floor is a box the cloth meets and also the toy
				// world's ground plane at its top, which is all the ball meets.
				world.Ground = -4.0f;
			}
			const int left = AddBlock(world, {-4.25f, -0.25f, 0}, {0.5f, 7.5f, 0.5f}, true);
			const int right = AddBlock(world, {4.25f, -0.25f, 0}, {0.5f, 7.5f, 0.5f}, true);
			const int bar = AddBlock(world, {0, 3.25f, 0}, {9, 0.3f, 0.3f}, false);
			Cloth &net = scene.Net;
			net.Settings.EdgeCollision = true;
			net.Settings.PushParts = true;
			net.Settings.Substeps = 12;
			net.Settings.Iterations = 4;
			net.Settings.Thickness = 0.05f;
			if (weightless) net.Settings.Gravity = Vector3();
			net.Lattice.Columns = 32;
			net.Lattice.Rows = 24;
			net.Lattice.Width = 8;
			net.Lattice.Height = 6;
			net.Lattice.Elasticity = 0.15f;
			net.Lattice.Rigidity = 0.02f;
			Override(net, with);
			net.Anchors.push_back({left, AnchorRegion::Edge, deform::LatticeEdge::Left});
			net.Anchors.push_back({right, AnchorRegion::Edge, deform::LatticeEdge::Right});
			net.Anchors.push_back({bar, AnchorRegion::Edge, deform::LatticeEdge::Top});
			if (below) {
				const int under = AddBlock(world, {0, -3.25f, 0}, {9, 0.3f, 0.3f}, false);
				net.Anchors.push_back({under, AnchorRegion::Edge, deform::LatticeEdge::Bottom});
			}
			net.Build(world);
			const float speed = o.Speed.value_or(15.0f);
			scene.Result.Speed = speed;
			scene.Scale = 0.5 * double(speed) * double(speed);
			scene.ScaleName = "the ball's kinetic energy as thrown";
			const int settle = o.Rate / 2;
			scene.SplitFrom = settle;
			scene.Ticks = settle + 2 * o.Rate;
			// A ball made this tick has no frame from the last, so it is not
			// swept: one that covers more than its gap in its first tick (40
			// studs/s at 30 ticks from 1.6) starts that step inside the net.
			const float spawn = o.Spawn.value_or(1.6f);
			scene.Script = [settle, speed, spawn](Scene &s) {
				if (s.Tick == settle) s.Ball = AddBall(s.World, {0, 0, spawn}, 1.6f, {0, 0, -speed});
			};
		}

		// A soft Spring sheet 10 studs square of 30 by 30 particles held on
		// its four edges 15 studs up, with weight: the trampoline's and the
		// ladder's. The ground is at 0.
		void BuildSheet(Scene &scene, const Options &o) {
			RigidWorld &world = scene.World;
			world.Ground = 0.0f;
			Cloth &sheet = scene.Net;
			sheet.Settings.EdgeCollision = true;
			sheet.Settings.PushParts = true;
			sheet.Settings.Substeps = 12;
			sheet.Settings.Iterations = 3;
			sheet.Settings.Thickness = 0.08f;
			sheet.Lattice.Columns = sheet.Lattice.Rows = 30;
			sheet.Lattice.Width = sheet.Lattice.Height = 10;
			sheet.Lattice.Mode = StretchMode::Spring;
			sheet.Lattice.Origin = CFrame(Vector3(0, TRAMPOLINE, 0)) * CFrame::Angles(-QUARTER_TURN, 0, 0);
			Override(sheet, o);
			for (const deform::LatticeEdge edge :
				 {deform::LatticeEdge::Top,
				  deform::LatticeEdge::Bottom,
				  deform::LatticeEdge::Left,
				  deform::LatticeEdge::Right})
				sheet.Anchors.push_back({-1, AnchorRegion::Edge, edge});
			sheet.Build(world);
			scene.Out = Vector3(0, 1, 0);
			scene.Plane = TRAMPOLINE;
		}

		// The sheet above, and a 1.6 stud ball thrown down at it from 3 studs
		// over its middle after a second's settling. It is that high so the
		// ball is caught before the ground: at 5 up a ball at 40 studs/s
		// reached the toy ground, which took its speed.
		void BuildTrampoline(Scene &scene, const Options &o) {
			BuildSheet(scene, o);
			const float speed = o.Speed.value_or(40.0f), mass = o.BallMass.value_or(1.0f);
			scene.Result.Speed = speed;
			scene.Scale = 0.5 * double(mass) * double(speed) * double(speed);
			scene.ScaleName = "the ball's kinetic energy as thrown";
			const int settle = o.Rate;
			scene.SplitFrom = settle;
			scene.Ticks = settle + 3 * o.Rate;
			scene.Script = [settle, speed, mass](Scene &s) {
				if (s.Tick == settle)
					s.Ball = AddBall(s.World, {0, TRAMPOLINE + 3.0f, 0}, 1.6f, {0, -speed, 0}, mass);
			};
		}

		// The weight ladder's rung: the sheet above over a floor the cloth
		// meets too (so a torn scrap lands as in the video, not falls for
		// ever), StretchStrength `LADDER_STRENGTH` and TearStretch
		// `LADDER_TEAR` unless told, and after a second's settling a 1.6 stud
		// ball of `BallMass` let go at rest `LADDER_DROP` studs over the
		// sheet's middle. It runs long enough to fall and bounce twice at the
		// toy world's 9.81.
		void BuildLadder(Scene &scene, const Options &o) {
			Options with = o;
			if (!with.TearStretch) with.TearStretch = LADDER_TEAR;
			if (!with.Strength) with.Strength = LADDER_STRENGTH;
			// Port: the floor is a box the cloth meets, its top the toy world's
			// ground plane at 0, which is all the ball meets.
			AddBlock(scene.World, {0, -0.5f, 0}, {40, 1, 40}, true);
			BuildSheet(scene, with);
			const float mass = o.BallMass.value_or(1.0f);
			const float g = std::max(1e-3f, -scene.World.Gravity.Y);
			const float fall = std::sqrt(2.0f * LADDER_DROP / g);
			scene.Scale = double(mass) * double(g) * double(LADDER_DROP);
			scene.ScaleName = "the ball's drop, m g h";
			const int settle = o.Rate;
			scene.SplitFrom = settle;
			scene.Ticks = settle + int(std::ceil(4.5f * fall * float(o.Rate)));
			const float at = o.DropAt.value_or(0.0f);
			scene.Script = [settle, mass, at](Scene &s) {
				if (s.Tick == settle)
					s.Ball = AddBall(s.World, {0, TRAMPOLINE + LADDER_DROP, at}, 1.6f, {}, mass);
			};
		}

		// A Spring band 4 studs across and 1.6 deep, held by its two short
		// edges 6 studs up. A handle pulls its middle column down over half a
		// second until the band from each edge to it is `Pull` times its rest
		// (3 unless told), a ball of 1 stud is laid in the V at rest touching
		// both arms, and a quarter second later the pouch lets go.
		void BuildSlingshot(Scene &scene, const Options &o) {
			RigidWorld &world = scene.World;
			const float top = 6.0f, pull = std::max(1.0f, o.Pull.value_or(3.0f));
			const float depth = 2.0f * std::sqrt(pull * pull - 1.0f);
			world.Ground = top - depth - 4.0f;
			Body handle;
			handle.Shape = BodyShape::Box;
			handle.Half = Vector3(0.1f, 0.1f, 0.9f);
			handle.Position = Vector3(0, top, 0);
			handle.Anchored = true;
			handle.Collides = false;
			world.Bodies.push_back(handle);
			Cloth &band = scene.Net;
			band.Settings.EdgeCollision = true;
			band.Settings.PushParts = true;
			band.Settings.Substeps = 12;
			band.Settings.Iterations = 4;
			band.Lattice.Columns = 21;
			band.Lattice.Rows = 9;
			band.Lattice.Width = 4;
			band.Lattice.Height = 1.6f;
			band.Lattice.Mode = StretchMode::Spring;
			band.Lattice.Origin = CFrame(Vector3(0, top, 0)) * CFrame::Angles(-QUARTER_TURN, 0, 0);
			Override(band, o);
			band.Anchors.push_back({-1, AnchorRegion::Edge, deform::LatticeEdge::Left});
			band.Anchors.push_back({-1, AnchorRegion::Edge, deform::LatticeEdge::Right});
			for (int row = 0; row < band.Lattice.Rows; ++row) {
				AnchorSpec pouch;
				pouch.Target = 0;
				pouch.Region = AnchorRegion::Point;
				pouch.Column = band.Lattice.Columns / 2;
				pouch.Row = row;
				band.Anchors.push_back(pouch);
			}
			band.Build(world);
			scene.Out = Vector3(0, 1, 0);
			scene.Plane = top;
			const int pulling = o.Rate / 2, laid = pulling, release = pulling + o.Rate / 4;
			scene.Ticks = release + 3 * o.Rate / 2;
			scene.SplitFrom = scene.ReleaseTick = release;
			scene.ScaleName = "the band's elastic energy as the pouch let go";
			// Arms rising `sqrt(pull^2 - 1)` a stud across meet a ball of radius
			// r (and the cloth's thickness) `pull` times that over the V's point.
			const float thickness = band.Settings.Thickness;
			const float seat = pull * (0.5f + thickness) + 0.05f;
			scene.Script = [=](Scene &s) {
				if (s.Tick <= pulling)
					s.World.Bodies[0].Position = Vector3(0, top - depth * float(s.Tick) / float(pulling), 0);
				if (s.Tick == laid) s.Ball = AddBall(s.World, {0, top - depth + seat, 0}, 1.0f, {});
				if (s.Tick == release)
					for (size_t k = s.Net.Anchors.size(); k-- > 2;)
						s.Net.Release(k);
			};
		}

		// The engine's net tear case: the catch net, not pushing, with
		// TearStretch 1.35, and an anchored 1.6 stud ball driven through it
		// from 4 studs in front to 6 behind at `Speed` (80) after 10 ticks.
		void BuildTear(Scene &scene, const Options &o) {
			RigidWorld &world = scene.World;
			const int left = AddBlock(world, {-4.25f, -0.25f, 0}, {0.5f, 7.5f, 0.5f}, true);
			const int right = AddBlock(world, {4.25f, -0.25f, 0}, {0.5f, 7.5f, 0.5f}, true);
			const int bar = AddBlock(world, {0, 3.25f, 0}, {9, 0.3f, 0.3f}, false);
			Cloth &net = scene.Net;
			net.Settings.EdgeCollision = true;
			net.Settings.Substeps = 12;
			net.Settings.Iterations = 4;
			net.Settings.Thickness = 0.05f;
			net.Lattice.Columns = 32;
			net.Lattice.Rows = 24;
			net.Lattice.Width = 8;
			net.Lattice.Height = 6;
			net.Lattice.TearStretch = 1.35f;
			net.Lattice.Elasticity = 0.15f;
			net.Lattice.Rigidity = 0.02f;
			Override(net, o);
			net.Anchors.push_back({left, AnchorRegion::Edge, deform::LatticeEdge::Left});
			net.Anchors.push_back({right, AnchorRegion::Edge, deform::LatticeEdge::Right});
			net.Anchors.push_back({bar, AnchorRegion::Edge, deform::LatticeEdge::Top});
			net.Build(world);
			Body ball;
			ball.Half = Vector3(0.8f, 0.8f, 0.8f);
			ball.Position = Vector3(0, 0, 4);
			ball.Anchored = true;
			world.Bodies.push_back(ball);
			scene.Ball = int(world.Bodies.size()) - 1;
			const float speed = o.Speed.value_or(80.0f);
			scene.Result.Speed = speed;
			const int hang = 10;
			scene.SplitFrom = hang;
			scene.ScaleName = "what the driven ball put in (its steps' remainders, by difference)";
			const int crossing = int(std::ceil(10.0f / (speed / float(o.Rate))));
			scene.Ticks = hang + crossing + o.Rate / 2;
			scene.Script = [hang, speed](Scene &s) {
				Body &driven = s.World.Bodies[size_t(s.Ball)];
				if (s.Tick < hang) return;
				const float z = 4.0f - speed * s.Dt() * float(s.Tick - hang);
				driven.Velocity = z > -6.0f ? Vector3(0, 0, -speed) : Vector3();
				if (z > -6.0f) driven.Position = Vector3(0, 0, z);
			};
		}

		// A free 4 stud sheet of 17 by 17 particles lying flat with no weight
		// and nothing to slow it, hit from above by a ball of 1.6 studs and
		// mass 5 at 10 studs/s: the engine's free sheet probe as a lattice.
		// The ball and sheet should carry the 50 thrown.
		void BuildFree(Scene &scene, const Options &o) {
			RigidWorld &world = scene.World;
			world.Gravity = Vector3();
			Cloth &sheet = scene.Net;
			sheet.Settings.Gravity = Vector3();
			sheet.Settings.PushParts = true;
			sheet.Settings.Substeps = 8;
			sheet.Lattice.Columns = sheet.Lattice.Rows = 17;
			sheet.Lattice.Width = sheet.Lattice.Height = 4;
			sheet.Lattice.Mass = 2.89f;
			sheet.Lattice.Origin = CFrame::Angles(-QUARTER_TURN, 0, 0);
			Options with = o;
			if (!with.Closed) with.Closed = true;
			Override(sheet, with);
			sheet.Build(world);
			const float speed = o.Speed.value_or(10.0f);
			scene.Out = Vector3(0, 1, 0);
			scene.Result.Speed = speed;
			scene.Scale = 0.5 * 5.0 * double(speed) * double(speed);
			scene.ScaleName = "the ball's kinetic energy as thrown";
			scene.Ticks = 60;
			scene.Ball = AddBall(world, {0, 1.0f, 0}, 1.6f, {0, -speed, 0}, 5.0f);
			scene.Result.MomentumStart = Vector3(0, -speed * 5.0f, 0);
			scene.Result.MomentumKnown = true;
		}

		// The engine's held sheet (`HeldSheet`): 16 by 16 particles, 4 studs
		// square, laid flat 10 studs up and held by its top edge, released to
		// swing for 600 ticks with nothing to slow it. Closed: every judged
		// step's remainder should sum to float noise.
		void BuildSwing(Scene &scene, const Options &o) {
			Cloth &sheet = scene.Net;
			sheet.Settings.Damping = 1.0f;
			sheet.Settings.WindDrag = 0.0f;
			sheet.Settings.CollideWithParts = false;
			sheet.Lattice.Columns = sheet.Lattice.Rows = 16;
			sheet.Lattice.Width = sheet.Lattice.Height = 4;
			sheet.Lattice.Elasticity = 0.1f;
			sheet.Lattice.Origin = CFrame(Vector3(0, 10, 0)) * CFrame::Angles(-QUARTER_TURN, 0, 0);
			Override(sheet, o);
			sheet.Anchors.push_back({-1, AnchorRegion::Edge, deform::LatticeEdge::Top});
			sheet.Build(scene.World);
			// Its centre falls half its 4 studs at 196.2 with a mass of 1.
			scene.Scale = 1.0 * 196.2 * 2.0;
			scene.ScaleName = "the sheet's mass x 196.2 x the 2 studs its centre can fall";
			scene.Ticks = 600;
		}
	}

	const std::vector<std::string> &ScenarioNames() {
		static const std::vector<std::string> names{
			"catch", "fling", "trampoline", "ladder", "slingshot", "tear", "free", "swing"
		};
		return names;
	}

	const std::vector<float> &LadderMasses() {
		static const std::vector<float> masses{0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f};
		return masses;
	}

	Scene MakeScene(const Options &options) {
		Scene scene;
		scene.Opt = options;
		scene.Opt.Rate = std::max(1, options.Rate);
		const std::string &name = options.Scenario;
		scene.Name = name;
		if (name == "fling")
			BuildNet(scene, scene.Opt, true);
		else if (name == "trampoline")
			BuildTrampoline(scene, scene.Opt);
		else if (name == "ladder")
			BuildLadder(scene, scene.Opt);
		else if (name == "slingshot")
			BuildSlingshot(scene, scene.Opt);
		else if (name == "tear")
			BuildTear(scene, scene.Opt);
		else if (name == "free")
			BuildFree(scene, scene.Opt);
		else if (name == "swing")
			BuildSwing(scene, scene.Opt);
		else {
			scene.Name = "catch";
			BuildNet(scene, scene.Opt, false);
		}
		if (options.Ticks > 0) scene.Ticks = options.Ticks;
		return scene;
	}

	// Adds one cloth step to the tick's sample, the closed tally and the hit
	// window, as ThrowIntoNet's tick reads `ClothEnergyOf`.
	void Scene::Tally(const ClothStep &step, int stepsPerSecond, Sample &sample) {
		const EnergyIsland &island = step.Energy;
		if (sample.Energy.Metered) {
			EnergyIsland &sum = sample.Energy;
			sum.End = island.End;
			sum.Air += island.Air;
			sum.Damping += island.Damping;
			sum.Springs += island.Springs;
			sum.MaxSpeed += island.MaxSpeed;
			sum.Torn += island.Torn;
			sum.Place += island.Place;
			sum.HardError = std::max(sum.HardError, island.HardError);
			sum.Bodies = std::max(sum.Bodies, island.Bodies);
			sum.Uncounted = sum.Uncounted || island.Uncounted;
			sum.Weighed = sum.Weighed && island.Weighed;
		} else {
			sample.Energy = island;
		}
		if (!island.Metered) return;
		const double r = island.Remainder();
		sample.R += r;
		sample.Judged = sample.Judged && island.Judged();
		++Result.Steps;
		if (island.Judged()) {
			++Result.Judged;
			Result.Made += r;
			Result.MostMade = std::max(Result.MostMade, Result.Made);
			Result.MostStep = std::max(Result.MostStep, r);
		}
		if (Tick >= SplitFrom) {
			Split &split = Result.Energy;
			if (split.Steps == 0) {
				split.From = Tick;
				if (Tick == ReleaseTick) {
					Scale = island.Start.ElasticTotal();
					ReleaseBandPotential = island.Start.ParticlePotential;
				}
			}
			++split.Steps;
			if (island.Judged()) {
				++split.Judged;
				split.R += r;
			} else {
				split.Unjudged += r;
				const EnergyIsland::Why &why = island.Reasons;
				if (why.Written)
					++split.Written;
				else if (why.MovingShape)
					++split.MovingShape;
				else if (why.AnchorWork)
					++split.AnchorWork;
				else if (why.NewSubstep)
					++split.NewSubstep;
				else
					++split.Other;
			}
			split.Air += island.Air;
			split.Damping += island.Damping;
			split.Springs += island.Springs;
			split.MaxSpeed += island.MaxSpeed;
			split.Torn += island.Torn;
			split.Place += island.Place;
		}
		if (island.Bodies == 0 || HitLeft == 0) return;
		const double bodyStart = island.Start.BodyKinetic + island.Start.BodyPotential,
					 bodyEnd = island.End.BodyKinetic + island.End.BodyPotential;
		const bool told = island.End.BodyKinetic != island.Start.BodyKinetic || island.Place != 0.0;
		const double between = LastBodyEnd ? bodyStart - *LastBodyEnd : 0.0;
		sample.Between += between;
		if (HitLeft < 0 && told) {
			HitLeft = stepsPerSecond + 1;
			Result.Hit = true;
			Result.Entry = island.Start.BodyKinetic;
		}
		if (HitLeft > 0) {
			if (HitLeft <= stepsPerSecond) Result.Between += between;
			Result.R += r;
			(told ? Result.ContactR : Result.FreeR) += r;
			Result.Damping += island.Damping;
			Result.Air += island.Air;
			Result.Place += island.Place;
			Result.Springs += island.Springs;
			Result.BallEnd = island.End.BodyKinetic;
			Result.NetEnd = island.End.ParticleKinetic + island.End.ElasticTotal();
			Result.HitJudged = Result.HitJudged && island.Judged();
			--HitLeft;
		}
		LastBodyEnd = bodyEnd;
	}

	void Scene::Measure(Sample &sample) {
		const deform::ParticleSystem &system = Net.System();
		if (Ball >= 0) {
			const Body &ball = World.Bodies[size_t(Ball)];
			sample.HasBall = true;
			sample.BallPosition = ball.Position;
			sample.BallVelocity = ball.Velocity;
		}
		const std::vector<float> &built = Net.BuiltRests();
		for (size_t l = 0; l < system.Links.size(); ++l) {
			const deform::Link &link = system.Links[l];
			if (link.Torn || link.Kind != deform::LinkKind::Stretch || !(link.Rest > 0.0f)) continue;
			const float length = (system.Positions[link.B] - system.Positions[link.A]).Magnitude();
			sample.MaxStretch = std::max(sample.MaxStretch, length / link.Rest);
			if (l < built.size() && built[l] > 0.0f)
				sample.MaxStretchBuilt = std::max(sample.MaxStretchBuilt, length / built[l]);
		}
		TornBefore.resize(system.Links.size(), 0);
		for (size_t l = 0; l < system.Links.size(); ++l) {
			const deform::Link &link = system.Links[l];
			const bool counted = !TornBefore[l] && link.Kind != deform::LinkKind::Tether && link.Rest > 0.0f;
			TornBefore[l] = link.Torn;
			if (!counted) continue;
			const float length = (system.Positions[link.B] - system.Positions[link.A]).Magnitude();
			sample.PeakLink = std::max(sample.PeakLink, length / link.Rest);
		}
		for (const auto &[particle, target] : Net.HeldTargets())
			sample.AnchorDrift =
				std::max(sample.AnchorDrift, (system.Positions[particle] - target).Magnitude());
		sample.Torn = Net.TornLinks();
		std::vector<uint8_t> held(system.Count(), 0);
		for (const auto &[particle, target] : Net.HeldTargets())
			held[particle] = 1;
		for (size_t i = 0; i < system.Count(); ++i) {
			if (system.InverseMasses[i] == 0.0f || held[i]) continue;
			const float m = 1.0f / system.InverseMasses[i];
			const Vector3 v = (system.Positions[i] - system.Previous[i]) / LastSubstep;
			sample.Momentum = sample.Momentum + v * m;
			sample.Kinetic += 0.5 * double(m) * double(v.MagnitudeSquared());
		}
		for (const Body &body : World.Bodies) {
			if (body.Anchored) continue;
			sample.Momentum = sample.Momentum + body.Velocity * body.Mass;
			sample.Kinetic += 0.5 * double(body.Mass) * double(body.Velocity.MagnitudeSquared());
		}

		Summary &r = Result;
		r.MaxStretch = std::max(r.MaxStretch, sample.MaxStretch);
		r.MaxStretchBuilt = std::max(r.MaxStretchBuilt, sample.MaxStretchBuilt);
		if (sample.PeakLink > r.PeakLink) {
			r.PeakLink = sample.PeakLink;
			r.PeakTick = sample.Tick;
		}
		r.AnchorDrift = std::max(r.AnchorDrift, sample.AnchorDrift);
		r.Torn = sample.Torn;
		if (r.FirstTear < 0 && sample.Torn > 0) r.FirstTear = sample.Tick;
		r.MomentumEnd = sample.Momentum;
		if (sample.HasBall) {
			const float along = sample.BallPosition.Dot(Out);
			r.Rebound = std::max(r.Rebound, sample.BallVelocity.Dot(Out));
			r.Depth = std::max(r.Depth, Plane - along);
			float furthest = Plane;
			for (const Vector3 &p : system.Positions)
				furthest = std::min(furthest, p.Dot(Out));
			r.Through = r.Through || along < furthest;
		}
		// The slingshot: the ball's fastest after the pouch let go, with the
		// band and the split as they were then.
		if (ReleaseTick >= 0 && Tick >= ReleaseTick && sample.HasBall) {
			const Body &ball = World.Bodies[size_t(Ball)];
			const double energy = BodyEnergy(ball, Vector3());
			Launch &sling = r.Sling;
			if (energy > sling.Exit) {
				sling.Exit = energy;
				sling.ExitTick = Tick;
				sling.ExitSpeed = ball.Velocity.Magnitude();
				sling.BallRise = double(ball.Position.Y - ReleaseBallHeight);
				sling.BandKinetic = sample.Energy.End.ParticleKinetic;
				sling.BandElastic = sample.Energy.End.ElasticTotal();
				sling.BandRise = sample.Energy.End.ParticlePotential - ReleaseBandPotential;
				sling.ToExit = r.Energy;
			}
		}
	}

	void Scene::Finish() {
		Summary &r = Result;
		// The tear's scale is what its driven ball put in, known at the end.
		if (Scale <= 0.0 && r.Energy.Unjudged > 0.0) Scale = r.Energy.Unjudged;
		r.Energy.ScaleName = ScaleName;
		r.Energy.Scale = Scale;
		r.LimitUsed = Net.LimitUsed();
		if (ReleaseTick >= 0) {
			r.Sling.Release = ReleaseTick;
			r.Sling.Stored = Scale;
			r.Sling.ToExit.Scale = Scale;
			r.Sling.ToExit.ScaleName = ScaleName;
		}
	}

	const Sample &Scene::Advance() {
		if (Script) Script(*this);
		if (Opt.GhostBall && Ball >= 0) World.Bodies[size_t(Ball)].Collides = false;
		if (Tick == ReleaseTick && Ball >= 0) ReleaseBallHeight = World.Bodies[size_t(Ball)].Position.Y;
		Sample sample;
		sample.Tick = Tick;
		sample.Time = float(Tick + 1) * Dt();
		const float dt = Dt();
		// The rigid world's own steps, read off its bodies, for the split.
		auto world = [&](float by) {
			const double before = BodiesEnergy(World);
			World.Step(by);
			if (Tick >= SplitFrom) Result.Energy.Between += BodiesEnergy(World) - before;
		};
		if (Opt.Coupling == Coupling::Subticks) {
			const int n = deform::SubstepsForStep(Net.Settings.Substeps, dt);
			const float each = dt / float(n);
			for (int k = 0; k < n; ++k) {
				world(each);
				const ClothStep step = Net.Step(World, each, 1);
				LastSubstep = each;
				Tally(step, Opt.Rate * n, sample);
			}
		} else {
			world(dt);
			const ClothStep step = Net.Step(World, dt);
			LastSubstep = dt / float(deform::SubstepsForStep(Net.Settings.Substeps, dt));
			Tally(step, Opt.Rate, sample);
		}
		Measure(sample);
		++Tick;
		if (Done()) Finish();
		Samples.push_back(sample);
		return Samples.back();
	}

	Summary Run(const Options &options) {
		Scene scene = MakeScene(options);
		while (!scene.Done())
			scene.Advance();
		return scene.Result;
	}

	FreeSheet FreeSheetProbe(deform::SolverKind solver, int substeps, int iterations, Coupling coupling) {
		using deform::Collider;
		using deform::LinkKind;
		deform::ParticleSystem free;
		const int across = 17;
		for (int r = 0; r < across; ++r)
			for (int c = 0; c < across; ++c)
				free.AddParticle(Vector3(float(c - 8) * 0.25f, 0, float(r - 8) * 0.25f), 100.0f);
		for (int r = 0; r < across; ++r)
			for (int c = 0; c < across; ++c) {
				const uint32_t p = uint32_t(r * across + c);
				if (c + 1 < across) free.Connect(p, p + 1, 1e-3f, LinkKind::Stretch);
				if (r + 1 < across) free.Connect(p, p + uint32_t(across), 1e-3f, LinkKind::Stretch);
			}
		deform::Settings still;
		still.Solver = solver;
		still.Gravity = Vector3();
		still.Damping = 1.0f;
		still.Substeps = substeps;
		still.Iterations = iterations;
		still.CarryPushed = coupling == Coupling::Carried;
		// Substep ticks: one solver substep a step, the ball moved between.
		const int steps = coupling == Coupling::Subticks ? 30 * substeps : 30;
		const float dt = coupling == Coupling::Subticks ? 1.0f / (60.0f * float(substeps)) : 1.0f / 60.0f;
		if (coupling == Coupling::Subticks) still.Substeps = 1;
		const float h = dt / float(still.Substeps);
		Collider thrown;
		thrown.Size = Vector3(0.8f, 0, 0);
		thrown.Frame = CFrame(Vector3(0, 1.0f, 0));
		thrown.Mass = 5.0f;
		Vector3 v(0, -10.0f, 0);
		for (int i = 0; i < steps; ++i) {
			thrown.From = thrown.Frame;
			thrown.Frame = CFrame(thrown.Frame.Position + v * dt);
			free.Step(dt, still, std::span(&thrown, 1));
			v = v + free.ColliderImpulses[0] / thrown.Mass;
			thrown.Frame = CFrame(thrown.Frame.Position + free.ColliderShoves[0]);
		}
		FreeSheet out;
		for (size_t p = 0; p < free.Positions.size(); ++p) {
			const Vector3 u = (free.Positions[p] - free.Previous[p]) * (1.0f / h);
			out.Sheet += double(u.Y) * 0.01;
			out.SheetEnergy += 0.5 * 0.01 * double(u.MagnitudeSquared());
		}
		// Momentum along -y, as the 50 thrown is counted.
		out.Ball = -double(v.Y) * 5.0;
		out.Sheet = -out.Sheet;
		out.BallEnergy = 0.5 * 5.0 * double(v.MagnitudeSquared());
		return out;
	}
}
