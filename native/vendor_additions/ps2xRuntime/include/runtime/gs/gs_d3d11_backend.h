#pragma once

#include "runtime/gs/gs_backend.h"

#include <memory>

// Creates a backend that rasterizes supported GS draws on D3D11 hardware and
// synchronizes the shared GS memory before falling back to the CPU renderer.
std::unique_ptr<GSRasterBackend> CreateD3D11Backend();
