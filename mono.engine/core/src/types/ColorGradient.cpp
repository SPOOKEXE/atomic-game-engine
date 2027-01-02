#include <engine/core/Random.hpp>
#include <engine/core/types/ColorGradient.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine::core {

	namespace {
		// Working room for the calls that cut and join, which count what is left at the end.
		struct StopList {
			std::array<GradientStop, GRADIENT_CAPACITY * 2 + 8> Stops{};
			uint32_t Count = 0;

			// Adds a stop, and leaves it out when the last one says the same.
			void Add(const GradientStop &stop) {
				if (Count > 0 && Stops[Count - 1] == stop) return;
				if (Count < Stops.size()) Stops[Count++] = stop;
			}

			std::span<const GradientStop> Used() const {
				return {Stops.data(), Count};
			}
		};

		Color3 LightOf(const Color3 &numbers, bool display) {
			return display ? DecodeSrgb(numbers) : numbers;
		}

		// Between stop `low` and the next one, `part` of the way, 0 to 1. At 1 a step
		// still holds the colour of `low`.
		GradientSample Between(const ColorGradient &gradient, uint32_t low, float part) {
			const GradientStop &from = gradient.Stops[low];
			if (low + 1 >= gradient.Count || part <= 0.0f || gradient.Options.Shape == GradientShape::Step)
				return {from.Color, from.Alpha};
			const GradientStop &to = gradient.Stops[low + 1];
			if (part >= 1.0f) return {to.Color, to.Alpha};
			if (gradient.Options.Shape == GradientShape::Smooth) part = part * part * (3.0f - 2.0f * part);

			const float alpha = from.Alpha + (to.Alpha - from.Alpha) * part;
			if (from.Color == to.Color) return {from.Color, alpha};
			Color3 mixed = FromBlendSpace(
				MixBlendNumbers(gradient.Mixed[low], gradient.Mixed[low + 1], part, gradient.Options.Space),
				gradient.Options.Space
			);
			// Oklab and Oklch can leave what a screen shows, by a little.
			mixed = {
				std::clamp(mixed.R, 0.0f, gradient.Ceiling),
				std::clamp(mixed.G, 0.0f, gradient.Ceiling),
				std::clamp(mixed.B, 0.0f, gradient.Ceiling)
			};
			return {gradient.Options.Display ? EncodeSrgb(mixed) : mixed, alpha};
		}

		// The sample at `time`, which is inside 0 to 1. `before` asks for the colour a
		// hard edge comes from.
		GradientSample SampleInside(const ColorGradient &gradient, float time, bool before = false) {
			if (gradient.Count == 0) return {};
			const std::span<const GradientStop> stops = gradient.Used();
			const auto next = before ? std::ranges::lower_bound(stops, time, {}, &GradientStop::Time)
									 : std::ranges::upper_bound(stops, time, {}, &GradientStop::Time);
			const auto index = static_cast<uint32_t>(next - stops.begin());
			if (index == 0) return {stops[0].Color, stops[0].Alpha};
			if (index == gradient.Count) return {stops[index - 1].Color, stops[index - 1].Alpha};
			const float start = stops[index - 1].Time;
			return Between(gradient, index - 1, (time - start) / (stops[index].Time - start));
		}

		// The same gradient with straight pieces in place of curves, so that it can be
		// cut anywhere. A step turns into pairs of stops.
		ColorGradient Straightened(const ColorGradient &gradient) {
			if (gradient.Options.Shape == GradientShape::Linear) return gradient;
			StopList list;
			const uint32_t spans = std::max(gradient.Count, 2u) - 1;
			const bool step = gradient.Options.Shape == GradientShape::Step;
			const uint32_t pieces = step ? 1 : std::clamp((GRADIENT_CAPACITY - 1) / spans, 1u, 16u);
			for (uint32_t index = 0; index < gradient.Count; index++) {
				list.Add(gradient.Stops[index]);
				if (index + 1 == gradient.Count) break;
				const float start = gradient.Stops[index].Time;
				const float end = gradient.Stops[index + 1].Time;
				if (!(end > start)) continue;
				for (uint32_t piece = 1; piece <= pieces; piece++) {
					const float part = static_cast<float>(piece) / static_cast<float>(pieces);
					const GradientSample sample = Between(gradient, index, part);
					list.Add(
						{piece == pieces ? end : start + (end - start) * part, sample.Color, sample.Alpha}
					);
				}
			}
			GradientOptions options = gradient.Options;
			options.Shape = GradientShape::Linear;
			// A step of over 32 stops has more pairs than fit. Its last ones are lost,
			// so the callers that matter check the count first.
			return ColorGradient::Of(
				list.Used().first(std::min<size_t>(list.Count, GRADIENT_CAPACITY)), options
			);
		}

		// Adds the part of `gradient` from `from` to `to`, laid over `start` to `end`.
		void
		AddPart(StopList &list, const ColorGradient &gradient, float from, float to, float start, float end) {
			const auto place = [&](float time) {
				return std::clamp(start + (time - from) / (to - from) * (end - start), start, end);
			};
			const GradientSample first = SampleInside(gradient, from);
			list.Add({start, first.Color, first.Alpha});
			for (const GradientStop &stop : gradient.Used())
				if (stop.Time > from && stop.Time < to) list.Add({place(stop.Time), stop.Color, stop.Alpha});
			const GradientSample last = SampleInside(gradient, to, true);
			list.Add({end, last.Color, last.Alpha});
		}

		std::optional<ColorGradient>
		Finish(const StopList &list, const GradientOptions &options, const char *&failure) {
			if (list.Count > GRADIENT_CAPACITY) {
				failure = "the result needs more than 64 stops";
				return std::nullopt;
			}
			return ColorGradient::Make(list.Used(), options, failure);
		}

		// One place on a curve that a sequence is fitted to.
		struct FitPoint {
			float Time = 0.0f;
			GradientSample Value;
			Oklab Look;
		};

		// The curve as points, both sides of every hard edge among them. Time 0 and 1 are there.
		struct FitCurve {
			std::array<FitPoint, GRADIENT_CAPACITY * 5 + 8> Points{};
			uint32_t Count = 0;
			bool Display = false;

			void Add(float time, const GradientSample &value) {
				if (Count > 0 && Points[Count - 1].Time == time &&
					Points[Count - 1].Value.Color == value.Color &&
					Points[Count - 1].Value.Alpha == value.Alpha)
					return;
				if (Count < Points.size())
					Points[Count++] = {time, value, ToOklab(LightOf(value.Color, Display))};
			}
		};

		FitCurve CurveOf(const ColorGradient &gradient) {
			FitCurve curve;
			curve.Display = gradient.Options.Display;
			if (gradient.Stops[0].Time > 0.0f) curve.Add(0.0f, SampleInside(gradient, 0.0f));
			const uint32_t spans = std::max(gradient.Count, 2u) - 1;
			const uint32_t pieces =
				gradient.Options.Shape == GradientShape::Step ? 1 : std::clamp(128u / spans, 4u, 96u);
			for (uint32_t index = 0; index < gradient.Count; index++) {
				const GradientStop &stop = gradient.Stops[index];
				curve.Add(stop.Time, {stop.Color, stop.Alpha});
				if (index + 1 == gradient.Count) break;
				const float end = gradient.Stops[index + 1].Time;
				if (!(end > stop.Time)) continue;
				for (uint32_t piece = 1; piece <= pieces; piece++) {
					const float part = static_cast<float>(piece) / static_cast<float>(pieces);
					curve.Add(
						piece == pieces ? end : stop.Time + (end - stop.Time) * part,
						Between(gradient, index, part)
					);
				}
			}
			if (gradient.Stops[gradient.Count - 1].Time < 1.0f) curve.Add(1.0f, SampleInside(gradient, 1.0f));
			return curve;
		}

		// How far the straight line from one point to another strays from the curve.
		// Stops early once it is over `limit`.
		float ColorStray(const FitCurve &curve, uint32_t from, uint32_t to, float limit) {
			const FitPoint &a = curve.Points[from];
			const FitPoint &b = curve.Points[to];
			const float span = b.Time - a.Time;
			if (!(span > 0.0f)) return to - from > 1 ? std::numeric_limits<float>::max() : 0.0f;
			float worst = 0.0f;
			for (uint32_t index = from + 1; index < to && worst <= limit; index++) {
				const FitPoint &point = curve.Points[index];
				const Color3 line = a.Value.Color.Lerp(b.Value.Color, (point.Time - a.Time) / span);
				const Oklab look = ToOklab(LightOf(line, curve.Display));
				const float l = look.L - point.Look.L;
				const float x = look.A - point.Look.A;
				const float y = look.B - point.Look.B;
				worst = std::max(worst, std::sqrt(l * l + x * x + y * y));
			}
			return worst;
		}

		float AlphaStray(const FitCurve &curve, uint32_t from, uint32_t to, float limit) {
			const FitPoint &a = curve.Points[from];
			const FitPoint &b = curve.Points[to];
			const float span = b.Time - a.Time;
			if (!(span > 0.0f)) return to - from > 1 ? std::numeric_limits<float>::max() : 0.0f;
			float worst = 0.0f;
			for (uint32_t index = from + 1; index < to && worst <= limit; index++) {
				const FitPoint &point = curve.Points[index];
				const float line =
					a.Value.Alpha + (b.Value.Alpha - a.Value.Alpha) * ((point.Time - a.Time) / span);
				worst = std::max(worst, std::fabs(line - point.Value.Alpha));
			}
			return worst;
		}

		struct FitKnots {
			std::array<uint32_t, SEQUENCE_CAPACITY> Index{};
			uint32_t Count = 0;
		};

		// Chooses at most `maximum` points so that the worst stray of the lines between
		// them is least.
		//
		// For one allowed stray the fewest lines come from making each as long as it
		// may be, and the smallest stray that `maximum` points can keep is found by
		// halving. A line is lengthened by doubling and then halving, so a whole try
		// is a few hundred comparisons.
		template <class Stray> FitKnots Fit(const FitCurve &curve, uint32_t maximum, const Stray &stray) {
			const uint32_t last = curve.Count - 1;
			const auto attempt = [&](float limit, FitKnots &knots) {
				knots = {};
				knots.Index[knots.Count++] = 0;
				uint32_t at = 0;
				while (at < last) {
					if (knots.Count == maximum) return false;
					uint32_t good = at + 1;
					uint32_t step = 1;
					while (good + step <= last && stray(curve, at, good + step, limit) <= limit) {
						good += step;
						step *= 2;
					}
					for (; step > 0; step /= 2)
						if (good + step <= last && stray(curve, at, good + step, limit) <= limit)
							good += step;
					knots.Index[knots.Count++] = at = good;
				}
				return true;
			};
			FitKnots best;
			FitKnots tried;
			// As good as exact, and the usual answer for an alpha.
			if (attempt(1e-5f, best)) return best;
			float low = 0.0f;
			float high = 0.25f;
			while (!attempt(high, best) && high < 1e6f) {
				low = high;
				high *= 4.0f;
			}
			for (int halving = 0; halving < 14; halving++) {
				const float middle = (low + high) * 0.5f;
				if (attempt(middle, tried)) {
					high = middle;
					best = tried;
				} else {
					low = middle;
				}
			}
			return best;
		}

		// Calls `compare(time)` close to both ends and in the middle of every stretch
		// in which neither the gradient nor the sequence has a corner.
		template <class Sequence, class Compare>
		void AlongBoth(const ColorGradient &gradient, const Sequence &sequence, const Compare &compare) {
			constexpr uint32_t EVEN = 128;
			std::array<float, EVEN + 1 + GRADIENT_CAPACITY + SEQUENCE_CAPACITY> times{};
			uint32_t count = 0;
			for (uint32_t index = 0; index <= EVEN; index++)
				times[count++] = static_cast<float>(index) / static_cast<float>(EVEN);
			for (const GradientStop &stop : gradient.Used())
				times[count++] = stop.Time;
			for (uint32_t index = 0; index < std::min(sequence.Count, SEQUENCE_CAPACITY); index++)
				times[count++] = std::clamp(sequence.Keypoints[index].Time, 0.0f, 1.0f);
			std::sort(times.begin(), times.begin() + count);
			for (uint32_t index = 0; index + 1 < count; index++) {
				const float gap = times[index + 1] - times[index];
				if (!(gap > 1e-5f)) continue;
				for (const float part : {0.01f, 0.5f, 0.99f})
					compare(times[index] + gap * part);
			}
		}
	}

	std::string_view Describe(GradientShape shape) {
		switch (shape) {
		case GradientShape::Linear:
			return "Linear";
		case GradientShape::Smooth:
			return "Smooth";
		case GradientShape::Step:
			return "Step";
		}
		return "";
	}

	std::string_view Describe(GradientExtend extend) {
		switch (extend) {
		case GradientExtend::Clamp:
			return "Clamp";
		case GradientExtend::Repeat:
			return "Repeat";
		case GradientExtend::Mirror:
			return "Mirror";
		}
		return "";
	}

	std::optional<ColorGradient> ColorGradient::Make(
		std::span<const GradientStop> stops, const GradientOptions &options, const char *&failure
	) {
		if (stops.empty() || stops.size() > GRADIENT_CAPACITY) {
			failure = "a gradient has 1 to 64 stops";
			return std::nullopt;
		}
		ColorGradient made;
		made.Options = options;
		made.Count = static_cast<uint32_t>(stops.size());
		float before = 0.0f;
		for (uint32_t index = 0; index < made.Count; index++) {
			const GradientStop &stop = stops[index];
			if (!(stop.Time >= 0.0f && stop.Time <= 1.0f)) {
				failure = "a time must be from 0 to 1";
				return std::nullopt;
			}
			if (stop.Time < before) {
				failure = "the stops must be in order of time";
				return std::nullopt;
			}
			if (!(stop.Alpha >= 0.0f && stop.Alpha <= 1.0f)) {
				failure = "an alpha must be from 0 to 1";
				return std::nullopt;
			}
			for (const float channel : {stop.Color.R, stop.Color.G, stop.Color.B}) {
				if (!(channel >= 0.0f) || !std::isfinite(channel)) {
					failure = "a colour must have channels of 0 or more";
					return std::nullopt;
				}
			}
			before = stop.Time;
			made.Stops[index] = stop;
			const Color3 light = LightOf(stop.Color, options.Display);
			made.Ceiling = std::max({made.Ceiling, light.R, light.G, light.B});
			made.Mixed[index] = ToBlendSpace(light, options.Space);
		}
		return made;
	}

	ColorGradient ColorGradient::Of(std::span<const GradientStop> stops, const GradientOptions &options) {
		const char *failure = nullptr;
		if (const auto made = Make(stops, options, failure)) return *made;
		const GradientStop white{0.0f, {1.0f, 1.0f, 1.0f}, 1.0f};
		return *Make({&white, 1}, options, failure);
	}

	GradientSample ColorGradient::Evaluate(float time) const {
		if (!(time >= 0.0f && time <= 1.0f)) {
			if (!std::isfinite(time)) return SampleInside(*this, time > 0.0f ? 1.0f : 0.0f);
			switch (Options.Extend) {
			case GradientExtend::Clamp:
				time = time > 0.0f ? 1.0f : 0.0f;
				break;
			case GradientExtend::Repeat:
				// A whole number is the end of a round and not the start of the next.
				time = std::clamp(time - std::ceil(time) + 1.0f, 0.0f, 1.0f);
				break;
			case GradientExtend::Mirror: {
				const float size = std::fabs(time);
				const float inside = size - 2.0f * std::floor(size * 0.5f);
				time = std::clamp(inside > 1.0f ? 2.0f - inside : inside, 0.0f, 1.0f);
				break;
			}
			}
		}
		return SampleInside(*this, time);
	}

	ColorGradient ColorGradient::With(const GradientOptions &options) const {
		return Of(Used(), options);
	}

	ColorGradient ColorGradient::ToDisplay() const {
		if (Options.Display) return *this;
		ColorGradient out = *this;
		out.Options.Display = true;
		for (uint32_t index = 0; index < Count; index++)
			out.Stops[index].Color = EncodeSrgb(Stops[index].Color);
		return Of(out.Used(), out.Options);
	}

	ColorGradient ColorGradient::ToLight() const {
		if (!Options.Display) return *this;
		ColorGradient out = *this;
		out.Options.Display = false;
		for (uint32_t index = 0; index < Count; index++)
			out.Stops[index].Color = DecodeSrgb(Stops[index].Color);
		return Of(out.Used(), out.Options);
	}

	ColorGradient ColorGradient::Reverse() const {
		std::array<GradientStop, GRADIENT_CAPACITY> stops{};
		for (uint32_t index = 0; index < Count; index++) {
			const uint32_t from = Count - 1 - index;
			stops[index] = Stops[from];
			// A step holds from its stop on, so the other way round it starts at the next one.
			if (Options.Shape == GradientShape::Step)
				stops[index].Time = index == 0 ? 0.0f : 1.0f - Stops[from + 1].Time;
			else
				stops[index].Time = 1.0f - Stops[from].Time;
		}
		return Of({stops.data(), Count}, Options);
	}

	ColorGradient ColorGradient::InvertAlpha() const {
		ColorGradient out = *this;
		for (uint32_t index = 0; index < Count; index++)
			out.Stops[index].Alpha = 1.0f - Stops[index].Alpha;
		return out;
	}

	std::optional<ColorGradient> ColorGradient::Shift(float amount, const char *&failure) const {
		if (!std::isfinite(amount)) {
			failure = "the amount must be a finite number";
			return std::nullopt;
		}
		const float moved = amount - std::floor(amount);
		if (!(moved > 0.0f && moved < 1.0f)) return *this;
		const ColorGradient source = Options.Shape == GradientShape::Smooth ? Straightened(*this) : *this;
		StopList list;
		AddPart(list, source, 1.0f - moved, 1.0f, 0.0f, moved);
		AddPart(list, source, 0.0f, 1.0f - moved, moved, 1.0f);
		return Finish(list, source.Options, failure);
	}

	std::optional<ColorGradient> ColorGradient::Slice(float from, float to, const char *&failure) const {
		if (!(from >= 0.0f && to <= 1.0f && from < to)) {
			failure = "the part must run from a smaller to a larger time, both from 0 to 1";
			return std::nullopt;
		}
		const ColorGradient source = Options.Shape == GradientShape::Smooth ? Straightened(*this) : *this;
		StopList list;
		AddPart(list, source, from, to, 0.0f, 1.0f);
		return Finish(list, source.Options, failure);
	}

	std::optional<ColorGradient> ColorGradient::Resample(uint32_t count, const char *&failure) const {
		if (count < 2 || count > GRADIENT_CAPACITY) {
			failure = "a gradient is resampled to 2 to 64 stops";
			return std::nullopt;
		}
		std::array<GradientStop, GRADIENT_CAPACITY> stops{};
		for (uint32_t index = 0; index < count; index++) {
			const float time = static_cast<float>(index) / static_cast<float>(count - 1);
			const GradientSample sample = SampleInside(*this, time);
			stops[index] = {time, sample.Color, sample.Alpha};
		}
		GradientOptions options = Options;
		options.Shape = GradientShape::Linear;
		return Of({stops.data(), count}, options);
	}

	std::optional<ColorGradient>
	ColorGradient::Join(const ColorGradient &other, float at, const char *&failure) const {
		if (!(at > 0.0f && at < 1.0f)) {
			failure = "the two must meet between 0 and 1";
			return std::nullopt;
		}
		const bool same = Options.Shape == other.Options.Shape && Options.Shape != GradientShape::Smooth;
		if (!same) {
			for (const ColorGradient *each : {this, &other}) {
				if (each->Options.Shape == GradientShape::Step && each->Count > GRADIENT_CAPACITY / 2) {
					failure = "the result needs more than 64 stops";
					return std::nullopt;
				}
			}
		}
		const ColorGradient left = same ? *this : Straightened(*this);
		const ColorGradient turned = Options.Display ? other.ToDisplay() : other.ToLight();
		const ColorGradient right = same ? turned : Straightened(turned);
		StopList list;
		AddPart(list, left, 0.0f, 1.0f, 0.0f, at);
		AddPart(list, right, 0.0f, 1.0f, at, 1.0f);
		return Finish(list, left.Options, failure);
	}

	ColorSequence ColorGradient::ToColorSequence(uint32_t maximum) const {
		ColorSequence out;
		if (Count == 0) return out;
		maximum = std::clamp(maximum, 2u, SEQUENCE_CAPACITY);
		// What a sequence does by itself is copied stop by stop.
		const bool copies = Options.Space == ColorBlendSpace::Linear &&
							Options.Shape == GradientShape::Linear && !Options.Display;
		const bool leads = Stops[0].Time > 0.0f;
		const bool trails = Stops[Count - 1].Time < 1.0f;
		if (copies && Count + uint32_t(leads) + uint32_t(trails) <= maximum) {
			if (leads) (void)out.Add({0.0f, Stops[0].Color});
			for (const GradientStop &stop : Used())
				(void)out.Add({stop.Time, stop.Color});
			if (trails) (void)out.Add({1.0f, Stops[Count - 1].Color});
			return out;
		}
		const FitCurve curve = CurveOf(*this);
		const FitKnots knots = Fit(curve, maximum, ColorStray);
		for (uint32_t index = 0; index < knots.Count; index++) {
			const FitPoint &point = curve.Points[knots.Index[index]];
			(void)out.Add({point.Time, point.Value.Color});
		}
		return out;
	}

	NumberSequence ColorGradient::ToNumberSequence(uint32_t maximum) const {
		NumberSequence out;
		if (Count == 0) return out;
		const FitCurve curve = CurveOf(*this);
		const FitKnots knots = Fit(curve, std::clamp(maximum, 2u, SEQUENCE_CAPACITY), AlphaStray);
		for (uint32_t index = 0; index < knots.Count; index++) {
			const FitPoint &point = curve.Points[knots.Index[index]];
			(void)out.Add({point.Time, point.Value.Alpha});
		}
		return out;
	}

	float ColorGradient::ErrorOf(const ColorSequence &sequence) const {
		float worst = 0.0f;
		AlongBoth(*this, sequence, [&](float time) {
			worst = std::max(
				worst,
				ColorDistance(
					LightOf(SampleInside(*this, time).Color, Options.Display),
					LightOf(sequence.Evaluate(time), Options.Display)
				)
			);
		});
		return worst;
	}

	float ColorGradient::ErrorOf(const NumberSequence &sequence) const {
		float worst = 0.0f;
		AlongBoth(*this, sequence, [&](float time) {
			worst = std::max(worst, std::fabs(SampleInside(*this, time).Alpha - sequence.Evaluate(time)));
		});
		return worst;
	}

	void ColorGradient::WriteBytes(std::span<uint8_t> out) const {
		const size_t width = out.size() / 4;
		const auto byte = [](float value) {
			return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
		};
		for (size_t index = 0; index < width; index++) {
			const GradientSample sample = SampleInside(
				*this, static_cast<float>((static_cast<double>(index) + 0.5) / static_cast<double>(width))
			);
			out[index * 4] = byte(sample.Color.R);
			out[index * 4 + 1] = byte(sample.Color.G);
			out[index * 4 + 2] = byte(sample.Color.B);
			out[index * 4 + 3] = byte(sample.Alpha);
		}
	}

	bool ColorGradient::operator==(const ColorGradient &other) const {
		return Options == other.Options && std::ranges::equal(Used(), other.Used());
	}

	ColorGradient GradientFromSequences(const ColorSequence &colors, const NumberSequence *alpha) {
		std::array<float, SEQUENCE_CAPACITY * 2 + 2> times{};
		uint32_t count = 0;
		times[count++] = 0.0f;
		const uint32_t colorCount = std::min(colors.Count, SEQUENCE_CAPACITY);
		const uint32_t alphaCount = alpha != nullptr ? std::min(alpha->Count, SEQUENCE_CAPACITY) : 0;
		if (colorCount > 0) count = 0;
		for (uint32_t index = 0; index < colorCount; index++)
			times[count++] = std::clamp(colors.Keypoints[index].Time, 0.0f, 1.0f);
		for (uint32_t index = 0; index < alphaCount; index++)
			times[count++] = std::clamp(alpha->Keypoints[index].Time, 0.0f, 1.0f);
		std::sort(times.begin(), times.begin() + count);

		// The first and the last stop of one time are what a hard edge goes from and to.
		const auto sides = [](const auto &sequence, float time, auto &before, auto &after) {
			before = after = sequence.Evaluate(time);
			bool found = false;
			for (uint32_t index = 0; index < std::min(sequence.Count, SEQUENCE_CAPACITY); index++) {
				if (std::clamp(sequence.Keypoints[index].Time, 0.0f, 1.0f) != time) continue;
				if (!found) before = sequence.Keypoints[index].Value;
				after = sequence.Keypoints[index].Value;
				found = true;
			}
		};
		const auto held = [](const Color3 &color) {
			const auto channel = [](float value) {
				return value > 0.0f && std::isfinite(value) ? value : 0.0f;
			};
			return Color3{channel(color.R), channel(color.G), channel(color.B)};
		};
		StopList list;
		for (uint32_t index = 0; index < count; index++) {
			if (index > 0 && times[index] == times[index - 1]) continue;
			const float time = times[index];
			Color3 colorBefore{1.0f, 1.0f, 1.0f};
			Color3 colorAfter = colorBefore;
			float alphaBefore = 1.0f;
			float alphaAfter = 1.0f;
			if (colorCount > 0) sides(colors, time, colorBefore, colorAfter);
			if (alphaCount > 0) sides(*alpha, time, alphaBefore, alphaAfter);
			list.Add({time, held(colorBefore), std::clamp(alphaBefore, 0.0f, 1.0f)});
			list.Add({time, held(colorAfter), std::clamp(alphaAfter, 0.0f, 1.0f)});
		}
		GradientOptions options;
		options.Space = ColorBlendSpace::Linear;
		return ColorGradient::Of(list.Used(), options);
	}

	ColorGradient GradientFromCosine(
		const std::array<float, 3> &a,
		const std::array<float, 3> &b,
		const std::array<float, 3> &c,
		const std::array<float, 3> &d
	) {
		std::array<GradientStop, GRADIENT_CAPACITY> stops{};
		for (uint32_t index = 0; index < GRADIENT_CAPACITY; index++) {
			const float time = static_cast<float>(index) / static_cast<float>(GRADIENT_CAPACITY - 1);
			std::array<float, 3> channels{};
			for (size_t channel = 0; channel < 3; channel++) {
				const float value = a[channel] + b[channel] * CosineOfTurns(c[channel] * time + d[channel]);
				channels[channel] = std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
			}
			stops[index] = {time, DecodeSrgb({channels[0], channels[1], channels[2]}), 1.0f};
		}
		GradientOptions options;
		options.Space = ColorBlendSpace::Srgb;
		return ColorGradient::Of(stops, options);
	}

	ColorGradient GradientFromTemperature(float from, float to) {
		constexpr uint32_t STOPS = 17;
		const auto held = [](float kelvin) {
			return std::isfinite(kelvin) ? std::clamp(kelvin, COOLEST_KELVIN, HOTTEST_KELVIN)
										 : COOLEST_KELVIN;
		};
		const float start = 1.0f / held(from);
		const float end = 1.0f / held(to);
		std::array<GradientStop, STOPS> stops{};
		for (uint32_t index = 0; index < STOPS; index++) {
			const float time = static_cast<float>(index) / static_cast<float>(STOPS - 1);
			stops[index] = {time, FromTemperature(1.0f / (start + (end - start) * time)), 1.0f};
		}
		return ColorGradient::Of(stops);
	}

	namespace {
		// Colours evenly spaced over the span. One colour is a single stop.
		ColorGradient Even(std::span<const Color3> colors, const GradientOptions &options = {}) {
			std::array<GradientStop, GRADIENT_CAPACITY> stops{};
			const size_t count = std::min<size_t>(colors.size(), GRADIENT_CAPACITY);
			for (size_t index = 0; index < count; index++)
				stops[index] = {
					count > 1 ? static_cast<float>(index) / static_cast<float>(count - 1) : 0.0f,
					colors[index],
					1.0f
				};
			return ColorGradient::Of({stops.data(), count}, options);
		}
	}

	ColorGradient GradientFromHarmony(const Color3 &base, ColorHarmony harmony, uint32_t count) {
		std::array<Color3, GRADIENT_CAPACITY> colors{};
		const size_t used = std::min<size_t>(count == 0 ? HarmonySize(harmony) : count, GRADIENT_CAPACITY);
		HarmonyColors(base, harmony, {colors.data(), used});
		return Even({colors.data(), used});
	}

	ColorGradient RandomGradient(uint32_t seed, uint32_t count) {
		count = std::clamp(count, 2u, GRADIENT_CAPACITY);
		// Each choice has a salt of its own, so a longer gradient starts out the same way.
		enum Salt : uint32_t { Hue = 0x6861, Sweep, Dark, Light, Turn, Strength, Jitter };
		const float hue = Random::Float(seed, Hue);
		const float sweep = Random::Range(seed, Sweep, -0.55f, 0.55f);
		const float dark = Random::Range(seed, Dark, 0.22f, 0.45f);
		const float light = Random::Range(seed, Light, 0.78f, 0.95f);
		const bool falling = Random::Float(seed, Turn) < 0.3f;
		const float strength = Random::Range(seed, Strength, 0.1f, 0.22f);
		std::array<Color3, GRADIENT_CAPACITY> colors{};
		for (uint32_t index = 0; index < count; index++) {
			const float time = static_cast<float>(index) / static_cast<float>(count - 1);
			const float up = falling ? 1.0f - time : time;
			const float jitter = Random::Range(seed, Jitter + 1 + index, -0.03f, 0.03f);
			// Strongest in the middle, where a screen has room for strong colours.
			const float chroma = strength * (0.55f + 1.8f * time * (1.0f - time));
			colors[index] = FitGamut(FromOklch(
				{dark + (light - dark) * up + jitter, chroma, (hue + sweep * time + jitter) * 360.0f}
			));
		}
		return Even({colors.data(), count});
	}

	namespace {
		// Colours as `#rrggbb` numbers, evenly spaced, mixed in one space.
		struct Ramp {
			std::string_view Name;
			ColorBlendSpace Space;
			std::array<uint32_t, 18> Colors;
			uint32_t Count;
		};

		constexpr auto SRGB = ColorBlendSpace::Srgb;
		constexpr auto OKLAB = ColorBlendSpace::Oklab;
		constexpr auto OKLCH = ColorBlendSpace::Oklch;

		// The first four are every fifteenth row of the tables by Nathaniel Smith and
		// Stefan van der Walt, CC0: https://github.com/BIDS/colormap. Mixed as sRGB
		// numbers they stay within 0.021 of the other rows. The rest are this engine's.
		constexpr Ramp RAMPS[] = {
			{"Viridis",
			 SRGB,
			 {0x440154,
			  0x481769,
			  0x472a7a,
			  0x433d84,
			  0x3d4e8a,
			  0x355e8d,
			  0x2e6d8e,
			  0x297b8e,
			  0x23898e,
			  0x1f978b,
			  0x21a585,
			  0x2eb37c,
			  0x46c06f,
			  0x65cb5e,
			  0x89d548,
			  0xb0dd2f,
			  0xd8e219,
			  0xfde725},
			 18},
			{"Magma",
			 SRGB,
			 {0x000004,
			  0x090720,
			  0x1a1042,
			  0x311165,
			  0x4a1079,
			  0x621980,
			  0x792282,
			  0x912b81,
			  0xaa337d,
			  0xc23b75,
			  0xd9466b,
			  0xec5860,
			  0xf7725c,
			  0xfc8e64,
			  0xfeaa74,
			  0xfec68a,
			  0xfde2a3,
			  0xfcfdbf},
			 18},
			{"Inferno",
			 SRGB,
			 {0x000004,
			  0x0a0722,
			  0x1e0c45,
			  0x380962,
			  0x510e6c,
			  0x69166e,
			  0x801f6c,
			  0x982766,
			  0xb0315b,
			  0xc63d4d,
			  0xd94d3d,
			  0xe9612b,
			  0xf47918,
			  0xfa9407,
			  0xfcb014,
			  0xf8cd37,
			  0xf2ea69,
			  0xfcffa4},
			 18},
			{"Plasma",
			 SRGB,
			 {0x0d0887,
			  0x2f0596,
			  0x4903a0,
			  0x6100a7,
			  0x7801a8,
			  0x8e0ca4,
			  0xa21d9a,
			  0xb42e8d,
			  0xc43e7f,
			  0xd24f71,
			  0xde6164,
			  0xe97257,
			  0xf3854b,
			  0xf99a3e,
			  0xfdaf31,
			  0xfdc627,
			  0xf8df25,
			  0xf0f921},
			 18},
			{"Grayscale", OKLAB, {0x000000, 0xffffff}, 2},
			{"Rainbow", OKLCH, {0xff5a5a, 0xf0a030, 0xb8c832, 0x3cc86e, 0x32bee6, 0x7d8cff, 0xe164dc}, 7},
			{"Fire", OKLAB, {0xfff6c8, 0xffd23c, 0xff8c14, 0xd2320f, 0x5a0f0f, 0x1e0a0c}, 6},
			{"Ember", OKLAB, {0x120a0a, 0x4b1410, 0xaa2d0f, 0xff7d1e, 0xffdc8c}, 5},
			{"Ice", OKLAB, {0x0f2d5a, 0x2878b4, 0x78c8eb, 0xd2f5ff, 0xffffff}, 5},
			{"Toxic", OKLAB, {0x0f230f, 0x28691e, 0x78c81e, 0xd2ff46, 0xf5ffc8}, 5},
			{"Gold", OKLAB, {0x4b2d0a, 0xa06e1e, 0xe6b43c, 0xfff0aa, 0xd29632, 0x6e460f}, 6},
			{"Steel", OKLAB, {0x23282d, 0x5f6973, 0xc8d2dc, 0xf5faff, 0x8c96a0, 0x373c46}, 6},
			{"Sunset", OKLAB, {0x1e1946, 0x6e2d78, 0xd24b69, 0xff8c50, 0xffdc8c}, 5},
			{"Ocean", OKLAB, {0x050f28, 0x0a3c64, 0x0f8296, 0x50c8be, 0xd2faeb}, 5},
			{"Forest", OKLAB, {0x141e14, 0x2d4b23, 0x5a7d32, 0xa0b450, 0xe6e6a0}, 5},
			{"Blood", OKLAB, {0x140505, 0x500a0f, 0xa0141e, 0xe63c3c}, 4},
			{"Arcane", OKLAB, {0x140a32, 0x46199b, 0x965aff, 0xe1b4ff, 0xffffff}, 5},
			{"Neon", OKLAB, {0xff2896, 0xb43cff, 0x3c6eff, 0x1edcff, 0x3cffaa}, 5},
			{"Health", OKLCH, {0xdc322d, 0xf0c832, 0x3cc850}, 3},
		};
	}

	std::span<const std::string_view> GradientNames() {
		static constexpr auto NAMES = [] {
			std::array<std::string_view, std::size(RAMPS)> names{};
			for (size_t index = 0; index < names.size(); index++)
				names[index] = RAMPS[index].Name;
			return names;
		}();
		return NAMES;
	}

	std::optional<ColorGradient> NamedGradient(std::string_view name) {
		const auto ramp = std::ranges::find(RAMPS, name, &Ramp::Name);
		if (ramp == std::end(RAMPS)) return std::nullopt;
		std::array<Color3, 18> colors{};
		for (uint32_t index = 0; index < ramp->Count; index++) {
			const uint32_t rgb = ramp->Colors[index];
			colors[index] = DecodeSrgb(
				{static_cast<float>(rgb >> 16) / 255.0f,
				 static_cast<float>((rgb >> 8) & 255) / 255.0f,
				 static_cast<float>(rgb & 255) / 255.0f}
			);
		}
		GradientOptions options;
		options.Space = ramp->Space;
		return Even({colors.data(), ramp->Count}, options);
	}
}
