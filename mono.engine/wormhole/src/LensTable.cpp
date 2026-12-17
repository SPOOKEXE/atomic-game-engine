#include <engine/wormhole/LensTable.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace engine::wormhole {

	namespace {

		// Profile samples per feature length. The radial march takes steps this
		// long. RK4 inside the curved part takes CURVED_STEP_SAMPLES of them per
		// step (0.04 of the feature): 2 and 64 give the same exit angles to 0.001
		// degree against the march, 16 leaves margin for softer bends.
		constexpr double PROFILE_SAMPLES_PER_FEATURE = 400.0;
		constexpr double CURVED_STEP_SAMPLES = 16.0;
		// A ray still inside after this many turns around the throat is an orbit.
		// A slanted ray winds on its way through, so a throat long against its
		// waist allows more, up to a bound on what one sample costs.
		constexpr double TURN_LIMIT = 4.0;
		constexpr double TURNS_PER_WAIST = 4.0;
		constexpr double MAXIMUM_TURNS = 64.0;
		constexpr int TRACE_STEP_LIMIT = 2'000'000;

		struct ProfileValue {
			double Radius = 0.0;
			double W = 0.0;
		};

		// Sample `index`, continuing straight (flat space) past either end.
		ProfileValue At(const LensProfile &profile, long index) {
			const long last = static_cast<long>(profile.Radius.size()) - 1;
			if (index < 0) {
				return {
					profile.Radius.front() - static_cast<double>(index) * profile.Spacing, profile.W.front()
				};
			}
			if (index > last) {
				return {
					profile.Radius.back() + static_cast<double>(index - last) * profile.Spacing,
					profile.W.back()
				};
			}
			return {profile.Radius[static_cast<size_t>(index)], profile.W[static_cast<size_t>(index)]};
		}

		struct RadiusSlope {
			double Radius = 0.0;
			double Slope = 0.0;
		};

		// `ProfilePoint(l).X` and `ProfileTangent(l).X` from one lookup. A bake
		// asks for both at every stage of every step.
		RadiusSlope RadiusAt(const LensProfile &profile, double l) {
			const double u = (l + profile.HalfLength) / profile.Spacing;
			const long index = static_cast<long>(std::floor(u));
			const double t = u - static_cast<double>(index);
			// Four samples in a row, from the profile itself unless they run past an end.
			std::array<double, 4> ends;
			const double *samples = nullptr;
			if (index >= 1 && index + 2 < static_cast<long>(profile.Radius.size())) {
				samples = &profile.Radius[static_cast<size_t>(index - 1)];
			} else {
				for (long offset = 0; offset < 4; ++offset)
					ends[static_cast<size_t>(offset)] = At(profile, index - 1 + offset).Radius;
				samples = ends.data();
			}
			const double a = samples[0];
			const double b = samples[1];
			const double c = samples[2];
			const double d = samples[3];
			const double linear = -a + c;
			const double square = 2.0 * a - 5.0 * b + 4.0 * c - d;
			const double cube = -a + 3.0 * b - 3.0 * c + d;
			return {
				0.5 * (2.0 * b + linear * t + square * t * t + cube * t * t * t),
				0.5 * (linear + 2.0 * square * t + 3.0 * cube * t * t) / profile.Spacing,
			};
		}

		// The rates of momentum and angle along the geodesic of
		// dl^2 + rho(l)^2 dphi^2 with impact b. The rate of l is the momentum.
		struct GeodesicRate {
			double Momentum = 0.0;
			double Angle = 0.0;
		};

		GeodesicRate RateAt(const RadiusSlope &at, double impact) {
			const double inverse = 1.0 / at.Radius;
			return {impact * impact * at.Slope * inverse * inverse * inverse, impact * inverse * inverse};
		}

		// Any unit vector perpendicular to `axis`.
		Double3 Perpendicular(Double3 axis) {
			const Double3 helper = std::abs(axis.X) < 0.9 ? Double3{1.0, 0.0, 0.0} : Double3{0.0, 1.0, 0.0};
			return (helper - axis * helper.Dot(axis)).Unit();
		}

	}

	std::optional<LensProfile> BakeLensProfile(const WormholeShape &shape, double authoredLens) {
		const double lensRadius = LensBound(shape, authoredLens);
		if (shape.Kind != ShapeKind::Sphere) {
			return std::nullopt;
		}
		const double spacing = FeatureLength(shape) / PROFILE_SAMPLES_PER_FEATURE;
		// The radial trace runs lens to lens at this spacing. A mouth whose lens is
		// that many features wide (a thin throat in a huge lens) would spend
		// seconds hitting the step cap, so it is refused up front and draws by
		// the march instead.
		if (2.0 * (lensRadius + EffectiveDepth(shape)) / spacing > 0.5 * TRACE_STEP_LIMIT) {
			return std::nullopt;
		}
		MarchSettings settings = FixedStepSettings(spacing, TRACE_STEP_LIMIT);
		settings.RecordTrace = true;
		const std::optional<SurfaceState> start =
			PlaceOnSide(shape, MouthSide::A, {lensRadius, 0.0, 0.0}, {-1.0, 0.0, 0.0});
		if (!start) {
			return std::nullopt;
		}
		const MarchExit radial = MarchFrom(shape, lensRadius, *start, settings);
		if (radial.Lost || radial.Side != MouthSide::B) {
			return std::nullopt;
		}
		std::vector<ProfileValue> trace;
		trace.reserve(radial.Trace.size() + 1);
		trace.push_back({start->Position.Spatial().Length(), start->Position.W});
		for (const SurfaceState &state : radial.Trace) {
			trace.push_back({state.Position.Spatial().Length(), state.Position.W});
		}
		// Arc length is index * spacing: every chord is exactly one step long.
		size_t middle = 0;
		while (middle + 1 < trace.size() && !(trace[middle].W < 0.0 && trace[middle + 1].W >= 0.0)) {
			++middle;
		}
		if (middle + 1 >= trace.size()) {
			return std::nullopt;
		}
		const double centre =
			(static_cast<double>(middle) + -trace[middle].W / (trace[middle + 1].W - trace[middle].W)) *
			spacing;
		size_t outer = middle + 1;
		while (outer < trace.size() && trace[outer].Radius < lensRadius) {
			++outer;
		}
		if (outer >= trace.size()) {
			return std::nullopt;
		}
		const ProfileValue &before = trace[outer - 1];
		const double end = (static_cast<double>(outer - 1) +
							(lensRadius - before.Radius) / (trace[outer].Radius - before.Radius)) *
						   spacing;
		const double halfLength = std::min(centre, end - centre);
		// A degenerate trace (NaN, or a centre at the start) would size the
		// profile from a non-finite count.
		if (!std::isfinite(halfLength) || !(halfLength >= spacing)) {
			return std::nullopt;
		}

		LensProfile profile;
		const long half = static_cast<long>(std::ceil(halfLength / spacing));
		profile.HalfLength = halfLength;
		profile.Spacing = halfLength / static_cast<double>(half);
		const size_t count = static_cast<size_t>(2 * half + 1);
		profile.Radius.resize(count);
		profile.W.resize(count);
		for (size_t index = 0; index < count; ++index) {
			const double along =
				(centre - halfLength + static_cast<double>(index) * profile.Spacing) / spacing;
			const size_t low = std::min(static_cast<size_t>(std::max(along, 0.0)), trace.size() - 2);
			const double t = along - static_cast<double>(low);
			profile.Radius[index] = trace[low].Radius + (trace[low + 1].Radius - trace[low].Radius) * t;
			profile.W[index] = trace[low].W + (trace[low + 1].W - trace[low].W) * t;
		}
		profile.WaistRadius = *std::min_element(profile.Radius.begin(), profile.Radius.end());
		// Flat beyond the rim blend: past radius + softness the sheet is a plane.
		const double flatRadius =
			std::max(shape.Size.X, MINIMUM_LENGTH) + EffectiveSoftness(shape) + 2.0 * profile.Spacing;
		for (size_t index = 0; index < count; ++index) {
			if (profile.Radius[index] <= flatRadius) {
				const double l = -halfLength + static_cast<double>(index) * profile.Spacing;
				profile.FlatLength = std::max(profile.FlatLength, std::abs(l));
			}
		}
		return profile;
	}

	Double4 ProfilePoint(const LensProfile &profile, double l) {
		const double u = (l + profile.HalfLength) / profile.Spacing;
		const long index = static_cast<long>(std::floor(u));
		const double t = u - static_cast<double>(index);
		const ProfileValue p0 = At(profile, index - 1);
		const ProfileValue p1 = At(profile, index);
		const ProfileValue p2 = At(profile, index + 1);
		const ProfileValue p3 = At(profile, index + 2);
		const auto curve = [t](double a, double b, double c, double d) {
			return 0.5 * (2.0 * b + (-a + c) * t + (2.0 * a - 5.0 * b + 4.0 * c - d) * t * t +
						  (-a + 3.0 * b - 3.0 * c + d) * t * t * t);
		};
		return {curve(p0.Radius, p1.Radius, p2.Radius, p3.Radius), 0.0, 0.0, curve(p0.W, p1.W, p2.W, p3.W)};
	}

	Double4 ProfileTangent(const LensProfile &profile, double l) {
		const double u = (l + profile.HalfLength) / profile.Spacing;
		const long index = static_cast<long>(std::floor(u));
		const double t = u - static_cast<double>(index);
		const ProfileValue p0 = At(profile, index - 1);
		const ProfileValue p1 = At(profile, index);
		const ProfileValue p2 = At(profile, index + 1);
		const ProfileValue p3 = At(profile, index + 2);
		const auto slope = [t, &profile](double a, double b, double c, double d) {
			return 0.5 *
				   ((-a + c) + 2.0 * (2.0 * a - 5.0 * b + 4.0 * c - d) * t +
					3.0 * (-a + 3.0 * b - 3.0 * c + d) * t * t) /
				   profile.Spacing;
		};
		return {slope(p0.Radius, p1.Radius, p2.Radius, p3.Radius), 0.0, 0.0, slope(p0.W, p1.W, p2.W, p3.W)};
	}

	double ProfileCoordinate(const LensProfile &profile, Double4 point) {
		const double radius = point.Spatial().Length();
		const size_t count = profile.Radius.size();
		const auto distance = [&](size_t index) {
			const double dr = radius - profile.Radius[index];
			const double dw = point.W - profile.W[index];
			return dr * dr + dw * dw;
		};
		// Neighbouring samples are at most one spacing apart, so a sample this much
		// farther than the nearest so far rules out the ones right after it. The
		// half sample taken off covers the spacing's rounding.
		size_t nearest = 0;
		double nearestDistance = std::sqrt(distance(0));
		for (size_t index = 1; index < count;) {
			const double away = std::sqrt(distance(index));
			if (distance(index) < distance(nearest)) {
				nearest = index;
				nearestDistance = away;
			}
			const double ruledOut = (away - nearestDistance) / profile.Spacing - 0.5;
			if (!(ruledOut < static_cast<double>(count))) break;
			index += 1 + static_cast<size_t>(std::max(ruledOut, 0.0));
		}
		// Past either lens boundary the profile runs straight out in rho.
		if (nearest == 0 && radius > profile.Radius.front()) {
			return -profile.HalfLength - (radius - profile.Radius.front());
		}
		if (nearest + 1 == count && radius > profile.Radius.back()) {
			return profile.HalfLength + (radius - profile.Radius.back());
		}
		double best = static_cast<double>(nearest);
		double bestDistance = distance(nearest);
		for (size_t low : {nearest - 1, nearest}) {
			// nearest - 1 wraps past count when nearest is 0.
			if (low >= count - 1) {
				continue;
			}
			const double ar = profile.Radius[low];
			const double aw = profile.W[low];
			const double br = profile.Radius[low + 1] - ar;
			const double bw = profile.W[low + 1] - aw;
			const double t =
				std::clamp(((radius - ar) * br + (point.W - aw) * bw) / (br * br + bw * bw), 0.0, 1.0);
			const double dr = radius - (ar + br * t);
			const double dw = point.W - (aw + bw * t);
			if (dr * dr + dw * dw < bestDistance) {
				bestDistance = dr * dr + dw * dw;
				best = static_cast<double>(low) + t;
			}
		}
		return -profile.HalfLength + best * profile.Spacing;
	}

	double CriticalAngle(const LensProfile &profile, double l) {
		return std::asin(std::clamp(profile.WaistRadius / ProfilePoint(profile, l).X, 0.0, 1.0));
	}

	double AngleFromCoordinate(const LensProfile &profile, double l, double v) {
		const double critical = CriticalAngle(profile, l);
		const double pi = std::numbers::pi;
		v = std::clamp(v, 0.0, 1.0);
		if (v <= 1.0 / 3.0) {
			const double t = 1.0 - 3.0 * v;
			return critical * (1.0 - t * t);
		}
		if (v <= 2.0 / 3.0) {
			const double t = 3.0 * v - 1.0;
			return critical + (pi - 2.0 * critical) * 0.5 * (1.0 - std::cos(pi * t));
		}
		const double t = 3.0 * v - 2.0;
		return pi - critical * (1.0 - t * t);
	}

	double CoordinateFromAngle(const LensProfile &profile, double l, double theta) {
		const double critical = CriticalAngle(profile, l);
		const double pi = std::numbers::pi;
		theta = std::clamp(theta, 0.0, pi);
		if (theta <= critical) {
			const double t = std::sqrt(std::max(1.0 - theta / critical, 0.0));
			return (1.0 - t) / 3.0;
		}
		if (theta < pi - critical) {
			const double t =
				std::acos(std::clamp(1.0 - 2.0 * (theta - critical) / (pi - 2.0 * critical), -1.0, 1.0)) / pi;
			return (1.0 + t) / 3.0;
		}
		const double t = std::sqrt(std::max((theta - (pi - critical)) / critical, 0.0));
		return (2.0 + t) / 3.0;
	}

	LensSample TraceLens(const LensProfile &profile, double lensRadius, double l, double theta) {
		const double impact = ProfilePoint(profile, l).X * std::sin(theta);
		double position = l;
		double momentum = std::cos(theta);
		double turned = 0.0;
		const double halfLength = profile.HalfLength;
		const double curvedStep = CURVED_STEP_SAMPLES * profile.Spacing;
		double travelled = 0.0;
		const double turnLimit =
			std::min(TURN_LIMIT + TURNS_PER_WAIST * profile.W.back() / profile.WaistRadius, MAXIMUM_TURNS);
		for (int iteration = 0; iteration < TRACE_STEP_LIMIT; ++iteration) {
			if (std::abs(position) >= halfLength - 1e-12 * halfLength && position * momentum > 0.0) {
				// Out on a flat sheet. The direction angle is the Cartesian one and
				// holds along the straight line; back the overshoot off to the lens.
				const double sign = position > 0.0 ? 1.0 : -1.0;
				const double radius = ProfilePoint(profile, position).X;
				const double direction = turned + std::atan2(impact / radius, sign * momentum);
				const double cosine = std::cos(direction - turned);
				const double along = radius * cosine;
				const double back =
					along -
					std::sqrt(std::max(along * along - (radius * radius - lensRadius * lensRadius), 0.0));
				const double px = radius - back * cosine;
				const double py = -back * std::sin(direction - turned);
				return {sign, direction, turned + std::atan2(py, px), travelled - back};
			}
			if (std::abs(turned) > turnLimit * 2.0 * std::numbers::pi) {
				break;
			}
			const RadiusSlope here = RadiusAt(profile, position);
			// Straight round a wall that neither widens nor narrows: nothing will
			// ever turn it out of this circle.
			if (std::abs(momentum) < 1e-9 && std::abs(here.Slope) < 1e-9) {
				break;
			}
			const double beyond = std::abs(position) - profile.FlatLength;
			const double length =
				beyond > 0.0 ? std::max(std::min(0.25 * beyond, 0.05 * here.Radius), curvedStep) : curvedStep;
			// One RK4 step: the position's rates are the momenta m1 to m4.
			const double half = 0.5 * length;
			const double m1 = momentum;
			const GeodesicRate k1 = RateAt(here, impact);
			const double m2 = momentum + k1.Momentum * half;
			const GeodesicRate k2 = RateAt(RadiusAt(profile, position + m1 * half), impact);
			const double m3 = momentum + k2.Momentum * half;
			const GeodesicRate k3 = RateAt(RadiusAt(profile, position + m2 * half), impact);
			const double m4 = momentum + k3.Momentum * length;
			const GeodesicRate k4 = RateAt(RadiusAt(profile, position + m3 * length), impact);
			const double sixth = length / 6.0;
			position += sixth * (m1 + 2.0 * m2 + 2.0 * m3 + m4);
			momentum += sixth * (k1.Momentum + 2.0 * k2.Momentum + 2.0 * k3.Momentum + k4.Momentum);
			turned += sixth * (k1.Angle + 2.0 * k2.Angle + 2.0 * k3.Angle + k4.Angle);
			travelled += length;
		}
		return {0.0, 0.0, turned, travelled};
	}

	std::optional<LensTable> BakeLensTable(
		const WormholeShape &shape,
		double authoredLens,
		int lengthSamples,
		int angleSamples,
		const std::atomic<bool> *cancel
	) {
		const double lensRadius = LensBound(shape, authoredLens);
		if (lengthSamples < 2 || angleSamples < 2) {
			return std::nullopt;
		}
		std::optional<LensProfile> profile = BakeLensProfile(shape, lensRadius);
		if (!profile) {
			return std::nullopt;
		}
		LensTable table;
		table.Shape = shape;
		table.LensRadius = lensRadius;
		table.Profile = std::move(*profile);
		table.LengthSamples = lengthSamples;
		table.AngleSamples = angleSamples;
		table.Samples.resize(static_cast<size_t>(lengthSamples) * static_cast<size_t>(angleSamples));
		const double halfLength = table.Profile.FlatLength;
		// The mouth is the same from both sides, so the ray from -l at pi - theta is
		// the mirror image of the one from l at theta, and both sample grids hold the
		// mirrored points: only the first half of the angles is traced.
		for (int angle = 0; angle < (angleSamples + 1) / 2; ++angle) {
			if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) return std::nullopt;
			const double v = static_cast<double>(angle) / (angleSamples - 1);
			for (int length = 0; length < lengthSamples; ++length) {
				const double l = -halfLength + 2.0 * halfLength * length / (lengthSamples - 1);
				const double theta = AngleFromCoordinate(table.Profile, l, v);
				const LensSample sample = TraceLens(table.Profile, lensRadius, l, theta);
				const size_t index = static_cast<size_t>(angle) * lengthSamples + length;
				table.Samples[index] = sample;
				LensSample &mirrored = table.Samples[table.Samples.size() - 1 - index];
				mirrored = sample;
				mirrored.Side = -sample.Side;
			}
		}
		return table;
	}

	LensSample SampleLens(const LensTable &table, double l, double theta) {
		const double halfLength = table.Profile.FlatLength;
		const double u =
			std::clamp((l + halfLength) / (2.0 * halfLength), 0.0, 1.0) * (table.LengthSamples - 1);
		const double v = CoordinateFromAngle(table.Profile, l, theta) * (table.AngleSamples - 1);
		const int i0 = std::min(static_cast<int>(u), table.LengthSamples - 2);
		const int j0 = std::min(static_cast<int>(v), table.AngleSamples - 2);
		const double fu = u - i0;
		const double fv = v - j0;
		const std::array<const LensSample *, 4> corners{
			&table.Samples[static_cast<size_t>(j0) * table.LengthSamples + i0],
			&table.Samples[static_cast<size_t>(j0) * table.LengthSamples + i0 + 1],
			&table.Samples[static_cast<size_t>(j0 + 1) * table.LengthSamples + i0],
			&table.Samples[static_cast<size_t>(j0 + 1) * table.LengthSamples + i0 + 1],
		};
		const std::array<double, 4> weights{(1 - fu) * (1 - fv), fu * (1 - fv), (1 - fu) * fv, fu * fv};
		// Vote: the side carrying the most weight wins, and only its corners blend.
		std::array<double, 3> votes{};
		for (size_t corner = 0; corner < 4; ++corner) {
			votes[static_cast<size_t>(corners[corner]->Side + 1.0)] += weights[corner];
		}
		const size_t winner =
			static_cast<size_t>(std::max_element(votes.begin(), votes.end()) - votes.begin());
		LensSample result;
		result.Side = static_cast<double>(winner) - 1.0;
		for (size_t corner = 0; corner < 4; ++corner) {
			if (corners[corner]->Side != result.Side) {
				continue;
			}
			const double weight = weights[corner] / votes[winner];
			result.DirectionAngle += corners[corner]->DirectionAngle * weight;
			result.PositionAngle += corners[corner]->PositionAngle * weight;
			result.Distance += corners[corner]->Distance * weight;
		}
		return result;
	}

	MarchExit LookupLensFrom(const LensTable &table, const SurfaceState &eye) {
		const Double3 spatial = eye.Position.Spatial();
		const Double3 radial = spatial.Length() > 0.0 ? spatial.Unit() : Double3{1.0, 0.0, 0.0};
		const double l = ProfileCoordinate(table.Profile, eye.Position);
		const Double4 slope = ProfileTangent(table.Profile, l);
		const Double4 along =
			Double4{radial.X * slope.X, radial.Y * slope.X, radial.Z * slope.X, slope.W}.Unit();
		const Double3 direction = eye.Direction.Spatial();
		const Double3 sideways = direction - radial * direction.Dot(radial);
		const double sine = sideways.Length();
		const Double3 across = sine > 1e-14 ? sideways * (1.0 / sine) : Perpendicular(radial);
		const double theta = std::atan2(sine, eye.Direction.Dot(along));
		const LensSample sample = SampleLens(table, l, theta);

		MarchExit exit;
		exit.Lost = sample.Side == 0.0;
		exit.Side = sample.Side < 0.0 ? MouthSide::A : MouthSide::B;
		exit.Position = (radial * std::cos(sample.PositionAngle) + across * std::sin(sample.PositionAngle)) *
						table.LensRadius;
		exit.Direction = radial * std::cos(sample.DirectionAngle) + across * std::sin(sample.DirectionAngle);
		exit.PathLength = sample.Distance;
		return exit;
	}

	MarchExit LookupLens(const LensTable &table, const WormholeRay &ray) {
		const Double3 direction = ray.Direction.Unit();
		MarchExit straight;
		straight.Side = ray.Side;
		straight.Position = ray.Origin;
		straight.Direction = direction;
		const double lensRadius = table.LensRadius;
		const Double3 origin = ray.Origin;
		const double along = origin.Dot(direction);
		const double outsideLens = origin.Dot(origin) - lensRadius * lensRadius;
		if (outsideLens > 0.0 && (along >= 0.0 || along * along - outsideLens <= 0.0)) {
			return straight;
		}
		// Flat space runs straight to the edge of the curved part, where the table
		// starts. A line that misses it crosses the lens unbent.
		const double flatRadius = ProfilePoint(table.Profile, table.Profile.FlatLength).X;
		const double outsideFlat = origin.Dot(origin) - flatRadius * flatRadius;
		double run = 0.0;
		if (outsideFlat > 0.0) {
			const double discriminant = along * along - outsideFlat;
			if (along >= 0.0 || discriminant <= 0.0) {
				const double inside = along * along - outsideLens;
				const double exitRun = -along + std::sqrt(std::max(inside, 0.0));
				straight.Position = origin + direction * exitRun;
				straight.PathLength = exitRun;
				return straight;
			}
			run = -along - std::sqrt(discriminant);
		}
		const std::optional<SurfaceState> eye =
			PlaceOnSide(table.Shape, ray.Side, origin + direction * run, direction);
		if (!eye) {
			straight.Lost = true;
			return straight;
		}
		MarchExit exit = LookupLensFrom(table, *eye);
		exit.PathLength += run;
		return exit;
	}

}
