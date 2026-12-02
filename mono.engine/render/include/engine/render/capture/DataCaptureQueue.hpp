#pragma once

// Asynchronous render-graph data capture on a renderer.
//
// Queue a request against an enabled `capture` node, poll the ticket each
// frame until it leaves Pending, or cancel it to release its transfers.
//
//     render::DataCaptureTicket ticket;
//     if (render::QueueDataCapture(renderer, request, ticket)) {
//         render::DataCapturePoll poll = render::PollDataCapture(renderer, ticket);
//         if (poll.Status == render::DataCaptureStatus::Pending) render::CancelDataCapture(renderer, ticket);
//     }
//
// @tier L12 · client

#include <engine/render/capture/DataCapture.hpp>

namespace engine::render {

	class Renderer;

	// Queues every requested render-graph capture atomically. The named node
	// must be an enabled `capture` node; unsupported channels stay explicit in
	// the later poll rather than being filled with invented labels.
	bool QueueDataCapture(Renderer &renderer, const DataCaptureRequest &request, DataCaptureTicket &ticket);

	// Returns Pending until every underlying GPU fence has completed. Ready
	// planes own tightly packed bytes and BLAKE3-256 hashes, so they remain
	// immutable after the renderer reuses its transfer buffers.
	DataCapturePoll PollDataCapture(Renderer &renderer, DataCaptureTicket &ticket);

	// Cancels all outstanding resource transfers named by a ticket.
	void CancelDataCapture(Renderer &renderer, DataCaptureTicket &ticket);
}
