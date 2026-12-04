# Slang shaders -> SPIR-V -> C header embedded in the engine (ADR-033). Every shader module is
# compiled with all its entry points ([shader("vertex")], ...) into one SPIR-V blob:
#   #include "shaders/<name>.spv.h"   ->   vf::shaders::k_<name>, vf::shaders::k_<name>_size
function(vf_add_shaders target)
    cmake_parse_arguments(A "" "DIR" "SOURCES" ${ARGN})
    set(out_dir ${CMAKE_CURRENT_BINARY_DIR}/generated/shaders)
    file(GLOB all_modules ${A_DIR}/*.slang) # imports: any change recompiles every shader
    set(headers)
    foreach(src ${A_SOURCES})
        get_filename_component(name ${src} NAME_WE)
        set(spv ${out_dir}/${name}.spv)
        set(hdr ${out_dir}/${name}.spv.h)
        add_custom_command(
            OUTPUT ${hdr}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${out_dir}
            COMMAND ${VF_SLANGC} ${A_DIR}/${src} -I ${A_DIR} -target spirv -profile spirv_1_6
                    -fvk-use-entrypoint-name -matrix-layout-column-major -O2 -warnings-as-errors all
                    -o ${spv}
            COMMAND ${CMAKE_COMMAND} -DIN=${spv} -DOUT=${hdr} -DNAME=${name}
                    -P ${PROJECT_SOURCE_DIR}/cmake/EmbedSpirv.cmake
            DEPENDS ${A_DIR}/${src} ${all_modules} ${PROJECT_SOURCE_DIR}/cmake/EmbedSpirv.cmake
            COMMENT "slangc ${src}"
            VERBATIM
        )
        list(APPEND headers ${hdr})
    endforeach()
    target_sources(${target} PRIVATE ${headers})
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
endfunction()

# vf_embed_binary(<target> NAME <name> FILE <path> NAMESPACE <ns>)
# Embeds a binary file as generated/embed/<name>.h (array k_<name> in <ns>).
function(vf_embed_binary target)
    cmake_parse_arguments(A "" "NAME;FILE;NAMESPACE" "" ${ARGN})
    set(out_dir ${CMAKE_CURRENT_BINARY_DIR}/generated/embed)
    set(hdr ${out_dir}/${A_NAME}.h)
    add_custom_command(
        OUTPUT ${hdr}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${out_dir}
        COMMAND ${CMAKE_COMMAND} -DIN=${A_FILE} -DOUT=${hdr} -DNAME=${A_NAME} -DNAMESPACE=${A_NAMESPACE}
                -P ${PROJECT_SOURCE_DIR}/cmake/EmbedBinary.cmake
        DEPENDS ${A_FILE} ${PROJECT_SOURCE_DIR}/cmake/EmbedBinary.cmake
        COMMENT "embed ${A_NAME}"
        VERBATIM
    )
    target_sources(${target} PRIVATE ${hdr})
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
endfunction()
