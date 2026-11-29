// BallisticCoreCompile.cpp — compiles the engine-independent solver (Source/BallisticCore) into this module.
//
// UBT only compiles .cpp files under a module's directory, and Source/BallisticCore must stay a standalone tree
// (its own MSVC test, build_test.sh). Including the two translation units here keeps a single copy of the sources;
// Source/BallisticCore is on this module's private include path (BallisticRangeUE.Build.cs).
// Source/BallisticCore/tests is deliberately not compiled (it defines main()).

#include "Ballistics.cpp"
#include "GunData.cpp"
