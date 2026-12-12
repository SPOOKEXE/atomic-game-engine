#include <engine/core/Raster.hpp>
#include <engine/script/RasterKernels.hpp>

namespace engine::script::raster_kernels {

	std::optional<bool> Capsules(
		Bytes pixels,
		uint32_t width,
		uint32_t height,
		uint32_t tile,
		ConstBytes meshBytes,
		const SurfaceStreams &mesh,
		ConstBytes values,
		ConstBytes capsules,
		uint32_t capsuleCount,
		ConstBytes kinds,
		double cell,
		bool channels
	) {
		return core::raster::Capsules(
			pixels,
			width,
			height,
			tile,
			meshBytes,
			mesh,
			values,
			capsules,
			capsuleCount,
			kinds,
			cell,
			channels
		);
	}
}
