#include "pipeline/RenderCounters.hpp"

#include <array>

// The counter catalogue: every `RenderCounter`, in enum order, with the boundary
// whose records carry it and the `core::Metrics` name it reports under.
namespace engine::render {

	namespace {
		struct CounterRow {
			RenderBoundary Boundary;
			std::string_view Metric;
			bool Level = false;
		};

		constexpr std::array<CounterRow, RENDER_COUNTER_COUNT> COUNTERS{{
			{RenderBoundary::Frame, "render.pipeline.deferred.creates"},
			{RenderBoundary::Frame, "render.pipeline.deferred.failures"},
			{RenderBoundary::Frame, "render.pipeline.target.creates"},
			{RenderBoundary::Frame, "render.pipeline.interface.creates"},
			{RenderBoundary::Frame, "render.scene_frame.retention_skipped"},
			{RenderBoundary::Frame, "render.authored_passes"},
			{RenderBoundary::Frame, "render.instances.full_upload_bytes"},
			{RenderBoundary::Frame, "render.instances.prefix_upload_bytes"},
			{RenderBoundary::Frame, "render.instances.row_upload_operations"},
			{RenderBoundary::Frame, "render.instances.prefix_dispatches"},
			{RenderBoundary::Frame, "render.mesh.packed_upload_bytes"},
			{RenderBoundary::Frame, "render.mesh_deform.dispatches"},
			{RenderBoundary::Frame, "render.surface_bakes"},
			{RenderBoundary::Frame, "render.foliage.plants_uploaded"},
			{RenderBoundary::Frame, "render.foliage.plants_tested"},
			{RenderBoundary::Frame, "render.foliage.impostor_bakes"},
			{RenderBoundary::Frame, "render.portal_import.uploads"},
			{RenderBoundary::Frame, "render.portal_import.upload_bytes"},
			{RenderBoundary::Shadow, "render.shadow.clears"},
			{RenderBoundary::SurfaceCapture, "render.surface_lookup.probes"},
			{RenderBoundary::SurfaceCapture, "render.surface_capture.depth1.views"},
			{RenderBoundary::SurfaceCapture, "render.surface_capture.depth2.views"},
			{RenderBoundary::SurfaceCapture, "render.surface_capture.depth3.views"},
			{RenderBoundary::SurfaceCapture, "render.surface_capture.depth4.views"},
			{RenderBoundary::SurfaceCapture, "render.surface_capture.depth1.pixels"},
			{RenderBoundary::SurfaceCapture, "render.surface_capture.depth2.pixels"},
			{RenderBoundary::SurfaceCapture, "render.surface_capture.depth3.pixels"},
			{RenderBoundary::SurfaceCapture, "render.surface_capture.depth4.pixels"},
			{RenderBoundary::Wormholes, "render.wormhole.mouths"},
			{RenderBoundary::Wormholes, "render.wormhole.lens_pixels"},
			{RenderBoundary::Wormholes, "render.wormhole.cube_texels"},
			{RenderBoundary::Wormholes, "render.wormhole.far_faces"},
			{RenderBoundary::Wormholes, "render.wormhole.closed_doors"},
			{RenderBoundary::Wormholes, "render.wormhole.table_upload_bytes"},
			{RenderBoundary::Wormholes, "render.wormhole.exits_kept"},
			{RenderBoundary::Wormholes, "render.wormhole.sun_maps"},
			{RenderBoundary::Water, "render.water.surfaces"},
			{RenderBoundary::Water, "render.water.triangles"},
			{RenderBoundary::Water, "render.water.underwater_views"},
			{RenderBoundary::Water, "render.water.upload_bytes"},
			{RenderBoundary::Water, "render.water.cell_steps"},
			{RenderBoundary::Weather, "render.weather.residency_cache_hits"},
			{RenderBoundary::Weather, "render.weather.refused_view_demands"},
			{RenderBoundary::Weather, "render.weather.refused_refinements"},
			{RenderBoundary::Weather, "render.weather.page_uploads"},
			{RenderBoundary::Weather, "render.weather.page_upload_bytes"},
			{RenderBoundary::Weather, "render.weather.clock_dispatches"},
			{RenderBoundary::Weather, "render.weather.clock_anchors"},
			{RenderBoundary::Weather, "render.weather.clock_advances"},
			{RenderBoundary::Weather, "render.weather.clock_cache_hits"},
			{RenderBoundary::Weather, "render.weather.clock_uniform_bytes"},
			{RenderBoundary::Weather, "render.weather.field_dispatches"},
			{RenderBoundary::Weather, "render.weather.field_cache_hits"},
			{RenderBoundary::Weather, "render.weather.certified_empty_field_skips"},
			{RenderBoundary::Weather, "render.weather.generated_cells"},
			{RenderBoundary::Weather, "render.weather.generated_bytes"},
			{RenderBoundary::Weather, "render.weather.empty_binding_initialized_bytes"},
			{RenderBoundary::Weather, "render.weather.summary_dispatches"},
			{RenderBoundary::Weather, "render.weather.summary_cache_hits"},
			{RenderBoundary::Weather, "render.weather.resident_bricks"},
			{RenderBoundary::Weather, "render.weather.ray_dispatches"},
			{RenderBoundary::Weather, "render.weather.ray_pixels"},
			{RenderBoundary::Weather, "render.weather.detail_dispatches"},
			{RenderBoundary::Weather, "render.weather.bake_dispatches"},
			{RenderBoundary::Weather, "render.weather.temporal_dispatches"},
			{RenderBoundary::Weather, "render.weather.reconstruct_dispatches"},
			{RenderBoundary::Weather, "render.weather.history_copy_bytes"},
			{RenderBoundary::Weather, "render.weather.history_samples"},
			{RenderBoundary::Weather, "render.weather.history_resets"},
			{RenderBoundary::Weather, "render.weather.product_refusals"},
			{RenderBoundary::Weather, "render.weather.fragment_fallbacks"},
			{RenderBoundary::Weather, "render.weather.capture_views"},
			{RenderBoundary::Weather, "render.weather.capture_canonical_fallbacks"},
			{RenderBoundary::Weather, "render.weather.capture_scratch_image_creations"},
			{RenderBoundary::Weather, "render.rain.map_draws"},
			{RenderBoundary::Weather, "render.wetness.updates"},
			{RenderBoundary::Weather, "render.wetness.drop_upload_bytes"},
			{RenderBoundary::Weather, "render.wetness.readbacks"},
			{RenderBoundary::Weather, "render.weather.generations", true},
			{RenderBoundary::Weather, "render.weather.unsettled_generations", true},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_dispatches"},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_texels"},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_rebuilds"},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_cache_hits"},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_staggered"},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_borrowed"},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_missing_fields"},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_refused_demands"},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_resource_refusals"},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_pipeline_refusals"},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_allocation_refusals"},
			{RenderBoundary::WeatherShadow, "render.weather.shadow_record_refusals"},
			{RenderBoundary::WeatherSimulation, "render.weather.stateful.dispatches"},
			{RenderBoundary::WeatherSimulation, "render.weather.stateful.workgroups"},
			{RenderBoundary::WeatherSimulation, "render.weather.stateful.queue_submissions"},
			{RenderBoundary::WeatherSimulation, "render.weather.stateful.upload_bytes"},
			{RenderBoundary::WeatherSimulation, "render.weather.stateful.readback_bytes"},
			{RenderBoundary::WeatherSimulation, "render.weather.stateful.packed_copy_bytes"},
			{RenderBoundary::WeatherSimulation, "render.weather.stateful.allocated_bytes"},
			{RenderBoundary::WeatherSimulation, "render.weather.stateful.published"},
			{RenderBoundary::WeatherSimulation, "render.weather.stateful.refused"},
			{RenderBoundary::WeatherSimulation, "render.weather.stateful.fallbacks"},
			{RenderBoundary::WeatherSimulation, "render.weather.stateful.physical_owners", true},
			{RenderBoundary::Particles, "render.particles.emission_dispatch_lanes"},
			{RenderBoundary::Particles, "render.particles.integration_dispatch_lanes"},
			{RenderBoundary::Particles, "render.particles.work_upload_bytes"},
			{RenderBoundary::Particles, "render.particles.emit_work_upload_bytes"},
			{RenderBoundary::Particles, "render.particles.parameter_upload_bytes"},
			{RenderBoundary::Particles, "render.particles.curve_upload_bytes"},
			{RenderBoundary::Particles, "render.gpu_particle_field.sample_prepare_bytes"},
			{RenderBoundary::Particles, "render.gpu_particle_field.sample_upload_bytes"},
			{RenderBoundary::Particles, "render.particles.mesh_cut"},
			{RenderBoundary::Particles, "render.particles.mesh_made_far"},
			{RenderBoundary::Particles, "render.particles.thinned"},
			{RenderBoundary::Composite, "render.colour_clear.commands"},
			{RenderBoundary::Composite, "render.colour_clear.bytes"},
			{RenderBoundary::Composite, "render.occlusion_clear.commands"},
			{RenderBoundary::Composite, "render.occlusion_clear.bytes"},
			{RenderBoundary::Composite, "render.empty_depth.clears"},
			{RenderBoundary::Composite, "render.empty_lighting.clears"},
			{RenderBoundary::Composite, "render.empty_environment.clears"},
			{RenderBoundary::Composite, "render.identity_forward.outputs"},
			{RenderBoundary::Composite, "render.identity_blit.commands"},
			{RenderBoundary::Composite, "render.identity_copy.commands"},
			{RenderBoundary::Composite, "render.identity_copy.bytes"},
			{RenderBoundary::Composite, "render.identity_environment_copy.commands"},
			{RenderBoundary::Composite, "render.identity_environment_copy.bytes"},
			{RenderBoundary::Composite, "render.depth_peel.pixels"},
			{RenderBoundary::Composite, "render.transparent.raster_passes"},
			{RenderBoundary::Composite, "render.transparent_layer.passes"},
			{RenderBoundary::Composite, "render.transparent_layer.pixels"},
			{RenderBoundary::Composite, "render.transparent_layer.depth_bytes"},
			{RenderBoundary::Composite, "render.transparent_layer.interface_batches"},
			{RenderBoundary::Composite, "render.refraction_guard.pixels"},
			{RenderBoundary::Composite, "render.grid_composite.commands"},
			{RenderBoundary::Composite, "render.grid_composite.pixels"},
			{RenderBoundary::Composite, "render.grid_composite.input_bytes"},
			{RenderBoundary::Composite, "render.grid_composite.write_bytes"},
			{RenderBoundary::Composite, "render.reflections.traces"},
			{RenderBoundary::Composite, "render.reflections.probes"},
			{RenderBoundary::Composite, "render.bounced-light.traces"},
			{RenderBoundary::Composite, "render.bounced-light.probe-volumes"},
			{RenderBoundary::Composite, "render.highlights.styles"},
			{RenderBoundary::Composite, "render.decals.drawn"},
			{RenderBoundary::Composite, "render.decals.upload_bytes"},
			{RenderBoundary::Composite, "render.decals.receiver_classes"},
			{RenderBoundary::Composite, "render.decals.refused_receivers"},
			{RenderBoundary::Composite, "render.adornments.records"},
			{RenderBoundary::Composite, "render.adornments.upload_bytes"},
			{RenderBoundary::Composite, "render.adornments.dropped"},
			{RenderBoundary::Composite, "render.ambient.output_bytes"},
			{RenderBoundary::Composite, "render.lighting_baseline.output_bytes"},
			{RenderBoundary::Composite, "render.directional_response.output_bytes"},
			{RenderBoundary::Composite, "render.colour_compose.output_bytes"},
			{RenderBoundary::Composite, "render.depth_compose.output_bytes"},
			{RenderBoundary::Composite, "render.eye_image.blits"},
			{RenderBoundary::Composite, "render.eye_image.output_bytes"},
			{RenderBoundary::Composite, "render.spatial_overlay.output_bytes"},
			{RenderBoundary::Capture, "render.scene_capture.downloads"},
			{RenderBoundary::Capture, "render.scene_capture.download_bytes"},
			{RenderBoundary::Capture, "render.data_capture.readback_resources"},
		}};

		// Where each boundary's counters start, and how many it has.
		struct CounterRange {
			size_t First = 0;
			size_t Count = 0;
		};

		consteval std::array<CounterRange, RENDER_BOUNDARY_COUNT> RangesOf() {
			std::array<CounterRange, RENDER_BOUNDARY_COUNT> ranges{};
			for (size_t index = 0; index < COUNTERS.size(); index++) {
				CounterRange &range = ranges[static_cast<size_t>(COUNTERS[index].Boundary)];
				if (range.Count == 0) range.First = index;
				// A boundary split in two would index outside its own block.
				if (range.First + range.Count != index) throw "counters of one boundary are not adjacent";
				range.Count++;
				if (range.Count > RENDER_COUNTERS_PER_BOUNDARY) throw "a boundary has too many counters";
			}
			return ranges;
		}

		constexpr std::array<CounterRange, RENDER_BOUNDARY_COUNT> RANGES = RangesOf();
	}

	std::string_view Describe(RenderCounter counter) {
		return COUNTERS[static_cast<size_t>(counter)].Metric;
	}

	RenderBoundary BoundaryOf(RenderCounter counter) {
		return COUNTERS[static_cast<size_t>(counter)].Boundary;
	}

	bool IsLevel(RenderCounter counter) {
		return COUNTERS[static_cast<size_t>(counter)].Level;
	}

	std::optional<uint64_t> RenderStageRecord::Count(RenderCounter counter) const {
		if (BoundaryOf(counter) != Boundary) return std::nullopt;
		const size_t slot = static_cast<size_t>(counter) - RANGES[static_cast<size_t>(Boundary)].First;
		if ((Counted & (uint64_t{1} << slot)) == 0) return std::nullopt;
		return Counts[slot];
	}

	bool CopyCounts(const RenderCounts &from, RenderStageRecord &record, bool levels) {
		const CounterRange range = RANGES[static_cast<size_t>(record.Boundary)];
		bool worked = false;
		for (size_t slot = 0; slot < range.Count; slot++) {
			const size_t index = range.First + slot;
			if (COUNTERS[index].Level && !levels) continue;
			record.Counts[slot] = from.Values[index];
			record.Counted |= uint64_t{1} << slot;
			worked = worked || from.Values[index] != 0;
		}
		if (range.Count != 0) record.Available.Set(RenderField::Counters);
		return worked;
	}
}
