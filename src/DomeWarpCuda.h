// ============================================================================
//  DomeWarpCuda.h -- C interface to the CUDA launch, implemented in the .cu.
//  Included from plain C++ (DomeWarpPlugin.cpp), which never sees nvcc.
// ============================================================================
#ifndef DOMEWARP_CUDA_H
#define DOMEWARP_CUDA_H

#include "DomeWarpCore.h"

// Returns 0 on success. On failure msg receives a description; the host is told
// the render failed rather than being handed a partly written buffer.
int DomeWarpRunCuda(void *pCudaStream,
                    const void *srcBuffer,
                    void *dstBuffer,
                    const DwParams *params,
                    const DwGPUDims *dims,
                    const char **msg);

#endif
