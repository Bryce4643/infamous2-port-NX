# Switch 2 (kaiHEN) toolchain for the port's CMake project: clang (the image's LLVM 22.1.8 at PORT_LLVM, needed for
# the PPU lift's musttail) targeting aarch64 with devkitA64's newlib/libstdc++ headers and libounce (the Switch 2
# libnx). It compiles every object; the final link is switch2/scripts/link.sh (devkitA64 g++ + libounce's specs).
# From switch/cmake/switch-clang.cmake (the Switch 1 build), with:
#   - libounce's headers (include/switch2 needs __SWITCH2__) and the Switch 2 portlibs (OunceVK) before Switch 1's;
#   - the Switch 2 CPU (-mcpu=cortex-a78c+crypto, libounce's switch2_cpu.mk) instead of cortex-a57 tuning.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(DKP /opt/devkitpro)
set(CMAKE_C_COMPILER   "$ENV{PORT_LLVM}/bin/clang")
set(CMAKE_CXX_COMPILER "$ENV{PORT_LLVM}/bin/clang++")
set(CMAKE_AR           "$ENV{PORT_LLVM}/bin/llvm-ar")
set(CMAKE_RANLIB       "$ENV{PORT_LLVM}/bin/llvm-ranlib")
set(CMAKE_C_COMPILER_TARGET   aarch64-none-elf)
set(CMAKE_CXX_COMPILER_TARGET aarch64-none-elf)
set(CMAKE_SYSROOT ${DKP}/devkitA64/aarch64-none-elf)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
# The Switch 1 Horizon layer's headers (newlib + libnx lack them) and its force-included prelude: unchanged.
set(HZ ${CMAKE_CURRENT_LIST_DIR}/../../switch/horizon)
if(DEFINED ENV{SWITCH_GCC_VERSION})
    set(_gccv "$ENV{SWITCH_GCC_VERSION}")
else()
    # devkitA64's GCC whose libstdc++ headers clang uses: the newest folder in the image.
    file(GLOB _gccdirs LIST_DIRECTORIES true "${DKP}/devkitA64/aarch64-none-elf/include/c++/*")
    list(SORT _gccdirs COMPARE NATURAL ORDER DESCENDING)
    list(GET _gccdirs 0 _gccdir)
    get_filename_component(_gccv "${_gccdir}" NAME)
endif()
# -fno-math-errno and -fdirect-access-external-data: as the Switch 1 build (hz-0.128).
set(_common "--target=aarch64-none-elf --sysroot=${DKP}/devkitA64/aarch64-none-elf --no-default-config -mcpu=cortex-a78c+crypto -fno-math-errno -fPIE -fdirect-access-external-data -D__SWITCH__ -D__SWITCH2__ -isystem ${HZ}/include -include ${HZ}/horizon_pre.h -isystem ${DKP}/libounce/include -isystem ${DKP}/portlibs/switch2/include -isystem ${DKP}/portlibs/switch/include")
set(CMAKE_C_FLAGS_INIT   "${_common}")
set(CMAKE_CXX_FLAGS_INIT "${_common} -isystem ${DKP}/devkitA64/aarch64-none-elf/include/c++/${_gccv} -isystem ${DKP}/devkitA64/aarch64-none-elf/include/c++/${_gccv}/aarch64-none-elf")
set(CMAKE_FIND_ROOT_PATH ${DKP}/portlibs/switch2 ${DKP}/portlibs/switch ${DKP}/libounce
    ${CMAKE_CURRENT_LIST_DIR}/../../deps/glslang-install-switch2)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
