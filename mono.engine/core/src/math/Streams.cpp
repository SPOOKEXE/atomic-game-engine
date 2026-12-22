// See `engine/core/math/Streams.hpp`.

#include "Packed.hpp"

#include <engine/core/math/Streams.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

// Contraction is also turned off for this file in `core/CMakeLists.txt`; the
// pragma covers a compiler that honours it and ignores the flag.
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace engine::core::math::streams {

	bool Axpy(Bytes out, float a, ConstBytes x, uint32_t count) {
		if (!Fits(out.size(), Words(count)) || !Fits(x.size(), Words(count))) return false;
		// Element-wise, so `x` may be `out`: index `i` is read before it is written.
		std::vector<float> scratch;
		const float *in = View<float>(x, count, scratch);
		Output<float> result(out, count, true);
		float *o = result.Data;
		for (size_t i = 0; i < count; ++i) {
			const float product = a * in[i];
			o[i] = o[i] + product;
		}
		result.Commit();
		return true;
	}

	bool WeightedAxpy(Bytes out, ConstBytes weights, ConstBytes x, uint32_t count, uint32_t stride) {
		const uint64_t values = static_cast<uint64_t>(count) * stride;
		if (stride == 0 || !Fits(out.size(), Words(values)) || !Fits(x.size(), Words(values)) ||
			!Fits(weights.size(), Words(count))) {
			return false;
		}
		std::vector<float> xScratch, wScratch;
		const float *in = View<float>(x, values, xScratch);
		const float *w = View<float>(weights, count, wScratch);
		Output<float> result(out, values, true);
		float *o = result.Data;
		for (size_t v = 0; v < count; ++v) {
			const float weight = w[v];
			float *row = o + v * stride;
			const float *source = in + v * stride;
			for (size_t k = 0; k < stride; ++k) {
				const float product = weight * source[k];
				row[k] = row[k] + product;
			}
		}
		result.Commit();
		return true;
	}

	namespace {

		// Shared by `Gather` and `Scatter`: validates, then copies element by
		// element. `gather` picks which side the index stream addresses.
		bool Remap(Bytes out, ConstBytes input, ConstBytes indices, uint32_t width, bool gather) {
			if (width == 0 || indices.size() % 4 != 0) return false;
			const uint64_t elements = indices.size() / 4;
			const uint64_t elementBytes = Words(width);
			const ConstBytes dense = gather ? ConstBytes(out) : input;
			const ConstBytes sparse = gather ? input : ConstBytes(out);
			if (!Fits(dense.size(), elements * elementBytes)) return false;
			const uint64_t sparseCount = sparse.size() / elementBytes;
			std::vector<uint32_t> iScratch;
			const uint32_t *index = View<uint32_t>(indices, elements, iScratch);
			for (size_t i = 0; i < elements; ++i) {
				if (index[i] >= sparseCount) return false;
			}

			// A copy when the two overlap, so a slot read later is not one this
			// call already wrote.
			std::vector<std::byte> copy;
			const std::byte *source = input.data();
			const bool overlaps =
				input.data() < out.data() + out.size() && out.data() < input.data() + input.size();
			if (overlaps) {
				copy.assign(input.begin(), input.end());
				source = copy.data();
			}
			for (size_t i = 0; i < elements; ++i) {
				const uint64_t from = gather ? index[i] : i;
				const uint64_t to = gather ? i : index[i];
				std::memcpy(out.data() + to * elementBytes, source + from * elementBytes, elementBytes);
			}
			return true;
		}
	}

	bool Gather(Bytes out, ConstBytes input, ConstBytes indices, uint32_t width) {
		return Remap(out, input, indices, width, true);
	}

	bool Scatter(Bytes out, ConstBytes input, ConstBytes indices, uint32_t width) {
		return Remap(out, input, indices, width, false);
	}

	namespace {
		uint64_t Width(FieldType type) {
			switch (type) {
			case FieldType::U8:
				return 1;
			case FieldType::U16:
				return 2;
			case FieldType::U32:
			case FieldType::F32:
				return 4;
			}
			return 4;
		}

		double Read(const std::byte *at, FieldType type) {
			switch (type) {
			case FieldType::U8:
				return double(uint8_t(*at));
			case FieldType::U16: {
				uint16_t value = 0;
				std::memcpy(&value, at, 2);
				return double(value);
			}
			case FieldType::U32: {
				uint32_t value = 0;
				std::memcpy(&value, at, 4);
				return double(value);
			}
			case FieldType::F32: {
				float value = 0;
				std::memcpy(&value, at, 4);
				return double(value);
			}
			}
			return 0;
		}

		void Write(std::byte *at, FieldType type, double value) {
			switch (type) {
			case FieldType::U8:
				*at = std::byte(uint8_t(int64_t(value)));
				return;
			case FieldType::U16: {
				const uint16_t v = uint16_t(int64_t(value));
				std::memcpy(at, &v, 2);
				return;
			}
			case FieldType::U32: {
				const uint32_t v = uint32_t(int64_t(value));
				std::memcpy(at, &v, 4);
				return;
			}
			case FieldType::F32: {
				const float v = float(value);
				std::memcpy(at, &v, 4);
				return;
			}
			}
		}
	}

	bool Interleave(
		Bytes out,
		const Field &to,
		ConstBytes input,
		const Field &from,
		uint32_t components,
		uint32_t count,
		std::optional<ConstBytes> indices,
		uint64_t indexOffset,
		double multiply,
		double divide
	) {
		if (count == 0 || components == 0) return true;
		const uint64_t toWidth = Width(to.Type), fromWidth = Width(from.Type);
		const uint64_t lastRow = uint64_t(count) - 1;
		if (!Fits(out.size(), to.Offset + lastRow * to.Stride + components * toWidth)) return false;
		if (indices && !Fits(indices->size(), indexOffset + uint64_t(count) * 4)) return false;
		// Every source row checked before anything is written.
		uint64_t highest = lastRow;
		if (indices) {
			highest = 0;
			for (uint64_t r = 0; r < count; ++r) {
				uint32_t index = 0;
				std::memcpy(&index, indices->data() + indexOffset + r * 4, 4);
				highest = std::max<uint64_t>(highest, index);
			}
		}
		if (!Fits(input.size(), from.Offset + highest * from.Stride + components * fromWidth)) return false;
		for (uint64_t r = 0; r < count; ++r) {
			uint64_t row = r;
			if (indices) {
				uint32_t index = 0;
				std::memcpy(&index, indices->data() + indexOffset + r * 4, 4);
				row = index;
			}
			const std::byte *source = input.data() + from.Offset + row * from.Stride;
			std::byte *target = out.data() + to.Offset + r * to.Stride;
			for (uint64_t k = 0; k < components; ++k)
				Write(
					target + k * toWidth, to.Type, Read(source + k * fromWidth, from.Type) * multiply / divide
				);
		}
		return true;
	}
}
