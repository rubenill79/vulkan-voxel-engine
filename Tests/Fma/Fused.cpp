// Compiled with -ffp-contract=fast (see Tests/CMakeLists.txt), the one file of FmaTests that is allowed to fuse. It exists
// to show that this build does fuse when it is permitted, so that FmaMain.cpp can compare it with the same expression
// compiled under the engine's rule.
float fusedMultiplyAdd(float a, float b, float c) { return a * b + c; }
