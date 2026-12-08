#pragma once

// IWYU pragma: begin_exports
#include <CommonLibF4.hpp>

#include "Common.hpp"

#include <utility>

#if F4R_HAS_STREAMLINE
#include <sl.h>
#include <sl_dlss.h>
#include <sl_reflex.h>
#endif

#if F4R_HAS_FSR3
#include <FidelityFX/host/backends/dx11/ffx_dx11.h>
#include <FidelityFX/host/ffx_fsr3.h>
#endif
// IWYU pragma: end_exports