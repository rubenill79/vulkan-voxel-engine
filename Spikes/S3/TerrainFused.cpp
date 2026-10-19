// The generator again, compiled by CMake so that the compiler may fuse a*b+c: the negative control of the pinned hashes (see
// CMakeLists.txt). It is Terrain.cpp itself, so that the only difference between the two programs is the options this one file
// gets; a file of its own because options set on one source file come after those that Core passes on (-ffp-contract=off),
// which the options of a target do not.
#include "Terrain.cpp"
