// complexsims_lab: runs a scenario headless and prints what it measured,
// prints the comparison tables against the engine's readings, or opens the
// viewer. `complexsims_lab --help` lists the flags.

#include "Ladder.hpp"
#include "Pieces.hpp"
#include "Scenarios.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if COMPLEXSIMS_VIEWER
namespace complexsims {
	// Viewer.cpp. With `shots`, renders `frames` offscreen for each scenario
	// named there and saves a PNG of each into `directory` instead of opening
	// a window.
	int
	RunViewer(const Options &options, const std::vector<std::string> &shots, const std::string &directory);
}
#endif

namespace complexsims {
	namespace {
		const char *USAGE = R"(complexsims_lab [scenario] [flags]

scenarios: catch fling trampoline ladder slingshot tear free swing

`ladder` alone prints the weight ladder's table (cloth-pieces.md PS2) under
both solvers at 60 and 30 ticks; with --ball-mass it runs that one rung.
It takes the carried coupling unless --coupling says otherwise.

  --solver xpbd|vbd     --rate 60|30          --ticks N
  --coupling today|carried|subticks
  --speed S             --substeps N          --iterations N
  --damping D           --winddrag W          --friction F
  --bounciness B        --tear T              --elasticity E
  --contact-bounce E    --rest-speed V        S19's contact loss (carried only)
  --strength S          --mass M              --spring-damping R
  --max-stretch M       S20's elastic cap on a Spring lattice's links, its
  --cap-knee K          knee K of the way from rest to M (0.5) and its spring
  --cap-ratio R         R times the link's compliance (0.03)
  --drop-at Z           the ladder's ball let go Z along z from the middle
  --thickness T         --pull P (slingshot)  --mode fixed|spring
  --spawn D             how far in front of the net the ball is made (1.6)
  --ball-mass M         the ball's mass (trampoline, ladder)
  --closed 0|1          --weightless 0|1      --floor 0|1     --held-below 0|1
  --no-limit            --no-tethers          --unmetered
  --ghost-ball          the ball passes through the cloth
  --every N             print a row every N ticks (default: summary only)
  --csv FILE            write every tick to FILE
  --table               print the lab's stage tables beside the engine's
  --sling-table         print only the slingshot's launch table
  --view                open the viewer window
  --shots DIR           render the viewer offscreen for catch, fling and
                        slingshot (or --shot-scenes a,b) into DIR as PNGs
)";

		const char *SolverName(deform::SolverKind solver) {
			return solver == deform::SolverKind::VBD ? "VBD" : "XPBD";
		}

		const char *CouplingName(Coupling coupling) {
			switch (coupling) {
			case Coupling::Carried:
				return "carried";
			case Coupling::Subticks:
				return "subticks";
			default:
				return "today";
			}
		}

		// One window's split, each term a share of its scale.
		void PrintSplit(const char *label, const Split &e) {
			if (e.Steps == 0) return;
			const double s = e.Scale > 0.0 ? e.Scale : 1.0;
			std::printf(
				"%s from tick %d, shares of %s (%.4g): R %+.4f over %zu judged steps, unjudged %+.4f over "
				"%zu",
				label,
				e.From,
				e.ScaleName.c_str(),
				e.Scale,
				e.R / s,
				e.Judged,
				e.Unjudged / s,
				e.Steps - e.Judged
			);
			if (e.Steps > e.Judged) {
				std::printf(" (");
				const char *sep = "";
				auto why = [&](size_t n, const char *name) {
					if (n == 0) return;
					std::printf("%s%zu %s", sep, n, name);
					sep = ", ";
				};
				why(e.Written, "written between steps");
				why(e.MovingShape, "driven shape");
				why(e.AnchorWork, "moving anchor");
				why(e.NewSubstep, "new substep");
				why(e.Other, "other");
				std::printf(")");
			}
			std::printf(
				", between %+.4f, damping %.4f, air %+.4f, springs %.4f, max speed %.4f, torn %.4f, place "
				"%+.4f\n",
				e.Between / s,
				e.Damping / s,
				e.Air / s,
				e.Springs / s,
				e.MaxSpeed / s,
				e.Torn / s,
				e.Place / s
			);
		}

		// The slingshot's launch, and where the stored energy was at the exit.
		void PrintLaunch(const Launch &l) {
			if (l.ExitTick < 0) {
				std::printf("launch: the ball never moved after release\n");
				return;
			}
			const double s = l.Stored > 0.0 ? l.Stored : 1.0;
			std::printf(
				"launch: stored %.4g as the pouch let go (tick %d); ball out at %.4f studs/s (tick %d) with "
				"%.4g, efficiency %.4f\n",
				l.Stored,
				l.Release,
				double(l.ExitSpeed),
				l.ExitTick,
				l.Exit,
				l.Efficiency()
			);
			std::printf(
				"at exit, shares of the stored: ball %.4f, ball rise %+.4f, band kinetic %.4f, band elastic "
				"%.4f, band rise %+.4f\n",
				l.Exit / s,
				l.BallRise * 9.81 / s,
				l.BandKinetic / s,
				l.BandElastic / s,
				l.BandRise / s
			);
			PrintSplit("to exit", l.ToExit);
		}

		// The engine's free sheet probe at the run's solver and coupling, so
		// `free` also prints the row cloth-remake.md quotes.
		void PrintProbe(const Options &o) {
			const int substeps = o.Substeps.value_or(8), iterations = o.Iterations.value_or(1);
			const FreeSheet f = FreeSheetProbe(o.Solver, substeps, iterations, o.Coupling);
			const bool engine =
				o.Solver == deform::SolverKind::XPBD && o.Coupling == Coupling::Today && iterations == 1;
			const char *quoted = !engine		  ? nullptr
								 : substeps == 1  ? "51.9"
								 : substeps == 4  ? "69.0"
								 : substeps == 8  ? "74.7"
								 : substeps == 32 ? "78.5"
												  : nullptr;
			std::printf(
				"engine's free sheet probe (bare particles, no stretch limit), %d substeps, %d iteration%s: "
				"%.2f of 50 carried (ball %.2f)",
				substeps,
				iterations,
				iterations == 1 ? "" : "s",
				f.Ball + f.Sheet,
				f.Ball
			);
			if (quoted != nullptr) std::printf(", engine %s", quoted);
			std::printf("\n");
		}

		void PrintSummary(const Scene &scene) {
			const Summary &r = scene.Result;
			const Options &o = scene.Opt;
			std::printf(
				"%s | %s | %d ticks | coupling %s | %d steps\n",
				scene.Name.c_str(),
				SolverName(o.Solver),
				o.Rate,
				CouplingName(o.Coupling),
				scene.Tick
			);
			if (r.Speed > 0.0f)
				std::printf(
					"ball: thrown %.3g, back %.4f (%.4f of it), depth %.3f, %s\n",
					double(r.Speed),
					double(r.Rebound),
					double(r.Rebound / r.Speed),
					double(r.Depth),
					r.Through ? "through" : "held"
				);
			else if (scene.Ball >= 0)
				std::printf("ball: fastest out %.4f, depth %.3f\n", double(r.Rebound), double(r.Depth));
			std::printf(
				"cloth: most stretched link %.3f x its rest (%.3f x as built), anchor drift %.2e, torn %zu",
				double(r.MaxStretch),
				double(r.MaxStretchBuilt),
				double(r.AnchorDrift),
				r.Torn
			);
			if (r.FirstTear >= 0) std::printf(" (first at tick %d)", r.FirstTear);
			if (r.LimitUsed > 0.0f)
				std::printf(", stretch limit %.3f x rest", 1.0 + double(r.LimitUsed));
			else
				std::printf(", no stretch limit");
			std::printf("\n");
			if (scene.ReleaseTick >= 0) PrintLaunch(r.Sling);
			// A ball laid at rest (the slingshot) has no entry to share by.
			if (r.Speed > 0.0f && r.Hit && r.Entry > 0.0) {
				const double e = r.Entry;
				std::printf(
					"hit, shares of the entry %.4g: R %+.4f (contact %+.4f, free %+.4f), between %+.4f, "
					"damping "
					"%.4f, air %+.4f, springs %.4f, place %+.4f; at its end ball %.4f, net %.4f%s\n",
					e,
					r.R / e,
					r.ContactR / e,
					r.FreeR / e,
					r.Between / e,
					r.Damping / e,
					r.Air / e,
					r.Springs / e,
					r.Place / e,
					r.BallEnd / e,
					r.NetEnd / e,
					r.HitJudged ? "" : " (not every step judged)"
				);
			}
			PrintSplit("split", r.Energy);
			const double scale = r.Energy.Scale > 0.0 ? r.Energy.Scale : 1.0;
			if (r.Steps > 0)
				std::printf(
					"meter: %zu of %zu steps judged; judged remainders summed to at most %+.3e of the scale, "
					"one step %+.3e\n",
					r.Judged,
					r.Steps,
					r.Judged > 0 ? r.MostMade / scale : 0.0,
					r.Judged > 0 ? r.MostStep / scale : 0.0
				);
			if (scene.Name == "free") PrintProbe(o);
			if (!scene.Samples.empty()) {
				const Vector3 &p = r.MomentumEnd;
				std::printf("momentum at the end: (%.4f, %.4f, %.4f)", double(p.X), double(p.Y), double(p.Z));
				if (r.MomentumKnown)
					std::printf(
						", thrown (%.4f, %.4f, %.4f)",
						double(r.MomentumStart.X),
						double(r.MomentumStart.Y),
						double(r.MomentumStart.Z)
					);
				std::printf("\n");
			}
		}

		// A cloth's pieces, largest first: each one's size and held or free,
		// the first eight, then the rest counted.
		void PrintPieces(const deform::ParticleSystem &system, const PieceWatch &watch) {
			std::vector<Piece> pieces = ListPieces(system, watch.Labels);
			std::stable_sort(pieces.begin(), pieces.end(), [](const Piece &a, const Piece &b) {
				return a.Particles > b.Particles;
			});
			size_t held = 0;
			for (const Piece &piece : pieces)
				held += piece.Held;
			std::printf("%zu piece%s (%zu held):", pieces.size(), pieces.size() == 1 ? "" : "s", held);
			const size_t shown = std::min<size_t>(pieces.size(), 8);
			for (size_t k = 0; k < shown; ++k)
				std::printf(
					"%s %u %s (id %u)",
					k == 0 ? "" : ",",
					pieces[k].Particles,
					pieces[k].Held ? "held" : "free",
					pieces[k].Id
				);
			if (pieces.size() > shown) {
				size_t rest = 0;
				for (size_t k = shown; k < pieces.size(); ++k)
					rest += pieces[k].Particles;
				std::printf(", and %zu more of %zu particles", pieces.size() - shown, rest);
			}
			std::printf("\n");
		}

		void PrintRow(const Sample &s) {
			std::printf(
				"tick %4d  ball (%7.3f %7.3f %7.3f) v (%8.3f %8.3f %8.3f)  stretch %.3f  drift %.1e  torn "
				"%zu  "
				"R %+.4e%s\n",
				s.Tick,
				double(s.BallPosition.X),
				double(s.BallPosition.Y),
				double(s.BallPosition.Z),
				double(s.BallVelocity.X),
				double(s.BallVelocity.Y),
				double(s.BallVelocity.Z),
				double(s.MaxStretch),
				double(s.AnchorDrift),
				s.Torn,
				s.R,
				s.Judged ? "" : " (not judged)"
			);
		}

		bool WriteCsv(const Scene &scene, const char *path) {
			FILE *file = std::fopen(path, "w");
			if (file == nullptr) return false;
			std::fprintf(
				file,
				"tick,time,ball_x,ball_y,ball_z,ball_vx,ball_vy,ball_vz,ball_speed,max_stretch,max_stretch_"
				"built,"
				"anchor_drift,torn,particle_kinetic,particle_potential,elastic,body_kinetic,body_potential,"
				"air,"
				"damping,springs,max_speed,torn_energy,place,remainder,between,judged,momentum_x,momentum_y,"
				"momentum_z,kinetic\n"
			);
			for (const Sample &s : scene.Samples) {
				const EnergyIsland &e = s.Energy;
				std::fprintf(
					file,
					"%d,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6e,%zu,%.9g,%.9g,%.9g,%.9g,%.9g,%"
					".9g,%.9g,"
					"%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%d,%.6f,%.6f,%.6f,%.9g\n",
					s.Tick,
					double(s.Time),
					double(s.BallPosition.X),
					double(s.BallPosition.Y),
					double(s.BallPosition.Z),
					double(s.BallVelocity.X),
					double(s.BallVelocity.Y),
					double(s.BallVelocity.Z),
					double(s.BallVelocity.Magnitude()),
					double(s.MaxStretch),
					double(s.MaxStretchBuilt),
					double(s.AnchorDrift),
					s.Torn,
					e.End.ParticleKinetic,
					e.End.ParticlePotential,
					e.End.ElasticTotal(),
					e.End.BodyKinetic,
					e.End.BodyPotential,
					e.Air,
					e.Damping,
					e.Springs,
					e.MaxSpeed,
					e.Torn,
					e.Place,
					s.R,
					s.Between,
					int(e.Judged()),
					double(s.Momentum.X),
					double(s.Momentum.Y),
					double(s.Momentum.Z),
					s.Kinetic
				);
			}
			std::fclose(file);
			return true;
		}

		// One run for the tables, with its hit shares.
		struct Row {
			Summary R;
			double Share(double value) const {
				return R.Entry > 0.0 ? value / R.Entry : 0.0;
			}
		};

		Row Throw(Options o) {
			return Row{Run(o)};
		}

		// The slingshot at 2, 3 and 4 x pull under both solvers, both rates and
		// every coupling: the launch and where the stored energy was at exit.
		void PrintSlingshotTable() {
			using deform::SolverKind;
			std::printf("### Slingshot: launch by pull, solver, rate and coupling\n\n");
			std::printf(
				"| pull | solver | ticks | coupling | stored | out studs/s | efficiency | most stretch | "
				"band kinetic | band elastic | band rise | ball rise | R | unjudged | damping | springs | "
				"air "
				"| between |\n|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n"
			);
			for (const float pull : {2.0f, 3.0f, 4.0f})
				for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD})
					for (const int rate : {60, 30})
						for (const Coupling coupling :
							 {Coupling::Today, Coupling::Carried, Coupling::Subticks}) {
							Options o;
							o.Scenario = "slingshot";
							o.Solver = solver;
							o.Rate = rate;
							o.Coupling = coupling;
							o.Pull = pull;
							const Summary r = Run(o);
							const Launch &l = r.Sling;
							const Split &e = l.ToExit;
							const double s = l.Stored > 0.0 ? l.Stored : 1.0;
							std::printf(
								"| %g | %s | %d | %s | %.1f | %.2f | %.3f | %.2f | %.3f | %.3f | %+.3f | "
								"%+.3f | "
								"%+.3f | %+.3f | %.3f | %.3f | %+.3f | %+.3f |\n",
								double(pull),
								SolverName(solver),
								rate,
								CouplingName(coupling),
								l.Stored,
								double(l.ExitSpeed),
								l.Efficiency(),
								double(r.MaxStretch),
								l.BandKinetic / s,
								l.BandElastic / s,
								l.BandRise / s,
								l.BallRise * 9.81 / s,
								e.R / s,
								e.Unjudged / s,
								e.Damping / s,
								e.Springs / s,
								e.Air / s,
								e.Between / s
							);
							std::fflush(stdout);
						}
			std::printf("\n");
		}

		// The stage table, the fling matrix, the VBD substep sweep and the free
		// sheet probe, each lab reading beside the engine's from
		// docs/system-plans/cloth-remake.md (S12 diagnosis, U16 to U20).
		void PrintTables() {
			using deform::SolverKind;
			PrintSlingshotTable();
			auto net = [](SolverKind solver, int rate, float speed) {
				Options o;
				o.Scenario = "catch";
				o.Solver = solver;
				o.Rate = rate;
				o.Speed = speed;
				return o;
			};
			// The probes' elastic sheet: Spring, four sides, closed, weightless.
			auto sheet = [&](SolverKind solver, float strength, float mass, float speed, Coupling coupling) {
				Options o = net(solver, 60, speed);
				o.Scenario = "fling";
				o.Strength = strength;
				o.NetMass = mass;
				o.Coupling = coupling;
				return o;
			};
			auto line = [](const char *stage,
						   const char *how,
						   const char *solver,
						   const std::string &lab,
						   const char *engine) {
				std::printf("| %s | %s | %s | %s | %s |\n", stage, how, solver, lab.c_str(), engine);
				std::fflush(stdout);
			};
			auto fmt = [](const char *format, auto... values) {
				char buffer[256];
				std::snprintf(buffer, sizeof(buffer), format, values...);
				return std::string(buffer);
			};
			auto rb = [&](const Row &row) {
				return fmt(
					"R %+.3f, back %.3f, stretch %.2f%s",
					row.Share(row.R.R),
					double(row.R.Rebound / row.R.Speed),
					double(row.R.MaxStretch),
					row.R.Through ? ", through" : ""
				);
			};

			std::printf(
				"### Stage table, 15 studs/s unless said, shares of the ball's entry over the hit\n\n"
			);
			std::printf("| stage | how | solver | lab | engine [M] |\n|---|---|---|---|---|\n");
			for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD}) {
				const bool x = solver == SolverKind::XPBD;
				Options closed = net(solver, 60, 15.0f);
				closed.Closed = true;
				line(
					"the catch, closed",
					"catch, today",
					SolverName(solver),
					rb(Throw(closed)),
					x ? "R -0.969, back 0.125" : "R -0.919, back 0.263"
				);
				Options open = closed;
				open.TearStretch = 50.0f;
				line(
					"stretch limit",
					"catch closed, TearStretch 50",
					SolverName(solver),
					rb(Throw(open)),
					x ? "R -0.334, back 0.791" : "R -0.750, back 0.486"
				);
				Options lab = closed;
				lab.StretchLimit = false;
				line(
					"stretch limit",
					"catch closed, lab toggle --no-limit",
					SolverName(solver),
					rb(Throw(lab)),
					"not run"
				);
				open.Speed = 40.0f;
				const Row fast = Throw(open);
				line(
					"stretch limit at 40",
					"catch closed, TearStretch 50",
					SolverName(solver),
					rb(fast) + fmt(", depth %.2f", double(fast.R.Depth)),
					x ? "through, depth 18.97" : "not given"
				);
			}
			{
				Options fixed = sheet(SolverKind::XPBD, 10.0f, 1.0f, 15.0f, Coupling::Subticks);
				fixed.Mode = StretchMode::Fixed;
				fixed.Elasticity = 0.15f;
				fixed.TearStretch = 50.0f;
				line(
					"hard links and tethers",
					"Fixed 0.15, no limit, four sides, subticks",
					"XPBD",
					rb(Throw(fixed)),
					"R -0.367"
				);
				fixed.Tethers = false;
				line(
					"hard links and tethers",
					"the same, lab toggle --no-tethers",
					"XPBD",
					rb(Throw(fixed)),
					"not run"
				);
				line(
					"hard links and tethers",
					"Spring 10, four sides, subticks",
					"XPBD",
					rb(Throw(sheet(SolverKind::XPBD, 10.0f, 1.0f, 15.0f, Coupling::Subticks))),
					"R -0.253"
				);
			}
			for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD}) {
				const bool x = solver == SolverKind::XPBD;
				line(
					"heavy sheet",
					"Spring 10, mass 1, subticks",
					SolverName(solver),
					rb(Throw(sheet(solver, 10.0f, 1.0f, 15.0f, Coupling::Subticks))),
					x ? "R -0.253, back 0.833" : "R -0.629"
				);
				line(
					"light sheet",
					"Spring 10, mass 0.1, subticks",
					SolverName(solver),
					rb(Throw(sheet(solver, 10.0f, 0.1f, 15.0f, Coupling::Subticks))),
					x ? "R -0.045, back 0.972" : "R -0.417"
				);
			}
			for (const int substeps : {4, 12, 48}) {
				Options o = sheet(SolverKind::VBD, 10.0f, 1.0f, 15.0f, Coupling::Today);
				o.Substeps = substeps;
				line(
					"integrator",
					fmt("Spring 10, mass 1, %d substeps, today", substeps).c_str(),
					"VBD",
					rb(Throw(o)),
					substeps == 4	 ? "back 0.509"
					: substeps == 12 ? "back 0.587"
									 : "back 0.741"
				);
			}
			for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD})
				for (const int rate : {60, 30}) {
					const bool x = solver == SolverKind::XPBD;
					Options o = sheet(solver, 1.0f, 1.0f, 15.0f, Coupling::Today);
					o.Rate = rate;
					line(
						"coupling as stepped",
						fmt("Spring 1, mass 1, %d ticks, today", rate).c_str(),
						SolverName(solver),
						rb(Throw(o)),
						x ? (rate == 60 ? "+10.4 made" : "+16.2 made")
						  : (rate == 60 ? "+0.47 made" : "+0.58 made")
					);
				}
			for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD}) {
				const bool x = solver == SolverKind::XPBD;
				const Row row = Throw(net(solver, 60, 15.0f));
				line(
					"Damping, WindDrag",
					"catch at the defaults",
					SolverName(solver),
					fmt("air %+.3f, damping %.4f", row.Share(row.R.Air), row.Share(row.R.Damping)),
					x ? "air -0.032 to -0.041, damping under 0.001" : "air -0.039 to -0.041"
				);
				for (const float speed : {15.0f, 40.0f}) {
					Options o = net(solver, 60, speed);
					o.Closed = true;
					const Row b = Throw(o);
					line(
						"rigid steps between",
						fmt("catch closed, %g studs/s", double(speed)).c_str(),
						SolverName(solver),
						fmt("between %+.3f", b.Share(b.R.Between)),
						speed == 15.0f ? (x ? "-0.283" : "-0.297") : (x ? "0.000 to -0.001" : "-0.001")
					);
				}
			}
			for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD})
				for (const float speed : {15.0f, 40.0f}) {
					const bool x = solver == SolverKind::XPBD;
					line(
						"all-soft baseline",
						fmt("Spring 1, mass 1, subticks, %g studs/s", double(speed)).c_str(),
						SolverName(solver),
						rb(Throw(sheet(solver, 1.0f, 1.0f, speed, Coupling::Subticks))),
						x ? (speed == 15.0f ? "back 0.84, stretch 2.37" : "back 0.84, stretch 6.89")
						  : "back 0.54 to 0.76 over four sheets"
					);
				}
			for (const float speed : {15.0f, 40.0f}) {
				Options o = sheet(SolverKind::XPBD, 10.0f, 1.0f, speed, Coupling::Subticks);
				o.Damping = 0.0f;
				line(
					"Bounciness 0 floor",
					fmt("Spring 10, Damping 0, subticks, %g", double(speed)).c_str(),
					"XPBD",
					rb(Throw(o)),
					speed == 15.0f ? "back 0.124" : "back 0.229"
				);
				o.Damping.reset();
				o.SpringDamping = 1000.0f;
				line(
					"Bounciness 0 floor",
					fmt("Spring 10, SpringDamping 1000, subticks, %g", double(speed)).c_str(),
					"XPBD",
					rb(Throw(o)),
					speed == 15.0f ? "back 0.695" : "back 0.636"
				);
			}

			std::printf("\n### Fling (P14's sheet) by coupling\n\n");
			std::printf(
				"| solver | ticks | studs/s | coupling | back | R | contact R | most stretch | anchor drift "
				"| through | momentum z at end |\n|---|---|---|---|---|---|---|---|---|---|---|\n"
			);
			for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD})
				for (const int rate : {60, 30})
					for (const float speed : {15.0f, 40.0f})
						for (const Coupling coupling :
							 {Coupling::Today, Coupling::Carried, Coupling::Subticks}) {
							Options o = sheet(solver, 1.0f, 1.0f, speed, coupling);
							o.Rate = rate;
							const Row row = Throw(o);
							std::printf(
								"| %s | %d | %g | %s | %.3f | %+.3f | %+.3f | %.2f | %.1e | %s | %.3f |\n",
								SolverName(solver),
								rate,
								double(speed),
								CouplingName(coupling),
								double(row.R.Rebound / row.R.Speed),
								row.Share(row.R.R),
								row.Share(row.R.ContactR),
								double(row.R.MaxStretch),
								double(row.R.AnchorDrift),
								row.R.Through ? "through" : "held",
								double(row.R.MomentumEnd.Z)
							);
							std::fflush(stdout);
						}

			std::printf("\n### The ball made further out (3.2 studs), so its first tick is swept\n\n");
			std::printf(
				"| solver | ticks | studs/s | coupling | back | R | most stretch "
				"|\n|---|---|---|---|---|---|---|\n"
			);
			for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD})
				for (const Coupling coupling : {Coupling::Today, Coupling::Carried}) {
					Options o = sheet(solver, 1.0f, 1.0f, 40.0f, coupling);
					o.Rate = 30;
					o.Spawn = 3.2f;
					const Row row = Throw(o);
					std::printf(
						"| %s | 30 | 40 | %s | %.3f | %+.3f | %.2f |\n",
						SolverName(solver),
						CouplingName(coupling),
						double(row.R.Rebound / row.R.Speed),
						row.Share(row.R.R),
						double(row.R.MaxStretch)
					);
					std::fflush(stdout);
				}

			std::printf("\n### VBD substeps on the fling sheet (Spring 1, mass 1, 60 ticks)\n\n");
			std::printf(
				"| substeps | coupling | studs/s | back | R | most stretch |\n|---|---|---|---|---|---|\n"
			);
			for (const int substeps : {4, 12, 48})
				for (const Coupling coupling : {Coupling::Today, Coupling::Carried})
					for (const float speed : {15.0f, 40.0f}) {
						Options o = sheet(SolverKind::VBD, 1.0f, 1.0f, speed, coupling);
						o.Substeps = substeps;
						const Row row = Throw(o);
						std::printf(
							"| %d | %s | %g | %.3f | %+.3f | %.2f |\n",
							substeps,
							CouplingName(coupling),
							double(speed),
							double(row.R.Rebound / row.R.Speed),
							row.Share(row.R.R),
							double(row.R.MaxStretch)
						);
						std::fflush(stdout);
					}

			std::printf(
				"\n### Free sheet probe: momentum carried after 30 steps (50 thrown), 1 iteration\n\n"
			);
			std::printf(
				"| solver | substeps | today | carried | subticks | engine today [M] "
				"|\n|---|---|---|---|---|---|\n"
			);
			for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD})
				for (const int substeps : {1, 2, 4, 8, 16, 32}) {
					const bool x = solver == SolverKind::XPBD;
					const char *engine = !x ? (substeps == 1 ? "59.2 to 83.8 over the counts" : "")
										 : substeps == 1  ? "51.9"
										 : substeps == 4  ? "69.0"
										 : substeps == 8  ? "74.7"
										 : substeps == 32 ? "78.5"
														  : "";
					std::printf("| %s | %d", SolverName(solver), substeps);
					for (const Coupling coupling : {Coupling::Today, Coupling::Carried, Coupling::Subticks}) {
						const FreeSheet f = FreeSheetProbe(solver, substeps, 1, coupling);
						std::printf(" | %.2f (ball %.2f)", f.Ball + f.Sheet, f.Ball);
					}
					std::printf(" | %s |\n", engine);
					std::fflush(stdout);
				}
		}

		// The median of `values`, 0 for none.
		float Median(std::vector<float> values) {
			if (values.empty()) return 0.0f;
			std::sort(values.begin(), values.end());
			return values[values.size() / 2];
		}

		// A rung's pieces: the count, then each one's size and held or free,
		// largest first, the first six.
		std::string PiecesText(const Rung &rung) {
			std::string text = std::to_string(rung.Pieces.size()) + ":";
			const size_t shown = std::min<size_t>(rung.Pieces.size(), 6);
			for (size_t k = 0; k < shown; ++k)
				text += (k == 0 ? " " : ", ") + std::to_string(rung.Pieces[k].Particles) +
						(rung.Pieces[k].Held ? " held" : " free");
			if (rung.Pieces.size() > shown) text += ", ...";
			return text;
		}

		// A rung's specks: how many, their speed as they came free (median
		// and most), the fastest any went after, and the furthest one flew.
		std::string SpecksText(const Rung &rung) {
			if (rung.Specks.empty()) return "0";
			std::vector<float> speeds;
			float most = 0.0f, after = 0.0f, travel = 0.0f;
			for (const Speck &speck : rung.Specks) {
				speeds.push_back(speck.Speed);
				most = std::max(most, speck.Speed);
				after = std::max(after, speck.MostSpeed);
				travel = std::max(travel, speck.Travel);
			}
			char buffer[160];
			std::snprintf(
				buffer,
				sizeof(buffer),
				"%zu, freed at %.1f (most %.1f), fastest %.1f, flew %.1f",
				rung.Specks.size(),
				double(Median(speeds)),
				double(most),
				double(after),
				double(travel)
			);
			return buffer;
		}

		std::string ApexText(const Rung &rung) {
			if (rung.Apexes.empty()) return "none";
			std::string text;
			const size_t shown = std::min<size_t>(rung.Apexes.size(), 3);
			for (size_t k = 0; k < shown; ++k) {
				char buffer[16];
				std::snprintf(buffer, sizeof(buffer), "%s%.2f", k == 0 ? "" : ", ", double(rung.Apexes[k]));
				text += buffer;
			}
			return text;
		}

		void PrintRungHeader() {
			std::printf(
				"| solver | ticks | mass (video kg) | peak x rest | of tear limit | strain share | apexes "
				"(share of drop) | torn | first tear | 5 under after | rim whole | pieces | specks "
				"|\n|---|---|---|---|---|---|---|---|---|---|---|---|---|\n"
			);
		}

		void PrintRung(const Options &o, const Rung &rung) {
			char under[32] = "never";
			if (rung.ThroughAfter >= 0.0f)
				std::snprintf(under, sizeof(under), "%.2f s", double(rung.ThroughAfter));
			std::printf(
				"| %s | %d | %g (%g) | %.3f | %.1f%% | %.1f%% | %s | %zu | %d | %s | %s | %s | %s |\n",
				SolverName(o.Solver),
				o.Rate,
				double(rung.Mass),
				double(rung.Mass * 2.0f),
				double(rung.PeakLink),
				double(rung.Share() * 100.0f),
				double(rung.StrainShare() * 100.0f),
				ApexText(rung).c_str(),
				rung.Torn,
				rung.FirstTear,
				under,
				rung.RimWhole ? "yes" : "no",
				PiecesText(rung).c_str(),
				SpecksText(rung).c_str()
			);
			std::fflush(stdout);
		}

		void PrintMend(const Options &o, const char *how, const MendProbe &m) {
			if (!m.Tore) {
				std::printf("| %s | %d | %s | no tear |\n", SolverName(o.Solver), o.Rate, how);
				return;
			}
			std::printf(
				"| %s | %d | %s | %d | %zu (longest %.2f x rest, %.2f after) | %zu | %zu, %zu, %zu | %.1f | "
				"%.1f | %.1f | %.2f | %zu |\n",
				SolverName(o.Solver),
				o.Rate,
				how,
				m.MendTick,
				m.Mended,
				double(m.LongestMended),
				double(m.LongestAfter),
				m.Skipped,
				m.PiecesBefore,
				m.PiecesMended,
				m.PiecesAfter,
				double(m.FastestBefore),
				double(m.FastestAfter),
				double(m.Kick),
				double(m.Moved),
				m.Retorn
			);
			std::fflush(stdout);
		}

		// The weight ladder (PS2) under both solvers at 60 and 30 ticks: each
		// rung, the top rung again untorn (U2's gap), the far Mend probe on
		// the top rung (U4), and the specks the `tear` scenario leaves.
		void PrintLadderTable(const Options &base) {
			using deform::SolverKind;
			const float top = LadderMasses().back(), below = LadderMasses()[LadderMasses().size() - 2];
			std::printf(
				"### Weight ladder: dropped %g studs, TearStretch %g, coupling %s\n\n",
				double(LADDER_DROP),
				double(base.TearStretch.value_or(LADDER_TEAR)),
				CouplingName(base.Coupling)
			);
			PrintRungHeader();
			std::vector<std::string> gaps;
			for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD})
				for (const int rate : {60, 30}) {
					Options o = base;
					o.Scenario = "ladder";
					o.Solver = solver;
					o.Rate = rate;
					float peakBelow = 0.0f;
					for (const float mass : LadderMasses()) {
						o.BallMass = mass;
						const Rung rung = RunRung(o);
						if (mass == below) peakBelow = rung.PeakLink;
						PrintRung(o, rung);
					}
					o.BallMass = top;
					o.TearStretch = 0.0f;
					const Rung untorn = RunRung(o);
					char line[200];
					std::snprintf(
						line,
						sizeof(line),
						"| %s | %d | %.3f | %.3f | %.1f%% | %s |",
						SolverName(solver),
						rate,
						double(peakBelow),
						double(untorn.PeakLink),
						double((untorn.PeakLink / peakBelow - 1.0f) * 100.0f),
						ApexText(untorn).c_str()
					);
					gaps.push_back(line);
				}
			std::printf(
				"\n### U2: untorn peaks of mass %g and %g\n\n| solver | ticks | %g peak | %g untorn peak | "
				"gap | "
				"%g untorn apexes |\n|---|---|---|---|---|---|\n",
				double(below),
				double(top),
				double(below),
				double(top),
				double(top)
			);
			for (const std::string &line : gaps)
				std::printf("%s\n", line.c_str());
			std::printf(
				"\n### U4: Mend 1 s after the first tear (ladder: mass %g), then one step\n\n| solver | "
				"ticks | mend "
				"| tick | mended | skipped | pieces before, mended, after | fastest before | fastest after "
				"| kick | moved | torn again |\n|---|---|---|---|---|---|---|---|---|---|---|---|\n",
				double(top)
			);
			// The ladder's top rung, then the `tear` scenario (run 3 s), whose
			// specks fly far under either solver.
			for (const bool ladder : {true, false})
				for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD})
					for (const int rate : {60, 30})
						for (const bool nearOnly : {false, true}) {
							Options o = ladder ? base : Options{};
							o.Scenario = ladder ? "ladder" : "tear";
							o.Solver = solver;
							o.Rate = rate;
							if (ladder) o.BallMass = top;
							// The tear ends half a second after its ball is through,
							// too soon for the wait.
							if (!ladder) o.Ticks = 3 * rate;
							const char *how = ladder ? (nearOnly ? "ladder, near only" : "ladder, all")
													 : (nearOnly ? "tear, near only" : "tear, all");
							PrintMend(o, how, ProbeMend(o, 1.0f, nearOnly));
						}
			std::printf("\n### Specks the `tear` scenario leaves (today's coupling, its own settings)\n\n");
			PrintRungHeader();
			for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD})
				for (const int rate : {60, 30}) {
					Options o;
					o.Scenario = "tear";
					o.Solver = solver;
					o.Rate = rate;
					PrintRung(o, RunRung(o));
				}
		}

		bool Flag(const char *arg, const char *name) {
			return std::strcmp(arg, name) == 0;
		}
	}

	int Main(int argc, char **argv) {
		Options options;
		int every = 0;
		const char *csv = nullptr;
		bool view = false, table = false, slingTable = false, couplingGiven = false;
		std::string shots;
		std::vector<std::string> shotScenes{"catch", "fling", "slingshot"};
		for (int i = 1; i < argc; ++i) {
			const char *a = argv[i];
			auto next = [&]() -> const char * {
				if (i + 1 >= argc) {
					std::fprintf(stderr, "%s needs a value\n", a);
					std::exit(2);
				}
				return argv[++i];
			};
			auto number = [&] { return float(std::atof(next())); };
			if (Flag(a, "--help") || Flag(a, "-h")) {
				std::fputs(USAGE, stdout);
				return 0;
			} else if (Flag(a, "--solver")) {
				const std::string s = next();
				options.Solver =
					s == "vbd" || s == "VBD" ? deform::SolverKind::VBD : deform::SolverKind::XPBD;
			} else if (Flag(a, "--rate"))
				options.Rate = std::atoi(next());
			else if (Flag(a, "--ticks"))
				options.Ticks = std::atoi(next());
			else if (Flag(a, "--coupling")) {
				couplingGiven = true;
				const std::string s = next();
				options.Coupling = s == "carried"	 ? Coupling::Carried
								   : s == "subticks" ? Coupling::Subticks
													 : Coupling::Today;
			} else if (Flag(a, "--speed"))
				options.Speed = number();
			else if (Flag(a, "--substeps"))
				options.Substeps = std::atoi(next());
			else if (Flag(a, "--iterations"))
				options.Iterations = std::atoi(next());
			else if (Flag(a, "--damping"))
				options.Damping = number();
			else if (Flag(a, "--winddrag"))
				options.WindDrag = number();
			else if (Flag(a, "--friction"))
				options.Friction = number();
			else if (Flag(a, "--bounciness"))
				options.Bounciness = number();
			else if (Flag(a, "--contact-bounce"))
				options.ContactBounce = number();
			else if (Flag(a, "--rest-speed"))
				options.RestSpeed = number();
			else if (Flag(a, "--tear"))
				options.TearStretch = number();
			else if (Flag(a, "--elasticity"))
				options.Elasticity = number();
			else if (Flag(a, "--strength"))
				options.Strength = number();
			else if (Flag(a, "--max-stretch"))
				options.MaxStretch = number();
			else if (Flag(a, "--cap-knee"))
				options.CapKnee = number();
			else if (Flag(a, "--cap-ratio"))
				options.CapRatio = number();
			else if (Flag(a, "--drop-at"))
				options.DropAt = number();
			else if (Flag(a, "--mass"))
				options.NetMass = number();
			else if (Flag(a, "--spring-damping"))
				options.SpringDamping = number();
			else if (Flag(a, "--thickness"))
				options.Thickness = number();
			else if (Flag(a, "--spawn"))
				options.Spawn = number();
			else if (Flag(a, "--pull"))
				options.Pull = number();
			else if (Flag(a, "--ball-mass"))
				options.BallMass = number();
			else if (Flag(a, "--mode"))
				options.Mode = std::string(next()) == "spring" ? StretchMode::Spring : StretchMode::Fixed;
			else if (Flag(a, "--closed"))
				options.Closed = std::atoi(next()) != 0;
			else if (Flag(a, "--weightless"))
				options.Weightless = std::atoi(next()) != 0;
			else if (Flag(a, "--floor"))
				options.Floor = std::atoi(next()) != 0;
			else if (Flag(a, "--held-below"))
				options.HeldBelow = std::atoi(next()) != 0;
			else if (Flag(a, "--no-limit"))
				options.StretchLimit = false;
			else if (Flag(a, "--no-tethers"))
				options.Tethers = false;
			else if (Flag(a, "--ghost-ball"))
				options.GhostBall = true;
			else if (Flag(a, "--unmetered"))
				options.Metered = false;
			else if (Flag(a, "--every"))
				every = std::atoi(next());
			else if (Flag(a, "--csv"))
				csv = next();
			else if (Flag(a, "--table"))
				table = true;
			else if (Flag(a, "--sling-table"))
				slingTable = true;
			else if (Flag(a, "--view"))
				view = true;
			else if (Flag(a, "--shots"))
				shots = next();
			else if (Flag(a, "--shot-scenes")) {
				shotScenes.clear();
				std::string list = next();
				for (size_t at = 0; at <= list.size();) {
					const size_t comma = std::min(list.find(',', at), list.size());
					shotScenes.push_back(list.substr(at, comma - at));
					at = comma + 1;
				}
			} else if (a[0] != '-')
				options.Scenario = a;
			else {
				std::fprintf(stderr, "unknown flag %s\n%s", a, USAGE);
				return 2;
			}
		}
		// The ladder is judged with the ball carried (P7).
		const bool ladderShots =
			!shots.empty() && std::find(shotScenes.begin(), shotScenes.end(), "ladder") != shotScenes.end();
		if ((options.Scenario == "ladder" || ladderShots) && !couplingGiven)
			options.Coupling = Coupling::Carried;
		if (options.Scenario == "ladder" && !options.BallMass && !view && shots.empty()) {
			PrintLadderTable(options);
			return 0;
		}
		if (table) {
			PrintTables();
			return 0;
		}
		if (slingTable) {
			PrintSlingshotTable();
			return 0;
		}
		if (view || !shots.empty()) {
#if COMPLEXSIMS_VIEWER
			return RunViewer(options, shots.empty() ? std::vector<std::string>{} : shotScenes, shots);
#else
			std::fprintf(stderr, "built without the viewer (COMPLEXSIMS_VIEWER=OFF)\n");
			return 2;
#endif
		}
		Scene scene = MakeScene(options);
		// Pieces, found as built and again on each tick that tore.
		PieceWatch pieces;
		pieces.Update(scene.Net);
		while (!scene.Done()) {
			const Sample &s = scene.Advance();
			if (every > 0 && s.Tick % every == 0) PrintRow(s);
			if (pieces.Update(scene.Net)) {
				std::printf(
					"tick %d: torn %zu, found in %.2f us, ",
					s.Tick,
					s.Torn,
					double(pieces.LastNanoseconds) * 1e-3
				);
				PrintPieces(scene.Net.System(), pieces);
			}
		}
		PrintSummary(scene);
		if (scene.Net.Lattice.TearStretch > 1.0f)
			std::printf(
				"peak link %.3f x its rest at tick %d: %.1f%% of the tear limit %g\n",
				double(scene.Result.PeakLink),
				scene.Result.PeakTick,
				double(scene.Result.PeakLink / scene.Net.Lattice.TearStretch * 100.0f),
				double(scene.Net.Lattice.TearStretch)
			);
		// A rung of the ladder also prints its row of the ladder's table (a
		// second run, with the pieces and specks read).
		if (scene.Name == "ladder") {
			PrintRungHeader();
			PrintRung(options, RunRung(options));
		}
		if (pieces.Finds > 1) {
			std::printf("pieces at the end, found %zu times: ", pieces.Finds);
			PrintPieces(scene.Net.System(), pieces);
		}
		if (csv != nullptr && !WriteCsv(scene, csv)) {
			std::fprintf(stderr, "could not write %s\n", csv);
			return 1;
		}
		return 0;
	}
}

int main(int argc, char **argv) {
	return complexsims::Main(argc, argv);
}
