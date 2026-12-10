// Number of per-render frame contexts (GPU resources that are written by one render and read back after its fence).
// Split-screen issues up to 4 renders per displayed frame (one per pane); a ring of 4 lets pane N reuse a context
// whose GPU work finished long ago instead of waiting on the render two calls earlier. Power of two (index masks).
#pragma once

constexpr unsigned kFrameContexts = 4;
static_assert((kFrameContexts & (kFrameContexts - 1)) == 0, "kFrameContexts must be a power of two");
