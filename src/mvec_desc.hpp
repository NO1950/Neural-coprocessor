#pragma once
// [C1, 2026-11-23] A LIGHT DECLARATION OF ONE PROBE ACCESSOR.
//
// WHY NOT JUST INCLUDE probe.hpp. gpu1_context.cpp deliberately does not include it: probe.hpp
// carries the ReShade-side types and the census tables, and gpu1_context is the D3D12 side of the
// bridge. The one thing the sieve needs from the probe is a description it already snapshotted, so
// it gets a header with a single function in it instead of the whole module.
//
// WHAT THE FUNCTION IS. describe_mvec() returns the width/height/format the probe catalogued for a
// resource AT init_resource - the moment the resource was created and its lifetime was owned.
// False = the handle is not in the catalogue, and the caller must say so (desc=lane) rather than
// pretend the extent test ran.
//
// WHY IT EXISTS AT ALL. Layer 1 of the sieve asks "is this the render extent / the right format".
// Until C1 that question was answered with the LANE's own numbers, so it could never fail (audit
// V9). The only legal source of the real numbers is this snapshot: a GetDesc() on the game's
// render thread inside the copy path is what the 19:13 dumps could not exclude.

namespace mgpu
{
namespace probe
{
bool describe_mvec(unsigned long long handle, unsigned &w, unsigned &h, unsigned &fmt);
}
}
