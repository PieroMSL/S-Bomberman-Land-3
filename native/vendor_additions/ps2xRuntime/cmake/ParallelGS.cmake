# paraLLEl-GS (https://github.com/Arntzen-Software/parallel-gs, LGPL-3.0+), a Vulkan compute GS, as the optional
# PS2X_GS_BACKEND=pgs raster backend (#50, from upstream PR #285). Pinned commit; to use a local checkout instead of
# a configure-time clone, pass -DFETCHCONTENT_SOURCE_DIR_PARALLEL_GS=<dir>.
include(FetchContent)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()
set(PARALLEL_GS_STANDALONE ON CACHE BOOL "Build parallel-gs as a library" FORCE)
set(GRANITE_TOOLS OFF CACHE BOOL "" FORCE)
set(GRANITE_INSTALL_TARGETS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(parallel_gs
    GIT_REPOSITORY https://github.com/Arntzen-Software/parallel-gs.git
    GIT_TAG 3a66c1976170cbc2cb53a3593fabbc7c4b2ccfbd
    GIT_SUBMODULES_RECURSE TRUE
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(parallel_gs)

# Round partial-qword transfer sizes up (PR #285's ParallelGSTransferTails.cmake): patch a build-dir copy of
# gs_interface.cpp, never the checkout.
file(READ "${parallel_gs_SOURCE_DIR}/gs/gs_interface.cpp" gs_interface_source)
function(patch_gs_transfer before after)
    string(FIND "${gs_interface_source}" "${before}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "parallel-gs transfer patch does not match the pinned source")
    endif()
    string(REPLACE "${before}" "${after}" gs_interface_source "${gs_interface_source}")
    set(gs_interface_source "${gs_interface_source}" PARENT_SCOPE)
endfunction()
patch_gs_transfer("get_bits_per_pixel(transfer_state.copy.bitbltbuf.desc.DPSM)) / 64;" "get_bits_per_pixel(transfer_state.copy.bitbltbuf.desc.DPSM) + 63) / 64;")
patch_gs_transfer("get_bits_per_pixel(transfer_state.copy.bitbltbuf.desc.SPSM)) / 8;" "get_bits_per_pixel(transfer_state.copy.bitbltbuf.desc.SPSM) + 7) / 8;")
patch_gs_transfer("transfer_state.fifo_readback.reserve(required_bytes);" "transfer_state.fifo_readback.reserve((required_bytes + 15) & ~15u);\n\t\tif (required_bytes) memset(transfer_state.fifo_readback.data(), 0, (required_bytes + 15) & ~15u);")
patch_gs_transfer("transfer_state.fifo_readback_128b_size = required_bytes / 16;" "transfer_state.fifo_readback_128b_size = (required_bytes + 15) / 16;")
set(patched_interface "${parallel_gs_BINARY_DIR}/gs_interface_transfer_tails.cpp")
file(CONFIGURE OUTPUT "${patched_interface}" CONTENT "${gs_interface_source}" @ONLY)
get_target_property(gs_sources parallel-gs SOURCES)
list(REMOVE_ITEM gs_sources gs_interface.cpp)
set_property(TARGET parallel-gs PROPERTY SOURCES "${gs_sources}")
target_sources(parallel-gs PRIVATE "${patched_interface}")

# Own library, so parallel-gs/Granite include paths and defines stay out of every other runtime source and out of
# the runner and the generated code; ps2_runtime only links it.
add_library(ps2_gs_parallel STATIC "${CMAKE_CURRENT_SOURCE_DIR}/src/lib/gs/gs_parallel_backend.cpp")
target_include_directories(ps2_gs_parallel PRIVATE $<TARGET_PROPERTY:ps2_runtime,INCLUDE_DIRECTORIES>)
target_link_libraries(ps2_gs_parallel PRIVATE parallel-gs)
target_link_libraries(ps2_runtime PRIVATE ps2_gs_parallel)
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/lib/ps2_runtime.cpp" APPEND PROPERTY COMPILE_DEFINITIONS PS2X_GS_PARALLEL=1)
