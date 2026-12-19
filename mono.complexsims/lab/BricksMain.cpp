// complexsims_bricks: the Spring trampoline firing probe (`Bricks.hpp`).
//
//   complexsims_bricks [--solver xpbd|vbd] [--rate 60] [--strength 1000]
//     [--fastest 120] [--bounciness B] [--substeps 12] [--iterations 3]
//     [--thickness 0.08] [--today] [--fixed] [--firing 8] [--settling 20]
//     [--heap 6] [--trace] [--only K] [--stages FROM TO] [--watch N]
//     [--fast-share S] [--contact-bounce E] [--rest-speed V]
//     [--face-deepest] [--face-by-centre] [--faces-last] [--table]
//
// `--table` runs both solvers at 60 and 30 ticks and prints one row each.

#include "Bricks.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
	using namespace complexsims;

	void Print(const char *solver, int rate, const BrickRun &run) {
		std::printf(
			"| %s | %d | %d of %d |", solver, rate, run.Through, run.Fired
		);
		for (size_t k = 0; k < run.ThroughSpeeds.size(); ++k)
			std::printf("%s%.0f", k ? ", " : " ", double(run.ThroughSpeeds[k]));
		std::printf(
			" | %.3f | %.3f, %.3f, %.3f, %.3f | %.0f |\n",
			double(run.Worst),
			double(run.Restless[0]),
			double(run.Restless[1]),
			double(run.Restless[2]),
			double(run.Restless[3]),
			run.StepMicros
		);
		std::fflush(stdout);
	}
}

int main(int argc, char **argv) {
	BrickOptions o;
	bool table = false;
	for (int i = 1; i < argc; ++i) {
		const char *a = argv[i];
		auto next = [&]() -> const char * {
			if (i + 1 >= argc) {
				std::fprintf(stderr, "%s needs a value\n", a);
				std::exit(2);
			}
			return argv[++i];
		};
		if (!std::strcmp(a, "--solver"))
			o.Solver = !std::strcmp(next(), "vbd") ? deform::SolverKind::VBD : deform::SolverKind::XPBD;
		else if (!std::strcmp(a, "--rate"))
			o.Rate = std::atoi(next());
		else if (!std::strcmp(a, "--strength"))
			o.Strength = float(std::atof(next()));
		else if (!std::strcmp(a, "--fastest"))
			o.Fastest = std::atoi(next());
		else if (!std::strcmp(a, "--bounciness"))
			o.Bounciness = float(std::atof(next()));
		else if (!std::strcmp(a, "--substeps"))
			o.Substeps = std::atoi(next());
		else if (!std::strcmp(a, "--iterations"))
			o.Iterations = std::atoi(next());
		else if (!std::strcmp(a, "--thickness"))
			o.Thickness = float(std::atof(next()));
		else if (!std::strcmp(a, "--today"))
			o.Carried = false;
		else if (!std::strcmp(a, "--fixed"))
			o.Mode = StretchMode::Fixed;
		else if (!std::strcmp(a, "--firing"))
			o.Firing = float(std::atof(next()));
		else if (!std::strcmp(a, "--settling"))
			o.Settling = float(std::atof(next()));
		else if (!std::strcmp(a, "--heap"))
			o.Heap = std::atoi(next());
		else if (!std::strcmp(a, "--trace"))
			o.Trace = true;
		else if (!std::strcmp(a, "--only"))
			o.Only = std::atoi(next());
		else if (!std::strcmp(a, "--fast-share"))
			o.FastShare = float(std::atof(next()));
		else if (!std::strcmp(a, "--contact-bounce"))
			o.ContactBounce = float(std::atof(next()));
		else if (!std::strcmp(a, "--rest-speed"))
			o.RestSpeed = float(std::atof(next()));
		else if (!std::strcmp(a, "--face-deepest"))
			o.FaceDeepest = true;
		else if (!std::strcmp(a, "--face-by-centre"))
			o.FaceByCentre = true;
		else if (!std::strcmp(a, "--faces-last"))
			o.FacesLast = true;
		else if (!std::strcmp(a, "--watch"))
			o.Watch = std::atoi(next());
		else if (!std::strcmp(a, "--stages")) {
			o.StagesFrom = std::atoi(next());
			o.StagesTo = std::atoi(next());
		} else if (!std::strcmp(a, "--table"))
			table = true;
		else {
			std::fprintf(stderr, "unknown flag %s\n", a);
			return 2;
		}
	}
	std::printf("| solver | ticks | through | worst stretch | heap fastest at 5, 10, 15, 20 s | step us |\n");
	std::printf("|---|---|---|---|---|---|\n");
	if (!table) {
		Print(o.Solver == deform::SolverKind::VBD ? "VBD" : "XPBD", o.Rate, FireBricks(o));
		return 0;
	}
	for (const deform::SolverKind solver : {deform::SolverKind::XPBD, deform::SolverKind::VBD})
		for (const int rate : {60, 30}) {
			BrickOptions with = o;
			with.Solver = solver;
			with.Rate = rate;
			Print(solver == deform::SolverKind::VBD ? "VBD" : "XPBD", rate, FireBricks(with));
		}
	return 0;
}
