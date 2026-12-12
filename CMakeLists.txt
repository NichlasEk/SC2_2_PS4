cmake_minimum_required(VERSION 3.16)
project(sc2_recomp C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

file(GLOB RECOMP_CHUNKS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/generated/chunk_*.c")

add_library(sc2_lifted STATIC
    generated/dispatch.c
    ${RECOMP_CHUNKS}
)

target_include_directories(sc2_lifted PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated"
)

if(CMAKE_CROSSCOMPILING)
    option(SC2_LIFTED_O2 "Compile lifted x86 chunks with -O2 -fno-strict-aliasing" OFF)
    option(SC2_PS4_NONVOLATILE_MEM "Use non-volatile memcpy guest memory accessors on PS4" OFF)
    if(SC2_LIFTED_O2)
        target_compile_options(sc2_lifted PRIVATE -O2 -flto=thin -ffunction-sections -fomit-frame-pointer -fno-strict-aliasing -fno-math-errno -fno-trapping-math -fvisibility=hidden -fno-asynchronous-unwind-tables -fno-stack-protector -Wno-unused-label -Wno-unused-variable -Wno-unused-parameter)
        # Apply -O3 to the 35 hottest engine/render/simulation chunks (chunk_08..chunk_42)
        set_property(SOURCE
            generated/chunk_08.c generated/chunk_09.c generated/chunk_10.c
            generated/chunk_11.c generated/chunk_12.c generated/chunk_13.c
            generated/chunk_14.c generated/chunk_15.c generated/chunk_16.c
            generated/chunk_17.c generated/chunk_18.c generated/chunk_19.c
            generated/chunk_20.c generated/chunk_21.c generated/chunk_22.c
            generated/chunk_23.c generated/chunk_24.c generated/chunk_25.c
            generated/chunk_26.c generated/chunk_27.c generated/chunk_28.c
            generated/chunk_29.c generated/chunk_30.c generated/chunk_31.c
            generated/chunk_32.c generated/chunk_33.c generated/chunk_34.c
            generated/chunk_35.c generated/chunk_36.c generated/chunk_37.c
            generated/chunk_38.c generated/chunk_39.c generated/chunk_40.c
            generated/chunk_41.c generated/chunk_42.c
            generated/chunk_43.c generated/chunk_44.c generated/chunk_45.c
            generated/chunk_46.c generated/chunk_47.c generated/chunk_48.c
            APPEND PROPERTY COMPILE_OPTIONS -O3)
    else()
        # Keep -O1 on lifted x86 chunks by default.
        target_compile_options(sc2_lifted PRIVATE -O1 -Wno-unused-label -Wno-unused-variable -Wno-unused-parameter)
    endif()
    if(SC2_PS4_NONVOLATILE_MEM)
        target_compile_definitions(sc2_lifted PRIVATE SC2_PS4_NONVOLATILE_MEM=1)
    endif()
    option(SC2_VECTORIZE_CHUNK11 "Vectorize guest arithmetic in the chunk containing 009c3c10" OFF)
    if(SC2_VECTORIZE_CHUNK11)
        set_property(SOURCE generated/chunk_11.c APPEND PROPERTY COMPILE_OPTIONS
            -funroll-loops -fvectorize -fslp-vectorize -ffp-contract=off)
    endif()
else()
    # Keep -O1 -fno-strict-aliasing on lifted x86 chunks (prevents TBAA/spinloop bugs); runtime/d3d9/audio stay at -O3
    target_compile_options(sc2_lifted PRIVATE -O1 -fno-strict-aliasing -fno-math-errno -fno-trapping-math -Wno-unused-label -Wno-unused-variable -Wno-unused-parameter)
endif()

set(RECOMP_RUNTIME_SOURCES
    runtime/main.c
    runtime/frontend.c
    runtime/progress.c
    runtime/recomp_runtime.c
    runtime/recomp_win32.c
    runtime/guest_mutex.c
    runtime/recomp_win32_sc.c
    runtime/recomp_sc2_shims.c
    runtime/recomp_com.c
    runtime/d3d9/sc2_host_bridge.c
    runtime/d3d9/sc2_d3d9.c
    runtime/d3d9/sc2_d3d9v.c
    runtime/d3d9/sc2_spv_pack.c
    runtime/d3d9/sc2_attentes.c
    runtime/d3d9/sc2_audio_fmod.c
    runtime/d3d9/sc2_audio_mix.c
    runtime/d3d9/sc2_audio_stb_vorbis.c
    runtime/d3d9/sc2_audio_sortie.c
    runtime/d3d9/sc2_audio_sortie_compteur.c
    runtime/net/euthersphere.c
    runtime/net/sc2_euthersphere.c
    runtime/net/lobby.c
)

if(CMAKE_CROSSCOMPILING)
    set(PS4_STACK "/run/media/nichlas/Kingston1TB/ScummVM-PS4/.tools/opengnm-stack" CACHE PATH "OpenGNM + vulkan-ps4 stack path")

    add_executable(sc2_recomp
        ${RECOMP_RUNTIME_SOURCES}
        hal/hal_ps4_vk.c
        runtime/ps4_diagnostics.c
        hal/ps4_shader_cache.c
    )

    option(SC2_PACK_WORKER "Split large vertex conversions with a persistent worker" OFF)
    if(SC2_PACK_WORKER)
        set_property(SOURCE runtime/d3d9/sc2_d3d9v.c hal/hal_ps4_vk.c APPEND PROPERTY COMPILE_DEFINITIONS SC2_PACK_WORKER=1)
    endif()

    option(SC2_AUDIO_THREAD "Run guest-independent FMOD mix blocks on a worker" OFF)
    if(SC2_AUDIO_THREAD)
        set_property(SOURCE runtime/d3d9/sc2_audio_mix.c runtime/d3d9/sc2_audio_fmod.c
            runtime/d3d9/sc2_d3d9.c hal/hal_ps4_vk.c APPEND PROPERTY COMPILE_DEFINITIONS SC2_AUDIO_THREAD=1)
    endif()

    option(SC2_PS4_LOW720 "Select the isolated Low720 profile at startup" OFF)
    if(SC2_PS4_LOW720)
        set_property(SOURCE runtime/main.c APPEND PROPERTY COMPILE_DEFINITIONS SC2_PS4_LOW720=1)
    endif()

    # Patch individual driver objects locally, keeping the shared SDK intact.
    foreach(unit IN ITEMS descriptor command pipeline)
        set(driver_source "${PS4_STACK}/vulkan-ps4/src/vk_ps4_${unit}.c")
        set(driver_patch "${CMAKE_CURRENT_SOURCE_DIR}/tools/ps4-${unit}.patch")
        set(driver_local "${CMAKE_CURRENT_BINARY_DIR}/vk_ps4_${unit}.c")
        add_custom_command(OUTPUT "${driver_local}"
            COMMAND patch --batch --fuzz=0 -o "${driver_local}" "${driver_source}" -i "${driver_patch}"
            DEPENDS "${driver_source}" "${driver_patch}" VERBATIM)
        target_sources(sc2_recomp PRIVATE "${driver_local}")
        set_source_files_properties("${driver_local}" PROPERTIES
            COMPILE_DEFINITIONS "VK_USE_PLATFORM_PS4;VK_PS4_HAVE_PSBC=1"
            INCLUDE_DIRECTORIES "${PS4_STACK}/vulkan-ps4/include;${PS4_STACK}/vulkan-ps4/src;${PS4_STACK}/opengnm/include;${PS4_STACK}/opengnm-psbc/libpsbc;${PS4_STACK}/opengnm-psbc/include")
    endforeach()

    option(SC2_PS130_PROBE "Embed the host-compiled Mar Sara pixel shader" OFF)
    option(SC2_OFFLINE_STAGES "Embed all Mar Sara GCN shader stages" OFF)
    if(SC2_OFFLINE_STAGES)
        set(psbc_dir "${PS4_STACK}/opengnm-psbc")
        set(offline_header "${CMAKE_CURRENT_BINARY_DIR}/sc2_offline_stages.h")
        add_custom_command(OUTPUT "${offline_header}" "${CMAKE_CURRENT_BINARY_DIR}/sc2_offline_stages.bin"
            COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/tools/build-sc2-stages.py"
                    "${psbc_dir}" "${CMAKE_CURRENT_SOURCE_DIR}/extracted/sc2-spirv-ps4.pak" "${offline_header}"
            DEPENDS tools/build-sc2-stages.py tools/compile-sc2-stage.cpp extracted/sc2-spirv-ps4.pak
                    runtime/d3d9/ps4_blit_spv.h runtime/d3d9/shaders/ps4_cursor_spv.h runtime/d3d9/shaders/lumiere_vert.h runtime/d3d9/shaders/lumiere_frag.h
                    "${psbc_dir}/libpsbc.a" "${psbc_dir}/libpsbc.orbis.a" "${psbc_dir}/libpsbc/psbc_compile.h"
            VERBATIM)
        set_source_files_properties(hal/ps4_shader_cache.c PROPERTIES
            OBJECT_DEPENDS "${offline_header};${CMAKE_CURRENT_BINARY_DIR}/sc2_offline_stages.bin"
            COMPILE_DEFINITIONS SC2_OFFLINE_STAGES)
    elseif(SC2_PS130_PROBE)
        set(psbc_dir "${PS4_STACK}/opengnm-psbc")
        set(ps130_header "${CMAKE_CURRENT_BINARY_DIR}/ps130_binary.h")
        add_custom_command(OUTPUT "${ps130_header}"
            COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/tools/build-ps130.py"
                    "${psbc_dir}" "${CMAKE_CURRENT_SOURCE_DIR}/extracted/sc2-spirv-ps4.pak" "${ps130_header}"
            DEPENDS tools/build-ps130.py tools/compile-ps130.cpp extracted/sc2-spirv-ps4.pak
                    "${psbc_dir}/libpsbc.a" "${psbc_dir}/libpsbc.orbis.a" "${psbc_dir}/libpsbc/psbc_compile.h"
            VERBATIM)
        set_source_files_properties(hal/ps4_shader_cache.c PROPERTIES
            OBJECT_DEPENDS "${ps130_header}" COMPILE_DEFINITIONS SC2_PS130_PROBE)
    endif()

    set_source_files_properties(hal/ps4_shader_cache.c PROPERTIES
        INCLUDE_DIRECTORIES "${PS4_STACK}/opengnm-psbc/libpsbc")

    target_include_directories(sc2_recomp PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/runtime"
        "${CMAKE_CURRENT_SOURCE_DIR}/runtime/d3d9"
        "${CMAKE_CURRENT_SOURCE_DIR}/hal"
        "${CMAKE_CURRENT_SOURCE_DIR}/generated"
        "${CMAKE_CURRENT_BINARY_DIR}"
        "${PS4_STACK}/Vulkan-Headers/include"
    )

    target_compile_options(sc2_recomp PRIVATE -O3 -flto=thin -ffunction-sections -fdata-sections -fomit-frame-pointer -fno-asynchronous-unwind-tables -fno-stack-protector -fno-math-errno -fno-trapping-math -Wno-unused-label -Wno-unused-variable -Wno-unused-parameter)

    target_link_options(sc2_recomp PRIVATE
        -fuse-ld=lld
        -flto=thin
        "-Wl,--lto-O3,--lto-CGO3,-mllvm,-import-instr-limit=200,--thinlto-cache-dir=${CMAKE_CURRENT_BINARY_DIR}/thinlto-cache"
        -nostdlib
        "-Wl,-pie,--gc-sections,--eh-frame-hdr,-z,max-page-size=0x4000"
        "-Wl,--wrap=pthread_mutex_init,--wrap=pthread_mutex_lock,--wrap=pthread_mutex_trylock,--wrap=pthread_mutex_unlock,--wrap=pthread_mutexattr_init,--wrap=pthread_mutexattr_settype,--wrap=pthread_mutexattr_destroy,--wrap=pthread_cond_init,--wrap=pthread_condattr_init,--wrap=pthread_condattr_setclock,--wrap=pthread_condattr_destroy,--wrap=pthread_once,--wrap=vk_ps4_log,--wrap=vk_ps4_log_raw"
        "-Wl,--wrap=psbc_compile_shader"
        "-Wl,--wrap=fn_00f19900"
        "-Wl,--script=${OO_PS4_TOOLCHAIN}/link.x"
        "-L${OO_PS4_TOOLCHAIN}/lib"
        "${OO_PS4_TOOLCHAIN}/lib/crt1.o"
    )

    target_link_libraries(sc2_recomp PRIVATE
        sc2_lifted
        "${PS4_STACK}/vulkan-ps4/libvulkan_ps4.a"
        "${PS4_STACK}/opengnm/libopengnm.a"
        "${PS4_STACK}/opengnm-psbc/libpsbc.orbis.a"
        SceGnmDriver
        SceVideoOut
        SceAudioOut
        ScePad
        SceUserService
        SceSystemService
        c++ c++abi m c kernel
    )

    set_target_properties(sc2_recomp PROPERTIES SUFFIX ".elf")
else()
    find_package(SDL2 REQUIRED)
    find_package(OpenGL REQUIRED)

    add_executable(sc2_recomp
        ${RECOMP_RUNTIME_SOURCES}
        hal/hal_sdl_gl.c
    )

    target_include_directories(sc2_recomp PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/runtime"
        "${CMAKE_CURRENT_SOURCE_DIR}/runtime/d3d9"
        "${CMAKE_CURRENT_SOURCE_DIR}/hal"
        "${CMAKE_CURRENT_SOURCE_DIR}/generated"
        ${SDL2_INCLUDE_DIRS}
    )

    target_compile_options(sc2_recomp PRIVATE -O3 -march=native -Wno-unused-label -Wno-unused-variable -Wno-unused-parameter)

    target_link_libraries(sc2_recomp PRIVATE sc2_lifted SDL2::SDL2 OpenGL::GL m pthread dl)
endif()
