// See `Bricks.hpp`.

#include "Bricks.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace complexsims {

	namespace {
		struct Brick {
			int Body = -1;
			int Number = 0;
			float Speed = 0.0f;
			bool Over = false;
			bool Heap = false;
		};
	}

	namespace {
		// The face of `system` cutting deepest into collider `c` as it stands
		// `t` through the step: over each face near it, the least signed
		// distance (along the face's normal, up as built) of the shape's 27
		// points (corners, edge and face middles, centre) lying over that
		// face's footprint. Below 0, the face cuts the shape.
		float WorstFace(
			const deform::ParticleSystem &system, const deform::Collider &collider, size_t c, float t, int &face
		) {
			const std::span<const Vector3> p = system.Positions;
			const Vector3 h = collider.Size;
			Vector3 points[27];
			int n = 0;
			for (int i = -1; i <= 1; ++i)
				for (int j = -1; j <= 1; ++j)
					for (int k = -1; k <= 1; ++k)
						points[n++] = system.LabWorld(collider, c, t, Vector3(h.X * float(i), h.Y * float(j), h.Z * float(k)));
			const Vector3 centre = points[13];
			float worst = 1e9f;
			face = -1;
			for (size_t f = 0; f < system.Faces.size(); ++f) {
				const auto &tri = system.Faces[f];
				const Vector3 x = p[tri[0]], y = p[tri[1]], z = p[tri[2]];
				if ((x - centre).Magnitude() > 3.0f) continue;
				Vector3 normal = (y - x).Cross(z - x);
				const float area = normal.Magnitude();
				if (area < 1e-12f) continue;
				normal = normal / area;
				for (const Vector3 &q : points) {
					const Vector3 pt = q - normal * (q - x).Dot(normal);
					if ((y - x).Cross(pt - x).Dot(normal) < 0 || (z - y).Cross(pt - y).Dot(normal) < 0 ||
						(x - z).Cross(pt - z).Dot(normal) < 0)
						continue;
					const float d = (q - x).Dot(normal);
					if (std::abs(d) > 1.0f) continue;
					if (d < worst) worst = d, face = int(f);
				}
			}
			return worst;
		}
	}

	BrickRun FireBricks(const BrickOptions &o) {
		RigidWorld world;
		world.Ground = 0.0f;
		// The engine case's floor, which the cloth meets too.
		{
			Body floor;
			floor.Shape = BodyShape::Box;
			floor.Half = Vector3(20, 0.5f, 20);
			floor.Position = Vector3(0, -0.5f, 0);
			floor.Anchored = true;
			world.Bodies.push_back(floor);
		}
		Cloth sheet;
		sheet.Metered = false;
		sheet.Settings.EdgeCollision = true;
		sheet.Settings.PushParts = true;
		sheet.Settings.Substeps = o.Substeps;
		sheet.Settings.Iterations = o.Iterations;
		sheet.Settings.Thickness = o.Thickness;
		sheet.Settings.Solver = o.Solver;
		sheet.Settings.Bounciness = o.Bounciness;
		sheet.Settings.CarryPushed = o.Carried;
		sheet.Settings.FastShare = o.FastShare;
		sheet.Settings.ContactBounce = o.ContactBounce;
		sheet.Settings.RestSpeed = o.RestSpeed;
		sheet.Settings.FaceDeepest = o.FaceDeepest;
		sheet.Settings.FaceByCentre = o.FaceByCentre;
		sheet.Settings.FacesLast = o.FacesLast;
		sheet.Lattice.Columns = sheet.Lattice.Rows = 30;
		sheet.Lattice.Width = sheet.Lattice.Height = 10;
		sheet.Lattice.Elasticity = 0.35f;
		sheet.Lattice.Mode = o.Mode;
		sheet.Lattice.StretchStrength = o.Strength;
		sheet.Lattice.Origin = CFrame(Vector3(0, 5, 0)) * CFrame::Angles(-1.5707963f, 0, 0);
		for (const deform::LatticeEdge edge :
			 {deform::LatticeEdge::Top,
			  deform::LatticeEdge::Bottom,
			  deform::LatticeEdge::Left,
			  deform::LatticeEdge::Right})
			sheet.Anchors.push_back({-1, AnchorRegion::Edge, edge});
		sheet.Build(world);

		const float dt = 1.0f / float(o.Rate);
		std::vector<Brick> bricks;
		int made = 0;
		int now = -1;
		// One brick traced: each substep, the particles inside it and the cell
		// its centre lies over or under (signed along the cell's normal, up as
		// built), with that cell's longest side over its rest.
		// The deepest-cutting face after each stage of the traced ticks'
		// substeps (`--stages FROM TO`).
		if (o.Trace && o.Only > 0 && o.StagesTo >= 0)
			sheet.LabSystem().LabStage = [&](const deform::ParticleSystem &system,
											 std::span<const deform::Collider> colliders,
											 const char *stage,
											 float t) {
				if (now < o.StagesFrom || now > o.StagesTo) return;
				for (size_t c = 0; c < colliders.size(); ++c) {
					if (colliders[c].Mass <= 0.0f) continue;
					int face = -1;
					const float worst = WorstFace(system, colliders[c], c, t, face);
					std::printf("        %d at %.3f %-9s worst face %d: %+.4f\n", now, double(t), stage, face, double(worst));
				}
			};
		if (o.Trace && o.Only > 0)
			sheet.AfterSubstep = [&](const deform::ParticleSystem &system,
									 std::span<const deform::Collider> colliders,
									 std::span<const size_t> parts,
									 float to) {
				for (size_t c = 0; c < colliders.size(); ++c) {
					if (bricks.empty() || parts[c] != size_t(bricks.back().Body)) continue;
					const deform::Collider &collider = colliders[c];
					const std::span<const Vector3> p = system.Positions;
					int inside = 0;
					float deepest = 0.0f;
					for (size_t i = 0; i < p.size(); ++i) {
						const Vector3 l = system.LabLocal(collider, c, to, p[i]);
						const float d = std::min(
							{collider.Size.X - std::abs(l.X), collider.Size.Y - std::abs(l.Y), collider.Size.Z - std::abs(l.Z)}
						);
						if (d > 0.0f) ++inside, deepest = std::max(deepest, d);
					}
					// The brick's centre in world space.
					const Vector3 world = collider.Frame.Position + system.ColliderShoves[c] +
										  (collider.From ? (collider.From->Position - collider.Frame.Position) * (1.0f - to)
														 : Vector3());
					float over = 1e9f, stretch = 0.0f;
					int cell = -1;
					for (int r = 0; r + 1 < 30; ++r)
						for (int q = 0; q + 1 < 30; ++q) {
							const Vector3 &a = p[size_t(r * 30 + q)], &b = p[size_t(r * 30 + q + 1)],
										  &cc = p[size_t((r + 1) * 30 + q + 1)], &d = p[size_t((r + 1) * 30 + q)];
							Vector3 n = (cc - a).Cross(d - b);
							const float length = n.Magnitude();
							if (length < 1e-9f) continue;
							n = n / length;
							const float signedDistance = (world - (a + b + cc + d) * 0.25f).Dot(n);
							// Inside either triangle ABC or ACD, projected.
							auto inTriangle = [&](const Vector3 &x, const Vector3 &y, const Vector3 &z) {
								const Vector3 pt = world - n * (world - x).Dot(n);
								const Vector3 n1 = (y - x).Cross(pt - x), n2 = (z - y).Cross(pt - y),
											  n3 = (x - z).Cross(pt - z);
								return (n1.Dot(n) >= 0 && n2.Dot(n) >= 0 && n3.Dot(n) >= 0) ||
									   (n1.Dot(n) <= 0 && n2.Dot(n) <= 0 && n3.Dot(n) <= 0);
							};
							if (!inTriangle(a, b, cc) && !inTriangle(a, cc, d)) continue;
							if (std::abs(signedDistance) > 1.5f) continue;
							if (std::abs(signedDistance) < std::abs(over)) {
								over = signedDistance;
								cell = r * 30 + q;
								const float rest = 10.0f / 29.0f;
								stretch = std::max(
									{(b - a).Magnitude(), (cc - b).Magnitude(), (d - cc).Magnitude(), (a - d).Magnitude()}
								) / rest;
							}
						}
					// The two faces of that cell, against the brick's 27 points
					// (corners, edge and face middles, centre) as CollideFaces
					// keeps them: the points over each face's own footprint,
					// the least and most signed distance along its normal.
					if (cell >= 0) {
						const uint32_t a = uint32_t(cell), b = a + 1, d = a + 30, e = a + 31;
						const uint32_t tri[2][3] = {{a, b, e}, {a, e, d}};
						for (const auto &t : tri) {
							const Vector3 x = p[t[0]], y = p[t[1]], z = p[t[2]];
							Vector3 n = (y - x).Cross(z - x);
							n = n / n.Magnitude();
							int over = 0;
							float least = 1e9f, most = -1e9f;
							const Vector3 h = collider.Size;
							for (int i = -1; i <= 1; ++i)
								for (int j = -1; j <= 1; ++j)
									for (int k = -1; k <= 1; ++k) {
										// The point in world space: undo LabLocal by
										// searching is costly, so build from the
										// frame's axes read off LabLocal.
										const Vector3 o0 = system.LabLocal(collider, c, to, world);
										const Vector3 ox = system.LabLocal(collider, c, to, world + Vector3(1, 0, 0)) - o0;
										const Vector3 oy = system.LabLocal(collider, c, to, world + Vector3(0, 1, 0)) - o0;
										const Vector3 oz = system.LabLocal(collider, c, to, world + Vector3(0, 0, 1)) - o0;
										// Rows of the world-to-local turn: local = R w.
										const Vector3 local(h.X * float(i), h.Y * float(j), h.Z * float(k));
										const Vector3 rel = local - o0;
										const Vector3 w(
											ox.X * rel.X + ox.Y * rel.Y + ox.Z * rel.Z,
											oy.X * rel.X + oy.Y * rel.Y + oy.Z * rel.Z,
											oz.X * rel.X + oz.Y * rel.Y + oz.Z * rel.Z
										);
										const Vector3 q = world + w;
										const Vector3 pt = q - n * (q - x).Dot(n);
										const float s1 = (y - x).Cross(pt - x).Dot(n), s2 = (z - y).Cross(pt - y).Dot(n),
													s3 = (x - z).Cross(pt - z).Dot(n);
										if (!(s1 >= 0 && s2 >= 0 && s3 >= 0)) continue;
										++over;
										const float dist = (q - x).Dot(n);
										least = std::min(least, dist);
										most = std::max(most, dist);
									}
							std::printf(
								"        face (%u %u %u): %d points over it, along its normal %.3f to %.3f\n",
								t[0], t[1], t[2], over, double(least), double(most)
							);
						}
					}
					std::printf(
						"      tick %d at %.3f: centre y %.3f, %d inside (deepest %.3f), cell %d (%d,%d) centre %+.3f along it, "
						"side %.2f x rest\n",
						now,
						double(to),
						double(world.Y),
						inside,
						double(deepest),
						cell,
						cell % 30,
						cell / 30,
						double(over),
						double(stretch)
					);
				}
			};
		auto place = [&](const Vector3 &at, const Vector3 &velocity, float speed, bool heap) {
			Body body;
			body.Shape = BodyShape::Box;
			body.Half = Vector3(0.3f, 0.15f, 0.2f);
			body.Position = at;
			body.Velocity = velocity;
			world.Bodies.push_back(body);
			bricks.push_back({int(world.Bodies.size()) - 1, ++made, speed, false, heap});
		};
		// The engine case's `fire`, the same angles, lifts, aims and speeds.
		auto fire = [&](int k) {
			const float angle = std::fmod(float(k) * 2.39996f, 6.2831853f);
			const float lift = 0.4f + 0.5f * std::fmod(float(k) * 0.618f, 1.0f);
			const Vector3 from(
				std::cos(angle) * 12 * (1 - lift), 5 + 12 * lift, std::sin(angle) * 12 * (1 - lift)
			);
			const Vector3 aim(
				(std::fmod(float(k) * 0.37f, 1.0f) - 0.5f) * 6, 5, (std::fmod(float(k) * 0.71f, 1.0f) - 0.5f) * 6
			);
			const Vector3 d = aim - from;
			const float speed = float(10 + (k * 53) % (o.Fastest - 9));
			if (o.Only > 0 && k != o.Only) {
				++made;
				return;
			}
			place(from, d * (speed / d.Magnitude()), speed, false);
		};

		auto tick = [&] {
			world.Step(dt);
			const auto began = std::chrono::steady_clock::now();
			sheet.Step(world, dt);
			return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - began).count();
		};
		for (int t = 0; t < o.Rate * 5; ++t)
			tick();

		BrickRun run;
		const int firing = int(o.Firing * float(o.Rate)), settling = int(o.Settling * float(o.Rate));
		const float rest = 10.0f / 29.0f;
		double micros = 0.0;
		int timed = 0;
		for (int t = 0; t < firing + settling; ++t) {
			if (t < firing && float(t) / float(o.Rate) >= float(made) * 0.25f) fire(made + 1);
			if (t == firing)
				for (int k = 0; k < std::min(o.Heap, 6); ++k)
					place(Vector3(float(k % 3 - 1) * 0.7f, 6.0f, float(k / 3 % 2) * 0.6f - 0.3f), {}, 0.0f, true);
			now = t;
			micros += tick();
			++timed;
			const std::span<const Vector3> p = sheet.System().Positions;
			std::erase_if(bricks, [&](Brick &brick) {
				const Body &body = world.Bodies[size_t(brick.Body)];
				const Vector3 at = body.Position;
				if (std::abs(at.X) >= 5 || std::abs(at.Z) >= 5) {
					if (brick.Over && at.Y < 4.0f) {
						++run.Through;
						run.ThroughSpeeds.push_back(brick.Speed);
					}
					return brick.Over;
				}
				float nearest = 1e9f, height = 0.0f;
				size_t near = 0;
				for (size_t i = 0; i < p.size(); ++i) {
					const float d = (p[i].X - at.X) * (p[i].X - at.X) + (p[i].Z - at.Z) * (p[i].Z - at.Z);
					if (d < nearest) nearest = d, height = p[i].Y, near = i;
				}
				brick.Over = true;
				if (o.Trace && brick.Speed > 0.0f && at.Y < height + 1.0f && at.Y > height - 1.0f)
					std::printf(
						"  t %d brick %d (%.0f) at (%.3f %.3f %.3f) v (%.2f %.2f %.2f) sheet %.3f near %zu\n",
						t,
						brick.Number,
						double(brick.Speed),
						double(at.X),
						double(at.Y),
						double(at.Z),
						double(body.Velocity.X),
						double(body.Velocity.Y),
						double(body.Velocity.Z),
						double(height),
						near
					);
				// One brick traced: the particles near it in its own frame.
				if (o.Trace && o.Only > 0 && at.Y < height + 1.0f && at.Y > height - 1.5f) {
					const CFrame frame = body.Frame();
					for (size_t i = 0; i < p.size(); ++i) {
						const Vector3 l = frame.PointToObjectSpace(p[i]);
						if (std::abs(l.X) > 0.7f || std::abs(l.Y) > 0.7f || std::abs(l.Z) > 0.7f) continue;
						std::printf(
							"    p %zu (%zu,%zu) local (%.3f %.3f %.3f)\n",
							i,
							i % 30,
							i / 30,
							double(l.X),
							double(l.Y),
							double(l.Z)
						);
					}
					const Vector3 up = frame.VectorToObjectSpace(Vector3(0, 1, 0));
					std::printf("    world up in brick frame (%.3f %.3f %.3f)\n", double(up.X), double(up.Y), double(up.Z));
				}
				if (at.Y >= height - 0.3f) return false;
				if (o.Trace && o.Only > 0 && run.Through > 0) return false;
				if (o.Trace)
					std::printf("brick %d (%.0f studs/s) under the sheet at tick %d\n", brick.Number, double(brick.Speed), t);
				++run.Through;
				run.ThroughSpeeds.push_back(brick.Speed);
				// A traced brick is followed on, to see where it ends.
				return o.Only == 0;
			});
			for (int r = 0; r < 30; ++r)
				for (int c = 0; c + 1 < 30; ++c) {
					const auto length = [&](size_t a, size_t b) { return (p[a] - p[b]).Magnitude(); };
					run.Worst = std::max(run.Worst, length(size_t(r * 30 + c), size_t(r * 30 + c + 1)) / rest - 1.0f);
					run.Worst =
						std::max(run.Worst, length(size_t(c * 30 + r), size_t((c + 1) * 30 + r)) / rest - 1.0f);
				}
			if (t < firing) continue;
			const int since = t - firing;
			// The heap's first brick every `Watch` ticks.
			if (o.Watch > 0 && since % o.Watch == 0)
				for (const Brick &brick : bricks)
					if (brick.Heap) {
						const Body &b = world.Bodies[size_t(brick.Body)];
						const Vector3 up = b.Frame().VectorToObjectSpace(Vector3(0, 1, 0));
						std::printf(
							"heap %.2f s: at (%.3f %.3f %.3f) v (%.3f %.3f %.3f) w (%.2f %.2f %.2f) up (%.2f %.2f %.2f)\n",
							double(since) / double(o.Rate),
							double(b.Position.X), double(b.Position.Y), double(b.Position.Z),
							double(b.Velocity.X), double(b.Velocity.Y), double(b.Velocity.Z),
							double(b.AngularVelocity.X), double(b.AngularVelocity.Y), double(b.AngularVelocity.Z),
							double(up.X), double(up.Y), double(up.Z)
						);
						break;
					}
			for (int s = 0; s < 4; ++s) {
				const int end = (s + 1) * 5 * o.Rate;
				if (since < end - o.Rate || since >= end) continue;
				for (const Brick &brick : bricks)
					if (brick.Heap)
						run.Restless[s] =
							std::max(run.Restless[s], world.Bodies[size_t(brick.Body)].Velocity.Magnitude());
			}
		}
		run.Fired = made;
		run.StepMicros = timed > 0 ? micros / double(timed) : 0.0;
		return run;
	}
}
