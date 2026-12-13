// Registry of ahead-of-time translated VU1 code images (see ps2_vu1_aot.h). A translation is produced by
// running the game with BL3_VU_AOT_GEN=<dir> and copying <dir>/vu1_<hash>.inc into src/lib/vu/aot/.
#include "ps2_vu1_aot.h"

#if __has_include("aot/vu1_600f9fbcce5093ea.inc")
#define BL3_VU_AOT_IMAGE 0
#include "aot/vu1_600f9fbcce5093ea.inc"
#undef BL3_VU_AOT_IMAGE
#define BL3_VU_AOT_HAVE_600f9fbcce5093ea 1
#endif

Vu1AotRunner vu1AotLookup(uint64_t imageHash)
{
#if defined(BL3_VU_AOT_HAVE_600f9fbcce5093ea)
    if (imageHash == 0x600f9fbcce5093eaull)
        return &Vu1Aot::runImage<0>;
#endif
    (void)imageHash;
    return nullptr;
}
