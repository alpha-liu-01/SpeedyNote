#pragma once

// ============================================================================
// GpuDevice - the GPU and graphics API the canvas would use (R6)
// ============================================================================

#include "../CanvasChoice.h"

/// Looks once, which can take some 10 ms; later calls are free.
const GpuDevice& probeGpuDevice();

#ifdef Q_OS_WIN
/// Unless SPEEDYNOTE_GPU_API=d3d11 or CanvasChoice::Rate::Once: where there is a real
/// device for it. Qt itself would go on with a software one.
bool useDirect3D12();
#endif

/// Faults on purpose, in test builds: SPEEDYNOTE_GPU_FAULT=create leaves the canvas
/// without a graphics API, =first-frame ends the program as a bad driver would.
bool gpuFault(const char* where);
