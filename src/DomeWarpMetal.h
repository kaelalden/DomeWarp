// ============================================================================
//  DomeWarpMetal.h -- C interface to the Objective-C++ Metal dispatch.
//  Included from plain C++ (DomeWarpPlugin.cpp); implemented in .mm.


// Copyright (C) 2026 Kael Alden LLC
//
// This file is part of DomeWarp. DomeWarp is free software: you can
// redistribute it and/or modify it under the terms of the GNU General Public
// License as published by the Free Software Foundation, either version 3 of
// the License, or (at your option) any later version. See the LICENSE file
// in the repository root, or <https://www.gnu.org/licenses/>.
// ============================================================================
#ifndef DOMEWARP_METAL_H
#define DOMEWARP_METAL_H

#include "DomeWarpCore.h"

// Returns 0 on success. On failure, msg receives a static description and the
// caller should fall back to the CPU path.
int DomeWarpRunMetal(void *pMetalCmdQueue,
                     const void *srcMTLBuffer,
                     void *dstMTLBuffer,
                     const DwParams *params,
                     const DwGPUDims *dims,
                     int waitForCompletion,
                     const char **msg);

// Returns a host pointer into a Metal buffer, or null if the buffer is not
// host-visible. Used by the Force CPU debug path.
void *DomeWarpMetalBufferContents(void *mtlBuffer);

// No-op on unified memory; needed only for managed-storage buffers.
void DomeWarpMetalDidModify(void *mtlBuffer);

#endif
