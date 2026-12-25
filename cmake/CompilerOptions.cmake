# Project-wide compiler settings for our own targets (third-party targets keep their defaults).
# Rules: docs/rules/cpp.md — warnings as errors, no exceptions, no RTTI, no fast-math.

function(vf_set_compile_options target)
    if(MSVC)
        target_compile_options(${target} PRIVATE
            /W4 /WX /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /MP
            /EHs-c- /GR-
            /fp:precise
            # Symbols stay with the developer, for crash reports.
            $<$<CONFIG:Release>:/Zi>
        )
        target_link_options(${target} PRIVATE 
            $<$<CONFIG:Release>:/DEBUG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>
            $<$<CONFIG:Release>:/PDBALTPATH:%_PDB%>)
        target_compile_definitions(${target} PRIVATE
            _HAS_EXCEPTIONS=0 NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS
        )
    endif()
    target_compile_definitions(${target} PRIVATE $<$<NOT:$<CONFIG:Release>>:VF_DEV=1>)
endfunction()
